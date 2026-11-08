#include "twa/plan.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/listings.hpp"
#include "twa/match.hpp"

#include "approvals.hpp"
#include "clocks.hpp"
#include "drafts.hpp"
#include "recorded.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// What the person approved, and the prints by which twa knows a file again (approvals.cpp). An
// approval is a step of the library history, so undo and redo take it back and bring it again with
// the moves of its entry; the ledger is the history folded, kept in .twa/approvals.json. Everything
// runs on the pool, so the trials wait on the promises directly (`get`).

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

// A path from a UTF-8 string.
stdfs::path pathed(const std::string& one) { return talcite::fs::from_string(one); }

// Writes a file under the root, creating its folders, and returns its path.
stdfs::path put(const stdfs::path& root, const std::string& relative, const std::string& content = "x") {
    const stdfs::path where = root / pathed(relative);

    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << content;

    return where;
}

// A film library in the Jellyfin layout at the root.
Library film(const stdfs::path& root) { return Library{root, Layout::jellyfin, Realm::film}; }

// The history of the library at the root.
History chronicle(const stdfs::path& root) { return History{root, twa::codecs::json()}; }

// An approval to follow a film from TMDB.
Approval following(const std::string& title, int year, const std::string& id) {
    Approval made;
    made.source = "tmdb";
    made.id = id;
    made.card.identity.kind = Kind::movie;
    made.card.identity.title = title;
    made.card.identity.years.from = year;

    return made;
}

// A plan of one certain item at `at` whose only step is an approval.
Plan approving(const stdfs::path& root, const stdfs::path& at, Approved step) {
    Plan made;
    made.library = film(root);

    Placement one;
    one.from = at;
    one.to = at;
    one.standing = Standing::certain;
    one.steps.push_back(std::move(step));

    made.placements.push_back(std::move(one));

    return made;
}

// The approval in force for a print, as the ledger of the library tells it now.
std::optional<Approval> held(const stdfs::path& root, const std::string& print) {
    const Ledger ledger = ledgered(root, twa::codecs::json()).whole;

    const Approval* found = ledger.find(print);

    return found != nullptr ? std::optional{*found} : std::nullopt;
}

// Sets a file's change time a given number of seconds after the epoch, so that two writes within
// one second still differ.
void touched(const stdfs::path& where, std::int64_t at) {
    std::error_code why;

    stdfs::last_write_time(where, stdfs::file_time_type{std::chrono::seconds{at}}, why);
}

// A file's change time in seconds since the epoch, as twa's files keep it.
std::int64_t epoch(const stdfs::path& where) {
    std::error_code why;

    return twa::clocked(stdfs::last_write_time(where, why)).time_since_epoch().count();
}

// Approves the item at `at` in the library at `root`, as an execution of the plan window would: an
// entry of the history with its `Approved` step, under the print of the item's principal file read
// from `file`.
void approved_as(const stdfs::path& root, const stdfs::path& file, const std::string& at, const Approval& one) {
    const std::optional<std::string> print = printed(file);

    OUGHT(print.has_value());

    if (!print) return;

    (void)carried(chronicle(root), approving(root, pathed(at), Approved{*print, pathed(at), std::nullopt, one})).get();
}

// The item of a plan at `from`, or null.
const Placement* placed(const Plan& plan, const std::string& from) {
    for (const Placement& one : plan.placements)
        if (one.from == pathed(from)) return &one;

    return nullptr;
}

// Whether an item writes an NFO.
bool noting(const Placement& one) {
    return std::any_of(one.steps.begin(), one.steps.end(), [](const Step& step) { return std::holds_alternative<Wrote>(step); });
}

}

// A print belongs to the bytes, not to the name: a file moved and renamed keeps it, another content
// of the same size changes it. A large file is printed by its ends, so a change in its middle keeps
// the print; that is the price of not reading whole films.
TRIAL("Approval: a print follows the bytes of a file, by its ends when it is large") {
    const stdfs::path root = nooked("twa-odcisk");

    const stdfs::path small = put(root, "a/Heat.1995.mkv", "film");
    const std::optional<std::string> first = printed(small);

    OUGHT(first.has_value());
    OUGHT(first->starts_with("4-"));

    std::error_code why;

    stdfs::create_directories(root / "b", why);
    stdfs::rename(small, root / "b" / "Heat (1995).mkv", why);

    SAME(printed(root / "b" / "Heat (1995).mkv"), first);

    put(root, "b/Heat (1995).mkv", "flim");

    OUGHT(printed(root / "b" / "Heat (1995).mkv") != first);

    std::string big(300 * 1024, 'a');

    put(root, "big.mkv", big);

    const std::optional<std::string> whole = printed(root / "big.mkv");

    big[150 * 1024] = 'b';
    put(root, "big.mkv", big);

    SAME(printed(root / "big.mkv"), whole);

    big[10] = 'b';
    put(root, "big.mkv", big);

    OUGHT(printed(root / "big.mkv") != whole);

    big[big.size() - 10] = 'b';
    put(root, "big.mkv", big);

    OUGHT(printed(root / "big.mkv") != whole);

    OUGHT(!printed(root / "missing.mkv").has_value());
}

// The file that stands for an item: the file itself; in a folder its first film in byte order,
// never a hidden file or bonus material; the film of the first disc; a disc image; the first track
// of an album; and in a series the first episode of its first season. The folder itself never.
TRIAL("Approval: the principal file of an item") {
    const stdfs::path root = nooked("twa-glowny");

    put(root, "Heat.1995.mkv");
    SAME(principal(root, pathed("Heat.1995.mkv")), std::optional{root / "Heat.1995.mkv"});

    put(root, "Alien (1979)/._Alien.mkv");
    put(root, "Alien (1979)/Alien-trailer.mkv");
    put(root, "Alien (1979)/b.mkv");
    put(root, "Alien (1979)/a.mkv");
    SAME(principal(root, pathed("Alien (1979)")), std::optional{root / "Alien (1979)" / "a.mkv"});

    put(root, "Ran (1985)/CD2/ran.avi");
    put(root, "Ran (1985)/CD1/ran.avi");
    SAME(principal(root, pathed("Ran (1985)")), std::optional{root / "Ran (1985)" / "CD1" / "ran.avi"});

    put(root, "Lalka (1968)/VIDEO_TS/VTS_01_1.VOB");
    SAME(principal(root, pathed("Lalka (1968)")), std::optional{root / "Lalka (1968)" / "VIDEO_TS"});

    put(root, "Pink Floyd - The Wall/02 Thin Ice.flac");
    put(root, "Pink Floyd - The Wall/01 In the Flesh.flac");
    put(root, "Pink Floyd - The Wall/folder.jpg");
    SAME(principal(root, pathed("Pink Floyd - The Wall")), std::optional{root / "Pink Floyd - The Wall" / "01 In the Flesh.flac"});

    put(root, "Dark (2017)/Season 2/Dark S02E01.mkv");
    put(root, "Dark (2017)/Season 1/Dark S01E02.mkv");
    put(root, "Dark (2017)/Season 1/Dark S01E01.mkv");
    put(root, "Dark (2017)/Extras/Dark - making of.mkv");
    SAME(principal(root, pathed("Dark (2017)")), std::optional{root / "Dark (2017)" / "Season 1" / "Dark S01E01.mkv"});

    put(root, "Empty/poster.jpg");
    OUGHT(!principal(root, pathed("Empty")).has_value());
    OUGHT(!principal(root, pathed("Nowhere")).has_value());
}

// The prints of the items are kept under the path of the principal file with its size and change
// time, and a file that changed neither is not read again: here its bytes changed behind twa's back
// while its size and time stayed, and the kept print still answers. A changed time or size reads it
// anew. What nobody asked about drops out when the prints are written; a look that must not write
// (the lens) takes only what is kept.
TRIAL("Approval: prints are kept by size and change time, and only the asked ones are written") {
    const stdfs::path root = nooked("twa-odciski");
    const twa::codecs::Json codec = twa::codecs::json();

    const stdfs::path heat = put(root, "Heat (1995)/Heat (1995).mkv", "film");
    const stdfs::path alien = put(root, "Alien.1979.mkv", "obcy");

    touched(heat, 1'000'000);
    touched(alien, 1'000'000);

    Prints prints = Prints::recalled(root, codec);

    OUGHT(!prints.known(root, pathed("Heat (1995)")).has_value());

    const std::optional<std::string> first = prints.of(root, pathed("Heat (1995)"));

    OUGHT(first.has_value());
    OUGHT(prints.of(root, pathed("Alien.1979.mkv")).has_value());
    OUGHT(prints.changed());

    prints.kept(root, codec, Prints::Keeping::asked).get();

    Prints again = Prints::recalled(root, codec);

    SAME(again.known(root, pathed("Heat (1995)")), first);
    OUGHT(!again.changed());

    put(root, "Heat (1995)/Heat (1995).mkv", "flim");
    touched(heat, 1'000'000);

    SAME(again.of(root, pathed("Heat (1995)")), first);
    OUGHT(!again.changed());

    touched(heat, 1'000'005);

    const std::optional<std::string> second = again.of(root, pathed("Heat (1995)"));

    OUGHT(second.has_value());
    OUGHT(second != first);
    OUGHT(again.changed());

    // So does a changed size with the same time.
    put(root, "Heat (1995)/Heat (1995).mkv", "film, inna wersja");
    touched(heat, 1'000'005);

    const std::optional<std::string> third = again.of(root, pathed("Heat (1995)"));

    OUGHT(third.has_value());
    OUGHT(third != second);

    again.kept(root, codec, Prints::Keeping::asked).get();

    const Prints last = Prints::recalled(root, codec);

    SAME(last.known(root, pathed("Heat (1995)")), third);
    OUGHT(!last.known(root, pathed("Alien.1979.mkv")).has_value());
}

// The prints of many items at once (in lanes) are those each would have alone: what is kept
// answers, what is not kept is read and kept only when reading, an item without a principal file
// has none, and the files asked about while reading are the ones written afterwards.
TRIAL("Approval: the prints of many items at once are those of each alone") {
    const stdfs::path root = nooked("twa-odciski-naraz");
    const twa::codecs::Json codec = twa::codecs::json();

    const stdfs::path heat = put(root, "Heat (1995)/Heat (1995).mkv", "film");
    const stdfs::path alien = put(root, "Alien.1979.mkv", "obcy");
    const stdfs::path ronin = put(root, "Ronin (1998)/Ronin (1998).mkv", "ronin");

    stdfs::create_directories(root / "Pusty (2000)");

    touched(heat, 1'000'000);
    touched(alien, 1'000'000);
    touched(ronin, 1'000'000);

    Prints alone = Prints::recalled(root, codec);

    const std::optional<std::string> kept = alone.of(root, pathed("Heat (1995)"));

    alone.kept(root, codec, Prints::Keeping::asked).get();

    const std::vector<stdfs::path> asked{pathed("Heat (1995)"), pathed("Alien.1979.mkv"), pathed("Pusty (2000)"), pathed("Ronin (1998)")};

    // Without reading: the kept print only.
    Prints looking = Prints::recalled(root, codec);

    const std::vector<std::optional<std::string>> seen = looking.all_of(root, asked, false, std::make_shared<twa::shelf::Listings>());

    OUGHT(seen.size() == 4);
    SAME(seen[0], kept);
    OUGHT(!seen[1] && !seen[2] && !seen[3]);
    OUGHT(!looking.changed());

    // Reading: each as `of` gives it, and what was read is kept.
    Prints reading = Prints::recalled(root, codec);

    const std::vector<std::optional<std::string>> read = reading.all_of(root, asked, true, std::make_shared<twa::shelf::Listings>());

    OUGHT(read.size() == 4);
    SAME(read[0], kept);
    OUGHT(read[1].has_value() && read[3].has_value() && !read[2]);
    OUGHT(reading.changed());

    Prints each = Prints::recalled(root, codec);

    SAME(each.of(root, pathed("Alien.1979.mkv")), read[1]);
    SAME(each.of(root, pathed("Ronin (1998)")), read[3]);

    reading.kept(root, codec, Prints::Keeping::asked).get();

    const Prints last = Prints::recalled(root, codec);

    SAME(last.known(root, pathed("Alien.1979.mkv")), read[1]);
    SAME(last.known(root, pathed("Ronin (1998)")), read[3]);
    SAME(last.known(root, pathed("Heat (1995)")), kept);
}

// An approval reads back from its JSON form as it was written, in each of its ways, also one the
// person pointed at with a link; one that follows something without a title, a source or a known
// kind, or one of an unknown way, is none.
TRIAL("Approval: an approval reads back from its JSON form, a broken one is none") {
    Approval film = following("Heat", 1995, "949");

    film.card.identity.years.to = 1996;
    film.card.description.set(Trait::original, std::string{"Heat"});
    film.card.description.set(Trait::ids, std::map<std::string, std::string>{{"imdb", "tt0113277"}, {"tmdb", "949"}});

    SAME(approval_from(approval_value(film)), std::optional{film});

    Approval album;
    album.source = "musicbrainz";
    album.id = "f5093c06";
    album.card.identity.kind = Kind::album;
    album.card.identity.title = "The Wall";
    album.card.identity.by = "Pink Floyd";

    SAME(approval_from(approval_value(album)), std::optional{album});

    Approval linked = following("Heat", 1995, "949");
    linked.source = "tvmaze";
    linked.pointed = true;

    SAME(approval_from(approval_value(linked)), std::optional{linked});
    OUGHT(candidate_of(linked).pointed);
    OUGHT(approval_of(candidate_of(linked)).pointed);
    OUGHT(!approval_from(approval_value(film))->pointed);

    for (const Approval::Way way : {Approval::Way::stays, Approval::Way::revoked}) {
        Approval one;
        one.way = way;

        SAME(approval_from(approval_value(one)), std::optional{one});
    }

    const twa::codecs::Json codec = twa::codecs::json();

    const auto decoded = [&codec](const std::string& text) { return codec.decoded(talcite::bytes(text)); };

    OUGHT(!approval_from(decoded(R"({"way":"follows","source":"tmdb","id":"949","kind":"movie"})")).has_value());
    OUGHT(!approval_from(decoded(R"({"way":"follows","id":"949","kind":"movie","title":"Heat"})")).has_value());
    OUGHT(!approval_from(decoded(R"({"way":"follows","source":"tmdb","id":"949","kind":"film","title":"Heat"})")).has_value());
    OUGHT(!approval_from(decoded(R"({"way":"maybe"})")).has_value());
    OUGHT(!approval_from(decoded(R"({"title":"Heat"})")).has_value());

    SAME(candidate_of(film).card, film.card);
    SAME(approval_of(candidate_of(film)), film);
}

// An approval carried out is a step of the entry; the ledger folds the history and keeps the fold
// of the finished entries in its cache, with the number of the last one. An entry still open (here:
// one whose execution stopped in the middle) counts for the ledger, but stays out of the cache,
// since it may still be adding approvals. Its approval without an outcome did not happen: an
// approval leaves nothing on the disk to tell otherwise.
TRIAL("Approval: the history folds into the ledger, and the cache holds only finished entries") {
    const stdfs::path root = nooked("twa-ksiega");
    const twa::codecs::Json codec = twa::codecs::json();

    put(root, "Heat (1995)/Heat (1995).mkv", "film");

    History history = chronicle(root);

    OUGHT(!held(root, "4-heat").has_value());

    const Approval heat = following("Heat", 1995, "949");

    const Entry entry = carried(history, approving(root, pathed("Heat (1995)"), Approved{"4-heat", pathed("Heat (1995)"), std::nullopt, heat}))
                            .get()
                            .value();

    SAME(entry.steps.size(), std::size_t{1});
    OUGHT(std::holds_alternative<Approved>(entry.steps.front()));
    SAME(history.entries().get().back().steps, entry.steps);

    SAME(held(root, "4-heat"), std::optional{heat});

    Ledgered first = ledgered(root, codec);

    OUGHT(first.settled.has_value());
    SAME(first.settled->through, entry.number);

    ledger_kept(root, *first.settled, codec).get();

    const Ledgered cached = ledgered(root, codec);

    OUGHT(!cached.settled.has_value());
    SAME(cached.whole.find("4-heat") != nullptr, true);

    Approval stays;
    stays.way = Approval::Way::stays;

    {
        History::Writing writing = history
                                       .opened(Cause::tidy, std::nullopt,
                                               {{Approved{"5-alien", pathed("Alien"), std::nullopt, stays}},
                                                {Approved{"6-ran", pathed("Ran"), std::nullopt, stays}}})
                                       .get();

        writing.started(0).get();
        writing.done({0, 0}, Approved{"5-alien", pathed("Alien"), std::nullopt, stays}).get();
        writing.started(1).get();
    }

    const Ledgered open = ledgered(root, codec);

    OUGHT(open.whole.find("5-alien") != nullptr);
    OUGHT(open.whole.find("6-ran") == nullptr);
    OUGHT(open.whole.find("4-heat") != nullptr);
    OUGHT(!open.settled.has_value());
}

// Undoing an entry takes its approvals back to what was in force before, and undoing the undo
// brings them again; an approval already back is in order. An execution learns what an approval
// replaces from the ledger when its entry opens, whatever the plan said. When a later entry
// approved the item anew, undoing the older approval is the person's decision (doubtful, as a file
// changed since the entry), and done anyway it goes back from what is in force now.
TRIAL("Approval: undo takes an approval back, redo brings it again, a later approval makes it doubtful") {
    const stdfs::path root = nooked("twa-cofniecie-zatwierdzenia");

    put(root, "Heat (1995)/Heat (1995).mkv", "film");

    History history = chronicle(root);

    const Approval heat = following("Heat", 1995, "949");
    const Approval other = following("Heat", 1986, "11134");

    const Entry entry = carried(history, approving(root, pathed("Heat (1995)"), Approved{"4-heat", pathed("Heat (1995)"), std::nullopt, heat}))
                            .get()
                            .value();

    const Plan back = reversed(history, entry).get();

    SAME(back.placements.size(), std::size_t{1});
    SAME(back.placements.front().standing, Standing::certain);
    SAME(back.placements.front().from, pathed("Heat (1995)"));

    const Entry undone = carried(history, back).get().value();

    OUGHT(!held(root, "4-heat").has_value());
    SAME(reversed(history, entry).get().placements.front().standing, Standing::tidy);

    carried(history, reversed(history, undone).get()).get();

    SAME(held(root, "4-heat"), std::optional{heat});

    const Entry later = carried(history, approving(root, pathed("Heat (1995)"), Approved{"4-heat", pathed("Heat (1995)"), std::nullopt, other}))
                            .get()
                            .value();

    OUGHT(later.missed.empty());
    SAME(std::get<Approved>(later.steps.front()).before, std::optional{heat});

    Plan stale = reversed(history, entry).get();

    SAME(stale.placements.front().standing, Standing::doubtful);
    SAME(stale.placements.front().doubts, std::vector<Doubt>{Doubt::altered});

    stale.placements.front().standing = Standing::certain;

    const Entry forced = carried(history, stale).get().value();

    const auto* step = std::get_if<Approved>(&forced.steps.front());

    OUGHT(step != nullptr);
    SAME(step->before, std::optional{other});
    OUGHT(!step->after.has_value());
    OUGHT(!held(root, "4-heat").has_value());
}

// The choices made in the plan window before approvals existed, kept in the match memory, become
// approvals when the library has no ledger yet: the chosen candidate of a file that is still the
// same. "None of them" names nothing to approve, a file changed since the choice is another file,
// and a candidate the memory no longer holds cannot be followed: those wait for the person again.
TRIAL("Approval: the choices of the match memory become approvals once") {
    const stdfs::path root = nooked("twa-przejecie");
    const twa::codecs::Json codec = twa::codecs::json();

    const std::string at = std::to_string(epoch(put(root, "Heat.1995.mkv", "film")));
    const std::string alien = std::to_string(epoch(put(root, "Alien (1979)/alien.mkv", "obcy")));
    const std::string before = std::to_string(epoch(put(root, "Ran.mkv", "ran")) - 1);
    const std::string lalka = std::to_string(epoch(put(root, "Lalka.mkv", "lalka")));

    put(root, ".twa/matches.json", R"j({"version": 1, "entries": {
        "Heat.1995.mkv": {"size": 4, "written": )j" + at + R"j(, "asked": 1, "chosen": "tmdb:949",
                          "candidates": [{"source": "tmdb", "id": "11134", "kind": "movie", "title": "Heat", "year": 1986},
                                         {"source": "tmdb", "id": "949", "kind": "movie", "title": "Gorączka", "year": 1995,
                                          "original": "Heat"}]},
        "Alien (1979)": {"size": 4, "written": )j" + alien + R"j(, "asked": 1, "chosen": "",
                         "candidates": [{"source": "tmdb", "id": "348", "kind": "movie", "title": "Alien", "year": 1979}]},
        "Ran.mkv": {"size": 3, "written": )j" + before + R"j(, "asked": 1, "chosen": "tmdb:11645",
                    "candidates": [{"source": "tmdb", "id": "11645", "kind": "movie", "title": "Ran", "year": 1985}]},
        "Lalka.mkv": {"size": 5, "written": )j" + lalka + R"j(, "asked": 1, "chosen": "tmdb:1",
                      "candidates": [{"source": "tmdb", "id": "2", "kind": "movie", "title": "Lalka", "year": 1968}]}
    }})j");

    Prints prints = Prints::recalled(root, codec);

    const Ledgered got = ledgered(root, codec, prints);

    OUGHT(got.settled.has_value());
    SAME(got.whole.approvals.size(), std::size_t{1});

    const std::optional<std::string> print = prints.of(root, pathed("Heat.1995.mkv"));

    OUGHT(print.has_value());

    const Approval* heat = got.whole.find(*print);

    OUGHT(heat != nullptr);
    SAME(heat->id, std::string{"949"});
    SAME(heat->card.identity.title, std::string{"Gorączka"});
    SAME(heat->card.identity.years.from, std::optional{1995});
    SAME(*heat->card.description.get<std::string>(Trait::original), std::string{"Heat"});

    ledger_kept(root, *got.settled, codec).get();

    put(root, ".twa/matches.json", R"({"version": 1, "entries": {}})");

    Prints later = Prints::recalled(root, codec);

    SAME(ledgered(root, codec, later).whole.approvals.size(), std::size_t{1});
}

// The history window shows an item that was only approved where it stood, as the plan window shows
// an item that stays.
TRIAL("Approval: the history window places an approved item where it stood") {
    Entry entry;
    entry.cause = Cause::tidy;
    entry.steps.push_back(Approved{"4-heat", pathed("Heat (1995)"), std::nullopt, following("Heat", 1995, "949")});
    entry.starts.push_back(0);

    const twa::ui::Recorded read{entry};

    SAME(read.size(), std::size_t{1});

    const Placement made = read.placement(0);

    SAME(made.from, pathed("Heat (1995)"));
    SAME(made.to, pathed("Heat (1995)"));
    SAME(read.files(0).size(), std::size_t{1});
}

// A plan takes the approvals of the ledger by the prints of its items (`with_approvals`): one that
// follows a candidate has the item follow it, to its place, without an NFO step, since the NFO was
// written when the person approved; one that stays leaves the item as it lies with nothing to do; one
// taken back leaves the item as the plan drew it, not approved. Every item gets its print, approved or
// not, so that a decision in the window can be kept under it. A decision taken anew (`confirmed`)
// writes the NFO again. Tidying keeps the caches of prints and of the ledger.
TRIAL("Approval: a plan takes the ledger's approvals by print, a kept approval writes no NFO") {
    const stdfs::path root = nooked("twa-plan-zatwierdzony");
    const twa::codecs::Json codec = twa::codecs::json();

    const stdfs::path heat = put(root, "Heat.1995.mkv", "film");
    const stdfs::path alien = put(root, "Alien (1979)/Alien (1979).mkv", "obcy");
    const stdfs::path ran = put(root, "Ran.1985.mkv", "ran");

    put(root, "Lalka.1968.mkv", "lalka");

    Approval stays;
    stays.way = Approval::Way::stays;

    approved_as(root, heat, "Heat.1995.mkv", following("Gorączka", 1995, "949"));
    approved_as(root, alien, "Alien (1979)", stays);
    approved_as(root, ran, "Ran.1985.mkv", following("Ran", 1985, "11645"));
    approved_as(root, ran, "Ran.1985.mkv", Approval{Approval::Way::revoked});

    const Plan made = with_approvals(planned(Library{root, Layout::jellyfin, Realm::film}, twa::codecs::Readers{}).get(), codec, true).get();

    const Placement* one = placed(made, "Heat.1995.mkv");

    OUGHT(one != nullptr);

    if (one == nullptr) return;

    SAME(one->print, printed(heat));
    SAME(one->approval, std::optional{following("Gorączka", 1995, "949")});
    OUGHT(!one->confirmed);
    OUGHT(one->chosen.has_value());
    SAME(one->candidates[*one->chosen].candidate.id, std::string{"949"});
    SAME(one->to, pathed("Gorączka (1995)"));
    OUGHT(!one->steps.empty());
    OUGHT(!noting(*one));
    SAME(one->standing, Standing::certain);
    OUGHT(approved(*one));

    const Placement* two = placed(made, "Alien (1979)");

    OUGHT(two != nullptr);
    OUGHT(two != nullptr && two->steps.empty() && two->to == two->from);
    OUGHT(two != nullptr && two->standing == Standing::tidy && approved(*two));

    const Placement* three = placed(made, "Ran.1985.mkv");

    OUGHT(three != nullptr);
    OUGHT(three != nullptr && three->approval == std::optional{Approval{Approval::Way::revoked}});
    OUGHT(three != nullptr && !approved(*three) && !three->chosen);

    const Placement* four = placed(made, "Lalka.1968.mkv");

    OUGHT(four != nullptr && four->print.has_value() && !four->approval);

    OUGHT(stdfs::exists(root / ".twa" / "prints.json"));
    OUGHT(stdfs::exists(root / ".twa" / "approvals.json"));

    Placement again = *one;

    again.confirmed = true;

    OUGHT(noting(redrawn(made.library, std::move(again))));
}

// The lens only looks: it knows the prints kept already and writes nothing, so an item whose print
// was never kept is not approved yet, until tidying reads it.
TRIAL("Approval: the lens knows only the kept prints and writes nothing") {
    const stdfs::path root = nooked("twa-plan-soczewka-zatwierdzen");
    const twa::codecs::Json codec = twa::codecs::json();

    const stdfs::path heat = put(root, "Heat.1995.mkv", "film");

    approved_as(root, heat, "Heat.1995.mkv", following("Gorączka", 1995, "949"));

    const Plan seen = with_approvals(planned(Library{root, Layout::jellyfin, Realm::film}, twa::codecs::Readers{}).get(), codec, false).get();

    OUGHT(placed(seen, "Heat.1995.mkv") != nullptr && !placed(seen, "Heat.1995.mkv")->print);
    OUGHT(!stdfs::exists(root / ".twa" / "prints.json"));
    OUGHT(!stdfs::exists(root / ".twa" / "approvals.json"));

    (void)with_approvals(planned(Library{root, Layout::jellyfin, Realm::film}, twa::codecs::Readers{}).get(), codec, true).get();

    const Plan later = with_approvals(planned(Library{root, Layout::jellyfin, Realm::film}, twa::codecs::Readers{}).get(), codec, false).get();

    OUGHT(placed(later, "Heat.1995.mkv") != nullptr && placed(later, "Heat.1995.mkv")->approval.has_value());
}

// A drop: what comes from outside is printed directly, the cache of prints does not reach there, and
// a file the library approved before goes to its approved place, approved. Its NFO is written
// there all the same: the approval says what the file is, but at its new place nothing stands yet.
TRIAL("Approval: a dropped file approved before goes to its approved place") {
    const stdfs::path root = nooked("twa-zrzut-zatwierdzony");
    const stdfs::path outside = nooked("twa-zrzut-zatwierdzony-z");
    const twa::codecs::Json codec = twa::codecs::json();

    const stdfs::path heat = put(outside, "Heat.1995.mkv", "film");

    approved_as(root, heat, "Heat (1995)", following("Gorączka", 1995, "949"));

    const Plan dropping = dropped(Library{root, Layout::jellyfin, Realm::film}, {heat}, root, false, twa::codecs::Readers{}).get();
    const Plan made = with_approvals(dropping, codec, true).get();

    SAME(made.placements.size(), std::size_t{1});

    const Placement& one = made.placements.front();

    SAME(one.print, printed(heat));
    SAME(one.approval, std::optional{following("Gorączka", 1995, "949")});
    OUGHT(!one.as_is);
    OUGHT(noting(one));
    SAME(one.standing, Standing::certain);
    OUGHT(std::any_of(one.steps.begin(), one.steps.end(), [](const Step& step) {
        const auto* brought = std::get_if<Brought>(&step);

        return brought != nullptr && brought->at == pathed("Gorączka (1995)/Gorączka (1995).mkv");
    }));
    OUGHT(!stdfs::exists(root / ".twa" / "prints.json"));
}

// The approval of the person's own words, without ids of a source in an NFO, reaches the item at
// its new place at once: the execution keeps the prints of the approved items where they now stand,
// beside the prints kept before, so the lens, which reads no file, finds the approval there, after
// a tidy-up and after a drop alike, and not only after the next tidy-up.
TRIAL("Approval: after an execution the approved items' prints stand at their new places") {
    const stdfs::path root = nooked("twa-zatwierdzone-po-wykonaniu");
    const stdfs::path outside = nooked("twa-zatwierdzone-po-wykonaniu-z");
    const twa::codecs::Json codec = twa::codecs::json();
    const Library on{root, Layout::jellyfin, Realm::film, false};

    put(root, "heat.1995.mkv", "film");
    put(root, "Alien (1979)/Alien (1979).mkv", "obcy");

    Plan plan = with_approvals(planned(on, twa::codecs::Readers{}).get(), codec, true).get();

    const auto index = [](const Plan& of, const std::string& from) {
        return static_cast<std::size_t>(placed(of, from) - of.placements.data());
    };

    const auto by_hand = [&index](Plan of, const std::string& from) {
        const std::size_t at = index(of, from);
        Placement& one = of.placements[at];

        one.candidates.push_back(Ranked{handmade(one.recognition->identity), 1.0, 1.0});

        const std::size_t last = one.candidates.size() - 1;

        Plan made = chosen(std::move(of), at, last).get();

        for (Placement& each : made.placements)
            if (each.standing != Standing::certain) each.standing = Standing::doubtful;

        // As the window carries a decision out: the item ends with its approval, at its place.
        Placement& decided = made.placements[at];

        if (!decided.approval) decided.approval = approval_of(decided.candidates[last].candidate);

        OUGHT(decided.print.has_value());

        decided.steps.push_back(Approved{decided.print.value_or(""), decided.to, std::nullopt, *decided.approval});

        return made;
    };

    OUGHT(carried(chronicle(root), by_hand(std::move(plan), "heat.1995.mkv")).get().has_value());

    const Plan tidied = with_approvals(planned(on, twa::codecs::Readers{}).get(), codec, false).get();

    OUGHT(placed(tidied, "heat (1995)") != nullptr && placed(tidied, "heat (1995)")->approval.has_value());
    SAME(placed(tidied, "heat (1995)")->standing, Standing::tidy);

    // Read and closed at once: on Windows a file held open cannot be replaced, and the execution
    // below writes the prints anew.
    const std::string prints = [&root] {
        std::ifstream kept{root / ".twa" / "prints.json", std::ios::binary};

        return std::string{std::istreambuf_iterator<char>{kept}, std::istreambuf_iterator<char>{}};
    }();

    OUGHT(prints.find("Alien (1979)/Alien (1979).mkv") != std::string::npos);

    const stdfs::path solaris = put(outside, "solaris.1972.mkv", "solaris");

    const Plan dropping = with_approvals(dropped(on, {solaris}, root, false, twa::codecs::Readers{}).get(), codec, true).get();

    OUGHT(carried(chronicle(root), by_hand(dropping, talcite::fs::to_string(solaris))).get().has_value());

    const Plan dropped_in = with_approvals(planned(on, twa::codecs::Readers{}).get(), codec, false).get();

    OUGHT(placed(dropped_in, "solaris (1972)") != nullptr && placed(dropped_in, "solaris (1972)")->approval.has_value());
    SAME(placed(dropped_in, "solaris (1972)")->standing, Standing::tidy);
}
