#include "twa/plandialog.hpp"

#include <cstddef>
#include <exception>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/modals.hpp"
#include "talcite/promise.hpp"
#include "talcite/root.hpp"
#include "twa/lang.hpp"
#include "twa/match.hpp"
#include "twa/plan.hpp"
#include "twa/source.hpp"

#include "proving.hpp"
#include "stage.hpp"

// How sure the plan is of what an item is, in five words instead of a percentage: the rules that
// pick the word for an item and for a candidate, and the plan window in every language with those
// words, its headings, its key line and its button whole at 80 columns.

using namespace twa::shelf;

using twa::filled;

namespace {

namespace stdfs = std::filesystem;

// A film recognized as the given title and year, with the given certainty and evidence.
Recognition known(std::string title, std::optional<int> year, Certainty certainty, std::vector<Evidence> evidence = {Evidence::name}) {
    Recognition made;

    made.identity.kind = Kind::movie;
    made.identity.title = std::move(title);
    made.identity.years.from = year;
    made.certainty = certainty;
    made.evidence = std::move(evidence);

    return made;
}

// A candidate film with a title and a year from the given source.
Candidate film(std::string title, int year, std::string id) {
    Candidate made;

    made.source = "tmdb";
    made.id = std::move(id);
    made.card.identity.kind = Kind::movie;
    made.card.identity.title = std::move(title);
    made.card.identity.years.from = year;

    return made;
}

// A candidate ranked with the given score over the whole evidence.
Ranked scored(double score, int year = 2000) { return Ranked{film("Film", year, std::to_string(year)), score, 1.0}; }

// The labels of every button in the subtree, in tree order.
std::vector<std::string> labels(talcite::ui::Node& under) {
    std::vector<std::string> made;

    if (const auto* one = dynamic_cast<talcite::ui::Button*>(&under)) made.push_back(one->text());

    for (std::size_t at = 0; at < under.children().many(); ++at)
        for (std::string& each : labels(*under.children()[at])) made.push_back(std::move(each));

    return made;
}

// A source that knows nothing: enough for a window that may search.
class Silent : public Source {
public:
    // The source's name in the window.
    [[nodiscard]] std::string_view name() const override { return "TMDB"; }

    // The source's id in the plan.
    [[nodiscard]] std::string_view id() const override { return "tmdb"; }

    // Films only.
    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::movie; }

    // No candidates for anything.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        return talcite::ready(std::vector<Candidate>{});
    }

    // The card as it came.
    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        return talcite::run(talcite::io(), [one]() -> Card { return one.card; });
    }

    // No posters.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::failed<talcite::Bytes>(std::make_exception_ptr(std::runtime_error{"none"}));
    }
};

}

// The word for an item: a person's choice or the item's own database ids leave no doubt, the
// program's choice is high, the name on disk speaks without a choice, and the sources can raise it
// when several candidates fit about equally. A copy has none, and an item known by nothing is
// minimal.
TRIAL("Confidence: an item's word comes from its strongest evidence") {
    Placement bare;

    ought(confidence(bare) == std::optional<Confidence>{Confidence::minimal});

    Placement copy;

    copy.twin = stdfs::path{"Heat (1995)/Heat (1995).mkv"};

    ought(!confidence(copy).has_value());

    Placement named;

    named.recognition = known("Alien", 1979, Certainty::high);

    ought(confidence(named) == std::optional<Confidence>{Confidence::high});

    named.recognition->certainty = Certainty::fair;

    ought(confidence(named) == std::optional<Confidence>{Confidence::medium});

    named.recognition->certainty = Certainty::low;

    ought(confidence(named) == std::optional<Confidence>{Confidence::low});

    // Database ids in the item's own NFO.
    Placement identified;

    identified.recognition = known("Alien", 1979, Certainty::fair, {Evidence::nfo, Evidence::ids});

    ought(confidence(identified) == std::optional<Confidence>{Confidence::full});

    // The program's choice, then the person's.
    Placement matched;

    matched.recognition = known("Solaris", std::nullopt, Certainty::low);
    matched.candidates = {scored(0.95, 1972), scored(0.5, 2002)};
    matched.chosen = 0;

    ought(confidence(matched) == std::optional<Confidence>{Confidence::high});

    matched.confirmed = true;

    ought(confidence(matched) == std::optional<Confidence>{Confidence::full});

    // Two that fit about equally raise a bare title to medium; a feeble best leaves it low; a
    // rejection of all of them leaves the name alone.
    Placement open;

    open.recognition = known("Solaris", std::nullopt, Certainty::low);
    open.candidates = {scored(0.93, 2002), scored(0.9, 1972)};

    ought(confidence(open) == std::optional<Confidence>{Confidence::medium});

    open.candidates = {scored(0.5, 2002)};

    ought(confidence(open) == std::optional<Confidence>{Confidence::low});

    open.candidates = {scored(0.1, 2002)};

    ought(confidence(open) == std::optional<Confidence>{Confidence::low});

    open.candidates = {scored(0.93, 2002), scored(0.9, 1972)};
    open.confirmed = true;

    ought(confidence(open) == std::optional<Confidence>{Confidence::low});

    // A candidate's index outside its list is no choice.
    Placement beyond;

    beyond.recognition = known("Alien", 1979, Certainty::high);
    beyond.candidates = {scored(0.95)};
    beyond.chosen = 3;
    beyond.confirmed = true;

    ought(confidence(beyond) == std::optional<Confidence>{Confidence::high});
}

// The word for a candidate follows its score: assured is high, likely medium, a faint resemblance
// low, less minimal; never full, which only a person or ids give. The contested candidates are those
// too close to the best for it to decide.
TRIAL("Confidence: a candidate's word follows its score, and the contested ones stand close to the best") {
    ought(confidence(scored(1.0)) == Confidence::high);
    ought(confidence(scored(0.85)) == Confidence::high);
    ought(confidence(scored(0.84)) == Confidence::medium);
    ought(confidence(scored(0.6)) == Confidence::medium);
    ought(confidence(scored(0.59)) == Confidence::low);
    ought(confidence(scored(0.35)) == Confidence::low);
    ought(confidence(scored(0.34)) == Confidence::minimal);

    // A high score on little evidence is not assured.
    ought(confidence(Ranked{film("Film", 2000, "1"), 0.95, 0.5}) == Confidence::medium);

    same(contested({}), std::size_t{0});
    same(contested({scored(0.95)}), std::size_t{1});
    same(contested({scored(0.95), scored(0.8)}), std::size_t{1});
    same(contested({scored(0.95), scored(0.9), scored(0.86), scored(0.5)}), std::size_t{3});
}

// In every language the plan window keeps at 80 columns what it says whole: the group headings,
// the confidence words, the line of keys and the button, also with a search at hand.
TRIAL("Plan: the window fits in 80 columns in every language") {
    talcite::Loop loop;

    std::vector<std::string> tongues;
    std::error_code why;

    for (const auto& file : stdfs::directory_iterator{stdfs::path{__FILE__}.parent_path().parent_path() / "lang", why})
        if (file.path().extension() == ".json") tongues.push_back(talcite::fs::to_string(file.path().stem()));

    ought(tongues.size() >= 14);

    Plan plan;

    plan.library = Library{"/filmy", Layout::jellyfin, Realm::film};

    Placement zodiac;

    zodiac.from = "zodiac.mkv";
    zodiac.to = "Zodiac (2007)";
    zodiac.recognition = known("Zodiac", 2007, Certainty::low);
    zodiac.steps = {Made{"Zodiac (2007)"}, Moved{"zodiac.mkv", "Zodiac (2007)/Zodiac (2007).mkv"}};
    zodiac.standing = Standing::doubtful;
    zodiac.candidates = {Ranked{film("Zodiac", 2007, "1949"), 0.7, 1.0}, Ranked{film("Zodiac", 1996, "2"), 0.4, 1.0}};

    Placement alien;

    alien.from = "Alien (1979).mkv";
    alien.to = "Alien (1979)";
    alien.recognition = known("Alien", 1979, Certainty::high);
    alien.steps = {Made{"Alien (1979)"}, Moved{"Alien (1979).mkv", "Alien (1979)/Alien (1979).mkv"}};
    alien.standing = Standing::certain;

    Placement gladiator;

    gladiator.from = "gladiator.mkv";
    gladiator.to = "Gladiator (2000)";
    gladiator.recognition = known("Gladiator", 2000, Certainty::high);
    gladiator.steps = {Moved{"gladiator.mkv", "Gladiator (2000)/Gladiator (2000).mkv"}};
    gladiator.standing = Standing::clashing;

    Placement stranger;

    stranger.from = "x.mkv";
    stranger.standing = Standing::unknown;

    Placement tidy;

    tidy.from = "Rocky (1976)";
    tidy.to = "Rocky (1976)";
    tidy.standing = Standing::tidy;

    plan.placements = {zodiac, alien, gladiator, stranger, tidy};

    for (const bool searching : {false, true}) {
        Search search;

        if (searching) search.sources.push_back(talcite::Seam<Source>{std::make_shared<Silent>()});

        for (const std::string& code : tongues) {
            std::optional<Bundled> tongue;

            if (code != "en-US") tongue.emplace(code);

            same(outcome(loop, twa::Lang::instance().read(code)), std::string{});

            const twa::Lang& said = twa::Lang::instance();

            talcite::ui::Root top;

            const auto modals = std::make_shared<talcite::ui::Modals>();
            const auto window = std::make_shared<twa::ui::PlanDialog>(plan, search);

            top.children().add(modals);
            (void)top.render({{0, 0}, {80, 24}});
            modals->open(window);

            const talcite::View shown = top.render({{0, 0}, {80, 24}});

            // The list may be longer than the room: its end is looked at too.
            (void)pressed(top, talcite::ui::Code::end);

            const talcite::View ended = top.render({{0, 0}, {80, 24}});

            std::vector<std::string> wanted{
                filled(said.get("plan", "decide"), {"1", "1"}),
                filled(said.get("plan", "certain"), {"1"}),
                filled(said.get("plan", "clashing"), {"1"}),
                filled(said.get("plan", "unknown"), {"1"}),
                filled(said.get("plan", "tidy"), {"1"}),
                said.get("plan", "confidence", "title"),
                said.get("plan", "confidence", "low"),
                said.get("plan", "confidence", "medium"),
                said.get("plan", "confidence", "high"),
                said.get("plan", "reason", "feeble"),
                said.get("plan", "keys", searching ? "full" : "chosen")};

            for (const std::string& one : labels(*window)) wanted.push_back(one);

            for (const std::string& each : wanted)
                if (!anywhere(shown, each) && !anywhere(ended, each)) ::proving::fell(__FILE__, __LINE__, code + ": does not fit: " + each);
        }
    }

    same(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}

// The choices of an item open below it as the cursor arrives, and the list scrolls so that they
// stand in view, also for the last item on a small screen.
TRIAL("Plan: the choices of an item at the bottom scroll into view") {
    talcite::Loop loop;

    Plan plan;

    plan.library = Library{"/filmy", Layout::jellyfin, Realm::film};

    for (int at = 0; at < 14; ++at) {
        Placement one;

        one.from = "film" + std::to_string(at) + ".mkv";
        one.to = "Film " + std::to_string(at);
        one.recognition = known("Film " + std::to_string(at), std::nullopt, Certainty::low);
        one.steps = {Made{one.to}, Moved{one.from, one.to / one.from}};
        one.standing = Standing::doubtful;
        one.candidates = {Ranked{film("Film " + std::to_string(at), 2000 + at, std::to_string(at)), 0.9, 1.0},
                          Ranked{film("Film " + std::to_string(at), 1990 + at, "x" + std::to_string(at)), 0.88, 1.0}};

        plan.placements.push_back(std::move(one));
    }

    talcite::ui::Root top;

    const auto modals = std::make_shared<talcite::ui::Modals>();

    top.children().add(modals);
    (void)top.render({{0, 0}, {80, 24}});
    modals->open(std::make_shared<twa::ui::PlanDialog>(plan, Search{}));
    (void)top.render({{0, 0}, {80, 24}});

    ought(pressed(top, talcite::ui::Code::end));

    const talcite::View seen = top.render({{0, 0}, {80, 24}});

    ought(anywhere(seen, "[ ] film13.mkv"));
    ought(anywhere(seen, "○ Film 13 (2013)"));
    ought(anywhere(seen, "○ none of them"));
}
