#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "tal/elevation.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "tal/testing.hpp"

#include "backedfiles.hpp"
#include "desk.hpp"
#include "history.hpp"
#include "item.hpp"
#include "journal.hpp"
#include "library.hpp"
#include "operations.hpp"
#include "said.hpp"
#include "stepping.hpp"
#include "trashledger.hpp"

// "As administrator" in the trash and in a library: a disk that refuses the person in the folders
// of the system, and a helper that may change them. Thrown away, given back, replaced, undone, come
// in, cut short and finished or taken back: each asks once, goes with the helper once agreed to,
// and leaves everything as it was when it is not. What goes along with the steps (the log, the
// ledger, the history) is written by the person where they may, else by the helper, and never asks.

namespace {

using tal::Path;
using twa::Answer;
using twa::BackedFiles;
using twa::Operation;
using twa::Operations;
using twa::Question;
using twa::Stage;
using twa::trial::Desk;

// A desk whose folder /etc (or any other in `guarded`) takes no change of the person's, its queue
// lifted through a helper of its own over the same disk.
struct Guarded {
    explicit Guarded(std::string folder) {
        desk.make_folder("/etc");
        desk.write_file("/etc/hosts", "old");
        desk.write_file("/etc/passwd", "p");
        desk.make_folder("/home");
        desk.write_file("/home/hosts", "new");
        desk.slow->guarded = {std::move(folder)};
        queue->set_elevation(tal::Port<tal::fs::Elevation>{elevation});
    }

    // Lets everything under way go as far as it can.
    void settle() { QUIETED(desk.loop); }

    // The entry at `where`.
    [[nodiscard]] tal::fs::Entry entry(const char* where) { return tal::wait(desk.loop, desk.memory->look(Path{where})).value(); }

    // Whether something stands at `where`.
    [[nodiscard]] bool there(const Path& where) { return tal::wait(desk.loop, desk.memory->look(where)).has_value(); }

    // What the file at `where` holds; nothing for one not there.
    [[nodiscard]] std::string text(const char* where) {
        const std::optional<tal::Bytes> got = tal::wait(desk.loop, desk.memory->read(Path{where}));

        return got ? tal::text::of(*got) : std::string{};
    }

    // Whether `one` asks about a refusal, "As administrator" offered first.
    [[nodiscard]] static bool offers(const Operation& one) {
        return one.question().has_value() && one.question()->concern == Question::Concern::trouble && one.question()->offered.front() == Answer::elevate;
    }

    Desk desk;
    std::shared_ptr<twa::trial::Slow> lent = std::make_shared<twa::trial::Slow>(desk.memory);
    std::shared_ptr<tal::fs::ScriptedElevation> elevation = std::make_shared<tal::fs::ScriptedElevation>(lent);
    tal::Port<tal::fs::Files> files{desk.slow};
    std::shared_ptr<Operations> queue = std::make_shared<Operations>();
};

}

// The files of the person backed by the helper: refused, a change fails while no helper runs, and
// never starts one; once it runs the change goes by it, a file made exclusively too; what the
// person may do themselves never goes by it, and a trouble of another kind passes as it is.
TRIAL("Backed files: the helper steps in only where refused, only while it runs") {
    Guarded one{"/etc"};
    Desk& desk = one.desk;
    const auto backed = std::make_shared<BackedFiles>(one.files, tal::Port<tal::fs::Elevation>{one.elevation});
    const auto refused = [&desk](tal::Task<void> doing) -> std::optional<tal::Kind> {
        try {
            tal::wait(desk.loop, std::move(doing));
        } catch (const tal::Trouble& why) {
            return why.kind();
        }

        return std::nullopt;
    };

    OUGHT(refused(backed->write(Path{"/etc/hosts"}, tal::bytes("x"))) == tal::Kind::denied);
    SAME(one.elevation->started, std::size_t{0});

    (void)tal::wait(desk.loop, one.elevation->files());
    one.lent->guarded = {"/home"};

    OUGHT(!refused(backed->write(Path{"/etc/hosts"}, tal::bytes("x"))));
    SAME(one.text("/etc/hosts"), std::string{"x"});
    OUGHT(!refused(backed->write(Path{"/home/hosts"}, tal::bytes("y"))));
    SAME(one.text("/home/hosts"), std::string{"y"});
    OUGHT(!refused(backed->move(Path{"/etc/hosts"}, Path{"/etc/hosts.bak"})));
    OUGHT(refused(backed->move(Path{"/etc/hosts.bak"}, Path{"/etc/passwd"})) == tal::Kind::exists);

    tal::fs::File made = tal::wait(desk.loop, backed->open(Path{"/etc/1.json"}, tal::fs::Mode::exclusive));

    tal::wait(desk.loop, made.write(0, tal::bytes("{}")));
    made.close();

    SAME(one.text("/etc/1.json"), std::string{"{}"});

    one.elevation->end();

    OUGHT(refused(backed->remove(Path{"/etc/1.json"})) == tal::Kind::denied);
    SAME(one.elevation->started, std::size_t{1});
}

// Del where the person may change nothing asks, "As administrator" first: chosen for the rest too,
// both entries go into the trash, the helper started once. Undone, they come back there with a
// question of their own; given back from the trash, likewise. Refused in the system's window, the
// question comes again; skipped, the entry stays.
TRIAL("As administrator: into the trash and back") {
    Guarded one{"/etc"};
    const std::shared_ptr<Operation> away = one.queue->add(Operation::Kind::trash, one.files, {one.entry("/etc/hosts"), one.entry("/etc/passwd")});

    one.settle();

    OUGHT(Guarded::offers(*away));
    SAME(away->question()->trouble, twa::said::operations::no_rights_lift("/etc"));

    one.elevation->refusal = tal::Trouble{tal::Kind::refused, "No."};
    away->answer(Answer::elevate);
    one.settle();

    OUGHT(Guarded::offers(*away) && one.there(Path{"/etc/hosts"}));
    SAME(away->question()->trouble, twa::said::operations::lift_refused());

    one.elevation->refusal.reset();
    away->answer(Answer::elevate, true);
    one.settle();

    OUGHT(away->stage() == Stage::done);
    OUGHT(!one.there(Path{"/etc/hosts"}) && !one.there(Path{"/etc/passwd"}));
    SAME(one.desk.memory->trashed().size(), std::size_t{2});
    SAME(one.elevation->started, std::size_t{1});

    const std::shared_ptr<Operation> undoing = one.queue->replay(Operation::Kind::undo, one.files, {away->traces()[1]}, "undo");

    one.settle();

    OUGHT(Guarded::offers(*undoing));

    undoing->answer(Answer::elevate);
    one.settle();

    OUGHT(undoing->stage() == Stage::done && one.there(Path{"/etc/passwd"}));

    const std::vector<tal::fs::Binned> held = tal::wait(one.desk.loop, one.files->binned());

    SAME(held.size(), std::size_t{1});

    const std::shared_ptr<Operation> back = one.queue->add(Operation::Kind::restore, one.files, held);

    one.settle();

    OUGHT(Guarded::offers(*back));

    back->answer(Answer::elevate);
    one.settle();

    OUGHT(back->stage() == Stage::done);
    SAME(one.text("/etc/hosts"), std::string{"old"});
    OUGHT(one.desk.memory->trashed().empty());

    const std::shared_ptr<Operation> kept = one.queue->add(Operation::Kind::trash, one.files, {one.entry("/etc/hosts")});

    one.settle();
    kept->answer(Answer::skip);
    one.settle();

    OUGHT(kept->stage() == Stage::done && one.there(Path{"/etc/hosts"}));
    SAME(kept->skipped(), std::vector<Path>{Path{"/etc/hosts"}});
}

// A file replaced where the person may change nothing: one question, about the file that is to go,
// and with the rights given the old version lies in the trash and the new one in its place, the
// trash asked for nothing more; undone, the old one is back. Skipped or stopped, the old version
// stays, never replaced for good.
TRIAL("As administrator: a replaced file goes into the trash") {
    Guarded one{"/etc"};

    for (const Answer refusing : {Answer::skip, Answer::abort}) {
        const std::shared_ptr<Operation> left = one.queue->add(Operation::Kind::copy, one.files, {one.entry("/home/hosts")}, Path{"/etc"});

        one.settle();
        left->answer(Answer::replace);
        one.settle();

        OUGHT(Guarded::offers(*left));

        left->answer(refusing);
        one.settle();

        OUGHT(left->stage() == (refusing == Answer::skip ? Stage::done : Stage::failed));
        SAME(one.text("/etc/hosts"), std::string{"old"});
        SAME(left->troubles().size(), std::size_t{1});
    }

    const std::shared_ptr<Operation> copy = one.queue->add(Operation::Kind::copy, one.files, {one.entry("/home/hosts")}, Path{"/etc"});

    one.settle();
    copy->answer(Answer::replace);
    one.settle();
    copy->answer(Answer::elevate);
    one.settle();

    OUGHT(copy->stage() == Stage::done);
    SAME(one.text("/etc/hosts"), std::string{"new"});
    SAME(one.desk.memory->trashed(), std::vector<Path>{Path{"/etc/hosts"}});
    SAME(copy->traces().size(), std::size_t{2});

    const std::shared_ptr<Operation> undoing = one.queue->replay(Operation::Kind::undo, one.files, copy->traces(), "undo");

    one.settle();
    undoing->answer(Answer::elevate, true);
    one.settle();

    OUGHT(undoing->stage() == Stage::done);
    SAME(one.text("/etc/hosts"), std::string{"old"});

    // Without a way to those rights the file stands as it did, the refusal said plainly.
    one.elevation->end();
    one.elevation->possible = false;

    const std::shared_ptr<Operation> plain = one.queue->add(Operation::Kind::copy, one.files, {one.entry("/home/hosts")}, Path{"/etc"});

    one.settle();
    plain->answer(Answer::replace);
    one.settle();

    OUGHT(plain->question()->offered == (std::vector<Answer>{Answer::retry, Answer::skip, Answer::abort}));
    SAME(plain->question()->trouble, twa::said::operations::no_rights("/etc"));

    plain->answer(Answer::skip);
    one.settle();

    SAME(one.text("/etc/hosts"), std::string{"old"});
}

// A copy into a folder not there yet makes it, asking for the rights when it is refused; stopped at
// that question, the copy fails and says why.
TRIAL("As administrator: the folder a copy goes into") {
    Guarded one{"/etc"};

    for (const Answer chosen : {Answer::abort, Answer::elevate}) {
        const std::shared_ptr<Operation> copy = one.queue->add(Operation::Kind::copy, one.files, {one.entry("/home/hosts")}, Path{"/etc/nowy"});

        one.settle();

        OUGHT(copy->question()->offered == (std::vector<Answer>{Answer::elevate, Answer::abort}));

        copy->answer(chosen, true);
        one.settle();

        OUGHT(copy->stage() == (chosen == Answer::elevate ? Stage::done : Stage::failed));
        SAME(one.there(Path{"/etc/nowy/hosts"}), chosen == Answer::elevate);
    }
}

namespace {

// A library of films at /Filmy that only the helper may change, and what waits to come in.
struct Shelved : Guarded {
    Shelved() : Guarded("/Filmy") {
        desk.make_folder("/Filmy");
        tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, twa::Library{}));
        desk.make_folder("/Filmy/Heat (1995)");
        desk.write_file("/Filmy/Heat (1995)/Heat (1995).mkv", "old");
        desk.write_file("/home/Heat.mkv", "heat");
        desk.write_file("/home/Heat.srt", "subs");
    }

    // The film of `/home` coming in, moved, with its subtitles; the one there is put aside first,
    // into the library's trash.
    [[nodiscard]] Operation::Shelving coming() {
        Operation::Shelving made;

        made.before.push_back(Operation::Trace{Operation::Deed::made, {}, twa::library_trash(Path{"/Filmy"}), {}, {}, {}});
        made.before.push_back(Operation::Trace{Operation::Deed::moved, Path{"/Filmy/Heat (1995)/Heat (1995).mkv"}, aside, {}, {}, {}});
        made.placings.push_back(Operation::Placing{entry("/home/Heat.mkv"), Path{"/Filmy/Heat (1995)/Heat (1995).mkv"}});
        made.placings.push_back(Operation::Placing{entry("/home/Heat.srt"), Path{"/Filmy/Heat (1995)/Heat (1995).srt"}});
        made.library = "Filmy";
        made.root = Path{"/Filmy"};

        return made;
    }

    // The film coming in, agreed to for all its steps, cut short as by a power cut once it stands
    // in its place, the subtitles still to come: the disk of the helper let on a step at a time,
    // then the queue gone.
    void cut_short() {
        const std::shared_ptr<Operation> one = queue->shelve(Operation::Kind::move, files, coming());

        settle();
        lent->freeze();
        one->answer(Answer::elevate, true);

        for (int turns = 0; turns < 60 && text("/Filmy/Heat (1995)/Heat (1995).mkv") != "heat"; ++turns) {
            settle();
            lent->thaw();
            lent->freeze();
        }

        queue = std::make_shared<Operations>();
        queue->set_elevation(tal::Port<tal::fs::Elevation>{elevation});
        lent->thaw();
        settle();
    }

    // What the log in the library says of a coming in cut short, or none.
    [[nodiscard]] std::optional<twa::TidyLog> log() { return tal::wait(desk.loop, twa::pending_tidy(files, Path{"/Filmy"})); }

    Path aside = twa::library_trash(Path{"/Filmy"}) / "2026-12-20 10.00.00 Heat (1995).mkv";
};

}

// A coming in into a library the person may not change asks at its first step; agreed to for the
// rest, all of it goes, the film there was lying in the library's trash with the ledger telling
// where it came from, and no log left behind. Stopped at that question, nothing has changed.
TRIAL("As administrator: coming into a library") {
    Shelved one;
    const std::shared_ptr<Operation> stopped = one.queue->shelve(Operation::Kind::move, one.files, one.coming());

    one.settle();

    OUGHT(Guarded::offers(*stopped));

    stopped->answer(Answer::abort);
    one.settle();

    OUGHT(stopped->stage() == Stage::failed && one.there(Path{"/home/Heat.mkv"}));
    SAME(one.text("/Filmy/Heat (1995)/Heat (1995).mkv"), std::string{"old"});
    OUGHT(!one.log().has_value());

    const std::shared_ptr<Operation> coming = one.queue->shelve(Operation::Kind::move, one.files, one.coming());

    one.settle();
    coming->answer(Answer::elevate, true);
    one.settle();

    OUGHT(coming->stage() == Stage::done);
    SAME(one.text("/Filmy/Heat (1995)/Heat (1995).mkv"), std::string{"heat"});
    OUGHT(one.there(Path{"/Filmy/Heat (1995)/Heat (1995).srt"}) && !one.there(Path{"/home/Heat.mkv"}));
    OUGHT(!one.log().has_value());

    const std::vector<tal::fs::Binned> held = tal::wait(one.desk.loop, twa::held_aside(one.files, Path{"/Filmy"}));

    OUGHT(held.size() == 1 && held.front().trashed.from == Path{"/Filmy/Heat (1995)/Heat (1995).mkv"});
}

// Cut short once agreed to, the coming in left its log in the library, written by the helper: it is
// finished, or taken back, by an operation that asks for the rights once more.
TRIAL("As administrator: a coming in cut short finished and taken back") {
    for (const Operation::Kind kind : {Operation::Kind::finish, Operation::Kind::take_back}) {
        Shelved one;

        one.cut_short();

        const std::optional<twa::TidyLog> log = one.log();

        OUGHT(log.has_value() && log->done() < log->steps.size());

        if (!log) return;

        const std::shared_ptr<Operation> going = one.queue->finish(kind, one.files, Path{"/Filmy"}, std::make_shared<twa::TidyLog>(*log));

        one.settle();

        OUGHT(Guarded::offers(*going));

        going->answer(Answer::elevate, true);
        one.settle();

        OUGHT(going->stage() == Stage::done);
        OUGHT(!one.log().has_value());

        const bool finished = kind == Operation::Kind::finish;

        SAME(one.text("/Filmy/Heat (1995)/Heat (1995).mkv"), std::string{finished ? "heat" : "old"});
        OUGHT(one.there(Path{"/Filmy/Heat (1995)/Heat (1995).srt"}) == finished);
        OUGHT(one.there(Path{"/home/Heat.srt"}) != finished);
        OUGHT(one.there(one.aside) == finished);
    }
}

// The history of a library only the helper may change is written while it runs, a file made
// exclusively for each entry, and passes in silence when it does not.
TRIAL("As administrator: the history of a library") {
    Shelved one;
    const tal::Port<tal::fs::Files> backed{std::make_shared<BackedFiles>(one.files, tal::Port<tal::fs::Elevation>{one.elevation})};
    const auto journal = std::make_shared<twa::Journal>();
    twa::Chronicle chronicle{backed};

    journal->follow(one.queue);
    chronicle.follow(journal);

    const std::shared_ptr<Operation> coming = one.queue->shelve(Operation::Kind::move, one.files, one.coming());

    one.settle();
    coming->answer(Answer::elevate, true);
    UNTIL(one.desk.loop, coming->finished() && !chronicle.writing());

    SAME(tal::wait(one.desk.loop, twa::chronicle_of(one.files, Path{"/Filmy"})).size(), std::size_t{1});
}
