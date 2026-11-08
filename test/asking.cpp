#include "twa/reviewdialog.hpp"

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
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/event.hpp"
#include "talcite/form.hpp"
#include "talcite/loop.hpp"
#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "talcite/seam.hpp"
#include "talcite/tls.hpp"
#include "twa/codecs.hpp"
#include "twa/event.hpp"
#include "twa/panels.hpp"
#include "twa/plan.hpp"
#include "twa/preferences.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"
#include "twa/source.hpp"

#include "image.hpp"
#include "tal/testing.hpp"
#include "stage.hpp"
#include "xml.hpp"

// Sources while tidying up: source troubles above the plan view, the origin line below it, what the
// rows say after the window asked, and tidying up from the panels with the asking in the
// background, all with fake sources.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

// The first row of the screen that holds the text, or -1.
int line_where(const talcite::Snapshot& seen, const std::string& text) {
    for (int y = 0; y < seen.size().high; ++y)
        if (read(seen, y).find(text) != std::string::npos) return y;

    return -1;
}

// Whether the row holds nothing inside the window's double frame: an empty row of the window.
bool blank_inside(const talcite::Snapshot& seen, int y) {
    const std::string row = read(seen, y);
    const std::string side = "\u2551";
    const std::size_t left = row.find(side);
    const std::size_t right = left == std::string::npos ? std::string::npos : row.find(side, left + side.size());

    if (right == std::string::npos) return false;

    return row.substr(left + side.size(), right - left - side.size()).find_first_not_of(' ') == std::string::npos;
}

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
    std::shared_ptr<twa::ui::ReviewDialog> window;

    // Opens the plan window over the modals, with the search when given, rendering before and after
    // so it has its size.
    explicit Stage(Plan plan, std::optional<Search> search = std::nullopt)
        : window(std::make_shared<twa::ui::ReviewDialog>(defaults(), std::move(plan), std::move(search))) {
        children().add(modals);
        (void)render({{0, 0}, {140, 30}});
        modals->open(window);
        (void)render({{0, 0}, {140, 30}});
    }

    // The stage rendered at 140x30.
    [[nodiscard]] talcite::Snapshot seen() { return render({{0, 0}, {140, 30}}); }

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
    // Counts the call; the poster from `picture`, or a refusal.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        posters.fetch_add(1);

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
    [[nodiscard]] talcite::Promise<Card> detail_card(Candidate one, Tongue) {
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

    // The candidate with the card `detail_card` gives.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue tongue) override {
        return detail_card(one, tongue).then([one](Card made) mutable {
            one.card = std::move(made);

            return one;
        });
    }

    // The languages the source was asked in, in order.
    [[nodiscard]] std::vector<Tongue> tongues() const {
        const std::lock_guard<std::mutex> held{guard_};

        return tongues_;
    }

    std::atomic<int> calls{0};
    std::atomic<int> details{0};
    std::atomic<int> posters{0};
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
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue) override {
        return talcite::run(talcite::io(), [one]() -> Candidate { return one; });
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
    [[nodiscard]] talcite::Promise<Card> detail_card(Candidate, Tongue) {
        throw std::runtime_error{"The fake breaks down."};
    }

    // The candidate with the card `detail_card` gives.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue tongue) override {
        return detail_card(one, tongue).then([one](Card made) mutable {
            one.card = std::move(made);

            return one;
        });
    }
};

// A fake source under the name TMDB that answers at once from a table by the title asked, and
// with nothing for a title it does not know.
class Titled : public Source {
public:
    explicit Titled(std::map<std::string, std::vector<Candidate>> answers) : answers_(std::move(answers)) {}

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

    // The candidates the table has for the title.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity wanted, Tongue) override {
        const auto found = answers_.find(wanted.title);

        return talcite::ready(found == answers_.end() ? std::vector<Candidate>{} : found->second);
    }

    // The candidate's own card.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue) override {
        return talcite::ready(std::move(one));
    }

private:
    std::map<std::string, std::vector<Candidate>> answers_;
};

// A search over the one source, in Polish with English as the fallback.
Search searched(const std::shared_ptr<Source>& one) {
    Search made;

    made.sources.push_back(talcite::Seam<Source>{one});
    made.tongue = Tongue{"pl-PL", "en-US"};

    return made;
}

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

// A film library in a fresh folder, as the New library window founds it: Alt+T in a folder that is
// no library opens that window first, and the tidying up comes after.
stdfs::path library_at(std::string_view name) {
    const stdfs::path root = nooked(name);

    founded(Library{root}, twa::codecs::json()).get();

    return root;
}

// What tidying up a folder with Alt+T showed: whether the plan window came and settled, and whether
// it asked the sources on the way.
struct Tidied {
    bool planned = false;
    bool asked = false;
};

// Tidies up the folder with Alt+T until the plan window has asked what it asks and computed what it
// computes (no row says it waits, and Carry out stands), checking on every turn whether a row says
// the sources are being asked.
Tidied tidied(talcite::Loop& loop, twa::ui::Panels& one) {
    Tidied made;

    (void)one.render({{0, 0}, {140, 30}});

    if (!pressed(one, U't', talcite::ui::Mods{.alt = true})) return made;

    made.planned = awaited(loop, [&one, &made] {
        const talcite::Snapshot seen = one.render({{0, 0}, {140, 30}});

        if (anywhere(seen, "asking the sources")) made.asked = true;

        return dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()) != nullptr && anywhere(seen, "Carry out") &&
               !anywhere(seen, "asking the sources") && !anywhere(seen, "computing");
    });

    return made;
}

// Approves the item under the cursor with Space and waits until the window has computed it.
bool approved_here(talcite::Loop& loop, twa::ui::Panels& one) {
    if (!pressed(one, U' ')) return false;

    return awaited(loop, [&one] {
        const talcite::Snapshot seen = one.render({{0, 0}, {140, 30}});

        return anywhere(seen, "[x]") && !anywhere(seen, "computing");
    });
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

    const talcite::Snapshot seen = stage.seen();

    OUGHT(anywhere(seen, "TMDB was not asked: there is no key; it goes in Options → Keys."));
    OUGHT(anywhere(seen, "Atrapa refused the key."));
    OUGHT(anywhere(seen, "Inna does not answer — the items stay as recognized from disk."));
    OUGHT(anywhere(seen, "TVmaze answered with HTTP error 429 — the items stay as recognized from disk."));
    OUGHT(anywhere(seen, "Wikidata: This system does not know the ciphers query.wikidata.org requires. The"));
    OUGHT(anywhere(seen, "Carry out 0 · 1 waiting >"));
    OUGHT(anywhere(seen, "Zodiac (2007) · recognized from the file name"));
    OUGHT(anywhere(seen, "Carry out 0"));

    // The sentences stand above the list, in the order they came.
    const std::string first = row(seen, "TMDB was not asked");
    const std::string header = row(seen, "zodiac.mkv");

    OUGHT(!first.empty() && !header.empty());

    int above = -1;
    int view = -1;

    for (int y = 0; y < seen.size().high; ++y) {
        if (above < 0 && read(seen, y).find("TMDB was not asked") != std::string::npos) above = y;
        if (view < 0 && read(seen, y).find("zodiac.mkv") != std::string::npos) view = y;
    }

    OUGHT(above >= 0 && view > above);

    // Each sentence starts on a new line, at the left edge.
    OUGHT(anywhere(seen, "║Atrapa refused the key"));
    OUGHT(anywhere(seen, "║Inna does not answer"));

    // On a narrow screen the sentence wraps instead of being cut off.
    const talcite::Snapshot narrow = stage.render({{0, 0}, {50, 30}});

    int ends = 0;

    for (int y = 0; y < narrow.size().high; ++y)
        if (read(narrow, y).find("disk.") != std::string::npos) ++ends;

    // Three sentences end with "disk.": the source that does not answer, the one that answered
    // with an error, and the refused handshake.
    SAME(ends, 3);
    OUGHT(anywhere(narrow, "║Inna does not answer"));
    OUGHT(!anywhere(narrow, "Inna does not answer — the items stay as recognized from disk."));

    Stage calm{drawn({doubtful("zodiac.mkv", "Zodiac", 2007)})};

    const talcite::Snapshot quiet = calm.seen();

    OUGHT(!anywhere(quiet, "key"));
    OUGHT(!anywhere(quiet, "does not answer"));
}

// A source that answered with an HTTP error passes the status on, and the plan keeps it with the
// trouble; a trouble without an answer has none.
TRIAL("Plan: the HTTP status of a source's answer reaches the plan's trouble") {
    Plan plan;

    hindered(plan, "Wikidata", SourceTrouble{SourceTrouble::Why::broken, "Wikidata answered 403.", 403});
    hindered(plan, "TVmaze", SourceTrouble{SourceTrouble::Why::broken, "TVmaze is silent."});

    SAME(plan.hitches.size(), std::size_t{2});
    OUGHT(plan.hitches[0].status == std::optional<int>{403});
    SAME(plan.hitches[0].said, std::string{"Wikidata answered 403."});
    OUGHT(!plan.hitches[1].status.has_value());
}

// The first line of the pane: an item following a candidate the program chose says which one and
// from where; one without a candidate says what it is recognized as and from what. The row names
// the source alone, since its meter says how sure the program is, and the pane's second line says
// it in a word, with what a recognition from disk rests on.
TRIAL("Plan: the pane says which candidate and source the item knows what it is from") {
    Placement heat = doubtful("heat.mkv", "Heat", 1995);

    heat.candidates = {Ranked{movie("Gorączka", 1995, "949", "Heat"), 0.966}};
    heat.chosen = 0;

    Placement open = doubtful("zodiac.mkv", "Zodiac", 2007);

    Stage stage{drawn({heat, open})};

    OUGHT(anywhere(stage.seen(), "Gorączka (Heat, 1995) — from TMDB"));
    OUGHT(listed(stage.seen(), "[ ]", "heat.mkv").find("Gorączka (1995) · TMDB") != std::string::npos);
    OUGHT(anywhere(stage.seen(), "Confidence high"));

    OUGHT(stage.walked("Zodiac (2007) · recognized from the file name"));
    OUGHT(listed(stage.seen(), "[ ]", "zodiac.mkv").find("from the file name, unchecked") != std::string::npos);
    OUGHT(anywhere(stage.seen(), "Confidence low"));
    OUGHT(anywhere(stage.seen(), "based on the file name"));
}

// Why an item waits for a decision after the window asked about it, in its row: nothing fits well,
// several fit too closely to choose between, or the sources know nothing; with the question that was
// asked. The pane says how many candidates came.
TRIAL("Plan: the row says why nothing decides") {
    talcite::Loop loop;

    const auto source = std::make_shared<Titled>(std::map<std::string, std::vector<Candidate>>{
        {"Zodiac", {movie("Zodiak Killer", 1990, "1")}},
        {"Solaris", {movie("Solaris", 2002, "2103"), movie("Solaris", 1972, "593")}}});

    Placement feeble = doubtful("zodiac.mkv", "Zodiac", 2007);
    Placement close = doubtful("solaris.mkv", "Solaris", 2002);
    Placement none = doubtful("rocky.mkv", "Rocky", 1976);

    close.recognition->identity.years.from.reset();

    Stage stage{drawn({feeble, close, none}), searched(source)};

    OUGHT(awaited(loop, [&stage] { return !anywhere(stage.seen(), "asking the sources") && !anywhere(stage.seen(), "computing"); }));

    const talcite::Snapshot seen = stage.seen();

    OUGHT(listed(seen, "[ ]", "zodiac.mkv").find("nothing fits well · asked “Zodiac” 2007") != std::string::npos);
    OUGHT(listed(seen, "[ ]", "solaris.mkv").find("several fit · asked “Solaris”") != std::string::npos);
    OUGHT(listed(seen, "[ ]", "rocky.mkv").find("not in the sources") != std::string::npos);
    OUGHT(!anywhere(seen, "%"));

    OUGHT(stage.walked("Asked about “Solaris”: 2 candidates."));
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

    const talcite::Snapshot same_title = described(movie("Solaris", std::nullopt, "1", "Solaris"), 0);

    OUGHT(anywhere(same_title, "Solaris — from TMDB"));
    OUGHT(!anywhere(same_title, "(Solaris"));
    OUGHT(!anywhere(same_title, "Solaris ()"));
    OUGHT(anywhere(described(movie("Solaris", 1972, "1"), 0), "Solaris (1972) — from TMDB"));
    OUGHT(anywhere(described(movie("Solaris", std::nullopt, "1", "Солярис"), 0), "Solaris (Солярис) — from TMDB"));

    // A candidate merged from several sources names each one once, in the order of merging.
    Candidate joined = movie("Solaris", 1972, "1");

    joined.also = {"wikidata:Q1", "tvmaze:5", "wikidata:Q2"};

    OUGHT(anywhere(described(joined, 0), "Solaris (1972) — from TMDB, Wikidata, TVmaze"));

    Candidate blank = movie("Solaris", 1972, "1");

    blank.card.description.set(Trait::original, std::string{});

    OUGHT(anywhere(described(blank, 0), "Solaris (1972) — from TMDB"));

    const talcite::Snapshot beyond = described(movie("Solaris", 1972, "1"), 3);

    OUGHT(anywhere(beyond, "Iks (2001) · recognized from the file name"));
    OUGHT(!anywhere(beyond, "Solaris"));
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

    OUGHT(!anywhere(stage.seen(), "from TMDB"));
}

// Tidying up opens the plan window at once and asks the sources in the background, four items at a
// time: the fifth item waits its turn, and the rows say the sources are being asked. Abort lets the
// questions in flight go without waiting for them, leaves every item unasked with Ask again for
// them, and nothing that comes later changes the plan.
TRIAL("Tidy up: the window asks in the background, and Abort leaves the items unasked") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path where = library_at("twa-pytanie-przerwa");

    for (const char* name : {"heat.mkv", "zodiac.mkv", "solaris.mkv", "ronin.mkv", "tron.mkv"}) std::ofstream{where / name} << "wideo";

    const auto source = std::make_shared<Parked>();

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(source)};

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {140, 30}});

    OUGHT(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    OUGHT(awaited(loop, [&source] { return source->parked() == 4; }));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {140, 30}}), "asking the sources…"); }));
    OUGHT(dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()) != nullptr);
    OUGHT(button(*one.modals()->current(), "Abort") != nullptr);
    OUGHT(anywhere(one.render({{0, 0}, {140, 30}}), "Carry out 0 · 5 waiting >"));

    OUGHT(pressed(one, U'A'));

    // The queries still parked at the source do not hold the window back.
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {140, 30}}), "Ask again (5)"); }));

    const talcite::Snapshot plan = one.render({{0, 0}, {140, 30}});

    OUGHT(anywhere(plan, "not asked, aborted"));
    OUGHT(!anywhere(plan, "asking the sources"));
    OUGHT(button(*one.modals()->current(), "Abort") == nullptr);
    SAME(source->calls.load(), 4);

    // The questions were let go of: none is left waiting for an answer, and answering them now
    // changes nothing. A question hears that it was let go of on the io lane (`Stop::when`), so
    // the last of them may hear it a moment after the window shows the abort.
    OUGHT(awaited(loop, [&source] { return source->parked() == 0; }));

    source->released();
    settled(loop, 10);

    SAME(source->calls.load(), 4);
    OUGHT(anywhere(one.render({{0, 0}, {140, 30}}), "Ask again (5)"));

    one.modals()->close();

    OUGHT(one.modals()->current() == nullptr);
}

// A source that breaks down instead of answering leaves its item unasked: the window stays, says why
// in the pane, and offers to ask again.
TRIAL("Tidy up: a source that breaks down leaves its item unasked") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = library_at("twa-pytanie-awaria");

    std::ofstream{where / "heat.mkv"} << "wideo";

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()},
                        sourced(std::make_shared<Throwing>())};

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {140, 30}});

    OUGHT(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {140, 30}}), "The fake breaks down."); }));
    OUGHT(dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()) != nullptr);
    OUGHT(anywhere(one.render({{0, 0}, {140, 30}}), "not asked, aborted"));
    OUGHT(anywhere(one.render({{0, 0}, {140, 30}}), "Ask again (1)"));

    one.modals()->close();

    OUGHT(one.modals()->current() == nullptr);
}

// After the answer the row names the source and how sure it is, and the pane the candidate the item
// follows; the item still waits for approval.
TRIAL("Tidy up: after the answer the plan names the candidate") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = library_at("twa-pytanie-odpowiedz");

    std::ofstream{where / "heat.mkv"} << "wideo";

    const auto source = std::make_shared<Answering>(std::vector<Candidate>{movie("Gorączka", 1995, "949", "Heat")});

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(source)};

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    const Tidied got = tidied(loop, one);

    OUGHT(got.planned);
    SAME(source->calls.load(), 1);

    const talcite::Snapshot plan = one.render({{0, 0}, {140, 30}});

    OUGHT(anywhere(plan, "Carry out 0 · 1 waiting >"));
    // Only the candidate knows the year, so the year is no evidence: the title and the kind carry
    // the score, and both match in full.
    OUGHT(anywhere(plan, "Gorączka (Heat, 1995) — from TMDB"));
    OUGHT(anywhere(plan, "Confidence high"));
    OUGHT(anywhere(plan, "Carry out 0"));

    one.modals()->close();
}

// The search takes the language, the fallback and the number of results from the current settings,
// at every tidy-up; the number of results stays within 1–50, also when the file was edited by hand.
TRIAL("Tidy up: the language, fallback and number of results come from the current settings") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = library_at("twa-pytanie-ustawienia");

    std::ofstream{where / "heat.mkv"} << "wideo";

    std::vector<Candidate> many;

    for (int one = 0; one < 60; ++one) many.push_back(movie("Kandydat " + std::to_string(one), 1900 + one, std::to_string(one)));

    const auto source = std::make_shared<Answering>(many);

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(source)};

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    const auto counted = [&one](const std::string& said) { return anywhere(one.render({{0, 0}, {140, 30}}), said); };

    for (const auto& [results, expected] : {std::pair{0, 1}, std::pair{2, 2}, std::pair{99, 50}}) {
        settings.set("metadata", "language", std::string{"de-DE"});
        settings.set("metadata", "fallback", std::string{"fr-FR"});
        settings.set("metadata", "results", results);

        OUGHT(tidied(loop, one).planned);
        OUGHT(counted(": " + std::to_string(expected) + (expected == 1 ? " candidate." : " candidates.")));

        one.modals()->close();

        // The answer cache remembered the list; the next tidy-up must ask the source again.
        std::error_code why;

        stdfs::remove(where / ".twa" / "matches.json", why);
    }

    const std::vector<Tongue> tongues = source->tongues();

    OUGHT(!tongues.empty());

    for (const Tongue& one : tongues) {
        SAME(one.language, std::string{"de-DE"});
        SAME(one.fallback, std::string{"fr-FR"});
    }
}

// A source trouble reaches the plan window with its own sentence.
TRIAL("Tidy up: a missing key is told with a sentence above the plan") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path where = library_at("twa-pytanie-klucz");

    std::ofstream{where / "heat.mkv"} << "wideo";

    const auto source = std::make_shared<Answering>(std::vector<Candidate>{}, SourceTrouble::Why::keyless);

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(source)};

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    OUGHT(tidied(loop, one).planned);
    OUGHT(anywhere(one.render({{0, 0}, {140, 30}}), "TMDB was not asked: there is no key; it goes in Options → Keys."));

    // "Enter the key..." closes the plan and opens Options right on the Keys page.
    OUGHT(anywhere(one.render({{0, 0}, {140, 30}}), "Enter the key…"));
    OUGHT(pressed(one, U'k'));
    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::Preferences*>(one.modals()->current()) != nullptr; }));
    SAME(dynamic_cast<twa::ui::Preferences*>(one.modals()->current())->shown(), std::string{"keys"});

    one.modals()->close();


    // A key the source did not accept also leads to Keys; a source that stays silent does not.
    for (const auto& [why, keyed] :
         {std::pair{SourceTrouble::Why::refused, true}, std::pair{SourceTrouble::Why::broken, false}}) {
        const auto other = std::make_shared<Answering>(std::vector<Candidate>{}, why);

        twa::ui::Panels again{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(other)};

        again.visit(again.left(), where);

        OUGHT(turned(loop, *again.left(), where));
        OUGHT(tidied(loop, again).planned);

        // The previous run without a key left no empty answer in the cache, so the source is asked
        // again.
        SAME(other->calls.load(), 1);
        SAME(anywhere(again.render({{0, 0}, {140, 30}}), "Enter the key…"), keyed);

        again.modals()->close();

        settled(loop);
    }
}

// Without sources there is no one to ask, so nothing is asked; an item already approved (here by its
// NFO with database ids) is not asked about either, and the source hears not a single query.
TRIAL("Tidy up: without sources or without unapproved items nothing is asked") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path lone = library_at("twa-pytanie-bez-zrodel");

    std::ofstream{lone / "heat.mkv"} << "wideo";

    {
        twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

        one.visit(one.left(), lone);

        OUGHT(turned(loop, *one.left(), lone));

        const Tidied got = tidied(loop, one);

        OUGHT(got.planned);
        OUGHT(!got.asked);
        OUGHT(anywhere(one.render({{0, 0}, {140, 30}}), "Carry out 0 · 1 waiting >"));

        one.modals()->close();
    }

    const stdfs::path sure = library_at("twa-pytanie-pewne");

    std::ofstream{sure / "Alien (1979).mkv"} << "wideo";
    std::ofstream{sure / "Alien (1979).nfo"} << "<movie><title>Alien</title><uniqueid type=\"tmdb\">348</uniqueid></movie>";

    const auto source = std::make_shared<Answering>(std::vector<Candidate>{movie("Obcy", 1979, "348", "Alien")});

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(source)};

    one.visit(one.left(), sure);

    OUGHT(turned(loop, *one.left(), sure));

    const Tidied got = tidied(loop, one);

    OUGHT(got.planned);
    OUGHT(!got.asked);
    SAME(source->calls.load(), 0);
    OUGHT(!stdfs::exists(sure / ".twa" / "matches.json"));

    one.modals()->close();
}

// Sources from the settings: only those named by the domain's list (`metadata.films`) are asked,
// each once, and names the program does not know are ignored. An empty list means "nowhere": not a
// single query.
TRIAL("Tidy up: only the sources from the settings are asked, and an empty list asks nobody") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = library_at("twa-pytanie-wybor-zrodel");

    std::ofstream{where / "heat.mkv"} << "wideo";

    const auto source = std::make_shared<Answering>(std::vector<Candidate>{movie("Gorączka", 1995, "949", "Heat")});

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(source)};

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    for (const std::vector<std::string>& listed : {std::vector<std::string>{}, std::vector<std::string>{"wikidata", "tvmaze"}}) {
        settings.set("metadata", "films", listed);

        const Tidied got = tidied(loop, one);

        OUGHT(got.planned);
        OUGHT(!got.asked);
        SAME(source->calls.load(), 0);
        OUGHT(anywhere(one.render({{0, 0}, {140, 30}}), "Carry out 0 · 1 waiting >"));

        one.modals()->close();
    }

    settings.set("metadata", "films", std::vector<std::string>{"nieznane", "tmdb", "tmdb"});

    // The unknown one drops out, and a source named twice is asked once, also about an item that
    // its answer does not decide.
    std::ofstream{where / "solaris.mkv"} << "wideo";

    OUGHT(tidied(loop, one).planned);
    SAME(source->calls.load(), 2);

    one.modals()->close();
}

// Abort with the focus on it while the sources answer: when every answer has come there is nothing
// to abort and nothing to ask again, so the button goes, and the focus goes to the list, so the
// window keeps its keys; Esc closes it.
TRIAL("Tidy up: the window keeps its keys when the answers take away the Abort it had the focus on") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path where = library_at("twa-pytanie-fokus");

    std::ofstream{where / "heat.mkv"} << "wideo";

    const auto source = std::make_shared<Parked>();

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(source)};

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {140, 30}});

    OUGHT(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    OUGHT(awaited(loop, [&source] { return source->parked() == 1; }));

    auto* const window = one.modals()->current();

    OUGHT(window != nullptr && button(*window, "Abort") != nullptr);

    button(*window, "Abort")->focus();

    source->released();

    OUGHT(awaited(loop, [&one] {
        const talcite::Snapshot seen = one.render({{0, 0}, {140, 30}});

        return !anywhere(seen, "Abort") && anywhere(seen, "Cancel");
    }));
    OUGHT(!anywhere(one.render({{0, 0}, {140, 30}}), "Ask again"));

    OUGHT(pressed(one, talcite::ui::Code::escape));
    OUGHT(awaited(loop, [&one] { return one.modals()->current() == nullptr; }));
}

// Carry out pressed twice before the run shows its bar starts one run: the second press finds the
// window already past the choosing. The item is approved first, since nothing goes without it.
TRIAL("Tidy up: Carry out pressed twice runs the plan once") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path where = library_at("twa-pytanie-dwa-razy");

    std::ofstream{where / "heat.mkv"} << "wideo";

    const auto source = std::make_shared<Answering>(std::vector<Candidate>{movie("Gorączka", 1995, "949", "Heat")});

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(source)};

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));
    OUGHT(tidied(loop, one).planned);

    auto* const window = dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current());

    OUGHT(window != nullptr);
    OUGHT(approved_here(loop, one));

    int chosen = 0;

    const talcite::ui::Hook heard_chosen = window->on<twa::ui::ChosenEvent>([&chosen](twa::ui::ChosenEvent&) {
        ++chosen;

        return false;
    });

    OUGHT(pressed(one, U'o'));
    (void)pressed(one, U'o');

    SAME(chosen, 1);

    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {140, 30}}), "Tidied up 1 of 1 item."); }));

    settled(loop, 10);

    OUGHT(stdfs::exists(where / ".twa" / "history" / "00000001.json"));
    OUGHT(!stdfs::exists(where / ".twa" / "history" / "00000002.json"));
    OUGHT(stdfs::exists(where / "Heat (1995)" / "Heat (1995).mkv"));

    one.modals()->close();
}

// Carrying out with descriptions and posters: after "Carry out", items with an NFO get details,
// and, when the options fetch pictures (metadata.pictures), a poster as well, with no tick in the
// window; then the moves and the NFO files. The message says how many NFO files were made without
// details and how many posters did not come. With pictures off nobody is asked for a poster, and
// the message has nothing to say about them.
TRIAL("Tidy up: execution fetches descriptions and posters, and the message says what was missing") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const auto run = [&settings, &loop](const std::string& name, bool silent, bool posters, bool pictured = false) {
        const stdfs::path where = library_at(name);

        std::ofstream{where / "heat.mkv"} << "wideo";

        Candidate heat = movie("Gorączka", 1995, "949", "Heat");

        heat.poster = "https://image.tmdb.org/t/p/original/heat.jpg";

        const auto source = std::make_shared<Answering>(std::vector<Candidate>{heat});

        source->silent.store(silent);

        settings.set("metadata", "pictures", posters);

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

        OUGHT(turned(loop, *one.left(), where));
        OUGHT(tidied(loop, one).planned);
        OUGHT(approved_here(loop, one));
        OUGHT(pressed(one, U'o'));

        std::string said;

        OUGHT(awaited(loop, [&one, &said] {
            const talcite::Snapshot seen = one.render({{0, 0}, {140, 30}});

            if (!anywhere(seen, "Tidied up 1 of 1 item.")) return false;

            for (int y = 0; y < seen.size().high; ++y) said += read(seen, y) + "\n";

            return true;
        }));

        std::ifstream input{where / "Heat (1995)" / "Heat (1995).nfo", std::ios::binary};

        const std::string nfo{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

        one.modals()->close();


        std::error_code why;

        const bool poster = std::filesystem::exists(where / "Heat (1995)" / "poster.png", why);

        return std::tuple{said, nfo, source->details.load(), poster, source->posters.load()};
    };

    {
        const auto [said, nfo, details, poster, asked] = run("twa-l7-ekran-pelne", false, false);

        SAME(details, 1);
        SAME(asked, 0);
        OUGHT(!poster);
        OUGHT(nfo.find("Michael Mann") != std::string::npos);
        OUGHT(said.find("NFO without source details") == std::string::npos);
        OUGHT(said.find("Posters that did not come") == std::string::npos);
    }

    {
        const auto [said, nfo, details, poster, asked] = run("twa-l7-ekran-braki", true, true);

        SAME(details, 1);
        OUGHT(nfo.find("Gorączka") != std::string::npos);
        OUGHT(nfo.find("Michael Mann") == std::string::npos);
        OUGHT(said.find("NFO without source details: 1") != std::string::npos);
        OUGHT(said.find("Posters that did not come or are not images: 1.") != std::string::npos);
        OUGHT(!poster);
        SAME(asked, 1);
    }

    {
        const auto [said, nfo, details, poster, asked] = run("twa-l7-ekran-plakat", false, true, true);

        OUGHT(poster);
        SAME(asked, 1);
        OUGHT(said.find("Posters that did not come") == std::string::npos);
    }

    settings.reset("metadata", "pictures");
}

// Cancel beside the bar of the run before the descriptions have come: nothing moves, and the
// result talks about the stop, not about NFO without details, because none was made.
TRIAL("Tidy up: Cancel during descriptions carries out nothing") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path where = library_at("twa-l7-ekran-przerwij");

    std::ofstream{where / "heat.mkv"} << "wideo";

    const auto source = std::make_shared<Answering>(std::vector<Candidate>{movie("Gorączka", 1995, "949", "Heat")});

    source->holding.store(true);

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(source)};

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));
    OUGHT(tidied(loop, one).planned);
    OUGHT(approved_here(loop, one));
    OUGHT(pressed(one, U'o'));
    OUGHT(awaited(loop, [&one, &source] {
        return source->parked() == 1 && anywhere(one.render({{0, 0}, {140, 30}}), "Descriptions 1/1");
    }));

    OUGHT(pressed(one, U'x', talcite::ui::Mods{.ctrl = true}));
    OUGHT(pressed(one, U'c'));

    source->released();

    std::string said;

    OUGHT(awaited(loop, [&one, &said] {
        const talcite::Snapshot seen = one.render({{0, 0}, {140, 30}});

        if (!anywhere(seen, "Stopped after 0 of")) return false;

        for (int y = 0; y < seen.size().high; ++y) said += read(seen, y) + "\n";

        return true;
    }));

    OUGHT(said.find("NFO without source details") == std::string::npos);
    OUGHT(std::filesystem::exists(where / "heat.mkv"));

    one.modals()->close();
}

// Carry out closes the plan window, and the run waits its turn in the queue: its word and count
// stand in the hint line with Cancel beside the bar, the panels take keys meanwhile, and the
// library takes no second plan. The result comes in the same plan window, opened again: the list,
// the sentences of the result under it, Undo entry and Close, and Close ends the window.
TRIAL("Tidy up: the run goes in the background, and its result comes in the plan window") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path where = library_at("twa-l7-ekran-wynik");

    std::ofstream{where / "heat.mkv"} << "wideo";

    const auto source = std::make_shared<Answering>(std::vector<Candidate>{movie("Gorączka", 1995, "949", "Heat")});

    source->holding.store(true);

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(source)};

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));
    OUGHT(tidied(loop, one).planned);

    const auto* window = dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current());

    OUGHT(window != nullptr);
    OUGHT(approved_here(loop, one));
    OUGHT(pressed(one, U'o'));
    OUGHT(one.modals()->current() == nullptr);
    OUGHT(awaited(loop, [&one, &source] {
        return source->parked() == 1 && anywhere(one.render({{0, 0}, {140, 30}}), "Descriptions 1/1");
    }));

    OUGHT(anywhere(one.render({{0, 0}, {140, 30}}), "[Cancel]"));

    one.left()->table()->which(0);

    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(one.left()->table()->which() == std::optional<std::size_t>{1});

    // A library with a plan under way takes no second one: a plan counted now would be stale once
    // the first one has run. Tidy up and Undo say so in the hint line, and nothing opens.
    OUGHT(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    OUGHT(anywhere(one.render({{0, 0}, {140, 30}}), "twa-l7-ekran-wynik is being tidied up already."));
    OUGHT(pressed(one, U'z', talcite::ui::Mods{.ctrl = true}));
    OUGHT(anywhere(one.render({{0, 0}, {140, 30}}), "twa-l7-ekran-wynik is being tidied up already."));
    OUGHT(one.modals()->current() == nullptr);

    source->released();

    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {140, 30}}), "Tidied up 1 of 1 item."); }));

    const talcite::Snapshot shown = one.render({{0, 0}, {140, 30}});

    OUGHT(one.modals()->current() == window);
    OUGHT(anywhere(shown, "Gorączka"));
    OUGHT(!anywhere(shown, "Descriptions 1/1"));
    OUGHT(button(*one.modals()->current(), "Carry out") == nullptr);
    OUGHT(button(*one.modals()->current(), "Undo entry") != nullptr);
    OUGHT(button(*one.modals()->current(), "Close") != nullptr);
    const int closing = line_where(shown, "[< Close >]");

    OUGHT(line_where(shown, "Tidied up 1 of 1 item.") > line_where(shown, "heat.mkv  "));
    OUGHT(line_where(shown, "Tidied up 1 of 1 item.") < closing);
    OUGHT(blank_inside(shown, closing - 1));
    OUGHT(stdfs::exists(where / "Heat (1995)" / "Heat (1995).mkv"));

    OUGHT(pressed(one, U'C'));
    OUGHT(awaited(loop, [&one] { return one.modals()->current() == nullptr; }));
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
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue) override {
        return talcite::ready(std::move(one));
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
// cover from the image source, since the options fetch pictures (metadata.pictures, on by default);
// the message talks about covers that did not come, not about posters.
TRIAL("Tidy up music: a cover by default, and the message talks about covers") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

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

        OUGHT(turned(loop, *one.left(), where));
        OUGHT(tidied(loop, one).planned);
        OUGHT(approved_here(loop, one));
        OUGHT(pressed(one, U'o'));

        std::string said;

        OUGHT(awaited(loop, [&one, &said] {
            const talcite::Snapshot seen = one.render({{0, 0}, {140, 30}});

            if (!anywhere(seen, "Tidied up 1 of 1 item.")) return false;

            for (int y = 0; y < seen.size().high; ++y) said += read(seen, y) + "\n";

            return true;
        }));

        one.modals()->close();


        return std::pair{said, stdfs::exists(where / "Band" / "Album (1999)" / "folder.png", why)};
    };

    {
        const auto [said, covered] = run("twa-l12d-ekran-okladka", true);

        OUGHT(covered);
        OUGHT(said.find("Covers that did not come") == std::string::npos);
    }

    {
        const auto [said, covered] = run("twa-l12d-ekran-bez-okladki", false);

        OUGHT(!covered);
        OUGHT(said.find("Covers that did not come or are not images: 1.") != std::string::npos);
        OUGHT(said.find("Posters") == std::string::npos);
    }
}
