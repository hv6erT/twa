#include "twa/reviewdialog.hpp"

#include <algorithm>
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
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "talcite/select.hpp"
#include "talcite/skin.hpp"
#include "talcite/tick.hpp"
#include "twa/candidatesdialog.hpp"
#include "twa/carddialog.hpp"
#include "twa/clashdialog.hpp"
#include "twa/codecs.hpp"
#include "twa/event.hpp"
#include "twa/lang.hpp"
#include "twa/plan.hpp"
#include "twa/settings.hpp"
#include "twa/skins.hpp"
#include "twa/source.hpp"

#include "approvals.hpp"
#include "den.hpp"
#include "messages.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// The plan window over a review (reviewdialog.cpp): the sections and the cursor that passes over
// their headings, Space that approves what a row shows, the asking of the sources in the background
// with Abort and Ask again, the decision window with its offers, the questions about a copy and
// another version, Esc that asks before losing a decision, undo, the layout of a new library, and
// the buttons in every language. Plans are drawn from a library on the disk where the pool computes
// them; otherwise they are put together by hand.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

// A path from a UTF-8 string.
stdfs::path pathed(const std::string& one) { return talcite::fs::from_string(one); }

// Writes a file under the root, creating its folders.
void put(const stdfs::path& root, const std::string& relative, const std::string& content = "x") {
    const stdfs::path where = root / pathed(relative);

    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << content;
}

// A film library in the Jellyfin layout at the root.
Library shelved(const stdfs::path& root) { return Library{root, Layout::jellyfin, Realm::film}; }

// The plan of the library at the root, as tidying draws it, with the approvals and prints applied.
Plan drawn_from(const stdfs::path& root) {
    return with_approvals(planned(shelved(root), twa::codecs::Readers{}).get(), twa::codecs::json(), true).get();
}

// A TMDB film candidate.
Candidate movie(const std::string& title, int year, const std::string& id) {
    Candidate made;
    made.source = "tmdb";
    made.id = id;
    made.card.identity.kind = Kind::movie;
    made.card.identity.title = title;
    made.card.identity.years.from = year;

    return made;
}

// A title in ASCII lowercase, for a fake that does not care how the name on disk was spelled.
std::string lowered(std::string one) {
    for (char& each : one)
        if (each >= 'A' && each <= 'Z') each = static_cast<char>(each - 'A' + 'a');

    return one;
}

// A fake source whose searches wait, parked by title, until the trial lets them go: so a trial
// sees the window while the sources are being asked, and decides which answer comes first. Titles
// are compared without case.
class Parking : public Source {
public:
    explicit Parking(std::map<std::string, std::vector<Candidate>> answers) : answers_(std::move(answers)) {}

    // The name the program shows for this source.
    [[nodiscard]] std::string_view name() const override { return "TMDB"; }

    // The id stored with candidates.
    [[nodiscard]] std::string_view id() const override { return "tmdb"; }

    // This fake serves every kind.
    [[nodiscard]] bool suits(Kind) const override { return true; }

    // Parks the search for the title until `released`.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity wanted, Tongue) override {
        auto [later, settle] = talcite::promised<std::vector<Candidate>>();

        const std::lock_guard<std::mutex> held{guard_};

        parked_.emplace_back(lowered(wanted.title), std::move(settle));

        return std::move(later);
    }

    // The candidate's card as it is.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue) override {
        return talcite::ready(std::move(one));
    }

    // This fake has no posters.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::failed<talcite::Bytes>(std::make_exception_ptr(std::runtime_error{"No posters here."}));
    }

    // The titles waiting for an answer.
    [[nodiscard]] std::vector<std::string> waiting() const {
        const std::lock_guard<std::mutex> held{guard_};

        std::vector<std::string> made;

        for (const auto& [title, settle] : parked_) made.push_back(title);

        return made;
    }

    // Answers the parked searches for the title from the table; whether there was one.
    bool released(const std::string& title) {
        std::vector<talcite::Settle<std::vector<Candidate>>> going;

        {
            const std::lock_guard<std::mutex> held{guard_};

            for (auto at = parked_.begin(); at != parked_.end();) {
                if (at->first == lowered(title)) {
                    going.push_back(std::move(at->second));
                    at = parked_.erase(at);
                } else {
                    ++at;
                }
            }
        }

        const auto found = answers_.find(lowered(title));

        for (talcite::Settle<std::vector<Candidate>>& one : going)
            (void)one.value(found == answers_.end() ? std::vector<Candidate>{} : found->second);

        return !going.empty();
    }

private:
    std::map<std::string, std::vector<Candidate>> answers_;

    mutable std::mutex guard_;
    std::vector<std::pair<std::string, talcite::Settle<std::vector<Candidate>>>> parked_;
};

// A search over the one source in pl-PL with en-US as a fallback.
Search searched(const std::shared_ptr<Source>& one) {
    Search made;

    made.sources.push_back(talcite::Seam<Source>{one});
    made.tongue = Tongue{"pl-PL", "en-US"};

    return made;
}

// A root with a modal layer at 100 by 30, as the program has, with the window opened on it.
struct Stage : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    twa::Settings settings;
    std::shared_ptr<twa::ui::ReviewDialog> window;

    // Opens the plan window for the plan, with the search when given, in the skin when given: the
    // skin comes first, as in the program, since the rows take their marks from it when fetched.
    explicit Stage(Plan plan, std::optional<Search> search = std::nullopt, std::optional<talcite::ui::Skin> look = std::nullopt) {
        if (look) skin(std::move(*look));

        children().add(modals);
        (void)render({{0, 0}, {100, 30}});

        window = std::make_shared<twa::ui::ReviewDialog>(settings, std::move(plan), std::move(search));

        modals->open(window);
        (void)render({{0, 0}, {100, 30}});
    }

    // Renders the whole screen.
    [[nodiscard]] talcite::Snapshot seen() { return render({{0, 0}, {100, 30}}); }
};

// Collects the nodes of type `T` under `under`, the node itself included, in tree order.
template <typename T>
void gathered(talcite::ui::Node& under, std::vector<T*>& into) {
    if (auto* mine = dynamic_cast<T*>(&under); mine != nullptr) into.push_back(mine);

    for (std::size_t at = 0; at < under.children().many(); ++at) gathered<T>(*under.children()[at], into);
}

// The first node of type `T` under `under` whose text starts with `text`, or null.
template <typename T>
T* found(talcite::ui::Node& under, const std::string& text) {
    std::vector<T*> all;

    gathered(under, all);

    for (T* one : all)
        if (one->text().starts_with(text)) return one;

    return nullptr;
}

// Presses a window's button that may close it: the window is held for the press, as the root's key
// dispatch holds it in the program.
void clicked(talcite::ui::Node& window, const std::string& text) {
    const auto kept = window.shared_from_this();

    talcite::ui::Button* one = found<talcite::ui::Button>(window, text);

    OUGHT(one != nullptr);

    if (one != nullptr) one->pick();
}

// The screen line holding the text, or -1.
int line_of(const talcite::Snapshot& seen, const std::string& text) {
    for (int y = 0; y < seen.size().high; ++y)
        if (read(seen, y).find(text) != std::string::npos) return y;

    return -1;
}

// The screen column where the text starts on a line: the code points before it, each one cell wide
// in these trials.
int column_of(const std::string& line, const std::string& text) {
    const std::size_t at = line.find(text);

    if (at == std::string::npos) return -1;

    int made = 0;

    for (std::size_t one = 0; one < at;) {
        (void)talcite::utf8::decode(line, one);
        ++made;
    }

    return made;
}

// A left click on a screen cell, down and up, through the root.
void tapped(talcite::ui::Root& top, int x, int y) {
    for (const talcite::ui::Press press : {talcite::ui::Press::down, talcite::ui::Press::up}) {
        talcite::ui::MouseEvent what{{x, y}, press, talcite::ui::Mouse::left};

        (void)top.dispatch(what);
    }
}

// An item recognized from its name, its file moving to `to`, into that file's folder (no move when
// empty), with a print.
Placement item(const std::string& from, const std::string& title, int year, const std::string& to, Standing standing) {
    Placement made;
    made.from = pathed(from);
    made.to = to.empty() ? made.from : pathed(to).parent_path();

    Recognition known;
    known.identity.title = title;
    known.identity.years.from = year;
    known.certainty = Certainty::high;
    known.evidence.push_back(Evidence::name);
    made.recognition = known;

    if (!to.empty()) made.steps.push_back(Moved{made.from, pathed(to)});

    made.standing = standing;
    made.print = "4-" + from;

    return made;
}

// A plan of the items by hand, for a library that is not on the disk.
Plan by_hand(std::vector<Placement> items, Cause cause = Cause::tidy) {
    Plan made;
    made.library = Library{pathed("biblioteka"), Layout::jellyfin, Realm::film};
    made.placements = std::move(items);
    made.cause = cause;

    return made;
}

}

// The sections of the window with their headings and counts; tidying up the whole library, the tidy
// ones are only a count, and nothing offers to show them. The cursor starts on the first item and
// walks the items, passing over the headings, both down and up; the pane follows it, and on an item
// says what it is and how that is known, its last line empty when Space would approve it.
TRIAL("Plan window: sections, a cursor that passes over the headings, the tidy ones only a count") {
    talcite::Loop loop;

    Placement heat = item("Heat.1995.mkv", "Heat", 1995, "Heat (1995)/Heat (1995).mkv", Standing::certain);
    Placement alien = item("Alien.mkv", "Alien", 1979, "Alien (1979)/Alien (1979).mkv", Standing::certain);
    Placement ran = item("Ran (1985)", "Ran", 1985, "", Standing::tidy);

    alien.approval = approval_of(movie("Alien", 1979, "348"));
    ran.approval = Approval{Approval::Way::stays};

    Stage stage{by_hand({heat, alien, ran})};

    talcite::Snapshot seen = stage.seen();

    OUGHT(anywhere(seen, "To approve (1) · ticked 0"));
    OUGHT(anywhere(seen, "To move (1) · ticked 1"));
    OUGHT(anywhere(seen, "Tidy and approved: 1 (hidden)"));
    OUGHT(!anywhere(seen, "Ran (1985)"));
    OUGHT(anywhere(seen, "Heat (1995) · recognized from the file name"));
    OUGHT(!anywhere(seen, "Space approves"));
    OUGHT(!anywhere(seen, "Show the tidy ones"));

    OUGHT(pressed(stage, talcite::ui::Code::down));
    OUGHT(anywhere(stage.seen(), "Alien (1979) — approved"));

    // At the last item the cursor stays: below it is only the heading of the hidden ones.
    OUGHT(pressed(stage, talcite::ui::Code::down));
    OUGHT(anywhere(stage.seen(), "Alien (1979) — approved"));

    OUGHT(pressed(stage, talcite::ui::Code::up));
    OUGHT(anywhere(stage.seen(), "Heat (1995) · recognized from the file name"));

    OUGHT(pressed(stage, talcite::ui::Code::end));
    OUGHT(anywhere(stage.seen(), "Alien (1979) — approved"));

    OUGHT(pressed(stage, talcite::ui::Code::home));
    OUGHT(anywhere(stage.seen(), "Heat (1995) · recognized from the file name"));

    // Ctrl with an arrow leaps from section to section.
    OUGHT(pressed(stage, talcite::ui::Code::down, talcite::ui::Mods{.ctrl = true}));
    OUGHT(anywhere(stage.seen(), "Alien (1979) — approved"));
    OUGHT(pressed(stage, talcite::ui::Code::up, talcite::ui::Mods{.ctrl = true}));
    OUGHT(anywhere(stage.seen(), "Heat (1995) · recognized from the file name"));
}

namespace {

// Whether nothing on the screen is asked about or computed any more.
bool settled_in(const talcite::Snapshot& seen) { return !anywhere(seen, "asking the sources") && !anywhere(seen, "computing"); }

}

// Tidying up a folder inside the library: the window's title names the folder, the list holds only
// what lies in it, by its path from there, and only that is asked about; a film going out of the
// folder says so. The choice under the pane widens the list to the whole library, with paths from
// its root, and what came into view is asked about too; narrowed back, what lies outside is neither
// counted nor carried out, ticked as it is.
TRIAL("Plan window: tidying up a folder lists its items, widens to the whole library and narrows back") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-okno-planu-katalog");

    put(root, "Heat.1995.mkv", "film");
    put(root, "Kolekcja/Alien.1979.mkv", "obcy");
    put(root, "Kolekcja/Ran.1985.mkv", "ran");

    const auto source = std::make_shared<Parking>(std::map<std::string, std::vector<Candidate>>{{"alien", {movie("Alien", 1979, "348")}}});

    Plan plan = drawn_from(root);

    plan.scope = pathed("Kolekcja");

    Stage stage{std::move(plan), searched(source)};

    const std::string name = talcite::fs::to_string(root.filename());
    const std::string folder = talcite::fs::to_string(pathed(name + "/Kolekcja").make_preferred());
    const std::string alien = talcite::fs::to_string(pathed("Kolekcja/Alien.1979.mkv").make_preferred());

    OUGHT(awaited(loop, [&source] { return source->waiting().size() == 2; }));

    std::vector<std::string> asked = source->waiting();

    std::sort(asked.begin(), asked.end());

    OUGHT(asked == std::vector<std::string>{"alien", "ran"});

    talcite::Snapshot seen = stage.seen();

    OUGHT(anywhere(seen, "Tidy up: " + folder));
    OUGHT(anywhere(seen, "Alien.1979.mkv"));
    OUGHT(!anywhere(seen, alien));
    OUGHT(!anywhere(seen, "Heat.1995.mkv"));
    OUGHT(anywhere(seen, "This folder: Kolekcja"));
    OUGHT(anywhere(seen, "Whole library: " + name));
    OUGHT(anywhere(seen, "Carry out 0 · 2 waiting >"));

    OUGHT(source->released("Alien"));
    OUGHT(source->released("Ran"));
    OUGHT(awaited(loop, [&stage, &source] { return source->waiting().empty() && settled_in(stage.seen()); }));

    // Ticked by a click, Alien goes out of the folder, and the pane says so.
    seen = stage.seen();

    const int row = line_of(seen, "Alien.1979.mkv");

    OUGHT(row > 0);

    tapped(stage, column_of(read(seen, row), "[ ]") + 1, row);

    OUGHT(awaited(loop, [&stage] { return anywhere(stage.seen(), "Carry out 1 · 1 waiting >") && !anywhere(stage.seen(), "computing"); }));
    OUGHT(anywhere(stage.seen(), "Goes to: Alien (1979)"));
    OUGHT(anywhere(stage.seen(), " — outside Kolekcja"));

    // The whole library: Heat comes into view with paths from the root, and is asked about.
    seen = stage.seen();

    const int wide = line_of(seen, "Whole library: ");

    OUGHT(wide > 0);

    tapped(stage, column_of(read(seen, wide), "Whole library: ") + 1, wide);

    OUGHT(awaited(loop, [&source] { return source->waiting() == std::vector<std::string>{"heat"}; }));

    seen = stage.seen();

    OUGHT(anywhere(seen, "Tidy up: " + name));
    OUGHT(!anywhere(seen, folder));
    OUGHT(anywhere(seen, alien));
    OUGHT(anywhere(seen, "Heat.1995.mkv"));
    OUGHT(anywhere(seen, "Carry out 1 · 2 waiting >"));
    OUGHT(!anywhere(seen, " — outside"));

    OUGHT(source->released("Heat"));
    OUGHT(awaited(loop, [&stage, &source] { return source->waiting().empty() && settled_in(stage.seen()); }));

    seen = stage.seen();

    const int heat = line_of(seen, "Heat.1995.mkv");

    OUGHT(heat > 0);

    tapped(stage, column_of(read(seen, heat), "[ ]") + 1, heat);

    OUGHT(awaited(loop, [&stage] { return anywhere(stage.seen(), "Carry out 2 · 1 waiting >") && !anywhere(stage.seen(), "computing"); }));

    // Narrowed back: Heat, ticked, is out of view, uncounted and not carried out.
    seen = stage.seen();

    const int narrow = line_of(seen, "This folder: ");

    OUGHT(narrow > 0);

    tapped(stage, column_of(read(seen, narrow), "This folder: ") + 1, narrow);

    seen = stage.seen();

    OUGHT(anywhere(seen, "Tidy up: " + folder));
    OUGHT(!anywhere(seen, "Heat.1995.mkv"));
    OUGHT(anywhere(seen, "Carry out 1 · 1 waiting >"));

    clicked(*stage.window, "Carry out 1");

    const std::optional<Plan> chosen = stage.window->chosen();

    OUGHT(chosen.has_value());

    if (!chosen) return;

    SAME(chosen->placements.size(), std::size_t{1});

    if (!chosen->placements.empty()) SAME(chosen->placements.front().from, pathed("Kolekcja/Alien.1979.mkv"));
}

// In a list narrowed to a folder the rows go by their paths from it, a folder keeping its
// separator, while the item that is the folder keeps its path from the library's root; its tidy
// items are in view. The pane says when an item goes out of the folder, and only then.
TRIAL("Plan window: in a folder, rows go by their paths from it and the pane says when an item leaves it") {
    talcite::Loop loop;

    Placement folded = item("Kolekcja/Heat.1995.1080p", "Heat", 1995, "", Standing::certain);

    folded.to = pathed("Heat (1995)");
    folded.steps = {Moved{folded.from, folded.to}};
    folded.approval = approval_of(movie("Heat", 1995, "949"));

    Placement staying = item("Kolekcja/alien.mkv", "Alien", 1979, "Kolekcja/Alien (1979)/Alien (1979).mkv", Standing::certain);

    staying.approval = approval_of(movie("Alien", 1979, "348"));

    Placement holder = item("Kolekcja", "Kolekcja", 2000, "", Standing::tidy);

    holder.approval = approval_of(movie("Kolekcja", 2000, "1"));

    Plan plan = by_hand({folded, staying, holder});

    plan.scope = pathed("Kolekcja");

    Stage stage{std::move(plan)};

    const talcite::Snapshot seen = stage.seen();
    const std::string separator(1, static_cast<char>(stdfs::path::preferred_separator));

    OUGHT(anywhere(seen, "Heat.1995.1080p" + separator));
    OUGHT(!anywhere(seen, "Kolekcja" + separator + "Heat"));
    OUGHT(anywhere(seen, "alien.mkv"));
    OUGHT(!anywhere(seen, "Kolekcja" + separator + "alien.mkv"));

    const int held = line_of(seen, "Kolekcja (2000)");

    OUGHT(held > 0);

    if (held > 0) OUGHT(read(seen, held).find("Kolekcja") < read(seen, held).find("Kolekcja (2000)"));

    // The cursor stands on the folder going to Heat (1995), out of the folder; Alien goes into a
    // folder of its own inside it.
    OUGHT(anywhere(seen, " — outside Kolekcja"));
    OUGHT(pressed(stage, talcite::ui::Code::down));
    OUGHT(anywhere(stage.seen(), "Goes to: "));
    OUGHT(!anywhere(stage.seen(), " — outside"));
}

// Abort and Ask again keep to what the list shows: what the whole library left unasked counts
// while it is in view, and asking again in the folder asks only about the folder.
TRIAL("Plan window: in a folder, Abort and Ask again keep to what the list shows") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-okno-planu-przerwa");

    put(root, "Heat.1995.mkv", "film");
    put(root, "Kolekcja/Alien.1979.mkv", "obcy");
    put(root, "Kolekcja/Ran.1985.mkv", "ran");

    const auto source = std::make_shared<Parking>(std::map<std::string, std::vector<Candidate>>{});

    Plan plan = drawn_from(root);

    plan.scope = pathed("Kolekcja");

    Stage stage{std::move(plan), searched(source)};

    OUGHT(awaited(loop, [&source] { return source->waiting().size() == 2; }));

    talcite::Snapshot seen = stage.seen();

    const int wide = line_of(seen, "Whole library: ");

    OUGHT(wide > 0);

    tapped(stage, column_of(read(seen, wide), "Whole library: ") + 1, wide);

    OUGHT(awaited(loop, [&source] { return source->waiting().size() == 3; }));

    clicked(*stage.window, "Abort");

    OUGHT(awaited(loop, [&stage] { return anywhere(stage.seen(), "Ask again (3)"); }));

    // What was parked meanwhile is answered into nothing: the window gave that turn up.
    for (const char* title : {"Alien", "Ran", "Heat"}) (void)source->released(title);

    seen = stage.seen();

    const int narrow = line_of(seen, "This folder: ");

    OUGHT(narrow > 0);

    tapped(stage, column_of(read(seen, narrow), "This folder: ") + 1, narrow);

    OUGHT(anywhere(stage.seen(), "Ask again (2)"));

    clicked(*stage.window, "Ask again (2)");

    OUGHT(awaited(loop, [&source] {
        std::vector<std::string> asked = source->waiting();

        std::sort(asked.begin(), asked.end());

        return asked == std::vector<std::string>{"alien", "ran"};
    }));
}

// Widened at once, while the first preparation is still on its way, the list asks about the whole
// library once that one is over; the second preparation takes the memory of the first, so every
// answer of the window goes into the match memory.
TRIAL("Plan window: widened while the first preparation runs, every item is asked about and remembered") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-okno-planu-od-razu");

    put(root, "Heat.1995.mkv", "film");
    put(root, "Kolekcja/Alien.1979.mkv", "obcy");
    put(root, "Kolekcja/Ran.1985.mkv", "ran");

    const auto source = std::make_shared<Parking>(std::map<std::string, std::vector<Candidate>>{{"alien", {movie("Alien", 1979, "348")}}});

    Plan plan = drawn_from(root);

    plan.scope = pathed("Kolekcja");

    Stage stage{std::move(plan), searched(source)};

    const talcite::Snapshot seen = stage.seen();
    const int wide = line_of(seen, "Whole library: ");

    OUGHT(wide > 0);

    tapped(stage, column_of(read(seen, wide), "Whole library: ") + 1, wide);

    OUGHT(awaited(loop, [&source] { return source->waiting().size() == 3; }));

    for (const char* title : {"Alien", "Ran", "Heat"}) OUGHT(source->released(title));

    const stdfs::path memory = twa::shelf::den_of(root) / "matches.json";

    OUGHT(awaited(loop, [&memory] {
        std::ifstream input{memory, std::ios::binary};
        const std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

        return text.find("Alien.1979.mkv") != std::string::npos && text.find("Ran.1985.mkv") != std::string::npos &&
               text.find("Heat.1995.mkv") != std::string::npos;
    }));
}

// An item in order that lacks something stands in its own section, ticked, and says what it gets;
// the pane names its NFO and the poster's place; unticked it stays as it is, still approved, and
// the button no longer counts it.
TRIAL("Plan window: an item to fill in stands in its own section and says what it gets") {
    talcite::Loop loop;

    Placement gattaca = item("Gattaca (1997)", "Gattaca", 1997, "", Standing::tidy);

    gattaca.approval = approval_of(movie("Gattaca", 1997, "782"));
    gattaca.lacking = Lacking{gattaca.recognition->identity, {Fill{Wrote{pathed("Gattaca (1997)/Gattaca (1997).nfo"), false}}}, {Poster{pathed("Gattaca (1997)/poster")}}};

    Placement ran = item("Ran (1985)", "Ran", 1985, "", Standing::tidy);

    ran.approval = Approval{Approval::Way::stays};

    Stage stage{by_hand({gattaca, ran})};

    const talcite::Snapshot seen = stage.seen();

    OUGHT(anywhere(seen, "To fill in from the sources (1) · ticked 1"));
    OUGHT(anywhere(seen, "Tidy and approved: 1 (hidden)"));
    OUGHT(anywhere(seen, "Gattaca (1997) · approved · NFO gets filled in"));
    OUGHT(anywhere(seen, "NFO gets filled in: Gattaca (1997).nfo · poster: poster"));
    OUGHT(anywhere(seen, "Carry out 1"));

    OUGHT(pressed(stage, U' '));

    const talcite::Snapshot unticked = stage.seen();

    OUGHT(anywhere(unticked, "To fill in from the sources (1) · ticked 0"));
    OUGHT(anywhere(unticked, "approved · stays as it is"));
    OUGHT(anywhere(unticked, "stays where it is"));
}

// Space approves what the row shows: the row says so once the pool has computed it, the button
// counts it, and Carry out hands over the plan with the approval kept under the item's print. A
// click on the tick does what Space does; a click on the name only moves the cursor.
TRIAL("Plan window: Space and a click on the tick approve, Carry out hands the plan with the approval") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-okno-planu-spacja");

    put(root, "Heat.1995.mkv", "film");
    put(root, "Alien.1979.mkv", "obcy");

    Stage stage{drawn_from(root)};

    OUGHT(anywhere(stage.seen(), "Carry out 0 · 2 waiting >"));
    OUGHT(anywhere(stage.seen(), "Carry out 0"));

    OUGHT(pressed(stage, U' '));
    OUGHT(awaited(loop, [&stage] { return anywhere(stage.seen(), "· approved"); }));
    OUGHT(anywhere(stage.seen(), "Carry out 1"));
    OUGHT(anywhere(stage.seen(), "Carry out 1 · 1 waiting >"));

    // The second item: a click on its name moves the cursor there and ticks nothing; a click on
    // its tick ticks it.
    talcite::Snapshot seen = stage.seen();

    const int y = line_of(seen, "Heat.1995.mkv");

    OUGHT(y > 0);

    tapped(stage, column_of(read(seen, y), "Heat.1995.mkv") + 1, y);

    OUGHT(anywhere(stage.seen(), "Heat (1995) · recognized from the file name"));
    OUGHT(anywhere(stage.seen(), "Carry out 1 · 1 waiting >"));

    seen = stage.seen();

    tapped(stage, column_of(read(seen, y), "[ ]") + 1, y);

    OUGHT(awaited(loop, [&stage] { return anywhere(stage.seen(), "Carry out 2 >"); }));
    OUGHT(awaited(loop, [&stage] { return !anywhere(stage.seen(), "computing"); }));

    clicked(*stage.window, "Carry out 2");

    OUGHT(stage.modals->current() == nullptr);

    const std::optional<Plan> chosen = stage.window->chosen();

    OUGHT(chosen.has_value());

    if (!chosen) return;

    SAME(chosen->placements.size(), std::size_t{2});

    for (const Placement& one : chosen->placements) {
        SAME(one.standing, Standing::certain);
        OUGHT(std::any_of(one.steps.begin(), one.steps.end(), [](const Step& step) { return std::holds_alternative<Approved>(step); }));
        OUGHT(std::any_of(one.steps.begin(), one.steps.end(), [](const Step& step) { return std::holds_alternative<Wrote>(step); }));
    }
}

// The window opens at once and asks the sources in the background: what waits says so, an answer
// reaches its own row, Abort leaves the rest unasked and says so, and Ask again asks only that. When
// the asking is over, the answers go to the match memory.
TRIAL("Plan window: asked in the background, Abort leaves the rest unasked, Ask again asks it, then the button goes") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-okno-planu-pytanie");

    put(root, "solaris.mkv", "solaris");
    put(root, "stalker.mkv", "stalker");

    const auto source = std::make_shared<Parking>(std::map<std::string, std::vector<Candidate>>{
        {"solaris", {movie("Solaris", 1972, "593")}}, {"stalker", {movie("Stalker", 1979, "1398")}}});

    Stage stage{drawn_from(root), searched(source), twa::skins::read("mono").get()};

    OUGHT(stage.window->asking());
    OUGHT(awaited(loop, [&source] { return source->waiting().size() == 2; }));
    OUGHT(anywhere(stage.seen(), "asking the sources…"));
    OUGHT(anywhere(stage.seen(), "Abort"));

    // While an item is asked about, its mark turns and a light runs along its meter.
    const std::string turned = marked(stage.seen(), "[ ]", "solaris.mkv");
    const std::string lit = listed(stage.seen(), "[ ]", "solaris.mkv");

    OUGHT(!turned.empty());
    OUGHT(awaited(loop, [&stage, &turned] { return marked(stage.seen(), "[ ]", "solaris.mkv") != turned; }));
    OUGHT(awaited(loop, [&stage, &lit] { return listed(stage.seen(), "[ ]", "solaris.mkv") != lit; }));

    OUGHT(source->released("solaris"));
    OUGHT(awaited(loop, [&stage] { return anywhere(stage.seen(), "asked “"); }));

    clicked(*stage.window, "Abort");

    OUGHT(!stage.window->asking());
    OUGHT(awaited(loop, [&stage] { return anywhere(stage.seen(), "not asked, aborted"); }));
    OUGHT(anywhere(stage.seen(), "Ask again (1)"));

    // A late answer of the given-up turn reaches nobody.
    (void)source->released("stalker");
    settled(loop);
    OUGHT(anywhere(stage.seen(), "not asked, aborted"));

    clicked(*stage.window, "Ask again (1)");

    OUGHT(stage.window->asking());
    OUGHT(awaited(loop, [&source] { return source->waiting().size() == 1; }));
    OUGHT(source->released("stalker"));
    OUGHT(awaited(loop, [&stage] { return !anywhere(stage.seen(), "not asked, aborted") && !anywhere(stage.seen(), "asking the sources"); }));
    OUGHT(awaited(loop, [&root] { return stdfs::exists(root / ".twa" / "matches.json"); }));

    // With nothing to abort and nothing to ask again, the asking button goes.
    OUGHT(awaited(loop, [&stage] { return !anywhere(stage.seen(), "Abort") && !anywhere(stage.seen(), "Ask again"); }));
}

// Enter opens the decision: the candidates and the window's own offers under them. Keep the guess
// approves what the name says, and the row says it is decided; Leave this file alone keeps the item
// where it lies, for good, with the approval to stay carried out.
TRIAL("Plan window: Enter offers the candidates and the window's offers, which decide") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-okno-planu-decyzja");

    put(root, "Heat.1995.mkv", "film");
    put(root, "Ran.1985.mkv", "ran");

    Stage stage{drawn_from(root)};

    // Alphabetically Heat comes first.
    OUGHT(pressed(stage, talcite::ui::Code::enter));

    auto* window = dynamic_cast<twa::ui::CandidatesDialog*>(stage.modals->current());

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    talcite::Snapshot seen = stage.seen();

    OUGHT(anywhere(seen, "Describe it by hand…"));
    OUGHT(anywhere(seen, "Keep the guess: Heat (1995)"));
    OUGHT(anywhere(seen, "Leave this file alone"));
    OUGHT(!anywhere(seen, "Ask the sources again"));
    OUGHT(!anywhere(seen, "None of them"));

    // The list has no candidates: the first row is the first offer.
    OUGHT(pressed(stage, talcite::ui::Code::down));
    OUGHT(anywhere(stage.seen(), "It follows what its name says"));
    OUGHT(pressed(stage, talcite::ui::Code::enter));

    OUGHT(dynamic_cast<twa::ui::ReviewDialog*>(stage.modals->current()) != nullptr);
    OUGHT(awaited(loop, [&stage] { return anywhere(stage.seen(), "Heat (1995) · decided"); }));

    OUGHT(pressed(stage, talcite::ui::Code::down));
    OUGHT(pressed(stage, talcite::ui::Code::enter));
    OUGHT(dynamic_cast<twa::ui::CandidatesDialog*>(stage.modals->current()) != nullptr);

    for (int at = 0; at < 3; ++at) OUGHT(pressed(stage, talcite::ui::Code::down));

    OUGHT(anywhere(stage.seen(), "It stays where it is and does not come back"));
    OUGHT(pressed(stage, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&stage] { return anywhere(stage.seen(), "stays put, for good"); }));
    OUGHT(awaited(loop, [&stage] { return !anywhere(stage.seen(), "computing"); }));

    clicked(*stage.window, "Carry out 2");

    const std::optional<Plan> chosen = stage.window->chosen();

    OUGHT(chosen.has_value() && chosen->placements.size() == 2);

    if (!chosen || chosen->placements.size() != 2) return;

    const Placement& ran = chosen->placements[1];

    OUGHT(std::none_of(ran.steps.begin(), ran.steps.end(), [](const Step& step) { return std::holds_alternative<Moved>(step); }));

    const auto* approved = std::get_if<Approved>(&ran.steps.back());

    OUGHT(approved != nullptr);
    OUGHT(approved != nullptr && approved->after && approved->after->way == Approval::Way::stays);
}

// Describe it by hand opens the card form for what the item is; its description is the item's
// decision, an entry by hand, and the row shows the new title once computed.
TRIAL("Plan window: a description by hand is the item's decision") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-okno-planu-opis");

    put(root, "Heat.1995.mkv", "film");

    Stage stage{drawn_from(root)};

    OUGHT(pressed(stage, talcite::ui::Code::enter));
    OUGHT(pressed(stage, talcite::ui::Code::enter));

    auto* card = dynamic_cast<twa::ui::CardDialog*>(stage.modals->current());

    OUGHT(card != nullptr);

    if (card == nullptr) return;

    std::vector<talcite::ui::Field*> fields;

    gathered(*card, fields);

    OUGHT(!fields.empty());

    if (fields.empty()) return;

    fields.front()->text("Gorączka");

    clicked(*card, "Use this description");

    OUGHT(dynamic_cast<twa::ui::ReviewDialog*>(stage.modals->current()) != nullptr);
    OUGHT(awaited(loop, [&stage] { return anywhere(stage.seen(), "Gorączka (1995) · decided"); }));
    OUGHT(anywhere(stage.seen(), "Gorączka (1995) — entered by hand"));
}

// A copy of another film opens the clash window of a copy, with To the trash, Replace, Keep both
// and Skip, and To the trash ticks it; another version opens the clash window, with What is it… in
// place of Abort, and an answer computes the item anew.
TRIAL("Plan window: a copy asks about the trash, another version asks beside or in its place") {
    talcite::Loop loop;

    Placement copy = item("Heat.kopia.mkv", "Heat", 1995, "", Standing::doubtful);

    copy.twin = pathed("Heat (1995)/Heat (1995).mkv");

    Placement other = item("Alien.1979.mkv", "Alien", 1979, "Alien (1979)/Alien (1979) - 1080p.mkv", Standing::doubtful);

    other.rival = pathed("Alien (1979)/Alien (1979).mkv");

    Stage stage{by_hand({copy, other})};

    OUGHT(pressed(stage, talcite::ui::Code::enter));

    OUGHT(awaited(loop, [&stage] { return dynamic_cast<twa::ui::ClashDialog*>(stage.modals->current()) != nullptr; }));
    OUGHT(anywhere(stage.seen(), "This film lies in the library a second time"));
    OUGHT(anywhere(stage.seen(), "THIS COPY"));
    OUGHT(anywhere(stage.seen(), "Keep both"));
    OUGHT(!anywhere(stage.seen(), "Keep both…"));
    OUGHT(!anywhere(stage.seen(), "What is it…"));

    clicked(*stage.modals->current(), "To the trash");

    OUGHT(anywhere(stage.seen(), "Carry out 1 · 1 waiting >"));

    OUGHT(pressed(stage, talcite::ui::Code::down));
    OUGHT(pressed(stage, talcite::ui::Code::enter));

    OUGHT(awaited(loop, [&stage] { return dynamic_cast<twa::ui::ClashDialog*>(stage.modals->current()) != nullptr; }));
    OUGHT(anywhere(stage.seen(), "already holds another version of this film"));
    OUGHT(anywhere(stage.seen(), "What is it…"));
    OUGHT(!anywhere(stage.seen(), "Abort"));

    clicked(*stage.modals->current(), "Replace");

    OUGHT(anywhere(stage.seen(), "computing…"));
    OUGHT(anywhere(stage.seen(), "Carry out 2 >"));
}

// Keep both in the clash window of a copy answers at once, with no step for the names: both copies
// stay where they lie, and the item is computed anew.
TRIAL("Plan window: Keep both in the window of a copy asks for no names") {
    talcite::Loop loop;

    Placement copy = item("Heat.kopia.mkv", "Heat", 1995, "", Standing::doubtful);

    copy.twin = pathed("Heat (1995)/Heat (1995).mkv");

    Stage stage{by_hand({copy})};

    OUGHT(pressed(stage, talcite::ui::Code::enter));

    OUGHT(awaited(loop, [&stage] { return dynamic_cast<twa::ui::ClashDialog*>(stage.modals->current()) != nullptr; }));

    if (stage.modals->current() == nullptr) return;

    clicked(*stage.modals->current(), "Keep both");

    OUGHT(dynamic_cast<twa::ui::ReviewDialog*>(stage.modals->current()) != nullptr);
    OUGHT(anywhere(stage.seen(), "Being computed"));
}

// Esc closes a window where nothing was done at once; after a tick it asks, and No keeps the window
// with what was decided.
TRIAL("Plan window: Esc asks before losing what was decided") {
    talcite::Loop loop;

    {
        Stage stage{by_hand({item("Heat.1995.mkv", "Heat", 1995, "Heat (1995)/Heat (1995).mkv", Standing::certain)})};

        OUGHT(pressed(stage, talcite::ui::Code::escape));
        OUGHT(stage.modals->current() == nullptr);
    }

    Placement copy = item("Heat.kopia.mkv", "Heat", 1995, "", Standing::doubtful);

    copy.twin = pathed("Heat (1995)/Heat (1995).mkv");

    Stage stage{by_hand({copy})};

    OUGHT(pressed(stage, U' '));
    OUGHT(anywhere(stage.seen(), "Carry out 1 >"));
    OUGHT(pressed(stage, talcite::ui::Code::escape));

    OUGHT(dynamic_cast<twa::ui::Question*>(stage.modals->current()) != nullptr);
    OUGHT(anywhere(stage.seen(), "Close the plan without carrying anything out?"));

    clicked(*stage.modals->current(), "No");

    OUGHT(dynamic_cast<twa::ui::ReviewDialog*>(stage.modals->current()) != nullptr);
    OUGHT(anywhere(stage.seen(), "Carry out 1 >"));

    OUGHT(pressed(stage, talcite::ui::Code::escape));

    clicked(*stage.modals->current(), "Yes");

    OUGHT(stage.modals->current() == nullptr);
    OUGHT(!stage.window->chosen().has_value());
}

// Undoing decides nothing: the rows say where things go back, Space ticks only what is ready, and
// Enter opens nothing.
TRIAL("Plan window: undo shows where things go back and ticks only what is ready") {
    talcite::Loop loop;

    Placement back = item("Heat (1995)/Heat (1995).mkv", "Heat", 1995, "Heat.1995.mkv", Standing::certain);
    Placement gone = item("Ran.mkv", "Ran", 1985, "", Standing::unknown);

    back.to = pathed("Heat.1995.mkv");
    back.recognition.reset();
    gone.recognition.reset();
    gone.steps.clear();

    Stage stage{by_hand({back, gone}, Cause::undo)};

    const talcite::Snapshot seen = stage.seen();

    OUGHT(anywhere(seen, "To undo (1)"));
    OUGHT(anywhere(seen, "Gone (1)"));
    OUGHT(anywhere(seen, "Heat.1995.mkv"));
    OUGHT(anywhere(seen, "Undo 1"));

    OUGHT(pressed(stage, U' '));
    OUGHT(anywhere(stage.seen(), "Undo 0"));
    OUGHT(pressed(stage, U' '));
    OUGHT(anywhere(stage.seen(), "Undo 1"));

    OUGHT(pressed(stage, talcite::ui::Code::down));
    OUGHT(pressed(stage, U' '));
    OUGHT(anywhere(stage.seen(), "Undo 1"));

    OUGHT(pressed(stage, talcite::ui::Code::enter));
    OUGHT(dynamic_cast<twa::ui::ReviewDialog*>(stage.modals->current()) != nullptr);
}

// Every row carries the mark of how it stands, the same as the panel's lens shows: a guess waits (?),
// a source proposes (*), an approved item moves (+), a clash is blocked (!). The headings start where
// the names do. The name and the words share the room two to three, so long words keep more of
// themselves than a long name.
TRIAL("Plan window: each row has the mark of how it stands, and the name and the words share the row two to three") {
    talcite::Loop loop;

    const std::string title = "The Assassination of Jesse James by the Coward Robert Ford";
    const std::string name = "The.Assassination.of.Jesse.James.by.the.Coward.Robert.Ford.2007.1080p.mkv";

    Placement jesse = item(name, title, 2007, "Jesse (2007)/Jesse (2007).mkv", Standing::doubtful);
    Placement alien = item("Alien.mkv", "Alien", 1979, "Alien (1979)/Alien (1979).mkv", Standing::certain);
    Placement matrix = item("matrix.mkv", "Matrix", 1999, "Matrix (1999)/Matrix (1999).mkv", Standing::doubtful);
    Placement taken = item("heat.mkv", "Heat", 1995, "Heat (1995)/Heat (1995).mkv", Standing::clashing);

    alien.approval = approval_of(movie("Alien", 1979, "348"));
    matrix.candidates = {Ranked{movie("Matrix", 1999, "603"), 1.0}};
    matrix.chosen = 0;

    Stage stage{by_hand({jesse, alien, matrix, taken}), std::nullopt, twa::skins::read("mono").get()};

    const talcite::Snapshot seen = stage.seen();

    SAME(marked(seen, "[ ]", name.substr(0, 20)), std::string{"?"});
    SAME(marked(seen, "[x]", "Alien.mkv"), std::string{"+"});
    SAME(marked(seen, "[ ]", "matrix.mkv"), std::string{"*"});
    SAME(marked(seen, "[ ]", "heat.mkv"), std::string{"!"});

    const std::string line = listed(seen, "[ ]", name.substr(0, 20));
    const int named = column_of(line, name.substr(0, 20));
    const int worded = column_of(line, title.substr(0, 20));

    OUGHT(named > 0);
    OUGHT(worded > named);

    // The name is cut at its column, one cell before the words; of the words, as much as their
    // column holds stands on the line.
    const int name_wide = worded - named - 1;

    std::size_t kept = 0;

    for (std::size_t much = 1; much <= title.size(); ++much)
        if (line.find(title.substr(0, much)) != std::string::npos) kept = much;

    const int words_wide = static_cast<int>(kept);

    OUGHT(words_wide < static_cast<int>(title.size()));
    SAME(name_wide, (name_wide + words_wide) * 2 / 5);

    SAME(column_of(read(seen, line_of(seen, "To approve")), "To approve"), named);
}

// The mark follows the tick: Space approves a guess, and once computed the item moves, so it is
// certain; the tick taken back leaves it waiting again. The words that say "computing" are cut at
// the column here, so the trial waits for the mark.
TRIAL("Plan window: the mark follows the tick") {
    talcite::Loop loop;

    const std::string name = "The.Assassination.of.Jesse.James.by.the.Coward.Robert.Ford.2007.1080p.mkv";
    const stdfs::path root = nooked("twa-przeglad-znak");

    put(root, name, "film");

    Stage stage{drawn_from(root), std::nullopt, twa::skins::read("mono").get()};

    SAME(marked(stage.seen(), "[ ]", name.substr(0, 20)), std::string{"?"});

    OUGHT(pressed(stage, U' '));
    OUGHT(awaited(loop, [&stage, &name] { return marked(stage.seen(), "[x]", name.substr(0, 20)) == "+"; }));

    OUGHT(pressed(stage, U' '));
    OUGHT(awaited(loop, [&stage, &name] { return marked(stage.seen(), "[ ]", name.substr(0, 20)) == "?"; }));
}

// The arrow right unfolds an item's files under its row, the same rows the history window unfolds:
// the folder, each file beneath the item's folders, a folder emptied to the trash; before that the
// pane says how many there are. The cursor walks them; on a file the pane gives where it lies and
// where it goes, in full, and the arrow left, from the item or from a file, folds them with the
// cursor back on the item. Ctrl with the arrows does it for the whole section.
TRIAL("Plan window: the arrow right unfolds an item's files under it, the arrow left folds them") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-przeglad-pliki");

    put(root, "Alien.1979.1080p.BluRay/Alien.1979.1080p.BluRay.mkv", "film");
    put(root, "Alien.1979.1080p.BluRay/Alien.1979.1080p.BluRay.en.srt", "napisy");
    put(root, "Ziemia.obiecana.1975/CD1/Ziemia.obiecana.1975.CD1.avi", "jeden");
    put(root, "Ziemia.obiecana.1975/CD2/Ziemia.obiecana.1975.CD2.avi", "dwa");
    put(root, "Heat.1995.mkv", "film");

    Stage stage{drawn_from(root), std::nullopt, twa::skins::read("mono").get()};

    talcite::Snapshot seen = stage.seen();

    OUGHT(!listed(seen, "[ ]", native("Alien.1979.1080p.BluRay/")).empty());
    OUGHT(anywhere(seen, "→ 3 files · stays where it is"));
    OUGHT(!anywhere(seen, "Alien (1979).en.srt"));

    OUGHT(pressed(stage, talcite::ui::Code::right));

    seen = stage.seen();

    OUGHT(row(seen, "1080p.BluRay.en.srt").find("Alien (1979).en.srt") != std::string::npos);
    OUGHT(anywhere(seen, "Alien (1979) · recognized from the file name"));
    OUGHT(!anywhere(seen, "(to the trash)"));

    OUGHT(pressed(stage, talcite::ui::Code::down));
    OUGHT(anywhere(stage.seen(), "From: " + native("Alien.1979.1080p.BluRay/")));
    OUGHT(anywhere(stage.seen(), "To: " + native("Alien (1979)/")));

    OUGHT(pressed(stage, talcite::ui::Code::down));

    seen = stage.seen();

    OUGHT(anywhere(seen, "From: " + native("Alien.1979.1080p.BluRay/Alien.1979.1080p.BluRay.mkv")));
    OUGHT(anywhere(seen, "To: " + native("Alien (1979)/Alien (1979).mkv")));
    OUGHT(anywhere(seen, "← folds · Space and Enter act on the whole item"));

    OUGHT(pressed(stage, talcite::ui::Code::left));

    seen = stage.seen();

    OUGHT(!anywhere(seen, "Alien (1979).en.srt"));
    OUGHT(anywhere(seen, "→ 3 files · stays where it is"));

    OUGHT(pressed(stage, talcite::ui::Code::right, talcite::ui::Mods{.ctrl = true}));

    seen = stage.seen();

    OUGHT(anywhere(seen, "Alien (1979).en.srt"));
    OUGHT(anywhere(seen, native("Heat (1995)/Heat (1995).mkv")));
    OUGHT(row(seen, "(to the trash)").find("CD1") != std::string::npos);
    OUGHT(anywhere(seen, "Ziemia obiecana (1975) - part2.avi"));

    OUGHT(pressed(stage, talcite::ui::Code::left, talcite::ui::Mods{.ctrl = true}));

    seen = stage.seen();

    OUGHT(!anywhere(seen, "(to the trash)"));
    OUGHT(!anywhere(seen, "Alien (1979).en.srt"));
    OUGHT(anywhere(seen, "→ 3 files · stays where it is"));
}

// Space and Enter on a file act on its item. Space approves it; while the item is computed its
// files give way to one row, and the cursor, whose file is gone, goes to the item. Computed, the
// files come back, without the new NFO approving added, which every item going to its place gets.
// The pane says the guess from the name was approved, not entered by hand.
TRIAL("Plan window: Space on a file approves its item, whose files give way to one row while it is computed") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-przeglad-pliki-spacja");

    put(root, "Alien.1979.1080p.BluRay/Alien.1979.1080p.BluRay.mkv", "film");
    put(root, "Alien.1979.1080p.BluRay/Alien.1979.1080p.BluRay.en.srt", "napisy");

    Stage stage{drawn_from(root), std::nullopt, twa::skins::read("mono").get()};

    OUGHT(pressed(stage, talcite::ui::Code::right));
    OUGHT(pressed(stage, talcite::ui::Code::down));
    OUGHT(pressed(stage, talcite::ui::Code::down));
    OUGHT(anywhere(stage.seen(), "← folds · Space and Enter act on the whole item"));

    OUGHT(pressed(stage, U' '));

    talcite::Snapshot seen = stage.seen();

    OUGHT(anywhere(seen, "Carry out 1 >"));
    OUGHT(!anywhere(seen, "Alien (1979).en.srt"));
    OUGHT(anywhere(seen, "Alien (1979) · recognized from the file name, approved"));
    OUGHT(!anywhere(seen, "← folds"));

    OUGHT(awaited(loop, [&stage] { return !anywhere(stage.seen(), "computing"); }));

    seen = stage.seen();

    OUGHT(anywhere(seen, "Alien (1979).en.srt"));
    OUGHT(!anywhere(seen, "Alien (1979).nfo"));
    OUGHT(anywhere(seen, "→ 3 files · Goes to: " + native("Alien (1979)/")));
    OUGHT(anywhere(seen, "Alien (1979) · recognized from the file name, approved"));
}

// A file's row keeps the end of a long name, elided from the start: the extension and the language
// of a subtitle stay in view, and the pane on that row says the whole path.
TRIAL("Plan window: a file's row elides a long name from the start") {
    talcite::Loop loop;

    const std::string folder = "The.Lord.of.the.Rings.The.Fellowship.of.the.Ring.2001.EXTENDED.1080p.BluRay.x264";

    Placement lord = item(folder, "The Lord of the Rings: The Fellowship of the Ring", 2001, "", Standing::doubtful);

    lord.to = pathed("The Lord of the Rings (2001)");
    lord.steps = {Moved{lord.from, lord.to},
                  Moved{lord.to / pathed(folder + ".en.srt"), lord.to / pathed("The Lord of the Rings (2001).en.srt")}};

    Stage stage{by_hand({lord}), std::nullopt, twa::skins::read("mono").get()};

    OUGHT(pressed(stage, talcite::ui::Code::right));

    const std::string line = row(stage.seen(), "BluRay.x264.en.srt");

    OUGHT(!line.empty());
    OUGHT(line.find("The.Lord.of.the.Rings.The.Fellowship") == std::string::npos);
    OUGHT(line.find("The Lord of the Rings (2001).en.srt") != std::string::npos);

    OUGHT(pressed(stage, talcite::ui::Code::down));
    OUGHT(pressed(stage, talcite::ui::Code::down));
    OUGHT(anywhere(stage.seen(), "x264.en.srt"));
    OUGHT(anywhere(stage.seen(), "To: " + native("The Lord of the Rings (2001)/The Lord of the Rings (2001).en.srt")));
}

// Undoing unfolds as well, and Space on a file ticks its item there too.
TRIAL("Plan window: undoing unfolds an item's files, and Space on a file ticks the item") {
    talcite::Loop loop;

    Placement back = item("Heat (1995)/Heat (1995).mkv", "Heat", 1995, "Heat.1995.mkv", Standing::certain);

    back.to = pathed("Heat.1995.mkv");
    back.recognition.reset();

    Stage stage{by_hand({back}, Cause::undo)};

    const auto counted = [](const talcite::Snapshot& seen, const std::string& text) {
        int made = 0;

        for (int y = 0; y < seen.size().high; ++y)
            if (read(seen, y).find(text) != std::string::npos) ++made;

        return made;
    };

    SAME(counted(stage.seen(), native("Heat (1995)/Heat (1995).mkv")), 1);
    OUGHT(anywhere(stage.seen(), "Undo 1"));

    OUGHT(pressed(stage, talcite::ui::Code::right));
    SAME(counted(stage.seen(), native("Heat (1995)/Heat (1995).mkv")), 2);

    OUGHT(pressed(stage, talcite::ui::Code::down));
    OUGHT(pressed(stage, U' '));
    OUGHT(anywhere(stage.seen(), "Undo 0"));
}

// What the window says whole fits in 80 columns in every language: the headings of the sections
// with their counts, the column, the pane's sentence while the sources are asked, the line of keys,
// and the buttons and controls. A row may be cut at its column; the pane says it whole.
TRIAL("Plan window: the headings, the key line and the buttons fit in 80 columns in every language") {
    talcite::Loop loop;

    std::vector<std::string> tongues;
    std::error_code why;

    for (const auto& file : stdfs::directory_iterator{stdfs::path{__FILE__}.parent_path().parent_path() / "lang", why})
        if (file.path().extension() == ".json") tongues.push_back(talcite::fs::to_string(file.path().stem()));

    OUGHT(tongues.size() >= 14);

    const auto source = std::make_shared<Parking>(std::map<std::string, std::vector<Candidate>>{});

    Placement heat = item("Heat.1995.mkv", "Heat", 1995, "Heat (1995)/Heat (1995).mkv", Standing::doubtful);
    Placement alien = item("Alien.1979.mkv", "Alien", 1979, "Alien (1979)/Alien (1979).mkv", Standing::certain);
    Placement ran = item("Ran (1985)", "Ran", 1985, "", Standing::tidy);
    Placement gattaca = item("Gattaca (1997)", "Gattaca", 1997, "", Standing::tidy);

    alien.approval = approval_of(movie("Alien", 1979, "348"));
    ran.approval = Approval{Approval::Way::stays};
    gattaca.approval = approval_of(movie("Gattaca", 1997, "782"));
    gattaca.lacking = Lacking{gattaca.recognition->identity, {Fill{Wrote{pathed("Gattaca (1997)/Gattaca (1997).nfo"), false}}}, {Poster{pathed("Gattaca (1997)/poster")}}};

    for (const std::string& code : tongues) {
        std::optional<Bundled> tongue;

        if (code != "en-US") tongue.emplace(code);

        SAME(outcome(loop, twa::Lang::instance().read(code)), std::string{});

        const twa::Lang& said = twa::Lang::instance();

        Stage stage{by_hand({heat, alien, ran, gattaca}), searched(source)};

        OUGHT(awaited(loop, [&source] { return !source->waiting().empty(); }));

        const talcite::Snapshot shown = stage.render({{0, 0}, {80, 24}});

        // The list may be longer than the room: its end is looked at too.
        (void)pressed(stage, talcite::ui::Code::end);

        const talcite::Snapshot ended = stage.render({{0, 0}, {80, 24}});

        const std::string carry = twa::filled(said.get("plan", "carry", "text"), {"2"});

        for (const std::string& each :
             {twa::filled(said.get("review", "section", "approve"), {"1", "0"}), twa::filled(said.get("review", "section", "move"), {"1", "1"}),
              twa::filled(said.get("review", "section", "fill"), {"1", "1"}),
              twa::filled(said.get("review", "hidden"), {"1"}), said.get("review", "column"),
              twa::filled(said.get("review", "pane", "asking"), {twa::filled(said.get("review", "quoted", "dated"), {"Heat", "1995"})}),
              said.get("review", "keys", "tidy"), carry, said.get("review", "halt", "text"),
              said.get("dialog", "cancel", "text"), said.get("plan", "confidence", "title")})
            if (!anywhere(shown, each) && !anywhere(ended, each)) ::tal::testing::fell(__FILE__, __LINE__, code + ": does not fit: " + each);

        // Tidying up a folder: its tidy item in view, the choice of the folder or the whole library
        // under the pane.
        {
            const Placement inner = item("Ran (1985)/Heat.1995.mkv", "Heat", 1995, "Heat (1995)/Heat (1995).mkv", Standing::doubtful);

            Plan folder = by_hand({inner, alien, ran, gattaca});

            folder.scope = pathed("Ran (1985)");

            Stage narrowed{std::move(folder)};

            const talcite::Snapshot one = narrowed.render({{0, 0}, {80, 24}});

            for (const std::string& each : {twa::filled(said.get("review", "section", "tidy"), {"1", "1"}),
                                            twa::filled(said.get("review", "scope", "folder"), {"Ran (1985)"}),
                                            twa::filled(said.get("review", "scope", "library"), {"biblioteka"})})
                if (!anywhere(one, each)) ::tal::testing::fell(__FILE__, __LINE__, code + ": does not fit: " + each);
        }

        (void)source->released("Heat");

        // Answered, nothing is left to abort or to ask again, and the button goes.
        OUGHT(awaited(loop, [&stage, &said] { return !anywhere(stage.render({{0, 0}, {80, 24}}), said.get("review", "halt", "text")); }));
        OUGHT(!anywhere(stage.render({{0, 0}, {80, 24}}), twa::filled(said.get("review", "ask", "text"), {"0"})));
    }

    SAME(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}

// A window of one section shows no heading: the cursor stands on the first item, the key line says
// that + and - take all of it, and the drop's window says where things are dropped. The meter in
// the row is a mark laid over its cell, in the level's role, and the words color only the reason
// the item waits, in the role of its mark. There is no report.
TRIAL("Plan window: one section has no heading, the meter and the reason are marks of their cells") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-okno-planu-sekcja");

    put(root, "solaris.mkv", "solaris");
    put(root, "stalker.mkv", "stalker");

    const auto source = std::make_shared<Parking>(std::map<std::string, std::vector<Candidate>>{
        {"solaris", {movie("Solaris", 1972, "593"), movie("Solaris", 2002, "2103")}}, {"stalker", {movie("Stalker", 1979, "1398")}}});

    Stage stage{drawn_from(root), searched(source), twa::skins::read("mono").get()};

    OUGHT(awaited(loop, [&source] { return source->waiting().size() == 2; }));
    OUGHT(source->released("solaris"));
    OUGHT(source->released("stalker"));
    OUGHT(awaited(loop, [&stage] { return !anywhere(stage.seen(), "asking the sources") && !anywhere(stage.seen(), "computing"); }));

    const talcite::Snapshot seen = stage.seen();

    OUGHT(!anywhere(seen, "To approve ("));
    OUGHT(anywhere(seen, "Space approve · Enter decide · +/- all · F1 help"));
    OUGHT(!anywhere(seen, "Report"));
    OUGHT(anywhere(seen, "Confidence"));

    // The cursor stands on the first item: the pane speaks of it, with how sure, on what grounds,
    // and how well the candidates fit.
    OUGHT(anywhere(seen, "Asked about “solaris”: 2 candidates. Match 1.00; the second candidate, Solaris (2002): 1.00."));
    OUGHT(anywhere(seen, "based on the file name"));

    // In the mono skin the meter's lit segments are plain and its empty ones faint; the reason
    // takes the bold of the waiting mark, and the words around it do not. The cursor goes down, so
    // the row is drawn in its own roles.
    OUGHT(pressed(stage, talcite::ui::Code::down));

    const talcite::Snapshot below = stage.seen();

    int y = 0;

    while (y < below.size().high && read(below, y).find("solaris.mkv") == std::string::npos) ++y;

    const std::string line = read(below, y);

    // The cell of the n-th letter of the row as `read` gives it, which skips the empty halves of
    // wide cells; the row holds only ASCII before the words, and the frame.
    const auto column = [&below, y](int nth) {
        for (int at = 0; at < below.size().wide; ++at)
            if (below.at({at, y}).letter != 0 && nth-- == 0) return at;

        return -1;
    };

    // The n-th letter of the row for a byte of it.
    const auto letter_of = [&line](std::size_t byte) {
        int made = 0;

        for (std::size_t at = 0; at < byte; ++at)
            if ((static_cast<unsigned char>(line[at]) & 0xC0U) != 0x80U) ++made;

        return made;
    };

    const std::size_t meter = line.find("[ ] ===..");

    OUGHT(meter != std::string::npos);

    const int segments = letter_of(meter + 4);

    for (int at = 0; at < 3; ++at) OUGHT(!below.at({column(segments + at), y}).style.faint);
    for (int at = 3; at < 5; ++at) OUGHT(below.at({column(segments + at), y}).style.faint);

    const std::size_t byte = line.find("several fit");

    OUGHT(byte != std::string::npos);
    OUGHT(below.at({column(letter_of(byte)), y}).style.bold);
    OUGHT(!below.at({column(letter_of(byte) - 3), y}).style.bold);
}
