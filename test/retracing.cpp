#include "twa/history.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <variant>
#include <vector>

#include "talcite/field.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/modals.hpp"
#include "twa/clashdialog.hpp"
#include "twa/codecs.hpp"
#include "twa/panels.hpp"
#include "twa/settings.hpp"

#include "deeds.hpp"
#include "facets.hpp"
#include "prompts.hpp"
#include "shelfwords.hpp"

#include "librarymenu.hpp"
#include "proving.hpp"
#include "stage.hpp"

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

// Writes a file with the given text, making the folders above it.
void put(const stdfs::path& where, const std::string& text) {
    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream out{where, std::ios::binary};

    out << text;
}

// The panels' history at `root`, as the program keeps it.
History kept_at(const stdfs::path& root) { return History{root, twa::codecs::json()}; }

// The entries of the panels' history at `root`, once the last one has closed and the queue of the
// panels `one` has let go of its job: an entry closes in the background after its operation ends,
// and the job ends after that; Ctrl+Z or Ctrl+Y pressed in between finds the history busy.
std::vector<Entry> closed_at(talcite::Loop& loop, const twa::ui::Panels& one, const stdfs::path& root, std::size_t many) {
    std::vector<Entry> made;

    (void)awaited(loop, [&made, &one, &root, many] {
        made = kept_at(root).entries().get();

        if (made.size() != many || one.hauling()) return false;

        for (const Entry& each : made)
            if (!each.finished) return false;

        return true;
    });

    return made;
}

// The panel stands in `folder` and its rows are read.
bool stood(talcite::Loop& loop, twa::ui::Panels& one, const std::shared_ptr<twa::ui::Panel>& side, const stdfs::path& folder) {
    one.visit(side, folder);

    return awaited(loop, [&side, &folder] { return side->where() == folder && !side->entries().empty(); });
}

// Puts the cursor of the panel on the entry with the given name.
bool pointed(const std::shared_ptr<twa::ui::Panel>& side, const std::string& name) {
    const std::vector<talcite::fs::Entry> shown = side->entries();

    for (std::size_t at = 0; at < shown.size(); ++at) {
        if (talcite::fs::to_string(shown[at].where.filename()) != name) continue;

        side->table()->which(at);

        return true;
    }

    return false;
}

// The first field of a window, depth first.
talcite::ui::Field* field_of(talcite::ui::Node& under) {
    if (auto* field = dynamic_cast<talcite::ui::Field*>(&under)) return field;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Field* found = field_of(*under.children()[at])) return found;

    return nullptr;
}

}

// A logbook writes its intents and outcomes into one entry of the history: a done step with what
// came about, a refused one among the missed items with its reason. Closing ends the entry.
TRIAL("Panel history: a logbook writes the steps done and the steps refused into one entry") {
    const stdfs::path root = nooked("twa-dziennik-wpis");

    const std::shared_ptr<Logbook> book = Logbook::opened(kept_at(root), Cause::copy, 2).get();

    const std::optional<Address> first = book->intended(0, Copied{"/a/x.mkv", "/b/x.mkv", {}, false}).get();
    const std::optional<Address> second = book->intended(1, Copied{"/a/y.mkv", "/b/y.mkv", {}, false}).get();

    ought(first.has_value());
    ought(second.has_value());

    book->done(first, Copied{"/a/x.mkv", "/b/x.mkv", {Piece{{}, 5, std::chrono::sys_seconds{std::chrono::seconds{1000}}, false}}, true}).get();
    book->missed(second, Missed{"/b/y.mkv", Amiss::refused, "nie wolno"}).get();
    book->closed(Ended::done).get();

    const std::vector<Entry> all = kept_at(root).entries().get();

    same(all.size(), std::size_t{1});

    if (all.size() != 1) return;

    const Entry& one = all.front();

    ought(one.finished);
    ought(one.cause == Cause::copy);
    same(one.steps.size(), std::size_t{1});
    same(one.missed.size(), std::size_t{1});

    if (one.steps.size() != 1 || one.missed.size() != 1) return;

    const auto* copied = std::get_if<Copied>(&one.steps.front());

    ought(copied != nullptr);

    if (copied != nullptr) {
        same(copied->origin, stdfs::path{"/a/x.mkv"}.make_preferred());
        same(copied->at, stdfs::path{"/b/x.mkv"}.make_preferred());
        ought(copied->replaced);
        same(copied->pieces.size(), std::size_t{1});
    }

    same(one.missed.front().detail, std::string{"nie wolno"});
}

// An operation in which nothing came about leaves no entry: a copy refused at once, a job aborted
// before its first step.
TRIAL("Panel history: an operation in which nothing came about leaves no entry") {
    const stdfs::path root = nooked("twa-dziennik-pusty");

    const std::shared_ptr<Logbook> book = Logbook::opened(kept_at(root), Cause::move, 1).get();

    book->closed(Ended::aborted).get();

    ought(kept_at(root).entries().get().empty());
}

// The steps of the panels go into the file and come back as they went in: a copy with its pieces
// (a folder with a file under it), a copy taken away again, and each of the changes from Info.
TRIAL("Panel history: copies, erased copies and changes from Info come back from the file as they went in") {
    const stdfs::path root = nooked("twa-dziennik-zapis");

    const std::chrono::sys_seconds then{std::chrono::seconds{1'700'000'000}};

    const std::vector<Step> wanted{
        Copied{"/a/Heat", "/b/Heat", {Piece{{}, 0, then, true}, Piece{"Heat.mkv", 123, then, false}}, false},
        Erased{"/b/Heat", "/a/Heat", {Piece{{}, 0, then, true}}},
        Altered{"/b/plik.txt", Facet::time, 1'600'000'000, 1'700'000'000},
        Altered{"/b/plik.txt", Facet::rights, 0644, 0600},
        Altered{"/b/plik.txt", Facet::attributes, 0, 3},
    };

    const std::shared_ptr<Logbook> book = Logbook::opened(kept_at(root), Cause::info, 1).get();

    for (const Step& one : wanted) book->done(book->intended(0, one).get(), one).get();

    book->closed(Ended::done).get();

    const std::vector<Entry> all = kept_at(root).entries().get();

    same(all.size(), std::size_t{1});

    if (all.size() != 1) return;

    same(all.front().steps.size(), wanted.size());

    if (all.front().steps.size() != wanted.size()) return;

    for (std::size_t at = 0; at < wanted.size(); ++at) {
        Step expected = wanted[at];

        std::visit(
            [](auto& one) {
                if constexpr (requires { one.origin; }) one.origin.make_preferred();
                if constexpr (requires { one.at; }) one.at.make_preferred();
                if constexpr (requires { one.pieces; })
                    for (Piece& piece : one.pieces) piece.at.make_preferred();
            },
            expected);

        ought(all.front().steps[at] == expected);
    }
}

// The history of the panels does not grow without end: entries older than the trash period go
// with their journals, a newer one stays, and a period of zero keeps everything.
TRIAL("Panel history: entries older than the trash period go, newer ones stay") {
    const stdfs::path root = nooked("twa-dziennik-stare");

    for (int each = 0; each < 2; ++each) {
        const std::shared_ptr<Logbook> book = Logbook::opened(kept_at(root), Cause::copy, 1).get();
        const Step one = Copied{"/a/x", "/b/x", {}, false};

        book->done(book->intended(0, one).get(), one).get();
        book->closed(Ended::done).get();
    }

    // The first entry gets a moment forty days ago.
    const stdfs::path first = root / ".twa" / "history" / "00000001.json";
    std::string text = peeked(first);
    const std::size_t at = text.find("\"when\": ");

    ought(at != std::string::npos);

    if (at == std::string::npos) return;

    const std::size_t end = text.find_first_of(",\n", at + 8);
    const auto old = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now() - std::chrono::days{40});

    text.replace(at + 8, end - at - 8, std::to_string(old.time_since_epoch().count()));

    put(first, text);

    same(kept_at(root).pruned(std::chrono::days{0}).get(), std::size_t{0});
    same(kept_at(root).entries().get().size(), std::size_t{2});

    same(kept_at(root).pruned(std::chrono::days{30}).get(), std::size_t{1});

    const std::vector<Entry> left = kept_at(root).entries().get();

    same(left.size(), std::size_t{1});

    if (!left.empty()) same(left.front().number, std::uint64_t{2});
}

// F5 of a folder outside a library goes into the panels' history: the copy, from where to where,
// with every piece it left at its place.
TRIAL("Panel history: F5 of a folder is an entry with the copy and its pieces") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path from = nooked("twa-dziennik-f5-skad");
    const stdfs::path to = nooked("twa-dziennik-f5-dokad");
    const stdfs::path root = nooked("twa-dziennik-f5");

    put(from / "Heat" / "Heat.mkv", "wideo");
    put(from / "Heat" / "Heat.nfo", "opis");

    twa::ui::Panels one{settings};

    one.panel_history_at(root);

    ought(stood(loop, one, one.left(), from));

    one.visit(one.right(), to);

    ought(awaited(loop, [&one, &to] { return one.right()->where() == to; }));

    (void)one.render({{0, 0}, {120, 30}});

    ought(pointed(one.left(), "Heat"));
    ought(pressed(one, talcite::ui::Code::f5));
    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&to] { return stdfs::exists(to / "Heat" / "Heat.nfo"); }));

    const std::vector<Entry> all = closed_at(loop, one, root, 1);

    same(all.size(), std::size_t{1});

    if (all.size() != 1) return;

    ought(all.front().cause == Cause::copy);
    ought(all.front().ended == Ended::done);
    same(all.front().steps.size(), std::size_t{1});

    const auto* copied = all.front().steps.empty() ? nullptr : std::get_if<Copied>(&all.front().steps.front());

    ought(copied != nullptr);

    if (copied == nullptr) return;

    same(copied->origin, from / "Heat");
    same(copied->at, to / "Heat");
    ought(!copied->replaced);
    same(copied->pieces.size(), std::size_t{3});

    for (const Piece& piece : copied->pieces) {
        if (piece.at == stdfs::path{"Heat.mkv"}) same(piece.size, std::uintmax_t{5});
        if (piece.at.empty()) ought(piece.folder);
    }
}

// F6 outside a library is an entry of a move with the trace of the file at its new place; the same
// file copied again over the one there with Replace is a copy that replaced.
TRIAL("Panel history: F6 is an entry of a move, and Replace marks the copy that replaced") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path from = nooked("twa-dziennik-f6-skad");
    const stdfs::path to = nooked("twa-dziennik-f6-dokad");
    const stdfs::path root = nooked("twa-dziennik-f6");

    put(from / "a.txt", "nowe a");
    put(from / "b.txt", "nowe b");
    put(to / "b.txt", "stare b");

    twa::ui::Panels one{settings};

    one.panel_history_at(root);

    ought(stood(loop, one, one.left(), from));
    ought(stood(loop, one, one.right(), to));

    (void)one.render({{0, 0}, {120, 30}});

    ought(pointed(one.left(), "a.txt"));
    ought(pressed(one, talcite::ui::Code::f6));
    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&to] { return stdfs::exists(to / "a.txt"); }));
    ought(awaited(loop, [&one] { return !one.hauling(); }));
    ought(awaited(loop, [&one] { return pointed(one.left(), "b.txt"); }));
    ought(pressed(one, talcite::ui::Code::f5));
    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::ClashDialog*>(one.modals()->current()) != nullptr; }));

    (void)one.render({{0, 0}, {120, 30}});

    ought(pressed(one, U'R'));
    ought(awaited(loop, [&to] { return peeked(to / "b.txt") == "nowe b"; }));

    const std::vector<Entry> all = closed_at(loop, one, root, 2);

    same(all.size(), std::size_t{2});

    if (all.size() != 2) return;

    ought(all[0].cause == Cause::move);

    const auto* moved = all[0].steps.empty() ? nullptr : std::get_if<Moved>(&all[0].steps.front());

    ought(moved != nullptr);

    if (moved != nullptr) {
        same(moved->from, from / "a.txt");
        same(moved->to, to / "a.txt");
        ought(moved->trace.has_value() && moved->trace->size == 6);
    }

    ought(all[1].cause == Cause::copy);

    const auto* copied = all[1].steps.empty() ? nullptr : std::get_if<Copied>(&all[1].steps.front());

    ought(copied != nullptr && copied->replaced);
}

// A time set from Info is an entry of its own, with the time before and after; a refusal of the
// system leaves no change in it.
TRIAL("Panel history: a time set from Info is an entry with the time before and after") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path base = nooked("twa-dziennik-info");
    const stdfs::path root = nooked("twa-dziennik-info-historia");

    put(base / "notatki.txt", "treść");

    const std::chrono::sys_seconds before = std::chrono::floor<std::chrono::seconds>(
        std::chrono::clock_cast<std::chrono::system_clock>(stdfs::last_write_time(base / "notatki.txt")));

    twa::ui::Panels one{settings};

    one.panel_history_at(root);

    ought(stood(loop, one, one.left(), base));

    one.left()->table()->focus();

    ought(pointed(one.left(), "notatki.txt"));

    one.look(1, twa::ui::Look::info);

    ought(awaited(loop, [&one] { return !one.info()->reading() && one.info()->text().find("[Change…]") != std::string::npos; }));

    (void)one.render({{0, 0}, {120, 40}});

    one.info()->enter();

    for (int step = 0; step < 3; ++step) ought(pressed(one, talcite::ui::Code::down));

    ought(pressed(one, talcite::ui::Code::enter));
    ought(dynamic_cast<twa::ui::Stamp*>(one.modals()->current()) != nullptr);

    talcite::ui::Field* time = one.modals()->current() != nullptr ? field_of(*one.modals()->current()) : nullptr;

    ought(time != nullptr);

    if (time == nullptr) return;

    time->text("2001-02-03 04:05:06");

    ought(pressed(one, talcite::ui::Code::enter));

    const std::vector<Entry> all = closed_at(loop, one, root, 1);

    same(all.size(), std::size_t{1});

    if (all.size() != 1) return;

    ought(all.front().cause == Cause::info);

    const auto* altered = all.front().steps.empty() ? nullptr : std::get_if<Altered>(&all.front().steps.front());

    ought(altered != nullptr);

    if (altered == nullptr) return;

    same(altered->at, base / "notatki.txt");
    ought(altered->facet == Facet::time);
    ought(alike(Facet::time, altered->before, faceted(before)));
    ought(facet_at(base / "notatki.txt", Facet::time) == altered->after);
}

// An operation of the panels cut off by a crash leaves an open entry, which recovery settles by the
// disk: a copy whose place was free and now holds it came about, a time that the thing now has
// came about, and a copy onto a place that was taken cannot tell, so it is not taken for done.
TRIAL("Panel history: recovery settles an entry the crash left open by the disk") {
    const stdfs::path root = nooked("twa-dziennik-awaria");
    const stdfs::path base = nooked("twa-dziennik-awaria-pliki");

    put(base / "taken.txt", "było");
    put(base / "plik.txt", "treść");

    const std::int64_t before = *facet_at(base / "plik.txt", Facet::time);
    const std::int64_t after = before - 86'400;

    {
        const std::shared_ptr<Logbook> book = Logbook::opened(kept_at(root), Cause::copy, 3).get();

        (void)book->intended(0, Copied{base / "zrodlo.txt", base / "kopia.txt", {}, false}).get();
        (void)book->intended(1, Altered{base / "plik.txt", Facet::time, before, after}).get();
        (void)book->intended(2, Copied{base / "zrodlo.txt", base / "taken.txt", {}, true}).get();

        put(base / "kopia.txt", "kopia");
        refaceted(base / "plik.txt", Facet::time, after).get();
        put(base / "taken.txt", "kopia");
    }

    // Nobody holds the entry, and its journal has stood still for longer than the silence allowed.
    const stdfs::path journal = root / ".twa" / "history" / "00000001.steps";

    std::error_code why;

    stdfs::last_write_time(journal, stdfs::last_write_time(journal, why) - std::chrono::minutes{30}, why);

    const std::vector<Entry> found = kept_at(root).recovered().get();

    same(found.size(), std::size_t{1});

    if (found.size() != 1) return;

    ought(found.front().finished);
    same(found.front().steps.size(), std::size_t{2});

    if (found.front().steps.size() != 2) return;

    const auto* copied = std::get_if<Copied>(&found.front().steps[0]);
    const auto* altered = std::get_if<Altered>(&found.front().steps[1]);

    ought(copied != nullptr && copied->at == base / "kopia.txt");
    ought(altered != nullptr && altered->after == after);
}

namespace {

// Whether the screen comes to show the text, within the patience of `awaited`.
bool shows(talcite::Loop& loop, twa::ui::Panels& one, const std::string& text) {
    return awaited(loop, [&one, &text] { return anywhere(one.render({{0, 0}, {140, 40}}), text); });
}

// Turns the loop, drawing the screen, until a row of the plan window says where a thing goes: the
// words and, on the same row after them, the folder's own name. A long path loses its middle there
// (the temporary folder on Windows lies deep under the user's folder), so the trial does not ask
// for the whole of it.
bool says(talcite::Loop& loop, twa::ui::Panels& one, const std::string& words, const stdfs::path& folder) {
    const std::string name = talcite::fs::to_string(folder.filename());

    return awaited(loop, [&one, &words, &name] {
        const talcite::Snapshot shown = one.render({{0, 0}, {140, 40}});

        for (int y = 0; y < shown.size().high; ++y) {
            const std::string row = read(shown, y);
            const std::size_t at = row.find(words);

            if (at != std::string::npos && row.find(name, at + words.size()) != std::string::npos) return true;
        }

        return false;
    });
}

// The panels over two folders, with the history of the panels at `root` and the left panel active
// in `from`, its cursor on `name`.
bool staged(talcite::Loop& loop, twa::ui::Panels& one, const stdfs::path& root, const stdfs::path& from, const stdfs::path& to,
            const std::string& name) {
    one.panel_history_at(root);

    if (!stood(loop, one, one.left(), from)) return false;

    one.visit(one.right(), to);

    if (!awaited(loop, [&one, &to] { return one.right()->where() == to; })) return false;

    one.left()->table()->focus();

    (void)one.render({{0, 0}, {140, 40}});

    return awaited(loop, [&one, &name] { return pointed(one.left(), name); });
}

}

// Ctrl+Z outside a library undoes the last operation of the panels: the plan window says what it
// was and when, the copy goes away from its folder, and the original stays.
TRIAL("Undo from the panels: Ctrl+Z after F5 takes the copy away through the plan window") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path from = nooked("twa-cofnij-f5-skad");
    const stdfs::path to = nooked("twa-cofnij-f5-dokad");
    const stdfs::path root = nooked("twa-cofnij-f5");

    put(from / "a.txt", "treść");

    twa::ui::Panels one{settings};

    ought(staged(loop, one, root, from, to, "a.txt"));
    ought(pressed(one, talcite::ui::Code::f5));
    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&to] { return stdfs::exists(to / "a.txt"); }));
    ought(closed_at(loop, one, root, 1).size() == 1);

    ought(pressed(one, U'z', talcite::ui::Mods{.ctrl = true}));
    ought(says(loop, one, "Undo: Copy, items: 1 → ", to));
    ought(says(loop, one, "Goes away from: ", to));
    ought(shows(loop, one, "They go back to how they were before the operation."));
    ought(pressed(one, U'U'));
    ought(awaited(loop, [&to] { return !stdfs::exists(to / "a.txt"); }));

    same(peeked(from / "a.txt"), std::string{"treść"});

    const std::vector<Entry> all = closed_at(loop, one, root, 2);

    ought(all.size() == 2 && all.back().cause == Cause::undo && all.back().reverts == all.front().number);
}

// A copy that changed since it was made stays: the window lists it with why, and has nothing to
// undo. Alone it needs no heading of its section, as in a library's undo window.
TRIAL("Undo from the panels: a copy that changed since stays as it is") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path from = nooked("twa-cofnij-zmiana-skad");
    const stdfs::path to = nooked("twa-cofnij-zmiana-dokad");
    const stdfs::path root = nooked("twa-cofnij-zmiana");

    put(from / "a.txt", "treść");

    twa::ui::Panels one{settings};

    ought(staged(loop, one, root, from, to, "a.txt"));
    ought(pressed(one, talcite::ui::Code::f5));
    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&to] { return stdfs::exists(to / "a.txt"); }));
    ought(closed_at(loop, one, root, 1).size() == 1);

    put(to / "a.txt", "inna treść, dłuższa");

    ought(pressed(one, U'z', talcite::ui::Mods{.ctrl = true}));
    ought(shows(loop, one, "Changed since the operation; it stays as it is."));
    ought(shows(loop, one, "Undo 0"));

    one.modals()->close();

    settled(loop, 30);

    same(peeked(to / "a.txt"), std::string{"inna treść, dłuższa"});
}

// F6 undone goes back to its folder, and Ctrl+Y after the undo moves it once more.
TRIAL("Undo from the panels: F6 goes back with Ctrl+Z and again with Ctrl+Y") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path from = nooked("twa-cofnij-f6-skad");
    const stdfs::path to = nooked("twa-cofnij-f6-dokad");
    const stdfs::path root = nooked("twa-cofnij-f6");

    put(from / "a.txt", "treść");
    put(from / "b.txt", "zostaje");

    twa::ui::Panels one{settings};

    ought(staged(loop, one, root, from, to, "a.txt"));
    ought(pressed(one, talcite::ui::Code::f6));
    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&to] { return stdfs::exists(to / "a.txt"); }));
    ought(closed_at(loop, one, root, 1).size() == 1);

    ought(pressed(one, U'z', talcite::ui::Mods{.ctrl = true}));
    ought(says(loop, one, "Undo: Move, items: 1 → ", to));
    ought(pressed(one, U'U'));
    ought(awaited(loop, [&from, &to] { return stdfs::exists(from / "a.txt") && !stdfs::exists(to / "a.txt"); }));
    ought(closed_at(loop, one, root, 2).size() == 2);

    one.modals()->close();

    ought(pressed(one, U'y', talcite::ui::Mods{.ctrl = true}));
    ought(says(loop, one, "Redo: Move, items: 1 → ", to));
    ought(pressed(one, U'R'));
    ought(awaited(loop, [&from, &to] { return !stdfs::exists(from / "a.txt") && stdfs::exists(to / "a.txt"); }));

    const std::vector<Entry> all = closed_at(loop, one, root, 3);

    ought(all.size() == 3 && all.back().cause == Cause::redo);
}

// A time set from Info goes back with Ctrl+Z: the row says what it gets back.
TRIAL("Undo from the panels: a time set from Info gets its earlier value back") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path base = nooked("twa-cofnij-czas");
    const stdfs::path root = nooked("twa-cofnij-czas-historia");

    put(base / "plik.txt", "treść");

    const std::int64_t before = *facet_at(base / "plik.txt", Facet::time);
    const std::int64_t after = before - 86'400 * 3;

    {
        const std::shared_ptr<Logbook> book = Logbook::opened(kept_at(root), Cause::info, 1).get();
        const Step change = Altered{base / "plik.txt", Facet::time, before, after};
        const std::optional<Address> at = book->intended(0, change).get();

        refaceted(base / "plik.txt", Facet::time, after).get();
        book->done(at, change).get();
        book->closed(Ended::done).get();
    }

    twa::ui::Panels one{settings};

    ought(staged(loop, one, root, base, base, "plik.txt"));
    ought(pressed(one, U'z', talcite::ui::Mods{.ctrl = true}));
    ought(shows(loop, one, "Undo: Time change: plik.txt"));
    ought(shows(loop, one, "Back to: " + twa::ui::facet_said(Facet::time, before)));
    ought(pressed(one, U'U'));
    ought(awaited(loop, [&base, before] {
        const std::optional<std::int64_t> now = facet_at(base / "plik.txt", Facet::time);

        return now && alike(Facet::time, *now, before);
    }));
}

// With nothing in the history of the panels, Ctrl+Z outside a library says so.
TRIAL("Undo from the panels: with nothing to undo a message says so") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path base = nooked("twa-cofnij-nic");
    const stdfs::path root = nooked("twa-cofnij-nic-historia");

    put(base / "plik.txt", "treść");

    twa::ui::Panels one{settings};

    ought(staged(loop, one, root, base, base, "plik.txt"));
    ought(pressed(one, U'z', talcite::ui::Mods{.ctrl = true}));
    ought(shows(loop, one, "Nothing to undo."));
}

// Two files copied, one of them changed since: the window has both sections, each under its
// heading, and undoes only the unchanged copy.
TRIAL("Undo from the panels: what changed stays in its own section beside what goes") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path from = nooked("twa-cofnij-dwa-skad");
    const stdfs::path to = nooked("twa-cofnij-dwa-dokad");
    const stdfs::path root = nooked("twa-cofnij-dwa");

    put(from / "a.txt", "pierwszy");
    put(from / "b.txt", "drugi");

    twa::ui::Panels one{settings};

    ought(staged(loop, one, root, from, to, "a.txt"));

    one.left()->mark(twa::ui::Filter{"*.txt", false}, true);

    ought(pressed(one, talcite::ui::Code::f5));
    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&to] { return stdfs::exists(to / "a.txt") && stdfs::exists(to / "b.txt"); }));
    ought(closed_at(loop, one, root, 1).size() == 1);

    put(to / "b.txt", "drugi, zmieniony");

    ought(pressed(one, U'z', talcite::ui::Mods{.ctrl = true}));
    ought(says(loop, one, "Undo: Copy, items: 2 → ", to));
    ought(shows(loop, one, "To undo (1)"));
    ought(shows(loop, one, "Changed since (1)"));
    ought(pressed(one, U'U'));
    ought(awaited(loop, [&to] { return !stdfs::exists(to / "a.txt"); }));

    settled(loop, 30);

    same(peeked(to / "b.txt"), std::string{"drugi, zmieniony"});
}

// A moved file whose old place holds something else by now stays where it is, and says why.
TRIAL("Undo from the panels: a move whose old place is taken stays") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path from = nooked("twa-cofnij-zajete-skad");
    const stdfs::path to = nooked("twa-cofnij-zajete-dokad");
    const stdfs::path root = nooked("twa-cofnij-zajete");

    put(from / "a.txt", "przeniesiony");

    twa::ui::Panels one{settings};

    ought(staged(loop, one, root, from, to, "a.txt"));
    ought(pressed(one, talcite::ui::Code::f6));
    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&to] { return stdfs::exists(to / "a.txt"); }));
    ought(closed_at(loop, one, root, 1).size() == 1);

    put(from / "a.txt", "nowy na starym miejscu");

    ought(pressed(one, U'z', talcite::ui::Mods{.ctrl = true}));
    ought(shows(loop, one, "Something else stands where it was; it stays as it is."));
}

// A copy that replaced a file says before it goes that the file it replaced does not come back.
TRIAL("Undo from the panels: a copy that replaced a file says the file does not come back") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path from = nooked("twa-cofnij-zastap-skad");
    const stdfs::path to = nooked("twa-cofnij-zastap-dokad");
    const stdfs::path root = nooked("twa-cofnij-zastap");

    put(from / "a.txt", "nowy");
    put(to / "a.txt", "nowy");

    {
        const std::shared_ptr<Logbook> book = Logbook::opened(kept_at(root), Cause::copy, 1).get();
        const Step copy = Copied{from / "a.txt", to / "a.txt", pieces_at(to / "a.txt").get(), true};

        book->done(book->intended(0, copy).get(), copy).get();
        book->closed(Ended::done).get();
    }

    twa::ui::Panels one{settings};

    ought(staged(loop, one, root, from, to, "a.txt"));
    ought(pressed(one, U'z', talcite::ui::Mods{.ctrl = true}));
    ought(shows(loop, one, "The copy goes away; the file it replaced does not come back."));
}

// Outside a library the Library menu's Undo and Redo are live: the mouse reaches the panels'
// history the way Ctrl+Z does.
TRIAL("Undo from the panels: the Library menu's Undo and Redo are live outside a library") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path base = nooked("twa-cofnij-menu");
    const stdfs::path root = nooked("twa-cofnij-menu-historia");

    put(base / "plik.txt", "treść");

    twa::ui::Panels one{settings};

    ought(staged(loop, one, root, base, base, "plik.txt"));

    talcite::ui::MenuItem* undo = library_item(one, LibraryItem::undo);
    talcite::ui::MenuItem* redo = library_item(one, LibraryItem::redo);

    ought(undo != nullptr && undo->enabled());
    ought(redo != nullptr && redo->enabled());

    if (undo == nullptr) return;

    undo->pick();

    ought(shows(loop, one, "Nothing to undo."));
}

// The copy is looked at once more right before it goes: changed while the plan window stood, it
// stays, and the result says it was not undone.
TRIAL("Undo from the panels: a copy changed while the window stands is not taken away") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path from = nooked("twa-cofnij-wtem-skad");
    const stdfs::path to = nooked("twa-cofnij-wtem-dokad");
    const stdfs::path root = nooked("twa-cofnij-wtem");

    put(from / "a.txt", "treść");

    twa::ui::Panels one{settings};

    ought(staged(loop, one, root, from, to, "a.txt"));
    ought(pressed(one, talcite::ui::Code::f5));
    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&to] { return stdfs::exists(to / "a.txt"); }));
    ought(closed_at(loop, one, root, 1).size() == 1);

    ought(pressed(one, U'z', talcite::ui::Mods{.ctrl = true}));
    ought(says(loop, one, "Goes away from: ", to));

    put(to / "a.txt", "zmieniona w międzyczasie");

    ought(pressed(one, U'U'));
    ought(awaited(loop, [&one] { return !one.hauling(); }));

    settled(loop, 30);

    same(peeked(to / "a.txt"), std::string{"zmieniona w międzyczasie"});
}

// A copy taken away by Ctrl+Z comes again with Ctrl+Y, from its original.
TRIAL("Undo from the panels: Ctrl+Y copies again what Ctrl+Z took away") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path from = nooked("twa-ponow-f5-skad");
    const stdfs::path to = nooked("twa-ponow-f5-dokad");
    const stdfs::path root = nooked("twa-ponow-f5");

    put(from / "a.txt", "treść");

    twa::ui::Panels one{settings};

    ought(staged(loop, one, root, from, to, "a.txt"));
    ought(pressed(one, talcite::ui::Code::f5));
    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&to] { return stdfs::exists(to / "a.txt"); }));
    ought(closed_at(loop, one, root, 1).size() == 1);

    ought(pressed(one, U'z', talcite::ui::Mods{.ctrl = true}));
    ought(says(loop, one, "Goes away from: ", to));
    ought(pressed(one, U'U'));
    ought(awaited(loop, [&to] { return !stdfs::exists(to / "a.txt"); }));
    ought(closed_at(loop, one, root, 2).size() == 2);

    one.modals()->close();

    ought(pressed(one, U'y', talcite::ui::Mods{.ctrl = true}));
    ought(says(loop, one, "Redo: Copy, items: 1 → ", to));
    ought(says(loop, one, "Copied again to: ", to));
    ought(pressed(one, U'R'));
    ought(awaited(loop, [&to] { return stdfs::exists(to / "a.txt"); }));

    same(peeked(to / "a.txt"), std::string{"treść"});
    same(peeked(from / "a.txt"), std::string{"treść"});
}
