#include "twa/plan.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "talcite/seam.hpp"
#include "talcite/select.hpp"
#include "talcite/tick.hpp"
#include "twa/codecs.hpp"
#include "twa/foundingdialog.hpp"
#include "twa/history.hpp"
#include "twa/librarydialog.hpp"
#include "twa/nfo.hpp"
#include "twa/shelf.hpp"

#include "image.hpp"
#include "pictures.hpp"
#include "xml.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// NFO files in the plan and posters on request: the NFO step after a candidate, its execution (new
// or filled in, with the previous version in kept/), undo and redo, and before execution the
// descriptions and posters (`readied`). Everything runs in the pool, so the trials wait on the
// promises directly; the source is a fake.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

// A path from a UTF-8 string.
stdfs::path pathed(const std::string& one) { return talcite::fs::from_string(one); }

// A path as UTF-8 with forward slashes, the same on every system.
std::string slashed(const stdfs::path& one) {
    std::string made = talcite::fs::to_string(one);

    std::replace(made.begin(), made.end(), '\\', '/');

    return made;
}

// The XML codec backed by pugixml.
twa::codecs::Xml coded() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

// Writes a file under the root, creating its folders, and returns its path.
stdfs::path put(const stdfs::path& root, const std::string& relative, const std::string& content = "x") {
    const stdfs::path where = root / pathed(relative);

    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << content;

    return where;
}

// The whole contents of a file.
std::string inside(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    return {std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

// Whether anything exists at the path under the root.
bool there(const stdfs::path& root, const std::string& relative) {
    std::error_code why;

    return stdfs::exists(root / pathed(relative), why);
}

// A Jellyfin film library at the root, writing NFO files unless told otherwise.
Library film(const stdfs::path& root, bool described = true) {
    return Library{root, Layout::jellyfin, Realm::film, described};
}

// The history of the library at the root.
History chronicle(const stdfs::path& root) { return History{root, twa::codecs::json()}; }

// The candidate's card from a search: title, year, original title and identifier, which is what
// TMDB gives in its results.
Candidate heat() {
    Candidate made;

    made.source = "atrapa";
    made.id = "949";
    made.poster = "https://obrazy/heat.jpg";
    made.card.identity.kind = Kind::movie;
    made.card.identity.title = "Gorączka";
    made.card.identity.years.from = 1995;
    made.card.description.set(Trait::original, Value{std::string{"Heat"}});
    made.card.description.set(Trait::outline, Value{std::string{"Z wyszukiwania."}});
    made.card.description.set(Trait::ids, Value{std::map<std::string, std::string>{{"atrapa", "949"}}});

    return made;
}

// The details: what `detail` adds to the search result.
Card detailed_card() {
    Card made = heat().card;

    made.description.set(Trait::outline, Value{std::string{"Ze szczegółów."}});
    made.description.set(Trait::director, Value{std::vector<std::string>{"Michael Mann"}});
    made.description.set(Trait::ids,
                         Value{std::map<std::string, std::string>{{"atrapa", "949"}, {"imdb", "tt0113277"}}});

    return made;
}

// The index of the placement coming from the given relative path; throws when there is none.
std::size_t index_of(const Plan& from, const std::string& relative) {
    for (std::size_t made = 0; made < from.placements.size(); ++made)
        if (slashed(from.placements[made].from) == relative) return made;

    throw std::runtime_error{"There is no item " + relative + "."};
}

// The library's plan with a candidate chosen for one item, the same way a user's choice goes.
Plan chose(const Library& on, const std::string& relative, Candidate one = heat()) {
    Plan made = planned(on, coded()).get();

    const std::size_t at = index_of(made, relative);

    made.placements[at].candidates = {Ranked{std::move(one), 1.0}};

    return chosen(std::move(made), at, 0).get();
}

// The placement coming from the given relative path.
// The name comes as a view: a string made from a literal would be a temporary, and the compiler would
// suspect the returned reference of pointing into it.
const Placement& at(const Plan& from, std::string_view relative) {
    return from.placements[index_of(from, std::string{relative})];
}

// A plan ready for execution: just the one item, certain, the way the plan window hands it over.
Plan only(Plan from, const std::string& relative) {
    Placement one = at(from, relative);

    one.standing = Standing::certain;

    from.placements = {one};
    from.clashes.clear();

    return from;
}

// The NFO step among the steps, if there is one.
std::optional<Wrote> wrote_in(const std::vector<Step>& steps) {
    for (const Step& one : steps)
        if (const auto* made = std::get_if<Wrote>(&one)) return *made;

    return std::nullopt;
}

// An NFO read anew: the title and the description.
struct Read {
    std::string title;
    Description description;
};

// Reads the NFO file at the path.
Read read_nfo(const stdfs::path& where) {
    Nfo one{coded()};

    one.bytes(talcite::bytes(inside(where)));

    return Read{one.title(), one.description()};
}

// A 20x8 PNG, the same as the logo in the trials of the About window.
talcite::Bytes picture() {
    constexpr unsigned char png[] = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x14,
        0x00, 0x00, 0x00, 0x08, 0x08, 0x06, 0x00, 0x00, 0x00, 0xf9, 0x9d, 0xdf, 0xed, 0x00, 0x00, 0x00, 0x16, 0x49, 0x44, 0x41,
        0x54, 0x78, 0xda, 0x63, 0xb0, 0xd9, 0x77, 0xf2, 0x3f, 0x35, 0x31, 0xc3, 0x08, 0x34, 0x70, 0x14, 0x50, 0x0c, 0x00, 0x95,
        0xa6, 0xdc, 0xa1, 0x9f, 0x6d, 0x4f, 0xb7, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};

    talcite::Bytes made;

    for (const unsigned char one : png) made.push_back(std::byte{one});

    return made;
}

// The given bytes.
talcite::Bytes raw(std::initializer_list<unsigned char> these) {
    talcite::Bytes made;

    for (const unsigned char one : these) made.push_back(std::byte{one});

    return made;
}

// The image provider backed by stb.
talcite::Seam<talcite::ImageProvider> images() {
    return talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()};
}

// A fake source: details (or a refusal) and the poster from `picture` (or a refusal); it counts the
// questions.
class Furnished : public Source {
public:
    explicit Furnished(std::string id = "atrapa") : id_(std::move(id)) {}

    // The source's name shown to people.
    [[nodiscard]] std::string_view name() const override { return "Atrapa"; }

    // The source's identifier, which candidates carry.
    [[nodiscard]] std::string_view id() const override { return id_; }

    // Every kind suits it.
    [[nodiscard]] bool suits(Kind) const override { return true; }

    // Any search finds Heat.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        return talcite::ready(std::vector<Candidate>{heat()});
    }

    // Counts the question and gives the detailed card, or a refusal while `failing` is set.
    [[nodiscard]] talcite::Promise<Card> detail_card(Candidate, Tongue) {
        details.fetch_add(1);

        return talcite::run(talcite::io(), [this]() -> Card {
            if (failing.load()) {
                throw SourceTrouble{SourceTrouble::Why::broken, "The fake is silent."};
            }

            return detailed_card();
        });
    }

    // The candidate with the card `detail_card` gives.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue tongue) override {
        return detail_card(one, tongue).then([one](Card made) mutable {
            one.card = std::move(made);

            return one;
        });
    }

    // Records the poster address asked for and gives `picture`, or a refusal when there is none.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate one) override {
        {
            const std::lock_guard<std::mutex> held{guard_};

            asked.push_back(one.poster);
        }

        return talcite::run(talcite::io(), [this]() -> talcite::Bytes {
            const std::lock_guard<std::mutex> held{guard_};

            if (!picture) {
                throw SourceTrouble{SourceTrouble::Why::broken, "The fake has no poster."};
            }

            return *picture;
        });
    }

    std::atomic<int> details{0};
    std::atomic<bool> failing{false};
    std::optional<talcite::Bytes> picture;
    std::vector<std::string> asked;

private:
    std::string id_;
    std::mutex guard_;
};

// A search over the one source, in Polish with English as the fallback.
Search searched(const std::shared_ptr<Source>& one) {
    Search made;

    made.sources.push_back(talcite::Seam<Source>{one});
    made.tongue = Tongue{"pl-PL", "en-US"};

    return made;
}

}

// --- The NFO step in the plan --------------------------------------------------------------------

// An NFO with the candidate's description follows the candidate, as the item's last step, after
// the moves. A new one gets the video's name; an NFO that rides along with the video as a companion
// is filled in under the new name; movie.nfo in the film's folder stays itself. Recognition from the
// disk alone, without a candidate, has nothing to add.
TRIAL("Plan: the NFO follows the candidate, either new, riding with the video, or movie.nfo") {
    const stdfs::path root = nooked("twa-l7-krok");

    put(root, "heat.mkv", "film");
    put(root, "solaris/solaris.mkv", "film");
    put(root, "solaris/solaris.nfo", "<movie><title>Solaris</title></movie>");
    put(root, "rocky.1976/rocky.1976.mkv", "film");
    put(root, "rocky.1976/movie.nfo", "<movie><title>Rocky</title></movie>");
    put(root, "żywot/żywot.mkv", "film");
    put(root, "żywot/ŻYWOT.nfo", "<movie><title>Żywot</title></movie>");

    const Plan fresh = chose(film(root), "heat.mkv");
    const Placement& one = at(fresh, "heat.mkv");

    SAME(one.standing, Standing::certain);
    OUGHT(std::holds_alternative<Wrote>(one.steps.back()));
    OUGHT(std::get<Wrote>(one.steps.back()) == (Wrote{pathed("Heat (1995)/Heat (1995).nfo"), true}));

    const Plan riding = chose(film(root), "solaris");

    OUGHT(std::get<Wrote>(at(riding, "solaris").steps.back()) ==
          (Wrote{pathed("Heat (1995)/Heat (1995).nfo"), false}));

    // An NFO with the same stem, but in non-ASCII capitals, also rides along with the video.
    const Plan shouting = chose(film(root), "żywot");

    OUGHT(std::get<Wrote>(at(shouting, "żywot").steps.back()) ==
          (Wrote{pathed("Heat (1995)/Heat (1995).nfo"), false}));

    const Plan staying = chose(film(root), "rocky.1976");

    OUGHT(std::get<Wrote>(at(staying, "rocky.1976").steps.back()) == (Wrote{pathed("Heat (1995)/movie.nfo"), false}));

    // Recognition from the disk has no NFO step, also after the candidates are rejected.
    OUGHT(!wrote_in(at(planned(film(root), coded()).get(), "rocky.1976").steps));

    Plan none = planned(film(root), coded()).get();

    none.placements[index_of(none, "heat.mkv")].candidates = {Ranked{heat(), 1.0}};

    OUGHT(!wrote_in(at(chosen(none, index_of(none, "heat.mkv"), std::nullopt).get(), "heat.mkv").steps));
}

// A library without NFO files (`described` off) gets no step. An item already in order that
// follows a candidate has only the NFO step, and it is certain, since there is something to do. A
// loose film does not take someone else's movie.nfo lying next to it.
TRIAL("Plan: a library without NFO, an item in order with only the NFO, a loose film next to movie.nfo") {
    const stdfs::path root = nooked("twa-l7-krok-bez");

    put(root, "heat.mkv", "film");
    put(root, "movie.nfo", "<movie><title>Cudze</title></movie>");
    put(root, "Heat (1995)/Heat (1995).mkv", "film");

    OUGHT(!wrote_in(at(chose(film(root, false), "heat.mkv"), "heat.mkv").steps));

    OUGHT(std::get<Wrote>(at(chose(film(root), "heat.mkv"), "heat.mkv").steps.back()) ==
          (Wrote{pathed("Heat (1995)/Heat (1995).nfo"), true}));

    // A folder without a film (only a trailer) has no video, so there is no name to put the NFO
    // under.
    put(root, "rocky/rocky-trailer.mkv", "zwiastun");

    OUGHT(!wrote_in(at(chose(film(root), "rocky"), "rocky").steps));

    const Plan tidy = chose(film(root), "Heat (1995)");
    const Placement& one = at(tidy, "Heat (1995)");

    SAME(one.steps.size(), std::size_t{1});
    OUGHT(std::get<Wrote>(one.steps.front()) == (Wrote{pathed("Heat (1995)/Heat (1995).nfo"), true}));
    SAME(one.standing, Standing::certain);
}

// --- Execution -----------------------------------------------------------------------------------

// A new NFO from the card: from the details when there are any, otherwise from the candidate's
// card. The entry says `Wrote` with a new file.
TRIAL("Execution: a new NFO from the candidate's description, and the entry says Wrote new") {
    const stdfs::path root = nooked("twa-l7-nowe");

    put(root, "heat.mkv", "film");

    Plan plan = only(chose(film(root), "heat.mkv"), "heat.mkv");

    const Entry entry = carried(chronicle(root), plan, {}, coded()).get().value();

    OUGHT(entry.missed.empty());
    Wrote written = std::get<Wrote>(entry.steps.back());

    OUGHT(written.trace.has_value());

    written.trace.reset();

    OUGHT(written == (Wrote{pathed("Heat (1995)/Heat (1995).nfo"), true}));

    const Read got = read_nfo(root / pathed("Heat (1995)/Heat (1995).nfo"));

    SAME(got.title, std::string{"Gorączka"});
    SAME(*got.description.get<std::string>(Trait::outline), std::string{"Z wyszukiwania."});
    using Ids = std::map<std::string, std::string>;

    SAME(got.description.get<Ids>(Trait::ids)->at("atrapa"), std::string{"949"});

    // With details: what `readied` brought.
    const stdfs::path other = nooked("twa-l7-nowe-szczegoly");

    put(other, "heat.mkv", "film");

    plan = only(chose(film(other), "heat.mkv"), "heat.mkv");
    plan.placements.front().described = detailed_card();

    (void)carried(chronicle(other), plan, {}, coded()).get();

    const Read detailed = read_nfo(other / pathed("Heat (1995)/Heat (1995).nfo"));

    SAME(*detailed.description.get<std::string>(Trait::outline), std::string{"Ze szczegółów."});
    SAME(detailed.description.get<std::vector<std::string>>(Trait::director)->front(), std::string{"Michael Mann"});
}

// An NFO that already exists is only filled in: the title and the traits in it stay, the missing
// ones are added, and the identifiers merge. The previous version lies in the entry's kept/, byte
// for byte.
TRIAL("Execution: an existing NFO is filled in, and the previous version goes to kept") {
    const stdfs::path root = nooked("twa-l7-uzupelnia");

    const std::string before = "<movie><title>Heat</title><outline>Mój zarys.</outline>"
                               "<uniqueid type=\"imdb\">tt9999999</uniqueid><uniqueid type=\"tvdb\">123</uniqueid></movie>";

    put(root, "heat/heat.mkv", "film");
    put(root, "heat/heat.nfo", before);

    History history = chronicle(root);

    Plan plan = only(chose(film(root), "heat"), "heat");

    plan.placements.front().described = detailed_card();

    const Entry entry = carried(history, plan, {}, coded()).get().value();

    OUGHT(entry.missed.empty());

    const stdfs::path nfo = pathed("Heat (1995)/Heat (1995).nfo");

    Wrote written = std::get<Wrote>(entry.steps.back());

    OUGHT(written.trace.has_value());

    written.trace.reset();

    OUGHT(written == (Wrote{nfo, false}));

    const Read got = read_nfo(root / nfo);

    SAME(got.title, std::string{"Heat"});
    SAME(*got.description.get<std::string>(Trait::outline), std::string{"Mój zarys."});
    SAME(got.description.get<std::vector<std::string>>(Trait::director)->front(), std::string{"Michael Mann"});
    SAME(*got.description.get<std::string>(Trait::original), std::string{"Heat"});

    using Ids = std::map<std::string, std::string>;

    const auto* ids = got.description.get<Ids>(Trait::ids);

    // The identifiers merge, and where the NFO and the source disagree, the NFO stays.
    SAME(ids->at("atrapa"), std::string{"949"});
    SAME(ids->at("imdb"), std::string{"tt9999999"});
    SAME(ids->at("tvdb"), std::string{"123"});

    SAME(inside(history.kept(entry, nfo)), before);
}

// An NFO to which the source has nothing to add stays untouched and does not get into the entry. An
// NFO that cannot be read stays untouched too, and the item stops. Without the XML seam there is
// nothing to execute the step with, and the item, which comes whole or not at all, goes back to
// where it was: the film returns and the folder made for it goes.
TRIAL("Execution: an NFO with no changes stays untouched, an unreadable NFO and a missing XML provider are refused") {
    const stdfs::path root = nooked("twa-l7-bez-zmian");

    Candidate thin = heat();

    thin.card.description = {};
    thin.card.description.set(Trait::original, Value{std::string{"Heat"}});
    thin.card.description.set(Trait::ids, Value{std::map<std::string, std::string>{{"atrapa", "949"}}});

    const std::string full =
        "<movie><title>Heat</title><originaltitle>Heat</originaltitle><uniqueid type=\"atrapa\">949</uniqueid></movie>";

    put(root, "Heat (1995)/Heat (1995).mkv", "film");
    put(root, "Heat (1995)/Heat (1995).nfo", full);

    const Plan plan = only(chose(film(root), "Heat (1995)", thin), "Heat (1995)");

    const std::optional<Entry> entry = carried(chronicle(root), plan, {}, coded()).get();

    OUGHT(!entry || (!wrote_in(entry->steps) && entry->missed.empty()));
    SAME(inside(root / pathed("Heat (1995)/Heat (1995).nfo")), full);

    // A missing identifier alone is already something to add.
    const stdfs::path other = nooked("twa-l7-sam-identyfikator");

    const std::string lacking = "<movie><title>Heat</title><originaltitle>Heat</originaltitle></movie>";

    put(other, "Heat (1995)/Heat (1995).mkv", "film");
    put(other, "Heat (1995)/Heat (1995).nfo", lacking);

    const Entry filled = carried(chronicle(other), only(chose(film(other), "Heat (1995)", thin), "Heat (1995)"), {}, coded())
                             .get()
                             .value();

    OUGHT(wrote_in(filled.steps).has_value());

    using Ids = std::map<std::string, std::string>;

    SAME(read_nfo(other / pathed("Heat (1995)/Heat (1995).nfo")).description.get<Ids>(Trait::ids)->at("atrapa"),
         std::string{"949"});

    const std::string partly = "<movie><title>Heat</title><originaltitle>Heat</originaltitle>"
                               "<uniqueid type=\"imdb\">tt0113277</uniqueid></movie>";

    put(other, "Heat (1995)/Heat (1995).nfo", partly);

    const Entry merged = carried(chronicle(other), only(chose(film(other), "Heat (1995)", thin), "Heat (1995)"), {}, coded())
                             .get()
                             .value();

    OUGHT(wrote_in(merged.steps).has_value());

    const stdfs::path broken = nooked("twa-l7-nieczytelne");

    put(broken, "Heat (1995)/Heat (1995).mkv", "film");
    put(broken, "Heat (1995)/Heat (1995).nfo", "<movie><title>Heat");

    const Plan spoiled = only(chose(film(broken), "Heat (1995)"), "Heat (1995)");
    const Entry refused = carried(chronicle(broken), spoiled, {}, coded()).get().value();

    SAME(refused.missed.size(), std::size_t{1});
    SAME(refused.missed.front().why, Amiss::refused);
    SAME(inside(broken / pathed("Heat (1995)/Heat (1995).nfo")), std::string{"<movie><title>Heat"});

    const stdfs::path blind = nooked("twa-l7-bez-xml");

    put(blind, "heat.mkv", "film");

    const Entry unbound = carried(chronicle(blind), only(chose(film(blind), "heat.mkv"), "heat.mkv")).get().value();

    SAME(unbound.missed.size(), std::size_t{1});
    OUGHT(!there(blind, "Heat (1995)/Heat (1995).nfo"));
    OUGHT(!there(blind, "Heat (1995)"));
    SAME(inside(blind / "heat.mkv"), std::string{"film"});
}

// --- Undo and redo -------------------------------------------------------------------------------

// Undo puts an NFO created by twa into the bin, and redo takes it out. After undo the disk is as it
// was before tidying up, after redo as it was after it.
TRIAL("Undo: a new NFO goes to the bin, and redo brings it back") {
    const stdfs::path root = nooked("twa-l7-cofnij-nowe");

    put(root, "heat.mkv", "film");

    History history = chronicle(root);

    const Entry entry = carried(history, only(chose(film(root), "heat.mkv"), "heat.mkv"), {}, coded()).get().value();
    const std::string written = inside(root / pathed("Heat (1995)/Heat (1995).nfo"));

    const Plan back = reversed(history, entry).get();

    OUGHT(back.clashes.empty());

    const Entry undone = carried(history, back).get().value();

    OUGHT(undone.missed.empty());
    OUGHT(there(root, "heat.mkv"));
    OUGHT(!there(root, "Heat (1995)"));

    const Plan again = reversed(history, undone).get();

    OUGHT(again.clashes.empty());

    const Entry redone = carried(history, again).get().value();

    OUGHT(redone.missed.empty());
    SAME(inside(root / pathed("Heat (1995)/Heat (1995).nfo")), written);
    OUGHT(there(root, "Heat (1995)/Heat (1995).mkv"));
}

// Undo restores a filled-in NFO to its version from before tidying up (from kept/), together with
// the old name, and redo goes back to the filled-in one.
TRIAL("Undo: a filled-in NFO returns to its previous version, and redo to the filled-in one") {
    const stdfs::path root = nooked("twa-l7-cofnij-uzupelnione");

    const std::string before = "<movie><title>Heat</title></movie>";

    put(root, "heat/heat.mkv", "film");
    put(root, "heat/heat.nfo", before);

    History history = chronicle(root);

    const Entry entry = carried(history, only(chose(film(root), "heat"), "heat"), {}, coded()).get().value();
    const std::string filled = inside(root / pathed("Heat (1995)/Heat (1995).nfo"));

    OUGHT(filled != before);

    const Plan back = reversed(history, entry).get();

    OUGHT(back.clashes.empty());

    for (const Placement& one : back.placements) SAME(one.standing, Standing::certain);

    const Entry undone = carried(history, back).get().value();

    OUGHT(undone.missed.empty());
    SAME(inside(root / pathed("heat/heat.nfo")), before);
    OUGHT(there(root, "heat/heat.mkv"));

    const Plan again = reversed(history, undone).get();

    OUGHT(again.clashes.empty());

    const Entry redone = carried(history, again).get().value();

    OUGHT(redone.missed.empty());
    SAME(inside(root / pathed("Heat (1995)/Heat (1995).nfo")), filled);
}

// The undo plan asks what will have changed at a path before the step: a place that an earlier
// step empties and a later one fills again is taken, by whatever arrives there. The entry: zet to r,
// r to p, q to r; undo returns q from r, then p to r, and only then asks whether r holds what must
// go back to zet.
TRIAL("Undo: a place emptied and filled again before the step is taken") {
    const stdfs::path root = nooked("twa-l7-oproznione");

    put(root, "zet", "zet");
    put(root, "q", "q");

    History history = chronicle(root);

    Plan plan;

    plan.library = film(root);

    Placement one;

    one.from = "zet";
    one.to = "p";
    one.steps = {Moved{"zet", "r"}, Moved{"r", "p"}, Moved{"q", "r"}};
    one.standing = Standing::certain;

    plan.placements = {one};

    const Entry entry = carried(history, plan).get().value();

    SAME(inside(root / "p"), std::string{"zet"});
    SAME(inside(root / "r"), std::string{"q"});

    const Plan back = reversed(history, entry).get();

    OUGHT(back.clashes.empty());
    SAME(back.placements.front().standing, Standing::certain);

    const Entry undone = carried(history, back).get().value();

    OUGHT(undone.missed.empty());
    SAME(inside(root / "zet"), std::string{"zet"});
    SAME(inside(root / "q"), std::string{"q"});
    OUGHT(!there(root, "p") && !there(root, "r"));
}

// There is no version in kept/ (someone cleaned up .twa), so there is nothing to return to: the
// item is unknown, and the filled-in NFO stays.
TRIAL("Undo: without a version in kept the filled-in NFO stays") {
    const stdfs::path root = nooked("twa-l7-cofnij-bez-kept");

    put(root, "Heat (1995)/Heat (1995).mkv", "film");
    put(root, "Heat (1995)/Heat (1995).nfo", "<movie><title>Heat</title></movie>");

    History history = chronicle(root);

    const Entry entry =
        carried(history, only(chose(film(root), "Heat (1995)"), "Heat (1995)"), {}, coded()).get().value();

    std::error_code why;

    stdfs::remove_all(root / ".twa" / "kept", why);

    const Plan back = reversed(history, entry).get();

    SAME(back.placements.size(), std::size_t{1});
    SAME(back.placements.front().standing, Standing::unknown);
}

// --- Descriptions and posters before execution ---------------------------------------------------

// `readied` asks for details only for items with an NFO step, and when the source is silent it
// leaves them without details, so execution takes the candidate's card. An item without an NFO and
// without a poster asks nothing.
TRIAL("Before execution: details for the NFO, and without them the candidate's card") {
    const stdfs::path root = nooked("twa-l7-szczegoly");

    put(root, "heat.mkv", "film");

    const auto source = std::make_shared<Furnished>();

    const Plan plan = only(chose(film(root), "heat.mkv"), "heat.mkv");
    const Plan ready = readied(plan, searched(source), images()).get();

    SAME(source->details.load(), 1);
    OUGHT(ready.placements.front().described == detailed_card());
    OUGHT(source->asked.empty());

    source->failing.store(true);

    const Plan bare = readied(plan, searched(source), images()).get();

    OUGHT(!bare.placements.front().described);

    const Plan none = readied(only(chose(film(root, false), "heat.mkv"), "heat.mkv"), searched(source), images()).get();

    SAME(source->details.load(), 2);
    OUGHT(!none.placements.front().described);
}

// A poster on request: downloaded, checked and put in .twa/incoming, and a step moves it into the
// film's folder as poster with the extension of whatever the bytes are. After execution it lies in
// the library, incoming is empty, and undo puts the poster into the bin.
TRIAL("Before execution: the poster goes to incoming, execution moves it into the library, undo into the bin") {
    const stdfs::path root = nooked("twa-l7-plakat");

    put(root, "heat.mkv", "film");

    const auto source = std::make_shared<Furnished>();

    source->picture = picture();

    Plan plan = only(chose(film(root), "heat.mkv"), "heat.mkv");

    plan.placements.front().pictured = true;

    const Plan ready = readied(plan, searched(source), images()).get();
    const Placement& one = ready.placements.front();

    SAME(source->asked, std::vector<std::string>{"https://obrazy/heat.jpg"});
    OUGHT(one.pictured);

    const auto* moved = std::get_if<Moved>(&one.steps.back());

    OUGHT(moved != nullptr);
    SAME(slashed(moved->to), std::string{"Heat (1995)/poster.png"});
    SAME(slashed(moved->from).rfind(".twa/incoming/", 0), std::size_t{0});
    OUGHT(inside(root / moved->from) == std::string(reinterpret_cast<const char*>(picture().data()), picture().size()));

    History history = chronicle(root);

    const Entry entry = carried(history, ready, {}, coded()).get().value();

    OUGHT(entry.missed.empty());
    OUGHT(there(root, "Heat (1995)/poster.png"));
    OUGHT(stdfs::is_empty(root / ".twa" / "incoming"));

    const Entry undone = carried(history, reversed(history, entry).get()).get().value();

    OUGHT(undone.missed.empty());
    OUGHT(!there(root, "Heat (1995)"));
    OUGHT(!there(root, ".twa/incoming/" + slashed(moved->from.filename())));
    OUGHT(there(root, "heat.mkv"));
}

// A poster that already exists, in the folder or as a companion file, is not fetched from the
// network: the item loses `pictured`. A poster that did not arrive, is neither a JPEG nor a PNG, or
// does not decode, is not added; the item keeps `pictured` so the window can say so, and incoming is
// empty.
TRIAL("Before execution: a poster that exists is not fetched, and a bad poster does not arrive") {
    const stdfs::path root = nooked("twa-l7-plakat-zly");

    put(root, "heat/heat.mkv", "film");
    put(root, "heat/poster.jpg", "jest");
    put(root, "rocky.mkv", "film");
    put(root, "rocky-poster.png", "jest");
    put(root, "solaris.mkv", "film");

    const auto source = std::make_shared<Furnished>();

    source->picture = picture();

    const auto tried = [&](const std::string& relative) {
        Plan plan = only(chose(film(root), relative), relative);

        plan.placements.front().pictured = true;

        return readied(plan, searched(source), images()).get().placements.front();
    };

    const Placement folder = tried("heat");

    OUGHT(!folder.pictured);
    OUGHT(!std::holds_alternative<Moved>(folder.steps.back()) ||
          !slashed(std::get<Moved>(folder.steps.back()).from).starts_with(".twa"));

    OUGHT(!tried("rocky.mkv").pictured);
    OUGHT(source->asked.empty());

    const auto refused = [&](std::optional<talcite::Bytes> bytes, talcite::Seam<talcite::ImageProvider> decoder) {
        source->picture = std::move(bytes);

        Plan plan = only(chose(film(root), "solaris.mkv"), "solaris.mkv");

        plan.placements.front().pictured = true;

        const Placement one = readied(plan, searched(source), std::move(decoder)).get().placements.front();

        return one.pictured && std::holds_alternative<Wrote>(one.steps.back());
    };

    OUGHT(refused(std::nullopt, images()));
    OUGHT(refused(talcite::bytes("<html>to nie obraz</html>"), images()));
    OUGHT(refused(raw({0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10}), images()));
    OUGHT(refused(raw({0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00}), images()));
    OUGHT(refused(picture(), {}));

    talcite::Bytes huge = picture();

    huge.resize((16u << 20) + 1);

    OUGHT(refused(huge, images()));

    // A good poster is added, and only it stays in incoming, waiting for execution.
    OUGHT(!refused(picture(), images()));

    std::error_code why;

    std::size_t left = 0;

    for (const auto& one : stdfs::directory_iterator{root / ".twa" / "incoming", why}) {
        (void)one;
        ++left;
    }

    SAME(left, std::size_t{1});
}

// What `readied` leaves alone: a doubtful item (execution would not take it anyway), an item that
// already has details, and the poster of a candidate that has no poster; such items do not even
// enter the tally. The poster comes from the source whose identifier the candidate carries, and
// only when that source is in the search.
TRIAL("Before execution: only certain items without details and with a poster, and from the candidate's source") {
    const stdfs::path root = nooked("twa-l7-czego-nie");

    put(root, "heat.mkv", "film");

    const auto source = std::make_shared<Furnished>();
    const auto tally = std::make_shared<Tally>();

    Plan doubtful = only(chose(film(root), "heat.mkv"), "heat.mkv");

    doubtful.placements.front().standing = Standing::doubtful;

    (void)readied(doubtful, searched(source), images(), tally).get();

    SAME(source->details.load(), 0);
    SAME(tally->whole.load(), std::size_t{0});

    Plan described = only(chose(film(root), "heat.mkv"), "heat.mkv");

    described.placements.front().described = heat().card;
    described.placements.front().pictured = true;

    Candidate bare = heat();

    bare.poster.clear();

    Plan unposted = only(chose(film(root), "heat.mkv", bare), "heat.mkv");

    unposted.placements.front().described = heat().card;
    unposted.placements.front().pictured = true;

    (void)readied(unposted, searched(source), images(), tally).get();

    SAME(tally->whole.load(), std::size_t{0});
    OUGHT(source->asked.empty());

    source->picture = picture();

    const Plan ready = readied(described, searched(source), images(), tally).get();

    SAME(source->details.load(), 0);
    OUGHT(ready.placements.front().described == heat().card);
    SAME(source->asked.size(), std::size_t{1});

    // Two sources: the poster comes from the one whose identifier the candidate carries, even though
    // it stands second.
    const auto other = std::make_shared<Furnished>("inne");

    other->picture = picture();

    Search both = searched(other);

    both.sources.push_back(talcite::Seam<Source>{source});

    (void)readied(described, both, images()).get();

    OUGHT(other->asked.empty());
    SAME(source->asked.size(), std::size_t{2});

    // A poster address whose source is not in the search is nobody to ask: the item does not enter
    // the tally, and no other source is asked for it.
    const auto alone = std::make_shared<Tally>();

    OUGHT(!picturable(searched(other), heat()));
    OUGHT(picturable(searched(source), heat()));

    (void)readied(described, searched(other), images(), alone).get();

    SAME(alone->whole.load(), std::size_t{0});
    OUGHT(other->asked.empty());
}

// Neither a folder with a poster's name nor a file with the stem "poster" that is not an image is a
// poster.
TRIAL("Before execution: a folder poster.jpg and a poster.txt are not a poster") {
    const stdfs::path root = nooked("twa-l7-nie-plakat");

    put(root, "heat/heat.mkv", "film");
    put(root, "heat/poster.txt", "notatka");

    std::error_code why;

    stdfs::create_directories(root / "heat" / "poster.jpg", why);

    const auto source = std::make_shared<Furnished>();

    source->picture = picture();

    Plan plan = only(chose(film(root), "heat"), "heat");

    plan.placements.front().pictured = true;

    const Plan ready = readied(plan, searched(source), images()).get();

    SAME(source->asked.size(), std::size_t{1});
    OUGHT(std::holds_alternative<Moved>(ready.placements.front().steps.back()));
}

// A halt before the start asks nothing; the items go on without details. Leftovers in incoming older
// than a day are removed at the next preparation, fresh ones stay.
TRIAL("Before execution: a halt asks nothing, and old leftovers in incoming are removed") {
    const stdfs::path root = nooked("twa-l7-przerwane");

    put(root, "heat.mkv", "film");

    const stdfs::path stale = put(root, ".twa/incoming/stary.jpg", "stary");
    const stdfs::path fresh = put(root, ".twa/incoming/swiezy.jpg", "świeży");

    stdfs::last_write_time(stale, stdfs::file_time_type::clock::now() - std::chrono::hours{25});

    const auto source = std::make_shared<Furnished>();
    const auto tally = std::make_shared<Tally>();

    tally->halted.store(true);

    const Plan plan = only(chose(film(root), "heat.mkv"), "heat.mkv");
    const Plan ready = readied(plan, searched(source), images(), tally).get();

    SAME(source->details.load(), 0);
    OUGHT(!ready.placements.front().described);
    SAME(tally->whole.load(), std::size_t{1});
    SAME(tally->done.load(), std::size_t{0});

    OUGHT(!stdfs::exists(stale));
    OUGHT(stdfs::exists(fresh));

    const auto counted = std::make_shared<Tally>();

    (void)readied(plan, searched(source), images(), counted).get();

    SAME(counted->done.load(), std::size_t{1});
}

// --- Library -------------------------------------------------------------------------------------

// `described` travels in library.json; a description without it writes NFO files, like every new
// library.
TRIAL("Library: described is in library.json, and without it it is on") {
    const stdfs::path root = nooked("twa-l7-biblioteka");

    founded(film(root, false), twa::codecs::json()).get();

    OUGHT(!found(root, twa::codecs::json()).get()->described);

    founded(film(root), twa::codecs::json()).get();

    OUGHT(found(root, twa::codecs::json()).get()->described);

    put(root, ".twa/library.json", R"({"version": 1, "realm": "film", "layout": "jellyfin", "forgotten": false})");

    OUGHT(found(root, twa::codecs::json()).get()->described);

    put(root, ".twa/library.json", R"({"version": 1, "realm": "film", "layout": "jellyfin", "described": "nie"})");

    OUGHT(found(root, twa::codecs::json()).get()->described);
}

namespace {

// The first tick box in the tree, depth first, or null.
talcite::ui::Tick* ticked(talcite::ui::Node& under) {
    if (auto* one = dynamic_cast<talcite::ui::Tick*>(&under)) return one;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Tick* found = ticked(*under.children()[at])) return found;

    return nullptr;
}

// Every list of choices in the tree, depth first.
void selects(talcite::ui::Node& under, std::vector<talcite::ui::Select*>& into) {
    if (auto* one = dynamic_cast<talcite::ui::Select*>(&under)) into.push_back(one);

    for (std::size_t at = 0; at < under.children().many(); ++at) selects(*under.children()[at], into);
}

}

// Both library windows have the box "Write NFO from source descriptions". The New library window
// ticks it unless the folder is played by Plex, which does not read NFO files; the Library settings
// window shows what the description says. The windows' values carry it on.
TRIAL("Library: the windows show and return described") {
    const stdfs::path root = nooked("twa-l7-okno-biblioteki");
    const Library start{root};

    twa::ui::FoundingDialog fresh{Inspection{}, Den{}, Hoard{}, start};

    talcite::ui::Tick* one = ticked(fresh);

    OUGHT(one != nullptr);
    SAME(one->text(), std::string{"Write NFO from source descriptions"});
    OUGHT(one->ticked());
    OUGHT(fresh.value().described);

    Inspection plexed;

    plexed.layout = Layout::plex;

    twa::ui::FoundingDialog served{plexed, Den{}, Hoard{}, start};

    OUGHT(!ticked(served)->ticked());
    OUGHT(!served.value().described);

    twa::ui::LibraryDialog known{film(root, false), Den{}, Hoard{}, start};

    talcite::ui::Tick* other = ticked(known);

    OUGHT(!other->ticked());
    OUGHT(!known.value().described);

    other->pick();

    OUGHT(known.value().described);
}

// In the New library window the NFO tick follows the program until the person touches it: Plex does
// not read NFO files, the others do. Once touched it stays as the person left it, and the value
// carries the realm, the program and the tick. The programs stand in the order Plex, Jellyfin,
// Emby, Kodi, No server, and the arrows move along them.
TRIAL("Library: the NFO tick follows the program until touched") {
    const Library start{nooked("twa-l7-okno-nfo")};

    const auto window = std::make_shared<twa::ui::FoundingDialog>(Inspection{}, Den{}, Hoard{}, start);

    talcite::ui::Root screen;

    const auto modals = std::make_shared<talcite::ui::Modals>();

    screen.children().add(modals);
    (void)screen.render({{0, 0}, {100, 40}});
    modals->open(window);
    (void)screen.render({{0, 0}, {100, 40}});

    std::vector<talcite::ui::Select*> lists;

    selects(*window, lists);

    talcite::ui::Tick* tick = ticked(*window);

    SAME(lists.size(), std::size_t{2});
    OUGHT(tick != nullptr);

    if (lists.size() != 2 || tick == nullptr) return;

    const auto moved = [&screen](talcite::ui::Select& one, talcite::ui::Code way, int times) {
        one.focus();

        for (int at = 0; at < times; ++at) {
            talcite::ui::KeyEvent key{talcite::ui::Key{way}};

            (void)screen.dispatch(key);
        }
    };

    OUGHT(tick->ticked());

    moved(*lists[1], talcite::ui::Code::left, 4);

    SAME(lists[1]->value(), std::string{"Plex"});
    OUGHT(!tick->ticked());

    moved(*lists[1], talcite::ui::Code::right, 3);

    SAME(lists[1]->value(), std::string{"Kodi"});
    OUGHT(tick->ticked());

    tick->pick();
    moved(*lists[1], talcite::ui::Code::left, 2);

    SAME(lists[1]->value(), std::string{"Jellyfin"});
    OUGHT(!tick->ticked());

    moved(*lists[0], talcite::ui::Code::right, 1);

    const Library made = window->value();

    SAME(made.realm, Realm::music);
    SAME(made.layout, Layout::jellyfin);
    OUGHT(!made.described);
    OUGHT(!window->changed());
}
