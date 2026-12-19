#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/clock.hpp"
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
void furnish(Desk& desk) {
    desk.make_folder("/home/A");
    desk.make_folder("/home/A/inner");
    desk.write_file("/home/A/a.txt", "12345");
    desk.write_file("/home/b.txt", "bee");
    desk.write_file("/home/c.txt", "sea!");
    desk.make_folder("/work");
}

// The entry at `where` on `files`.
tal::fs::Entry entry_of(Desk& desk, const tal::Port<tal::fs::Files>& files, const char* where) { return tal::wait(desk.loop, files->look(Path{where})).value(); }

// Whether something stands at `where` on the disk of `desk`.
bool there(Desk& desk, const char* where) {
    return tal::wait(desk.loop, desk.memory->look(Path{where})).has_value();
}

// The text of the file `where` on the disk of `desk`.
std::string text_of(Desk& desk, const char* where) { return tal::text::of(tal::wait(desk.loop, desk.memory->read(Path{where})).value()); }

}

// A copy takes files and folders whole and counts their bytes first; a move takes them away from
// where they were; both leave traces. A move on one volume counts nothing.
TRIAL("Operations: a copy and a move, counted and traced") {
    Desk desk;

    furnish(desk);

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

    queue.clear_finished();

    SAME(queue.rows(), std::size_t{0});
}

// A file met by a file asks: Replace, Keep both (under a free name), Skip, Abort; an answer for the
// rest is not asked again. A folder met by a folder offers Merge, which asks again inside; a file
// met by a folder offers no Replace, and a file copied into its own folder only Keep both and Skip.
TRIAL("Operations: clashes asked, answered for the rest, folders merged") {
    Desk desk;

    furnish(desk);
    desk.write_file("/work/b.txt", "old");
    desk.write_file("/work/c.txt", "old");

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

    desk.make_folder("/work/A");
    desk.write_file("/work/A/a.txt", "old");
    desk.write_file("/work/A/z.txt", "stays");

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

    desk.make_folder("/work/x.txt");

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

    desk.write_file("/home/x.txt", "file");

    const std::shared_ptr<Operation> onto = queue.add(Operation::Kind::copy, files, {entry_of(desk, files, "/home/x.txt")}, Path{"/work"});

    QUIETED(desk.loop);

    OUGHT(onto->question()->offered == (std::vector<Answer>{Answer::both, Answer::skip, Answer::abort}));
}

// A folder never goes into itself or below itself, and nothing is moved onto itself: the operation
// asks Skip or Abort. A trouble on the way offers Retry, Skip and Abort, and Abort fails it.
TRIAL("Operations: places refused, troubles retried, skipped or failing") {
    Desk desk;

    furnish(desk);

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

    desk.remove("/home/c.txt");

    const std::shared_ptr<Operation> missing = queue.add(Operation::Kind::copy, files, {gone, entry_of(desk, files, "/home/b.txt")}, Path{"/work"});

    QUIETED(desk.loop);

    OUGHT(missing->question()->offered == (std::vector<Answer>{Answer::retry, Answer::skip, Answer::abort}));

    desk.write_file("/home/c.txt", "back");
    missing->answer(Answer::retry);
    QUIETED(desk.loop);

    OUGHT(missing->stage() == Stage::done);
    SAME(text_of(desk, "/work/c.txt"), std::string{"back"});

    desk.remove("/home/c.txt");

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

    furnish(desk);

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

    desk.write_file("/home/d.txt", "d");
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

    desk.write_file("/home/e.txt", "e");

    const std::shared_ptr<Operation> kept = queue.add(Operation::Kind::trash, files, {entry_of(desk, files, "/home/e.txt")});

    QUIETED(desk.loop);
    kept->answer(Answer::abort);
    QUIETED(desk.loop);

    OUGHT(kept->stage() == Stage::cancelled);
    OUGHT(there(desk, "/home/e.txt"));
}

// Entries of the system's trash, each known by the name it had: given back where they were (into
// a folder made again when it is gone), the queue saying them by those names; one given back where
// its name is taken asks without offering to merge, and a folder kept both ways comes back under
// a free name; erasing takes them from the trash for good. Each leaves its trace, the step given back
// knowing where the trash kept it.
TRIAL("Operations: entries of the trash given back, a clash asked, erased for good") {
    Desk desk;

    furnish(desk);

    const tal::Port<tal::fs::Files> files{desk.slow};
    Operations queue;

    for (const char* one : {"/home/b.txt", "/home/A/inner", "/work"}) (void)tal::wait(desk.loop, files->trash(Path{one}));

    desk.remove("/home/A");

    const std::vector<tal::fs::Binned> held = tal::wait(desk.loop, files->binned());
    const std::shared_ptr<Operation> back = queue.add(Operation::Kind::restore, files, std::vector<tal::fs::Binned>{held[0], held[1]});

    SAME(back->named(0), std::string{"b.txt"});
    OUGHT(back->binned());
    SAME(twa::described(*back), twa::said::operations::restore(2, "2"));

    QUIETED(desk.loop);

    OUGHT(back->stage() == Stage::done);
    SAME(text_of(desk, "/home/b.txt"), std::string{"bee"});
    OUGHT(there(desk, "/home/A/inner"));
    SAME(desk.memory->trashed(), std::vector<Path>{Path{"/work"}});
    OUGHT(back->traces()[0].deed == Operation::Deed::restored);
    OUGHT(back->traces()[0].to == Path{"/home/b.txt"});
    OUGHT(back->traces()[0].kept == held[0].trashed.kept);

    desk.make_folder("/work");

    const std::shared_ptr<Operation> clash = queue.add(Operation::Kind::restore, files, std::vector<tal::fs::Binned>{held[2]});

    QUIETED(desk.loop);

    OUGHT(clash->question()->concern == Question::Concern::clash);
    OUGHT(clash->question()->source.where == Path{"/work"});
    OUGHT(clash->question()->offered == (std::vector<Answer>{Answer::both, Answer::skip, Answer::abort}));

    clash->answer(Answer::both);
    QUIETED(desk.loop);

    OUGHT(there(desk, "/work (2)"));
    OUGHT(desk.memory->trashed().empty());

    (void)tal::wait(desk.loop, files->trash(Path{"/home/b.txt"}));

    const std::vector<tal::fs::Binned> left = tal::wait(desk.loop, files->binned());
    const std::shared_ptr<Operation> erase = queue.add(Operation::Kind::erase, files, left);

    SAME(twa::described(*erase), twa::said::operations::erase_named("b.txt"));

    QUIETED(desk.loop);

    OUGHT(erase->stage() == Stage::done);
    OUGHT(tal::wait(desk.loop, files->binned()).empty());
    OUGHT(!there(desk, "/home/b.txt"));
    OUGHT(erase->traces()[0].deed == Operation::Deed::erased);
    OUGHT(erase->traces()[0].from == Path{"/home/b.txt"});
}

// On one volume the operations go one after another, on two side by side; a waiting one keeps its
// volume from those behind it. Cancelling a waiting one lets the next start in its turn; cancelling
// one under way frees its volume.
TRIAL("Operations: one at a time on a volume, side by side on two, cancelled") {
    Desk desk;
    const auto disk = std::make_shared<tal::fs::Memory>();
    const auto slow = std::make_shared<Slow>(disk);

    furnish(desk);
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

    queue.stop_all();
    QUIETED(desk.loop);

    OUGHT(fourth->stage() == Stage::cancelled);
    OUGHT(beside->stage() == Stage::cancelled);
    OUGHT(!queue.busy());
    OUGHT(there(desk, "/home/c.txt"));
}

// The rows of the queue: the stage, what is done, and how far.
TRIAL("Operations: rows of the queue") {
    Desk desk;

    furnish(desk);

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

    furnish(desk);
    desk.make_folder("/work/A");
    desk.slow->sizes["inner"] = 4096;

    const tal::Port<tal::fs::Files> files{desk.slow};
    Operations queue;
    const std::shared_ptr<Operation> copy = queue.add(Operation::Kind::copy, files, {entry_of(desk, files, "/home/A")}, Path{"/work"});

    QUIETED(desk.loop);

    SAME(copy->size(), std::uint64_t{5});

    desk.slow->freeze();
    copy->answer(Answer::merge);
    QUIETED(desk.loop);
    desk.write_file("/home/A/a.txt", "1234567890");
    desk.slow->thaw();
    desk.slow->freeze();
    QUIETED(desk.loop);

    OUGHT(copy->stage() == Stage::running);
    SAME(copy->bytes(), std::uint64_t{5});
    SAME(twa::fraction(*copy), 1.0);

    desk.slow->thaw();
    QUIETED(desk.loop);

    OUGHT(copy->stage() == Stage::done);
    OUGHT(there(desk, "/home/A"));
    SAME(twa::fraction(*copy), 1.0);

    desk.make_folder("/work/B");
    desk.make_folder("/home/B");
    desk.write_file("/home/B/one.txt", "1");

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

    furnish(desk);

    const tal::Port<tal::fs::Files> files{desk.memory};
    Operations queue;
    const tal::fs::Entry gone = entry_of(desk, files, "/home/b.txt");

    desk.remove("/home/b.txt");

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

    furnish(desk);
    desk.make_folder("/a");
    desk.make_folder("/b");
    desk.write_file("/a/x.txt", "x");
    desk.write_file("/a/y.txt", "y");
    desk.write_file("/b/z.txt", "z");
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

    queue.stop_all();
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

// W8h. Paused under way, an operation rests before its next entry and gives its volume free, so that
// one behind it goes; resumed, it waits until the volume is free again, then goes on where it
// stopped. One paused before it began starts once resumed; one cancelled while paused ends. One
// finished cannot be paused.
TRIAL("Operations: paused where it is, its volume free meanwhile, resumed in its turn") {
    Desk desk;

    furnish(desk);
    desk.slow->freeze();

    const tal::Port<tal::fs::Files> here{desk.slow};
    Operations queue;
    const std::shared_ptr<Operation> two = queue.add(Operation::Kind::copy, here, {entry_of(desk, here, "/home/b.txt"), entry_of(desk, here, "/home/c.txt")}, Path{"/work"});
    const std::shared_ptr<Operation> later = queue.add(Operation::Kind::trash, here, {entry_of(desk, here, "/home/A")});

    QUIETED(desk.loop);

    OUGHT(two->stage() == Stage::running);
    OUGHT(later->stage() == Stage::waiting);
    OUGHT(two->pausable());

    two->pause();
    QUIETED(desk.loop);

    OUGHT(two->stage() == Stage::paused);
    OUGHT(two->started());
    OUGHT(later->stage() == Stage::running);
    SAME(twa::reasoned(*two, queue), std::string{});

    two->resume();
    QUIETED(desk.loop);

    OUGHT(two->stage() == Stage::paused && two->resuming());
    SAME(twa::reasoned(*two, queue), twa::said::operations::resumes_on(Path{"/"}.text()));

    for (int turns = 0; turns < 20 && later->stage() != Stage::done; ++turns) {
        desk.slow->thaw();
        desk.slow->freeze();
        QUIETED(desk.loop);
    }

    OUGHT(later->stage() == Stage::done);
    OUGHT(there(desk, "/work/b.txt"));

    for (int turns = 0; turns < 20 && two->stage() != Stage::done; ++turns) {
        desk.slow->thaw();
        desk.slow->freeze();
        QUIETED(desk.loop);
    }

    OUGHT(two->stage() == Stage::done);
    SAME(text_of(desk, "/work/c.txt"), std::string{"sea!"});
    OUGHT(!two->pausable());

    desk.make_folder("/next");

    const std::shared_ptr<Operation> first = queue.add(Operation::Kind::copy, here, {entry_of(desk, here, "/home/b.txt")}, Path{"/next"});
    const std::shared_ptr<Operation> held = queue.add(Operation::Kind::copy, here, {entry_of(desk, here, "/home/c.txt")}, Path{"/next"});

    QUIETED(desk.loop);
    held->pause();
    QUIETED(desk.loop);

    OUGHT(held->stage() == Stage::paused);
    OUGHT(!held->started());

    for (int turns = 0; turns < 20 && first->stage() != Stage::done; ++turns) {
        desk.slow->thaw();
        desk.slow->freeze();
        QUIETED(desk.loop);
    }

    OUGHT(first->stage() == Stage::done);
    OUGHT(held->stage() == Stage::paused);

    held->resume();
    QUIETED(desk.loop);

    OUGHT(held->stage() == Stage::running);

    held->pause();
    QUIETED(desk.loop);
    held->cancel();
    desk.slow->thaw();
    QUIETED(desk.loop);

    OUGHT(held->stage() == Stage::cancelled);
    OUGHT(!queue.busy());
}

// W8h. Waiting operations change their order, but never past one they depend on: one that writes
// where the other reads or writes. Two that only read the same place may pass each other. A waiting
// one says which volume it waits for.
TRIAL("Operations: the waiting reordered, never past one they depend on") {
    Desk desk;

    furnish(desk);
    desk.slow->freeze();

    const tal::Port<tal::fs::Files> here{desk.slow};
    Operations queue;
    const std::shared_ptr<Operation> going = queue.add(Operation::Kind::copy, here, {entry_of(desk, here, "/home/b.txt")}, Path{"/work"});
    const std::shared_ptr<Operation> trash = queue.add(Operation::Kind::trash, here, {entry_of(desk, here, "/home/c.txt")});
    const std::shared_ptr<Operation> check = queue.add(Operation::Kind::check, here, {entry_of(desk, here, "/home/A/a.txt")});
    const std::shared_ptr<Operation> copy = queue.add(Operation::Kind::copy, here, {entry_of(desk, here, "/home/A")}, Path{"/work"});

    QUIETED(desk.loop);

    OUGHT(going->stage() == Stage::running);
    SAME(queue.waiting(), (std::vector<std::shared_ptr<Operation>>{trash, check, copy}));
    SAME(twa::reasoned(*trash, queue), twa::said::operations::waits_on(Path{"/"}.text()));
    OUGHT(queue.depended(*copy, 0) == nullptr);
    OUGHT(queue.reorder(*copy, 0));
    SAME(queue.waiting(), (std::vector<std::shared_ptr<Operation>>{copy, trash, check}));

    const std::shared_ptr<Operation> gone = queue.add(Operation::Kind::trash, here, {entry_of(desk, here, "/home/A")});

    QUIETED(desk.loop);

    OUGHT(queue.depended(*gone, 0) == check);
    OUGHT(!queue.reorder(*gone, 0));
    OUGHT(queue.depended(*copy, 3) == gone);
    OUGHT(queue.reorder(*trash, 2));
    SAME(queue.waiting(), (std::vector<std::shared_ptr<Operation>>{copy, check, trash, gone}));
    OUGHT(!queue.reorder(*going, 0));

    queue.pause_all();

    OUGHT(std::all_of(queue.all().begin(), queue.all().end(), [](const std::shared_ptr<Operation>& one) { return one->stage() == Stage::paused; }));

    queue.resume_all();
    queue.stop_all();
    desk.slow->thaw();
    QUIETED(desk.loop);

    OUGHT(!queue.busy());
}

// W8h. The pace of an operation under way is taken over its last seconds, once they span a second
// (on the queue's clock, here one moved by hand), and what is left follows from it; paused, the
// pace is forgotten.
TRIAL("Operations: the pace of an operation and the time left") {
    using namespace std::chrono_literals;

    Desk desk;

    furnish(desk);
    desk.slow->freeze();

    const auto clock = std::make_shared<tal::ManualClock>();
    const tal::Port<tal::fs::Files> here{desk.slow};
    Operations queue{tal::Port<tal::Clock>{clock}};
    const std::shared_ptr<Operation> copy = queue.add(Operation::Kind::copy, here, {entry_of(desk, here, "/home/b.txt"), entry_of(desk, here, "/home/c.txt")}, Path{"/work"});
    // Lets the queue beat at least once.
    const auto beaten = [&desk] { tal::wait(desk.loop, []() -> tal::Task<void> { co_await tal::after(400ms); }()); };

    QUIETED(desk.loop);
    beaten();

    OUGHT(copy->stage() == Stage::running);
    SAME(copy->size(), std::uint64_t{7});
    OUGHT(!copy->rate().has_value());
    OUGHT(!copy->remaining().has_value());

    clock->advance(2s);
    desk.slow->thaw();
    desk.slow->freeze();
    QUIETED(desk.loop);
    beaten();

    SAME(copy->bytes(), std::uint64_t{3});
    OUGHT(copy->rate().has_value() && *copy->rate() == 1.5);
    OUGHT(copy->remaining() == std::optional<std::chrono::seconds>{3s});

    copy->pause();
    beaten();

    OUGHT(!copy->rate().has_value());

    copy->cancel();
    desk.slow->thaw();
    QUIETED(desk.loop);

    OUGHT(!queue.busy());
}
