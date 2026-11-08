#include "twa/history.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <system_error>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "twa/codecs.hpp"

#include "annals.hpp"
#include "journal.hpp"
#include "tal/testing.hpp"
#include "stage.hpp"

// The history of a library, and a library as a directory with `.twa`. Everything here runs on the
// pool and never returns to the loop, so the trials wait for promises directly (`get`). Entries of
// a given shape are laid down whole (`recorded`); entries of executions go through the journal.

namespace {

namespace stdfs = std::filesystem;

using twa::shelf::Address;
using twa::shelf::Amiss;
using twa::shelf::Brought;
using twa::shelf::Cause;
using twa::shelf::Ended;
using twa::shelf::Entry;
using twa::shelf::History;
using twa::shelf::Inventory;
using twa::shelf::Library;
using twa::shelf::Made;
using twa::shelf::Missed;
using twa::shelf::Moved;
using twa::shelf::Noticed;
using twa::shelf::Often;
using twa::shelf::Seen;
using twa::shelf::Step;
using twa::shelf::Trashed;
using twa::shelf::Wrote;

// The whole contents of a file.
std::string inside(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    return {std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

// Writes a file, creating its directories.
void written(const stdfs::path& where, const std::string& what) {
    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << what;
}

// A film library in the Jellyfin layout.
Library film(const stdfs::path& root) { return Library{root, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film}; }

// Sets a file's change time eleven minutes back, past the silence after which an open entry counts
// as abandoned.
void aged(const stdfs::path& where) {
    std::error_code why;

    stdfs::last_write_time(where, stdfs::file_time_type::clock::now() - std::chrono::minutes{11}, why);
}

// The library that holds the path, waited for.
std::optional<Library> found(const stdfs::path& where) { return twa::shelf::found(where, twa::codecs::json()).get(); }

}

// --- A library on disk ---------------------------------------------------------------------------

TRIAL("History: founding lays down the description and the ignore files of four servers") {
    const stdfs::path root = nooked("twa-historia-zalozenie");

    twa::shelf::founded(film(root), twa::codecs::json()).get();

    const std::string told = inside(root / ".twa" / "library.json");

    OUGHT(told.find("\"film\"") != std::string::npos);
    OUGHT(told.find("\"jellyfin\"") != std::string::npos);

    SAME(inside(root / ".twa" / ".plexignore"), std::string{"*\n"});
    SAME(inside(root / ".twa" / ".embyignore"), std::string{"*\n"});
    OUGHT(stdfs::exists(root / ".twa" / ".ignore"));
    OUGHT(stdfs::exists(root / ".twa" / ".nomedia"));
    SAME(inside(root / ".twa" / ".ignore"), std::string{});
}

TRIAL("History: founding again changes the description and leaves the history") {
    const stdfs::path root = nooked("twa-historia-powtorka");

    twa::shelf::founded(film(root), twa::codecs::json()).get();

    written(root / ".twa" / "history" / "00000001.json", "{}");

    twa::shelf::founded(Library{root, twa::shelf::Layout::kodi, twa::shelf::Realm::music}, twa::codecs::json()).get();

    const std::optional<Library> got = found(root);

    OUGHT(got.has_value());
    OUGHT(got.has_value() && got->layout == twa::shelf::Layout::kodi);
    OUGHT(got.has_value() && got->realm == twa::shelf::Realm::music);
    OUGHT(stdfs::exists(root / ".twa" / "history" / "00000001.json"));
}

TRIAL("History: a library is looked for from the directory upward, and the deepest wins") {
    const stdfs::path root = nooked("twa-historia-szukanie");

    std::error_code why;

    stdfs::create_directories(root / "Seriale" / "Firefly (2002)" / "Season 01", why);
    stdfs::create_directories(root / "Luzem", why);

    twa::shelf::founded(film(root), twa::codecs::json()).get();
    twa::shelf::founded(film(root / "Seriale"), twa::codecs::json()).get();

    const std::optional<Library> deep = found(root / "Seriale" / "Firefly (2002)" / "Season 01");
    const std::optional<Library> shallow = found(root / "Luzem");

    OUGHT(deep.has_value() && deep->root == (root / "Seriale").lexically_normal());
    OUGHT(shallow.has_value() && shallow->root == root.lexically_normal());

    OUGHT(!found(root.parent_path()).has_value() || found(root.parent_path())->root != root);
}

// A forgotten library does not hide the one it lies in, and is no longer found itself. Founding it
// again brings it back, with its history.
TRIAL("History: forgetting switches a library off without touching its history, and founding brings it back") {
    const stdfs::path root = nooked("twa-historia-zapomnienie");

    std::error_code why;

    stdfs::create_directories(root / "Filmy", why);

    twa::shelf::founded(film(root), twa::codecs::json()).get();
    twa::shelf::founded(film(root / "Filmy"), twa::codecs::json()).get();

    written(root / "Filmy" / ".twa" / "history" / "00000001.json", "{}");

    twa::shelf::forgotten(root / "Filmy", twa::codecs::json()).get();

    const std::optional<Library> outer = found(root / "Filmy");

    OUGHT(outer.has_value() && outer->root == root.lexically_normal());
    OUGHT(stdfs::exists(root / "Filmy" / ".twa" / "history" / "00000001.json"));

    twa::shelf::founded(film(root / "Filmy"), twa::codecs::json()).get();

    const std::optional<Library> back = found(root / "Filmy");

    OUGHT(back.has_value() && back->root == (root / "Filmy").lexically_normal());
}

TRIAL("History: forgetting a directory without .twa creates nothing") {
    const stdfs::path root = nooked("twa-historia-bez-twa");

    twa::shelf::forgotten(root, twa::codecs::json()).get();

    OUGHT(!stdfs::exists(root / ".twa"));
}

// An unreadable description means a plain directory, not an exception: the panel must not stop
// over one broken file.
TRIAL("History: a damaged library description means no library") {
    const stdfs::path root = nooked("twa-historia-uszkodzony-opis");

    written(root / ".twa" / "library.json", "{\"realm\": \"film\", \"layout\": 5");
    OUGHT(!found(root).has_value());

    written(root / ".twa" / "library.json", "{\"realm\": \"teatr\", \"layout\": \"kodi\"}");
    OUGHT(!found(root).has_value());
}

// Founding writes the description last, because the description is what makes a directory a
// library: a root where `.twa` cannot be made (here a file stands in its place, as nothing can be
// made on read-only media) fails, and no library is left behind.
TRIAL("History: founding that fails on the way leaves no library") {
    const stdfs::path root = nooked("twa-biblioteka-opor");

    std::error_code why;

    stdfs::create_directories(root, why);

    std::ofstream{root / ".twa", std::ios::binary} << "plik";

    THREW(twa::shelf::founded(film(root), twa::codecs::json()).get());

    OUGHT(!found(root).has_value());
}

// The four states of `.twa` at a root, and nothing above it: `surveyed` does not look upward the
// way `found` does.
TRIAL("History: a survey tells no library, one in use, a forgotten one and a damaged description") {
    const stdfs::path root = nooked("twa-biblioteka-stan");

    std::error_code why;

    stdfs::create_directories(root / "Wewnatrz", why);

    using State = twa::shelf::Den::State;

    const auto state = [](const stdfs::path& where) { return twa::shelf::surveyed(where, twa::codecs::json()).get().state; };

    SAME(state(root), State::none);

    twa::shelf::founded(film(root), twa::codecs::json()).get();

    const twa::shelf::Den active = twa::shelf::surveyed(root, twa::codecs::json()).get();

    SAME(active.state, State::active);
    OUGHT(active.library.has_value() && active.library->layout == twa::shelf::Layout::jellyfin);
    OUGHT(active.created.has_value());
    SAME(state(root / "Wewnatrz"), State::none);

    twa::shelf::forgotten(root, twa::codecs::json()).get();

    SAME(state(root), State::forgotten);

    written(root / ".twa" / "library.json", "{\"realm\": \"teatr\"");

    SAME(state(root), State::unreadable);
}

// The moment of founding belongs to the library: a change of its description and forgetting it
// keep it, and founding it again brings it back with the rest.
TRIAL("History: the moment of founding stays through changes and forgetting") {
    const stdfs::path root = nooked("twa-biblioteka-narodziny");

    std::error_code why;

    stdfs::create_directories(root, why);

    twa::shelf::founded(film(root), twa::codecs::json()).get();

    const std::optional<std::chrono::sys_seconds> born = twa::shelf::surveyed(root, twa::codecs::json()).get().created;

    OUGHT(born.has_value());

    Library changed = film(root);

    changed.layout = twa::shelf::Layout::kodi;

    twa::shelf::founded(changed, twa::codecs::json()).get();
    twa::shelf::forgotten(root, twa::codecs::json()).get();
    twa::shelf::founded(film(root), twa::codecs::json()).get();

    SAME(twa::shelf::surveyed(root, twa::codecs::json()).get().created, born);
}

// What the windows show before the trash period changes or the library goes: entries by their
// files, the files in the trash at any depth with their bytes, and the kept versions.
TRIAL("History: the hoard counts entries, the trash with its bytes and the kept versions") {
    const stdfs::path root = nooked("twa-biblioteka-zapasy");

    std::error_code why;

    stdfs::create_directories(root, why);

    twa::shelf::founded(film(root), twa::codecs::json()).get();

    written(root / ".twa" / "history" / "00000001.json", "{}");
    written(root / ".twa" / "history" / "00000002.json", "{}");
    written(root / ".twa" / "history" / "00000002.steps", "");
    written(root / ".twa" / "trash" / "1" / "Heat (1995)" / "Heat (1995).mkv", "12345");
    written(root / ".twa" / "trash" / "2" / "a.srt", "123");
    written(root / ".twa" / "kept" / "1" / "Heat (1995).nfo", "<movie/>");

    const twa::shelf::Hoard got = twa::shelf::hoarded(root).get();

    SAME(got.entries, std::size_t{2});
    SAME(got.trashed, std::size_t{2});
    SAME(got.trash_bytes, std::uintmax_t{8});
    SAME(got.kept, std::size_t{1});

    SAME(twa::shelf::hoarded(root / "nic").get().entries, std::size_t{0});
}

// Erasing takes every part that belongs to the library and nothing else: the mailbox staging, the
// fetches and what waits to come in stay, and so do the exclusion files that keep media servers
// away from them. The media around `.twa` are not touched.
TRIAL("History: erasing takes the library's parts and leaves the other tenants") {
    const stdfs::path root = nooked("twa-biblioteka-wymazana");

    std::error_code why;

    stdfs::create_directories(root, why);

    written(root / "Heat (1995)" / "Heat (1995).mkv", "film");

    twa::shelf::founded(film(root), twa::codecs::json()).get();

    written(root / ".twa" / "history" / "00000001.json", "{}");
    written(root / ".twa" / "trash" / "1" / "a.mkv", "x");
    written(root / ".twa" / "matches.json", "{}");
    written(root / ".twa" / "boxes" / "abc" / "film.mkv", "w drodze");

    twa::shelf::erased(root).get();

    OUGHT(!found(root).has_value());
    SAME(twa::shelf::surveyed(root, twa::codecs::json()).get().state, twa::shelf::Den::State::none);
    OUGHT(!stdfs::exists(root / ".twa" / "history"));
    OUGHT(!stdfs::exists(root / ".twa" / "trash"));
    OUGHT(!stdfs::exists(root / ".twa" / "matches.json"));
    OUGHT(stdfs::exists(root / ".twa" / "boxes" / "abc" / "film.mkv"));
    OUGHT(stdfs::exists(root / ".twa" / ".plexignore"));
    OUGHT(stdfs::exists(root / "Heat (1995)" / "Heat (1995).mkv"));
}

// A `.twa` that held the library alone goes away altogether, the exclusion files with it.
TRIAL("History: erasing a library alone removes .twa") {
    const stdfs::path root = nooked("twa-biblioteka-sama");

    std::error_code why;

    stdfs::create_directories(root, why);

    twa::shelf::founded(film(root), twa::codecs::json()).get();

    written(root / ".twa" / "inventory.json", "{}");
    written(root / ".twa" / "kept" / "1" / "a.nfo", "x");

    twa::shelf::erased(root).get();

    OUGHT(!stdfs::exists(root / ".twa"));
    OUGHT(stdfs::exists(root));

    // A root without `.twa` has nothing to erase.
    twa::shelf::erased(root).get();
}

// --- Entries -------------------------------------------------------------------------------------

// Every kind of step comes back from the file, and so does the ending: an entry that ran to its end
// has no `ended` in its file, the way entries were written before endings existed.
TRIAL("History: an entry comes back with every kind of step and with its ending") {
    const stdfs::path root = nooked("twa-historia-wpisy");

    History one{root, twa::codecs::json()};

    Entry made;
    made.steps = {Made{"Heat (1995)"},
                  Moved{"heat.mkv", stdfs::path{"Heat (1995)"} / "Heat (1995).mkv"},
                  Wrote{stdfs::path{"Heat (1995)"} / "Heat (1995).nfo", false},
                  Trashed{"sample.mkv"},
                  Seen{Noticed::altered, "Łódź nocą (1970).mkv"}};
    made.starts = {0, 3, 5};
    made.finished = true;

    made = recorded(root, made);

    Entry stopped;
    stopped.cause = Cause::redo;
    stopped.steps = {Made{"A"}};
    stopped.starts = {0};
    stopped.finished = true;
    stopped.ended = Ended::aborted;

    stopped = recorded(root, stopped);

    const std::vector<Entry> all = one.entries().get();

    SAME(all.size(), std::size_t{2});
    OUGHT(all.size() == 2 && all.front() == made && all.back() == stopped);
    OUGHT(inside(root / ".twa" / "history" / "00000001.json").find("ended") == std::string::npos);
    OUGHT(inside(root / ".twa" / "history" / "00000002.json").find("\"aborted\"") != std::string::npos);

    // One entry by its number is the same as among all of them; a number nobody has is nothing.
    OUGHT(one.entry(2).get() == std::optional<Entry>{stopped});
    OUGHT(one.entry(1).get() == std::optional<Entry>{made});
    OUGHT(!one.entry(3).get().has_value());
}

// Two twa windows, or two computers, on one library: each has its own history in memory, and the
// numbers are counted from the disk. A number is claimed by its lock and by creating its file
// exclusively, so sixteen entries opened at once get sixteen different numbers and every file
// belongs to its own entry. An entry closed before any placement started leaves nothing behind.
TRIAL("History: entries opened at once from many histories get different numbers") {
    const stdfs::path root = nooked("twa-historia-naraz");

    std::vector<History> many;

    for (int at = 0; at < 16; ++at) many.emplace_back(root, twa::codecs::json());

    std::vector<talcite::Promise<History::Writing>> going;

    for (History& one : many) going.push_back(one.opened(Cause::tidy, std::nullopt, {{Made{"A"}}}));

    std::vector<History::Writing> writings;

    for (talcite::Promise<History::Writing>& one : going) writings.push_back(std::move(one).get());

    std::vector<std::uint64_t> numbers;

    for (const History::Writing& one : writings) numbers.push_back(one.entry().number);

    std::sort(numbers.begin(), numbers.end());

    SAME(static_cast<std::size_t>(std::unique(numbers.begin(), numbers.end()) - numbers.begin()), std::size_t{16});
    SAME(many.front().entries().get().size(), std::size_t{16});

    for (History::Writing& one : writings) OUGHT(!one.closed(Ended::done).get().has_value());

    OUGHT(many.front().entries().get().empty());
    OUGHT(stdfs::is_empty(root / ".twa" / "history"));
    OUGHT(stdfs::is_empty(root / ".twa" / "locks"));
}

// The intents go to the journal before anything happens, with paths relative to the root and with
// forward slashes: the same history on every system. Closing writes the whole entry and gives the
// lock back; the journal stays beside it until a later recovery.
TRIAL("History: an execution's entry is written ahead of the disk and closes whole") {
    const stdfs::path root = nooked("twa-historia-ukosnik");

    written(root / "a.mkv", "x");

    History one{root, twa::codecs::json()};

    const stdfs::path to = stdfs::path{"Heat (1995)"} / "Heat (1995).mkv";

    History::Writing writing = one.opened(Cause::tidy, std::nullopt, {{Made{"Heat (1995)"}, Moved{"a.mkv", to}}}).get();

    const stdfs::path file = root / ".twa" / "history" / "00000001.json";
    const stdfs::path journal = root / ".twa" / "history" / "00000001.steps";

    const std::string intents = inside(journal);

    OUGHT(intents.find("\"plan\"") != std::string::npos);
    OUGHT(intents.find("Heat (1995)/Heat (1995).mkv") != std::string::npos);
    OUGHT(intents.find(talcite::fs::to_string(root)) == std::string::npos);
    OUGHT(stdfs::exists(root / ".twa" / "locks" / "00000001"));
    OUGHT(!one.entries().get().front().finished);
    OUGHT(one.entry(1).get() == std::optional<Entry>{one.entries().get().front()});

    writing.started(0).get();

    std::error_code why;

    stdfs::create_directories(root / "Heat (1995)", why);
    stdfs::rename(root / "a.mkv", root / to, why);

    // An open entry by its number is settled by the disk too, as among all of them.
    OUGHT(one.entry(1).get() == std::optional<Entry>{one.entries().get().front()});

    writing.done({0, 0}, Made{"Heat (1995)"}).get();
    writing.done({0, 1}, twa::shelf::left(Moved{"a.mkv", to}, root / to)).get();

    const std::optional<Entry> closed = writing.closed(Ended::done).get();

    OUGHT(closed.has_value());
    OUGHT(closed && closed->finished && closed->ended == Ended::done && closed->steps.size() == 2);
    OUGHT(closed && closed->starts == std::vector<std::size_t>{0});
    OUGHT(closed && one.entries().get().front() == *closed);

    const std::string told = inside(file);

    OUGHT(told.find("Heat (1995)/Heat (1995).mkv") != std::string::npos);
    OUGHT(told.find(talcite::fs::to_string(root)) == std::string::npos);
    OUGHT(stdfs::exists(journal));
    OUGHT(!stdfs::exists(root / ".twa" / "locks" / "00000001"));

    OUGHT(writing.started(1).outcome().get().error() != nullptr);
}

// A name with JSON syntax characters is data: the entry comes back with it character for
// character. A name outside UTF-8 (on POSIX, Latin-1 bytes from an old archive) does not break
// writing the entry: the same path comes back, and the file holds valid UTF-8. A JSON library that
// throws on a bad byte would lose the entry.
TRIAL("History: names with JSON syntax and outside UTF-8 come back byte for byte") {
    const stdfs::path root = nooked("twa-historia-obce-nazwy");

    History one{root, twa::codecs::json()};

    const stdfs::path hostile = talcite::fs::from_string("a\"}, \"steps\": [], \"x\": \"\\\n.mkv");

#ifdef _WIN32
    const stdfs::path broken = stdfs::path{std::wstring{L"Am"} + wchar_t{0xD800} + L"lie.mkv"};
#else
    const stdfs::path broken = stdfs::path{std::string{"Am\xE9lie.mkv"}};
#endif

    Entry made;
    made.steps = {Moved{hostile, stdfs::path{"Heat (1995)"} / "Heat (1995).mkv"}, Trashed{broken}};
    made.finished = true;

    made = recorded(root, made);

    const std::vector<Entry> all = one.entries().get();

    SAME(all.size(), std::size_t{1});
    OUGHT(!all.empty() && all.front().steps == made.steps);
}

// An inventory of a library with a file named outside UTF-8: writing succeeds, and the second
// inventory sees no change, because the path from the file is exactly the path on disk.
TRIAL("History: an inventory with a name outside UTF-8 is written and reports no change") {
#ifdef _WIN32
    const std::wstring name = std::wstring{L"Am"} + wchar_t{0xD800} + L"lie.mkv";
#else
    const std::string name = "Am\xE9lie.mkv";
#endif

    const stdfs::path root = nooked("twa-historia-spis-obcy");

    {
        std::ofstream making{root / stdfs::path{name}, std::ios::binary};

        making << "x";
    }

    std::error_code why;

    if (!stdfs::exists(root / stdfs::path{name}, why)) return;

    History one{root, twa::codecs::json()};

    OUGHT(!noticed(one).has_value());
    OUGHT(stdfs::exists(root / ".twa" / "inventory.json"));
    OUGHT(!noticed(one).has_value());
}

// A damaged entry is skipped, its file is left untouched, and its number still belongs to it.
TRIAL("History: a damaged entry takes neither the rest nor its own number") {
    const stdfs::path root = nooked("twa-historia-uszkodzony-wpis");

    History one{root, twa::codecs::json()};

    Entry first;
    first.finished = true;

    (void)recorded(root, first);

    written(root / ".twa" / "history" / "00000002.json", "{ zepsute");

    History::Writing third = one.opened(Cause::tidy, std::nullopt, {{Made{"A"}}}).get();

    SAME(third.entry().number, std::uint64_t{3});

    const std::vector<Entry> all = one.entries().get();

    SAME(all.size(), std::size_t{2});
    OUGHT(all.size() == 2 && all.front().number == 1 && all.back().number == 3);
    SAME(inside(root / ".twa" / "history" / "00000002.json"), std::string{"{ zepsute"});
}

// --- Changes from outside twa --------------------------------------------------------------------

TRIAL("History: the first inventory reports nothing, and without changes there is no entry") {
    const stdfs::path root = nooked("twa-historia-pierwszy-spis");

    written(root / "Heat (1995)" / "Heat (1995).mkv", "x");

    History one{root, twa::codecs::json()};

    OUGHT(!noticed(one).has_value());
    OUGHT(stdfs::exists(root / ".twa" / "inventory.json"));
    OUGHT(!noticed(one).has_value());
    OUGHT(one.entries().get().empty());
}

TRIAL("History: an appearance, a disappearance and a change from outside twa make one entry, without .twa") {
    const stdfs::path root = nooked("twa-historia-zmiany");

    written(root / "stary.mkv", "x");
    written(root / "zmieniany.mkv", "x");

    History one{root, twa::codecs::json()};

    (void)noticed(one);

    std::error_code why;

    stdfs::remove(root / "stary.mkv", why);
    written(root / "zmieniany.mkv", "xxxx");
    written(root / "Nowy" / "nowy.mkv", "x");
    written(root / ".twa" / "trash" / "7" / "film.mkv", "x");

    const std::optional<Entry> got = noticed(one);

    OUGHT(got.has_value());

    if (!got) return;

    SAME(got->cause, Cause::outside);
    OUGHT(got->finished);

    const std::vector<twa::shelf::Step> wanted{Seen{Noticed::appeared, "Nowy"},
                                               Seen{Noticed::appeared, stdfs::path{"Nowy"} / "nowy.mkv"},
                                               Seen{Noticed::vanished, "stary.mkv"},
                                               Seen{Noticed::altered, "zmieniany.mkv"}};

    OUGHT(got->steps == wanted);
    SAME(one.entries().get().size(), std::size_t{1});
    OUGHT(!noticed(one).has_value());
}

// --- Trash and previous versions -----------------------------------------------------------------

TRIAL("History: the trash and previous versions lie under the entry's number") {
    const stdfs::path root = nooked("twa-historia-kosz");

    History one{root, twa::codecs::json()};

    Entry made;
    made.number = 12;

    OUGHT(one.trash(made, "a/b.mkv") == root / ".twa" / "trash" / "12" / "a/b.mkv");
    OUGHT(one.kept(made, "a/b.nfo") == root / ".twa" / "kept" / "12" / "a/b.nfo");
}

// The trash and the kept versions of an entry go together once the entry is older than the
// period. Younger ones stay, so does the trash of an open entry however old, and an orphan counts
// from its own change time.
TRIAL("History: sweeping removes the trash and kept versions older than the period") {
    const stdfs::path root = nooked("twa-historia-sprzatanie");

    History one{root, twa::codecs::json()};

    const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());

    Entry old;
    old.when = now - std::chrono::days{40};
    old.finished = true;
    old = recorded(root, old);

    Entry fresh;
    fresh.when = now;
    fresh.finished = true;
    fresh = recorded(root, fresh);

    Entry open;
    open.when = now - std::chrono::days{40};
    open = recorded(root, open);

    for (const Entry& each : {old, fresh, open}) {
        written(one.trash(each, "film.mkv"), "x");
        written(one.kept(each, "film.nfo"), "x");
    }

    written(root / ".twa" / "trash" / "99" / "sierota.mkv", "x");

    SAME(one.swept(std::chrono::days{30}).get(), std::size_t{2});

    OUGHT(!stdfs::exists(root / ".twa" / "trash" / "1"));
    OUGHT(!stdfs::exists(root / ".twa" / "kept" / "1"));
    OUGHT(stdfs::exists(one.trash(fresh, "film.mkv")));
    OUGHT(stdfs::exists(one.kept(fresh, "film.nfo")));
    OUGHT(stdfs::exists(one.trash(open, "film.mkv")));
    OUGHT(stdfs::exists(one.kept(open, "film.nfo")));
    OUGHT(stdfs::exists(root / ".twa" / "trash" / "99" / "sierota.mkv"));
    SAME(one.entries().get().size(), std::size_t{3});
}

// Daily, a sweep runs only when the last one is a day old by the clock of the medium, so that
// several windows and computers do not sweep one library over and over.
TRIAL("History: a daily sweep runs once a day") {
    const stdfs::path root = nooked("twa-historia-sprzatanie-dzien");

    History one{root, twa::codecs::json()};

    const auto old_one = [&root]() {
        Entry made;
        made.when = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()) - std::chrono::days{40};
        made.finished = true;

        return recorded(root, made);
    };

    written(one.trash(old_one(), "a.mkv"), "x");

    SAME(one.swept(std::chrono::days{30}, Often::daily).get(), std::size_t{1});

    const Entry second = old_one();

    written(one.trash(second, "b.mkv"), "x");

    SAME(one.swept(std::chrono::days{30}, Often::daily).get(), std::size_t{0});
    OUGHT(stdfs::exists(one.trash(second, "b.mkv")));

    std::error_code why;

    stdfs::last_write_time(root / ".twa" / "swept", stdfs::file_time_type::clock::now() - std::chrono::hours{25}, why);

    SAME(one.swept(std::chrono::days{30}, Often::daily).get(), std::size_t{1});
    OUGHT(!stdfs::exists(one.trash(second, "b.mkv")));
}

// A change is a different size or a different modification time; either alone is enough, because
// a person can swap a file for another of the same length, and tools can append and restore the
// date.
TRIAL("History: the time alone or the size alone is a change, and a directory does not change") {
    const stdfs::path root = nooked("twa-historia-czas-rozmiar");

    written(root / "czas.mkv", "abcd");
    written(root / "rozmiar.mkv", "abcd");
    written(root / "Katalog" / "stary.mkv", "x");

    History one{root, twa::codecs::json()};

    (void)noticed(one);

    std::error_code why;

    const auto kept = stdfs::last_write_time(root / "rozmiar.mkv", why);

    stdfs::last_write_time(root / "czas.mkv", kept - std::chrono::hours{48}, why);

    written(root / "rozmiar.mkv", "abcdefgh");
    stdfs::last_write_time(root / "rozmiar.mkv", kept, why);

    written(root / "Katalog" / "nowy.mkv", "x");
    stdfs::last_write_time(root / "Katalog", kept + std::chrono::hours{1}, why);

    const std::optional<Entry> got = noticed(one);

    OUGHT(got.has_value());

    if (!got) return;

    const std::vector<twa::shelf::Step> wanted{Seen{Noticed::appeared, stdfs::path{"Katalog"} / "nowy.mkv"},
                                               Seen{Noticed::altered, "czas.mkv"},
                                               Seen{Noticed::altered, "rozmiar.mkv"}};

    OUGHT(got->steps == wanted);
}

// FAT time: a granularity of two seconds and an hour's shift after a daylight saving change are not
// a change of the file. Three seconds, and an hour and three seconds, are.
TRIAL("History: the FAT granularity and a one-hour shift are not a change") {
    const stdfs::path root = nooked("twa-historia-fat");

    for (const char* one : {"dwie.mkv", "godzina.mkv", "wstecz.mkv", "trzy.mkv", "godzina-trzy.mkv"})
        written(root / one, "abcd");

    History one{root, twa::codecs::json()};

    (void)noticed(one);

    std::error_code why;

    const auto moved = [&](const char* named, std::chrono::seconds by) {
        const auto was = stdfs::last_write_time(root / named, why);

        stdfs::last_write_time(root / named, was + by, why);
    };

    moved("dwie.mkv", std::chrono::seconds{2});
    moved("godzina.mkv", std::chrono::seconds{3600 + 2});
    moved("wstecz.mkv", std::chrono::seconds{-3600 + 1});
    moved("trzy.mkv", std::chrono::seconds{3});
    moved("godzina-trzy.mkv", std::chrono::seconds{3600 + 3});

    const std::optional<Entry> got = noticed(one);

    OUGHT(got.has_value());

    if (!got) return;

    const std::vector<twa::shelf::Step> wanted{Seen{Noticed::altered, "godzina-trzy.mkv"},
                                               Seen{Noticed::altered, "trzy.mkv"}};

    OUGHT(got->steps == wanted);
}

// An entry file whose number inside disagrees with its name belongs to someone else or was moved
// by hand; undoing by the wrong number would reach into the wrong trash.
TRIAL("History: an entry whose number disagrees with its file name is skipped") {
    const stdfs::path root = nooked("twa-historia-numer");

    History one{root, twa::codecs::json()};

    Entry made;
    made.finished = true;

    (void)recorded(root, made);

    std::error_code why;

    stdfs::copy_file(root / ".twa" / "history" / "00000001.json", root / ".twa" / "history" / "00000005.json", why);

    SAME(one.entries().get().size(), std::size_t{1});
}

// A trash directory without a readable entry also goes away eventually, by its own modification
// time.
TRIAL("History: an orphaned trash without an entry goes away in its own time") {
    const stdfs::path root = nooked("twa-historia-sierota");

    History one{root, twa::codecs::json()};

    written(root / ".twa" / "trash" / "99" / "sierota.mkv", "x");

    std::error_code why;

    stdfs::last_write_time(root / ".twa" / "trash" / "99",
                           stdfs::last_write_time(root / ".twa" / "trash" / "99", why) - std::chrono::days{60}, why);

    SAME(one.swept(std::chrono::days{30}).get(), std::size_t{1});
    OUGHT(!stdfs::exists(root / ".twa" / "trash" / "99"));
}

// --- The journal -----------------------------------------------------------------------------------

// A crash can come at any moment: between an intent and its step, between a step and its outcome,
// in the middle of writing a record. Here an execution is driven step by step, and at every moment
// the journal is cut at every length the medium may hold: from what had been synced (the plan, every
// added intent) to all that was written. Settled by the disk as it stands at that moment, every cut
// must give exactly the steps that came about, in their placements.
TRIAL("History: wherever a crash cuts the journal, the entry holds just what came about on the disk") {
    const stdfs::path root = nooked("twa-historia-awaria");
    const stdfs::path outside = nooked("twa-historia-awaria-zewnatrz");

    written(root / "a.mkv", "a");
    written(root / "Z" / "z.mkv", "z");
    written(root / "Z" / "Thumbs.db", "t");
    written(root / "B" / "b.mkv", "b");
    written(outside / "o.mkv", "o");

    History one{root, twa::codecs::json()};

    const std::vector<std::vector<Step>> plan{
        {Made{"A"}, Moved{"a.mkv", stdfs::path{"A"} / "a.mkv"}, Moved{stdfs::path{"Z"} / "z.mkv", stdfs::path{"A"} / "z.mkv"}},
        {Moved{"B", "C"}},
        {Brought{outside / "o.mkv", stdfs::path{"A"} / "o.mkv", false}, Wrote{stdfs::path{"A"} / "a.nfo", true}},
        {Moved{"x.mkv", stdfs::path{"X"} / "x.mkv"}, Made{"X"}},
    };

    History::Writing writing = one.opened(Cause::tidy, std::nullopt, plan).get();

    const Entry head = writing.entry();
    const stdfs::path journal = root / ".twa" / "history" / "00000001.steps";

    std::vector<std::vector<Step>> truth(plan.size());
    std::uintmax_t synced = stdfs::file_size(journal);
    std::size_t moments = 0;

    // Every cut of the journal now, settled by the disk now, against what came about.
    const auto checked = [&]() {
        const std::string bytes = inside(journal);

        Entry wanted = head;

        for (const std::vector<Step>& placement : truth) {
            if (placement.empty()) continue;

            wanted.starts.push_back(wanted.steps.size());
            wanted.steps.insert(wanted.steps.end(), placement.begin(), placement.end());
        }

        for (std::size_t length = static_cast<std::size_t>(synced); length <= bytes.size(); ++length) {
            twa::shelf::Journal read;
            read.head = head;

            talcite::Bytes cut;

            for (std::size_t at = 0; at < length; ++at) cut.push_back(static_cast<std::byte>(bytes[at]));

            twa::shelf::journaled(read, twa::codecs::json(), cut);

            const Entry got = twa::shelf::settled(read, root, twa::shelf::Settling::all);

            OUGHT(got.steps == wanted.steps);
            OUGHT(got.starts == wanted.starts);
        }

        ++moments;
    };

    // A step: the disk first, then the outcome, with a look at both moments. The step as the entry
    // keeps it is made after the disk changed, since it carries the trace of what the step left.
    const auto stepped = [&](Address where, const auto& disk, const auto& made_by) {
        disk();

        const Step made = made_by();

        truth[where.placement].push_back(made);
        checked();

        writing.done(where, made).get();
        checked();
    };

    std::error_code why;

    checked();

    writing.started(0).get();
    checked();

    stepped({0, 0}, [&] { stdfs::create_directories(root / "A", why); }, [] { return Step{Made{"A"}}; });
    stepped({0, 1}, [&] { stdfs::rename(root / "a.mkv", root / "A" / "a.mkv", why); },
            [&] { return twa::shelf::left(Moved{"a.mkv", stdfs::path{"A"} / "a.mkv"}, root / "A" / "a.mkv"); });
    stepped({0, 2}, [&] { stdfs::rename(root / "Z" / "z.mkv", root / "A" / "z.mkv", why); },
            [&] { return twa::shelf::left(Moved{stdfs::path{"Z"} / "z.mkv", stdfs::path{"A"} / "z.mkv"}, root / "A" / "z.mkv"); });

    for (const stdfs::path& clutter : {stdfs::path{"Z"} / "Thumbs.db", stdfs::path{"Z"}}) {
        const Address where = writing.added(0, Trashed{clutter}).get();

        synced = stdfs::file_size(journal);
        checked();

        // A folder whose place in the trash is taken by what came out of it is only removed.
        stepped(where,
                [&] {
                    if (stdfs::exists(one.trash(head, clutter))) {
                        stdfs::remove(root / clutter, why);

                        return;
                    }

                    stdfs::create_directories(one.trash(head, clutter).parent_path(), why);
                    stdfs::rename(root / clutter, one.trash(head, clutter), why);
                },
                [&] { return Step{Trashed{clutter}}; });
    }

    writing.started(1).get();
    checked();

    stepped({1, 0}, [&] { stdfs::rename(root / "B", root / "C", why); }, [] { return Step{Moved{"B", "C"}}; });

    writing.started(2).get();
    checked();

    stepped({2, 0}, [&] { stdfs::copy_file(outside / "o.mkv", root / "A" / "o.mkv", why); },
            [&] { return twa::shelf::left(Brought{outside / "o.mkv", stdfs::path{"A"} / "o.mkv", false}, root / "A" / "o.mkv"); });
    stepped({2, 1}, [&] { written(root / "A" / "a.nfo", "<movie/>"); },
            [&] { return twa::shelf::left(Wrote{stdfs::path{"A"} / "a.nfo", true}, root / "A" / "a.nfo"); });

    writing.started(3).get();
    checked();

    writing.missed({3, 0}, Missed{"x.mkv", Amiss::gone}).get();
    checked();

    const std::optional<Entry> closed = writing.closed(Ended::done).get();

    OUGHT(closed.has_value());

    if (!closed) return;

    SAME(closed->steps.size(), std::size_t{8});
    SAME(closed->starts, (std::vector<std::size_t>{0, 5, 6}));
    SAME(closed->missed.size(), std::size_t{1});
    OUGHT(moments > 20);
}

// A record that does not follow (a gap in the numbers, a number repeated, an address the plan does
// not know, a record of an unknown kind) ends the reading, and so does a record cut off; what came
// before stays.
TRIAL("History: the journal reads up to the first record that does not follow") {
    const stdfs::path root = nooked("twa-historia-dziennik");

    History one{root, twa::codecs::json()};

    History::Writing writing = one.opened(Cause::tidy, std::nullopt, {{Made{"A"}, Made{"B"}}}).get();

    writing.started(0).get();
    writing.idle({0, 0}).get();

    const stdfs::path journal = root / ".twa" / "history" / "00000001.steps";
    const std::string said = inside(journal);

    const auto read_with = [&](const std::string& more) {
        twa::shelf::Journal read;
        read.head = writing.entry();

        const std::string bytes = said + more;

        talcite::Bytes all;

        for (const char each : bytes) all.push_back(static_cast<std::byte>(each));

        twa::shelf::journaled(read, twa::codecs::json(), all);

        return read.outcomes.size();
    };

    SAME(read_with(""), std::size_t{1});
    SAME(read_with("\x1e{\"at\": 3, \"idle\": {\"p\": 0, \"s\": 1}}\n"), std::size_t{2});
    SAME(read_with("\x1e{\"at\": 4, \"idle\": {\"p\": 0, \"s\": 1}}\n"), std::size_t{1});
    SAME(read_with("\x1e{\"at\": 2, \"idle\": {\"p\": 0, \"s\": 1}}\n"), std::size_t{1});
    SAME(read_with("\x1e{\"at\": 3, \"idle\": {\"p\": 0, \"s\": 2}}\n"), std::size_t{1});
    SAME(read_with("\x1e{\"at\": 3, \"idle\": {\"p\": 1, \"s\": 0}}\n"), std::size_t{1});
    SAME(read_with("\x1e{\"at\": 3, \"odd\": true}\n\x1e{\"at\": 4, \"idle\": {\"p\": 0, \"s\": 1}}\n"), std::size_t{1});
    SAME(read_with("\x1e{\"at\": 3, \"idle\": {\"p\": 0, \"s\""), std::size_t{1});
}

// A journal written before the intents existed holds steps, item boundaries and missed items, each
// numbered within its own kind. It still reads, a repeated record is skipped, and recovery closes
// its entry like any other abandoned one.
TRIAL("History: an old journal still reads and its entry is recovered") {
    const stdfs::path root = nooked("twa-historia-dziennik-stary");

    History one{root, twa::codecs::json()};

    Entry head;
    head.steps = {Made{"A"}};

    head = recorded(root, head);

    const stdfs::path journal = root / ".twa" / "history" / "00000001.steps";

    {
        std::ofstream more{journal, std::ios::binary};

        more << '\x1e' << "{\"at\": 1, \"step\": {\"kind\": \"moved\", \"from\": \"a.mkv\", \"to\": \"A/a.mkv\"}}\n";
        more << '\x1e' << "{\"at\": 0, \"step\": {\"kind\": \"made\", \"at\": \"Z\"}}\n";
        more << '\x1e' << "{\"at\": 0, \"start\": 0}\n";
        more << '\x1e' << "{\"at\": 0, \"missed\": {\"at\": \"b.mkv\", \"why\": \"gone\"}}\n";
        more << '\x1e' << "{\"at\": 5, \"step\": {\"kind\": \"made\", \"at\": \"Y\"}}\n";
    }

    const std::vector<Entry> all = one.entries().get();

    SAME(all.size(), std::size_t{1});
    OUGHT(!all.empty() && all.front().steps == std::vector<Step>{Made{"A"}, Moved{"a.mkv", stdfs::path{"A"} / "a.mkv"}});
    OUGHT(!all.empty() && all.front().starts == std::vector<std::size_t>{0});
    OUGHT(!all.empty() && all.front().missed == std::vector<Missed>{Missed{"b.mkv", Amiss::gone}});

    aged(journal);
    aged(root / ".twa" / "history" / "00000001.json");

    const std::vector<Entry> closed = one.recovered().get();

    SAME(closed.size(), std::size_t{1});
    OUGHT(!closed.empty() && closed.front().finished && closed.front().ended == Ended::cut);
    OUGHT(!closed.empty() && closed.front().steps == all.front().steps);
    OUGHT(one.entries().get().front().finished);
}

// --- Owners of open entries ----------------------------------------------------------------------

// An entry whose execution died: its lock is free and its journal has stood still for ten minutes
// by the server's clock. Recovery settles it by the disk, so a step that came about without its
// outcome is in it, and closes it as cut.
TRIAL("History: an abandoned entry is closed by recovery as cut, with what the disk shows") {
    const stdfs::path root = nooked("twa-historia-porzucony");

    written(root / "a.mkv", "a");

    History one{root, twa::codecs::json()};

    {
        History::Writing writing =
            one.opened(Cause::tidy, std::nullopt, {{Made{"A"}, Moved{"a.mkv", stdfs::path{"A"} / "a.mkv"}}, {Made{"B"}}}).get();

        writing.started(0).get();

        std::error_code why;

        stdfs::create_directories(root / "A", why);

        writing.done({0, 0}, Made{"A"}).get();

        stdfs::rename(root / "a.mkv", root / "A" / "a.mkv", why);
    }

    OUGHT(one.running(1).get());
    OUGHT(one.recovered().get().empty());

    aged(root / ".twa" / "history" / "00000001.steps");

    OUGHT(!one.running(1).get());

    const std::vector<Entry> closed = one.recovered().get();

    SAME(closed.size(), std::size_t{1});

    if (closed.empty()) return;

    OUGHT(closed.front().finished);
    SAME(closed.front().ended, Ended::cut);
    SAME(closed.front().steps.size(), std::size_t{2});
    OUGHT(one.entries().get().front() == closed.front());
    OUGHT(!stdfs::exists(root / ".twa" / "locks" / "00000001"));
    OUGHT(!one.running(1).get());
    OUGHT(one.recovered().get().empty());
}

// An entry with a living owner is nobody else's to close or undo: one whose lock is held, and one
// whose lock is free but whose journal moved lately (its owner may sit on another computer).
TRIAL("History: an entry whose lock is held stays open, and so does one with a fresh journal") {
    const stdfs::path root = nooked("twa-historia-wlasciciel");

    History one{root, twa::codecs::json()};
    History other{root, twa::codecs::json()};

    {
        History::Writing writing = one.opened(Cause::tidy, std::nullopt, {{Made{"A"}}}).get();

        writing.started(0).get();

        aged(root / ".twa" / "history" / "00000001.steps");
        aged(root / ".twa" / "history" / "00000001.json");

        OUGHT(other.running(1).get());
        OUGHT(other.recovered().get().empty());
        OUGHT(!other.entries().get().front().finished);
    }

    written(root / ".twa" / "history" / "00000001.steps", inside(root / ".twa" / "history" / "00000001.steps"));

    OUGHT(other.running(1).get());
    OUGHT(other.recovered().get().empty());
    OUGHT(!other.entries().get().front().finished);
}

// An open entry in which nothing happened, not even a start, is no entry: recovery takes it away
// with its journal and its lock, as closing does for an execution that never started a placement.
TRIAL("History: an abandoned entry in which nothing happened goes away whole") {
    const stdfs::path root = nooked("twa-historia-porzucony-pusty");

    History one{root, twa::codecs::json()};

    (void)one.opened(Cause::tidy, std::nullopt, {{Made{"A"}}}).get();

    aged(root / ".twa" / "history" / "00000001.steps");

    OUGHT(one.recovered().get().empty());
    OUGHT(one.entries().get().empty());
    OUGHT(!stdfs::exists(root / ".twa" / "history" / "00000001.json"));
    OUGHT(!stdfs::exists(root / ".twa" / "history" / "00000001.steps"));
    OUGHT(!stdfs::exists(root / ".twa" / "locks" / "00000001"));
}

// --- Own moves and moves from outside ------------------------------------------------------------

// What twa did itself never comes back as a change from outside twa: neither the work of an entry
// the inventory does not hold yet (an execution that crashed before saving it), nor that of an
// entry still being written in another window. Everything else that changed still does.
TRIAL("History: twa's own entries never come back as changes from outside") {
    const stdfs::path root = nooked("twa-historia-wlasne");

    written(root / "a.mkv", "a");
    written(root / "b.mkv", "b");

    History one{root, twa::codecs::json()};
    History other{root, twa::codecs::json()};

    OUGHT(!noticed(one).has_value());

    std::error_code why;

    stdfs::create_directories(root / "A", why);
    stdfs::rename(root / "a.mkv", root / "A" / "a.mkv", why);

    Entry closed;
    closed.steps = {Made{"A"}, Moved{"a.mkv", stdfs::path{"A"} / "a.mkv"}};
    closed.starts = {0};
    closed.finished = true;

    (void)recorded(root, closed);

    History::Writing writing = other.opened(Cause::tidy, std::nullopt, {{Moved{"b.mkv", stdfs::path{"B"} / "b.mkv"}}}).get();

    writing.started(0).get();

    stdfs::create_directories(root / "B", why);
    stdfs::rename(root / "b.mkv", root / "B" / "b.mkv", why);

    written(root / "obcy.txt", "ktoś");

    const std::optional<Entry> got = noticed(one);

    OUGHT(got.has_value());
    OUGHT(got && got->steps == std::vector<Step>{Seen{Noticed::appeared, "obcy.txt"}});

    OUGHT(!noticed(one).has_value());

    writing.done({0, 0}, Moved{"b.mkv", stdfs::path{"B"} / "b.mkv"}).get();

    const std::optional<Entry> own = writing.closed(Ended::done).get();

    OUGHT(own.has_value());

    if (!own) return;

    other.inventoried(*own).get();

    OUGHT(!noticed(one).has_value());

    written(root / "B" / "obcy.srt", "ktoś");

    const std::optional<Entry> later = noticed(one);

    OUGHT(later && later->steps == std::vector<Step>{Seen{Noticed::appeared, stdfs::path{"B"} / "obcy.srt"}});
}

// The inventory after an execution reads again only the places its entry touched: what changed
// elsewhere in the meantime is still a change from outside.
TRIAL("History: the inventory after an execution takes in only what its entry touched") {
    const stdfs::path root = nooked("twa-historia-spis-po");

    written(root / "a.mkv", "a");

    History one{root, twa::codecs::json()};

    OUGHT(!noticed(one).has_value());

    std::error_code why;

    stdfs::create_directories(root / "Heat (1995)", why);
    stdfs::rename(root / "a.mkv", root / "Heat (1995)" / "Heat (1995).mkv", why);
    written(root / "obcy.txt", "ktoś");

    Entry own;
    own.steps = {Made{"Heat (1995)"}, Moved{"a.mkv", stdfs::path{"Heat (1995)"} / "Heat (1995).mkv"}};
    own.starts = {0};
    own.finished = true;

    own = recorded(root, own);

    one.inventoried(own).get();

    const std::optional<Entry> got = noticed(one);

    OUGHT(got && got->steps == std::vector<Step>{Seen{Noticed::appeared, "obcy.txt"}});
}

// Two windows or computers noticing a change at the same moment each claim their own number, by
// creating the entry file exclusively; neither entry overwrites the other.
TRIAL("History: changes from outside noticed at once by two histories take different numbers") {
    const stdfs::path root = nooked("twa-historia-spoza-naraz");

    written(root / "a.mkv", "a");

    History one{root, twa::codecs::json()};
    History other{root, twa::codecs::json()};

    OUGHT(!noticed(one).has_value());

    written(root / "obcy.txt", "ktoś");

    const Inventory now = twa::shelf::surveyed(root).get();

    talcite::Promise<std::optional<Entry>> first = one.noticed(now);
    talcite::Promise<std::optional<Entry>> second = other.noticed(now);

    const std::optional<Entry> a = std::move(first).get();
    const std::optional<Entry> b = std::move(second).get();

    // Which of the two sees the change depends on which saves the inventory first; whichever do,
    // each has its own number and its own readable entry.
    OUGHT(a.has_value() || b.has_value());
    OUGHT(!(a && b) || a->number != b->number);
    SAME(one.entries().get().size(), static_cast<std::size_t>(a.has_value()) + static_cast<std::size_t>(b.has_value()));
}

// An inventory written before it kept its entries holds every entry closed before it was saved:
// those do not come back, while one closed after it was saved stays out of the comparison too.
TRIAL("History: an old inventory holds the entries closed before it was saved") {
    const stdfs::path root = nooked("twa-historia-spis-stary");

    written(root / "A" / "a.mkv", "a");

    History one{root, twa::codecs::json()};

    OUGHT(!noticed(one).has_value());

    const std::string saved = inside(root / ".twa" / "inventory.json");
    const std::size_t cut = saved.find("\"applied\"");

    OUGHT(cut != std::string::npos);

    std::string old = saved.substr(0, saved.rfind(',', cut));

    old += "}\n";

    written(root / ".twa" / "inventory.json", old);

    std::error_code why;

    Entry before;
    before.steps = {Made{"Gone"}};
    before.finished = true;
    before = recorded(root, before);

    stdfs::last_write_time(root / ".twa" / "history" / "00000001.json",
                           stdfs::last_write_time(root / ".twa" / "inventory.json", why) - std::chrono::hours{1}, why);

    OUGHT(!noticed(one).has_value());
    OUGHT(inside(root / ".twa" / "inventory.json").find("\"applied\"") != std::string::npos);
}

// --- A library's trash period ---------------------------------------------------------------------

// A library keeps its own trash period in its description only when it has one; one that is not a
// count of days counts as none.
TRIAL("History: a library's own trash period comes back from its description") {
    const stdfs::path root = nooked("twa-historia-okres");

    Library made = film(root);

    twa::shelf::founded(made, twa::codecs::json()).get();

    OUGHT(inside(root / ".twa" / "library.json").find("trash_days") == std::string::npos);
    OUGHT(found(root).has_value() && !found(root)->trash_days.has_value());

    made.trash_days = 7;

    twa::shelf::founded(made, twa::codecs::json()).get();

    OUGHT(found(root).has_value() && found(root)->trash_days == 7);

    written(root / ".twa" / "library.json", "{\"realm\": \"film\", \"layout\": \"kodi\", \"trash_days\": -3}");

    OUGHT(found(root).has_value() && !found(root)->trash_days.has_value());
}

// So does its period of checking the sources again: none in a description that predates it, its
// own when it has one, and none for one that is no count of days.
TRIAL("History: a library's own period of checking the sources comes back from its description") {
    const stdfs::path root = nooked("twa-historia-zrodla");

    Library made = film(root);

    twa::shelf::founded(made, twa::codecs::json()).get();

    OUGHT(inside(root / ".twa" / "library.json").find("recheck_days") == std::string::npos);
    OUGHT(found(root).has_value() && !found(root)->recheck_days.has_value());

    made.recheck_days = 0;

    twa::shelf::founded(made, twa::codecs::json()).get();

    OUGHT(found(root).has_value() && found(root)->recheck_days == 0);

    written(root / ".twa" / "library.json", "{\"realm\": \"film\", \"layout\": \"kodi\", \"recheck_days\": 99999}");

    OUGHT(found(root).has_value() && !found(root)->recheck_days.has_value());
}
