#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/fs.hpp"
#include "tal/model.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/trouble.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "operations.hpp"
#include "said.hpp"

// T3a: the queue of operations on files. Copies and moves with their count and progress, clashes
// asked about and answered (also for the rest), merging folders, the places refused, troubles with
// Retry and Skip, the trash and erasing, a place without a trash, cancelling, and the queue giving
// a volume to one operation at a time without letting a later one pass.

namespace {

using tal::Path;
using twa::Answer;
using twa::Operation;
using twa::Operations;
using twa::Question;
using twa::Stage;
using twa::trial::Desk;
using twa::trial::Slow;

// A desk with a home of a folder (with a file and a folder inside), two files, and an empty
// folder to put things in.
void furnished(Desk& desk) {
    desk.folder("/home/A");
    desk.folder("/home/A/inner");
    desk.file("/home/A/a.txt", "12345");
    desk.file("/home/b.txt", "bee");
    desk.file("/home/c.txt", "sea!");
    desk.folder("/work");
}

// The entry at `where` on `files`.
tal::fs::Entry entry_of(Desk& desk, const tal::Port<tal::fs::Files>& files, const char* where) { return tal::wait(desk.loop, files->look(Path{where})); }

// Whether something stands at `where` on the disk of `desk`.
bool there(Desk& desk, const char* where) {
    try {
        (void)tal::wait(desk.loop, desk.memory->look(Path{where}));

        return true;
    } catch (const tal::Trouble&) {
        return false;
    }
}

// The text of the file `where` on the disk of `desk`.
std::string text_of(Desk& desk, const char* where) { return tal::text::of(tal::wait(desk.loop, desk.memory->read(Path{where}))); }

}

// A copy takes files and folders whole and counts their bytes first; a move takes them away from
// where they were; both leave traces. A move on one volume counts nothing.
TRIAL("Operations: a copy and a move, counted and traced") {
    Desk desk;

    furnished(desk);

    const tal::Port<tal::fs::Files> files{desk.memory};
    Operations queue;
    const std::shared_ptr<Operation> copy = queue.add(Operation::Kind::copy, files, {entry_of(desk, files, "/home/A"), entry_of(desk, files, "/home/b.txt")}, Path{"/work"});

    QUIETED(desk.loop);

    OUGHT(copy->stage() == Stage::done);
    SAME(copy->size(), std::uint64_t{8});
    SAME(copy->bytes(), std::uint64_t{8});
    SAME(copy->done(), std::size_t{2});
    SAME(text_of(desk, "/work/A/a.txt"), std::string{"12345"});
    OUGHT(there(desk, "/work/A/inner"));
    SAME(text_of(desk, "/work/b.txt"), std::string{"bee"});
    OUGHT(there(desk, "/home/b.txt"));
    SAME(copy->traces().size(), std::size_t{2});
    OUGHT(copy->traces()[1].to == Path{"/work/b.txt"});

    const std::shared_ptr<Operation> move = queue.add(Operation::Kind::move, files, {entry_of(desk, files, "/home/c.txt")}, Path{"/work/A"});

    QUIETED(desk.loop);

    OUGHT(move->stage() == Stage::done);
    SAME(move->size(), std::uint64_t{0});
    OUGHT(!there(desk, "/home/c.txt"));
    SAME(text_of(desk, "/work/A/c.txt"), std::string{"sea!"});
    SAME(queue.rows(), std::size_t{2});
    OUGHT(!queue.busy());

    queue.cleared();

    SAME(queue.rows(), std::size_t{0});
}

// A file met by a file asks: Replace, Keep both (under a free name), Skip, Abort; an answer for the
// rest is not asked again. A folder met by a folder offers Merge, which asks again inside; a file
// met by a folder offers no Replace, and a file copied into its own folder only Keep both and Skip.
TRIAL("Operations: clashes asked, answered for the rest, folders merged") {
    Desk desk;

    furnished(desk);
    desk.file("/work/b.txt", "old");
    desk.file("/work/c.txt", "old");

    const tal::Port<tal::fs::Files> files{desk.memory};
    Operations queue;
    const std::shared_ptr<Operation> copy = queue.add(Operation::Kind::copy, files, {entry_of(desk, files, "/home/b.txt"), entry_of(desk, files, "/home/c.txt")}, Path{"/work"});

    QUIETED(desk.loop);

    OUGHT(copy->stage() == Stage::asking);
    OUGHT(copy->question()->concern == Question::Concern::clash);
    SAME(queue.entry(0, 1).part, std::string{"asking"});
    OUGHT(copy->question()->offered == (std::vector<Answer>{Answer::replace, Answer::both, Answer::skip, Answer::abort}));

    copy->answer(Answer::merge);
    QUIETED(desk.loop);

    OUGHT(copy->stage() == Stage::asking);

    copy->answer(Answer::both, true);
    QUIETED(desk.loop);

    OUGHT(copy->stage() == Stage::done);
    SAME(text_of(desk, "/work/b.txt"), std::string{"old"});
    SAME(text_of(desk, "/work/b (2).txt"), std::string{"bee"});
    SAME(text_of(desk, "/work/c (2).txt"), std::string{"sea!"});
    OUGHT(copy->traces()[0].to == Path{"/work/b (2).txt"});

    const std::shared_ptr<Operation> again = queue.add(Operation::Kind::copy, files, {entry_of(desk, files, "/home/b.txt")}, Path{"/work"});

    QUIETED(desk.loop);
    again->answer(Answer::replace);
    QUIETED(desk.loop);

    SAME(text_of(desk, "/work/b.txt"), std::string{"bee"});

    desk.folder("/work/A");
    desk.file("/work/A/a.txt", "old");
    desk.file("/work/A/z.txt", "stays");

    const std::shared_ptr<Operation> merge = queue.add(Operation::Kind::move, files, {entry_of(desk, files, "/home/A")}, Path{"/work"});

    QUIETED(desk.loop);

    OUGHT(merge->question()->offered == (std::vector<Answer>{Answer::merge, Answer::both, Answer::skip, Answer::abort}));

    merge->answer(Answer::merge);
    QUIETED(desk.loop);

    OUGHT(merge->question().has_value());
    OUGHT(merge->question()->source.where == Path{"/home/A/a.txt"});

    merge->answer(Answer::skip);
    QUIETED(desk.loop);

    OUGHT(merge->stage() == Stage::done);
    SAME(text_of(desk, "/work/A/a.txt"), std::string{"old"});
    SAME(text_of(desk, "/work/A/z.txt"), std::string{"stays"});
    OUGHT(there(desk, "/work/A/inner"));
    OUGHT(there(desk, "/home/A/a.txt"));
    OUGHT(!there(desk, "/home/A/inner"));
    SAME(merge->skipped().size(), std::size_t{1});

    desk.folder("/work/x.txt");

    const std::shared_ptr<Operation> stopped = queue.add(Operation::Kind::copy, files, {entry_of(desk, files, "/home/b.txt")}, Path{"/work"});
    const std::shared_ptr<Operation> itself = queue.add(Operation::Kind::copy, files, {entry_of(desk, files, "/home/b.txt")}, Path{"/home"});

    QUIETED(desk.loop);
    stopped->answer(Answer::abort);
    QUIETED(desk.loop);

    OUGHT(stopped->stage() == Stage::cancelled);
    OUGHT(itself->question()->offered == (std::vector<Answer>{Answer::both, Answer::skip, Answer::abort}));

    itself->answer(Answer::replace);

    OUGHT(itself->stage() == Stage::asking);

    itself->answer(Answer::both);
    QUIETED(desk.loop);

    SAME(text_of(desk, "/home/b (2).txt"), std::string{"bee"});

    desk.file("/home/x.txt", "file");

    const std::shared_ptr<Operation> onto = queue.add(Operation::Kind::copy, files, {entry_of(desk, files, "/home/x.txt")}, Path{"/work"});

    QUIETED(desk.loop);

    OUGHT(onto->question()->offered == (std::vector<Answer>{Answer::both, Answer::skip, Answer::abort}));
}

// A folder never goes into itself or below itself, and nothing is moved onto itself: the operation
// asks Skip or Abort. A trouble on the way offers Retry, Skip and Abort, and Abort fails it.
TRIAL("Operations: places refused, troubles retried, skipped or failing") {
    Desk desk;

    furnished(desk);

    const tal::Port<tal::fs::Files> files{desk.memory};
    Operations queue;
    const std::shared_ptr<Operation> inside = queue.add(Operation::Kind::copy, files, {entry_of(desk, files, "/home/A"), entry_of(desk, files, "/home/b.txt")}, Path{"/home/A/inner"});

    QUIETED(desk.loop);

    OUGHT(inside->question()->concern == Question::Concern::trouble);
    OUGHT(inside->question()->offered == (std::vector<Answer>{Answer::skip, Answer::abort}));

    inside->answer(Answer::skip);
    QUIETED(desk.loop);

    OUGHT(inside->stage() == Stage::done);
    OUGHT(there(desk, "/home/A/inner/b.txt"));
    OUGHT(!there(desk, "/home/A/inner/A"));
    SAME(inside->troubles().size(), std::size_t{1});

    const std::shared_ptr<Operation> still = queue.add(Operation::Kind::move, files, {entry_of(desk, files, "/home/b.txt")}, Path{"/home"});

    QUIETED(desk.loop);

    OUGHT(still->question().has_value());

    still->answer(Answer::abort);
    QUIETED(desk.loop);

    OUGHT(still->stage() == Stage::failed);
    OUGHT(there(desk, "/home/b.txt"));

    const tal::fs::Entry gone = entry_of(desk, files, "/home/c.txt");

    desk.gone("/home/c.txt");

    const std::shared_ptr<Operation> missing = queue.add(Operation::Kind::copy, files, {gone, entry_of(desk, files, "/home/b.txt")}, Path{"/work"});

    QUIETED(desk.loop);

    OUGHT(missing->question()->offered == (std::vector<Answer>{Answer::retry, Answer::skip, Answer::abort}));

    desk.file("/home/c.txt", "back");
    missing->answer(Answer::retry);
    QUIETED(desk.loop);

    OUGHT(missing->stage() == Stage::done);
    SAME(text_of(desk, "/work/c.txt"), std::string{"back"});

    desk.gone("/home/c.txt");

    const std::shared_ptr<Operation> failing = queue.add(Operation::Kind::copy, files, {gone}, Path{"/work/A"});

    QUIETED(desk.loop);
    failing->answer(Answer::abort);
    QUIETED(desk.loop);

    OUGHT(failing->stage() == Stage::failed);
}

// The trash takes what is thrown away; erasing leaves nothing in it. Where a medium has no trash,
// the operation asks whether to erase instead, and erases for the rest when told so.
TRIAL("Operations: the trash, erasing, and a place without a trash") {
    Desk desk;

    furnished(desk);

    const tal::Port<tal::fs::Files> files{desk.slow};
    Operations queue;
    const std::shared_ptr<Operation> trash = queue.add(Operation::Kind::trash, files, {entry_of(desk, files, "/home/b.txt")});
    const std::shared_ptr<Operation> erase = queue.add(Operation::Kind::erase, files, {entry_of(desk, files, "/home/A")});

    QUIETED(desk.loop);

    OUGHT(trash->stage() == Stage::done);
    OUGHT(erase->stage() == Stage::done);
    SAME(desk.memory->trashed(), std::vector<Path>{Path{"/home/b.txt"}});
    OUGHT(!there(desk, "/home/A"));
    OUGHT(erase->traces()[0].deed == Operation::Deed::erased);

    desk.file("/home/d.txt", "d");
    desk.slow->trashless = true;

    const std::shared_ptr<Operation> nowhere = queue.add(Operation::Kind::trash, files, {entry_of(desk, files, "/home/c.txt"), entry_of(desk, files, "/home/d.txt")});

    QUIETED(desk.loop);

    OUGHT(nowhere->question()->concern == Question::Concern::trashless);
    OUGHT(nowhere->question()->offered == (std::vector<Answer>{Answer::erase, Answer::skip, Answer::abort}));

    nowhere->answer(Answer::erase, true);
    QUIETED(desk.loop);

    OUGHT(nowhere->stage() == Stage::done);
    OUGHT(!there(desk, "/home/c.txt"));
    OUGHT(!there(desk, "/home/d.txt"));
    SAME(desk.memory->trashed().size(), std::size_t{1});
    OUGHT(nowhere->traces()[1].deed == Operation::Deed::erased);

    desk.file("/home/e.txt", "e");

    const std::shared_ptr<Operation> kept = queue.add(Operation::Kind::trash, files, {entry_of(desk, files, "/home/e.txt")});

    QUIETED(desk.loop);
    kept->answer(Answer::abort);
    QUIETED(desk.loop);

    OUGHT(kept->stage() == Stage::cancelled);
    OUGHT(there(desk, "/home/e.txt"));
}

// On one volume the operations go one after another, on two side by side; a waiting one keeps its
// volume from those behind it. Cancelling a waiting one lets the next start in its turn; cancelling
// one under way frees its volume.
TRIAL("Operations: one at a time on a volume, side by side on two, cancelled") {
    Desk desk;
    const auto disk = std::make_shared<tal::fs::Memory>();
    const auto slow = std::make_shared<Slow>(disk);

    furnished(desk);
    tal::wait(desk.loop, disk->make(Path{"/home"}));
    tal::wait(desk.loop, disk->write(Path{"/home/b.txt"}, tal::bytes("bee")));
    tal::wait(desk.loop, disk->make(Path{"/work"}));
    desk.slow->freeze();
    slow->freeze();

    const tal::Port<tal::fs::Files> here{desk.slow};
    const tal::Port<tal::fs::Files> aside{slow};
    Operations queue;
    const std::shared_ptr<Operation> first = queue.add(Operation::Kind::copy, here, {entry_of(desk, here, "/home/b.txt")}, Path{"/work"});
    const std::shared_ptr<Operation> beside = queue.add(Operation::Kind::copy, aside, {entry_of(desk, aside, "/home/b.txt")}, Path{"/work"});
    const std::shared_ptr<Operation> second = queue.add(Operation::Kind::trash, here, {entry_of(desk, here, "/home/c.txt")});
    const std::shared_ptr<Operation> third = queue.add(Operation::Kind::copy, here, {entry_of(desk, here, "/home/A")}, Path{"/work"});

    QUIETED(desk.loop);

    OUGHT(first->stage() == Stage::running);
    OUGHT(beside->stage() == Stage::running);
    OUGHT(second->stage() == Stage::waiting);
    OUGHT(third->stage() == Stage::waiting);

    second->cancel();
    QUIETED(desk.loop);

    OUGHT(second->stage() == Stage::cancelled);
    OUGHT(third->stage() == Stage::waiting);

    desk.slow->thaw();
    desk.slow->freeze();
    QUIETED(desk.loop);

    OUGHT(first->stage() == Stage::done);
    OUGHT(third->stage() == Stage::running);
    OUGHT(there(desk, "/home/c.txt"));

    third->cancel();
    QUIETED(desk.loop);

    OUGHT(third->stage() == Stage::cancelled);
    OUGHT(!queue.all().empty());

    const std::shared_ptr<Operation> fourth = queue.add(Operation::Kind::trash, here, {entry_of(desk, here, "/home/c.txt")});

    QUIETED(desk.loop);

    OUGHT(fourth->stage() == Stage::running);

    queue.stopped();
    QUIETED(desk.loop);

    OUGHT(fourth->stage() == Stage::cancelled);
    OUGHT(beside->stage() == Stage::cancelled);
    OUGHT(!queue.busy());
    OUGHT(there(desk, "/home/c.txt"));
}

// The rows of the queue: the stage, what is done, and how far.
TRIAL("Operations: rows of the queue") {
    Desk desk;

    furnished(desk);

    const tal::Port<tal::fs::Files> files{desk.memory};
    Operations queue;

    (void)queue.add(Operation::Kind::copy, files, {entry_of(desk, files, "/home/b.txt")}, Path{"/work"});
    (void)queue.add(Operation::Kind::trash, files, {entry_of(desk, files, "/home/A"), entry_of(desk, files, "/home/c.txt")});
    QUIETED(desk.loop);

    SAME(queue.entry(0, 0).text, twa::said::operations::done());
    SAME(queue.entry(0, 1).text, twa::said::operations::copy_named("b.txt", "/work"));
    SAME(queue.entry(1, 1).text, twa::said::operations::trash(2, "2"));
    SAME(queue.entry(1, 2).text, std::string{});
}

// The count leaves out the sizes some disks give folders; a file grown after the count never
// takes the progress past it. A move merged into a folder takes the folder it emptied away.
TRIAL("Operations: the count and the progress, a merged move emptying its folder") {
    Desk desk;

    furnished(desk);
    desk.folder("/work/A");
    desk.slow->sizes["inner"] = 4096;

    const tal::Port<tal::fs::Files> files{desk.slow};
    Operations queue;
    const std::shared_ptr<Operation> copy = queue.add(Operation::Kind::copy, files, {entry_of(desk, files, "/home/A")}, Path{"/work"});

    QUIETED(desk.loop);

    SAME(copy->size(), std::uint64_t{5});

    desk.slow->freeze();
    copy->answer(Answer::merge);
    QUIETED(desk.loop);
    desk.file("/home/A/a.txt", "1234567890");
    desk.slow->thaw();
    desk.slow->freeze();
    QUIETED(desk.loop);

    OUGHT(copy->stage() == Stage::running);
    SAME(copy->bytes(), std::uint64_t{5});
    SAME(twa::barred(*copy), std::string{"██████████"});
    SAME(queue.entry(0, 3).part, std::string{"gauge"});

    desk.slow->thaw();
    QUIETED(desk.loop);

    OUGHT(copy->stage() == Stage::done);
    OUGHT(there(desk, "/home/A"));
    SAME(twa::barred(*copy), std::string{});

    desk.folder("/work/B");
    desk.folder("/home/B");
    desk.file("/home/B/one.txt", "1");

    const std::shared_ptr<Operation> move = queue.add(Operation::Kind::move, files, {entry_of(desk, files, "/home/B")}, Path{"/work"});

    QUIETED(desk.loop);
    move->answer(Answer::merge);
    QUIETED(desk.loop);

    OUGHT(move->stage() == Stage::done);
    OUGHT(there(desk, "/work/B/one.txt"));
    OUGHT(!there(desk, "/home/B"));
}

// A trouble in the trash that is not a missing trash offers Retry, not erasing. Retry ticked for
// the rest is not kept: the next trouble asks again.
TRIAL("Operations: a trouble in the trash, Retry never kept") {
    Desk desk;

    furnished(desk);

    const tal::Port<tal::fs::Files> files{desk.memory};
    Operations queue;
    const tal::fs::Entry gone = entry_of(desk, files, "/home/b.txt");

    desk.gone("/home/b.txt");

    const std::shared_ptr<Operation> trash = queue.add(Operation::Kind::trash, files, {gone});

    QUIETED(desk.loop);

    OUGHT(trash->question()->concern == Question::Concern::trouble);
    OUGHT(trash->question()->offered == (std::vector<Answer>{Answer::retry, Answer::skip, Answer::abort}));

    trash->answer(Answer::retry, true);
    QUIETED(desk.loop);

    OUGHT(trash->stage() == Stage::asking);

    trash->answer(Answer::skip);
    QUIETED(desk.loop);

    OUGHT(trash->stage() == Stage::done);
}

// A waiting operation keeps its volumes from those behind it, also one whose volumes are not
// known yet; stopping them all never starts a waiting one on the way.
TRIAL("Operations: no passing, unknown volumes, stopping without starting") {
    Desk desk;

    furnished(desk);
    desk.folder("/a");
    desk.folder("/b");
    desk.file("/a/x.txt", "x");
    desk.file("/a/y.txt", "y");
    desk.file("/b/z.txt", "z");
    desk.slow->roots = {{"/a", "/a"}, {"/b", "/b"}};
    desk.slow->freeze();

    const tal::Port<tal::fs::Files> files{desk.slow};
    Operations queue;
    const std::shared_ptr<Operation> first = queue.add(Operation::Kind::trash, files, {entry_of(desk, files, "/a/x.txt")});
    const std::shared_ptr<Operation> both = queue.add(Operation::Kind::copy, files, {entry_of(desk, files, "/a/y.txt")}, Path{"/b"});
    const std::shared_ptr<Operation> later = queue.add(Operation::Kind::trash, files, {entry_of(desk, files, "/b/z.txt")});

    QUIETED(desk.loop);

    OUGHT(first->stage() == Stage::running);
    OUGHT(both->stage() == Stage::waiting);
    OUGHT(later->stage() == Stage::waiting);

    std::vector<Stage> seen;
    const tal::Hook watching = queue.on<tal::Changes>([&seen, &both](tal::Changes&) { seen.push_back(both->stage()); });

    queue.stopped();
    QUIETED(desk.loop);

    OUGHT(std::find(seen.begin(), seen.end(), Stage::counting) == seen.end());
    OUGHT(!queue.busy());

    desk.slow->thaw();
    desk.slow->volumes_held = true;

    Operations other;
    const std::shared_ptr<Operation> unknown = other.add(Operation::Kind::trash, files, {entry_of(desk, files, "/a/x.txt")});
    const std::shared_ptr<Operation> behind = other.add(Operation::Kind::trash, tal::Port<tal::fs::Files>{desk.memory}, {entry_of(desk, files, "/b/z.txt")});

    QUIETED(desk.loop);

    OUGHT(unknown->stage() == Stage::waiting);
    OUGHT(behind->stage() == Stage::waiting);

    desk.slow->thaw();
    QUIETED(desk.loop);

    OUGHT(unknown->stage() == Stage::done);
    OUGHT(behind->stage() == Stage::done);
}
