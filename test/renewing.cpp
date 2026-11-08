#include "twa/plan.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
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
#include "talcite/json.hpp"
#include "talcite/seam.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/nfo.hpp"
#include "twa/shelf.hpp"

#include "approvals.hpp"
#include "drafts.hpp"
#include "image.hpp"
#include "pictures.hpp"
#include "review.hpp"
#include "sourced.hpp"
#include "xml.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"
#include "tagger.hpp"

// Series and albums in order, filled in and checked against the sources: a series lacks its NFO
// files, the stories in them, its poster and its seasons' posters, an album its album.nfo and its
// cover; the season posters also come with an ordinary tidy-up. A check of the sources asks a
// series' source for the episodes of each of its seasons and updates what twa wrote of an episode,
// leaving what someone wrote; an album's cover only comes where there is none. The plan and the
// execution run on the pool, so the trials wait on the promises directly; the sources are fakes.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

// A path from a UTF-8 string.
stdfs::path pathed(const std::string& one) { return talcite::fs::from_string(one); }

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

// Whether something stands at the relative path under the root.
bool there(const stdfs::path& root, const std::string& relative) {
    std::error_code why;

    return stdfs::exists(root / pathed(relative), why);
}

// A 20x8 PNG, the same as in the other poster trials.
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

// The image provider backed by stb.
talcite::Seam<talcite::ImageProvider> images() { return talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()}; }

// What the fake TMDB has now: the series' story and poster, the story of the first episode, and
// the address of the first season's poster.
struct Now {
    std::string story = "Nauczyciel chemii.";
    std::string poster = "https://image.tmdb.org/t/p/original/breaking.jpg";
    std::string first = "Zarys 1x1.";
    std::string season = "https://image.tmdb.org/t/p/original/sezon.jpg";
};

// The candidate of Breaking Bad in the fake TMDB, with the series' poster address as it has it.
Candidate breaking(const Now& now) {
    Candidate made;

    made.source = "tmdb";
    made.id = "1396";
    made.poster = now.poster;
    made.card.identity.kind = Kind::series;
    made.card.identity.title = "Breaking Bad";
    made.card.identity.years = Years{2008, 2013};
    made.card.description.set(Trait::ids, Value{std::map<std::string, std::string>{{"tmdb", "1396"}}});

    return made;
}

// A fake TMDB for series and films: the details of a series (its story, ids and poster address) or
// of a film (a story), two episodes in every season with their stories and the season's poster
// address, as it has them now (`now`), and the poster from `picture`. It counts the questions and
// records the poster addresses asked for.
class Aired : public Source {
public:
    // The source's name shown to people.
    [[nodiscard]] std::string_view name() const override { return "Atrapa TMDB"; }

    // Known under TMDB's id, as the ids in NFO files are.
    [[nodiscard]] std::string_view id() const override { return "tmdb"; }

    // Films and series.
    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::movie || kind == Kind::series; }

    // Every search finds Breaking Bad.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        return talcite::ready(std::vector<Candidate>{breaking(told())});
    }

    // The details: a series' story, its ids, its language and its poster address now; a film's
    // story.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue) override {
        details.fetch_add(1);

        const Now said = told();

        if (one.card.identity.kind == Kind::movie) {
            one.card.description.set(Trait::plot, Value{std::string{"Złodziej i policjant."}});

            return talcite::ready(std::move(one));
        }

        one.card.description.set(Trait::plot, Value{said.story});
        one.card.description.set(Trait::language, Value{std::string{"en"}});
        one.card.description.set(Trait::ids, Value{std::map<std::string, std::string>{{"tmdb", one.id}}});
        one.poster = said.poster;

        return talcite::ready(std::move(one));
    }

    // Two episodes of the season, with their titles and stories, and the season's poster address.
    [[nodiscard]] talcite::Promise<Episodes> episodes(Candidate, int season, Tongue) override {
        seasons.fetch_add(1);

        const Now said = told();

        Episodes made;

        for (int number = 1; number <= 2; ++number) {
            Card card;

            card.identity.kind = Kind::episode;
            card.identity.number = number;
            card.identity.title = "Odcinek " + std::to_string(season) + "x" + std::to_string(number);
            card.identity.parent = std::make_shared<const Identity>(Identity{Kind::season, "", "", {}, season, {}, {}});
            card.description.set(Trait::plot, Value{season == 1 && number == 1 ? said.first : "Zarys " + std::to_string(season) + "x" + std::to_string(number) + "."});

            made.cards.push_back(std::move(card));
        }

        made.poster = said.season;

        return talcite::ready(std::move(made));
    }

    // Records the poster's address asked for and gives `picture`.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate one) override {
        {
            const std::lock_guard<std::mutex> held{guard_};

            asked.push_back(one.poster);
        }

        return talcite::ready(picture());
    }

    // Changes what the source has now.
    void changed(Now given) {
        const std::lock_guard<std::mutex> held{guard_};

        now_ = std::move(given);
    }

    // What the source has now.
    [[nodiscard]] Now told() const {
        const std::lock_guard<std::mutex> held{guard_};

        return now_;
    }

    // The poster addresses asked for so far.
    [[nodiscard]] std::vector<std::string> posters() const {
        const std::lock_guard<std::mutex> held{guard_};

        return asked;
    }

    std::atomic<int> details{0};
    std::atomic<int> seasons{0};

private:
    mutable std::mutex guard_;
    std::vector<std::string> asked;
    Now now_;
};

// A search over the given sources, in Polish with English as the fallback.
Search searched(std::vector<std::shared_ptr<Source>> these) {
    Search made;

    for (const std::shared_ptr<Source>& one : these) made.sources.push_back(talcite::Seam<Source>{one});

    made.tongue = Tongue{"pl-PL", "en-US"};

    return made;
}

// A Jellyfin film library at the root, with NFO files.
Library films(const stdfs::path& root) { return Library{root, Layout::jellyfin, Realm::film, true}; }

// What tidying up looks for: posters, sources to ask, a period of thirty days.
Lacks wanted() { return Lacks{true, true, std::chrono::days{30}}; }

// The tidy-up plan of the library with the approvals and what its items lack.
Plan looked(const Library& on, const twa::codecs::Readers& readers) {
    const twa::codecs::Json json = twa::codecs::json();

    return lacked(with_approvals(planned(on, readers).get(), json, true).get(), wanted(), json).get();
}

// The placement coming from the given relative path; throws when there is none. The name comes as a
// view, so that no temporary string stands behind the returned reference.
const Placement& at(const Plan& from, std::string_view relative) {
    for (const Placement& one : from.placements)
        if (one.from == pathed(std::string{relative})) return one;

    throw std::runtime_error{"There is no item " + std::string{relative} + "."};
}

// The item at `from` approved by the ledger as following `candidate`: an approval written as the
// plan window writes one, by the print of the item's principal file.
void approved_as(const Library& on, const std::string& from, const Candidate& candidate) {
    const std::optional<stdfs::path> file = principal(on.root, pathed(from));
    const std::optional<std::string> print = file ? printed(*file) : std::nullopt;

    OUGHT(print.has_value());

    if (!print) return;

    Plan plan;

    plan.library = on;

    Placement one;

    one.from = pathed(from);
    one.to = pathed(from);
    one.standing = Standing::certain;
    one.steps.push_back(Approved{*print, pathed(from), std::nullopt, approval_of(candidate)});

    plan.placements.push_back(std::move(one));

    (void)carried(History{on.root, twa::codecs::json()}, std::move(plan)).get();
}

// The series where it lies once tidied up.
constexpr std::string_view show = "Breaking Bad (2008-2013)";

// Breaking Bad tidied up from two loose episodes of its first season (and `more`), following the
// fake TMDB's candidate, with its NFO files and posters, and approved: the series stands in order
// afterwards, and the memory of the sources knows what twa wrote.
void aired(const Library& on, const std::shared_ptr<Aired>& source, const std::vector<std::string>& more = {}) {
    put(on.root, "Breaking.Bad.S01E01.mkv", "e1");
    put(on.root, "Breaking.Bad.S01E02.mkv", "e2");

    for (const std::string& one : more) put(on.root, one, one);

    Plan made = planned(on, coded()).get();

    std::size_t which = 0;

    while (which < made.placements.size() && made.placements[which].parts.empty()) ++which;

    OUGHT(which < made.placements.size());

    made.placements[which].candidates = {Ranked{breaking(source->told()), 1.0}};

    Plan picked = chosen(std::move(made), which, 0).get();

    Placement one = picked.placements[which];

    one.standing = Standing::certain;
    one.pictured = true;

    picked.placements = {one};
    picked.clashes.clear();

    const Plan ready = readied(std::move(picked), searched({source}), images()).get();

    OUGHT(carried(History{on.root, twa::codecs::json()}, ready, {}, coded()).get().has_value());

    approved_as(on, std::string{show}, breaking(source->told()));
}

// The story of the episode with the number in an NFO file.
std::string story_of(const stdfs::path& where, int episode) {
    Nfo one{coded()};

    one.bytes(talcite::bytes(inside(where)));
    one.aim(episode);

    const Description told = one.description();
    const std::string* plot = told.get<std::string>(Trait::plot);

    return plot != nullptr ? *plot : std::string{};
}

// Makes the memory of the sources say that the work with the id was last asked `ago`.
void asked_ago(const stdfs::path& root, const std::string& id, std::chrono::days ago) {
    const twa::codecs::Json json = twa::codecs::json();

    Sourcing memory = Sourcing::recalled(root, json);

    memory.checked({id}, std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()) - ago);
    memory.kept(root, json).get();
}

// The plan window's choice of a plan: every item to fill in, ticked as it stands.
Plan carried_out(const Plan& plan, const Search& search) {
    const twa::ui::Review review{plan};

    return readied(review.chosen(true, search), search, images()).get();
}

}

// The episode cache of Breaking Bad changed as a later answer of the source would change it: the
// series ending in `to`, and its first episode under the original title `first`.
void recached(const stdfs::path& root, int to, const std::string& first) {
    const stdfs::path file = root / ".twa" / "episodes.json";
    const std::string text = inside(file);

    talcite::Bytes bytes;

    for (const char one : text) bytes.push_back(static_cast<std::byte>(one));

    talcite::json::Value all = twa::codecs::json().decoded(bytes);
    talcite::json::Value* shows = talcite::json::member(all, "shows");
    talcite::json::Value* show = shows != nullptr ? talcite::json::member(*shows, "tmdb:1396") : nullptr;

    OUGHT(show != nullptr && show->object() != nullptr);

    if (show == nullptr || show->object() == nullptr) return;

    if (talcite::json::Value* ending = talcite::json::member(*show, "to")) *ending = talcite::json::Value{to};
    else show->object()->push_back(talcite::json::Member{"to", talcite::json::Value{to}});

    talcite::json::Value* seasons = talcite::json::member(*show, "seasons");
    talcite::json::Value* season = seasons != nullptr ? talcite::json::member(*seasons, "1") : nullptr;
    talcite::json::Value* episodes = season != nullptr ? talcite::json::member(*season, "episodes") : nullptr;

    OUGHT(episodes != nullptr && episodes->array() != nullptr && !episodes->array()->empty());

    if (episodes == nullptr || episodes->array() == nullptr || episodes->array()->empty()) return;

    talcite::json::Value& one = episodes->array()->front();

    if (talcite::json::Value* original = talcite::json::member(one, "original")) *original = talcite::json::Value{first};
    else one.object()->push_back(talcite::json::Member{"original", talcite::json::Value{first}});

    const talcite::Bytes written = twa::codecs::json().encoded(all);

    std::ofstream{file, std::ios::binary | std::ios::trunc}.write(reinterpret_cast<const char*>(written.data()), static_cast<std::streamsize>(written.size()));
}

// --- Season posters ------------------------------------------------------------------------------

// Where a season's poster lies in each layout: in the season's folder, or in the series folder
// under the number (Plex) or with a suffix (Kodi), the specials under a name of their own. Tidying
// up a series puts the poster of each season the source has one for, beside its own poster, and
// the memory of the sources keeps the address of each under its scope.
TRIAL("Season posters: where they lie, and tidying up a series puts them") {
    SAME(season_poster_of(Seasoned::inside, pathed("S"), pathed("S/Season 01"), 1), pathed("S/Season 01/poster"));
    SAME(season_poster_of(Seasoned::stamped, pathed("S"), pathed("S/Season 01"), 1), pathed("S/Season01"));
    SAME(season_poster_of(Seasoned::above, pathed("S"), pathed("S/Season 01"), 1), pathed("S/season01-poster"));
    SAME(season_poster_of(Seasoned::above, pathed("S"), pathed("S/Specials"), 0), pathed("S/season-specials-poster"));

    const stdfs::path root = nooked("twa-sezony-plakaty");
    const auto source = std::make_shared<Aired>();

    aired(films(root), source);

    OUGHT(there(root, std::string{show} + "/poster.png"));
    OUGHT(there(root, std::string{show} + "/Season 01/poster.png"));

    const std::vector<std::string> asked = source->posters();

    OUGHT(std::find(asked.begin(), asked.end(), "https://image.tmdb.org/t/p/original/sezon.jpg") != asked.end());

    const Sourcing memory = Sourcing::recalled(root, twa::codecs::json());
    const Sourced* known = memory.find({"tmdb:1396"});

    OUGHT(known != nullptr);

    if (known == nullptr) return;

    OUGHT(known->addresses.contains("s1") && known->addresses.at("s1") == "https://image.tmdb.org/t/p/original/sezon.jpg");
    OUGHT(known->written.contains("s1e1/plot"));
    OUGHT(known->written.contains("plot"));
}

// --- What a series in order lacks ----------------------------------------------------------------

// A series in order whose episode lost its NFO and whose season lost its poster stands to fill in
// once the source was not asked lately: the missing NFO as new, the season's poster under its
// season. Carried out, the source gives the episode's story and the season's poster again.
TRIAL("Series in order: a missing episode NFO and a season's poster are offered and come") {
    const stdfs::path root = nooked("twa-sezony-braki");
    const auto source = std::make_shared<Aired>();
    const Library on = films(root);

    aired(on, source);

    std::error_code why;

    stdfs::remove(root / pathed(std::string{show} + "/Season 01/Breaking Bad S01E02.nfo"), why);
    stdfs::remove(root / pathed(std::string{show} + "/Season 01/poster.png"), why);

    // Asked lately, only the NFO missing altogether is offered.
    const std::optional<Lacking> lately = at(looked(on, coded()), show).lacking;

    OUGHT(lately.has_value() && lately->nfos.size() == 1 && lately->posters.empty());

    asked_ago(root, "tmdb:1396", std::chrono::days{40});

    const Plan plan = looked(on, coded());
    const std::optional<Lacking>& lacks = at(plan, show).lacking;

    OUGHT(lacks.has_value());

    if (!lacks) return;

    OUGHT(lacks->nfos == std::vector<Fill>{Fill{Wrote{pathed(std::string{show} + "/Season 01/Breaking Bad S01E02.nfo"), true}, {}, 1}});
    OUGHT(lacks->posters == std::vector<Poster>{Poster{pathed(std::string{show} + "/Season 01/poster"), 1}});

    const int seasons = source->seasons.load();
    const Plan ready = carried_out(plan, searched({source}));

    SAME(source->seasons.load(), seasons + 1);
    OUGHT(carried(History{root, twa::codecs::json()}, ready, {}, coded()).get().has_value());

    SAME(story_of(root / pathed(std::string{show} + "/Season 01/Breaking Bad S01E02.nfo"), 2), std::string{"Zarys 1x2."});
    OUGHT(there(root, std::string{show} + "/Season 01/poster.png"));
}

// A series in order whose cached episodes changed since it was tidied up under them: tidying up and
// the lens see the same thing, the first episode under the title the cache knows now ("I.F.T", dots
// and all), and the series stays where it is, under the years the person approved, though the cache
// says another end. Carried out, the episode stands under its new name, and both see the series in
// order.
TRIAL("Series in order: tidying up and the lens name the episodes alike, the approval keeps the years") {
    const stdfs::path root = nooked("twa-sezony-zgodnie");
    const auto source = std::make_shared<Aired>();
    const Library on = films(root);

    aired(on, source);

    // The source's episodes go into the cache, as a plan that asks the sources keeps them.
    (void)twa::shelf::aired(with_approvals(planned(on, coded()).get(), twa::codecs::json(), false).get(), searched({source}), twa::codecs::json())
        .get();

    OUGHT(stdfs::exists(root / ".twa" / "episodes.json"));

    // Tidied up once more, the episodes take the cached titles, and the series is in order.
    const auto tidied = [&on, &root] {
        const Plan tidying = with_approvals(planned(on, coded()).get(), twa::codecs::json(), true).get();

        Plan going = tidying;

        going.placements = {at(tidying, show)};
        going.clashes.clear();

        OUGHT(carried(History{root, twa::codecs::json()}, going, {}, coded()).get().has_value());
    };

    tidied();

    OUGHT(there(root, std::string{show} + "/Season 01/Breaking Bad S01E01 - Odcinek 1x1.mkv"));
    SAME(at(reckoned(on, coded(), searched({source}), twa::codecs::json()).get(), show).standing, Standing::tidy);

    recached(root, 2014, "I.F.T");

    const Plan tidying = with_approvals(planned(on, coded()).get(), twa::codecs::json(), true).get();
    const Plan lens = reckoned(on, coded(), searched({source}), twa::codecs::json()).get();
    const Placement& one = at(tidying, show);
    const Placement& seen = at(lens, show);

    SAME(one.to, pathed(std::string{show}));
    SAME(seen.to, pathed(std::string{show}));
    SAME(one.standing, Standing::certain);
    OUGHT(one.steps == seen.steps);

    bool renamed = false;

    for (const Step& step : one.steps)
        if (const auto* moved = std::get_if<Moved>(&step))
            renamed = renamed || moved->to.filename() == pathed("Breaking Bad S01E01 - I.F.T.mkv");

    OUGHT(renamed);

    tidied();

    OUGHT(there(root, std::string{show} + "/Season 01/Breaking Bad S01E01 - I.F.T.mkv"));

    SAME(at(with_approvals(planned(on, coded()).get(), twa::codecs::json(), true).get(), show).standing, Standing::tidy);
    SAME(at(reckoned(on, coded(), searched({source}), twa::codecs::json()).get(), show).standing, Standing::tidy);
}

// --- Changes in the sources ----------------------------------------------------------------------

// The source changed the story of the first episode, which twa wrote, and of the second, which
// someone has rewritten since, and has a new poster for the season: a check asks for the details
// and the season's episodes, and only twa's story and twa's season poster change. Carried out
// without asking again, the old poster goes to the trash; undone, everything is as it was.
TRIAL("Series changes: what twa wrote of an episode and of a season is updated, someone's stays") {
    const stdfs::path root = nooked("twa-sezony-zmiany");
    const twa::codecs::Json json = twa::codecs::json();
    const auto source = std::make_shared<Aired>();
    const Library on = films(root);

    aired(on, source);

    const stdfs::path second = root / pathed(std::string{show} + "/Season 01/Breaking Bad S01E02.nfo");
    std::string rewritten = inside(second);

    const std::size_t plot = rewritten.find("Zarys 1x2.");

    OUGHT(plot != std::string::npos);

    if (plot == std::string::npos) return;

    rewritten.replace(plot, std::string{"Zarys 1x2."}.size(), "Opis kogoś.");
    put(root, std::string{show} + "/Season 01/Breaking Bad S01E02.nfo", rewritten);

    Now later;

    later.first = "Nowy zarys.";
    later.season = "https://image.tmdb.org/t/p/original/sezon-nowy.jpg";

    source->changed(later);

    const int details = source->details.load();
    const int seasons = source->seasons.load();

    const Plan plan = rechecked(looked(on, coded()), searched({source}), Rechecks{true, true, std::chrono::days{30}}, json).get();

    SAME(source->details.load(), details + 1);
    SAME(source->seasons.load(), seasons + 1);

    const std::optional<Lacking>& lacks = at(plan, show).lacking;

    OUGHT(lacks.has_value());

    if (!lacks) return;

    const std::map<std::string, std::vector<Trait>> replaced{{"s1e1", {Trait::plot}}};

    OUGHT(lacks->nfos == std::vector<Fill>{Fill{Wrote{pathed(std::string{show} + "/Season 01/Breaking Bad S01E01.nfo"), false}, replaced, 1}});
    OUGHT(lacks->posters == std::vector<Poster>{Poster{pathed(std::string{show} + "/Season 01/poster"), 1,
                                                       pathed(std::string{show} + "/Season 01/poster.png")}});

    const Plan ready = carried_out(plan, searched({source}));

    SAME(source->details.load(), details + 1);
    SAME(source->seasons.load(), seasons + 1);

    const History history{root, json};
    const std::optional<Entry> entry = carried(history, ready, {}, coded()).get();

    OUGHT(entry.has_value());

    if (!entry) return;

    const stdfs::path first = root / pathed(std::string{show} + "/Season 01/Breaking Bad S01E01.nfo");

    SAME(story_of(first, 1), std::string{"Nowy zarys."});
    SAME(story_of(second, 2), std::string{"Opis kogoś."});
    OUGHT(there(root, std::string{show} + "/Season 01/poster.png"));

    const Sourcing memory = Sourcing::recalled(root, json);
    const Sourced* known = memory.find({"tmdb:1396"});

    OUGHT(known != nullptr && known->addresses.contains("s1") && known->addresses.at("s1") == later.season);

    OUGHT(carried(history, reversed(history, *entry).get(), {}, coded()).get().value().missed.empty());

    SAME(story_of(first, 1), std::string{"Zarys 1x1."});
    OUGHT(there(root, std::string{show} + "/Season 01/poster.png"));
}

// A new season dropped into an approved series (a file named by its code alone, into the series'
// folder): the series' approval stands for what it is, but what comes is new to the library, so the
// episode gets its NFO, the new season its season.nfo and its poster, as for any series that comes.
TRIAL("Series drop: a new season in an approved series gets its NFO files and its poster") {
    const stdfs::path root = nooked("twa-sezony-wrzut");
    const stdfs::path down = nooked("twa-sezony-wrzut-dl");
    const auto source = std::make_shared<Aired>();
    const Library on = films(root);
    const twa::codecs::Json json = twa::codecs::json();

    aired(on, source);

    const stdfs::path video = put(down, "S02E01.mkv", "n1");

    const Plan plan = unframed(with_approvals(dropped(on, {video}, root / pathed(std::string{show}), false, coded()).get(), json, true).get(),
                               searched({source}), json)
                          .get();

    SAME(plan.placements.size(), std::size_t{1});
    OUGHT(approved(plan.placements.front()));

    // The series has its poster already; only the new season's comes.
    const std::size_t asked = source->posters().size();

    OUGHT(carried(History{root, json}, carried_out(plan, searched({source})), {}, coded()).get().has_value());

    SAME(source->posters().size(), asked + 1);
    SAME(source->posters().back(), std::string{"https://image.tmdb.org/t/p/original/sezon.jpg"});

    SAME(inside(root / pathed(std::string{show} + "/Season 02/Breaking Bad S02E01.mkv")), std::string{"n1"});
    SAME(story_of(root / pathed(std::string{show} + "/Season 02/Breaking Bad S02E01.nfo"), 1), std::string{"Zarys 2x1."});
    OUGHT(there(root, std::string{show} + "/Season 02/season.nfo"));
    OUGHT(there(root, std::string{show} + "/Season 02/poster.png"));
}

// By itself tidying up counts a series as one request and one more for each of its seasons: with a
// limit of three requests the series of two seasons, the longest unasked, takes them all, and the
// film waits; with four both are asked.
TRIAL("Series changes: a series costs a request for each of its seasons in the limit") {
    const stdfs::path root = nooked("twa-sezony-limit");
    const twa::codecs::Json json = twa::codecs::json();
    const auto source = std::make_shared<Aired>();
    const Library on = films(root);

    aired(on, source, {"Breaking.Bad.S02E01.mkv"});

    put(root, "Heat (1995)/Heat (1995).mkv", "heat");
    put(root, "Heat (1995)/Heat (1995).nfo",
        "<movie><title>Heat</title><year>1995</year><plot>Kto inny.</plot><uniqueid type=\"tmdb\">949</uniqueid></movie>");
    put(root, "Heat (1995)/poster.jpg");

    asked_ago(root, "tmdb:1396", std::chrono::days{50});
    asked_ago(root, "tmdb:949", std::chrono::days{40});

    const Plan base = looked(on, coded());

    OUGHT(std::none_of(base.placements.begin(), base.placements.end(), [](const Placement& one) { return one.lacking.has_value(); }));

    const int details = source->details.load();
    const int seasons = source->seasons.load();

    (void)rechecked(base, searched({source}), Rechecks{false, false, std::chrono::days{30}, 3}, json).get();

    SAME(source->details.load(), details + 1);
    SAME(source->seasons.load(), seasons + 2);

    asked_ago(root, "tmdb:1396", std::chrono::days{50});

    (void)rechecked(base, searched({source}), Rechecks{false, false, std::chrono::days{30}, 4}, json).get();

    SAME(source->details.load(), details + 3);
    SAME(source->seasons.load(), seasons + 4);
}

// --- Albums --------------------------------------------------------------------------------------

namespace {

// The MusicBrainz candidate of The Wall: a release group with its artist and year.
Candidate wall() {
    Candidate made;

    made.source = "musicbrainz";
    made.id = "f2026101";
    made.card.identity.kind = Kind::album;
    made.card.identity.title = "The Wall";
    made.card.identity.by = "Pink Floyd";
    made.card.identity.years.from = 1979;
    made.card.description.set(Trait::ids, Value{std::map<std::string, std::string>{{"musicbrainzreleasegroup", "f2026101"}}});

    return made;
}

// A fake MusicBrainz: the details of an album, with the genres it has now (`genres`), and no
// poster address, since covers come from the Cover Art Archive. It counts the questions.
class Grouped : public Source {
public:
    // The source's name shown to people.
    [[nodiscard]] std::string_view name() const override { return "Atrapa MusicBrainz"; }

    // Known under MusicBrainz's id.
    [[nodiscard]] std::string_view id() const override { return "musicbrainz"; }

    // Only albums.
    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::album; }

    // A search finds nothing: an album in order is never searched for.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        return talcite::ready(std::vector<Candidate>{});
    }

    // The details: the candidate's card with the genres now.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue) override {
        details.fetch_add(1);

        std::vector<std::string> now;

        {
            const std::lock_guard<std::mutex> held{guard_};

            now = genres_;
        }

        one.card.description.set(Trait::genre, Value{std::move(now)});

        return talcite::ready(std::move(one));
    }

    // MusicBrainz gives no pictures.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override { return talcite::ready(talcite::Bytes{}); }

    // Changes the genres the source has now.
    void genres(std::vector<std::string> given) {
        const std::lock_guard<std::mutex> held{guard_};

        genres_ = std::move(given);
    }

    std::atomic<int> details{0};

private:
    std::mutex guard_;
    std::vector<std::string> genres_{"Rock"};
};

// A fake Cover Art Archive: a picture for every album with a MusicBrainz number, from `picture`.
class Covered : public Source {
public:
    // The source's name shown to people.
    [[nodiscard]] std::string_view name() const override { return "Atrapa Cover Art Archive"; }

    // Known under its own id.
    [[nodiscard]] std::string_view id() const override { return "coverart"; }

    // Only albums.
    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::album; }

    // The archive is not searched.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        return talcite::ready(std::vector<Candidate>{});
    }

    // The archive adds no description.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue) override { return talcite::ready(std::move(one)); }

    // A picture for every album card with a MusicBrainz number.
    [[nodiscard]] bool pictures(const Card& one) const override {
        const auto* ids = one.description.get<std::map<std::string, std::string>>(Trait::ids);

        return one.identity.kind == Kind::album && ids != nullptr && ids->contains("musicbrainzreleasegroup");
    }

    // The cover, counted.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        covers.fetch_add(1);

        return talcite::ready(picture());
    }

    std::atomic<int> covers{0};
};

// A Plex music library at the root, with NFO files.
Library music(const stdfs::path& root) { return Library{root, Layout::plex, Realm::music, true}; }

// The album where it lies.
constexpr std::string_view album = "Pink Floyd/The Wall (1979)";

// The Wall in its place, two tracks with their tags, approved as MusicBrainz's release group.
void walled(const Library& on) {
    put(on.root, std::string{album} + "/01 - In the Flesh.mp3", id3("The Wall", "Pink Floyd", "1/2", "In the Flesh", "id3v2|TDRC|1979\n"));
    put(on.root, std::string{album} + "/02 - The Thin Ice.mp3", id3("The Wall", "Pink Floyd", "2/2", "The Thin Ice", "id3v2|TDRC|1979\n"));

    approved_as(on, std::string{album}, wall());
}

}

// An album in order without album.nfo and without a cover stands to fill in: the NFO as new, the
// cover as "folder". Carried out, MusicBrainz gives the details and the Cover Art Archive the
// cover.
TRIAL("Albums in order: a missing album.nfo and cover are offered and come") {
    const stdfs::path root = nooked("twa-album-braki");
    const Library on = music(root);

    walled(on);

    const Plan plan = looked(on, faked(coded()));
    const std::optional<Lacking>& lacks = at(plan, album).lacking;

    OUGHT(lacks.has_value());

    if (!lacks) return;

    OUGHT(lacks->nfos == std::vector<Fill>{Fill{Wrote{pathed(std::string{album} + "/album.nfo"), true}}});
    OUGHT(lacks->posters == std::vector<Poster>{Poster{pathed(std::string{album} + "/folder")}});

    const auto groups = std::make_shared<Grouped>();
    const auto covers = std::make_shared<Covered>();

    const Plan ready = carried_out(plan, searched({groups, covers}));

    OUGHT(carried(History{root, twa::codecs::json()}, ready, {}, coded()).get().has_value());

    OUGHT(inside(root / pathed(std::string{album} + "/album.nfo")).find("Rock") != std::string::npos);
    OUGHT(there(root, std::string{album} + "/folder.png"));
    SAME(covers->covers.load(), 1);
}

// A check of the sources about an album: a genre twa wrote gives way to the one MusicBrainz has
// now, and the cover that stands stays, since nothing tells whether the archive has another.
TRIAL("Albums: a check updates what twa wrote, and a standing cover stays") {
    const stdfs::path root = nooked("twa-album-zmiany");
    const twa::codecs::Json json = twa::codecs::json();
    const Library on = music(root);

    walled(on);

    const auto groups = std::make_shared<Grouped>();
    const auto covers = std::make_shared<Covered>();

    OUGHT(carried(History{root, json}, carried_out(looked(on, faked(coded())), searched({groups, covers})), {}, coded()).get().has_value());

    groups->genres({"Progressive Rock"});

    const Plan plan = rechecked(looked(on, faked(coded())), searched({groups, covers}), Rechecks{true, true, std::chrono::days{30}}, json).get();
    const std::optional<Lacking>& lacks = at(plan, album).lacking;

    OUGHT(lacks.has_value());

    if (!lacks) return;

    const std::map<std::string, std::vector<Trait>> replaced{{"", {Trait::genre}}};

    OUGHT(lacks->nfos == std::vector<Fill>{Fill{Wrote{pathed(std::string{album} + "/album.nfo"), false}, replaced}});
    OUGHT(lacks->posters.empty());

    OUGHT(carried(History{root, json}, carried_out(plan, searched({groups, covers})), {}, coded()).get().has_value());

    const std::string written = inside(root / pathed(std::string{album} + "/album.nfo"));

    OUGHT(written.find("Progressive Rock") != std::string::npos);
    SAME(covers->covers.load(), 1);
}
