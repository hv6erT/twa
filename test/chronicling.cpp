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

#include "proving.hpp"
#include "stage.hpp"

// The history of a library, and a library as a directory with `.twa`. Everything here runs on the
// pool and never returns to the loop, so the trials wait for promises directly (`await`).

namespace {

namespace stdfs = std::filesystem;

using twa::shelf::Amiss;
using twa::shelf::Cause;
using twa::shelf::Entry;
using twa::shelf::History;
using twa::shelf::Library;
using twa::shelf::Made;
using twa::shelf::Missed;
using twa::shelf::Moved;
using twa::shelf::Noticed;
using twa::shelf::Seen;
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

// The library that holds the path, waited for.
std::optional<Library> found(const stdfs::path& where) { return twa::shelf::found(where, twa::codecs::json()).await(); }

}

// --- A library on disk ---------------------------------------------------------------------------

TRIAL("History: founding lays down the description and the ignore files of four servers") {
    const stdfs::path root = nooked("twa-historia-zalozenie");

    twa::shelf::founded(film(root), twa::codecs::json()).await();

    const std::string told = inside(root / ".twa" / "library.json");

    ought(told.find("\"film\"") != std::string::npos);
    ought(told.find("\"jellyfin\"") != std::string::npos);

    same(inside(root / ".twa" / ".plexignore"), std::string{"*\n"});
    same(inside(root / ".twa" / ".embyignore"), std::string{"*\n"});
    ought(stdfs::exists(root / ".twa" / ".ignore"));
    ought(stdfs::exists(root / ".twa" / ".nomedia"));
    same(inside(root / ".twa" / ".ignore"), std::string{});
}

TRIAL("History: founding again changes the description and leaves the history") {
    const stdfs::path root = nooked("twa-historia-powtorka");

    twa::shelf::founded(film(root), twa::codecs::json()).await();

    written(root / ".twa" / "history" / "00000001.json", "{}");

    twa::shelf::founded(Library{root, twa::shelf::Layout::kodi, twa::shelf::Realm::music}, twa::codecs::json()).await();

    const std::optional<Library> got = found(root);

    ought(got.has_value());
    ought(got.has_value() && got->layout == twa::shelf::Layout::kodi);
    ought(got.has_value() && got->realm == twa::shelf::Realm::music);
    ought(stdfs::exists(root / ".twa" / "history" / "00000001.json"));
}

TRIAL("History: a library is looked for from the directory upward, and the deepest wins") {
    const stdfs::path root = nooked("twa-historia-szukanie");

    std::error_code why;

    stdfs::create_directories(root / "Seriale" / "Firefly (2002)" / "Season 01", why);
    stdfs::create_directories(root / "Luzem", why);

    twa::shelf::founded(film(root), twa::codecs::json()).await();
    twa::shelf::founded(film(root / "Seriale"), twa::codecs::json()).await();

    const std::optional<Library> deep = found(root / "Seriale" / "Firefly (2002)" / "Season 01");
    const std::optional<Library> shallow = found(root / "Luzem");

    ought(deep.has_value() && deep->root == (root / "Seriale").lexically_normal());
    ought(shallow.has_value() && shallow->root == root.lexically_normal());

    ought(!found(root.parent_path()).has_value() || found(root.parent_path())->root != root);
}

// A forgotten library does not hide the one it lies in, and is no longer found itself. Founding it
// again brings it back, with its history.
TRIAL("History: forgetting switches a library off without touching its history, and founding brings it back") {
    const stdfs::path root = nooked("twa-historia-zapomnienie");

    std::error_code why;

    stdfs::create_directories(root / "Filmy", why);

    twa::shelf::founded(film(root), twa::codecs::json()).await();
    twa::shelf::founded(film(root / "Filmy"), twa::codecs::json()).await();

    written(root / "Filmy" / ".twa" / "history" / "00000001.json", "{}");

    twa::shelf::forgotten(root / "Filmy", twa::codecs::json()).await();

    const std::optional<Library> outer = found(root / "Filmy");

    ought(outer.has_value() && outer->root == root.lexically_normal());
    ought(stdfs::exists(root / "Filmy" / ".twa" / "history" / "00000001.json"));

    twa::shelf::founded(film(root / "Filmy"), twa::codecs::json()).await();

    const std::optional<Library> back = found(root / "Filmy");

    ought(back.has_value() && back->root == (root / "Filmy").lexically_normal());
}

TRIAL("History: forgetting a directory without .twa creates nothing") {
    const stdfs::path root = nooked("twa-historia-bez-twa");

    twa::shelf::forgotten(root, twa::codecs::json()).await();

    ought(!stdfs::exists(root / ".twa"));
}

// An unreadable description means a plain directory, not an exception: the panel must not stop
// over one broken file.
TRIAL("History: a damaged library description means no library") {
    const stdfs::path root = nooked("twa-historia-uszkodzony-opis");

    written(root / ".twa" / "library.json", "{\"realm\": \"film\", \"layout\": 5");
    ought(!found(root).has_value());

    written(root / ".twa" / "library.json", "{\"realm\": \"teatr\", \"layout\": \"kodi\"}");
    ought(!found(root).has_value());
}

// Migration from the old list in the settings: a root that exists and has no `.twa` gets one; one
// that does not exist (a disconnected drive) is left alone; a forgotten one stays forgotten.
TRIAL("History: migration from the list creates .twa only where it is missing and the directory exists") {
    const stdfs::path root = nooked("twa-historia-przejscie");

    std::error_code why;

    stdfs::create_directories(root / "Stara", why);
    stdfs::create_directories(root / "Zapomniana", why);

    twa::shelf::founded(film(root / "Zapomniana"), twa::codecs::json()).await();
    twa::shelf::forgotten(root / "Zapomniana", twa::codecs::json()).await();

    twa::shelf::migrated({Library{root / "Stara", twa::shelf::Layout::plex, twa::shelf::Realm::film},
                          film(root / "Odpieta"), film(root / "Zapomniana")},
                         twa::codecs::json())
        .await();

    const std::optional<Library> old = found(root / "Stara");

    ought(old.has_value() && old->layout == twa::shelf::Layout::plex);
    ought(!stdfs::exists(root / "Odpieta"));
    ought(!found(root / "Zapomniana").has_value());
}

// A `.twa` without a description is a founding halfway done: the directory exists, the
// description is still being written. Migration asks about the description, not about the
// directory, because a second visit at the same moment would see `.twa`, skip founding and find no
// library.
TRIAL("History: migration founds a library whose .twa stands without a description") {
    const stdfs::path root = nooked("twa-historia-bez-opisu");

    std::error_code why;

    stdfs::create_directories(root / ".twa", why);

    twa::shelf::migrated({film(root)}, twa::codecs::json()).await();

    ought(found(root).has_value());
}

// A root from the list where `.twa` cannot be created (here a file stands in place of the
// directory, just as nothing can be created on read-only media) does not break the migration: the
// following roots get theirs, and visits waiting for the migration go on.
TRIAL("History: a root that cannot be written does not stop the migration") {
    const stdfs::path root = nooked("twa-historia-przejscie-opor");

    std::error_code why;

    stdfs::create_directories(root / "Oporna", why);
    stdfs::create_directories(root / "Dobra", why);

    std::ofstream{root / "Oporna" / ".twa", std::ios::binary} << "plik";

    twa::shelf::migrated({film(root / "Oporna"), film(root / "Dobra")}, twa::codecs::json()).await();

    ought(!found(root / "Oporna").has_value());
    ought(found(root / "Dobra").has_value());
}

// --- Entries -------------------------------------------------------------------------------------

TRIAL("History: an entry is created unfinished and comes back with every kind of step") {
    const stdfs::path root = nooked("twa-historia-wpisy");

    History one{root, twa::codecs::json()};

    Entry made = one.begun(Cause::tidy).await();

    same(made.number, std::uint64_t{1});
    ought(!made.finished);
    ought(stdfs::exists(root / ".twa" / "history" / "00000001.json"));

    made.steps = {Made{"Heat (1995)"},
                  Moved{"heat.mkv", stdfs::path{"Heat (1995)"} / "Heat (1995).mkv"},
                  Wrote{stdfs::path{"Heat (1995)"} / "Heat (1995).nfo", false},
                  Trashed{"sample.mkv"},
                  Seen{Noticed::altered, "Łódź nocą (1970).mkv"}};
    made.starts = {0, 3, 5};
    made.finished = true;

    one.noted(made).await();

    const std::vector<Entry> all = one.entries().await();

    same(all.size(), std::size_t{1});
    ought(all.size() == 1 && all.front() == made);

    same(one.begun(Cause::undo).await().number, std::uint64_t{2});

    Entry again = one.begun(Cause::redo).await();

    again.finished = true;

    one.noted(again).await();

    same(one.entries().await().back().cause, Cause::redo);
}

// Two twa windows, or two computers, on one library: each has its own history in memory, and the
// numbers are counted from the disk. A number is claimed by creating its file exclusively, so
// sixteen entries begun at once get sixteen different numbers and every file belongs to its own
// entry; taking "highest + 1" alone would let the second entry replace the first.
TRIAL("History: entries begun at once from many histories get different numbers") {
    const stdfs::path root = nooked("twa-historia-naraz");

    std::vector<History> many;

    for (int at = 0; at < 16; ++at) many.emplace_back(root, twa::codecs::json());

    std::vector<talcite::Promise<Entry>> going;

    for (History& one : many) {
        going.push_back(one.begun(Cause::tidy));
        going.back().start();
    }

    std::vector<std::uint64_t> numbers;

    for (talcite::Promise<Entry>& one : going) numbers.push_back(one.await().number);

    std::sort(numbers.begin(), numbers.end());

    same(static_cast<std::size_t>(std::unique(numbers.begin(), numbers.end()) - numbers.begin()), std::size_t{16});
    same(many.front().entries().await().size(), std::size_t{16});
}

// A path in a history file is relative and always uses a forward slash: the same history on every
// system. An entry in progress keeps new steps in the journal, a closed one in the entry file;
// both write the same way.
TRIAL("History: paths in the file are relative and use a forward slash") {
    const stdfs::path root = nooked("twa-historia-ukosnik");

    History one{root, twa::codecs::json()};

    Entry made = one.begun(Cause::tidy).await();

    made.steps = {Moved{"a.mkv", stdfs::path{"Heat (1995)"} / "Heat (1995).mkv"}};

    one.noted(made).await();

    const std::string journaled = inside(root / ".twa" / "history" / "00000001.steps");

    ought(journaled.find("Heat (1995)/Heat (1995).mkv") != std::string::npos);
    ought(journaled.find(talcite::fs::to_string(root)) == std::string::npos);

    made.finished = true;

    one.noted(made).await();

    const std::string told = inside(root / ".twa" / "history" / "00000001.json");

    ought(told.find("Heat (1995)/Heat (1995).mkv") != std::string::npos);
    ought(told.find(talcite::fs::to_string(root)) == std::string::npos);
}

// A name with JSON syntax characters is data: the entry comes back with it character for
// character. A name outside UTF-8 (on POSIX, Latin-1 bytes from an old archive) does not break
// writing the entry: the same path comes back, and the file holds valid UTF-8. A JSON library that
// throws on a bad byte would lose the entry.
TRIAL("History: names with JSON syntax and outside UTF-8 come back byte for byte") {
    const stdfs::path root = nooked("twa-historia-obce-nazwy");

    History one{root, twa::codecs::json()};

    Entry made = one.begun(Cause::tidy).await();

    const stdfs::path hostile = talcite::fs::from_string("a\"}, \"steps\": [], \"x\": \"\\\n.mkv");

#ifdef _WIN32
    const stdfs::path broken = stdfs::path{std::wstring{L"Am"} + wchar_t{0xD800} + L"lie.mkv"};
#else
    const stdfs::path broken = stdfs::path{std::string{"Am\xE9lie.mkv"}};
#endif

    made.steps = {Moved{hostile, stdfs::path{"Heat (1995)"} / "Heat (1995).mkv"}, Trashed{broken}};
    made.finished = true;

    one.noted(made).await();

    const std::vector<Entry> all = one.entries().await();

    same(all.size(), std::size_t{1});
    ought(!all.empty() && all.front().steps == made.steps);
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

    ought(!one.noticed().await().has_value());
    ought(stdfs::exists(root / ".twa" / "inventory.json"));
    ought(!one.noticed().await().has_value());
}

// A damaged entry is skipped, its file is left untouched, and its number still belongs to it.
TRIAL("History: a damaged entry takes neither the rest nor its own number") {
    const stdfs::path root = nooked("twa-historia-uszkodzony-wpis");

    History one{root, twa::codecs::json()};

    (void)one.begun(Cause::tidy).await();

    written(root / ".twa" / "history" / "00000002.json", "{ zepsute");

    Entry third = one.begun(Cause::tidy).await();

    same(third.number, std::uint64_t{3});

    const std::vector<Entry> all = one.entries().await();

    same(all.size(), std::size_t{2});
    ought(all.size() == 2 && all.front().number == 1 && all.back().number == 3);
    same(inside(root / ".twa" / "history" / "00000002.json"), std::string{"{ zepsute"});
}

// --- Changes from outside twa --------------------------------------------------------------------

TRIAL("History: the first inventory reports nothing, and without changes there is no entry") {
    const stdfs::path root = nooked("twa-historia-pierwszy-spis");

    written(root / "Heat (1995)" / "Heat (1995).mkv", "x");

    History one{root, twa::codecs::json()};

    ought(!one.noticed().await().has_value());
    ought(stdfs::exists(root / ".twa" / "inventory.json"));
    ought(!one.noticed().await().has_value());
    ought(one.entries().await().empty());
}

TRIAL("History: an appearance, a disappearance and a change from outside twa make one entry, without .twa") {
    const stdfs::path root = nooked("twa-historia-zmiany");

    written(root / "stary.mkv", "x");
    written(root / "zmieniany.mkv", "x");

    History one{root, twa::codecs::json()};

    (void)one.noticed().await();

    std::error_code why;

    stdfs::remove(root / "stary.mkv", why);
    written(root / "zmieniany.mkv", "xxxx");
    written(root / "Nowy" / "nowy.mkv", "x");
    written(root / ".twa" / "trash" / "7" / "film.mkv", "x");

    const std::optional<Entry> got = one.noticed().await();

    ought(got.has_value());

    if (!got) return;

    same(got->cause, Cause::outside);
    ought(got->finished);

    const std::vector<twa::shelf::Step> wanted{Seen{Noticed::appeared, "Nowy"},
                                               Seen{Noticed::appeared, stdfs::path{"Nowy"} / "nowy.mkv"},
                                               Seen{Noticed::vanished, "stary.mkv"},
                                               Seen{Noticed::altered, "zmieniany.mkv"}};

    ought(got->steps == wanted);
    same(one.entries().await().size(), std::size_t{1});
    ought(!one.noticed().await().has_value());
}

// After a plan is executed the inventory takes in what twa did; otherwise it would come back as a
// change from outside twa.
TRIAL("History: the inventory after execution does not report twa's own changes") {
    const stdfs::path root = nooked("twa-historia-spis-po");

    written(root / "a.mkv", "x");

    History one{root, twa::codecs::json()};

    (void)one.noticed().await();

    written(root / "Heat (1995)" / "Heat (1995).mkv", "x");

    one.inventoried().await();

    ought(!one.noticed().await().has_value());
}

// --- Trash and previous versions -----------------------------------------------------------------

TRIAL("History: the trash and previous versions lie under the entry's number") {
    const stdfs::path root = nooked("twa-historia-kosz");

    History one{root, twa::codecs::json()};

    Entry made;
    made.number = 12;

    ought(one.trash(made, "a/b.mkv") == root / ".twa" / "trash" / "12" / "a/b.mkv");
    ought(one.kept(made, "a/b.nfo") == root / ".twa" / "kept" / "12" / "a/b.nfo");
}

TRIAL("History: sweeping the trash removes only what is older than the threshold") {
    const stdfs::path root = nooked("twa-historia-sprzatanie");

    History one{root, twa::codecs::json()};

    Entry old = one.begun(Cause::tidy).await();

    old.when -= std::chrono::days{40};
    old.finished = true;

    one.noted(old).await();

    Entry fresh = one.begun(Cause::tidy).await();

    written(one.trash(old, "film.mkv"), "x");
    written(one.trash(fresh, "film.mkv"), "x");
    written(root / ".twa" / "trash" / "99" / "sierota.mkv", "x");

    same(one.swept(std::chrono::days{30}).await(), std::size_t{1});

    ought(!stdfs::exists(root / ".twa" / "trash" / "1"));
    ought(stdfs::exists(one.trash(fresh, "film.mkv")));
    ought(stdfs::exists(root / ".twa" / "trash" / "99" / "sierota.mkv"));
    same(one.entries().await().size(), std::size_t{2});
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

    (void)one.noticed().await();

    std::error_code why;

    const auto kept = stdfs::last_write_time(root / "rozmiar.mkv", why);

    stdfs::last_write_time(root / "czas.mkv", kept - std::chrono::hours{48}, why);

    written(root / "rozmiar.mkv", "abcdefgh");
    stdfs::last_write_time(root / "rozmiar.mkv", kept, why);

    written(root / "Katalog" / "nowy.mkv", "x");
    stdfs::last_write_time(root / "Katalog", kept + std::chrono::hours{1}, why);

    const std::optional<Entry> got = one.noticed().await();

    ought(got.has_value());

    if (!got) return;

    const std::vector<twa::shelf::Step> wanted{Seen{Noticed::appeared, stdfs::path{"Katalog"} / "nowy.mkv"},
                                               Seen{Noticed::altered, "czas.mkv"},
                                               Seen{Noticed::altered, "rozmiar.mkv"}};

    ought(got->steps == wanted);
}

// FAT time: a granularity of two seconds and an hour's shift after a daylight saving change are not
// a change of the file. Three seconds, and an hour and three seconds, are.
TRIAL("History: the FAT granularity and a one-hour shift are not a change") {
    const stdfs::path root = nooked("twa-historia-fat");

    for (const char* one : {"dwie.mkv", "godzina.mkv", "wstecz.mkv", "trzy.mkv", "godzina-trzy.mkv"})
        written(root / one, "abcd");

    History one{root, twa::codecs::json()};

    (void)one.noticed().await();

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

    const std::optional<Entry> got = one.noticed().await();

    ought(got.has_value());

    if (!got) return;

    const std::vector<twa::shelf::Step> wanted{Seen{Noticed::altered, "godzina-trzy.mkv"},
                                               Seen{Noticed::altered, "trzy.mkv"}};

    ought(got->steps == wanted);
}

// An entry file whose number inside disagrees with its name belongs to someone else or was moved
// by hand; undoing by the wrong number would reach into the wrong trash.
TRIAL("History: an entry whose number disagrees with its file name is skipped") {
    const stdfs::path root = nooked("twa-historia-numer");

    History one{root, twa::codecs::json()};

    Entry made = one.begun(Cause::tidy).await();

    one.noted(made).await();

    std::error_code why;

    stdfs::copy_file(root / ".twa" / "history" / "00000001.json", root / ".twa" / "history" / "00000005.json", why);

    same(one.entries().await().size(), std::size_t{1});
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

    same(one.swept(std::chrono::days{30}).await(), std::size_t{1});
    ought(!stdfs::exists(root / ".twa" / "trash" / "99"));
}

// --- The entry journal ---------------------------------------------------------------------------

// An entry that only grows appends its new steps and misses to the journal next to it; the entry
// file stays as `begun` laid it down. Reading joins the two. A truncated last record (an
// interrupted write) and a repeated record do not spoil the entry. Closing writes the whole entry
// and removes the journal.
TRIAL("History: an entry in progress appends to the journal, and reading joins the entry file with the journal") {
    const stdfs::path root = nooked("twa-historia-dziennik");

    History one{root, twa::codecs::json()};

    Entry made = one.begun(Cause::tidy).await();

    const stdfs::path file = root / ".twa" / "history" / "00000001.json";
    const stdfs::path journal = root / ".twa" / "history" / "00000001.steps";
    const std::uintmax_t begun = stdfs::file_size(file);

    made.steps = {Made{"A"}};

    one.noted(made).await();

    made.steps.push_back(Moved{"a.mkv", "A/a.mkv"});
    made.missed = {Missed{"b.mkv", Amiss::gone}};

    one.noted(made).await();

    same(stdfs::file_size(file), begun);
    ought(stdfs::exists(journal));
    ought(one.entries().await().front() == made);

    const std::string said = inside(journal);

    {
        std::ofstream more{journal, std::ios::binary | std::ios::app};

        more << '\x1e' << "{\"at\": 0, \"step\": {\"kind\": \"made\", \"at\": \"Z\"}}\n";
        more << '\x1e' << "{\"at\": 5, \"step\": {\"kind\": \"made\", \"at\": \"Y\"}}\n";
        more << '\x1e' << "{\"at\": 2, \"st";
    }

    ought(one.entries().await().front() == made);

    made.finished = true;

    one.noted(made).await();

    ought(!stdfs::exists(journal));
    ought(one.entries().await().front() == made);
    ought(said.find("A/a.mkv") != std::string::npos);

    // A journal left next to a closed entry (an interrupted removal) does not count at all.
    std::ofstream{journal, std::ios::binary} << '\x1e' << "{\"at\": 2, \"step\": {\"kind\": \"made\", \"at\": \"X\"}}\n";

    ought(one.entries().await().front() == made);
}

// Item boundaries go into the journal like steps and come back from it. A repeated boundary is
// skipped, while a boundary with a gap in the numbers, one going backward or one past the last step
// ends the reading of the journal. A boundary equal to the number of steps is fine: an open item in
// which nothing has happened yet. An entry that lost boundaries is written whole.
TRIAL("History: item boundaries go through the journal, and malformed ones end its reading") {
    const stdfs::path root = nooked("twa-historia-granice");

    History one{root, twa::codecs::json()};

    Entry made = one.begun(Cause::tidy).await();

    const stdfs::path file = root / ".twa" / "history" / "00000001.json";
    const stdfs::path journal = root / ".twa" / "history" / "00000001.steps";
    const std::uintmax_t begun = stdfs::file_size(file);

    made.steps = {Made{"A"}, Moved{"a.mkv", "A/a.mkv"}};
    made.starts = {0};

    one.noted(made).await();

    made.steps.push_back(Moved{"b.mkv", "B/b.mkv"});
    made.starts.push_back(2);

    one.noted(made).await();

    same(stdfs::file_size(file), begun);
    ought(one.entries().await().front() == made);

    const std::string said = inside(journal);

    std::size_t records = 0;

    for (std::size_t at = said.find("\"start\""); at != std::string::npos; at = said.find("\"start\"", at + 1)) ++records;

    same(records, std::size_t{2});

    const auto read_with = [&](const std::string& record) {
        std::ofstream{journal, std::ios::binary} << said << '\x1e' << record << "\n";

        return one.entries().await().front().starts;
    };

    same(read_with("{\"at\": 1, \"start\": 2}"), (std::vector<std::size_t>{0, 2}));
    same(read_with("{\"at\": 1, \"start\": 2}\n\x1e{\"at\": 2, \"start\": 3}"), (std::vector<std::size_t>{0, 2, 3}));
    same(read_with("{\"at\": 2, \"start\": 3}"), (std::vector<std::size_t>{0, 2, 3}));
    same(read_with("{\"at\": 3, \"start\": 3}"), (std::vector<std::size_t>{0, 2}));
    same(read_with("{\"at\": 2, \"start\": 2}"), (std::vector<std::size_t>{0, 2}));
    same(read_with("{\"at\": 2, \"start\": 4}"), (std::vector<std::size_t>{0, 2}));
    same(read_with("{\"at\": 2, \"start\": -1}"), (std::vector<std::size_t>{0, 2}));

    std::ofstream{journal, std::ios::binary} << said;

    made.starts = {0, 1};

    one.noted(made).await();

    ought(!stdfs::exists(journal));
    ought(one.entries().await().front() == made);

    made.starts = {0};

    one.noted(made).await();

    ought(one.entries().await().front() == made);

    // The first boundary is always zero: an item starts at the first step.
    Entry other = one.begun(Cause::tidy).await();

    other.steps = {Made{"B"}};
    other.starts = {1};

    one.noted(other).await();

    ought(one.entries().await().back().starts.empty());
}

// Boundaries in an entry file: increasing and no further than just past the last step, otherwise
// the entry is damaged.
TRIAL("History: malformed item boundaries in the file spoil the entry") {
    const stdfs::path root = nooked("twa-historia-granice-plik");

    History one{root, twa::codecs::json()};

    const auto written = [&root](int number, const std::string& starts) {
        std::string name = std::to_string(number);

        name.insert(0, 8 - name.size(), '0');
        name += ".json";

        std::error_code why;

        stdfs::create_directories(root / ".twa" / "history", why);

        std::ofstream{root / ".twa" / "history" / name, std::ios::binary}
            << "{\"version\":1,\"number\":" << number
            << ",\"when\":0,\"cause\":\"tidy\",\"finished\":true,"
               "\"steps\":[{\"kind\": \"made\", \"at\": \"Z\"}],\"starts\":"
            << starts << "}";
    };

    written(1, "[0,1]");
    written(7, "[1]");
    written(2, "[0,0]");
    written(3, "[2]");
    written(4, "\"a\"");
    written(5, "[-1]");
    written(6, "[0,\"b\"]");

    const std::vector<Entry> all = one.entries().await();

    same(all.size(), std::size_t{1});
    same(all.front().starts, (std::vector<std::size_t>{0, 1}));
}

// An entry changed otherwise than by appending (a step replaced) is written whole, and the journal
// goes away, because it would speak of other steps. A history that did not begin the entry also
// writes it whole.
TRIAL("History: an entry changed otherwise than by appending is written whole") {
    const stdfs::path root = nooked("twa-historia-dziennik-calosc");

    History one{root, twa::codecs::json()};

    Entry made = one.begun(Cause::tidy).await();

    const stdfs::path journal = root / ".twa" / "history" / "00000001.steps";

    made.steps = {Made{"A"}};

    one.noted(made).await();

    ought(stdfs::exists(journal));

    made.steps = {Made{"B"}};

    one.noted(made).await();

    ought(!stdfs::exists(journal));
    ought(one.entries().await().front() == made);

    // Shorter, or with a different moment: also whole.
    made.steps = {Made{"B"}, Made{"C"}};

    one.noted(made).await();

    made.steps = {Made{"B"}};

    one.noted(made).await();

    ought(one.entries().await().front() == made);

    made.when += std::chrono::seconds{5};
    made.steps.push_back(Made{"D"});

    one.noted(made).await();

    ought(one.entries().await().front() == made);

    History other{root, twa::codecs::json()};

    made.steps.push_back(Made{"C"});

    other.noted(made).await();

    ought(!stdfs::exists(journal));
    ought(other.entries().await().front() == made);
}
