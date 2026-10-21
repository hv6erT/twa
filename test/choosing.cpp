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
#include "talcite/clock.hpp"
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
#include "twa/skins.hpp"
#include "twa/source.hpp"

#include "approvals.hpp"
#include "image.hpp"

#include "librarymenu.hpp"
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

    // The page of a work in this fake, made from its title.
    [[nodiscard]] std::string address(const Card& one) const override { return "https://www.themoviedb.org/movie/" + one.identity.title; }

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
    [[nodiscard]] talcite::Promise<Card> detail_card(Candidate one, Tongue) {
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

    // The candidate with the card `detail_card` gives.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue tongue) override {
        return detail_card(one, tongue).then([one](Card made) mutable {
            one.card = std::move(made);

            return one;
        });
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

// The clock of a stage, made before the root that keeps time by it.
struct Timed {
    talcite::ManualClock time;
};

struct Stage : Timed, talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();

    // A 100×30 root with a modal layer, rendered once, its time on a manual clock, in the skin
    // underneath every skin of the program, which has the window's glyphs.
    Stage() : talcite::ui::Root(time) {
        skin(twa::skins::read("mono").get());
        unicode(true);

        children().add(modals);
        (void)render({{0, 0}, {100, 30}});
    }

    // Renders the whole screen.
    [[nodiscard]] talcite::View seen() { return render({{0, 0}, {100, 30}}); }

    // Lets the time pass that the window waits for the cursor to rest, and calls what is due.
    void rested(std::chrono::milliseconds much = std::chrono::milliseconds{300}) {
        time.advance(much);
        (void)elapse();
    }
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

// The list beside the card: each candidate a row with its title, year and four dots of confidence,
// under a heading with their number; the card of the one under the cursor shows its facts (among
// them whether it is a film or a series) and description. The details come at the last moment: on
// opening for the first candidate at once, and after a move only once the cursor has rested, so
// that a quick walk asks for none of the candidates it passes; what came stays in the window, so a
// return asks nothing. Enter picks, and the answer carries the list, the index and the details that
// came.
TRIAL("Candidates: the list beside the card, details when the cursor rests, Enter picks") {
    talcite::Loop loop;

    const auto source = std::make_shared<Listed>(std::map<std::string, std::vector<Candidate>>{});

    Stage stage;

    std::vector<Candidate> given = solarises();

    given.push_back(movie("Stalker", 1979, "1398", "Stalker"));

    const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris", 2002), scored(given),
                                                                     searched(source));

    stage.modals->open(window);

    const talcite::View first = stage.seen();

    ought(anywhere(first, "Choose: Solaris (2002)"));
    ought(anywhere(first, "CANDIDATES · 3"));
    ought(row(first, "Solaris").find("2002") != std::string::npos);
    ought(metered(first, "2002") == std::optional{std::pair{4, 5}});
    ought(!anywhere(first, "%"));

    ought(shows(loop, stage, "Directed by Reżyser 2103"));
    ought(anywhere(stage.seen(), "Zarys 2103."));
    ought(anywhere(stage.seen(), "2002 · Movie · 103 min"));
    ought(metered(stage.seen(), "high confidence") == std::optional{std::pair{4, 5}});
    ought(anywhere(stage.seen(), "TMDB"));
    same(source->details.load(), 1);

    // A move shows what the window knows at once, the original title among the facts, and waits.
    ought(pressed(stage, talcite::ui::Code::down));
    ought(anywhere(stage.seen(), "Солярис · 1972"));
    ought(anywhere(stage.seen(), "Fetching details..."));

    settled(loop, 10);
    stage.rested(std::chrono::milliseconds{299});
    settled(loop, 10);

    same(source->details.load(), 1);

    // A walk past it asks nothing for what it passed: only where the cursor rests.
    ought(pressed(stage, talcite::ui::Code::down));

    stage.rested();

    ought(shows(loop, stage, "Directed by Reżyser 1398"));
    same(source->details.load(), 2);
    ought(!anywhere(stage.seen(), "Солярис"));

    ought(pressed(stage, talcite::ui::Code::up));
    stage.rested();

    ought(shows(loop, stage, "Directed by Reżyser 593"));
    same(source->details.load(), 3);

    // Back where the details came, the card has them at once and asks nobody.
    ought(pressed(stage, talcite::ui::Code::up));
    ought(anywhere(stage.seen(), "Directed by Reżyser 2103"));

    stage.rested();
    settled(loop, 10);

    same(source->details.load(), 3);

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

// The width of the window's double frame on the screen.
int framed_wide(const talcite::View& seen) {
    for (int y = 0; y < seen.size().high; ++y) {
        const std::string line = read(seen, y);

        if (const std::size_t from = line.find("╔"); from != std::string::npos)
            return static_cast<int>(talcite::measured(line.substr(from, line.find("╗") - from)).wide) + 1;
    }

    return 0;
}

// A source whose details hold a long description, in words.
class Wordy : public Listed {
public:
    using Listed::Listed;

    // The candidate's card with the long description.
    [[nodiscard]] talcite::Promise<Card> detail_card(Candidate one, Tongue tongue) {
        return Listed::detail_card(std::move(one), std::move(tongue)).then([](Card made) {
            std::string story;

            for (int at = 1; at <= 60; ++at) story += "zdanie" + std::to_string(at) + " ";

            made.description.set(Trait::plot, story);

            return made;
        });
    }

    // The candidate with the card `detail_card` gives.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue tongue) override {
        return detail_card(one, tongue).then([one](Card made) mutable {
            one.card = std::move(made);

            return one;
        });
    }
};

}

// The window grows with the screen, up to a size where the description usually fits whole; on an
// 80×24 screen it takes all but the shadow. The description is laid out word by word for the width
// it has, never breaking a word, and scrolls: PageDown on the list scrolls it rather than the list,
// and Tab goes into it, where the line of hints tells its keys.
// The line of the source in the card shows the address of the candidate's page without its scheme
// and its "www.", and is a link to it in full, so a click opens the page.
TRIAL("Candidates: the address of the source is a link to the candidate's page") {
    talcite::Loop loop;

    const auto source = std::make_shared<Listed>(std::map<std::string, std::vector<Candidate>>{});

    Stage stage;

    const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris", 2002), scored(solarises()), searched(source));

    stage.modals->open(window);

    ought(shows(loop, stage, "TMDB  themoviedb.org/movie/Solaris"));

    const talcite::View seen = stage.seen();

    bool linked = false;

    for (int y = 0; y < seen.size().high; ++y) {
        const std::size_t at = read(seen, y).find("themoviedb.org/movie/Solaris");

        if (at == std::string::npos) continue;

        const int x = talcite::measured(read(seen, y).substr(0, at)).wide;

        linked = seen.at({x, y}).link != 0 && seen.at({x - 3, y}).link == 0;
    }

    ought(linked);
    ought(std::any_of(seen.links().begin(), seen.links().end(), [](const talcite::Hyperlink& one) {
        return one.address == "https://www.themoviedb.org/movie/Solaris";
    }));
}

TRIAL("Candidates: the window grows with the screen, the description scrolls by words") {
    talcite::Loop loop;

    const auto source = std::make_shared<Wordy>(std::map<std::string, std::vector<Candidate>>{});

    Stage stage;

    stage.modals->open(std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris", 2002), scored(solarises()), searched(source)));

    ought(shows(loop, stage, "zdanie1 "));

    const talcite::View small = stage.render({{0, 0}, {80, 24}});
    const talcite::View large = stage.render({{0, 0}, {120, 36}});

    same(framed_wide(small), 78);
    ought(framed_wide(large) > 100);

    // No word is cut at the end of a line: every one stands whole on the screen.
    const talcite::View seen = stage.render({{0, 0}, {80, 24}});

    for (int y = 0; y < seen.size().high; ++y) {
        const std::string line = read(seen, y);

        for (std::size_t at = line.find("zdanie"); at != std::string::npos; at = line.find("zdanie", at + 1)) {
            const std::size_t end = line.find_first_not_of("zdanie0123456789", at);

            ought(end != std::string::npos && (line[end] == ' ' || line.substr(end).starts_with("│") || line.substr(end).starts_with("█")));
        }
    }

    ought(anywhere(seen, "zdanie1 "));
    ought(anywhere(seen, "Enter picks · PgDn scrolls the description"));

    ought(pressed(stage, talcite::ui::Code::pagedown));

    const talcite::View down = stage.render({{0, 0}, {80, 24}});

    ought(!anywhere(down, "zdanie1 "));
    ought(metered(down, "2002") == std::optional{std::pair{4, 5}});
    ought(anywhere(down, "Directed by Reżyser 2103"));

    ought(pressed(stage, talcite::ui::Code::pageup));
    ought(anywhere(stage.render({{0, 0}, {80, 24}}), "zdanie1 "));

    ought(pressed(stage, talcite::ui::Code::tab));
    ought(anywhere(stage.render({{0, 0}, {80, 24}}), "Description: ↑↓ PgUp PgDn scroll"));
}

// Details that arrive when the cursor already stands on another candidate go to the window's
// memory, not to the screen; one question at a time, so the candidate the cursor rested on waits
// for the first answer and is asked about then.
TRIAL("Candidates: one question at a time, late details do not cover the candidate under the cursor") {
    talcite::Loop loop;

    const auto source = std::make_shared<Listed>(std::map<std::string, std::vector<Candidate>>{});

    source->holding.store(true);

    Stage stage;

    const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris", 2002), scored(solarises()),
                                                                     searched(source));

    stage.modals->open(window);

    ought(awaited(loop, [&source] { return source->parked() == 1; }));

    // The cursor rests on the second while the first is asked about: nothing more is asked yet.
    ought(pressed(stage, talcite::ui::Code::down));

    stage.rested();
    settled(loop, 10);

    same(source->parked(), std::size_t{1});
    same(source->details.load(), 1);
    ought(anywhere(stage.seen(), "Fetching details..."));

    // The first answer goes to memory, not onto the card, and the second is asked about then.
    source->released();

    ought(awaited(loop, [&source] { return source->parked() == 1 && source->details.load() == 2; }));
    ought(!anywhere(stage.seen(), "Reżyser 2103"));

    source->released();

    ought(shows(loop, stage, "Directed by Reżyser 593"));

    ought(pressed(stage, talcite::ui::Code::up));
    ought(anywhere(stage.seen(), "Directed by Reżyser 2103"));
    same(source->details.load(), 2);
}

namespace {

// A fake whose every asking for details ends cancelled, as a source that honours a stop would.
class Cancelling final : public Listed {
public:
    using Listed::Listed;

    // Counts the asking and ends it cancelled.
    [[nodiscard]] talcite::Promise<Card> detail_card(Candidate, Tongue) {
        details.fetch_add(1);

        return talcite::run(talcite::io(), []() -> Card { throw talcite::Cancelled{}; });
    }

    // The candidate with the card `detail_card` gives.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue tongue) override {
        return detail_card(one, tongue).then([one](Card made) mutable {
            one.card = std::move(made);

            return one;
        });
    }
};

}

// An asking for details that ended cancelled leaves nothing behind: no refusal on the card, and the
// next rest on the candidate asks again, as it asks about the others.
TRIAL("Candidates: details that ended cancelled are asked for again at the next rest") {
    talcite::Loop loop;

    const auto source = std::make_shared<Cancelling>(std::map<std::string, std::vector<Candidate>>{});

    Stage stage;

    const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris", 2002), scored(solarises()),
                                                                     searched(source));

    stage.modals->open(window);

    ought(awaited(loop, [&source] { return source->details.load() == 1; }));

    settled(loop, 10);

    same(source->details.load(), 1);
    ought(!anywhere(stage.seen(), "The source does not answer"));

    ought(pressed(stage, talcite::ui::Code::down));

    stage.rested();

    ought(awaited(loop, [&source] { return source->details.load() == 2; }));

    ought(pressed(stage, talcite::ui::Code::up));

    stage.rested();

    ought(awaited(loop, [&source] { return source->details.load() == 3; }));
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

// Without sources there is no search and no details: only the list and a pick from it. An empty
// list says there are no candidates, and Pick is disabled.
TRIAL("Candidates: without sources only the list, an empty list cannot be picked from") {
    talcite::Loop loop;

    Stage stage;

    const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris"), scored(solarises()), searched({}));

    stage.modals->open(window);

    stage.rested();
    settled(loop, 5);

    const talcite::View seen = stage.seen();

    ought(!anywhere(seen, "Search:"));
    ought(button(*window, "Search") == nullptr);
    ought(!anywhere(seen, "Directed by"));
    ought(!anywhere(seen, "Fetching"));
    ought(!anywhere(seen, "does not answer"));

    Stage empty;

    const auto nothing = std::make_shared<twa::ui::CandidatesDialog>(identity("Nic"), std::vector<Ranked>{}, searched({}));

    empty.modals->open(nothing);

    ought(anywhere(empty.seen(), "CANDIDATES · 0"));
    ought(anywhere(empty.seen(), "No candidates for this title."));
    ought(!button(*nothing, "Pick")->enabled());

    ought(pressed(empty, talcite::ui::Code::enter));
    ought(!nothing->answer().has_value());
}

// A list of films and series together says in each row which a candidate is; a list of one kind
// does not. The card of a series says how many episodes its source counts in its seasons.
TRIAL("Candidates: the kind in a mixed list, the count of a series' episodes") {
    talcite::Loop loop;

    Candidate show = movie("Stawka większa niż życie", 1967, "6526");

    show.card.identity.kind = Kind::series;
    show.seasons = {{1, 18}};

    Stage stage;

    const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Stawka większa niż życie"),
                                                                     scored({show, movie("Stawka większa niż śmierć", 2012, "1")}), searched({}));

    stage.modals->open(window);

    const talcite::View seen = stage.seen();

    ought(anywhere(seen, "Series 1967"));
    ought(anywhere(seen, "Movie  2012"));

    ought(anywhere(seen, "2012 · Movie"));
    ought(pressed(stage, talcite::ui::Code::down));

    ought(anywhere(stage.seen(), "1967 · Series · 18 episodes"));

    Stage alone;

    const auto single = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris"), scored(solarises()), searched({}));

    alone.modals->open(single);

    ought(!anywhere(alone.seen(), "Movie  2002"));
    ought(anywhere(alone.seen(), "2002 · Movie"));
}

// Offers stand under the candidates, under a heading of their own; the cursor goes from the last
// candidate to the first offer and back, past the headings, and the card of an offer tells what it
// does. Enter on it answers with the offer's index. With offers there is no "None of them" button,
// and Pick works even without candidates, since an offer can be picked.
TRIAL("Candidates: offers under their own heading, the card says what they do, Enter takes one") {
    talcite::Loop loop;

    {
        Stage stage;

        const std::vector<twa::ui::CandidatesDialog::Offer> offers{{"Keep the guess", "The item stays as recognized."},
                                                                  {"Describe by hand", "A form for the whole description."}};

        const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris"), scored(solarises()), searched({}),
                                                                         talcite::Seam<talcite::ImageProvider>{}, offers);

        stage.modals->open(window);

        const talcite::View seen = stage.seen();

        ought(anywhere(seen, "OTHER WAYS"));
        ought(anywhere(seen, "Keep the guess"));
        ought(anywhere(seen, "Describe by hand"));
        ought(button(*window, "None of them") == nullptr);
        ought(!anywhere(seen, "The item stays as recognized."));

        ought(pressed(stage, talcite::ui::Code::down));
        ought(pressed(stage, talcite::ui::Code::down));
        ought(anywhere(stage.seen(), "The item stays as recognized."));
        ought(anywhere(stage.seen(), "Enter takes this way"));

        ought(pressed(stage, talcite::ui::Code::up));
        ought(!anywhere(stage.seen(), "The item stays as recognized."));
        ought(pressed(stage, talcite::ui::Code::down));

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

// A search with another title: title and year from the fields above the list, Enter in a field
// searches, and the list is built anew, ranked against what the person is looking for; a pick
// carries the new list. A year that is not a number gets a sentence, and so does a trouble with the
// source.
TRIAL("Candidates: a search with another title and year") {
    talcite::Loop loop;

    const auto source = std::make_shared<Listed>(std::map<std::string, std::vector<Candidate>>{
        {"Stalker", {movie("Stalker", 1979, "1398"), movie("Stalker", 2012, "7")}}});

    Stage stage;

    const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris"), scored(solarises()), searched(source));

    stage.modals->open(window);

    ought(anywhere(stage.seen(), "Search:"));

    // The list has the focus; the fields stand before it, so Shift+Tab goes to the year and to the
    // title, which holds the recognized title, and we replace it.
    ought(pressed(stage, talcite::ui::Code::tab, talcite::ui::Mods{.shift = true}));
    ought(pressed(stage, talcite::ui::Code::tab, talcite::ui::Mods{.shift = true}));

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

    // A trouble with the source: a sentence in the line of hints, and the list stays.
    const auto keyless = std::make_shared<Listed>(std::map<std::string, std::vector<Candidate>>{}, SourceTrouble::Why::keyless);

    Stage other;

    const auto refused = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris"), scored(solarises()), searched(keyless));

    other.modals->open(refused);

    clicked(*refused, "Search");

    ought(shows(loop, other, "Searching the web needs a key"));
    ought(metered(other.seen(), "1972") == std::optional{std::pair{3, 5}});
}

namespace {

}

namespace {

// Whether the poster's frame says there is no poster: its words without the dots of one on its way.
bool posterless(const talcite::View& seen) { return anywhere(seen, "poster") && anywhere(seen, "no") && !anywhere(seen, "…"); }

}

// A poster at the last moment: the window asks for the poster of the candidate the cursor rests on,
// checks it and puts it in its place beside the facts; until it comes, the place is a frame that
// says it is coming, and a candidate without one gets a frame that says so. What came stays in the
// window, so a return shows it at once and asks nothing; a quick walk asks nothing for what it
// passes. A file that is not a picture leaves the frame. Without a decoder there is no place at
// all.
TRIAL("Candidates: a poster when the cursor rests, its frame meanwhile, from the window's memory") {
    talcite::Loop loop;

    const auto source = std::make_shared<Postered>();

    std::vector<Candidate> given = solarises();

    given[0].poster = "https://obrazy/solaris.jpg";

    const talcite::Seam<talcite::ImageProvider> images{talcite::adapters::stb::provider()};

    {
        Stage stage;

        const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris", 2002), scored(given),
                                                                        searched(source), images);

        stage.modals->open(window);

        // The first candidate (2002) has no poster address and no source has a picture for it: its
        // frame says so, without the dots of one on its way.
        ought(posterless(stage.seen()));

        settled(loop, 10);

        same(source->posters.load(), 0);

        // The second one has: while the cursor only passes it, nothing is asked; resting, it is.
        ought(pressed(stage, talcite::ui::Code::down));
        ought(anywhere(stage.seen(), "poster"));
        ought(anywhere(stage.seen(), "…"));
        ought(!pictured(*window));

        ought(pressed(stage, talcite::ui::Code::up));
        ought(pressed(stage, talcite::ui::Code::down));

        settled(loop, 10);

        same(source->posters.load(), 0);

        stage.rested();

        ought(awaited(loop, [&source, &window] { return source->posters.load() == 1 && pictured(*window); }));

        ought(pressed(stage, talcite::ui::Code::up));

        stage.rested();
        settled(loop, 10);

        ought(!pictured(*window));

        ought(pressed(stage, talcite::ui::Code::down));
        ought(pictured(*window));

        stage.rested();
        settled(loop, 10);

        same(source->posters.load(), 1);
    }

    {
        Stage stage;

        source->bytes = talcite::bytes(std::string{"to nie obraz"});

        const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris"), scored({given[0]}),
                                                                        searched(source), images);

        stage.modals->open(window);

        ought(awaited(loop, [&stage] { return posterless(stage.seen()); }));
        ought(!pictured(*window));
        same(source->posters.load(), 2);
    }

    Stage stage;

    const auto window =
        std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris"), scored({given[0]}), searched(source));

    stage.modals->open(window);
    stage.rested();
    settled(loop, 10);

    ought(!anywhere(stage.seen(), "poster"));
    same(source->posters.load(), 2);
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

    ought(shows(loop, stage, "does not belong to obrazy.test"));
    ought(!pictured(*window));
}

namespace {

// A source that reads its own addresses, as TMDB does: test.example/movie/N is the film N and
// test.example/tv/N the series N, and number 0 is an address of its own with nothing there. It
// also finds a work by its IMDb number, tt0069293, the 1972 Solaris.
class Linking : public Listed {
public:
    using Listed::Listed;

    // The candidate the address points at, with its id, kind and a title made from the id; none
    // for number 0.
    [[nodiscard]] std::optional<talcite::Promise<std::vector<Candidate>>> linked(std::string_view address, Kind) override {
        for (const auto& [path, kind] : {std::pair{std::string_view{"test.example/movie/"}, Kind::movie},
                                          std::pair{std::string_view{"test.example/tv/"}, Kind::series}}) {
            const std::size_t at = address.find(path);

            if (at == std::string_view::npos) continue;

            Candidate made;
            made.source = "tmdb";
            made.id = std::string{address.substr(at + path.size())};
            made.card.identity.kind = kind;
            made.card.identity.title = "Wskazany " + made.id;

            if (made.id == "0") return talcite::ready(std::vector<Candidate>{});

            return talcite::ready(std::vector<Candidate>{std::move(made)});
        }

        return std::nullopt;
    }

    // The 1972 Solaris by its IMDb number, nothing for any other.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> identified(std::map<std::string, std::string> ids, Tongue) override {
        if (ids["imdb"] != "tt0069293") return talcite::ready(std::vector<Candidate>{});

        return talcite::ready(std::vector<Candidate>{movie("Solaris", 1972, "593", "Солярис")});
    }
};

// A fake on the person's list under another id, next to the one a link reaches off the list; it
// finds nothing.
class Aside final : public Listed {
public:
    using Listed::Listed;

    // The name the program shows for this source.
    [[nodiscard]] std::string_view name() const override { return "Wikidata"; }

    // An id other than the linking fake's.
    [[nodiscard]] std::string_view id() const override { return "wikidata"; }
};

// Pastes the text where the focus is.
void pasted(Stage& stage, std::string text) {
    talcite::ui::PasteEvent what{std::move(text)};

    (void)stage.dispatch(what);
}

}

// A link in the search field shows only what it points at, also from a source the list in the
// options leaves out: pasted, it searches at once. The one candidate stands as certain as the
// person's word, comes with its details, and the year no longer counts. An IMDb address, or the
// number alone, goes to the sources that find a work by it. A link to a series where a film is
// looked for is taken, and the card says so. A link nobody knows gets a sentence, and so does one
// whose source has nothing there; the list stays.
TRIAL("Candidates: a link shows what it points at, from a source the list leaves out too") {
    talcite::Loop loop;

    const auto source = std::make_shared<Linking>(std::map<std::string, std::vector<Candidate>>{});

    Search search = searched(std::make_shared<Aside>(std::map<std::string, std::vector<Candidate>>{}));

    search.unlisted.push_back(talcite::Seam<Source>{std::static_pointer_cast<Source>(source)});

    Stage stage;

    const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris", 2002), scored(solarises()), search);

    stage.modals->open(window);

    ought(anywhere(stage.seen(), "Search:"));

    ought(pressed(stage, talcite::ui::Code::tab, talcite::ui::Mods{.shift = true}));
    ought(pressed(stage, talcite::ui::Code::tab, talcite::ui::Mods{.shift = true}));

    for (int one = 0; one < 10; ++one) ought(pressed(stage, talcite::ui::Code::backspace));

    pasted(stage, "https://test.example/movie/949");

    ought(shows(loop, stage, "FROM THE LINK"));

    const talcite::View seen = stage.seen();

    ought(anywhere(seen, "Wskazany 949"));
    ought(metered(seen, "Wskazany 949") == std::optional{std::pair{5, 5}});
    ought(anywhere(seen, "Directed by Reżyser 949"));
    ought(anywhere(seen, "from the link · full confidence"));
    ought(anywhere(seen, "A link to TMDB: the year does not matter here."));
    ought(!anywhere(seen, "Солярис"));

    const int details = source->details.load();

    stage.rested();
    settled(loop, 10);

    same(source->details.load(), details);

    // Enter in the field searches the field again; the pick carries the one candidate.
    clicked(*window, "Pick");

    std::optional<twa::ui::CandidatesDialog::Answer> answer = window->answer();

    ought(answer.has_value());
    same(answer->candidates.size(), std::size_t{1});
    same(answer->candidates.front().candidate.id, std::string{"949"});
    ought(answer->candidates.front().candidate.pointed);
    ought(answer->detail.has_value());

    // An IMDb address, the number alone, a series where a film is looked for, and an address of
    // nobody's.
    Stage other;

    const auto again = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris", 2002), scored(solarises()), search);

    other.modals->open(again);

    ought(pressed(other, talcite::ui::Code::tab, talcite::ui::Mods{.shift = true}));
    ought(pressed(other, talcite::ui::Code::tab, talcite::ui::Mods{.shift = true}));

    for (int one = 0; one < 10; ++one) ought(pressed(other, talcite::ui::Code::backspace));

    pasted(other, "https://www.imdb.com/title/tt0069293/?ref_=nv");

    ought(shows(loop, other, "FROM THE LINK"));
    ought(anywhere(other.seen(), "Солярис · 1972"));

    for (int one = 0; one < 60; ++one) ought(pressed(other, talcite::ui::Code::backspace));

    typed(other, "tt0069293");

    ought(pressed(other, talcite::ui::Code::enter));
    ought(shows(loop, other, "Солярис · 1972"));

    for (int one = 0; one < 60; ++one) ought(pressed(other, talcite::ui::Code::backspace));

    pasted(other, "test.example/tv/1396");

    ought(shows(loop, other, "Wskazany 1396"));
    ought(anywhere(other.seen(), "This is a series, while the item looks like a film."));

    for (int one = 0; one < 60; ++one) ought(pressed(other, talcite::ui::Code::backspace));

    pasted(other, "https://nikt.example/film/1");

    ought(shows(loop, other, "No source knows this link."));
    ought(anywhere(other.seen(), "Wskazany 1396"));

    for (int one = 0; one < 60; ++one) ought(pressed(other, talcite::ui::Code::backspace));

    pasted(other, "test.example/movie/0");

    ought(shows(loop, other, "No source knows what the link points at."));
    ought(anywhere(other.seen(), "Wskazany 1396"));
}

// What counts as a link, and an IMDb address: the title page on imdb.com, also in another language,
// or the number alone; the same number on another host or on another page of IMDb is no IMDb link.
TRIAL("Links: an IMDb title page in any language or the number, nothing on another host or page") {
    const auto source = std::make_shared<Linking>(std::map<std::string, std::vector<Candidate>>{});
    const Search search = searched(source);

    ought(linkish("tt0069293"));
    ought(linkish("www.imdb.com/title/tt0069293"));
    ought(linkish("themoviedb.org/movie/949"));
    ought(linkish("https://example.org/a b"));
    ought(!linkish("Solaris"));
    ought(!linkish("Dr. Strangelove"));
    ought(!linkish("tt123"));

    const std::optional<std::vector<Ranked>> spoken = followed(search, "https://www.IMDb.com/pl/title/tt0069293/?ref_=nv", Kind::movie).get();

    ought(spoken.has_value() && spoken->size() == 1);

    if (spoken && !spoken->empty()) {
        same(spoken->front().candidate.id, std::string{"593"});
        ought(spoken->front().candidate.pointed);
    }

    ought(followed(search, "m.imdb.com/title/tt0069293", Kind::movie).get().has_value());
    ought(followed(search, "tt0069293", Kind::movie).get().has_value());
    ought(!followed(search, "https://notimdb.com/title/tt0069293", Kind::movie).get().has_value());
    ought(!followed(search, "https://example.org/?u=imdb.com/title/tt0069293", Kind::movie).get().has_value());
    ought(!followed(search, "https://www.imdb.com/name/nm0000001/?x=/title/tt0069293", Kind::movie).get().has_value());
    ought(!followed(search, "https://www.imdb.com/title/nm0000001/", Kind::movie).get().has_value());
}

// A new search ends the one before it: a link still on its way when a search stops at a bad year
// never fills the list. A candidate whose details were refused (nobody on the list knows it),
// brought again by a link, shows its details without the old refusal.
TRIAL("Candidates: a new search ends the one before, a link to a refused candidate drops the refusal") {
    talcite::Loop loop;

    const auto source = std::make_shared<Linking>(std::map<std::string, std::vector<Candidate>>{});

    Search search = searched(std::make_shared<Aside>(std::map<std::string, std::vector<Candidate>>{}));

    search.unlisted.push_back(talcite::Seam<Source>{std::static_pointer_cast<Source>(source)});

    Stage stage;

    const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris", 2002), scored(solarises()), search);

    stage.modals->open(window);

    ought(shows(loop, stage, "The source does not answer"));

    ought(pressed(stage, talcite::ui::Code::tab, talcite::ui::Mods{.shift = true}));
    ought(pressed(stage, talcite::ui::Code::tab, talcite::ui::Mods{.shift = true}));

    for (int one = 0; one < 10; ++one) ought(pressed(stage, talcite::ui::Code::backspace));

    source->holding = true;

    pasted(stage, "test.example/movie/949");

    ought(awaited(loop, [&source] { return source->parked() == 1; }));

    for (int one = 0; one < 60; ++one) ought(pressed(stage, talcite::ui::Code::backspace));

    typed(stage, "Solaris");

    ought(pressed(stage, talcite::ui::Code::tab));

    for (int one = 0; one < 10; ++one) ought(pressed(stage, talcite::ui::Code::backspace));

    typed(stage, "20x");

    ought(pressed(stage, talcite::ui::Code::enter));
    ought(anywhere(stage.seen(), "The year is a number, for example 1995."));

    source->holding = false;
    source->released();

    settled(loop, 10);

    ought(!anywhere(stage.seen(), "FROM THE LINK"));
    ought(!anywhere(stage.seen(), "Wskazany 949"));
    ought(anywhere(stage.seen(), "The year is a number, for example 1995."));

    ought(pressed(stage, talcite::ui::Code::tab, talcite::ui::Mods{.shift = true}));

    for (int one = 0; one < 60; ++one) ought(pressed(stage, talcite::ui::Code::backspace));

    pasted(stage, "test.example/movie/2103");

    ought(shows(loop, stage, "Directed by Reżyser 2103"));
    ought(!anywhere(stage.seen(), "The source does not answer"));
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

// Picks Recognize as... in the Library submenu of the Left menu.
void recognize_picked(twa::ui::Panels& one) {
    talcite::ui::MenuItem* wanted = library_item(one, LibraryItem::recognize);

    ought(wanted != nullptr);

    if (wanted == nullptr) return;

    same(wanted->text(), std::string{"Recognize as..."});

    wanted->pick();
}

}

// Library → Recognize as... in the panels says what the item under the cursor is: a small window
// asks for the title, the kind and the year, refuses an empty title and a year that is not a
// number, and the plan window then holds that one item following the entry, decided and ticked,
// with the rest of the library left alone. Carry out takes it to its place with an NFO of what was
// entered, and the ledger keeps the approval.
TRIAL("Recognize as: the item under the cursor follows what was entered, alone in its plan") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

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
// command stands dimmed in the Library submenu. The card of an entry at the root that is no item
// says how to recognize it, by the names of the menu.
TRIAL("Recognize as: an album with its artist, several or no items, outside a library, and the card's hint") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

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
        ought(anywhere(one.render({{0, 0}, {120, 30}}), "Puste is not recognized. Left → Library → Recognize as... tells what it is."));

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

        talcite::ui::MenuItem* wanted = library_item(one, LibraryItem::recognize);

        ought(wanted != nullptr && !wanted->enabled());
    }
}
