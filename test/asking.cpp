#include "twa/plandialog.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <tuple>
#include <system_error>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/event.hpp"
#include "talcite/form.hpp"
#include "talcite/loop.hpp"
#include "talcite/message.hpp"
#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "talcite/seam.hpp"
#include "talcite/tls.hpp"
#include "twa/codecs.hpp"
#include "twa/lang.hpp"
#include "twa/event.hpp"
#include "twa/panels.hpp"
#include "twa/plan.hpp"
#include "twa/preferences.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"
#include "twa/source.hpp"

#include "image.hpp"
#include "proving.hpp"
#include "stage.hpp"
#include "xml.hpp"

// Sources while tidying up: source troubles above the plan view, the origin line below it, and
// matching with a progress bar in the panels window, all with fake sources.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

// A TMDB film candidate with this title, year and id, and optionally an original title.
Candidate movie(std::string title, std::optional<int> year, std::string id, std::string original = {}) {
    Candidate made;

    made.source = "tmdb";
    made.id = std::move(id);
    made.card.identity.title = std::move(title);
    made.card.identity.years.from = year;

    if (!original.empty()) made.card.description.set(Trait::original, original);

    return made;
}

// A low-certainty film recognition from the name alone.
Recognition known(std::string title, int year) {
    Recognition made;

    made.identity.kind = Kind::movie;
    made.identity.title = std::move(title);
    made.identity.years.from = year;
    made.certainty = Certainty::low;
    made.evidence = {Evidence::name};

    return made;
}

// A doubtful placement that moves the file into a "Title (year)" folder.
Placement doubtful(std::string from, std::string title, int year) {
    Placement made;

    made.from = from;
    made.to = title + " (" + std::to_string(year) + ")";
    made.recognition = known(title, year);
    made.steps = {Moved{made.from, made.to / made.from}};
    made.standing = Standing::doubtful;

    return made;
}

// A plan for a Jellyfin film library with these placements and source troubles.
Plan drawn(std::vector<Placement> placements, std::vector<Hitch> hitches = {}) {
    Plan made;

    made.library = Library{"/filmy", Layout::jellyfin, Realm::film};
    made.placements = std::move(placements);
    made.hitches = std::move(hitches);

    return made;
}

struct Stage : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    std::shared_ptr<twa::ui::PlanDialog> window;

    // Opens the plan window over the modals, rendering before and after so it has its size.
    explicit Stage(Plan plan) : window(std::make_shared<twa::ui::PlanDialog>(std::move(plan))) {
        children().add(modals);
        (void)render({{0, 0}, {140, 30}});
        modals->open(window);
        (void)render({{0, 0}, {140, 30}});
    }

    // The stage rendered at 140x30.
    [[nodiscard]] talcite::View seen() { return render({{0, 0}, {140, 30}}); }

    // Walks down the list, through the choices open under an item, until the text shows.
    bool walked(std::string_view text) {
        for (int step = 0; step < 12; ++step) {
            if (anywhere(seen(), text)) return true;

            (void)pressed(*this, talcite::ui::Code::down);
        }

        return anywhere(seen(), text);
    }
};

// A fake source under the name TMDB: it answers every query with the same candidates, or with a
// trouble, and remembers the languages it was asked in. The details keep the fake alive, because
// a pool thread may finish them after the trial is over.
class Answering : public Source {
public:
    // The poster from `picture`, or a refusal.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::run(talcite::io(), [picture = picture]() -> talcite::Bytes {
            if (picture) {
                return *picture;
            }

            throw std::runtime_error{"No posters here."};
        });
    }

    explicit Answering(std::vector<Candidate> given, std::optional<SourceTrouble::Why> trouble = std::nullopt)
        : given_(std::move(given)), trouble_(trouble) {}

    // The name shown in the plan.
    [[nodiscard]] std::string_view name() const override { return "TMDB"; }


    // The source id stored in candidates.
    [[nodiscard]] std::string_view id() const override { return "tmdb"; }

    // Suits every kind.
    [[nodiscard]] bool suits(Kind) const override { return true; }

    // Counts the call, remembers the language, and answers with the candidates or the trouble.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue tongue) override {
        calls.fetch_add(1);

        {
            const std::lock_guard<std::mutex> held{guard_};

            tongues_.push_back(tongue);
        }

        return talcite::run(talcite::io(), [given = given_, trouble = trouble_]() -> std::vector<Candidate> {
            if (trouble) {
                throw SourceTrouble{*trouble, "The fake refuses."};
            }

            return given;
        });
    }

    // Counts the call; answers with the card plus a director, or fails when `silent`, or waits for
    // `released` when `holding`.
    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        details.fetch_add(1);

        // Held details wait for `released`; by then the trial has aborted the preparation.
        if (holding.load()) {
            auto [made, settle] = talcite::promised<Card>();

            const std::lock_guard<std::mutex> held{guard_};

            parked_.push_back(std::move(settle));

            return std::move(made);
        }

        if (silent.load())
            return talcite::failed<Card>(std::make_exception_ptr(SourceTrouble{SourceTrouble::Why::broken, "The fake is silent."}));

        Card made = one.card;

        made.description.set(Trait::director, Value{std::vector<std::string>{"Michael Mann"}});

        return talcite::ready(std::move(made));
    }

    // The languages the source was asked in, in order.
    [[nodiscard]] std::vector<Tongue> tongues() const {
        const std::lock_guard<std::mutex> held{guard_};

        return tongues_;
    }

    std::atomic<int> calls{0};
    std::atomic<int> details{0};
    std::atomic<bool> silent{false};
    std::atomic<bool> holding{false};
    std::optional<talcite::Bytes> picture;

    // How many details are waiting for `released`.
    [[nodiscard]] std::size_t parked() const {
        const std::lock_guard<std::mutex> held{guard_};

        return parked_.size();
    }

    // Lets the held details go; they fail.
    void released() {
        std::vector<talcite::Settle<Card>> going;

        {
            const std::lock_guard<std::mutex> held{guard_};

            going.swap(parked_);
        }

        for (auto& one : going)
            (void)one.fail(std::make_exception_ptr(SourceTrouble{SourceTrouble::Why::broken, "The fake was released."}));
    }

private:
    std::vector<talcite::Settle<Card>> parked_;

    std::vector<Candidate> given_;
    std::optional<SourceTrouble::Why> trouble_;

    mutable std::mutex guard_;
    std::vector<Tongue> tongues_;
};

// A fake that holds its answers until the trial lets them go. Released answers are empty lists.
class Parked : public Source {
public:
    // Has no posters.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::failed<talcite::Bytes>(std::make_exception_ptr(std::runtime_error{"No posters here."}));
    }

    // The name shown in the plan.
    [[nodiscard]] std::string_view name() const override { return "TMDB"; }

    // The source id stored in candidates.
    [[nodiscard]] std::string_view id() const override { return "tmdb"; }

    // Suits every kind.
    [[nodiscard]] bool suits(Kind) const override { return true; }

    // Counts the call and holds the answer until `released`. A question let go of hears it, as the
    // questions of a real source do, and ends without an answer.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        calls.fetch_add(1);

        auto [made, settle] = talcite::promised<std::vector<Candidate>>();

        auto kept = std::make_shared<talcite::Settle<std::vector<Candidate>>>(std::move(settle));

        talcite::Hook heard = kept->stop().when([weak = std::weak_ptr{kept}] {
            if (const auto one = weak.lock()) (void)one->fail("The question was let go of.");
        });

        const std::lock_guard<std::mutex> held{guard_};

        waiting_.push_back(Asked{std::move(kept), std::move(heard)});

        return std::move(made);
    }

    // The candidate's own card.
    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        return talcite::run(talcite::io(), [one]() -> Card { return one.card; });
    }

    // How many answers are held.
    [[nodiscard]] std::size_t parked() const {
        const std::lock_guard<std::mutex> held{guard_};

        return static_cast<std::size_t>(
            std::count_if(waiting_.begin(), waiting_.end(), [](const Asked& one) { return !one.settle->settled(); }));
    }

    // Answers every held query with an empty list.
    void released() {
        std::vector<Asked> going;

        {
            const std::lock_guard<std::mutex> held{guard_};

            going.swap(waiting_);
        }

        for (Asked& one : going) (void)one.settle->value(std::vector<Candidate>{});
    }

    std::atomic<int> calls{0};

private:
    struct Asked {
        std::shared_ptr<talcite::Settle<std::vector<Candidate>>> settle;
        talcite::Hook heard;
    };

    mutable std::mutex guard_;
    std::vector<Asked> waiting_;
};

// A fake that throws at once instead of returning a promise; that is what a programmer's error in
// a source looks like.
class Throwing : public Source {
public:
    // Has no posters.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::failed<talcite::Bytes>(std::make_exception_ptr(std::runtime_error{"No posters here."}));
    }

    // The name shown in the plan.
    [[nodiscard]] std::string_view name() const override { return "TMDB"; }

    // The source id stored in candidates.
    [[nodiscard]] std::string_view id() const override { return "tmdb"; }

    // Suits every kind.
    [[nodiscard]] bool suits(Kind) const override { return true; }

    // Throws instead of returning a promise.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        throw std::runtime_error{"The fake breaks down."};
    }

    // Throws instead of returning a promise.
    [[nodiscard]] talcite::Promise<Card> detail(Candidate, Tongue) override {
        throw std::runtime_error{"The fake breaks down."};
    }
};

// A list with this one source behind a seam.
std::vector<talcite::Seam<Source>> sourced(std::shared_ptr<Source> one) {
    return {talcite::Seam<Source>{std::move(one)}};
}

// Waits until the window on top of the panels is of type `T`.
template <typename T>
bool showing(talcite::Loop& loop, const twa::ui::Panels& one) {
    return awaited(loop, [&one] { return dynamic_cast<T*>(one.modals()->current()) != nullptr; });
}

// Waits until the panel stands in this folder and has listed its entries and, in a library, its
// shelf items.
bool turned(talcite::Loop& loop, const twa::ui::Panel& one, const stdfs::path& until) {
    return awaited(loop, [&one, &until] { return one.where() == until && !one.entries().empty() && !one.shelving(); });
}

// The first button with this text in the subtree, or null.
talcite::ui::Button* button(talcite::ui::Node& under, const std::string& text) {
    if (auto* mine = dynamic_cast<talcite::ui::Button*>(&under); mine != nullptr && mine->text() == text) return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Button* found = button(*under.children()[at], text); found != nullptr) return found;

    return nullptr;
}

// The pool writes the list of libraries into the settings. The trial waits until the file has it;
// otherwise a write a few turns late would land in the next trial's settings file.
bool stored(talcite::Loop& loop, const twa::Settings& settings) {
    return awaited(loop, [&settings] {
        std::ifstream input{settings.where(), std::ios::binary};

        const std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

        return text.find("\"libraries\"") != std::string::npos;
    });
}

// What tidying up a folder with Alt+T showed: whether the plan window came, and whether a window
// with the matching bar stood on the way.
struct Tidied {
    bool planned = false;
    bool matching = false;
};

// Tidies up the folder with Alt+T until the plan window lets the person choose (its Carry out
// button stands), checking on every turn whether the matching bar is showing.
Tidied tidied(talcite::Loop& loop, twa::ui::Panels& one) {
    Tidied made;

    (void)one.render({{0, 0}, {140, 30}});

    if (!pressed(one, U't', talcite::ui::Mods{.alt = true})) return made;

    made.planned = awaited(loop, [&one, &made] {
        const talcite::View seen = one.render({{0, 0}, {140, 30}});

        if (anywhere(seen, "Matching")) made.matching = true;

        return dynamic_cast<twa::ui::PlanDialog*>(one.modals()->current()) != nullptr && anywhere(seen, "Carry out");
    });

    return made;
}

}

// Source troubles stand above the list, each with its own sentence naming the source (and the HTTP
// status, when the server answered with an error), and the list and the pane stay below them. A
// plan without troubles has nothing above the list.
TRIAL("Plan: source troubles stand above the list, each with its own sentence") {
    Stage stage{drawn({doubtful("zodiac.mkv", "Zodiac", 2007)},
                      {Hitch{"TMDB", SourceTrouble::Why::keyless, "There is no TMDB key."},
                       Hitch{"Atrapa", SourceTrouble::Why::refused, "No."},
                       Hitch{"Inna", SourceTrouble::Why::broken, "Down."},
                       Hitch{"TVmaze", SourceTrouble::Why::broken, "TVmaze answered 429.", talcite::net::TlsTrouble::Why::other, {}, 429},
                       Hitch{"Wikidata", SourceTrouble::Why::broken, "Refused.", talcite::net::TlsTrouble::Why::ciphers,
                             "query.wikidata.org"}})};

    const talcite::View seen = stage.seen();

    ought(anywhere(seen, "Without a TMDB key films are known only by their names on disk."));
    ought(anywhere(seen, "Atrapa refused the key."));
    ought(anywhere(seen, "Inna does not answer — the items stay as recognized from disk."));
    ought(anywhere(seen, "TVmaze answered with HTTP error 429 — the items stay as recognized from disk."));
    ought(anywhere(seen, "Wikidata: This system does not know the ciphers query.wikidata.org requires. The"));
    ought(anywhere(seen, "To decide: 1 of 1"));
    ought(anywhere(seen, "Zodiac (2007) · recognized from the file name"));
    ought(anywhere(seen, "Carry out 0"));

    // The sentences stand above the list, in the order they came.
    const std::string first = row(seen, "Without a TMDB key");
    const std::string header = row(seen, "To decide: 1 of 1");

    ought(!first.empty() && !header.empty());

    int above = -1;
    int view = -1;

    for (int y = 0; y < seen.size().high; ++y) {
        if (above < 0 && read(seen, y).find("Without a TMDB key") != std::string::npos) above = y;
        if (view < 0 && read(seen, y).find("To decide: 1 of 1") != std::string::npos) view = y;
    }

    ought(above >= 0 && view > above);

    // Each sentence starts on a new line, at the left edge.
    ought(anywhere(seen, "║Atrapa refused the key"));
    ought(anywhere(seen, "║Inna does not answer"));

    // On a narrow screen the sentence wraps instead of being cut off.
    const talcite::View narrow = stage.render({{0, 0}, {50, 30}});

    int ends = 0;

    for (int y = 0; y < narrow.size().high; ++y)
        if (read(narrow, y).find("disk.") != std::string::npos) ++ends;

    // Four sentences end with "disk.": the missing key, the source that does not answer, the one
    // that answered with an error, and the refused handshake.
    same(ends, 4);
    ought(anywhere(narrow, "║Without a TMDB key"));
    ought(!anywhere(narrow, "Without a TMDB key films are known only by their names on disk."));

    Stage calm{drawn({doubtful("zodiac.mkv", "Zodiac", 2007)})};

    const talcite::View quiet = calm.seen();

    ought(!anywhere(quiet, "key"));
    ought(!anywhere(quiet, "does not answer"));
}

// A source that answered with an HTTP error passes the status on, and the plan keeps it with the
// trouble; a trouble without an answer has none.
TRIAL("Plan: the HTTP status of a source's answer reaches the plan's trouble") {
    Plan plan;

    hindered(plan, "Wikidata", SourceTrouble{SourceTrouble::Why::broken, "Wikidata answered 403.", 403});
    hindered(plan, "TVmaze", SourceTrouble{SourceTrouble::Why::broken, "TVmaze is silent."});

    same(plan.hitches.size(), std::size_t{2});
    ought(plan.hitches[0].status == std::optional<int>{403});
    same(plan.hitches[0].said, std::string{"Wikidata answered 403."});
    ought(!plan.hitches[1].status.has_value());
}

// The first line of the pane: an item following a candidate chosen by the program says which one
// and from where; one following the user's choice says it was by hand; and one with candidates but
// no decision says how many and from where, after the recognition from disk. How sure each is the
// row says in a word.
TRIAL("Plan: the pane says which candidate and source the item knows what it is from") {
    Placement heat = doubtful("heat.mkv", "Heat", 1995);

    heat.candidates = {Ranked{movie("Gorączka", 1995, "949", "Heat"), 0.966}};
    heat.chosen = 0;

    Placement picked = doubtful("solaris.mkv", "Solaris", 2002);

    picked.candidates = {Ranked{movie("Solaris", 1972, "593", "Солярис"), 0.9}, Ranked{movie("Solaris", 2002, "2103"), 0.9}};
    picked.chosen = 1;
    picked.confirmed = true;

    Placement open = doubtful("zodiac.mkv", "Zodiac", 2007);

    open.candidates = {Ranked{movie("Zodiac", 2007, "1949"), 0.7}, Ranked{movie("Zodiac", 1996, "2"), 0.6},
                       Ranked{movie("Zodiac", std::nullopt, "3"), 0.5}};

    Stage stage{drawn({heat, picked, open})};

    ought(anywhere(stage.seen(), "Gorączka (Heat, 1995) — from TMDB"));

    ought(stage.walked("Solaris (2002) — from TMDB, chosen by hand"));
    ought(stage.walked("Zodiac (2007) · recognized from the file name · candidates from TMDB: 3, none decides"));

    // How sure each item is: the program's choice high, the person's full, an open one low.
    ought(row(stage.seen(), "[ ] heat.mkv").find("high") != std::string::npos);
    ought(row(stage.seen(), "[ ] solaris.mkv").find("full") != std::string::npos);
    ought(row(stage.seen(), "[ ] zodiac.mkv").find("low") != std::string::npos);
}

// Why an item waits for a decision, in its row: nothing fits well, or several fit too closely to
// choose between, told apart by year; a film known by a bare title says in the pane that its name
// has no year.
TRIAL("Plan: the row says why nothing decides") {
    Placement feeble = doubtful("zodiac.mkv", "Zodiac", 2007);

    feeble.candidates = {Ranked{movie("Zodiac", 2007, "1949"), 0.7}, Ranked{movie("Zodiac", 1996, "2"), 0.6}};

    Placement close = doubtful("solaris.mkv", "Solaris", 2002);

    close.candidates = {Ranked{movie("Solaris", 2002, "2103"), 0.93}, Ranked{movie("Solaris", 1972, "593"), 0.88}};

    Placement bare = doubtful("rocky.mkv", "Rocky", 1976);

    bare.recognition->identity.years.from.reset();
    bare.recognition->certainty = Certainty::low;
    bare.candidates = {Ranked{movie("Rocky", 1976, "1366"), 0.7}};

    Stage stage{drawn({feeble, close, bare})};

    const talcite::View seen = stage.seen();

    ought(anywhere(seen, "Zodiac (2007) · recognized from the file name · candidates from TMDB: 2, none decides"));
    ought(row(seen, "[ ] zodiac.mkv").find("nothing fits well") != std::string::npos);
    ought(row(seen, "[ ] solaris.mkv").find("several fit: 2002, 1972") != std::string::npos);
    ought(row(seen, "[ ] rocky.mkv").find("nothing fits well") != std::string::npos);
    ought(!anywhere(seen, "%"));

    ought(stage.walked("Rocky · recognized from the file name · no year in the name"));
}

// The candidate's name: the original title in parentheses only when it exists and differs from the
// title; the year when there is one; without both, the title alone. A choice outside the list of
// candidates means no choice.
TRIAL("Plan: the candidate in the pane has no needless parentheses, a choice outside the list means nothing") {
    const auto described = [](Candidate one, std::optional<std::size_t> chosen) {
        Placement made = doubtful("x.mkv", "Iks", 2001);

        made.candidates = {Ranked{std::move(one), 0.85}};
        made.chosen = chosen;

        Stage stage{drawn({made})};

        return stage.seen();
    };

    const talcite::View same_title = described(movie("Solaris", std::nullopt, "1", "Solaris"), 0);

    ought(anywhere(same_title, "Solaris — from TMDB"));
    ought(!anywhere(same_title, "(Solaris"));
    ought(!anywhere(same_title, "Solaris ()"));
    ought(anywhere(described(movie("Solaris", 1972, "1"), 0), "Solaris (1972) — from TMDB"));
    ought(anywhere(described(movie("Solaris", std::nullopt, "1", "Солярис"), 0), "Solaris (Солярис) — from TMDB"));

    // A candidate merged from several sources names each one once, in the order of merging.
    Candidate joined = movie("Solaris", 1972, "1");

    joined.also = {"wikidata:Q1", "tvmaze:5", "wikidata:Q2"};

    ought(anywhere(described(joined, 0), "Solaris (1972) — from TMDB, Wikidata, TVmaze"));

    Candidate blank = movie("Solaris", 1972, "1");

    blank.card.description.set(Trait::original, std::string{});

    ought(anywhere(described(blank, 0), "Solaris (1972) — from TMDB"));

    const talcite::View beyond = described(movie("Solaris", 1972, "1"), 3);

    ought(anywhere(beyond, "Iks (2001) · recognized from the file name · candidates from TMDB: 1, none decides"));
}

// Candidates from several sources: each source once, separated by commas, in the order of its first
// candidate.
TRIAL("Plan: candidates from several sources name each one once") {
    talcite::Loop loop;

    std::error_code why;

    stdfs::create_directories(twa::Lang::where(), why);
    std::ofstream{twa::Lang::where() / "xx-SR.json", std::ios::binary} << R"({"sources":{"atrapa":"Atrapa"}})";

    same(outcome(loop, twa::Lang::instance().read("xx-SR")), std::string{});

    Candidate other = movie("Zodiak", 2007, "7");

    other.source = "atrapa";

    Placement open = doubtful("zodiac.mkv", "Zodiac", 2007);

    open.candidates = {Ranked{movie("Zodiac", 2007, "1949"), 0.7}, Ranked{other, 0.6}, Ranked{movie("Zodiac", 1996, "2"), 0.5}};

    const talcite::View seen = Stage{drawn({open})}.seen();

    same(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});

    ought(anywhere(seen, "candidates from TMDB, Atrapa: 3, none decides"));
}

// Undo talks about where the thing goes back to; a candidate stored in the item does not matter
// here.
TRIAL("Plan: undo says where the thing goes back to, even with a candidate in the item") {
    Placement heat = doubtful("heat.mkv", "Heat", 1995);

    heat.candidates = {Ranked{movie("Gorączka", 1995, "949", "Heat"), 1.0}};
    heat.chosen = 0;
    heat.standing = Standing::certain;

    Plan plan = drawn({heat});

    plan.cause = Cause::undo;

    Stage stage{std::move(plan)};

    ought(!anywhere(stage.seen(), "from TMDB"));
}

// Matching in the plan window: it comes up at once with the plan as it stands, the items waiting
// for a decision say they wait for the sources, and a bar above the list says how many have come.
// Abort ends at once, without waiting for the queries in flight (four at a time; the fifth item
// never goes to the source), and the window shows the plan with what has arrived, to choose from.
TRIAL("Tidy up: matching shows in the plan window with a bar, and Abort gives the plan with what has come") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-pytanie-przerwa");

    for (const char* name : {"heat.mkv", "zodiac.mkv", "solaris.mkv", "ronin.mkv", "tron.mkv"}) std::ofstream{where / name} << "wideo";

    const auto source = std::make_shared<Parked>();

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(source)};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {140, 30}});

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    ought(awaited(loop, [&source] { return source->parked() == 4; }));
    ought(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {140, 30}}), "Matching 0 of 5..."); }));
    ought(dynamic_cast<twa::ui::PlanDialog*>(one.modals()->current()) != nullptr);
    ought(button(*one.modals()->current(), "Abort") != nullptr);
    ought(button(*one.modals()->current(), "Carry out 0") == nullptr);
    ought(anywhere(one.render({{0, 0}, {140, 30}}), "asking the sources…"));

    ought(pressed(one, U'A'));

    // The queries still parked at the source do not hold the plan back.
    ought(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {140, 30}}), "To decide: 5 of 5"); }));

    const talcite::View plan = one.render({{0, 0}, {140, 30}});

    ought(!anywhere(plan, "Matching"));
    ought(!anywhere(plan, "asking the sources"));
    ought(button(*one.modals()->current(), "Abort") == nullptr);
    same(source->calls.load(), 4);

    // The questions were let go of before the plan came: none is left waiting for an answer, and
    // answering them now changes nothing.
    same(source->parked(), std::size_t{0});

    source->released();
    settled(loop, 10);

    same(source->calls.load(), 4);
    ought(anywhere(one.render({{0, 0}, {140, 30}}), "To decide: 5 of 5"));

    one.modals()->close();

    ought(one.modals()->current() == nullptr);
    ought(stored(loop, settings));
}

// A matching failure closes the window with the bar and reports with a message; nothing is left
// under the message.
TRIAL("Tidy up: a matching failure closes the window with the bar") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-pytanie-awaria");

    std::ofstream{where / "heat.mkv"} << "wideo";

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()},
                        sourced(std::make_shared<Throwing>())};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {140, 30}});

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    ought(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {140, 30}}), "The fake breaks down."); }));
    ought(dynamic_cast<talcite::ui::Message*>(one.modals()->current()) != nullptr);

    one.modals()->close();

    ought(one.modals()->current() == nullptr);
    ought(stored(loop, settings));
}

// The bar counts the answers: once all have come, the bar goes away by itself, and the plan shows
// the candidate the item followed.
TRIAL("Tidy up: after the answer the bar goes away, and the plan names the candidate") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-pytanie-odpowiedz");

    std::ofstream{where / "heat.mkv"} << "wideo";

    const auto source = std::make_shared<Answering>(std::vector<Candidate>{movie("Gorączka", 1995, "949", "Heat")});

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(source)};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    const Tidied got = tidied(loop, one);

    ought(got.planned);
    same(source->calls.load(), 1);

    const talcite::View plan = one.render({{0, 0}, {140, 30}});

    ought(anywhere(plan, "Ready (1)"));
    // Only the candidate knows the year, so the year is no evidence: the title and the kind carry
    // the score, and both match in full.
    ought(anywhere(plan, "Gorączka (Heat, 1995) — from TMDB"));
    ought(!anywhere(plan, "Matching"));

    one.modals()->close();

    ought(stored(loop, settings));
}

// The search takes the language, the fallback and the number of results from the current settings,
// at every tidy-up; the number of results stays within 1–50, also when the file was edited by hand.
TRIAL("Tidy up: the language, fallback and number of results come from the current settings") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-pytanie-ustawienia");

    std::ofstream{where / "heat.mkv"} << "wideo";

    std::vector<Candidate> many;

    for (int one = 0; one < 60; ++one) many.push_back(movie("Kandydat " + std::to_string(one), 1900 + one, std::to_string(one)));

    const auto source = std::make_shared<Answering>(many);

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(source)};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    const auto counted = [&one](const std::string& said) { return anywhere(one.render({{0, 0}, {140, 30}}), said); };

    for (const auto& [results, expected] : {std::pair{0, 1}, std::pair{2, 2}, std::pair{99, 50}}) {
        settings.set("metadata", "language", std::string{"de-DE"});
        settings.set("metadata", "fallback", std::string{"fr-FR"});
        settings.set("metadata", "results", results);

        ought(tidied(loop, one).planned);
        ought(counted("candidates from TMDB: " + std::to_string(expected) + ", none decides"));

        one.modals()->close();

        // The answer cache remembered the list; the next tidy-up must ask the source again.
        std::error_code why;

        stdfs::remove(where / ".twa" / "matches.json", why);
    }

    const std::vector<Tongue> tongues = source->tongues();

    ought(!tongues.empty());

    for (const Tongue& one : tongues) {
        same(one.language, std::string{"de-DE"});
        same(one.fallback, std::string{"fr-FR"});
    }

    ought(stored(loop, settings));
}

// A source trouble reaches the plan window with its own sentence.
TRIAL("Tidy up: a missing key is told with a sentence above the plan") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-pytanie-klucz");

    std::ofstream{where / "heat.mkv"} << "wideo";

    const auto source = std::make_shared<Answering>(std::vector<Candidate>{}, SourceTrouble::Why::keyless);

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(source)};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    ought(tidied(loop, one).planned);
    ought(anywhere(one.render({{0, 0}, {140, 30}}), "Without a TMDB key films are known only by their names on disk."));

    // "Enter the key..." closes the plan and opens Options right on the Keys page.
    ought(anywhere(one.render({{0, 0}, {140, 30}}), "Enter the key..."));
    ought(pressed(one, U'k'));
    ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::Preferences*>(one.modals()->current()) != nullptr; }));
    same(dynamic_cast<twa::ui::Preferences*>(one.modals()->current())->shown(), std::string{"keys"});

    one.modals()->close();

    ought(stored(loop, settings));

    // A key the source did not accept also leads to Keys; a source that stays silent does not.
    for (const auto& [why, keyed] :
         {std::pair{SourceTrouble::Why::refused, true}, std::pair{SourceTrouble::Why::broken, false}}) {
        const auto other = std::make_shared<Answering>(std::vector<Candidate>{}, why);

        twa::ui::Panels again{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(other)};

        again.visit(again.left(), where);

        ought(turned(loop, *again.left(), where));
        ought(tidied(loop, again).planned);

        // The previous run without a key left no empty answer in the cache, so the source is asked
        // again.
        same(other->calls.load(), 1);
        same(anywhere(again.render({{0, 0}, {140, 30}}), "Enter the key..."), keyed);

        again.modals()->close();

        settled(loop);
    }
}

// Without sources there is no one to ask, so there is no window with a bar; without items to
// confirm, likewise, and the source hears not a single query.
TRIAL("Tidy up: without sources or without doubtful items there is no window with a bar") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path lone = nooked("twa-pytanie-bez-zrodel");

    std::ofstream{lone / "heat.mkv"} << "wideo";

    {
        twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

        one.visit(one.left(), lone);

        ought(turned(loop, *one.left(), lone));

        const Tidied got = tidied(loop, one);

        ought(got.planned);
        ought(!got.matching);
        ought(anywhere(one.render({{0, 0}, {140, 30}}), "To decide: 1 of 1"));

        one.modals()->close();
    }

    const stdfs::path sure = nooked("twa-pytanie-pewne");

    std::ofstream{sure / "Alien (1979).mkv"} << "wideo";

    const auto source = std::make_shared<Answering>(std::vector<Candidate>{movie("Obcy", 1979, "348", "Alien")});

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(source)};

    one.visit(one.left(), sure);

    ought(turned(loop, *one.left(), sure));

    const Tidied got = tidied(loop, one);

    ought(got.planned);
    ought(!got.matching);
    same(source->calls.load(), 0);
    ought(!stdfs::exists(sure / ".twa" / "matches.json"));

    one.modals()->close();

    ought(stored(loop, settings));
}

// Sources from the settings: only those named by the domain's list (`metadata.films`) are asked,
// each once, and names the program does not know are ignored. An empty list means "nowhere": no
// window with a bar and not a single query.
TRIAL("Tidy up: only the sources from the settings are asked, and an empty list asks nobody") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-pytanie-wybor-zrodel");

    std::ofstream{where / "heat.mkv"} << "wideo";

    const auto source = std::make_shared<Answering>(std::vector<Candidate>{movie("Gorączka", 1995, "949", "Heat")});

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(source)};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    for (const std::vector<std::string>& listed : {std::vector<std::string>{}, std::vector<std::string>{"wikidata", "tvmaze"}}) {
        settings.set("metadata", "films", listed);

        const Tidied got = tidied(loop, one);

        ought(got.planned);
        ought(!got.matching);
        same(source->calls.load(), 0);
        ought(anywhere(one.render({{0, 0}, {140, 30}}), "To decide: 1 of 1"));

        one.modals()->close();
    }

    settings.set("metadata", "films", std::vector<std::string>{"nieznane", "tmdb", "tmdb"});

    // The unknown one drops out, and a source named twice is asked once, also about an item that
    // its answer does not decide.
    std::ofstream{where / "solaris.mkv"} << "wideo";

    ought(tidied(loop, one).planned);
    same(source->calls.load(), 2);

    one.modals()->close();

    ought(stored(loop, settings));
}

// Abort with the focus on it while the sources answer: when the answers come the buttons are new,
// and the focus goes to the list, so the window keeps its keys; Esc closes it.
TRIAL("Tidy up: the window keeps its keys when the answers replace the Abort it had the focus on") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-pytanie-fokus");

    std::ofstream{where / "heat.mkv"} << "wideo";

    const auto source = std::make_shared<Parked>();

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(source)};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {140, 30}});

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    ought(awaited(loop, [&source] { return source->parked() == 1; }));

    auto* const window = one.modals()->current();

    ought(window != nullptr && button(*window, "Abort") != nullptr);

    button(*window, "Abort")->focus();

    source->released();

    ought(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {140, 30}}), "Carry out"); }));

    ought(pressed(one, talcite::ui::Code::escape));
    ought(awaited(loop, [&one] { return one.modals()->current() == nullptr; }));
    ought(stored(loop, settings));
}

// Carry out pressed twice before the run shows its bar starts one run: the second press finds the
// window already past the choosing.
TRIAL("Tidy up: Carry out pressed twice runs the plan once") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-pytanie-dwa-razy");

    std::ofstream{where / "heat.mkv"} << "wideo";

    const auto source = std::make_shared<Answering>(std::vector<Candidate>{movie("Gorączka", 1995, "949", "Heat")});

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(source)};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));
    ought(tidied(loop, one).planned);

    auto* const window = dynamic_cast<twa::ui::PlanDialog*>(one.modals()->current());

    ought(window != nullptr);

    int chosen = 0;

    const talcite::ui::Hook heard_chosen = window->on<twa::ui::ChosenEvent>([&chosen](twa::ui::ChosenEvent&) {
        ++chosen;

        return false;
    });

    ought(pressed(one, U'o'));
    (void)pressed(one, U'o');

    same(chosen, 1);

    ought(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {140, 30}}), "Tidied up 1 of 1 item."); }));

    settled(loop, 10);

    ought(stdfs::exists(where / ".twa" / "history" / "00000001.json"));
    ought(!stdfs::exists(where / ".twa" / "history" / "00000002.json"));
    ought(stdfs::exists(where / "Heat (1995)" / "Heat (1995).mkv"));

    one.modals()->close();
    ought(stored(loop, settings));
}

// Carrying out with descriptions and posters: after "Carry out", items with an NFO get details,
// and those ticked for a poster get a poster; then the moves and the NFO files. The message says
// how many NFO files were made without details and how many posters did not come. Without NFO and
// without posters this stage does not exist: nobody asks for details.
TRIAL("Tidy up: execution fetches descriptions and posters, and the message says what was missing") {
    twa::Settings settings;

    talcite::Loop loop;

    const auto run = [&settings, &loop](const std::string& name, bool silent, bool posters, bool pictured = false) {
        const stdfs::path where = nooked(name);

        std::ofstream{where / "heat.mkv"} << "wideo";

        Candidate heat = movie("Gorączka", 1995, "949", "Heat");

        heat.poster = "https://image.tmdb.org/t/p/original/heat.jpg";

        const auto source = std::make_shared<Answering>(std::vector<Candidate>{heat});

        source->silent.store(silent);

        if (pictured) {
            constexpr unsigned char png[] = {
                0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00,
                0x14, 0x00, 0x00, 0x00, 0x08, 0x08, 0x06, 0x00, 0x00, 0x00, 0xf9, 0x9d, 0xdf, 0xed, 0x00, 0x00, 0x00, 0x16, 0x49,
                0x44, 0x41, 0x54, 0x78, 0xda, 0x63, 0xb0, 0xd9, 0x77, 0xf2, 0x3f, 0x35, 0x31, 0xc3, 0x08, 0x34, 0x70, 0x14, 0x50,
                0x0c, 0x00, 0x95, 0xa6, 0xdc, 0xa1, 0x9f, 0x6d, 0x4f, 0xb7, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae,
                0x42, 0x60, 0x82};

            talcite::Bytes made;

            for (const unsigned char one : png) made.push_back(std::byte{one});

            source->picture = made;
        }

        twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(source),
                            talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()}};

        one.visit(one.left(), where);

        ought(turned(loop, *one.left(), where));
        ought(tidied(loop, one).planned);

        if (posters) ought(pressed(one, U'P'));

        ought(pressed(one, U'o'));

        std::string said;

        ought(awaited(loop, [&one, &said] {
            const talcite::View seen = one.render({{0, 0}, {140, 30}});

            if (!anywhere(seen, "Tidied up 1 of 1 item.")) return false;

            for (int y = 0; y < seen.size().high; ++y) said += read(seen, y) + "\n";

            return true;
        }));

        std::ifstream input{where / "Heat (1995)" / "Heat (1995).nfo", std::ios::binary};

        const std::string nfo{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

        one.modals()->close();

        ought(stored(loop, settings));

        std::error_code why;

        const bool poster = std::filesystem::exists(where / "Heat (1995)" / "poster.png", why);

        return std::tuple{said, nfo, source->details.load(), poster};
    };

    {
        const auto [said, nfo, details, poster] = run("twa-l7-ekran-pelne", false, false);

        same(details, 1);
        ought(nfo.find("Michael Mann") != std::string::npos);
        ought(said.find("NFO without source details") == std::string::npos);
        ought(said.find("Posters that did not come") == std::string::npos);
    }

    {
        const auto [said, nfo, details, poster] = run("twa-l7-ekran-braki", true, true);

        same(details, 1);
        ought(nfo.find("Gorączka") != std::string::npos);
        ought(nfo.find("Michael Mann") == std::string::npos);
        ought(said.find("NFO without source details: 1") != std::string::npos);
        ought(said.find("Posters that did not come or are not images: 1.") != std::string::npos);
        ought(!poster);
    }

    {
        const auto [said, nfo, details, poster] = run("twa-l7-ekran-plakat", false, true, true);

        ought(poster);
        ought(said.find("Posters that did not come") == std::string::npos);
    }
}

// Abort in the execution window before the descriptions have come: nothing moves, and the message
// talks about the abort, not about NFO without details, because none was made.
TRIAL("Tidy up: Abort during descriptions carries out nothing") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-l7-ekran-przerwij");

    std::ofstream{where / "heat.mkv"} << "wideo";

    const auto source = std::make_shared<Answering>(std::vector<Candidate>{movie("Gorączka", 1995, "949", "Heat")});

    source->holding.store(true);

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(source)};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));
    ought(tidied(loop, one).planned);
    ought(pressed(one, U'o'));
    ought(awaited(loop, [&one, &source] {
        return source->parked() == 1 && anywhere(one.render({{0, 0}, {140, 30}}), "Fetching descriptions and posters");
    }));

    ought(pressed(one, U'A'));

    source->released();

    std::string said;

    ought(awaited(loop, [&one, &said] {
        const talcite::View seen = one.render({{0, 0}, {140, 30}});

        if (!anywhere(seen, "Stopped after 0 of")) return false;

        for (int y = 0; y < seen.size().high; ++y) said += read(seen, y) + "\n";

        return true;
    }));

    ought(said.find("NFO without source details") == std::string::npos);
    ought(std::filesystem::exists(where / "heat.mkv"));

    one.modals()->close();

    ought(stored(loop, settings));
}

// Carrying out stays in the plan window: the bar of the run takes the place of the buttons' work,
// Abort is the only button, and the keys of the list choose nothing meanwhile. The result comes
// above the same list, with Undo entry and Close, and Close ends the window.
TRIAL("Tidy up: the run and its result stay in the plan window") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-l7-ekran-wynik");

    std::ofstream{where / "heat.mkv"} << "wideo";

    const auto source = std::make_shared<Answering>(std::vector<Candidate>{movie("Gorączka", 1995, "949", "Heat")});

    source->holding.store(true);

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(source)};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));
    ought(tidied(loop, one).planned);

    const auto* window = dynamic_cast<twa::ui::PlanDialog*>(one.modals()->current());

    ought(window != nullptr);
    ought(pressed(one, U'o'));
    ought(awaited(loop, [&one, &source] {
        return source->parked() == 1 && anywhere(one.render({{0, 0}, {140, 30}}), "Fetching descriptions and posters");
    }));

    ought(one.modals()->current() == window);
    ought(button(*one.modals()->current(), "Abort") != nullptr);
    ought(button(*one.modals()->current(), "Cancel") == nullptr);
    ought(!anywhere(one.render({{0, 0}, {140, 30}}), "Carry out"));

    // Space, Enter and the arrows change nothing on the screen while it runs.
    const auto text = [&one] {
        const talcite::View seen = one.render({{0, 0}, {140, 30}});
        std::string made;

        for (int y = 0; y < seen.size().high; ++y) made += read(seen, y) + "\n";

        return made;
    };

    const std::string before = text();

    (void)pressed(one, U' ');
    (void)pressed(one, talcite::ui::Code::down);
    (void)pressed(one, talcite::ui::Code::enter);

    same(text(), before);

    source->released();

    ought(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {140, 30}}), "Tidied up 1 of 1 item."); }));

    const talcite::View shown = one.render({{0, 0}, {140, 30}});

    ought(one.modals()->current() == window);
    ought(anywhere(shown, "Gorączka"));
    ought(!anywhere(shown, "Fetching descriptions and posters"));
    ought(button(*one.modals()->current(), "Abort") == nullptr);
    ought(button(*one.modals()->current(), "Undo entry") != nullptr);
    ought(button(*one.modals()->current(), "Close") != nullptr);
    ought(stdfs::exists(where / "Heat (1995)" / "Heat (1995).mkv"));

    ought(pressed(one, U'C'));
    ought(awaited(loop, [&one] { return one.modals()->current() == nullptr; }));
    ought(stored(loop, settings));
}

namespace {

// A fake MusicBrainz with covers: one album candidate for every query, and a picture for every
// album card (`pictures`) from `picture` or a refusal. The candidate has no poster address, as
// with MusicBrainz.
class Sung : public Source {
public:
    // The name shown in the plan.
    [[nodiscard]] std::string_view name() const override { return "MusicBrainz"; }

    // The source id stored in candidates.
    [[nodiscard]] std::string_view id() const override { return "musicbrainz"; }

    // Suits albums only.
    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::album; }

    // Answers every query with one album candidate.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        return talcite::run(talcite::io(), []() -> std::vector<Candidate> {
            Candidate one;

            one.source = "musicbrainz";
            one.id = "g1";
            one.card.identity.kind = Kind::album;
            one.card.identity.title = "Album";
            one.card.identity.by = "Band";
            one.card.identity.years.from = 1999;
            one.card.description.set(Trait::ids, Value{std::map<std::string, std::string>{{"musicbrainzreleasegroup", "g1"}}});

            return std::vector<Candidate>{one};
        });
    }

    // The candidate's own card.
    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        return talcite::ready(Card(one.card));
    }

    // The cover from `picture`, or a refusal.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::run(talcite::io(), [picture = picture]() -> talcite::Bytes {
            if (picture) {
                return *picture;
            }

            throw std::runtime_error{"No covers here."};
        });
    }

    // Album cards get pictures from this source.
    [[nodiscard]] bool pictures(const Card& one) const override { return one.identity.kind == Kind::album; }

    std::optional<talcite::Bytes> picture;
};

}

// Covers when tidying up music: an album matched to a candidate without a poster address gets a
// cover from the image source when "Covers for the ticked" is ticked; the message talks about
// covers that did not come, not about posters.
TRIAL("Tidy up music: a cover for the ticked, and the message talks about covers") {
    twa::Settings settings;

    talcite::Loop loop;

    const auto run = [&settings, &loop](const std::string& name, bool pictured) {
        const stdfs::path where = nooked(name);

        std::error_code why;

        stdfs::create_directories(where / "Band" / "album", why);

        std::ofstream{where / "Band" / "album" / "1 - Song.flac"} << "x";

        twa::shelf::founded(Library{where, Layout::jellyfin, Realm::music}, twa::codecs::json()).get();

        const auto source = std::make_shared<Sung>();

        if (pictured) {
            constexpr unsigned char png[] = {
                0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00,
                0x14, 0x00, 0x00, 0x00, 0x08, 0x08, 0x06, 0x00, 0x00, 0x00, 0xf9, 0x9d, 0xdf, 0xed, 0x00, 0x00, 0x00, 0x16, 0x49,
                0x44, 0x41, 0x54, 0x78, 0xda, 0x63, 0xb0, 0xd9, 0x77, 0xf2, 0x3f, 0x35, 0x31, 0xc3, 0x08, 0x34, 0x70, 0x14, 0x50,
                0x0c, 0x00, 0x95, 0xa6, 0xdc, 0xa1, 0x9f, 0x6d, 0x4f, 0xb7, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae,
                0x42, 0x60, 0x82};

            talcite::Bytes made;

            for (const unsigned char one : png) made.push_back(std::byte{one});

            source->picture = made;
        }

        twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(source),
                            talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()}};

        one.visit(one.left(), where);

        ought(turned(loop, *one.left(), where));
        ought(tidied(loop, one).planned);
        ought(anywhere(one.render({{0, 0}, {140, 30}}), "Covers for the ticked"));
        ought(!anywhere(one.render({{0, 0}, {140, 30}}), "Posters for the ticked"));
        ought(pressed(one, U'C'));
        ought(pressed(one, U'o'));

        std::string said;

        ought(awaited(loop, [&one, &said] {
            const talcite::View seen = one.render({{0, 0}, {140, 30}});

            if (!anywhere(seen, "Tidied up 1 of 1 item.")) return false;

            for (int y = 0; y < seen.size().high; ++y) said += read(seen, y) + "\n";

            return true;
        }));

        one.modals()->close();

        ought(stored(loop, settings));

        return std::pair{said, stdfs::exists(where / "Band" / "Album (1999)" / "folder.png", why)};
    };

    {
        const auto [said, covered] = run("twa-l12d-ekran-okladka", true);

        ought(covered);
        ought(said.find("Covers that did not come") == std::string::npos);
    }

    {
        const auto [said, covered] = run("twa-l12d-ekran-bez-okladki", false);

        ought(!covered);
        ought(said.find("Covers that did not come or are not images: 1.") != std::string::npos);
        ought(said.find("Posters") == std::string::npos);
    }
}
