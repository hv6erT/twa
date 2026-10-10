#include "twa/candidatesdialog.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/bytes.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/image.hpp"
#include "talcite/loop.hpp"
#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "talcite/seam.hpp"
#include "talcite/tls.hpp"
#include "twa/codecs.hpp"
#include "twa/panels.hpp"
#include "twa/plan.hpp"
#include "twa/plandialog.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"
#include "twa/source.hpp"

#include "image.hpp"

#include "proving.hpp"
#include "stage.hpp"
#include "xml.hpp"

// Choosing a candidate: the candidates window with details fetched for the cursor and a manual
// search, Enter in the plan window, and a person's choices in the match memory, all on a fake
// source.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

// A TMDB film candidate with a title, year, id and, optionally, an original title.
Candidate movie(std::string title, std::optional<int> year, std::string id, std::string original = {}) {
    Candidate made;

    made.source = "tmdb";
    made.id = std::move(id);
    made.card.identity.title = std::move(title);
    made.card.identity.years.from = year;

    if (!original.empty()) made.card.description.set(Trait::original, original);

    return made;
}

// A fake source: a search returns the list from a table by title (or a trouble), details return a
// card with a director, runtime and outline, and it counts how often details were asked for. The
// details keep the fake alive, because a pool thread may finish them after the trial that did not
// wait for them.
class Listed : public Source, public std::enable_shared_from_this<Listed> {
public:
    // This fake has no posters: every poster request is rejected.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::Promise<talcite::Bytes>{
            [](auto, auto reject) { reject(std::make_exception_ptr(std::runtime_error{"No posters here."})); }};
    }

    // A fake answering searches from the table, or always failing with `trouble` when given.
    explicit Listed(std::map<std::string, std::vector<Candidate>> answers,
                    std::optional<SourceTrouble::Why> trouble = std::nullopt)
        : answers_(std::move(answers)), trouble_(trouble) {}

    // The name the program shows for this source.
    [[nodiscard]] std::string_view name() const override { return "TMDB"; }

    // The id stored with candidates and in the match memory.
    [[nodiscard]] std::string_view id() const override { return "tmdb"; }

    // This fake serves every kind.
    [[nodiscard]] bool suits(Kind) const override { return true; }

    // Records the question and answers with the table's list for the title, or with the trouble.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity wanted, Tongue) override {
        {
            const std::lock_guard<std::mutex> held{guard_};

            asked_.push_back(wanted);
        }

        const auto found = answers_.find(wanted.title);
        std::vector<Candidate> given = found == answers_.end() ? std::vector<Candidate>{} : found->second;

        return talcite::Promise<std::vector<Candidate>>{[given, trouble = trouble_](auto resolve, auto reject) {
            if (trouble) {
                reject(std::make_exception_ptr(SourceTrouble{*trouble, "The fake refuses."}));

                return;
            }

            resolve(given);
        }};
    }

    // The candidate's card with a director, runtime and outline made from its id. While `holding`
    // is set, the answer is parked until `released`.
    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        details.fetch_add(1);

        return talcite::Promise<Card>{[self = shared_from_this(), one](auto resolve, auto) {
            Card made = one.card;

            made.description.set(Trait::director, std::vector<std::string>{"Reżyser " + one.id});
            made.description.set(Trait::runtime, std::chrono::minutes{100 + std::stoi(one.id) % 50});
            made.description.set(Trait::outline, std::string{"Zarys " + one.id + "."});

            {
                const std::lock_guard<std::mutex> held{self->guard_};

                if (self->holding) {
                    self->held_.push_back([resolve, made] { resolve(made); });

                    return;
                }
            }

            resolve(made);
        }};
    }

    // How many detail answers are parked, held back so that an answer can arrive when the cursor is
    // already elsewhere.
    [[nodiscard]] std::size_t parked() const {
        const std::lock_guard<std::mutex> held{guard_};

        return held_.size();
    }

    // Lets all parked detail answers go.
    void released() {
        std::vector<std::function<void()>> going;

        {
            const std::lock_guard<std::mutex> held{guard_};

            going.swap(held_);
        }

        for (auto& one : going) one();
    }

    std::atomic<bool> holding{false};

    // The identities searched for so far, in order.
    [[nodiscard]] std::vector<Identity> asked() const {
        const std::lock_guard<std::mutex> held{guard_};

        return asked_;
    }

    std::atomic<int> details{0};

private:
    std::map<std::string, std::vector<Candidate>> answers_;
    std::optional<SourceTrouble::Why> trouble_;

    mutable std::mutex guard_;
    std::vector<Identity> asked_;
    std::vector<std::function<void()>> held_;
};

// A search over the one source (none when null) in pl-PL with en-US as a fallback.
Search searched(const std::shared_ptr<Source>& one) {
    Search made;

    if (one) made.sources.push_back(talcite::Seam<Source>{one});

    made.tongue = Tongue{"pl-PL", "en-US"};

    return made;
}

// A film identity with a title and an optional year.
Identity identity(std::string title, std::optional<int> year = std::nullopt) {
    Identity made;

    made.kind = Kind::movie;
    made.title = std::move(title);
    made.years.from = year;

    return made;
}

// The candidates ranked against Solaris (2002).
std::vector<Ranked> scored(std::vector<Candidate> given) {
    Recognition ours;

    ours.identity = identity("Solaris", 2002);

    return ranked(ours, std::move(given));
}

// Both Solaris films: 1972 (with the original title Солярис) and 2002.
std::vector<Candidate> solarises() { return {movie("Solaris", 1972, "593", "Солярис"), movie("Solaris", 2002, "2103")}; }

struct Stage : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();

    // A 100×30 root with a modal layer, rendered once.
    Stage() {
        children().add(modals);
        (void)render({{0, 0}, {100, 30}});
    }

    // Renders the whole screen.
    [[nodiscard]] talcite::View seen() { return render({{0, 0}, {100, 30}}); }
};

// The first button with this text in the subtree, or null.
talcite::ui::Button* button(talcite::ui::Node& under, const std::string& text) {
    if (auto* mine = dynamic_cast<talcite::ui::Button*>(&under); mine != nullptr && mine->text() == text) return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Button* found = button(*under.children()[at], text); found != nullptr) return found;

    return nullptr;
}

// Presses a window button that closes the window. The window is held for the press, because
// otherwise the modal layer would release it, button included, in the middle of its own handler;
// in the program the root's key dispatch does this.
void clicked(talcite::ui::Node& window, const std::string& text) {
    const auto kept = window.shared_from_this();

    button(window, text)->pick();
}

// Whether the text appears somewhere on the screen before the wait runs out.
bool shows(talcite::Loop& loop, Stage& stage, const std::string& text) {
    return awaited(loop, [&stage, &text] { return anywhere(stage.seen(), text); });
}

// A 20×8 PNG, the same as the logo in the trials of the About window.
talcite::Bytes png() {
    constexpr unsigned char raw[] = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x14,
        0x00, 0x00, 0x00, 0x08, 0x08, 0x06, 0x00, 0x00, 0x00, 0xf9, 0x9d, 0xdf, 0xed, 0x00, 0x00, 0x00, 0x16, 0x49, 0x44, 0x41,
        0x54, 0x78, 0xda, 0x63, 0xb0, 0xd9, 0x77, 0xf2, 0x3f, 0x35, 0x31, 0xc3, 0x08, 0x34, 0x70, 0x14, 0x50, 0x0c, 0x00, 0x95,
        0xa6, 0xdc, 0xa1, 0x9f, 0x6d, 0x4f, 0xb7, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};

    talcite::Bytes made;

    for (const unsigned char one : raw) made.push_back(std::byte{one});

    return made;
}

// Whether the window holds a thumbnail. A picture is painted with colors the trial root does not
// have, so we ask the node.
bool pictured(talcite::ui::Node& under) {
    if (auto* image = dynamic_cast<talcite::ui::Image*>(&under); image != nullptr && image->held()) return true;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (pictured(*under.children()[at])) return true;

    return false;
}

// A fake with a poster: it returns a PNG (or bytes that are not one) and counts how often it was
// asked for.
class Postered : public Listed {
public:
    // A fake with an empty search table.
    Postered() : Listed({}) {}

    // Counts the request and returns `bytes`, or a TLS refusal when `refusing` is set.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        posters.fetch_add(1);

        return talcite::Promise<talcite::Bytes>{[bytes = bytes, refusing = refusing](auto resolve, auto reject) {
            if (refusing) {
                reject(std::make_exception_ptr(talcite::net::TlsTrouble{*refusing, "Handshake rejected.", "obrazy.test"}));

                return;
            }

            resolve(bytes);
        }};
    }

    std::atomic<int> posters{0};
    talcite::Bytes bytes = png();
    std::optional<talcite::net::TlsTrouble::Why> refusing;
};

}

// The list shows the title, the original, the year and the match; the details of the candidate
// under the cursor arrive lazily (on opening only for the first, after moving down for the second)
// and stay in the window's memory, so moving the cursor back does not ask the source. Enter on the
// list picks, and the answer carries the list, the index and the details that have arrived.
TRIAL("Candidates: the list, details fetched lazily for the cursor, Enter picks") {
    talcite::Loop loop;

    const auto source = std::make_shared<Listed>(std::map<std::string, std::vector<Candidate>>{});

    Stage stage;

    std::vector<Candidate> given = solarises();

    given.push_back(movie("Stalker", 1979, "1398", "Stalker"));

    const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris", 2002), scored(given),
                                                                     searched(source));

    stage.modals->open(window);

    const talcite::View first = stage.seen();

    ought(anywhere(first, "Candidates: Solaris"));
    ought(anywhere(first, "Солярис"));
    ought(anywhere(first, "2002"));
    ought(anywhere(first, "100%"));

    // An original title equal to the title is not repeated in its column.
    const std::string stalker = row(first, "Stalker");

    same(stalker.find("Stalker"), stalker.rfind("Stalker"));

    ought(shows(loop, stage, "Directed by Reżyser 2103"));
    ought(anywhere(stage.seen(), "Sources: TMDB"));
    ought(anywhere(stage.seen(), "Zarys 2103."));
    ought(anywhere(stage.seen(), "103 min"));
    same(source->details.load(), 1);

    ought(pressed(stage, talcite::ui::Code::down));
    ought(shows(loop, stage, "Directed by Reżyser 593"));
    same(source->details.load(), 2);

    ought(pressed(stage, talcite::ui::Code::up));
    ought(anywhere(stage.seen(), "Directed by Reżyser 2103"));

    settled(loop, 10);

    same(source->details.load(), 2);

    ought(pressed(stage, talcite::ui::Code::down));
    ought(pressed(stage, talcite::ui::Code::enter));

    ought(stage.modals->current() == nullptr);

    const std::optional<twa::ui::CandidatesDialog::Answer> answer = window->answer();

    ought(answer.has_value());
    ought(answer->kind == twa::ui::CandidatesDialog::Answer::Kind::picked);
    same(answer->chosen, std::size_t{1});
    same(answer->candidates.size(), std::size_t{3});
    same(answer->candidates[1].candidate.id, std::string{"593"});
    ought(answer->detail.has_value());
    same(answer->detail->card.description.get<std::vector<std::string>>(Trait::director)->front(), std::string{"Reżyser 593"});
}

namespace {

// A second fake source under another name, so that a search over both is a search over two
// sources.
class Elsewhere : public Listed {
public:
    using Listed::Listed;

    // The name the program shows for this source.
    [[nodiscard]] std::string_view name() const override { return "Wikidata"; }

    // The id stored with candidates.
    [[nodiscard]] std::string_view id() const override { return "wikidata"; }
};

// The height of the window's double frame on the screen, from its top edge to its bottom edge.
int framed(const talcite::View& seen) {
    int top = -1;
    int bottom = -1;

    for (int y = 0; y < seen.size().high; ++y) {
        const std::string line = read(seen, y);

        if (line.find("╔") != std::string::npos && top < 0) top = y;
        if (line.find("╚") != std::string::npos) bottom = y;
    }

    return top < 0 || bottom < 0 ? 0 : bottom - top + 1;
}

}

// Widened, as the plan window opens it, the window asks every source at once and joins the
// answers with the list it was given: a candidate already there is not listed twice, the same work
// from another source merges into it, and a new one joins below. The given list can be chosen
// from while the answers are on their way.
TRIAL("Candidates: widened, every source is asked and its answers join the given list") {
    talcite::Loop loop;

    const auto tmdb = std::make_shared<Listed>(std::map<std::string, std::vector<Candidate>>{{"Solaris", solarises()}});

    Candidate wiki = movie("Solaris", 1972, "Q1", "Солярис");

    wiki.source = "wikidata";

    const auto wikidata = std::make_shared<Elsewhere>(std::map<std::string, std::vector<Candidate>>{{"Solaris", {wiki}}});

    Search search = searched(tmdb);

    search.sources.push_back(talcite::Seam<Source>{wikidata});

    Stage stage;

    const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris", 1972), scored({solarises().front()}),
                                                                     search, talcite::Seam<talcite::ImageProvider>{}, true);

    stage.modals->open(window);

    ought(shows(loop, stage, "2002"));

    same(tmdb->asked().size(), std::size_t{1});
    same(wikidata->asked().size(), std::size_t{1});

    ought(pressed(stage, talcite::ui::Code::enter));

    const std::optional<twa::ui::CandidatesDialog::Answer> answer = window->answer();

    ought(answer.has_value());
    same(answer->candidates.size(), std::size_t{2});
    same(answer->candidates.front().candidate.id, std::string{"593"});

    const std::vector<std::string>& also = answer->candidates.front().candidate.also;

    ought(std::find(also.begin(), also.end(), std::string{"wikidata:Q1"}) != also.end());
    same(answer->candidates[1].candidate.id, std::string{"2103"});
}

// The list is as tall as its candidates with the heading: one candidate gets the least of three
// rows and eight get nine, so a lone answer does not stand among empty rows.
TRIAL("Candidates: the list is as tall as its candidates") {
    talcite::Loop loop;

    const auto source = std::make_shared<Listed>(std::map<std::string, std::vector<Candidate>>{});

    Stage alone;

    alone.modals->open(std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris"), scored({solarises().front()}),
                                                                   searched(source)));

    std::vector<Candidate> many;

    for (int at = 0; at < 8; ++at) many.push_back(movie("Solaris", 1960 + at, std::to_string(at)));

    Stage crowded;

    crowded.modals->open(std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris"), scored(many), searched(source)));

    const int short_one = framed(alone.seen());
    const int tall_one = framed(crowded.seen());

    ought(short_one > 0);
    same(tall_one - short_one, 6);
}

// Details that arrive when the cursor already stands on another candidate go to the window's
// memory, not to the screen; the screen tells about the candidate under the cursor.
TRIAL("Candidates: late details do not cover the candidate under the cursor") {
    talcite::Loop loop;

    const auto source = std::make_shared<Listed>(std::map<std::string, std::vector<Candidate>>{});

    source->holding.store(true);

    Stage stage;

    const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris", 2002), scored(solarises()),
                                                                     searched(source));

    stage.modals->open(window);

    ought(awaited(loop, [&source] { return source->parked() == 1; }));

    source->released();

    ought(shows(loop, stage, "Directed by Reżyser 2103"));

    ought(pressed(stage, talcite::ui::Code::down));
    ought(awaited(loop, [&source] { return source->parked() == 1; }));
    ought(anywhere(stage.seen(), "Fetching details..."));

    ought(pressed(stage, talcite::ui::Code::up));
    ought(anywhere(stage.seen(), "Directed by Reżyser 2103"));

    source->released();

    settled(loop, 20);

    ought(anywhere(stage.seen(), "Directed by Reżyser 2103"));
    ought(!anywhere(stage.seen(), "Reżyser 593"));

    // When the cursor comes back, the details are already in the window's memory.
    ought(pressed(stage, talcite::ui::Code::down));
    ought(anywhere(stage.seen(), "Directed by Reżyser 593"));
    same(source->details.load(), 2);
}

// "None of them" gives an answer without a candidate but with the list; Cancel and Esc give no
// answer.
TRIAL("Candidates: None of them, Cancel and Esc") {
    talcite::Loop loop;

    {
        Stage stage;

        const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris"), scored(solarises()), searched({}));

        stage.modals->open(window);
        (void)stage.seen();

        talcite::ui::Button* none = button(*window, "None of them");

        ought(none != nullptr);

        none->pick();

        const std::optional<twa::ui::CandidatesDialog::Answer> answer = window->answer();

        ought(answer.has_value());
        ought(answer->kind == twa::ui::CandidatesDialog::Answer::Kind::none);
        same(answer->candidates.size(), std::size_t{2});
    }

    {
        Stage stage;

        const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris"), scored(solarises()), searched({}));

        stage.modals->open(window);
        (void)stage.seen();

        ought(pressed(stage, talcite::ui::Code::escape));
        ought(stage.modals->current() == nullptr);
        ought(!window->answer().has_value());
    }

    Stage stage;

    const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris"), scored(solarises()), searched({}));

    stage.modals->open(window);
    (void)stage.seen();

    clicked(*window, "Cancel");

    ought(stage.modals->current() == nullptr);
    ought(!window->answer().has_value());
}

// Without sources there is no manual search and no details: only the list and a pick from it. An
// empty list says there are no candidates, and Pick is disabled.
TRIAL("Candidates: without sources only the list, an empty list cannot be picked from") {
    talcite::Loop loop;

    Stage stage;

    const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris"), scored(solarises()), searched({}));

    stage.modals->open(window);

    settled(loop, 5);

    const talcite::View seen = stage.seen();

    ought(!anywhere(seen, "Search another title"));
    ought(button(*window, "Search") == nullptr);
    ought(!anywhere(seen, "Directed by"));
    ought(!anywhere(seen, "Fetching"));
    ought(!anywhere(seen, "does not answer"));

    Stage empty;

    const auto nothing = std::make_shared<twa::ui::CandidatesDialog>(identity("Nic"), std::vector<Ranked>{}, searched({}));

    empty.modals->open(nothing);

    ought(anywhere(empty.seen(), "No candidates — try another title."));
    ought(!button(*nothing, "Pick")->enabled());

    ought(pressed(empty, talcite::ui::Code::enter));
    ought(!nothing->answer().has_value());
}

// A manual search: title and year from the fields, Enter in a field searches, and the list is
// built anew, ranked against what the person is looking for; a pick carries the new list. A year
// that is not a number gets a sentence, and so does a trouble with the source.
TRIAL("Candidates: a manual search with another title and year") {
    talcite::Loop loop;

    const auto source = std::make_shared<Listed>(std::map<std::string, std::vector<Candidate>>{
        {"Stalker", {movie("Stalker", 1979, "1398"), movie("Stalker", 2012, "7")}}});

    Stage stage;

    const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris"), scored(solarises()), searched(source));

    stage.modals->open(window);

    ought(anywhere(stage.seen(), "Search another title:"));

    // Tab from the list to the title field; the field holds the recognized title, which we replace.
    ought(pressed(stage, talcite::ui::Code::tab));

    for (int one = 0; one < 10; ++one) ought(pressed(stage, talcite::ui::Code::backspace));

    typed(stage, "Stalker");

    ought(pressed(stage, talcite::ui::Code::tab));

    typed(stage, "19x9");

    ought(pressed(stage, talcite::ui::Code::enter));
    ought(anywhere(stage.seen(), "The year is a number, for example 1995."));
    ought(source->asked().empty());

    ought(pressed(stage, talcite::ui::Code::backspace));
    ought(pressed(stage, talcite::ui::Code::backspace));
    ought(pressed(stage, talcite::ui::Code::backspace));

    typed(stage, "979");

    ought(pressed(stage, talcite::ui::Code::enter));
    ought(shows(loop, stage, "1398"));

    const std::vector<Identity> asked = source->asked();

    same(asked.size(), std::size_t{1});
    same(asked.front().title, std::string{"Stalker"});
    same(asked.front().years.from, std::optional<int>{1979});
    ought(!anywhere(stage.seen(), "Солярис"));

    clicked(*window, "Pick");

    const std::optional<twa::ui::CandidatesDialog::Answer> answer = window->answer();

    ought(answer.has_value());
    same(answer->candidates.front().candidate.id, std::string{"1398"});
    same(answer->chosen, std::size_t{0});

    // A trouble with the source: a sentence in the status line, and the list stays.
    const auto keyless = std::make_shared<Listed>(std::map<std::string, std::vector<Candidate>>{}, SourceTrouble::Why::keyless);

    Stage other;

    const auto refused = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris"), scored(solarises()), searched(keyless));

    other.modals->open(refused);

    clicked(*refused, "Search");

    ought(shows(loop, other, "Searching the web needs a key"));
    ought(anywhere(other.seen(), "Солярис"));
}

namespace {

// A doubtful film item with low certainty from the file name, its steps into a folder, and the
// candidates ranked against it.
Placement doubtful(std::string from, std::string title, int year, std::vector<Candidate> candidates) {
    Placement made;

    made.from = from;
    made.to = title + " (" + std::to_string(year) + ")";
    made.recognition = Recognition{};
    made.recognition->identity = identity(title, year);
    made.recognition->certainty = Certainty::low;
    made.recognition->evidence = {Evidence::name};
    made.steps = {Made{made.to}, Moved{made.from, made.to / made.from}};
    made.standing = Standing::doubtful;

    Recognition ours = *made.recognition;

    made.candidates = ranked(ours, std::move(candidates));

    return made;
}

struct Planning : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    std::shared_ptr<twa::ui::PlanDialog> window;

    // A 120×30 root with the plan window open over a modal layer.
    Planning(Plan plan, std::optional<Search> search)
        : window(std::make_shared<twa::ui::PlanDialog>(std::move(plan), std::move(search))) {
        children().add(modals);
        (void)render({{0, 0}, {120, 30}});
        modals->open(window);
        (void)render({{0, 0}, {120, 30}});
    }

    // Renders the whole screen.
    [[nodiscard]] talcite::View seen() { return render({{0, 0}, {120, 30}}); }
};

// A Jellyfin film plan with one doubtful item, solaris.mkv, and both Solaris films as candidates.
Plan drawn(const stdfs::path& root) {
    Plan made;

    made.library = Library{root, Layout::jellyfin, Realm::film};
    made.placements = {doubtful("solaris.mkv", "Solaris", 1972, solarises())};

    return made;
}

}

// Enter in the plan window opens the candidates of the item under the cursor; a pick recomputes the
// plan: the item moves to the certain ones and is ticked, the cursor stands on it, and the status
// line says "chosen by hand". `plan()` returns the plan with the pick.
TRIAL("Plan: Enter opens the candidates, a pick moves the item to the certain ones and ticks it") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-wybor-okno");

    std::ofstream{root / "solaris.mkv"} << "x";

    Planning stage{drawn(root), searched({})};

    ought(anywhere(stage.seen(), "To confirm (1)"));
    ought(anywhere(stage.seen(), "Carry out 0"));

    ought(pressed(stage, talcite::ui::Code::enter));

    auto* candidates = dynamic_cast<twa::ui::CandidatesDialog*>(stage.modals->current());

    ought(candidates != nullptr);

    ought(pressed(stage, talcite::ui::Code::down));
    ought(pressed(stage, talcite::ui::Code::enter));

    ought(awaited(loop, [&stage] { return anywhere(stage.seen(), "Certain (1)"); }));

    const talcite::View seen = stage.seen();

    ought(anywhere(seen, "Carry out 1"));
    ought(anywhere(seen, "Solaris (2002) — from TMDB, chosen by hand"));
    ought(!anywhere(seen, "To confirm"));

    const Placement& one = stage.window->plan().placements.front();

    same(one.chosen, std::optional<std::size_t>{1});
    ought(one.confirmed);
}

// "None of them" leaves the item with the recognition from disk and the ticks as they were; the
// status line says that the person rejected the candidates.
TRIAL("Plan: None of them leaves the item, and the status line says so") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-wybor-okno-zaden");

    std::ofstream{root / "solaris.mkv"} << "x";

    Planning stage{drawn(root), searched({})};

    ought(pressed(stage, U' '));
    ought(anywhere(stage.seen(), "Carry out 1"));

    ought(pressed(stage, talcite::ui::Code::enter));

    auto* candidates = dynamic_cast<twa::ui::CandidatesDialog*>(stage.modals->current());

    ought(candidates != nullptr);

    clicked(*candidates, "None of them");

    ought(awaited(loop, [&stage] { return stage.window->plan().placements.front().confirmed; }));

    const talcite::View seen = stage.seen();

    ought(anywhere(seen, "To confirm (1)"));
    ought(anywhere(seen, "Carry out 1"));
    ought(anywhere(seen, "none of the candidates from TMDB — chosen by hand"));
    ought(!stage.window->plan().placements.front().chosen.has_value());
}

// A pick rearranges the sections, and the cursor follows the item it concerned: the status line
// tells about it. An item whose new target is taken goes to the clashes and is not ticked, since
// there is nothing to carry out.
TRIAL("Plan: the cursor follows the picked item, and a clash is not ticked") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-wybor-okno-kursor");

    std::ofstream{root / "solaris.mkv"} << "x";
    std::ofstream{root / "heat.mkv"} << "x";

    Plan plan = drawn(root);

    Placement heat = doubtful("heat.mkv", "Heat", 1995, {});

    heat.standing = Standing::certain;
    heat.recognition->certainty = Certainty::high;

    plan.placements.insert(plan.placements.begin(), heat);

    {
        Planning stage{plan, searched({})};

        ought(pressed(stage, talcite::ui::Code::down));
        ought(anywhere(stage.seen(), "Solaris (1972) · recognized from the file name, certainty low"));
        ought(pressed(stage, talcite::ui::Code::enter));
        ought(pressed(stage, talcite::ui::Code::down));
        ought(pressed(stage, talcite::ui::Code::enter));

        ought(awaited(loop, [&stage] { return anywhere(stage.seen(), "Certain (2)"); }));
        ought(anywhere(stage.seen(), "Solaris (2002) — from TMDB, chosen by hand"));
        ought(anywhere(stage.seen(), "Carry out 2"));
    }

    // A target taken on disk: a clash, not ticked.
    stdfs::create_directories(root / "Solaris (2002)");
    std::ofstream{root / "Solaris (2002)" / "inny.mkv"} << "y";

    Planning stage{plan, searched({})};

    ought(pressed(stage, talcite::ui::Code::down));
    ought(pressed(stage, talcite::ui::Code::enter));
    ought(pressed(stage, talcite::ui::Code::down));
    ought(pressed(stage, talcite::ui::Code::enter));

    ought(awaited(loop, [&stage] { return anywhere(stage.seen(), "Clashes (1)"); }));
    ought(anywhere(stage.seen(), "Carry out 1"));
}

// A pick from the list of a manual search: the item gets the new list, and the pick points into it.
TRIAL("Plan: a pick after a manual search follows the candidate from the new list") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-wybor-okno-reczny");

    std::ofstream{root / "solaris.mkv"} << "x";

    const auto source = std::make_shared<Listed>(std::map<std::string, std::vector<Candidate>>{
        {"Stalker", {movie("Stalker", 1979, "1398")}}});

    Planning stage{drawn(root), searched(source)};

    ought(pressed(stage, talcite::ui::Code::enter));

    auto* candidates = dynamic_cast<twa::ui::CandidatesDialog*>(stage.modals->current());

    ought(candidates != nullptr);
    ought(pressed(stage, talcite::ui::Code::tab));

    for (int one = 0; one < 10; ++one) ought(pressed(stage, talcite::ui::Code::backspace));

    typed(stage, "Stalker");

    ought(pressed(stage, talcite::ui::Code::enter));
    ought(awaited(loop, [&stage] { return anywhere(stage.seen(), "1398"); }));

    clicked(*candidates, "Pick");

    ought(awaited(loop, [&stage] { return stage.window->plan().placements.front().confirmed; }));

    const Placement& one = stage.window->plan().placements.front();

    same(one.candidates.size(), std::size_t{1});
    same(one.candidates.front().candidate.id, std::string{"1398"});
    same(one.chosen, std::optional<std::size_t>{0});
    same(talcite::fs::to_string(one.to), std::string{"Stalker (1979)"});
}

// Enter does nothing without a search and in an undo; Cancel in the candidates window leaves the
// plan as it was.
TRIAL("Plan: Enter does nothing without a search or in an undo, Cancel leaves the plan") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-wybor-okno-nic");

    {
        Planning stage{drawn(root), std::nullopt};

        ought(pressed(stage, talcite::ui::Code::enter));
        ought(dynamic_cast<twa::ui::PlanDialog*>(stage.modals->current()) != nullptr);
    }

    {
        Plan undo = drawn(root);

        undo.cause = Cause::undo;

        Planning stage{undo, searched({})};

        ought(pressed(stage, talcite::ui::Code::enter));
        ought(dynamic_cast<twa::ui::PlanDialog*>(stage.modals->current()) != nullptr);
    }

    Planning stage{drawn(root), searched({})};

    ought(pressed(stage, talcite::ui::Code::enter));
    ought(pressed(stage, talcite::ui::Code::escape));

    settled(loop, 10);

    ought(dynamic_cast<twa::ui::PlanDialog*>(stage.modals->current()) != nullptr);
    ought(!stage.window->plan().placements.front().confirmed);
    ought(anywhere(stage.seen(), "To confirm (1)"));
}

namespace {

// The content of the library's match memory, .twa/matches.json; empty when there is none.
std::string remembered(const stdfs::path& root) {
    std::ifstream input{root / ".twa" / "matches.json", std::ios::binary};

    return std::string{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

// Waits until the settings file holds the libraries, that is, until the settings have been saved.
bool stored(talcite::Loop& loop, const twa::Settings& settings) {
    return awaited(loop, [&settings] {
        std::ifstream input{settings.where(), std::ios::binary};

        const std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

        return text.find("\"libraries\"") != std::string::npos;
    });
}

}

// A person's choices go to the match memory before execution: a pick in the plan window, then
// "Carry out"; the memory has the pick under the path from before the execution, while the file
// already stands under its new name. Cancel saves nothing.
TRIAL("Tidy up: a person's pick goes to the match memory before execution, Cancel saves nothing") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-wybor-pamiec-okno");

    std::ofstream{where / "solaris.mkv"} << "wideo";
    std::ofstream{where / "heat.mkv"} << "wideo";

    const auto source = std::make_shared<Listed>(std::map<std::string, std::vector<Candidate>>{
        {"solaris", solarises()}, {"heat", {movie("Gorączka", 1995, "949", "Heat")}}});

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()},
                        {talcite::Seam<Source>{source}}};

    one.visit(one.left(), where);

    ought(awaited(loop, [&one, &where] { return one.left()->where() == where && !one.left()->entries().empty() && !one.left()->shelving(); }));

    (void)one.render({{0, 0}, {120, 30}});

    const auto planned = [&loop, &one] {
        ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));

        return awaited(loop, [&one] { return dynamic_cast<twa::ui::PlanDialog*>(one.modals()->current()) != nullptr; });
    };

    // Cancel: there was a pick, but the memory does not get it.
    ought(planned());

    const auto pick = [&loop, &one] {
        // The first item is certain (the Heat candidate settles it), with the cursor on it; below
        // it, to be confirmed, is Solaris, and the first on its list is Solaris from 1972.
        ought(pressed(one, talcite::ui::Code::down));
        ought(pressed(one, talcite::ui::Code::enter));
        ought(dynamic_cast<twa::ui::CandidatesDialog*>(one.modals()->current()) != nullptr);
        ought(pressed(one, talcite::ui::Code::enter));

        return awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {120, 30}}), "Certain (2)"); });
    };

    ought(pick());

    clicked(*one.modals()->current(), "Cancel");

    settled(loop, 20);

    ought(remembered(where).find("\"chosen\"") == std::string::npos);

    // Carry out: the pick is in the memory under the old path, the files already under new names.
    ought(planned());
    ought(pick());
    ought(pressed(one, U'o'));

    // The name on disk follows the candidate's original title.
    ought(awaited(loop, [&where] {
        return stdfs::exists(where / talcite::fs::from_string("Солярис (1972)") / talcite::fs::from_string("Солярис (1972).mkv"));
    }));

    const std::string written = remembered(where);

    ought(written.find("\"solaris.mkv\"") != std::string::npos);
    ought(written.find("\"chosen\": \"tmdb:593\"") != std::string::npos);

    one.modals()->close();

    ought(stored(loop, settings));
}

// "None of them" on an item that is not carried out also reaches the memory: the memory gets the
// whole plan with the person's decisions, not only the ticked items.
TRIAL("Tidy up: None of them on an unticked item goes to the match memory") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-wybor-pamiec-zaden");

    std::ofstream{where / "solaris.mkv"} << "wideo";
    std::ofstream{where / "heat.mkv"} << "wideo";

    const auto source = std::make_shared<Listed>(std::map<std::string, std::vector<Candidate>>{
        {"solaris", solarises()}, {"heat", {movie("Gorączka", 1995, "949", "Heat")}}});

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()},
                        {talcite::Seam<Source>{source}}};

    one.visit(one.left(), where);

    ought(awaited(loop, [&one, &where] { return one.left()->where() == where && !one.left()->entries().empty() && !one.left()->shelving(); }));

    (void)one.render({{0, 0}, {120, 30}});

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::PlanDialog*>(one.modals()->current()) != nullptr; }));

    ought(pressed(one, talcite::ui::Code::down));
    ought(pressed(one, talcite::ui::Code::enter));

    auto* candidates = dynamic_cast<twa::ui::CandidatesDialog*>(one.modals()->current());

    ought(candidates != nullptr);

    clicked(*candidates, "None of them");

    ought(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {120, 30}}), "none of the candidates"); }));
    ought(anywhere(one.render({{0, 0}, {120, 30}}), "Carry out 1"));

    ought(pressed(one, U'o'));

    ought(awaited(loop, [&where] { return stdfs::exists(where / "Heat (1995)" / "Heat (1995).mkv"); }));

    const std::string written = remembered(where);

    ought(written.find("\"solaris.mkv\"") != std::string::npos);
    ought(written.find("\"chosen\": \"\"") != std::string::npos);

    one.modals()->close();

    ought(stored(loop, settings));
}

// An unknown item searches by its name on disk without the extension.
TRIAL("Plan: an unknown item searches by the file name without the extension") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-wybor-okno-nieznana");

    Plan plan;

    plan.library = Library{root, Layout::jellyfin, Realm::film};

    Placement stranger;

    stranger.from = "Nieznany.Film.mkv";
    stranger.standing = Standing::unknown;

    plan.placements = {stranger};

    Planning stage{plan, searched({})};

    ought(pressed(stage, talcite::ui::Code::enter));
    ought(dynamic_cast<twa::ui::CandidatesDialog*>(stage.modals->current()) != nullptr);
    ought(anywhere(stage.seen(), "Candidates: Nieznany.Film"));
    ought(row(stage.seen(), "Candidates:").find(".mkv") == std::string::npos);
}

// NFO and posters in the plan window: an item following a candidate shows the new NFO as a row,
// and the status line says the NFO will be created. The "Posters for the ticked" box appears when
// tidying with sources and some candidate has a poster; when ticked, it gives a poster to the
// ticked items whose candidate has one.
TRIAL("Plan: a new NFO as a row and in the status line, posters for the ticked on request") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-wybor-okno-nfo");

    std::ofstream{root / "solaris.mkv"} << "x";

    Plan plan = drawn(root);

    for (Ranked& one : plan.placements.front().candidates) one.candidate.poster = "https://obraz/" + one.candidate.id + ".jpg";

    const auto source = std::make_shared<Listed>(std::map<std::string, std::vector<Candidate>>{});

    const auto picked = [&loop, &plan, &source](bool posters) {
        Planning stage{plan, searched(source)};

        ought(anywhere(stage.seen(), "Posters for the ticked"));

        ought(pressed(stage, talcite::ui::Code::enter));
        ought(pressed(stage, talcite::ui::Code::down));
        ought(pressed(stage, talcite::ui::Code::enter));

        ought(awaited(loop, [&stage] { return anywhere(stage.seen(), "Certain (1)"); }));

        const talcite::View seen = stage.seen();

        // The new NFO is the item's second row: under "+1", and once expanded only on the right.
        ought(anywhere(seen, "+1"));
        ought(pressed(stage, talcite::ui::Code::right));
        ought(anywhere(stage.seen(), native("Solaris (2002)/Solaris (2002).nfo")));
        ought(row(stage.seen(), native("Solaris (2002)/Solaris (2002).nfo")).find("solaris") == std::string::npos);
        ought(anywhere(seen, "new NFO: Solaris (2002).nfo"));

        if (posters) ought(pressed(stage, U'P'));

        const auto kept = stage.window->shared_from_this();

        ought(pressed(stage, U'o'));

        const std::optional<Plan> chosen = stage.window->chosen();

        ought(chosen.has_value());

        return chosen->placements.front().pictured;
    };

    ought(!picked(false));
    ought(picked(true));

    // Without sources and in an undo there is no box, and neither is there when no candidate has a
    // poster.
    Planning blind{plan, searched({})};

    ought(!anywhere(blind.seen(), "Posters for the ticked"));

    Plan back = plan;

    back.cause = Cause::undo;

    Planning undoing{back, searched(source)};

    ought(!anywhere(undoing.seen(), "Posters for the ticked"));

    Planning bare{drawn(root), searched(source)};

    ought(!anywhere(bare.seen(), "Posters for the ticked"));
}

// NFO rows in the plan window: an item whose only step is a new NFO stands with a first row that
// "stays", and under it the new NFO on the right. An NFO being completed has no row, since it
// already stands as a companion file or in the folder; the status line tells about it.
TRIAL("Plan: an item with only an NFO stands as a row, an NFO being completed has no row") {
    const stdfs::path root = nooked("twa-wybor-okno-samo-nfo");

    const auto placed = [](std::string from, bool fresh) {
        Placement made;

        made.from = from;
        made.to = from;
        made.recognition = Recognition{};
        made.recognition->identity = identity("Heat", 1995);
        made.recognition->certainty = Certainty::high;
        made.steps = {Wrote{made.to / "Heat (1995).nfo", fresh}};
        made.standing = Standing::certain;

        return made;
    };

    Plan plan;

    plan.library = Library{root, Layout::jellyfin, Realm::film};
    plan.placements = {placed("Heat (1995)", true), placed("Zodiac (2007)", false)};

    Planning stage{plan, std::nullopt};

    ought(pressed(stage, talcite::ui::Code::right));

    const talcite::View seen = stage.seen();

    // The item's first row has it on both sides; on the left it stands with a check box.
    const std::string first = row(seen, "[x] Heat (1995)");

    ought(first.find("Heat (1995)", first.find("Heat (1995)") + 1) != std::string::npos);
    ought(anywhere(seen, native("Heat (1995)/Heat (1995).nfo")));
    ought(!anywhere(seen, native("Zodiac (2007)/Heat (1995).nfo")));
    ought(!anywhere(seen, "+1"));
}

// A poster on request: the "Poster" button fetches the poster of the candidate under the cursor,
// checks it and puts a thumbnail next to the details; the second time the window asks its memory,
// not the source. A candidate without a poster says so in a sentence, and a file that is not a
// picture ends with a sentence about the trouble and no thumbnail. Without a decoder there is no
// button.
TRIAL("Candidates: a poster on request, from the window's memory, no button without a decoder") {
    talcite::Loop loop;

    const auto source = std::make_shared<Postered>();

    std::vector<Candidate> given = solarises();

    given[0].poster = "https://obrazy/solaris.jpg";

    const talcite::Seam<talcite::ImageProvider> images{talcite::adapters::stb::provider()};

    {
        Stage stage;

        const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris"), scored(given),
                                                                        searched(source), images);

        stage.modals->open(window);

        // The candidate with a poster stands where the ranking put it.
        const bool first = !scored(given).front().candidate.poster.empty();

        if (!first) ought(pressed(stage, talcite::ui::Code::down));

        ought(button(*window, "Poster") != nullptr);
        ought(!pictured(*window));

        button(*window, "Poster")->pick();

        ought(awaited(loop, [&source, &window] { return source->posters.load() == 1 && pictured(*window); }));

        button(*window, "Poster")->pick();
        settled(loop);

        same(source->posters.load(), 1);

        ought(pressed(stage, first ? talcite::ui::Code::down : talcite::ui::Code::up));

        button(*window, "Poster")->pick();

        ought(shows(loop, stage, "This candidate has no poster."));
        ought(!pictured(*window));
        same(source->posters.load(), 1);
    }

    {
        Stage stage;

        source->bytes = talcite::bytes(std::string{"to nie obraz"});

        const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris"), scored({given[0]}),
                                                                        searched(source), images);

        stage.modals->open(window);

        button(*window, "Poster")->pick();

        ought(shows(loop, stage, "The poster cannot be shown: the file is not a picture."));
        ought(!pictured(*window));
    }

    Stage stage;

    const auto window =
        std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris"), scored(given), searched(source));

    stage.modals->open(window);

    ought(button(*window, "Poster") == nullptr);
}

// A poster whose server refused the handshake with a reason is a trouble with the source, not a
// file that is not a picture: the window names the server.
TRIAL("Candidates: a handshake refusal for a poster names the server") {
    talcite::Loop loop;

    const auto source = std::make_shared<Postered>();

    source->refusing = talcite::net::TlsTrouble::Why::misnamed;

    std::vector<Candidate> given = solarises();

    given[0].poster = "https://obrazy.test/solaris.jpg";

    const talcite::Seam<talcite::ImageProvider> images{talcite::adapters::stb::provider()};

    Stage stage;

    const auto window =
        std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris"), scored({given[0]}), searched(source), images);

    stage.modals->open(window);

    button(*window, "Poster")->pick();

    ought(shows(loop, stage, "does not belong to obrazy.test"));
    ought(!pictured(*window));
}
