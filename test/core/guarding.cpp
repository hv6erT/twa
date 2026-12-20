#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

#include "tal/elevation.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "operations.hpp"
#include "said.hpp"

// Protected files in the queue: a file read-only or of the system asked about before it is erased
// for good or replaced in place, its read-only mark taken away on Yes and the answer kept for the
// rest when told; a folder refused for the read-only files in it asked about once and erased; the
// trash asks nothing. A refusal is said as the person can act on it: a medium that takes no
// writing, or an account without the right to change the folder, then offering the rights of an
// administrator.

namespace {

using tal::Path;
using twa::Answer;
using twa::Operation;
using twa::Operations;
using twa::Question;
using twa::Stage;
using twa::trial::Desk;

// A home of three files, one of them read-only and one of the system, and a folder with a read-only
// file inside.
void furnish(Desk& desk) {
    desk.write_file("/home/plain.txt", "p");
    desk.write_file("/home/locked.txt", "l");
    desk.write_file("/home/system.sys", "s");
    desk.make_folder("/home/Stary");
    desk.write_file("/home/Stary/zapis.txt", "z");
    desk.write_file("/home/Stary/wolny.txt", "w");
    desk.make_folder("/work");

    for (const auto& [where, readonly, system] : {std::tuple{"/home/locked.txt", true, false}, std::tuple{"/home/system.sys", false, true}, std::tuple{"/home/Stary/zapis.txt", true, false}}) {
        tal::fs::Attributes marked;

        marked.readonly = readonly;
        marked.system = system;
        tal::wait(desk.loop, desk.memory->change(Path{where}, tal::fs::Changing{marked, std::nullopt, std::nullopt}));
    }
}

// The entry at `where` on `files`.
tal::fs::Entry entry_of(Desk& desk, const tal::Port<tal::fs::Files>& files, const char* where) { return tal::wait(desk.loop, files->look(Path{where})).value(); }

// Whether something stands at `where` on the disk of `desk`.
bool there(Desk& desk, const char* where) { return tal::wait(desk.loop, desk.memory->look(Path{where})).has_value(); }

}

// Erasing for good asks first about a read-only file and about a system one, the plain file going
// at once; Erase on the first takes its read-only mark away and erases it (the disk refuses a
// read-only file, as Windows does), "for the rest" answers the system file too. Skip leaves one.
TRIAL("Protected files: erasing a read-only or system file asks first") {
    Desk desk;

    furnish(desk);
    desk.slow->fastening = true;

    const tal::Port<tal::fs::Files> files{desk.slow};
    Operations queue;
    const std::shared_ptr<Operation> erase = queue.add(Operation::Kind::erase, files,
                                                       {entry_of(desk, files, "/home/plain.txt"), entry_of(desk, files, "/home/locked.txt"), entry_of(desk, files, "/home/system.sys")});

    QUIETED(desk.loop);

    OUGHT(!there(desk, "/home/plain.txt"));
    OUGHT(erase->question().has_value());
    OUGHT(erase->question()->concern == Question::Concern::readonly);
    OUGHT(erase->question()->offered == (std::vector<Answer>{Answer::erase, Answer::skip, Answer::abort}));
    SAME(erase->question()->trouble, twa::said::forms::readonly::erase());

    erase->answer(Answer::erase, true);
    QUIETED(desk.loop);

    OUGHT(erase->stage() == Stage::done);
    OUGHT(!there(desk, "/home/locked.txt"));
    OUGHT(!there(desk, "/home/system.sys"));

    desk.write_file("/home/again.txt", "a");

    tal::fs::Attributes marked;

    marked.readonly = true;
    tal::wait(desk.loop, desk.memory->change(Path{"/home/again.txt"}, tal::fs::Changing{marked, std::nullopt, std::nullopt}));

    const std::shared_ptr<Operation> spare = queue.add(Operation::Kind::erase, files, {entry_of(desk, files, "/home/again.txt")});

    QUIETED(desk.loop);

    SAME(spare->question()->trouble, twa::said::forms::readonly::erase());

    spare->answer(Answer::skip);
    QUIETED(desk.loop);

    OUGHT(spare->stage() == Stage::done);
    OUGHT(there(desk, "/home/again.txt"));
    SAME(spare->skipped().size(), std::size_t{1});
}

// A folder the disk will not erase for a read-only file inside: asked once with how many there are,
// Erase frees them and the folder goes. The trash asks nothing about a read-only file.
TRIAL("Protected files: a folder with read-only files inside, the trash") {
    Desk desk;

    furnish(desk);
    desk.slow->fastening = true;

    const tal::Port<tal::fs::Files> files{desk.slow};
    Operations queue;
    const std::shared_ptr<Operation> erase = queue.add(Operation::Kind::erase, files, {entry_of(desk, files, "/home/Stary")});

    QUIETED(desk.loop);

    OUGHT(erase->question().has_value() && erase->question()->concern == Question::Concern::readonly);
    SAME(erase->question()->trouble, twa::said::forms::readonly::inside(1, "1"));

    erase->answer(Answer::erase);
    QUIETED(desk.loop);

    OUGHT(erase->stage() == Stage::done);
    OUGHT(!there(desk, "/home/Stary"));

    const std::shared_ptr<Operation> trash = queue.add(Operation::Kind::trash, files, {entry_of(desk, files, "/home/locked.txt")});

    QUIETED(desk.loop);

    OUGHT(trash->stage() == Stage::done);
    OUGHT(!there(desk, "/home/locked.txt"));
}

// Replacing a read-only file in place (no trash to put it aside in) asks first; Replace takes its
// mark away and copies over it.
TRIAL("Protected files: replacing a read-only file in place asks first") {
    Desk desk;

    furnish(desk);
    desk.write_file("/work/locked.txt", "new");
    desk.slow->trashless = true;

    const tal::Port<tal::fs::Files> files{desk.slow};
    Operations queue;
    const std::shared_ptr<Operation> copy = queue.add(Operation::Kind::copy, files, {entry_of(desk, files, "/work/locked.txt")}, Path{"/home"});

    QUIETED(desk.loop);

    OUGHT(copy->question().has_value() && copy->question()->concern == Question::Concern::clash);

    copy->answer(Answer::replace);
    QUIETED(desk.loop);

    OUGHT(copy->question().has_value() && copy->question()->concern == Question::Concern::readonly);
    SAME(copy->question()->trouble, twa::said::forms::readonly::replace());

    copy->answer(Answer::replace);
    QUIETED(desk.loop);

    OUGHT(copy->stage() == Stage::done);
    SAME(tal::text::of(tal::wait(desk.loop, desk.memory->read(Path{"/home/locked.txt"})).value()), std::string{"new"});
    OUGHT(!entry_of(desk, files, "/home/locked.txt").attributes.readonly);
}

// A refusal says why as the person can act on it: an account without the right to change the
// folder, or a medium that takes no writing.
TRIAL("Protected files: a refusal said for the account or for the medium") {
    Desk desk;

    furnish(desk);
    desk.make_folder("/media/karta");
    desk.write_file("/media/karta/IMG_2041.jpg", "j");
    desk.slow->guarded = {"/home", "/media/karta"};
    desk.slow->added.push_back(tal::fs::Volume{Path{"/media/karta"}, "", "Karta", "fat", false, true, 1000, 250, true, true});

    const tal::Port<tal::fs::Files> files{desk.slow};
    const auto elevation = std::make_shared<tal::fs::ScriptedElevation>(desk.memory);
    Operations queue;

    elevation->possible = false;
    queue.set_elevation(tal::Port<tal::fs::Elevation>{elevation});

    const std::shared_ptr<Operation> erase = queue.add(Operation::Kind::erase, files, {entry_of(desk, files, "/home/plain.txt")});

    QUIETED(desk.loop);

    OUGHT(erase->question().has_value() && erase->question()->concern == Question::Concern::trouble);
    SAME(erase->question()->trouble, twa::said::operations::no_rights("/home"));

    erase->answer(Answer::skip);
    QUIETED(desk.loop);

    const std::shared_ptr<Operation> card = queue.add(Operation::Kind::erase, files, {entry_of(desk, files, "/media/karta/IMG_2041.jpg")});

    QUIETED(desk.loop);

    SAME(card->question()->trouble, twa::said::operations::write_protected("/media/karta"));

    const std::shared_ptr<Operation> copy = queue.add(Operation::Kind::copy, files, {entry_of(desk, files, "/work")}, Path{"/home"});

    QUIETED(desk.loop);

    OUGHT(copy->question().has_value());
    SAME(copy->question()->trouble, twa::said::operations::no_rights("/home"));
}

// Refused for want of rights, the queue offers "As administrator" first: chosen, the helper starts
// once (the system asks) and the step is done with its files; "the same for the next refusals"
// does the next ones too, without asking. Refused in the system's window, the question comes again
// saying so. Without a way to those rights, or in the trash, there is no such answer.
TRIAL("Protected files: As administrator in the queue") {
    Desk desk;

    furnish(desk);
    desk.write_file("/work/new.txt", "n");
    desk.slow->guarded = {"/home"};

    const auto elevation = std::make_shared<tal::fs::ScriptedElevation>(desk.memory);
    const tal::Port<tal::fs::Files> files{desk.slow};
    Operations queue;

    queue.set_elevation(tal::Port<tal::fs::Elevation>{elevation});

    const std::shared_ptr<Operation> erase = queue.add(Operation::Kind::erase, files, {entry_of(desk, files, "/home/plain.txt")});

    QUIETED(desk.loop);

    OUGHT(erase->question().has_value() && erase->question()->concern == Question::Concern::trouble);
    OUGHT(erase->question()->offered == (std::vector<Answer>{Answer::elevate, Answer::retry, Answer::skip, Answer::abort}));
    SAME(erase->question()->trouble, twa::said::operations::no_rights_lift("/home"));

    erase->answer(Answer::elevate);
    QUIETED(desk.loop);

    OUGHT(erase->stage() == Stage::done);
    OUGHT(!there(desk, "/home/plain.txt"));
    SAME(elevation->started, std::size_t{1});

    const std::shared_ptr<Operation> copy = queue.add(Operation::Kind::copy, files, {entry_of(desk, files, "/work/new.txt"), entry_of(desk, files, "/work")}, Path{"/home"});

    QUIETED(desk.loop);

    copy->answer(Answer::elevate, true);
    QUIETED(desk.loop);

    OUGHT(copy->stage() == Stage::done);
    OUGHT(there(desk, "/home/new.txt"));
    OUGHT(there(desk, "/home/work/new.txt"));
    SAME(elevation->started, std::size_t{1});

    elevation->end();
    elevation->refusal = tal::Trouble{tal::Kind::refused, "No."};

    const std::shared_ptr<Operation> refused = queue.add(Operation::Kind::erase, files, {entry_of(desk, files, "/home/Stary/wolny.txt")});

    QUIETED(desk.loop);

    refused->answer(Answer::elevate);
    QUIETED(desk.loop);

    OUGHT(refused->question().has_value());
    SAME(refused->question()->trouble, twa::said::operations::lift_refused());
    OUGHT(refused->question()->offered.front() == Answer::elevate);

    refused->answer(Answer::skip);
    QUIETED(desk.loop);

    OUGHT(there(desk, "/home/Stary/wolny.txt"));

    elevation->possible = false;

    const std::shared_ptr<Operation> plain = queue.add(Operation::Kind::erase, files, {entry_of(desk, files, "/home/Stary/wolny.txt")});

    QUIETED(desk.loop);

    OUGHT(plain->question()->offered == (std::vector<Answer>{Answer::retry, Answer::skip, Answer::abort}));
    SAME(plain->question()->trouble, twa::said::operations::no_rights("/home/Stary"));

    plain->answer(Answer::skip);
    elevation->possible = true;

    const std::shared_ptr<Operation> trash = queue.add(Operation::Kind::trash, files, {entry_of(desk, files, "/home/Stary/wolny.txt")});

    QUIETED(desk.loop);

    OUGHT(trash->question().has_value());
    OUGHT(std::find(trash->question()->offered.begin(), trash->question()->offered.end(), Answer::elevate) == trash->question()->offered.end());

    trash->answer(Answer::abort);
    QUIETED(desk.loop);
}
