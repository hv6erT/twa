#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/fs.hpp"
#include "tal/meta.hpp"
#include "tal/model.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/trouble.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "journal.hpp"
#include "operations.hpp"
#include "said.hpp"

// T3b-3: the journal of changes. What the operations do becomes records; Ctrl+Z undoes the newest
// as an operation of the queue and Ctrl+Y redoes it; a change made since drops what could be
// redone; a replaced file goes to the trash first; the journal is written to its file and read
// back.

namespace {

using tal::Path;
using twa::Answer;
using twa::Journal;
using twa::Operation;
using twa::Operations;
using twa::Question;
using twa::Stage;
using twa::trial::Desk;

// A desk with a home of a folder (with a file inside), two files, and a folder to put things in.
void furnish(Desk& desk) {
    desk.make_folder("/home/A");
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

// The log at `where` on the disk of `desk` read back into a journal of `most` records, as it would
// write itself; empty when it is no journal.
std::string read_back(Desk& desk, const char* where, std::size_t most = 500) {
    Journal back{most};

    return back.read(text_of(desk, where)) ? back.written() : std::string{};
}

// The deeds of the steps of `one`, in order.
std::vector<Operation::Deed> deeds_of(const Journal::Record& one) {
    std::vector<Operation::Deed> made;

    for (const Journal::Step& step : one.steps) made.push_back(step.trace.deed);

    return made;
}

}

// A copy, a move and a throw into the trash each become a record with their steps, the newest
// last; an undo or a redo leaves none of its own. Ctrl+Z undoes the newest first: a move goes
// back, a copy goes to the trash, an entry comes back from the trash; Ctrl+Y does them again,
// the oldest undone first, a move into a folder made again when it is gone. The rows say what was
// done and what is undone.
TRIAL("Journal: changes recorded, undone and redone in turn") {
    Desk desk;

    furnish(desk);

    const tal::Port<tal::fs::Files> files{desk.memory};
    const auto queue = std::make_shared<Operations>();
    Journal journal;

    journal.follow(queue);
    (void)queue->add(Operation::Kind::copy, files, {entry_of(desk, files, "/home/b.txt")}, Path{"/work"});
    (void)queue->add(Operation::Kind::move, files, {entry_of(desk, files, "/home/A")}, Path{"/work"});
    (void)queue->add(Operation::Kind::trash, files, {entry_of(desk, files, "/home/c.txt")});
    QUIETED(desk.loop);

    SAME(journal.records().size(), std::size_t{3});
    OUGHT(journal.records()[0].act == Journal::Act::copy);
    OUGHT(journal.records()[1].act == Journal::Act::move);
    OUGHT(journal.records()[2].act == Journal::Act::trash);
    SAME(journal.rows(), std::size_t{3});
    SAME(journal.entry(0, 1).text, twa::said::journal::trash_named("c.txt"));
    SAME(journal.entry(2, 1).text, twa::said::journal::copy_named("b.txt", "/work"));
    SAME(journal.entry(0, 2).text, std::string{});

    const std::shared_ptr<Operation> first = journal.undo(files);

    OUGHT(first != nullptr);
    OUGHT(first->kind() == Operation::Kind::undo);
    OUGHT(journal.undo(files) != nullptr);
    QUIETED(desk.loop);

    SAME(text_of(desk, "/home/c.txt"), std::string{"sea!"});
    SAME(text_of(desk, "/home/A/a.txt"), std::string{"12345"});
    OUGHT(!there(desk, "/work/A"));
    SAME(journal.records().size(), std::size_t{3});
    SAME(journal.entry(0, 2).text, twa::said::journal::yes());
    SAME(journal.entry(0, 1).part, std::string{"undone"});
    SAME(journal.entry(2, 2).text, std::string{});

    OUGHT(journal.undo(files) != nullptr);
    QUIETED(desk.loop);

    OUGHT(!there(desk, "/work/b.txt"));
    SAME(desk.memory->trashed(), std::vector<Path>{Path{"/work/b.txt"}});
    OUGHT(journal.undo(files) == nullptr);

    OUGHT(journal.redo(files) != nullptr);
    QUIETED(desk.loop);

    SAME(text_of(desk, "/work/b.txt"), std::string{"bee"});
    OUGHT(there(desk, "/home/A"));

    OUGHT(journal.redo(files) != nullptr);
    OUGHT(journal.redo(files) != nullptr);
    QUIETED(desk.loop);

    OUGHT(there(desk, "/work/A/a.txt"));
    OUGHT(!there(desk, "/home/c.txt"));
    OUGHT(journal.redo(files) == nullptr);
    SAME(journal.entry(0, 2).text, std::string{});

    OUGHT(journal.undo(files) != nullptr);
    QUIETED(desk.loop);

    SAME(text_of(desk, "/home/c.txt"), std::string{"sea!"});

    OUGHT(journal.undo(files) != nullptr);
    QUIETED(desk.loop);
    desk.remove("/work");

    OUGHT(journal.redo(files) != nullptr);
    QUIETED(desk.loop);

    SAME(text_of(desk, "/work/A/a.txt"), std::string{"12345"});
}

// An operation that did nothing leaves no record. A change made after an undo drops what could be
// redone; an erase cannot be undone and Ctrl+Z passes it by. A step that cannot go back (its place
// taken) asks; skipped, the record is undone in part, and the next Ctrl+Z tries the rest of it
// again.
TRIAL("Journal: a new change drops the redo; erased steps stay; a taken place asks") {
    Desk desk;

    furnish(desk);

    const tal::Port<tal::fs::Files> files{desk.memory};
    const auto queue = std::make_shared<Operations>();
    Journal journal;

    journal.follow(queue);
    (void)queue->add(Operation::Kind::move, files, {entry_of(desk, files, "/home/b.txt"), entry_of(desk, files, "/home/c.txt")}, Path{"/work"});
    QUIETED(desk.loop);
    (void)journal.undo(files);
    QUIETED(desk.loop);

    OUGHT(there(desk, "/home/b.txt"));

    desk.write_file("/work/b.txt", "old");

    const std::shared_ptr<Operation> skipped = queue->add(Operation::Kind::copy, files, {entry_of(desk, files, "/home/b.txt")}, Path{"/work"});

    QUIETED(desk.loop);
    skipped->answer(Answer::skip);
    QUIETED(desk.loop);

    OUGHT(skipped->stage() == Stage::done);
    SAME(journal.records().size(), std::size_t{1});

    desk.remove("/work/b.txt");

    (void)queue->add(Operation::Kind::erase, files, {entry_of(desk, files, "/home/A")});
    QUIETED(desk.loop);

    OUGHT(journal.records()[0].dropped);
    OUGHT(journal.redo(files) == nullptr);
    OUGHT(journal.undo(files) == nullptr);
    SAME(journal.entry(0, 1).text, twa::said::journal::erase_named("A"));

    (void)queue->add(Operation::Kind::move, files, {entry_of(desk, files, "/home/b.txt"), entry_of(desk, files, "/home/c.txt")}, Path{"/work"});
    QUIETED(desk.loop);
    desk.write_file("/home/b.txt", "other");

    const std::shared_ptr<Operation> back = journal.undo(files);

    QUIETED(desk.loop);

    OUGHT(back->stage() == Stage::asking);
    OUGHT(back->question()->concern == Question::Concern::trouble);
    OUGHT(back->question()->offered == (std::vector<Answer>{Answer::retry, Answer::skip, Answer::abort}));

    back->answer(Answer::skip);
    QUIETED(desk.loop);

    OUGHT(back->stage() == Stage::done);
    SAME(text_of(desk, "/home/c.txt"), std::string{"sea!"});
    SAME(text_of(desk, "/home/b.txt"), std::string{"other"});
    SAME(journal.entry(0, 2).text, twa::said::journal::partly());

    desk.remove("/home/b.txt");

    OUGHT(journal.undo(files) != nullptr);
    QUIETED(desk.loop);

    SAME(text_of(desk, "/home/b.txt"), std::string{"bee"});
    SAME(journal.entry(0, 2).text, twa::said::journal::yes());
}

// A file replaced goes to the trash first, so that the undo brings it back after taking the copy
// away; where there is no trash it is replaced for good and only the copy can go. A move undone
// into a folder that is gone makes the folder again. A copy that cannot go back to the trash asks
// whether to erase it.
TRIAL("Journal: a replaced file comes back; a gone folder is made again; no trash asks") {
    Desk desk;

    furnish(desk);
    desk.write_file("/work/b.txt", "old");

    const tal::Port<tal::fs::Files> files{desk.memory};
    const auto queue = std::make_shared<Operations>();
    Journal journal;

    journal.follow(queue);

    const std::shared_ptr<Operation> copy = queue->add(Operation::Kind::copy, files, {entry_of(desk, files, "/home/b.txt")}, Path{"/work"});

    QUIETED(desk.loop);
    copy->answer(Answer::replace);
    QUIETED(desk.loop);

    SAME(text_of(desk, "/work/b.txt"), std::string{"bee"});
    OUGHT(deeds_of(journal.records().back()) == (std::vector<Operation::Deed>{Operation::Deed::trashed, Operation::Deed::copied}));

    (void)journal.undo(files);
    QUIETED(desk.loop);

    SAME(text_of(desk, "/work/b.txt"), std::string{"old"});

    (void)queue->add(Operation::Kind::move, files, {entry_of(desk, files, "/home/A/a.txt")}, Path{"/work"});
    QUIETED(desk.loop);
    desk.remove("/home/A");
    (void)journal.undo(files);
    QUIETED(desk.loop);

    SAME(text_of(desk, "/home/A/a.txt"), std::string{"12345"});

    const tal::Port<tal::fs::Files> slow{desk.slow};

    desk.slow->trashless = true;

    const std::shared_ptr<Operation> again = queue->add(Operation::Kind::copy, slow, {entry_of(desk, slow, "/home/c.txt")}, Path{"/work"});

    QUIETED(desk.loop);

    OUGHT(again->stage() == Stage::done);

    const std::shared_ptr<Operation> back = journal.undo(slow);

    QUIETED(desk.loop);

    OUGHT(back->question()->concern == Question::Concern::trashless);

    back->answer(Answer::erase);
    QUIETED(desk.loop);

    OUGHT(!there(desk, "/work/c.txt"));
    SAME(journal.entry(0, 2).text, twa::said::journal::yes());
}

// The journal as its file keeps it reads back the same, the tags of an alteration with it, and
// records added later get ids of their own; a text that is not one changes nothing; past the most
// it keeps, the oldest records go. Kept in a file, it is written there after every change, the last
// state too when changes come while it writes.
TRIAL("Journal: written, read back, kept in its file, no more than the most") {
    Desk desk;

    furnish(desk);

    const tal::Port<tal::fs::Files> files{desk.memory};
    const auto queue = std::make_shared<Operations>();
    Journal journal{2};

    journal.follow(queue);
    journal.keep(files, Path{"/settings/twa/journal.log"});
    (void)queue->add(Operation::Kind::copy, files, {entry_of(desk, files, "/home/b.txt")}, Path{"/work"});
    QUIETED(desk.loop);
    desk.make_folder("/work/new");
    journal.note(Journal::Act::make, {Operation::Trace{Operation::Deed::made, {}, Path{"/work/new"}, {}, {}, {}}});
    QUIETED(desk.loop);
    (void)journal.undo(files);
    QUIETED(desk.loop);
    journal.note(Journal::Act::rename, {Operation::Trace{Operation::Deed::moved, Path{"/home/c.txt"}, Path{"/home/d.txt"}, {}, {}, {}}});
    journal.note(Journal::Act::rename, {Operation::Trace{Operation::Deed::moved, Path{"/home/d.txt"}, Path{"/home/c.txt"}, {}, {}, {}}});
    QUIETED(desk.loop);

    SAME(journal.records().size(), std::size_t{2});
    OUGHT(journal.records()[0].act == Journal::Act::rename);
    SAME(journal.entry(0, 1).text, twa::said::journal::rename("d.txt", "c.txt"));
    SAME(journal.entry(1, 1).text, twa::said::journal::rename("c.txt", "d.txt"));
    SAME(read_back(desk, "/settings/twa/journal.log", 2), journal.written());

    Journal read;

    OUGHT(read.read(journal.written()));
    SAME(read.written(), journal.written());
    OUGHT(read.records()[0].steps == journal.records()[0].steps);

    OUGHT(!read.read("{\"records\": [{\"id\": 1}]}"));
    OUGHT(!read.read("not json"));
    SAME(read.records().size(), std::size_t{2});

    read.note(Journal::Act::make, {Operation::Trace{Operation::Deed::made, {}, Path{"/work/other"}, {}, {}, {}}});

    SAME(read.records().size(), std::size_t{3});
    OUGHT(read.records()[2].id > read.records()[1].id && read.records()[1].id > read.records()[0].id);

    Operation::Trace tagged{Operation::Deed::altered, Path{"/home/a.mp3"}, Path{"/home/a.mp3"}, {}, {}, {}};
    Journal altered;
    Journal back;

    tagged.before.tags = tal::meta::Edit{};
    tagged.before.tags->title = "Przed";
    tagged.after.tags = tal::meta::Edit{};
    tagged.after.tags->title = "Po";
    altered.note(Journal::Act::alter, {tagged});

    OUGHT(back.read(altered.written()));
    OUGHT(back.records().size() == 1 && back.records()[0].steps.front().trace.before.tags == tagged.before.tags);
    OUGHT(back.records()[0].steps.front().trace.after.tags == tagged.after.tags);

    Journal kept;
    const tal::Port<tal::fs::Files> slow{desk.slow};

    kept.keep(slow, Path{"/settings/twa/kept.log"});
    kept.note(Journal::Act::make, {Operation::Trace{Operation::Deed::made, {}, Path{"/work/one"}, {}, {}, {}}});
    desk.slow->freeze();
    QUIETED(desk.loop);
    kept.note(Journal::Act::make, {Operation::Trace{Operation::Deed::made, {}, Path{"/work/two"}, {}, {}, {}}});
    desk.slow->thaw();
    QUIETED(desk.loop);

    SAME(read_back(desk, "/settings/twa/kept.log"), kept.written());

    Journal small{1};

    OUGHT(small.read(journal.written()));
    SAME(small.records().size(), std::size_t{1});
    OUGHT(small.records()[0].act == Journal::Act::rename);
}

// A journal a newer twa kept is read as far as it is understood and never written over, so that
// this twa drops nothing of it; read again from one of this version, it is kept as before.
TRIAL("Journal: a journal of a newer twa is read but not written over") {
    Desk desk;

    furnish(desk);

    const tal::Port<tal::fs::Files> files{desk.memory};
    const std::string newer = R"({"version": 2, "records": [], "more": {"x": 1}})";
    Journal journal;

    OUGHT(journal.written().starts_with(R"({"version":2})" "\n"));

    desk.make_folder("/settings");
    desk.make_folder("/settings/twa");
    desk.write_file("/settings/twa/journal.json", newer);

    OUGHT(journal.read(newer));
    OUGHT(journal.newer());

    journal.keep(files, Path{"/settings/twa/journal.json"});
    journal.note(Journal::Act::make, {Operation::Trace{Operation::Deed::made, {}, Path{"/work/one"}, {}, {}, {}}});
    QUIETED(desk.loop);

    SAME(text_of(desk, "/settings/twa/journal.json"), newer);
    SAME(journal.records().size(), std::size_t{1});

    OUGHT(journal.read(R"({"version": 1, "records": []})"));
    OUGHT(!journal.newer());

    journal.note(Journal::Act::make, {Operation::Trace{Operation::Deed::made, {}, Path{"/work/two"}, {}, {}, {}}});
    QUIETED(desk.loop);

    SAME(text_of(desk, "/settings/twa/journal.json"), journal.written());
}

// D. Kept as a log: the first change writes it whole, a record noted after is a line added at its
// end, and a record changed is written again, the last line of it counting when read back; a last
// line cut short by a write broken off is passed; past twice its records (and a few) the log is
// written whole again, folded, so that it stays near the size of what it keeps.
TRIAL("Journal: kept as a log, a change added at its end, folded when it grew") {
    Desk desk;

    furnish(desk);

    const tal::Port<tal::fs::Files> files{desk.memory};
    const auto lines = [&desk] {
        const std::string text = text_of(desk, "/settings/twa/journal.log");

        return static_cast<std::size_t>(std::count(text.begin(), text.end(), '\n'));
    };
    Journal journal{4};

    journal.keep(files, Path{"/settings/twa/journal.log"});
    journal.note(Journal::Act::make, {Operation::Trace{Operation::Deed::made, {}, Path{"/work/one"}, {}, {}, {}}});
    QUIETED(desk.loop);

    SAME(text_of(desk, "/settings/twa/journal.log"), journal.written());

    journal.note(Journal::Act::make, {Operation::Trace{Operation::Deed::made, {}, Path{"/work/two"}, {}, {}, {}}});
    QUIETED(desk.loop);

    SAME(lines(), std::size_t{3});
    SAME(read_back(desk, "/settings/twa/journal.log", 4), journal.written());

    journal.note_forgotten("\\\\nas\\filmy");
    QUIETED(desk.loop);

    const auto queue = std::make_shared<Operations>();

    journal.follow(queue);
    OUGHT(journal.undo(files) == nullptr);
    QUIETED(desk.loop);

    SAME(lines(), std::size_t{5});
    SAME(read_back(desk, "/settings/twa/journal.log", 4), journal.written());
    OUGHT(journal.records().back().restored);

    const std::string whole = text_of(desk, "/settings/twa/journal.log");
    Journal broken{4};

    OUGHT(broken.read(whole + R"({"id":99,"act":)"));
    SAME(broken.written(), journal.written());
    OUGHT(!broken.read(R"({"version":2})" "\n" R"({"id":)" "\n" + whole.substr(whole.find('\n') + 1)));

    for (int at = 0; at < 40; ++at) {
        journal.note(Journal::Act::make, {Operation::Trace{Operation::Deed::made, {}, Path{"/work/" + std::to_string(at)}, {}, {}, {}}});
        QUIETED(desk.loop);
    }

    OUGHT(lines() <= std::size_t{2 * 4 + 16 + 1});
    SAME(read_back(desk, "/settings/twa/journal.log", 4), journal.written());
}

// A step holds what was altered only when something was: an operation has thousands of steps, most
// of them copies and moves. A copy of a step has its own, the same as the first until changed.
TRIAL("Journal: a step without alterations is small, one with them copied whole") {
    OUGHT(sizeof(Operation::Trace) <= 512);

    Operation::Trace first{Operation::Deed::altered, Path{"/home/a.mp3"}, {}, {}, {}, {}};

    OUGHT(!first.before.tags && first.before.tags == first.after.tags);

    first.before.tags = tal::meta::Edit{};
    first.before.tags->title = "Przed";

    Operation::Trace second = first;

    OUGHT(second == first);
    second.before.tags->title = "Po";
    OUGHT(second != first);
    SAME(first.before.tags->title, std::optional<std::string>{"Przed"});

    const Operation::Trace third = std::move(second);

    SAME(third.before.tags->title, std::optional<std::string>{"Po"});
}
