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

#include "talcite/choice.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/node.hpp"
#include "talcite/seam.hpp"
#include "talcite/tick.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/nfo.hpp"
#include "twa/panels.hpp"
#include "twa/reviewdialog.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"

#include "approvals.hpp"
#include "image.hpp"
#include "review.hpp"
#include "sourced.hpp"
#include "xml.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// Filling in what the items in order lack: an approved film in its place without an NFO, without a
// story in it or without a poster stands apart in the plan window (`lacked`, `Section::fill`), and
// before the execution the source it is known by gives its details and its poster by its ids,
// without matching it again (`readied`, `identified`). What a source said, and when, is remembered
// in .twa/sourced.json (`Sourcing`), so that what it could not give is not offered again until the
// library's period of checking the sources passes. The plan and the execution run on the pool, so
// the trials wait on the promises directly; the source is a fake.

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

// A Jellyfin film library at the root, writing NFO files unless told otherwise.
Library film(const stdfs::path& root, bool described = true) { return Library{root, Layout::jellyfin, Realm::film, described}; }

// An NFO of a film with its TMDB id, which approves it, and a story when one is given.
std::string nfo(const std::string& title, int year, const std::string& id, const std::string& story = {}) {
    return "<movie><title>" + title + "</title><year>" + std::to_string(year) + "</year>" + (story.empty() ? "" : "<plot>" + story + "</plot>") +
           "<uniqueid type=\"tmdb\">" + id + "</uniqueid></movie>";
}

// What tidying up looks for: posters, sources to ask, a period of thirty days.
Lacks wanted(bool pictures = true, bool asking = true, std::chrono::days recheck = std::chrono::days{30}) {
    return Lacks{pictures, asking, recheck};
}

// The tidy-up plan of the library with the approvals and what its items lack.
Plan looked(const Library& on, Lacks lacks = wanted()) {
    const twa::codecs::Json json = twa::codecs::json();

    return lacked(with_approvals(planned(on, coded()).get(), json, true).get(), lacks, json).get();
}

// The placement coming from the given relative path; throws when there is none. The name comes as a
// view: a string made from a literal would be a temporary, and the compiler would suspect the
// returned reference of pointing into it.
const Placement& at(const Plan& from, std::string_view relative) {
    for (const Placement& one : from.placements)
        if (one.from == pathed(std::string{relative})) return one;

    throw std::runtime_error{"There is no item " + std::string{relative} + "."};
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

// The image provider backed by stb.
talcite::Seam<talcite::ImageProvider> images() { return talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()}; }

// A fake TMDB: the details of the film asked for, with the story and the poster's address it has
// now (`now`), and Heat's IMDb id; the film by its IMDb id; the poster from `picture`. It counts
// the questions.
class Told : public Source {
public:
    // The source's name shown to people.
    [[nodiscard]] std::string_view name() const override { return "Atrapa TMDB"; }

    // Known under TMDB's id, as the ids in NFO files are.
    [[nodiscard]] std::string_view id() const override { return "tmdb"; }

    // Only films.
    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::movie; }

    // A search finds nothing: an item to fill in is never searched for.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        sought.fetch_add(1);

        return talcite::ready(std::vector<Candidate>{});
    }

    // The film of the IMDb id tt0113277 as TMDB's 949; nothing for anything else.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> identified(std::map<std::string, std::string> ids, Tongue) override {
        const auto imdb = ids.find("imdb");

        if (imdb == ids.end() || imdb->second != "tt0113277") return talcite::ready(std::vector<Candidate>{});

        Candidate made;

        made.source = "tmdb";
        made.id = "949";
        made.card.identity.kind = Kind::movie;
        made.card.identity.title = "Heat";
        made.card.identity.years.from = 1995;

        return talcite::ready(std::vector<Candidate>{made});
    }

    // The details of the film asked for: the story and the poster's address it has now, its TMDB
    // id, and for Heat its IMDb id.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue) override {
        details.fetch_add(1);

        const Now said = told();

        return talcite::run(talcite::io(), [one, said]() mutable -> Candidate {
            std::map<std::string, std::string> ids{{"tmdb", one.id}};

            if (one.id == "949") ids["imdb"] = "tt0113277";

            one.card.description.set(Trait::plot, Value{said.story});
            one.card.description.set(Trait::ids, Value{std::move(ids)});
            one.poster = said.poster;

            return one;
        });
    }

    // What the source has now: the story of every film and the poster's address.
    struct Now {
        std::string story = "Złodziej i policjant.";
        std::string poster = "https://image.tmdb.org/t/p/original/heat.jpg";
    };

    // Changes what the source has now.
    void now(Now given) {
        const std::lock_guard<std::mutex> held{guard_};

        now_ = std::move(given);
    }

    // What the source has now.
    [[nodiscard]] Now told() const {
        const std::lock_guard<std::mutex> held{guard_};

        return now_;
    }

    // Records the poster's address asked for and gives `picture`.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate one) override {
        {
            const std::lock_guard<std::mutex> held{guard_};

            asked.push_back(one.poster);
        }

        return talcite::run(talcite::io(), []() -> talcite::Bytes { return picture(); });
    }

    // The poster addresses asked for so far.
    [[nodiscard]] std::vector<std::string> posters() const {
        const std::lock_guard<std::mutex> held{guard_};

        return asked;
    }

    std::atomic<int> details{0};
    std::atomic<int> sought{0};

private:
    mutable std::mutex guard_;
    std::vector<std::string> asked;
    Now now_;
};

// A search over the one source, in Polish with English as the fallback.
Search searched(const std::shared_ptr<Source>& one) {
    Search made;

    made.sources.push_back(talcite::Seam<Source>{one});
    made.tongue = Tongue{"pl-PL", "en-US"};

    return made;
}

// A film approved by the ledger, following TMDB's film `id`: an approval written as the plan window
// writes one, by the print of its video.
void approved_as(const stdfs::path& root, const stdfs::path& video, const std::string& from, const std::string& title, int year,
                 const std::string& id) {
    Approval made;

    made.source = "tmdb";
    made.id = id;
    made.card.identity.kind = Kind::movie;
    made.card.identity.title = title;
    made.card.identity.years.from = year;

    const std::optional<std::string> print = printed(video);

    OUGHT(print.has_value());

    if (!print) return;

    Plan plan;

    plan.library = film(root);

    Placement one;

    one.from = pathed(from);
    one.to = pathed(from);
    one.standing = Standing::certain;
    one.steps.push_back(Approved{*print, pathed(from), std::nullopt, made});

    plan.placements.push_back(std::move(one));

    (void)carried(History{root, twa::codecs::json()}, std::move(plan)).get();
}

// The check box under `under` whose text starts with `text`, or null.
talcite::ui::Tick* ticked_as(talcite::ui::Node& under, const std::string& text) {
    if (auto* mine = dynamic_cast<talcite::ui::Tick*>(&under); mine != nullptr && mine->text().starts_with(text)) return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Tick* found = ticked_as(*under.children()[at], text); found != nullptr) return found;

    return nullptr;
}

// The choice of the breadth of the list in a window, or null.
talcite::ui::Choice* chosen_in(talcite::ui::Node& under) {
    if (auto* mine = dynamic_cast<talcite::ui::Choice*>(&under); mine != nullptr) return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Choice* found = chosen_in(*under.children()[at]); found != nullptr) return found;

    return nullptr;
}

// The plan window on top of the panels, or null.
twa::ui::ReviewDialog* planning(twa::ui::Panels& one) { return dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()); }

// The NFO's description read anew.
Description read_nfo(const stdfs::path& where) {
    Nfo one{coded()};

    one.bytes(talcite::bytes(inside(where)));

    return one.description();
}

}

// --- What the items in order lack ----------------------------------------------------------------

// An approved film in its place whose NFO holds no story and which has no poster is to fill in,
// with its NFO under its own name and the poster's place in its folder. A film with a story and a
// poster lacks nothing; a poster under the video's name with "-poster" counts as well; an item not
// approved lacks nothing, since it waits for approval anyway.
TRIAL("Fill in: an approved film in its place without a story or a poster is to fill in, and only that") {
    const stdfs::path root = nooked("twa-uzupelnij-braki");

    put(root, "Heat (1995)/Heat (1995).mkv", "heat");
    put(root, "Heat (1995)/Heat (1995).nfo", nfo("Heat", 1995, "949"));
    put(root, "Alien (1979)/Alien (1979).mkv", "alien");
    put(root, "Alien (1979)/Alien (1979).nfo", nfo("Alien", 1979, "348", "Kosmiczny statek."));
    put(root, "Alien (1979)/poster.jpg");
    put(root, "Ronin (1998)/Ronin (1998).mkv", "ronin");
    put(root, "Ronin (1998)/Ronin (1998).nfo", nfo("Ronin", 1998, "8195", "Walizka."));
    put(root, "Ronin (1998)/Ronin (1998)-poster.png");
    put(root, "Lalka (1968)/Lalka (1968).mkv", "lalka");

    const Plan made = looked(film(root));

    const Placement& heat = at(made, "Heat (1995)");

    SAME(heat.standing, Standing::tidy);
    OUGHT(heat.lacking.has_value());

    if (heat.lacking) {
        OUGHT(heat.lacking->nfos == std::vector<Fill>{Fill{Wrote{pathed("Heat (1995)/Heat (1995).nfo"), false}}});
        OUGHT(heat.lacking->posters == std::vector<Poster>{Poster{pathed("Heat (1995)/poster")}});
    }

    OUGHT(!at(made, "Alien (1979)").lacking.has_value());
    OUGHT(!at(made, "Ronin (1998)").lacking.has_value());
    OUGHT(!at(made, "Lalka (1968)").lacking.has_value());
}

// What only a source gives is offered only when it can come: without posters wanted only the story,
// without any source to ask nothing of the two, and a library without NFO files only the poster.
TRIAL("Fill in: only what can come is offered") {
    const stdfs::path root = nooked("twa-uzupelnij-co");

    put(root, "Heat (1995)/Heat (1995).mkv", "heat");
    put(root, "Heat (1995)/Heat (1995).nfo", nfo("Heat", 1995, "949"));

    const std::optional<Lacking> unpictured = at(looked(film(root), wanted(false)), "Heat (1995)").lacking;

    OUGHT(unpictured.has_value() && unpictured->nfos.size() == 1 && unpictured->posters.empty());
    OUGHT(!at(looked(film(root), wanted(true, false)), "Heat (1995)").lacking.has_value());

    const std::optional<Lacking> plain = at(looked(film(root, false)), "Heat (1995)").lacking;

    OUGHT(plain.has_value() && plain->nfos.empty() && plain->posters.size() == 1);
}

// What a source said lately stays fresh for the library's period: a film it was asked about ten
// days ago is not offered again within thirty days, but is within five; a period of zero never goes
// stale by itself. A film approved by the ledger whose NFO is missing altogether is offered all the
// same, as a new NFO, since it is written from what the approval knows.
TRIAL("Fill in: what a source said lately is not offered again until the library's period passes") {
    const stdfs::path root = nooked("twa-uzupelnij-swiezo");
    const twa::codecs::Json json = twa::codecs::json();

    put(root, "Heat (1995)/Heat (1995).mkv", "heat");
    put(root, "Heat (1995)/Heat (1995).nfo", nfo("Heat", 1995, "949"));

    const stdfs::path gattaca = put(root, "Gattaca (1997)/Gattaca (1997).mkv", "gattaca");

    put(root, "Gattaca (1997)/poster.jpg");

    approved_as(root, gattaca, "Gattaca (1997)", "Gattaca", 1997, "782");

    Sourcing memory;

    const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());

    memory.checked({"tmdb:949"}, now - std::chrono::days{10});
    memory.checked({"tmdb:782"}, now - std::chrono::days{10});
    memory.kept(root, json).get();

    OUGHT(!at(looked(film(root)), "Heat (1995)").lacking.has_value());
    OUGHT(at(looked(film(root), wanted(true, true, std::chrono::days{5})), "Heat (1995)").lacking.has_value());
    OUGHT(!at(looked(film(root), wanted(true, true, std::chrono::days{0})), "Heat (1995)").lacking.has_value());

    const Plan made = looked(film(root));
    const Placement& missing = at(made, "Gattaca (1997)");

    SAME(missing.standing, Standing::tidy);
    OUGHT(missing.lacking.has_value() && missing.lacking->nfos == std::vector<Fill>{Fill{Wrote{pathed("Gattaca (1997)/Gattaca (1997).nfo"), true}}});
    OUGHT(missing.lacking.has_value() && missing.lacking->posters.empty());
}

// The memory of the sources knows a work by any of its ids: a record learnt by TMDB's id and one by
// IMDb's become one when the details carry both, with the later moment; it is kept and read back,
// and a broken file is an empty memory. Fresh is what was asked within the period, and anything
// asked when the period is zero.
TRIAL("Sources' memory: a work by any of its ids, kept and read back") {
    const stdfs::path root = nooked("twa-pamiec-zrodel");
    const twa::codecs::Json json = twa::codecs::json();

    const auto early = std::chrono::sys_seconds{std::chrono::seconds{1'700'000'000}};
    const auto late = early + std::chrono::days{3};

    Sourcing memory;

    memory.checked({"tmdb:949"}, early);
    memory.checked({"imdb:tt0113277"}, early);
    memory.checked({"tmdb:949", "imdb:tt0113277"}, late);

    memory.kept(root, json).get();

    const Sourcing read = Sourcing::recalled(root, json);
    const Sourced* found = read.find({"imdb:tt0113277"});

    OUGHT(found != nullptr);

    if (found != nullptr) {
        OUGHT(found->checked == std::optional{late});
        SAME(found->ids.size(), std::size_t{2});
    }

    OUGHT(read.find({"tmdb:348"}) == nullptr);

    OUGHT(fresh(found, std::chrono::days{30}, late + std::chrono::days{29}));
    OUGHT(!fresh(found, std::chrono::days{30}, late + std::chrono::days{31}));
    OUGHT(fresh(found, std::chrono::days{0}, late + std::chrono::days{3000}));
    OUGHT(!fresh(nullptr, std::chrono::days{0}, late));

    put(root, ".twa/sourced.json", "{zepsute");

    OUGHT(Sourcing::recalled(root, json).empty());
}

// --- The plan window -----------------------------------------------------------------------------

// An item to fill in stands in its own section, ticked: carried out it gets the NFO step and the
// poster, and with nobody to ask no poster; unticked it is left out, still approved, without its
// approval taken back.
TRIAL("Fill in: the plan window keeps the item apart, ticked, and carries out what it lacks") {
    const stdfs::path root = nooked("twa-uzupelnij-okno");

    put(root, "Heat (1995)/Heat (1995).mkv", "heat");
    put(root, "Heat (1995)/Heat (1995).nfo", nfo("Heat", 1995, "949"));
    put(root, "Alien (1979)/Alien (1979).mkv", "alien");
    put(root, "Alien (1979)/Alien (1979).nfo", nfo("Alien", 1979, "348", "Kosmiczny statek."));
    put(root, "Alien (1979)/poster.jpg");

    twa::ui::Review review{looked(film(root))};

    const std::size_t heat = *review.item_of(pathed("Heat (1995)"));
    const std::size_t alien = *review.item_of(pathed("Alien (1979)"));

    SAME(review.section(heat), twa::ui::Section::fill);
    SAME(review.section(alien), twa::ui::Section::tidy);
    OUGHT(review.ticked(heat));
    SAME(review.ticked_many(), std::size_t{1});

    const auto source = std::make_shared<Told>();
    const Plan carried = review.chosen(true, searched(source));

    SAME(carried.placements.size(), std::size_t{1});

    if (carried.placements.size() == 1) {
        const Placement& one = carried.placements.front();

        SAME(one.from, pathed("Heat (1995)"));
        SAME(one.standing, Standing::certain);
        OUGHT(one.steps == std::vector<Step>{Wrote{pathed("Heat (1995)/Heat (1995).nfo"), false}});
        OUGHT(one.pictured);
    }

    OUGHT(!review.chosen(true, Search{}).placements.front().pictured);
    OUGHT(!review.chosen(false, searched(source)).placements.front().pictured);

    OUGHT(review.tick(heat) == twa::ui::Refusal::none);
    OUGHT(!review.ticked(heat));
    OUGHT(review.chosen(true, searched(source)).placements.empty());
}

// --- Before and during the execution -------------------------------------------------------------

// The candidate of a work known by its ids: a source whose own id the ids carry stands for it at
// once, without a question; with only an IMDb id the sources are asked by it; nothing when nobody
// knows the work.
TRIAL("Fill in: the candidate of a work comes from its ids, without a search") {
    const auto source = std::make_shared<Told>();

    Identity heat;

    heat.kind = Kind::movie;
    heat.title = "Heat";
    heat.years.from = 1995;

    const std::optional<Candidate> own = identified(searched(source), heat, {{"tmdb", "949"}, {"imdb", "tt0113277"}}).get();

    OUGHT(own.has_value() && own->source == "tmdb" && own->id == "949" && own->card.identity.title == "Heat");

    const std::optional<Candidate> found = identified(searched(source), heat, {{"imdb", "tt0113277"}}).get();

    OUGHT(found.has_value() && found->id == "949");
    OUGHT(!identified(searched(source), heat, {{"imdb", "tt0000001"}}).get().has_value());
    OUGHT(!identified(searched(source), heat, {}).get().has_value());
    SAME(source->sought.load(), 0);
}

// Carried out, an item to fill in known only by the ids of its NFO gets its candidate from them,
// the details with a story and the poster's address as the source has it now, and the poster at
// its place in the folder; the NFO keeps its title and gains the story, and the memory of the
// sources knows the work was asked. The next tidy-up finds nothing to fill in.
TRIAL("Fill in: carried out, the NFO gets its story and the film its poster, and the next tidy-up offers nothing") {
    const stdfs::path root = nooked("twa-uzupelnij-wykonanie");
    const twa::codecs::Json json = twa::codecs::json();

    put(root, "Heat (1995)/Heat (1995).mkv", "heat");
    put(root, "Heat (1995)/Heat (1995).nfo", nfo("Heat", 1995, "949"));

    const auto source = std::make_shared<Told>();
    const twa::ui::Review review{looked(film(root))};

    const Plan ready = readied(review.chosen(true, searched(source)), searched(source), images()).get();

    SAME(ready.placements.size(), std::size_t{1});

    if (ready.placements.size() != 1) return;

    const Placement& one = ready.placements.front();

    OUGHT(one.chosen.has_value() && one.candidates[*one.chosen].candidate.id == "949");
    OUGHT(one.described.has_value());
    OUGHT(std::find(one.sourced.begin(), one.sourced.end(), "tmdb:949") != one.sourced.end());
    OUGHT(std::find(one.sourced.begin(), one.sourced.end(), "imdb:tt0113277") != one.sourced.end());
    SAME(source->posters(), std::vector<std::string>{"https://image.tmdb.org/t/p/original/heat.jpg"});

    const std::optional<Entry> entry = carried(History{root, json}, ready, {}, coded()).get();

    OUGHT(entry.has_value());

    const Description told = read_nfo(root / "Heat (1995)" / "Heat (1995).nfo");

    OUGHT(told.get<std::string>(Trait::plot) != nullptr && *told.get<std::string>(Trait::plot) == "Złodziej i policjant.");
    OUGHT(stdfs::exists(root / "Heat (1995)" / "poster.png"));

    const Sourcing memory = Sourcing::recalled(root, json);
    const Sourced* asked = memory.find({"tmdb:949"});

    OUGHT(asked != nullptr && asked->checked.has_value());

    // What twa wrote from the source is known as the source's: the story it added, and the title
    // that already stood as the source has it; the poster by its bytes and its address.
    OUGHT(told.get<std::string>(Trait::plot) != nullptr && ours(asked, "", Trait::plot, Value{*told.get<std::string>(Trait::plot)}));
    OUGHT(!ours(asked, "", Trait::plot, Value{std::string{"Opis kogoś."}}));
    OUGHT(ours(asked, talcite::bytes(inside(root / "Heat (1995)" / "poster.png"))));
    OUGHT(!ours(asked, talcite::bytes(std::string{"inny plakat"})));
    SAME(asked != nullptr && asked->addresses.contains("") ? asked->addresses.at("") : std::string{},
         std::string{"https://image.tmdb.org/t/p/original/heat.jpg"});

    OUGHT(!at(looked(film(root)), "Heat (1995)").lacking.has_value());
}

// What an NFO holds as the source's card has it: a field of the same value, after both went through
// the same writing, is the source's with its digest; one someone changed is not; the ids are never
// among them. A digest tells the kinds of values apart, and a few of the last ones per field stay.
TRIAL("Sources' memory: the fields that stand as the source has them, and the last few digests") {
    Card card;

    card.identity.kind = Kind::movie;
    card.identity.title = "Heat";
    card.identity.years.from = 1995;
    card.description.set(Trait::plot, Value{std::string{"Złodziej i policjant."}});
    card.description.set(Trait::director, Value{std::vector<std::string>{"Michael Mann"}});
    card.description.set(Trait::ids, Value{std::map<std::string, std::string>{{"tmdb", "949"}}});

    const std::string written = "<movie><title>Heat</title><year>1995</year><plot>Złodziej i policjant.</plot>"
                                "<director>Ktoś inny</director><uniqueid type=\"tmdb\">949</uniqueid></movie>";

    const std::map<std::string, std::string> fields = sourced_in(talcite::bytes(written), {card}, Layout::jellyfin, coded());

    OUGHT(fields.contains(std::string{rule(Trait::plot).name}));
    OUGHT(!fields.contains(std::string{rule(Trait::director).name}));
    OUGHT(!fields.contains(std::string{rule(Trait::ids).name}));
    OUGHT(sourced_in(talcite::bytes(std::string{"nie xml"}), {card}, Layout::jellyfin, coded()).empty());

    OUGHT(digest_of(Value{std::string{"a"}}) != digest_of(Value{std::vector<std::string>{"a"}}));
    OUGHT(digest_of(Value{std::vector<std::string>{"a", "b"}}) != digest_of(Value{std::vector<std::string>{"ab"}}));
    SAME(digest_of(Value{std::string{"a"}}), digest_of(Value{std::string{"a"}}));

    Sourcing memory;

    for (int at = 0; at < 6; ++at) {
        Learnt one;

        one.fields[std::string{rule(Trait::plot).name}] = digest_of(Value{"opis " + std::to_string(at)});

        memory.learnt({"tmdb:949"}, one);
    }

    const Sourced* found = memory.find({"tmdb:949"});

    OUGHT(found != nullptr && found->written.at(std::string{rule(Trait::plot).name}).size() == digests_kept);
    OUGHT(ours(found, "", Trait::plot, Value{std::string{"opis 5"}}));
    OUGHT(ours(found, "", Trait::plot, Value{std::string{"opis 2"}}));
    OUGHT(!ours(found, "", Trait::plot, Value{std::string{"opis 1"}}));
}

// --- Changes in the sources ----------------------------------------------------------------------

// What the details change in an NFO: a field it lacks is added, a new kind of id as well; a field
// that differs is replaced only when it stands as twa wrote it from the source, and someone's value
// stays; the same values change nothing.
TRIAL("Changes in the sources: a field is added, and replaced only when twa wrote it") {
    Card card;

    card.identity.kind = Kind::movie;
    card.identity.title = "Heat";
    card.identity.years.from = 1995;
    card.description.set(Trait::plot, Value{std::string{"Nowy opis."}});
    card.description.set(Trait::ids, Value{std::map<std::string, std::string>{{"tmdb", "949"}}});

    const std::string old = "<movie><title>Heat</title><year>1995</year><plot>Stary opis.</plot><uniqueid type=\"tmdb\">949</uniqueid></movie>";

    Sourcing memory;

    Learnt was;

    was.fields[std::string{rule(Trait::plot).name}] = digest_of(Value{std::string{"Stary opis."}});

    memory.learnt({"tmdb:949"}, was);

    const Changed ours_changed = changed_in(talcite::bytes(old), {card}, memory.find({"tmdb:949"}), Layout::jellyfin, coded());

    OUGHT(!ours_changed.adds);
    OUGHT(ours_changed.replaced == (std::map<std::string, std::vector<Trait>>{{"", {Trait::plot}}}));

    const Changed someones = changed_in(talcite::bytes(old), {card}, nullptr, Layout::jellyfin, coded());

    OUGHT(!someones.adds && someones.replaced.empty());

    const std::string bare = "<movie><title>Heat</title><year>1995</year><uniqueid type=\"tmdb\">949</uniqueid></movie>";

    const Changed added = changed_in(talcite::bytes(bare), {card}, nullptr, Layout::jellyfin, coded());

    OUGHT(added.adds && added.replaced.empty());

    card.description.set(Trait::ids, Value{std::map<std::string, std::string>{{"tmdb", "949"}, {"imdb", "tt0113277"}}});

    OUGHT(changed_in(talcite::bytes(old), {card}, nullptr, Layout::jellyfin, coded()).adds);

    card.description.set(Trait::plot, Value{std::string{"Stary opis."}});
    card.description.set(Trait::ids, Value{std::map<std::string, std::string>{{"tmdb", "949"}}});

    const Changed same_values = changed_in(talcite::bytes(old), {card}, memory.find({"tmdb:949"}), Layout::jellyfin, coded());

    OUGHT(!same_values.adds && same_values.replaced.empty());
}

// By itself tidying up asks only about the films whose memory went stale, those never asked first,
// then the longest unasked, at most a few. A film with nothing to change is remembered as asked
// now; one with something to change stays as it was until the change is carried out, so it is asked
// about again first. On request it asks about every film in order and the plan says it was checked;
// a period of zero asks only on request. Heat's details bring its IMDb id, a new kind of id, so it
// stands to fill in; the others' details say what their NFO files say, apart from the story, which
// is someone's.
TRIAL("Changes in the sources: by itself only what went stale, a few at a time; on request everything") {
    const stdfs::path root = nooked("twa-zmiany-wybor");
    const twa::codecs::Json json = twa::codecs::json();

    put(root, "Heat (1995)/Heat (1995).mkv", "heat");
    put(root, "Heat (1995)/Heat (1995).nfo", nfo("Heat", 1995, "949", "Kto inny."));
    put(root, "Alien (1979)/Alien (1979).mkv", "alien");
    put(root, "Alien (1979)/Alien (1979).nfo", nfo("Alien", 1979, "348", "Kosmiczny statek."));
    put(root, "Ronin (1998)/Ronin (1998).mkv", "ronin");
    put(root, "Ronin (1998)/Ronin (1998).nfo", nfo("Ronin", 1998, "8195", "Walizka."));
    put(root, "Lalka (1968)/Lalka (1968).mkv", "lalka");
    put(root, "Lalka (1968)/Lalka (1968).nfo", nfo("Lalka", 1968, "50701", "Wokulski."));

    const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());

    Sourcing memory;

    memory.checked({"tmdb:949"}, now - std::chrono::days{40});
    memory.checked({"tmdb:348"}, now - std::chrono::days{35});
    memory.checked({"tmdb:8195"}, now - std::chrono::days{5});
    memory.kept(root, json).get();

    const auto source = std::make_shared<Told>();

    const Plan base = looked(film(root), wanted(false));

    OUGHT(std::none_of(base.placements.begin(), base.placements.end(), [](const Placement& one) { return one.lacking.has_value(); }));

    const Plan stale = rechecked(base, searched(source), Rechecks{false, false, std::chrono::days{30}, 2}, json).get();

    SAME(source->details.load(), 2);
    OUGHT(!stale.checked);
    OUGHT(at(stale, "Heat (1995)").lacking.has_value());
    OUGHT(!at(stale, "Lalka (1968)").lacking.has_value());
    OUGHT(!at(stale, "Alien (1979)").lacking.has_value());

    if (const std::optional<Lacking>& heat = at(stale, "Heat (1995)").lacking) {
        OUGHT(heat->nfos == std::vector<Fill>{Fill{Wrote{pathed("Heat (1995)/Heat (1995).nfo"), false}}});
        OUGHT(heat->posters.empty());
    }

    const Sourcing after = Sourcing::recalled(root, json);

    OUGHT(fresh(after.find({"tmdb:50701"}), std::chrono::days{30}, now));
    OUGHT(!fresh(after.find({"tmdb:949"}), std::chrono::days{30}, now));
    OUGHT(!fresh(after.find({"tmdb:348"}), std::chrono::days{30}, now));

    const std::vector<std::string>& sourced = at(stale, "Heat (1995)").sourced;

    OUGHT(std::find(sourced.begin(), sourced.end(), "imdb:tt0113277") != sourced.end());

    // The next tidy-up asks about Heat again, the longest unasked, and about Alien.
    const Plan next = rechecked(base, searched(source), Rechecks{false, false, std::chrono::days{30}, 2}, json).get();

    SAME(source->details.load(), 4);
    OUGHT(at(next, "Heat (1995)").lacking.has_value());

    (void)rechecked(base, searched(source), Rechecks{false, false, std::chrono::days{0}, 2}, json).get();

    SAME(source->details.load(), 4);

    const Plan all = rechecked(base, searched(source), Rechecks{true, false, std::chrono::days{0}, 2}, json).get();

    SAME(source->details.load(), 8);
    OUGHT(all.checked == std::optional{stdfs::path{}});

    const Plan unsourced = rechecked(base, Search{}, Rechecks{true, false, std::chrono::days{30}, 2}, json).get();

    OUGHT(unsourced.checked == std::optional{stdfs::path{}});
    SAME(source->details.load(), 8);

    // On request for one folder only its films are asked about, and the plan says that folder was
    // checked; a request for the whole library afterwards covers it, and one for a folder after the
    // whole library leaves the whole library checked.
    Rechecks alien{true, false, std::chrono::days{0}, 2};

    alien.within = "Alien (1979)";

    const Plan one = rechecked(base, searched(source), alien, json).get();

    SAME(source->details.load(), 9);
    OUGHT(one.checked == std::optional{stdfs::path{"Alien (1979)"}});

    const Plan wider = rechecked(one, searched(source), Rechecks{true, false, std::chrono::days{0}, 2}, json).get();

    SAME(source->details.load(), 13);
    OUGHT(wider.checked == std::optional{stdfs::path{}});

    const Plan still = rechecked(wider, searched(source), alien, json).get();

    SAME(source->details.load(), 14);
    OUGHT(still.checked == std::optional{stdfs::path{}});

    // A folder after another one it does not hold is the one checked now.
    Rechecks heat = alien;

    heat.within = "Heat (1995)";

    const Plan other = rechecked(one, searched(source), heat, json).get();

    OUGHT(other.checked == std::optional{stdfs::path{"Heat (1995)"}});
}

// A story and a poster twa once wrote from the source are replaced by what the source has now: the
// NFO gets the new story, the old poster goes to the library's trash and the new one takes its
// place, and the memory knows the new poster's address. Someone's story and someone's poster stay,
// even when the source has others. Undone, the old story and the old poster come back.
TRIAL("Changes in the sources: what twa wrote is replaced, someone's stays, and undo brings it back") {
    const stdfs::path root = nooked("twa-zmiany-wykonanie");
    const twa::codecs::Json json = twa::codecs::json();

    put(root, "Heat (1995)/Heat (1995).mkv", "heat");
    put(root, "Heat (1995)/Heat (1995).nfo", nfo("Heat", 1995, "949", "Stary opis."));
    put(root, "Heat (1995)/poster.jpg", "stary plakat");
    put(root, "Alien (1979)/Alien (1979).mkv", "alien");
    put(root, "Alien (1979)/Alien (1979).nfo", nfo("Alien", 1979, "348", "Kosmiczny statek."));
    put(root, "Alien (1979)/poster.jpg", "plakat kogoś");

    Sourcing memory;

    Learnt heat;

    heat.fields[std::string{rule(Trait::plot).name}] = digest_of(Value{std::string{"Stary opis."}});
    heat.posters = {digest_of(talcite::bytes(std::string{"stary plakat"}))};
    heat.addresses[""] = "https://image.tmdb.org/t/p/original/old.jpg";

    memory.learnt({"tmdb:949", "imdb:tt0113277"}, heat);

    // Alien's story and poster were once twa's, but someone has changed both since.
    Learnt alien;

    alien.fields[std::string{rule(Trait::plot).name}] = digest_of(Value{std::string{"Opis twa."}});
    alien.posters = {digest_of(talcite::bytes(std::string{"plakat twa"}))};
    alien.addresses[""] = "https://image.tmdb.org/t/p/original/old.jpg";

    memory.learnt({"tmdb:348"}, alien);
    memory.kept(root, json).get();

    const auto source = std::make_shared<Told>();
    const Plan plan = rechecked(looked(film(root)), searched(source), Rechecks{true, true, std::chrono::days{30}}, json).get();

    OUGHT(!at(plan, "Alien (1979)").lacking.has_value());

    const std::optional<Lacking>& lacks = at(plan, "Heat (1995)").lacking;

    OUGHT(lacks.has_value());

    if (!lacks) return;

    SAME(lacks->nfos.size(), std::size_t{1});
    OUGHT(!lacks->nfos.empty() && lacks->nfos.front().replaced == (std::map<std::string, std::vector<Trait>>{{"", {Trait::plot}}}));
    OUGHT(lacks->posters == std::vector<Poster>{Poster{pathed("Heat (1995)/poster"), std::nullopt, pathed("Heat (1995)/poster.jpg")}});

    const twa::ui::Review review{plan};

    SAME(review.section(*review.item_of(pathed("Heat (1995)"))), twa::ui::Section::fill);

    const int asked = source->details.load();
    const Plan ready = readied(review.chosen(true, searched(source)), searched(source), images()).get();

    SAME(source->details.load(), asked);

    const History history{root, json};
    const std::optional<Entry> entry = carried(history, ready, {}, coded()).get();

    OUGHT(entry.has_value());

    if (!entry) return;

    const Description told = read_nfo(root / "Heat (1995)" / "Heat (1995).nfo");

    OUGHT(told.get<std::string>(Trait::plot) != nullptr && *told.get<std::string>(Trait::plot) == "Złodziej i policjant.");
    OUGHT(stdfs::exists(root / "Heat (1995)" / "poster.png"));
    OUGHT(!stdfs::exists(root / "Heat (1995)" / "poster.jpg"));
    SAME(inside(root / "Alien (1979)" / "poster.jpg"), std::string{"plakat kogoś"});

    const Sourcing learnt = Sourcing::recalled(root, json);
    const Sourced* known = learnt.find({"tmdb:949"});

    SAME(known != nullptr && known->addresses.contains("") ? known->addresses.at("") : std::string{},
         std::string{"https://image.tmdb.org/t/p/original/heat.jpg"});

    OUGHT(carried(history, reversed(history, *entry).get(), {}, coded()).get().value().missed.empty());

    const Description back = read_nfo(root / "Heat (1995)" / "Heat (1995).nfo");

    OUGHT(back.get<std::string>(Trait::plot) != nullptr && *back.get<std::string>(Trait::plot) == "Stary opis.");
    SAME(inside(root / "Heat (1995)" / "poster.jpg"), std::string{"stary plakat"});
    OUGHT(!stdfs::exists(root / "Heat (1995)" / "poster.png"));
}

// The check of the sources in a folder: tidying up the folder of a film in order and asking for the
// check asks only about that film, and the plan says that folder was checked, its window narrowed
// to it as before, the check ticked. Widened, the check is to be done again, now for the whole
// library: every film is asked about, and the window over the new plan stays wide.
TRIAL("Changes in the sources: in a folder the check covers what the list shows, and the window keeps its breadth") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path root = nooked("twa-zmiany-katalog");
    const twa::codecs::Json json = twa::codecs::json();

    put(root, "Heat (1995)/Heat (1995).mkv", "heat");
    put(root, "Heat (1995)/Heat (1995).nfo", nfo("Heat", 1995, "949", "Stary opis."));
    put(root, "Heat (1995)/poster.jpg", "plakat");
    put(root, "Alien (1979)/Alien (1979).mkv", "alien");
    put(root, "Alien (1979)/Alien (1979).nfo", nfo("Alien", 1979, "348", "Kosmiczny statek."));
    put(root, "Alien (1979)/poster.jpg", "plakat");

    founded(film(root), json).get();

    Sourcing memory;

    const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());

    memory.checked({"tmdb:949"}, now);
    memory.checked({"tmdb:348"}, now);
    memory.kept(root, json).get();

    const auto source = std::make_shared<Told>();

    twa::ui::Panels one{settings, coded(), {talcite::Seam<Source>{source}}};

    one.visit(one.left(), root / "Heat (1995)");

    OUGHT(awaited(loop, [&one, &root] { return one.left()->where() == root / "Heat (1995)" && !one.left()->entries().empty(); }));
    OUGHT(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    OUGHT(awaited(loop, [&one] { return planning(one) != nullptr; }));

    const std::string name = "Tidy up: twa-zmiany-katalog";
    const std::string folder = name + std::string(1, static_cast<char>(stdfs::path::preferred_separator)) + "Heat (1995)";

    // The window goes away once it is closed, and the new one may well take its address.
    const auto checked_anew = [&loop, &one](twa::ui::ReviewDialog& window) {
        talcite::ui::Tick* check = ticked_as(window, "Check the sources for changes");

        OUGHT(check != nullptr && !check->ticked() && check->enabled());

        if (check == nullptr) return false;

        const std::weak_ptr<talcite::ui::Node> gone = window.shared_from_this();

        {
            const auto kept = window.shared_from_this();

            check->pick();
        }

        return awaited(loop, [&one, &gone] { return gone.expired() && planning(one) != nullptr; });
    };

    twa::ui::ReviewDialog* first = planning(one);

    if (first == nullptr) return;

    SAME(source->details.load(), 0);
    OUGHT(anywhere(one.render({{0, 0}, {140, 30}}), folder));
    OUGHT(checked_anew(*first));

    twa::ui::ReviewDialog* again = planning(one);

    if (again == nullptr) return;

    SAME(source->details.load(), 1);
    OUGHT(again->plan().checked == std::optional{stdfs::path{"Heat (1995)"}});
    OUGHT(again->plan().scope == stdfs::path{"Heat (1995)"});
    OUGHT(anywhere(one.render({{0, 0}, {140, 30}}), folder));

    const talcite::ui::Tick* done = ticked_as(*again, "Check the sources for changes");

    OUGHT(done != nullptr && done->ticked() && !done->enabled());

    // Widened: the folder's check does not cover the library, so it is to be done again.
    talcite::ui::Choice* breadth = chosen_in(*again);

    OUGHT(breadth != nullptr);

    if (breadth == nullptr) return;

    breadth->focus();

    OUGHT(pressed(one, talcite::ui::Code::down));

    OUGHT(anywhere(one.render({{0, 0}, {140, 30}}), name + " "));
    OUGHT(!anywhere(one.render({{0, 0}, {140, 30}}), folder));
    OUGHT(checked_anew(*again));

    twa::ui::ReviewDialog* third = planning(one);

    if (third == nullptr) return;

    SAME(source->details.load(), 3);
    OUGHT(third->plan().checked == std::optional{stdfs::path{}});
    OUGHT(!anywhere(one.render({{0, 0}, {140, 30}}), folder));

    const talcite::ui::Tick* whole = ticked_as(*third, "Check the sources for changes");

    OUGHT(whole != nullptr && whole->ticked() && !whole->enabled());

    one.modals()->close();
}

// The whole way in the panels: tidying up a library whose film was asked about lately asks nothing
// and shows the check of the sources unticked; ticked, the window closes and comes again over the
// plan drawn anew, where the source was asked about the film and the story twa wrote stands to be
// updated, with the check ticked and no longer to be ticked.
TRIAL("Changes in the sources: in the panels the check comes again with what changed") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path root = nooked("twa-zmiany-panele");
    const twa::codecs::Json json = twa::codecs::json();

    put(root, "Heat (1995)/Heat (1995).mkv", "heat");
    put(root, "Heat (1995)/Heat (1995).nfo", nfo("Heat", 1995, "949", "Stary opis."));
    put(root, "Heat (1995)/poster.jpg", "plakat");

    founded(film(root), json).get();

    Sourcing memory;

    Learnt heat;

    heat.fields[std::string{rule(Trait::plot).name}] = digest_of(Value{std::string{"Stary opis."}});

    memory.learnt({"tmdb:949"}, heat);
    memory.checked({"tmdb:949"}, std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));
    memory.kept(root, json).get();

    const auto source = std::make_shared<Told>();

    twa::ui::Panels one{settings, coded(), {talcite::Seam<Source>{source}}};

    one.visit(one.left(), root);

    OUGHT(awaited(loop, [&one, &root] { return one.left()->where() == root && !one.left()->entries().empty() && !one.left()->shelving(); }));
    OUGHT(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    OUGHT(awaited(loop, [&one] { return planning(one) != nullptr; }));

    twa::ui::ReviewDialog* first = planning(one);

    if (first == nullptr) return;

    SAME(source->details.load(), 0);

    talcite::ui::Tick* check = ticked_as(*first, "Check the sources for changes");

    OUGHT(check != nullptr && !check->ticked() && check->enabled());

    if (check == nullptr) return;

    // The window goes away once it is closed, and the new one may well take its address.
    const std::weak_ptr<talcite::ui::Node> gone = first->shared_from_this();

    {
        const auto kept = first->shared_from_this();

        check->pick();
    }

    OUGHT(awaited(loop, [&one, &gone] { return gone.expired() && planning(one) != nullptr; }));

    twa::ui::ReviewDialog* again = planning(one);

    if (again == nullptr) return;

    SAME(source->details.load(), 1);
    OUGHT(again->plan().checked == std::optional{stdfs::path{}});
    OUGHT(anywhere(one.render({{0, 0}, {140, 30}}), "Heat (1995) · approved · NFO gets updated"));
    OUGHT(anywhere(one.render({{0, 0}, {140, 30}}), "NFO gets updated: Heat (1995).nfo (Plot)"));

    const talcite::ui::Tick* checked = ticked_as(*again, "Check the sources for changes");

    OUGHT(checked != nullptr && checked->ticked() && !checked->enabled());

    one.modals()->close();
    settled(loop);
}
