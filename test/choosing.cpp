#include "twa/candidatesdialog.hpp"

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
#include <utility>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/bytes.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/image.hpp"
#include "talcite/loop.hpp"
#include "talcite/menu.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "talcite/seam.hpp"
#include "talcite/tls.hpp"
#include "twa/codecs.hpp"
#include "twa/identitydialog.hpp"
#include "twa/panels.hpp"
#include "twa/plan.hpp"
#include "twa/reviewdialog.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"
#include "twa/source.hpp"

#include "approvals.hpp"
#include "image.hpp"

#include "proving.hpp"
#include "stage.hpp"
#include "xml.hpp"

// Choosing a candidate: the candidates window of the card with details fetched for the cursor and a
// manual search, the choices in the plan window's list, and a person's choices in the match memory,
// all on a fake source.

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
class Listed : public Source {
public:
    // This fake has no posters: every poster request is rejected.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::failed<talcite::Bytes>(std::make_exception_ptr(std::runtime_error{"No posters here."}));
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

        return talcite::run(talcite::io(), [given, trouble = trouble_]() -> std::vector<Candidate> {
            if (trouble) {
                throw SourceTrouble{*trouble, "The fake refuses."};
            }

            return given;
        });
    }

    // The candidate's card with a director, runtime and outline made from its id. While `holding`
    // is set, the answer is parked until `released`.
    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        details.fetch_add(1);

        Card made = one.card;

        made.description.set(Trait::director, std::vector<std::string>{"Reżyser " + one.id});
        made.description.set(Trait::runtime, std::chrono::minutes{100 + std::stoi(one.id) % 50});
        made.description.set(Trait::outline, std::string{"Zarys " + one.id + "."});

        if (!holding) return talcite::ready(std::move(made));

        auto [later, settle] = talcite::promised<Card>();

        const std::lock_guard<std::mutex> held{guard_};

        held_.push_back(Parked{std::move(made), std::move(settle)});

        return std::move(later);
    }

    // How many detail answers are parked, held back so that an answer can arrive when the cursor is
    // already elsewhere.
    [[nodiscard]] std::size_t parked() const {
        const std::lock_guard<std::mutex> held{guard_};

        return held_.size();
    }

    // Lets all parked detail answers go.
    void released() {
        std::vector<Parked> going;

        {
            const std::lock_guard<std::mutex> held{guard_};

            going.swap(held_);
        }

        for (Parked& one : going) (void)one.settle.value(std::move(one.card));
    }

    std::atomic<bool> holding{false};

    // The identities searched for so far, in order.
    [[nodiscard]] std::vector<Identity> asked() const {
        const std::lock_guard<std::mutex> held{guard_};

        return asked_;
    }

    std::atomic<int> details{0};

private:
    // A detail answer held back, with the settle of its promise.
    struct Parked {
        Card card;
        talcite::Settle<Card> settle;
    };

    std::map<std::string, std::vector<Candidate>> answers_;
    std::optional<SourceTrouble::Why> trouble_;

    mutable std::mutex guard_;
    std::vector<Identity> asked_;
    std::vector<Parked> held_;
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

        return talcite::run(talcite::io(), [bytes = bytes, refusing = refusing]() -> talcite::Bytes {
            if (refusing) {
                throw talcite::net::TlsTrouble{*refusing, "Handshake rejected.", "obrazy.test"};
            }

            return bytes;
        });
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
    ought(row(first, "2002").find("high") != std::string::npos);
    ought(!anywhere(first, "%"));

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

// The list is as tall as its candidates with the heading: one candidate gets the least of three
// rows and eight get nine, so a lone answer does not stand among empty rows. Without sources the
// window has less under the list, and the list is not cut for a search row that is not there.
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

    // Without sources there is no search under the list, and the list still shows all eight.
    Stage bare;

    bare.modals->open(std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris"), scored(many), searched({})));

    for (int at = 0; at < 8; ++at) ought(anywhere(bare.seen(), std::to_string(1960 + at)));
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

    ought(anywhere(empty.seen(), "No candidates for this title."));
    ought(!button(*nothing, "Pick")->enabled());

    ought(pressed(empty, talcite::ui::Code::enter));
    ought(!nothing->answer().has_value());
}

// Offers stand under the candidates, and the one under the cursor tells in place of the details
// what it does; Enter on it answers with the offer's index. With offers there is no "None of them"
// button, and Pick works even without candidates, since an offer can be picked.
TRIAL("Candidates: offers under the candidates, their words in place of the details, Enter takes one") {
    talcite::Loop loop;

    {
        Stage stage;

        const std::vector<twa::ui::CandidatesDialog::Offer> offers{{"Keep the guess", "The item stays as recognized."},
                                                                  {"Describe by hand", "A form for the whole description."}};

        const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris"), scored(solarises()), searched({}),
                                                                         talcite::Seam<talcite::ImageProvider>{}, offers);

        stage.modals->open(window);

        const talcite::View seen = stage.seen();

        ought(anywhere(seen, "Солярис"));
        ought(anywhere(seen, "Keep the guess"));
        ought(anywhere(seen, "Describe by hand"));
        ought(button(*window, "None of them") == nullptr);
        ought(!anywhere(seen, "The item stays as recognized."));

        ought(pressed(stage, talcite::ui::Code::down));
        ought(pressed(stage, talcite::ui::Code::down));
        ought(anywhere(stage.seen(), "The item stays as recognized."));

        ought(pressed(stage, talcite::ui::Code::down));
        ought(anywhere(stage.seen(), "A form for the whole description."));
        ought(!anywhere(stage.seen(), "The item stays as recognized."));

        ought(pressed(stage, talcite::ui::Code::enter));
        ought(stage.modals->current() == nullptr);

        const std::optional<twa::ui::CandidatesDialog::Answer> answer = window->answer();

        ought(answer.has_value());
        ought(answer->kind == twa::ui::CandidatesDialog::Answer::Kind::offered);
        same(answer->chosen, std::size_t{1});
        same(answer->candidates.size(), std::size_t{2});
    }

    Stage stage;

    const auto window = std::make_shared<twa::ui::CandidatesDialog>(
        identity("Nic"), std::vector<Ranked>{}, searched({}), talcite::Seam<talcite::ImageProvider>{},
        std::vector<twa::ui::CandidatesDialog::Offer>{{"Describe by hand", "A form for the whole description."}});

    stage.modals->open(window);

    ought(anywhere(stage.seen(), "A form for the whole description."));
    ought(button(*window, "Pick")->enabled());

    clicked(*window, "Pick");

    const std::optional<twa::ui::CandidatesDialog::Answer> answer = window->answer();

    ought(answer.has_value());
    ought(answer->kind == twa::ui::CandidatesDialog::Answer::Kind::offered);
    same(answer->chosen, std::size_t{0});
    ought(answer->candidates.empty());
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

// Waits until the settings file holds the libraries, that is, until the settings have been saved.
bool stored(talcite::Loop& loop, const twa::Settings& settings) {
    return awaited(loop, [&settings] {
        std::ifstream input{settings.where(), std::ios::binary};

        const std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

        return text.find("\"libraries\"") != std::string::npos;
    });
}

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

namespace {

// Moves the cursor of the left panel to the entry at `where`, from the top down; false when it is
// not there.
bool pointed_at(twa::ui::Panels& one, const stdfs::path& where) {
    (void)pressed(one, talcite::ui::Code::home);

    for (int at = 0; at < 20; ++at) {
        const talcite::fs::Entry* held = one.left()->current();

        if (held != nullptr && held->where == where) return true;

        (void)pressed(one, talcite::ui::Code::down);
    }

    return false;
}

// Picks Recognize as... in the Command menu, the item after Card....
void recognize_picked(twa::ui::Panels& one) {
    auto* wanted = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[2]->children()[3].get());

    ought(wanted != nullptr);

    if (wanted == nullptr) return;

    same(wanted->text(), std::string{"Recognize as..."});

    wanted->pick();
}

}

// Command → Recognize as... in the panels says what the item under the cursor is: a small window
// asks for the title, the kind and the year, refuses an empty title and a year that is not a
// number, and the plan window then holds that one item following the entry, decided and ticked,
// with the rest of the library left alone. Carry out takes it to its place with an NFO of what was
// entered, and the ledger keeps the approval.
TRIAL("Recognize as: the item under the cursor follows what was entered, alone in its plan") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-rozpoznaj-jako");

    std::ofstream{where / "nagranie.mkv"} << "wideo";
    std::ofstream{where / "Alien.1979.mkv"} << "wideo";

    founded(Library{where, Layout::jellyfin, Realm::film}, twa::codecs::json()).get();

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, {}};

    one.visit(one.left(), where);

    ought(awaited(loop, [&one, &where] { return one.left()->where() == where && !one.left()->entries().empty() && !one.left()->shelving(); }));

    (void)one.render({{0, 0}, {120, 30}});

    ought(pointed_at(one, where / "nagranie.mkv"));

    recognize_picked(one);

    ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::IdentityDialog*>(one.modals()->current()) != nullptr; }));

    const talcite::View asked = one.render({{0, 0}, {120, 30}});

    ought(anywhere(asked, "Recognize as"));
    ought(anywhere(asked, "nagranie.mkv"));
    ought(anywhere(asked, "Title:"));
    ought(anywhere(asked, "Movie"));
    ought(!anywhere(asked, "Artist:"));

    // The title as it is known goes; without one, OK says so and the window stays.
    for (int at = 0; at < 20; ++at) (void)pressed(one, talcite::ui::Code::backspace);

    ought(pressed(one, talcite::ui::Code::enter));
    ought(dynamic_cast<twa::ui::IdentityDialog*>(one.modals()->current()) != nullptr);
    ought(anywhere(one.render({{0, 0}, {120, 30}}), "The title cannot be empty."));

    typed(one, "Wesele");

    // Tab goes to the kind, which stays a film, and on to the year, which must be a number.
    ought(pressed(one, talcite::ui::Code::tab));
    ought(pressed(one, talcite::ui::Code::tab));

    typed(one, "dwa");

    ought(pressed(one, talcite::ui::Code::enter));
    ought(dynamic_cast<twa::ui::IdentityDialog*>(one.modals()->current()) != nullptr);
    ought(anywhere(one.render({{0, 0}, {120, 30}}), "The year is a number, for example 1995."));

    for (int at = 0; at < 6; ++at) (void)pressed(one, talcite::ui::Code::backspace);

    typed(one, "2004");

    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()) != nullptr; }));

    const auto* plan = dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current());

    ought(plan != nullptr);

    if (plan == nullptr) return;

    same(plan->plan().placements.size(), std::size_t{1});

    const talcite::View shown = one.render({{0, 0}, {120, 30}});

    ought(anywhere(shown, "Carry out 1"));
    ought(row(shown, "[x]").find("nagranie.mkv") != std::string::npos);
    ought(row(shown, "[x]").find("Wesele (2004) · decided") != std::string::npos);

    const Placement& placed = plan->plan().placements.front();

    ought(placed.chosen.has_value() && *placed.chosen < placed.candidates.size());

    if (placed.chosen && *placed.chosen < placed.candidates.size()) {
        const Candidate& taken = placed.candidates[*placed.chosen].candidate;

        ought(handmade(taken));
        same(taken.card.identity.title, std::string{"Wesele"});
        ought(taken.card.identity.years.from == std::optional<int>{2004});
        ought(taken.card.identity.kind == Kind::movie);
    }

    ought(pressed(one, U'o'));
    ought(awaited(loop, [&where] { return stdfs::exists(where / "Wesele (2004)" / "Wesele (2004).mkv"); }));
    ought(awaited(loop, [&where] { return stdfs::exists(where / "Wesele (2004)" / "Wesele (2004).nfo"); }));
    ought(stdfs::exists(where / "Alien.1979.mkv"));

    ought(awaited(loop, [&where] { return ledgered(where, twa::codecs::json()).whole.approvals.size() == 1; }));

    one.modals()->close();
}

// Recognize as... in a music library asks for the artist instead of the kind, and an artist's
// folder with one album in it stands for that album, which the window names. A folder with several
// films names none of them, a file the plan does not place says there is nothing to recognize, an
// identical copy says what it copies, a film's video stands for its film, and outside a library the
// hint line says where the command works. The card of an entry at the root that is no item says how
// to recognize it, by the names of the menu.
TRIAL("Recognize as: an album with its artist, several or no items, outside a library, and the card's hint") {
    twa::Settings settings;

    talcite::Loop loop;

    {
        const stdfs::path where = nooked("twa-rozpoznaj-album");

        std::error_code why;

        stdfs::create_directories(where / "Band" / "album", why);

        std::ofstream{where / "Band" / "album" / "1 - Song.flac"} << "x";

        founded(Library{where, Layout::jellyfin, Realm::music}, twa::codecs::json()).get();

        twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, {}};

        one.visit(one.left(), where);

        ought(awaited(loop, [&one, &where] { return one.left()->where() == where && !one.left()->entries().empty() && !one.left()->shelving(); }));

        (void)one.render({{0, 0}, {120, 30}});

        ought(pointed_at(one, where / "Band"));

        recognize_picked(one);

        ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::IdentityDialog*>(one.modals()->current()) != nullptr; }));

        const talcite::View asked = one.render({{0, 0}, {120, 30}});

        ought(anywhere(asked, native("Band/album")));
        ought(anywhere(asked, "Artist:"));
        ought(!anywhere(asked, "Kind:"));

        for (int at = 0; at < 20; ++at) (void)pressed(one, talcite::ui::Code::backspace);

        typed(one, "Nagrania");

        ought(pressed(one, talcite::ui::Code::tab));

        for (int at = 0; at < 20; ++at) (void)pressed(one, talcite::ui::Code::backspace);

        typed(one, "Czesław Niemen");

        ought(pressed(one, talcite::ui::Code::enter));
        ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()) != nullptr; }));

        if (const auto* plan = dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()); plan != nullptr) {
            same(plan->plan().placements.size(), std::size_t{1});

            const Placement& placed = plan->plan().placements.front();

            same(placed.from, stdfs::path{"Band"} / "album");

            if (placed.chosen && *placed.chosen < placed.candidates.size()) {
                const Candidate& taken = placed.candidates[*placed.chosen].candidate;

                ought(taken.card.identity.kind == Kind::album);
                same(taken.card.identity.by, std::string{"Czesław Niemen"});
                same(taken.card.identity.title, std::string{"Nagrania"});
            } else {
                ought(false);
            }
        }

        one.modals()->close();
    }

    {
        const stdfs::path where = nooked("twa-rozpoznaj-paczka");

        std::error_code why;

        stdfs::create_directories(where / "Paczka", why);
        stdfs::create_directories(where / "Puste", why);

        std::ofstream{where / "Paczka" / "Alien (1979).mkv"} << "wideo";
        std::ofstream{where / "Paczka" / "Heat (1995).mkv"} << "wideo";
        std::ofstream{where / "Puste" / "opis.txt"} << "tekst";
        std::ofstream{where / "opis.txt"} << "tekst";

        const std::string heat(1u << 20, 'h');

        stdfs::create_directories(where / "Heat (1995)" / "Extras", why);
        std::ofstream{where / "Heat (1995)" / "Heat (1995).mkv", std::ios::binary} << heat;
        std::ofstream{where / "heat.1995.mkv", std::ios::binary} << heat;

        founded(Library{where, Layout::jellyfin, Realm::film}, twa::codecs::json()).get();

        twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, {}};

        one.visit(one.left(), where);

        ought(awaited(loop, [&one, &where] { return one.left()->where() == where && !one.left()->entries().empty() && !one.left()->shelving(); }));

        (void)one.render({{0, 0}, {120, 30}});

        ought(pointed_at(one, where / "Paczka"));

        recognize_picked(one);

        ought(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {120, 30}}), "Paczka holds several items."); }));

        one.modals()->close();

        // A folder with no film in it is no item of the panel, though the plan takes it for a film:
        // it has no card, and the hint line says how to tell what it is.
        ought(pointed_at(one, where / "Puste"));
        ought(pressed(one, U'c', talcite::ui::Mods{.alt = true}));
        ought(one.modals()->current() == nullptr);
        ought(anywhere(one.render({{0, 0}, {120, 30}}), "Puste is not recognized. Command → Recognize as... tells what it is."));

        // A text file is nothing the plan places.
        ought(pointed_at(one, where / "opis.txt"));

        recognize_picked(one);

        ought(awaited(loop, [&one] {
            return anywhere(one.render({{0, 0}, {120, 30}}), "opis.txt is not a film, series or album to recognize.");
        }));

        one.modals()->close();

        // An identical copy of another film has nothing to be recognized as.
        ought(pointed_at(one, where / "heat.1995.mkv"));

        recognize_picked(one);

        ought(awaited(loop, [&one] {
            return anywhere(one.render({{0, 0}, {120, 30}}), "heat.1995.mkv is an identical copy of " + native("Heat (1995)/Heat (1995).mkv"));
        }));

        one.modals()->close();

        // Inside a film's folder its video stands for the film: the window is filled with what the
        // film is known as, not with the file's name. A folder there without a card belongs to the film and gets no hint.
        one.visit(one.left(), where / "Heat (1995)");

        ought(awaited(loop, [&one, &where] {
            return one.left()->where() == where / "Heat (1995)" && !one.left()->entries().empty() && !one.left()->shelving();
        }));

        ought(pointed_at(one, where / "Heat (1995)" / "Extras"));
        ought(pressed(one, U'c', talcite::ui::Mods{.alt = true}));
        ought(one.modals()->current() == nullptr);
        ought(!anywhere(one.render({{0, 0}, {120, 30}}), "Extras is not recognized."));

        ought(pointed_at(one, where / "Heat (1995)" / "Heat (1995).mkv"));

        recognize_picked(one);

        ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::IdentityDialog*>(one.modals()->current()) != nullptr; }));

        if (const auto* asked = dynamic_cast<twa::ui::IdentityDialog*>(one.modals()->current()); asked != nullptr) {
            same(asked->value().title, std::string{"Heat"});
            ought(asked->value().years.from == std::optional<int>{1995});
        }

        one.modals()->close();
    }

    {
        const stdfs::path where = nooked("twa-rozpoznaj-poza");

        std::ofstream{where / "Alien (1979).mkv"} << "wideo";

        twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, {}};

        one.visit(one.left(), where);

        ought(awaited(loop, [&one, &where] { return one.left()->where() == where && !one.left()->entries().empty() && !one.left()->shelving(); }));

        ought(pointed_at(one, where / "Alien (1979).mkv"));

        recognize_picked(one);

        ought(one.modals()->current() == nullptr);
        ought(anywhere(one.render({{0, 0}, {120, 30}}), "Recognize as... works on items of a film or music library."));
    }
}
