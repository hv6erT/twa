#include "twa/plan.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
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
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/field.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/message.hpp"
#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "talcite/seam.hpp"
#include "talcite/select.hpp"
#include "twa/codecs.hpp"
#include "twa/event.hpp"
#include "twa/history.hpp"
#include "twa/historydialog.hpp"
#include "twa/order.hpp"
#include "twa/outcomedialog.hpp"
#include "twa/panels.hpp"
#include "twa/recall.hpp"
#include "twa/reviewdialog.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"
#include "twa/source.hpp"

#include "image.hpp"
#include "libraries.hpp"
#include "prompts.hpp"
#include "xml.hpp"

#include "assent.hpp"
#include "drafts.hpp"
#include "tal/testing.hpp"
#include "stage.hpp"

// Dropping in from outside: the plan for things from outside the library (to their place in the
// layout, or as they are), its execution file by file (`Brought`), F6 with an empty source folder,
// undo to the trash, matching without the library's memory, and the way through F5 on screen.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

// A path from UTF-8 text.
stdfs::path pathed(const std::string& one) { return talcite::fs::from_string(one); }

// The XML codec over pugixml, for NFO files.
twa::codecs::Xml coded() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

// Writes a file under `root`, creating its folders, and gives its path.
stdfs::path put(const stdfs::path& root, const std::string& relative, const std::string& content = "x") {
    const stdfs::path where = root / pathed(relative);

    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << content;

    return where;
}

// Writes a large file of `much` bytes of one letter under `root`, a mebibyte at a time, and gives
// its path. No trial then holds the whole file in memory: in a 32-bit program under the address
// sanitizer, whose quarantine keeps what was freed, one block of 64 MiB need not be found.
stdfs::path bulky(const stdfs::path& root, const std::string& relative, std::size_t much) {
    const stdfs::path where = root / pathed(relative);

    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream out{where, std::ios::binary};
    const std::string piece(std::size_t{1} << 20, 'x');

    for (std::size_t left = much; left > 0;) {
        const std::size_t now = std::min(left, piece.size());

        out.write(piece.data(), static_cast<std::streamsize>(now));

        left -= now;
    }

    return where;
}

// The whole contents of a file; empty when it cannot be read.
std::string inside(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    return {std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

// Whether anything, a dangling link included, stands at the path.
bool there(const stdfs::path& where) {
    std::error_code why;

    return stdfs::exists(stdfs::symlink_status(where, why));
}

// Whether nothing stands at the path any more. On Windows a file deleted while someone still holds
// it lingers as pending deletion, and the system refuses to say anything about it; that is not
// gone yet, and asking without an error code would throw. A missing path may come with its own
// error code, which says just that.
bool gone(const stdfs::path& where) {
    std::error_code why;

    return !stdfs::exists(stdfs::symlink_status(where, why)) && (!why || why == std::errc::no_such_file_or_directory);
}

// A library in the trials folder, with `.twa`, and beside it a folder of "downloads".
struct Ground {
    stdfs::path root;
    stdfs::path down;
    Library on;

    // Founds a Jellyfin film library named after the trial, next to an empty downloads folder.
    explicit Ground(std::string_view name)
        : root(nooked(std::string{name} + "-lib")), down(nooked(std::string{name} + "-dl")),
          on{root, Layout::jellyfin, Realm::film, true} {
        founded(on, twa::codecs::json()).get();
    }

    // The library writing no NFO, so an approval brings the files alone.
    [[nodiscard]] Library quiet() const {
        Library made = on;

        made.described = false;

        return made;
    }
};

// The first row of the screen with the text, or -1.
int line_of(const talcite::Snapshot& seen, std::string_view text) {
    for (int y = 0; y < seen.size().high; ++y)
        if (read(seen, y).find(text) != std::string::npos) return y;

    return -1;
}

// The first column of the row where the text stands, cell by cell, or -1.
int column_of(const talcite::Snapshot& seen, int y, std::u32string_view text) {
    for (int x = 0; x + static_cast<int>(text.size()) <= seen.size().wide; ++x) {
        std::size_t at = 0;

        while (at < text.size() && seen.at({x + static_cast<int>(at), y}).letter == text[at]) ++at;

        if (at == text.size()) return x;
    }

    return -1;
}

// A click as it comes from the terminal: a press and a release in one cell, at `when`. The root
// turns two clicks in one cell in quick succession into a double click, so clicks meant apart are
// given times far apart.
void clicked(talcite::ui::Root& top, talcite::ui::Spot at,
             std::chrono::steady_clock::time_point when = std::chrono::steady_clock::now()) {
    for (const talcite::ui::Press press : {talcite::ui::Press::down, talcite::ui::Press::up}) {
        talcite::ui::MouseEvent what{at, press, talcite::ui::Mouse::left, {}, when};

        (void)top.dispatch(what);
    }
}

// The plan's item that comes from `origin`; throws when there is none.
const Placement& from(const Plan& plan, const stdfs::path& origin) {
    for (const Placement& one : plan.placements)
        if (one.from == origin) return one;

    throw std::runtime_error{"There is no item " + talcite::fs::to_string(origin) + "."};
}

// The step without the trace of the file it left, so that a step from an entry compares with one
// written out in a trial.
Step untraced(Step step) {
    std::visit(
        [](auto& one) {
            if constexpr (requires { one.trace; }) one.trace.reset();
        },
        step);

    return step;
}

// Whether the steps contain this one, traces aside.
bool has(const std::vector<Step>& steps, const Step& wanted) {
    return std::any_of(steps.begin(), steps.end(), [&wanted](const Step& one) { return untraced(one) == untraced(wanted); });
}

// The position of the step among the steps, or their count when it is missing.
std::size_t place_of(const std::vector<Step>& steps, const Step& wanted) {
    return static_cast<std::size_t>(std::find(steps.begin(), steps.end(), wanted) - steps.begin());
}

// The plan as the window hands it back: the ticked items as certain.
Plan ticked(Plan plan) {
    for (Placement& one : plan.placements)
        if (one.standing != Standing::clashing) one.standing = Standing::certain;

    plan.clashes.clear();

    return plan;
}

// The history of the library at `root`.
History chronicle(const stdfs::path& root) { return History{root, twa::codecs::json()}; }

// A TMDB candidate for Heat (1995) under its Polish title, with the original title beside it.
Candidate heat() {
    Candidate made;

    made.source = "tmdb";
    made.id = "949";
    made.card.identity.kind = Kind::movie;
    made.card.identity.title = "Gorączka";
    made.card.identity.years.from = 1995;
    made.card.description.set(Trait::original, Value{std::string{"Heat"}});

    return made;
}

// A fake source that always finds the same candidate. Its details can fail (`silent`) or wait for
// `released` (`holding`), which then fails them.
class Answering : public Source {
public:
    // The source's name.
    [[nodiscard]] std::string_view name() const override { return "Atrapa"; }

    // Pretends to be TMDB.
    [[nodiscard]] std::string_view id() const override { return "tmdb"; }

    // Suits every kind.
    [[nodiscard]] bool suits(Kind) const override { return true; }

    // Always finds Heat.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        return talcite::ready(std::vector<Candidate>{heat()});
    }

    // The details add an outline, which shows that they arrived before execution (`readied`).
    [[nodiscard]] talcite::Promise<Card> detail_card(Candidate one, Tongue) {
        if (holding.load()) {
            auto [made, settle] = talcite::promised<Card>();

            const std::lock_guard<std::mutex> held{guard_};

            parked_.push_back(std::move(settle));

            return std::move(made);
        }

        if (silent.load())
            return talcite::failed<Card>(std::make_exception_ptr(SourceTrouble{SourceTrouble::Why::broken, "The fake is silent."}));

        return talcite::run(talcite::io(), [one]() -> Card {
            Card made = one.card;

            made.description.set(Trait::outline, Value{std::string{"Ze szczegółów."}});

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

    // Has no posters.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::failed<talcite::Bytes>(std::make_exception_ptr(std::runtime_error{"No posters here."}));
    }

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

    // Lets go when a trial ends, failed or not (`Freed`).
    void let_go() { released(); }

    std::atomic<bool> holding{false};
    std::atomic<bool> silent{false};

private:
    mutable std::mutex guard_;
    std::vector<talcite::Settle<Card>> parked_;
};

// The first button with this text under the node, or null.
talcite::ui::Button* button(talcite::ui::Node& under, const std::string& text) {
    if (auto* mine = dynamic_cast<talcite::ui::Button*>(&under); mine != nullptr && mine->text() == text) return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Button* found = button(*under.children()[at], text); found != nullptr) return found;

    return nullptr;
}

// Waits until the topmost window over the panels is a `T`.
template <typename T>
bool showing(talcite::Loop& loop, const twa::ui::Panels& one) {
    return awaited(loop, [&one] { return dynamic_cast<T*>(one.modals()->current()) != nullptr; });
}

// Waits until the panel shows `until` with its entries read, and in a library its shelf items.
bool turned(talcite::Loop& loop, const twa::ui::Panel& one, const stdfs::path& until) {
    return awaited(loop, [&one, &until] { return one.where() == until && !one.entries().empty() && !one.shelving(); });
}

}

// A film with a proper name, approved, is certain and goes to its place in the layout: the folder is
// made, the video and subtitles come under new names. The plan remembers where it was pointed and
// whether it is F6.
TRIAL("Drop in: a well-named film goes to its place in the layout, with subtitles") {
    const Ground ground{"twa-wrzut-uklad"};

    const stdfs::path video = put(ground.down, "Heat (1995).mkv");
    const stdfs::path subs = put(ground.down, "Heat (1995).pl.srt");

    const Plan plan = approving(dropped(ground.quiet(), {video}, ground.root, true, coded()).get());

    OUGHT(plan.cause == Cause::drop);
    OUGHT(plan.moving);
    OUGHT(plan.into.empty());
    SAME(plan.placements.size(), std::size_t{1});

    const Placement& one = plan.placements.front();

    OUGHT(one.standing == Standing::certain);
    SAME(one.from, video);
    SAME(one.to, pathed("Heat (1995)"));
    SAME(one.steps.front(), Step{Made{pathed("Heat (1995)")}});
    OUGHT(has(one.steps, Brought{video, pathed("Heat (1995)/Heat (1995).mkv"), true}));
    OUGHT(has(one.steps, Brought{subs, pathed("Heat (1995)/Heat (1995).pl.srt"), true}));
    SAME(one.steps.size(), std::size_t{3});

    // The one video file is where matching reads the running time.
    SAME(one.content, video);
}

// What a site or a copy left after the hyphen of a well-named film is no version's label: the film
// comes under the layout's name alone, its subtitles too. A label that says what the version is
// comes along.
TRIAL("Drop in: the noise after the title goes, a telling label stays") {
    const Ground ground{"twa-wrzut-szum"};

    const std::string noisy = "Diabe\xC5\x82 ubiera si\xC4\x99 u Prady 2 (2026) - Bajeczki24, ogl\xC4\x85" "daj za darmo_2026-10-29_14-37-55-copy";
    const std::string clean = "Diabe\xC5\x82 ubiera si\xC4\x99 u Prady 2 (2026)";
    const stdfs::path video = put(ground.down, noisy + ".mp4");
    const stdfs::path subs = put(ground.down, noisy + ".pl.srt");
    const stdfs::path cut = put(ground.down, "Heat (1995) - Director's Cut.mkv");

    const Plan plan = approving(dropped(ground.quiet(), {video, cut}, ground.root, true, coded()).get());

    SAME(plan.placements.size(), std::size_t{2});

    const Placement& one = plan.placements.front().from == video ? plan.placements.front() : plan.placements.back();
    const Placement& other = plan.placements.front().from == video ? plan.placements.back() : plan.placements.front();

    SAME(one.to, pathed(clean));
    OUGHT(has(one.steps, Brought{video, pathed(clean + "/" + clean + ".mp4"), true}));
    OUGHT(has(one.steps, Brought{subs, pathed(clean + "/" + clean + ".pl.srt"), true}));
    OUGHT(has(other.steps, Brought{cut, pathed("Heat (1995)/Heat (1995) - Director's Cut.mkv"), true}));
}

// The room for a drop-in, of the plan the window hands back: what is copied counts, a move within one
// volume is a rename and takes no room, and the free space must cover the files with `kept` bytes to
// spare.
TRIAL("Drop in: the room counts copies, not a move within the volume, and the space to keep") {
    const Ground ground{"twa-wrzut-miejsce"};

    const stdfs::path video = put(ground.down, "Heat (1995).mkv", std::string(4096, 'x'));

    const Plan copied = ticked(dropped(ground.on, {video}, ground.root, false, coded()).get());

    OUGHT(!roomed(copied, 0).get().has_value());

    const std::optional<Shortage> short_of = roomed(copied, std::uintmax_t{1} << 62).get();

    OUGHT(short_of.has_value());
    SAME(short_of ? short_of->needed : 0, std::uintmax_t{4096});

    const Plan moved = ticked(dropped(ground.on, {video}, ground.root, true, coded()).get());

    OUGHT(!roomed(moved, std::uintmax_t{1} << 62).get().has_value());
}

// A target that stands in the library under another spelling is taken on a drop, as when tidying
// up: a share seen from Windows, and the media server, take "heat (1995)" and "Heat (1995)" for one
// folder, so the drop would make a second one beside it.
TRIAL("Drop in: a target standing under another spelling is a clash") {
    const Ground ground{"twa-wrzut-pisownia"};

    put(ground.root, "heat (1995)/notatki.txt", "x");

    const stdfs::path video = put(ground.down, "Heat (1995).mkv", "wideo");

    const Plan plan = approving(dropped(ground.quiet(), {video}, ground.root, false, coded()).get());

    const Placement& one = from(plan, video);

    SAME(one.to, pathed("Heat (1995)"));
    OUGHT(one.standing == Standing::clashing);
}

// A folder with one film, approved, goes whole, but file by file: the video and its companions under
// the name from the layout, the rest under their own, and a subfolder is made before its files.
TRIAL("Drop in: a folder with one film comes file by file, a subfolder before its files") {
    const Ground ground{"twa-wrzut-katalog"};

    const stdfs::path folder = ground.down / "Alien (1979)";
    const stdfs::path video = put(folder, "Alien.1979.mkv");
    const stdfs::path subs = put(folder, "Alien.1979.srt");
    const stdfs::path inner = put(folder, "Subs/en.srt");
    const stdfs::path cover = put(folder, "cover.jpg");

    const Plan plan = approving(dropped(ground.quiet(), {folder}, ground.root, false, coded()).get());

    const Placement& one = from(plan, folder);

    OUGHT(one.standing == Standing::certain);
    SAME(one.to, pathed("Alien (1979)"));
    SAME(one.steps.front(), Step{Made{pathed("Alien (1979)")}});
    OUGHT(has(one.steps, Brought{video, pathed("Alien (1979)/Alien (1979).mkv"), false}));
    OUGHT(has(one.steps, Brought{subs, pathed("Alien (1979)/Alien (1979).srt"), false}));
    OUGHT(has(one.steps, Brought{cover, pathed("Alien (1979)/cover.jpg"), false}));

    const Step made_subs = Made{pathed("Alien (1979)/Subs")};
    const Step file_subs = Brought{inner, pathed("Alien (1979)/Subs/en.srt"), false};

    OUGHT(has(one.steps, made_subs));
    OUGHT(place_of(one.steps, made_subs) < place_of(one.steps, file_subs));
    SAME(one.content, video);
}

// A folder with discs in subfolders, approved: parts named ` - partN` in the film folder from the layout, a
// disc's subtitles with it, the cover on top in its place, a sample in its own subfolder, and a disc
// whose files all moved out leaves no empty folder.
TRIAL("Drop in: discs CD1 and CD2 become parts of the film") {
    const Ground ground{"twa-wrzut-plyty"};

    const stdfs::path folder = ground.down / "Heat (1995)";
    const stdfs::path first = put(folder, "CD1/heat-a.avi");
    const stdfs::path subs = put(folder, "CD1/heat-a.srt");
    const stdfs::path second = put(folder, "CD2/heat-b.avi");
    const stdfs::path sample = put(folder, "CD2/proba.txt");
    const stdfs::path cover = put(folder, "folder.jpg");

    const Plan plan = approving(dropped(ground.quiet(), {folder}, ground.root, false, coded()).get());

    const Placement& one = from(plan, folder);

    OUGHT(one.standing == Standing::certain);
    SAME(one.to, pathed("Heat (1995)"));
    SAME(one.steps.front(), Step{Made{pathed("Heat (1995)")}});
    OUGHT(has(one.steps, Brought{first, pathed("Heat (1995)/Heat (1995) - part1.avi"), false}));
    OUGHT(has(one.steps, Brought{subs, pathed("Heat (1995)/Heat (1995) - part1.srt"), false}));
    OUGHT(has(one.steps, Brought{second, pathed("Heat (1995)/Heat (1995) - part2.avi"), false}));
    OUGHT(has(one.steps, Brought{cover, pathed("Heat (1995)/folder.jpg"), false}));
    OUGHT(has(one.steps, Made{pathed("Heat (1995)/CD2")}));
    OUGHT(has(one.steps, Brought{sample, pathed("Heat (1995)/CD2/proba.txt"), false}));
    OUGHT(!has(one.steps, Made{pathed("Heat (1995)/CD1")}));
    OUGHT(place_of(one.steps, Made{pathed("Heat (1995)/CD2")}) <
          place_of(one.steps, Brought{sample, pathed("Heat (1995)/CD2/proba.txt"), false}));

    // Two parts have no single running time.
    OUGHT(one.content.empty());
}

// Brought in as they are, items to confirm and unknown ones land in the folder pointed at; a film
// with its subtitles from its own folder. A subtitle file picked next to the film is not an item of
// its own, since it travels with the film. Unknown and not brought, a thing goes nowhere.
TRIAL("Drop in: brought in as they are, items land in the folder pointed at, subtitles travel with the film") {
    const Ground ground{"twa-wrzut-jak-sa"};

    std::error_code why;

    stdfs::create_directories(ground.root / "Nowe", why);

    const stdfs::path video = put(ground.down, "heat.1995.1080p.mkv");
    const stdfs::path subs = put(ground.down, "heat.1995.1080p.srt");
    const stdfs::path notes = put(ground.down, "notes.txt");
    const stdfs::path odd = ground.down / "Dziwny.mkv";

    put(odd, "w.txt");
    put(ground.down, "notes.md");
    put(ground.down, "Dziwny.srt");

    const Plan waiting = dropped(ground.on, {video, subs, notes, odd}, ground.root / "Nowe", false, coded()).get();

    OUGHT(from(waiting, notes).steps.empty());
    OUGHT(from(waiting, odd).steps.empty());

    const Plan plan = brought_in(waiting);

    SAME(plan.into, pathed("Nowe"));
    SAME(plan.placements.size(), std::size_t{3});

    // A folder named like a film and a plain file take no namesakes along: they are not films.
    SAME(from(plan, odd).steps,
         (std::vector<Step>{Made{pathed("Nowe/Dziwny.mkv")}, Brought{odd / "w.txt", pathed("Nowe/Dziwny.mkv/w.txt"), false}}));

    const Placement& film = from(plan, video);

    OUGHT(film.standing == Standing::doubtful);
    OUGHT(film.recognition.has_value());
    SAME(film.to, pathed("Nowe/heat.1995.1080p.mkv"));
    SAME(film.steps, (std::vector<Step>{Brought{video, pathed("Nowe/heat.1995.1080p.mkv"), false},
                                        Brought{subs, pathed("Nowe/heat.1995.1080p.srt"), false}}));

    const Placement& other = from(plan, notes);

    OUGHT(other.standing == Standing::unknown);
    SAME(other.steps, (std::vector<Step>{Brought{notes, pathed("Nowe/notes.txt"), false}}));

    // A folder with two films is not a film but a bag, a folder of things: each film is an item of
    // its own, by its own name.
    const stdfs::path bag = ground.down / "Kolekcja (2001)";

    put(bag, "a.mkv");
    put(bag, "b.mkv");

    const Plan bagged = brought_in(dropped(ground.on, {bag}, ground.root, false, coded()).get());

    SAME(bagged.placements.size(), std::size_t{2});
    SAME(from(bagged, bag / "a.mkv").container, bag);
    SAME(from(bagged, bag / "b.mkv").container, bag);

    // Both namesakes of a plain file, when picked, are two items; neither travels with the other.
    const stdfs::path note = put(ground.down, "list.txt");
    const stdfs::path twin = put(ground.down, "list.md");

    SAME(dropped(ground.on, {note, twin}, ground.root, false, coded()).get().placements.size(), std::size_t{2});

    // A series folder without a year that the library does not have is a series to confirm: brought,
    // it goes as it is, but with recognition and its episodes.
    const stdfs::path episode = put(ground.down, "Serial/Serial.S01E01.mkv").parent_path();

    const Plan series = brought_in(dropped(ground.on, {episode}, ground.root, false, coded()).get());

    SAME(series.placements.front().standing, Standing::doubtful);
    SAME(series.placements.front().recognition->identity.kind, Kind::series);
    SAME(series.placements.front().parts.size(), std::size_t{1});
    SAME(series.placements.front().to, pathed("Serial"));
}

// A clash: the target from the layout of an approved film already exists, or two things brought in
// as they are aim at the same place; both items clash and each has its own record.
TRIAL("Drop in: a taken target and two identical targets are clashes") {
    const Ground ground{"twa-wrzut-kolizja"};

    // The film's folder holds a video of its own, which is not this film's file.
    put(ground.root, "Heat (1995)/inny.mkv", "inny");

    const stdfs::path video = put(ground.down, "Heat (1995).mkv");
    const stdfs::path one = put(ground.down, "a/x.txt");
    const stdfs::path two = put(ground.down, "b/x.txt");

    const Plan plan = brought_in(approving(dropped(ground.quiet(), {video, one, two}, ground.root, false, coded()).get()), {one, two});

    OUGHT(from(plan, video).standing == Standing::clashing);
    OUGHT(from(plan, one).standing == Standing::clashing);
    OUGHT(from(plan, two).standing == Standing::clashing);
    SAME(plan.clashes.size(), std::size_t{3});

    // An item with several taken targets is one clash, not several.
    put(ground.root, "Stary/a.txt");

    const stdfs::path old = put(ground.down, "Stary/a.txt").parent_path();

    const Plan twice = brought_in(dropped(ground.on, {old}, ground.root, false, coded()).get());

    OUGHT(twice.placements.front().standing == Standing::clashing);
    SAME(twice.clashes.size(), std::size_t{1});

    const Plan clear = dropped(ground.on, {one}, ground.root, false, coded()).get();

    OUGHT(clear.placements.front().standing == Standing::unknown);
    OUGHT(clear.clashes.empty());
}

// The film's own folder without a video, as it is left when the video was deleted or lost, or when
// a replacement failed before items came whole: the film fills it instead of clashing. The video
// comes in, the NFO there is completed rather than replaced, and the poster stays; undoing takes
// the video out and brings the NFO back as it was. A trailer is no video of the film; a folder that
// holds a video of its own is still taken.
TRIAL("Drop in: a film fills its own folder that has no video, the NFO and the poster stay") {
    const Ground ground{"twa-wrzut-wypelnienie"};

    const std::string nfo = "<movie><title>Gorączka</title><originaltitle>Heat</originaltitle><year>1995</year></movie>";

    put(ground.root, "Heat (1995)/Heat (1995).nfo", nfo);
    put(ground.root, "Heat (1995)/poster.jpg", "plakat");
    put(ground.root, "Heat (1995)/Heat (1995)-trailer.mkv", "zwiastun");

    const stdfs::path video = put(ground.down, "Heat (1995).mkv", "wideo");

    const Plan plan = approving(dropped(ground.on, {video}, ground.root, true, coded()).get());
    const Placement& one = plan.placements.front();

    OUGHT(one.standing == Standing::certain);
    OUGHT(plan.clashes.empty());

    History history = chronicle(ground.root);

    const std::optional<Entry> entry = carried(history, ticked(plan), {}, coded()).get();

    OUGHT(entry.has_value() && entry->missed.empty());
    SAME(inside(ground.root / "Heat (1995)" / "Heat (1995).mkv"), std::string{"wideo"});
    SAME(inside(ground.root / "Heat (1995)" / "poster.jpg"), std::string{"plakat"});
    OUGHT(inside(ground.root / "Heat (1995)" / "Heat (1995).nfo").find("Gorączka") != std::string::npos);
    OUGHT(!there(video));

    if (entry) {
        OUGHT(carried(history, reversed(history, *entry).get(), {}, coded()).get().has_value());

        OUGHT(!there(ground.root / "Heat (1995)" / "Heat (1995).mkv"));
        SAME(inside(ground.root / "Heat (1995)" / "Heat (1995).nfo"), nfo);
        SAME(inside(ground.root / "Heat (1995)" / "poster.jpg"), std::string{"plakat"});
        SAME(inside(video), std::string{"wideo"});
    }

    // A folder whose video is another file still stands in the way.
    put(ground.root, "Heat (1995)/stary.mkv", "stary");

    const Plan taken = approving(dropped(ground.on, {video}, ground.root, true, coded()).get());

    OUGHT(taken.placements.front().standing == Standing::clashing);
}

// A folder that two arranged items make is made once, but one brought in as it is keeps to itself:
// it clashes with the folder of the same name an approved film makes, rather than filling it.
TRIAL("Drop in: a folder brought in as it is clashes with the folder an approved film makes") {
    const Ground ground{"twa-wrzut-wspolny"};

    const stdfs::path film = put(ground.down, "Heat.1995.mkv");
    const stdfs::path folder = put(ground.down, "inne/Heat (1995)/notes.txt").parent_path();

    const Plan plan = brought_in(approving(dropped(ground.quiet(), {film, folder}, ground.root, false, coded()).get(), {film}), {folder});

    OUGHT(from(plan, film).standing == Standing::clashing);
    OUGHT(from(plan, folder).standing == Standing::clashing);
}

// Choosing a candidate arranges the dropped item by it, with an NFO; "none of them" leaves it to
// confirm, at the place its name gives. A candidate for something that is not a film arranges
// nothing.
TRIAL("Drop in: a candidate arranges the item, none of them leaves it to confirm") {
    const Ground ground{"twa-wrzut-wybor"};

    const stdfs::path video = put(ground.down, "heat.1995.1080p.mkv");

    Plan plan = dropped(ground.on, {video}, ground.root, false, coded()).get();

    plan.placements.front().candidates = {Ranked{heat(), 1.0}};

    const Plan picked = chosen(plan, 0, 0).get();

    const Placement& one = picked.placements.front();

    OUGHT(one.standing == Standing::certain);
    SAME(one.to, pathed("Heat (1995)"));
    OUGHT(has(one.steps, Brought{video, pathed("Heat (1995)/Heat (1995).mkv"), false}));
    OUGHT(std::holds_alternative<Wrote>(one.steps.back()));

    const Plan none = chosen(plan, 0, std::nullopt).get();

    OUGHT(none.placements.front().standing == Standing::doubtful);
    OUGHT(has(none.placements.front().steps, Brought{video, pathed("heat (1995)/heat (1995).mkv"), false}));

    // A candidate for something that is not a film has nothing to arrange: it comes in only as it is.
    const stdfs::path notes = put(ground.down, "notes.txt");

    Plan other = dropped(ground.on, {notes}, ground.root, false, coded()).get();

    other.placements.front().candidates = {Ranked{heat(), 1.0}};

    const Plan kept = chosen(other, 0, 0).get();

    OUGHT(kept.placements.front().standing == Standing::unknown);
    OUGHT(kept.placements.front().steps.empty());
    SAME(brought_in(kept).placements.front().steps, (std::vector<Step>{Brought{notes, pathed("notes.txt"), false}}));
}

// The same film dropped a second time, approved, after it was put in place: the files hold the same bytes as
// those in the library, so the film is already there and nothing happens to it, not even when moving,
// since the program deletes nothing on its own. A subtitle the library lacks still comes, alone,
// into the folder that already stands.
TRIAL("Drop in: the same film dropped again is already there, and only what is new comes") {
    const Ground ground{"twa-wrzut-powtorka"};

    put(ground.down, "Heat (1995).mkv", "wideo");
    put(ground.down, "Heat (1995).pl.srt", "napisy");

    const Plan first = ticked(approving(dropped(ground.quiet(), {ground.down / "Heat (1995).mkv"}, ground.root, false, coded()).get()));

    OUGHT(carried(chronicle(ground.root), first, {}, coded()).get().has_value());
    OUGHT(there(ground.root / "Heat (1995)" / "Heat (1995).mkv"));

    const Plan again = approving(dropped(ground.quiet(), {ground.down / "Heat (1995).mkv"}, ground.root, true, coded()).get());
    const Placement& same_one = again.placements.front();

    OUGHT(same_one.standing == Standing::tidy);
    OUGHT(same_one.present);
    OUGHT(same_one.steps.empty());
    OUGHT(again.clashes.empty());

    // A new subtitle beside it: only that one comes, and the folder is not made again.
    const stdfs::path english = put(ground.down, "Heat (1995).en.srt", "angielskie");

    const Plan more = approving(dropped(ground.quiet(), {ground.down / "Heat (1995).mkv"}, ground.root, false, coded()).get());
    const Placement& added = more.placements.front();

    OUGHT(added.standing == Standing::certain);
    OUGHT(!added.present);
    SAME(added.steps, (std::vector<Step>{Brought{english, pathed("Heat (1995)/Heat (1995).en.srt"), false}}));
    OUGHT(more.clashes.empty());

    OUGHT(carried(chronicle(ground.root), ticked(more), {}, coded()).get().has_value());
    SAME(inside(ground.root / "Heat (1995)" / "Heat (1995).en.srt"), std::string{"angielskie"});
    SAME(inside(ground.down / "Heat (1995).mkv"), std::string{"wideo"});
}

// A film the library holds somewhere else byte for byte (not tidied yet, in another folder) does
// not come in a second time: the item is in order, shows where the copy lies, and nothing of it is
// carried out. A file of the same size with other bytes is no copy and comes as usual, approved.
TRIAL("Drop in: a film the library holds elsewhere byte for byte does not come, another of its size does") {
    const Ground ground{"twa-wrzut-blizniak"};

    put(ground.root, "Nieposortowane/heat.mkv", std::string(1u << 20, 'h'));
    put(ground.root, "Nieposortowane/alien.mkv", std::string(1u << 20, 'x'));

    const stdfs::path heat = put(ground.down, "Heat (1995).mkv", std::string(1u << 20, 'h'));
    const stdfs::path alien = put(ground.down, "Alien (1979).mkv", std::string(1u << 20, 'a'));

    const Plan plan = approving(dropped(ground.quiet(), {heat, alien}, ground.root, false, coded()).get());

    const Placement& twin = from(plan, heat);

    OUGHT(twin.twin == std::optional<stdfs::path>{pathed("Nieposortowane/heat.mkv")});
    OUGHT(twin.present);
    OUGHT(twin.steps.empty());
    SAME(twin.standing, Standing::tidy);

    const Placement& other = from(plan, alien);

    OUGHT(!other.twin.has_value());
    SAME(other.standing, Standing::certain);
    OUGHT(plan.clashes.empty());

    // The window says in its row where the copy stands, and it cannot be ticked.
    talcite::Loop loop;
    talcite::ui::Root top;

    const auto modals = std::make_shared<talcite::ui::Modals>();

    top.children().add(modals);

    (void)top.render({{0, 0}, {100, 40}});

    modals->open(std::make_shared<twa::ui::ReviewDialog>(defaults(), plan));

    const talcite::Snapshot seen = top.render({{0, 0}, {100, 40}});

    OUGHT(anywhere(seen, "Drop in 1 · 1 waiting >"));
    OUGHT(!listed(seen, "[ ]", "Heat (1995).mkv").empty());
    OUGHT(anywhere(seen, native("copy of Nieposortowane/heat.mkv")));
    OUGHT(anywhere(seen, "Drop in 1"));

    modals->close();
    settled(loop);

    OUGHT(carried(chronicle(ground.root), ticked(plan), {}, coded()).get().has_value());
    OUGHT(!there(ground.root / "Heat (1995)"));
    OUGHT(there(ground.root / "Alien (1979)" / "Alien (1979).mkv"));
}

// Another file of a film the library already holds is another version of it, since its place in the
// layout comes from the same title and year. It waits for the person, set to join beside the old
// file under a label from its name (1080p), its subtitle following it; the answer "in its place"
// sends the old video and the subtitle it would cover to the trash first, and the place it clears
// is no clash. Carried out, the version stands beside the old file; undone, the old file is back.
TRIAL("Drop in: another version waits, beside the old file under a label or in its place") {
    const Ground ground{"twa-wrzut-wersja"};

    put(ground.root, "Heat (1995)/Heat (1995).mkv", "stare");
    put(ground.root, "Heat (1995)/Heat (1995).pl.srt", "stare napisy");

    const stdfs::path video = put(ground.down, "heat.1995.1080p.mkv", "nowe");
    const stdfs::path subs = put(ground.down, "heat.1995.1080p.pl.srt", "nowe napisy");

    Plan plan = dropped(ground.on, {video}, ground.root, false, coded()).get();

    plan.placements.front().candidates = {Ranked{heat(), 1.0}};

    const Plan beside = chosen(plan, 0, 0).get();
    const Placement& one = beside.placements.front();

    OUGHT(one.standing == Standing::doubtful);
    SAME(one.rival, std::optional<stdfs::path>{pathed("Heat (1995)/Heat (1995).mkv")});
    OUGHT(one.rivalry == Rivalry::version);
    OUGHT(has(one.steps, Brought{video, pathed("Heat (1995)/Heat (1995) - 1080p.mkv"), false}));
    OUGHT(has(one.steps, Brought{subs, pathed("Heat (1995)/Heat (1995) - 1080p.pl.srt"), false}));
    OUGHT(!has(one.steps, Made{pathed("Heat (1995)")}));
    OUGHT(beside.clashes.empty());

    const Plan instead = rivaled(beside, 0, Rivalry::replace).get();
    const Placement& other = instead.placements.front();

    OUGHT(other.standing == Standing::doubtful);
    OUGHT(other.rivalry == Rivalry::replace);
    OUGHT(has(other.steps, Brought{video, pathed("Heat (1995)/Heat (1995).mkv"), false}));
    OUGHT(place_of(other.steps, Trashed{pathed("Heat (1995)/Heat (1995).mkv")}) <
          place_of(other.steps, Brought{video, pathed("Heat (1995)/Heat (1995).mkv"), false}));
    OUGHT(has(other.steps, Trashed{pathed("Heat (1995)/Heat (1995).pl.srt")}));
    OUGHT(instead.clashes.empty());

    // Back to "beside", and carried out: both versions stand in the folder.
    const Plan back = rivaled(instead, 0, Rivalry::version).get();

    const std::optional<Entry> entry = carried(chronicle(ground.root), ticked(back), {}, coded()).get();

    OUGHT(entry.has_value());
    SAME(inside(ground.root / "Heat (1995)" / "Heat (1995).mkv"), std::string{"stare"});
    SAME(inside(ground.root / "Heat (1995)" / "Heat (1995) - 1080p.mkv"), std::string{"nowe"});
    SAME(inside(ground.root / "Heat (1995)" / "Heat (1995) - 1080p.pl.srt"), std::string{"nowe napisy"});

    // In its place: the old video goes to the trash, the new one stands under its name, and undo
    // brings the old one back.
    const Ground fresh{"twa-wrzut-wersja-zamiast"};

    put(fresh.root, "Heat (1995)/Heat (1995).mkv", "stare");

    const stdfs::path newer = put(fresh.down, "heat.1995.2160p.mkv", "nowe");

    Plan drop = dropped(fresh.on, {newer}, fresh.root, false, coded()).get();

    drop.placements.front().candidates = {Ranked{heat(), 1.0}};

    const Plan replaced = rivaled(chosen(drop, 0, 0).get(), 0, Rivalry::replace).get();

    const std::optional<Entry> done = carried(chronicle(fresh.root), ticked(replaced), {}, coded()).get();

    OUGHT(done.has_value());
    OUGHT(done->missed.empty());
    SAME(inside(fresh.root / "Heat (1995)" / "Heat (1995).mkv"), std::string{"nowe"});

    const Plan undo = reversed(chronicle(fresh.root), *done).get();

    OUGHT(carried(chronicle(fresh.root), undo, {}, coded()).get().has_value());
    SAME(inside(fresh.root / "Heat (1995)" / "Heat (1995).mkv"), std::string{"stare"});
}

// Keep both under the names the person gave: the new version takes the old name, the old one with
// its subtitle is renamed first, carried out both stand under their new names, and undo puts the
// old one back under its own.
TRIAL("Drop in: keep both under given names, the old one renamed, undone back") {
    const Ground ground{"twa-wrzut-wersja-nazwy"};

    put(ground.root, "Heat (1995)/Heat (1995).mkv", "stare");
    put(ground.root, "Heat (1995)/Heat (1995).pl.srt", "stare napisy");

    const stdfs::path video = put(ground.down, "heat.1995.2160p.mkv", "nowe");

    Plan plan = dropped(ground.on, {video}, ground.root, false, coded()).get();

    plan.placements.front().candidates = {Ranked{heat(), 1.0}};

    const Plan proposed = chosen(plan, 0, 0).get();

    SAME(proposed.placements.front().suggested, pathed("Heat (1995)/Heat (1995) - 2160p.mkv"));

    const Plan named = rivaled(proposed, 0, Rivalry::version, "Heat (1995).mkv", "Heat (1995) - 1080p.mkv").get();
    const Placement& one = named.placements.front();

    OUGHT(place_of(one.steps, Moved{pathed("Heat (1995)/Heat (1995).mkv"), pathed("Heat (1995)/Heat (1995) - 1080p.mkv")}) <
          place_of(one.steps, Brought{video, pathed("Heat (1995)/Heat (1995).mkv"), false}));
    OUGHT(has(one.steps, Moved{pathed("Heat (1995)/Heat (1995).pl.srt"), pathed("Heat (1995)/Heat (1995) - 1080p.pl.srt")}));
    OUGHT(named.clashes.empty());

    const std::optional<Entry> done = carried(chronicle(ground.root), ticked(named), {}, coded()).get();

    OUGHT(done.has_value());
    SAME(inside(ground.root / "Heat (1995)" / "Heat (1995).mkv"), std::string{"nowe"});
    SAME(inside(ground.root / "Heat (1995)" / "Heat (1995) - 1080p.mkv"), std::string{"stare"});
    SAME(inside(ground.root / "Heat (1995)" / "Heat (1995) - 1080p.pl.srt"), std::string{"stare napisy"});

    const Plan undo = reversed(chronicle(ground.root), *done).get();

    OUGHT(carried(chronicle(ground.root), undo, {}, coded()).get().has_value());
    SAME(inside(ground.root / "Heat (1995)" / "Heat (1995).mkv"), std::string{"stare"});
    SAME(inside(ground.root / "Heat (1995)" / "Heat (1995).pl.srt"), std::string{"stare napisy"});
    OUGHT(!stdfs::exists(ground.root / "Heat (1995)" / "Heat (1995) - 1080p.mkv"));
}

// In Plex an edition is a cut of its own: the proposal for another version whose name says an
// edition is "{edition-…}" in a folder of that name beside the film's, its subtitle following, and
// where it lands the tidy-up leaves it. A resolution stays beside, as on every server.
TRIAL("Drop in: in Plex an edition gets a folder of its own") {
    const Ground ground{"twa-wrzut-wydanie"};

    Library plex = ground.on;

    plex.layout = Layout::plex;

    put(ground.root, "Heat (1995)/Heat (1995).mkv", "stare");

    const stdfs::path video = put(ground.down, "Heat.1995.Directors.Cut.mkv", "nowe");
    const stdfs::path subs = put(ground.down, "Heat.1995.Directors.Cut.en.srt", "napisy");

    Plan plan = dropped(plex, {video}, ground.root, false, coded()).get();

    plan.placements.front().candidates = {Ranked{heat(), 1.0}};

    const Plan proposed = chosen(plan, 0, 0).get();
    const Placement& one = proposed.placements.front();
    const stdfs::path apart = pathed("Heat (1995) {edition-Director's Cut}");

    SAME(one.rival, std::optional<stdfs::path>{pathed("Heat (1995)/Heat (1995).mkv")});
    SAME(one.suggested, apart / "Heat (1995) {edition-Director's Cut}.mkv");
    OUGHT(place_of(one.steps, Made{apart}) < place_of(one.steps, Brought{video, apart / "Heat (1995) {edition-Director's Cut}.mkv", false}));
    OUGHT(has(one.steps, Brought{subs, apart / "Heat (1995) {edition-Director's Cut}.en.srt", false}));
    OUGHT(proposed.clashes.empty());

    const std::optional<Entry> done = carried(chronicle(ground.root), ticked(proposed), {}, coded()).get();

    OUGHT(done.has_value());
    SAME(inside(ground.root / apart / "Heat (1995) {edition-Director's Cut}.mkv"), std::string{"nowe"});
    SAME(inside(ground.root / "Heat (1995)" / "Heat (1995).mkv"), std::string{"stare"});

    const Plan again = planned(plex, coded()).get();

    bool landed = false;

    for (const Placement& each : again.placements)
        if (each.from == apart) {
            landed = true;

            OUGHT(each.steps.empty());
        }

    OUGHT(landed);
}

// In the window another version waits for an answer, unticked, so that nothing happens to the old
// file unless the person says so, even when what it is was decided before the window. Enter opens
// the clash window, which compares both files: "Replace" computes the plan anew with the old file
// to the trash and ticks it, "Skip" unticks it and forgets the answer, so the plan no longer sends
// the old file to the trash, and "Keep both" places it under a label from its name.
TRIAL("Drop in: another version waits for an answer, which places it or skips it") {
    talcite::Loop loop;

    const Ground ground{"twa-wrzut-wersja-okno"};

    put(ground.root, "Heat (1995)/Heat (1995).mkv", "stare");

    const stdfs::path video = put(ground.down, "heat.1995.1080p.mkv", "nowe");

    Plan plan = dropped(ground.on, {video}, ground.root, false, coded()).get();

    plan.placements.front().candidates = {Ranked{heat(), 1.0}};

    talcite::ui::Root top;

    const auto modals = std::make_shared<talcite::ui::Modals>();

    top.children().add(modals);
    (void)top.render({{0, 0}, {120, 40}});

    const auto window = std::make_shared<twa::ui::ReviewDialog>(defaults(), chosen(plan, 0, 0).get());

    modals->open(window);

    const talcite::Snapshot seen = top.render({{0, 0}, {120, 40}});

    OUGHT(anywhere(seen, "Drop in 0 · 1 waiting >"));
    OUGHT(!listed(seen, "[ ]", "heat.1995.1080p.mkv").empty());
    OUGHT(anywhere(seen, "another version is in the library"));
    OUGHT(anywhere(seen, "Drop in 0"));

    const auto answered = [&top, &modals, &loop](const std::vector<std::string>& with) {
        talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

        OUGHT(top.dispatch(enter));
        OUGHT(awaited(loop, [&top] { return anywhere(top.render({{0, 0}, {120, 40}}), "already holds another version of this film"); }));

        // The window is held while its button closes it, as the key path holds it in the program.
        const auto asked = modals->current()->shared_from_this();

        for (const std::string& each : with) {
            talcite::ui::Button* one = button(*asked, each);

            OUGHT(one != nullptr);

            if (one != nullptr) one->pick();
        }
    };

    // In place of the old one: the plan comes back from the pool with the old file to the trash.
    answered({"Replace"});

    OUGHT(awaited(loop, [&window] { return window->plan().placements.front().rivalry == Rivalry::replace; }));
    OUGHT(awaited(loop, [&top] { return !anywhere(top.render({{0, 0}, {120, 40}}), "computing"); }));
    OUGHT(has(window->plan().placements.front().steps, Trashed{pathed("Heat (1995)/Heat (1995).mkv")}));

    const talcite::Snapshot instead = top.render({{0, 0}, {120, 40}});

    OUGHT(anywhere(instead, native("In place of Heat (1995)/Heat (1995).mkv, the old one to the trash")));
    OUGHT(!listed(instead, "[x]", "heat.1995.1080p.mkv").empty());
    OUGHT(anywhere(instead, "in place of the old one"));
    OUGHT(anywhere(instead, "Drop in 1 >"));

    // Skip: the item stays in the plan unticked, so nothing happens to it, and the answer goes.
    answered({"Skip"});

    OUGHT(awaited(loop, [&top] { return !anywhere(top.render({{0, 0}, {120, 40}}), "computing"); }));
    OUGHT(!listed(top.render({{0, 0}, {120, 40}}), "[ ]", "heat.1995.1080p.mkv").empty());
    OUGHT(window->plan().placements.front().rivalry == Rivalry::version);
    OUGHT(!has(window->plan().placements.front().steps, Trashed{pathed("Heat (1995)/Heat (1995).mkv")}));

    // Beside the old one, under a label from its name: Keep both… opens the names, Keep both keeps
    // the proposal.
    answered({"Keep both…", "Keep both"});

    OUGHT(awaited(loop, [&window] { return window->plan().placements.front().rivalry == Rivalry::version; }));
    OUGHT(awaited(loop, [&top] { return anywhere(top.render({{0, 0}, {120, 40}}), "Beside Heat (1995)"); }));
    OUGHT(anywhere(top.render({{0, 0}, {120, 40}}), "as Heat (1995) - 1080p.mkv"));
    OUGHT(!listed(top.render({{0, 0}, {120, 40}}), "[x]", "heat.1995.1080p.mkv").empty());
}

namespace {

// The fields under the node, in the order of the tree.
void fields_in(talcite::ui::Node& under, std::vector<talcite::ui::Field*>& into) {
    if (auto* mine = dynamic_cast<talcite::ui::Field*>(&under)) into.push_back(mine);

    for (std::size_t at = 0; at < under.children().many(); ++at) fields_in(*under.children()[at], into);
}

}

// The names typed in the clash window reach the plan: the new version under its own name, the old
// one renamed first with the file named after it, and the window ticks the item.
TRIAL("Drop in: the names of the clash window reach the plan") {
    talcite::Loop loop;

    const Ground ground{"twa-wrzut-wersja-okno-nazwy"};

    put(ground.root, "Heat (1995)/Heat (1995).mkv", "stare");
    put(ground.root, "Heat (1995)/Heat (1995).pl.srt", "stare napisy");

    const stdfs::path video = put(ground.down, "heat.1995.2160p.mkv", "nowe");

    Plan plan = dropped(ground.on, {video}, ground.root, false, coded()).get();

    plan.placements.front().candidates = {Ranked{heat(), 1.0}};

    talcite::ui::Root top;

    const auto modals = std::make_shared<talcite::ui::Modals>();

    top.children().add(modals);
    (void)top.render({{0, 0}, {120, 40}});

    const auto window = std::make_shared<twa::ui::ReviewDialog>(defaults(), chosen(plan, 0, 0).get());

    modals->open(window);
    (void)top.render({{0, 0}, {120, 40}});

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    OUGHT(top.dispatch(enter));
    OUGHT(awaited(loop, [&top] { return anywhere(top.render({{0, 0}, {120, 40}}), "already holds another version of this film"); }));

    const auto asked = modals->current()->shared_from_this();

    OUGHT(anywhere(top.render({{0, 0}, {120, 40}}), "in the library"));

    talcite::ui::Button* both = button(*asked, "Keep both…");

    OUGHT(both != nullptr);

    if (both == nullptr) return;

    both->pick();

    std::vector<talcite::ui::Field*> names;

    fields_in(*asked, names);

    OUGHT(names.size() == 2);

    if (names.size() != 2) return;

    SAME(names[0]->text(), std::string{"Heat (1995) - 2160p.mkv"});
    SAME(names[1]->text(), std::string{"Heat (1995).mkv"});
    OUGHT(anywhere(top.render({{0, 0}, {120, 40}}), "Jellyfin, Emby and Plex show one film in two versions."));

    names[0]->text("Heat (1995) - 4K.mkv");
    names[1]->text("Heat (1995) - 1080p.mkv");

    talcite::ui::Button* keep = button(*asked, "Keep both");

    OUGHT(keep != nullptr);

    if (keep != nullptr) keep->pick();

    OUGHT(awaited(loop, [&window] {
        return has(window->plan().placements.front().steps, Moved{pathed("Heat (1995)/Heat (1995).mkv"), pathed("Heat (1995)/Heat (1995) - 1080p.mkv")});
    }));

    const Placement& one = window->plan().placements.front();

    OUGHT(has(one.steps, Moved{pathed("Heat (1995)/Heat (1995).pl.srt"), pathed("Heat (1995)/Heat (1995) - 1080p.pl.srt")}));
    OUGHT(has(one.steps, Brought{video, pathed("Heat (1995)/Heat (1995) - 4K.mkv"), false}));
    OUGHT(awaited(loop, [&top] { return !listed(top.render({{0, 0}, {120, 40}}), "[x]", "heat.1995.2160p.mkv").empty(); }));
}

namespace {

// The selects under the node, in the order of the tree.
void selects_in(talcite::ui::Node& under, std::vector<talcite::ui::Select*>& into) {
    if (auto* mine = dynamic_cast<talcite::ui::Select*>(&under)) into.push_back(mine);

    for (std::size_t at = 0; at < under.children().many(); ++at) selects_in(*under.children()[at], into);
}

}

// An album dropped onto the one in a music library: the row says how many of its tracks are there
// already and waits, unticked. Enter asks about the first track in the clash window, by its seat in
// the album, with the rest of the album counted; Replace with "do the same" answers the rest at
// once, so no second window comes, and the plan sends both old tracks to the trash and ticks the
// album.
TRIAL("Drop in: tracks at the seats an album already fills are asked about in the clash window") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-wrzut-album-spor-lib");
    const stdfs::path down = nooked("twa-wrzut-album-spor-dl");
    const Library on{root, Layout::jellyfin, Realm::music, true};

    founded(on, twa::codecs::json()).get();

    put(root, "Album (1999)/01 - Song.mp3", "stary");
    put(root, "Album (1999)/02 - Other.mp3", "stary drugi");
    put(down, "Album (1999)/1 - Song.flac", "nowy");
    put(down, "Album (1999)/2 - Other.flac", "nowy drugi");

    const Plan plan = dropped(on, {down / "Album (1999)"}, root, false, coded()).get();

    SAME(plan.placements.front().contests.size(), std::size_t{2});

    talcite::ui::Root top;

    const auto modals = std::make_shared<talcite::ui::Modals>();

    top.children().add(modals);
    (void)top.render({{0, 0}, {120, 40}});

    const auto window = std::make_shared<twa::ui::ReviewDialog>(defaults(), plan);

    modals->open(window);

    const talcite::Snapshot seen = top.render({{0, 0}, {120, 40}});

    OUGHT(anywhere(seen, "already in the album: 2"));
    OUGHT(!listed(seen, "[ ]", "Album (1999)").empty());

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    OUGHT(top.dispatch(enter));
    OUGHT(awaited(loop, [&top] { return anywhere(top.render({{0, 0}, {120, 40}}), "The album already has track 1 of disc 1"); }));

    const talcite::Snapshot asked_seen = top.render({{0, 0}, {120, 40}});

    OUGHT(anywhere(asked_seen, "01 - Song.mp3"));
    OUGHT(anywhere(asked_seen, "Rest of the album (1):"));
    OUGHT(!anywhere(asked_seen, "skip identical files"));

    const auto asked = modals->current()->shared_from_this();

    std::vector<talcite::ui::Select*> rest;

    selects_in(*asked, rest);

    OUGHT(rest.size() == 1);

    if (rest.size() != 1) return;

    rest.front()->which(1);

    talcite::ui::Button* replace = button(*asked, "Replace");

    OUGHT(replace != nullptr);

    if (replace != nullptr) replace->pick();

    OUGHT(awaited(loop, [&window] { return window->plan().placements.front().rulings.size() == 2; }));
    OUGHT(awaited(loop, [&top] { return !anywhere(top.render({{0, 0}, {120, 40}}), "computing"); }));
    OUGHT(modals->current() == window.get());

    const Placement& one = window->plan().placements.front();

    OUGHT(has(one.steps, Trashed{pathed("Album (1999)/01 - Song.mp3")}));
    OUGHT(has(one.steps, Trashed{pathed("Album (1999)/02 - Other.mp3")}));

    const talcite::Snapshot after = top.render({{0, 0}, {120, 40}});

    OUGHT(!listed(after, "[x]", "Album (1999)").empty());
    OUGHT(anywhere(after, "clashes answered"));
    OUGHT(anywhere(after, "In the album: 2 replaced, 0 kept beside, 0 skipped"));
}

// Episodes a season already holds in another version are asked about the same way: the plan's
// row counts them, Enter opens the clash window with the episode's code, the rest of the series
// counted, and in Jellyfin Keep both dim, the sentence saying why. Replace answers for the rest too
// with "do the same", and the plan sends the old episodes to the trash.
TRIAL("Drop in: episodes a season holds are asked about in the clash window") {
    talcite::Loop loop;

    const Ground ground{"twa-wrzut-odcinki-spor"};

    put(ground.root, "Show (2005)/Season 01/Show S01E01.mkv", "stary 1");
    put(ground.root, "Show (2005)/Season 01/Show S01E02.mkv", "stary 2");

    const stdfs::path first = put(ground.down, "Show.2005.S01E01.mkv", "nowy 1");
    const stdfs::path second = put(ground.down, "Show.2005.S01E02.mkv", "nowy 2");

    const Plan plan = approving(dropped(ground.quiet(), {first, second}, ground.root, false, coded()).get());

    SAME(plan.placements.front().contests.size(), std::size_t{2});

    talcite::ui::Root top;

    const auto modals = std::make_shared<talcite::ui::Modals>();

    top.children().add(modals);
    (void)top.render({{0, 0}, {120, 40}});

    const auto window = std::make_shared<twa::ui::ReviewDialog>(defaults(), plan);

    modals->open(window);

    OUGHT(anywhere(top.render({{0, 0}, {120, 40}}), "already in the season"));
    OUGHT(anywhere(top.render({{0, 0}, {120, 40}}), "Some episodes are in the season already"));

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    OUGHT(top.dispatch(enter));
    OUGHT(awaited(loop, [&top] { return anywhere(top.render({{0, 0}, {120, 40}}), "The series already has episode S01E01"); }));

    const talcite::Snapshot asked_seen = top.render({{0, 0}, {120, 40}});

    OUGHT(anywhere(asked_seen, "Rest of the series (1):"));
    OUGHT(anywhere(asked_seen, "Keep both is for Plex only"));

    const auto asked = modals->current()->shared_from_this();

    talcite::ui::Button* both = button(*asked, "Keep both…");

    OUGHT(both != nullptr && !both->enabled());

    std::vector<talcite::ui::Select*> rest;

    selects_in(*asked, rest);

    OUGHT(rest.size() == 1);

    if (rest.size() != 1) return;

    rest.front()->which(1);

    talcite::ui::Button* replace = button(*asked, "Replace");

    OUGHT(replace != nullptr);

    if (replace == nullptr) return;

    replace->focus();

    OUGHT(anywhere(top.render({{0, 0}, {120, 40}}), "its NFO passes to the new one"));

    replace->pick();

    OUGHT(awaited(loop, [&window] { return window->plan().placements.front().rulings.size() == 2; }));
    OUGHT(awaited(loop, [&top] { return !anywhere(top.render({{0, 0}, {120, 40}}), "computing"); }));

    const Placement& one = window->plan().placements.front();

    OUGHT(has(one.steps, Trashed{pathed("Show (2005)/Season 01/Show S01E01.mkv")}));
    OUGHT(has(one.steps, Trashed{pathed("Show (2005)/Season 01/Show S01E02.mkv")}));
    OUGHT(anywhere(top.render({{0, 0}, {120, 40}}), "In the series: 2 replaced, 0 kept beside, 0 skipped"));
}

// Asking each time: an answer moves on to the next track's window, and Esc ends the round and
// keeps the answers given. The album stays unticked while a clash waits, and Space says why; Enter
// asks again from the first clash still without an answer.
TRIAL("Drop in: Esc in the clash of an album keeps the answers given, and the album waits for the rest") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-wrzut-album-spor-esc-lib");
    const stdfs::path down = nooked("twa-wrzut-album-spor-esc-dl");
    const Library on{root, Layout::jellyfin, Realm::music, true};

    founded(on, twa::codecs::json()).get();

    put(root, "Album (1999)/01 - Song.mp3", "stary");
    put(root, "Album (1999)/02 - Other.mp3", "stary drugi");
    put(down, "Album (1999)/1 - Song.flac", "nowy");
    put(down, "Album (1999)/2 - Other.flac", "nowy drugi");

    const Plan plan = dropped(on, {down / "Album (1999)"}, root, false, coded()).get();

    talcite::ui::Root top;

    const auto modals = std::make_shared<talcite::ui::Modals>();

    top.children().add(modals);
    (void)top.render({{0, 0}, {120, 40}});

    const auto window = std::make_shared<twa::ui::ReviewDialog>(defaults(), plan);

    modals->open(window);
    (void)top.render({{0, 0}, {120, 40}});

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    OUGHT(top.dispatch(enter));
    OUGHT(awaited(loop, [&top] { return anywhere(top.render({{0, 0}, {120, 40}}), "The album already has track 1 of disc 1"); }));

    {
        const auto asked = modals->current()->shared_from_this();
        talcite::ui::Button* skip = button(*asked, "Skip");

        OUGHT(skip != nullptr);

        if (skip != nullptr) skip->pick();
    }

    OUGHT(awaited(loop, [&top] { return anywhere(top.render({{0, 0}, {120, 40}}), "The album already has track 2 of disc 1"); }));
    OUGHT(!anywhere(top.render({{0, 0}, {120, 40}}), "Rest of the album"));

    talcite::ui::KeyEvent escape{talcite::ui::Key{talcite::ui::Code::escape}};

    OUGHT(top.dispatch(escape));
    OUGHT(awaited(loop, [&window] { return window->plan().placements.front().rulings.size() == 1; }));
    OUGHT(awaited(loop, [&top] { return !anywhere(top.render({{0, 0}, {120, 40}}), "computing"); }));
    OUGHT(modals->current() == window.get());
    OUGHT(!listed(top.render({{0, 0}, {120, 40}}), "[ ]", "Album (1999)").empty());

    OUGHT(pressed(top, U' '));
    OUGHT(anywhere(top.render({{0, 0}, {120, 40}}), "Some of it is in the album already"));

    OUGHT(top.dispatch(enter));
    OUGHT(awaited(loop, [&top] { return anywhere(top.render({{0, 0}, {120, 40}}), "The album already has track 2 of disc 1"); }));
}

// F6: the approved files move one by one, the record has them as `Brought` with `moved` (also when
// read back from disk), and the empty source folder goes. F5 leaves the source.
TRIAL("Drop in: F6 moves and removes the empty source folder, F5 leaves the source") {
    const Ground ground{"twa-wrzut-f6"};

    const stdfs::path folder = ground.down / "Alien (1979)";
    const stdfs::path video = put(folder, "Alien.1979.mkv", "wideo");

    put(folder, "Subs/en.srt", "napisy");

    const Plan plan = ticked(approving(dropped(ground.quiet(), {folder}, ground.root, true, coded()).get()));

    const std::optional<Entry> entry = carried(chronicle(ground.root), plan, {}, coded()).get();

    OUGHT(entry.has_value());
    OUGHT(entry->cause == Cause::drop);
    OUGHT(entry->missed.empty());
    OUGHT(has(entry->steps, Brought{video, pathed("Alien (1979)/Alien (1979).mkv"), true, std::nullopt, ground.down}));
    SAME(inside(ground.root / "Alien (1979)" / "Alien (1979).mkv"), std::string{"wideo"});
    SAME(inside(ground.root / "Alien (1979)" / "Subs" / "en.srt"), std::string{"napisy"});
    OUGHT(!there(folder));

    const std::vector<Entry> read = chronicle(ground.root).entries().get();

    OUGHT(has(read.back().steps, Brought{video, pathed("Alien (1979)/Alien (1979).mkv"), true, std::nullopt, ground.down}));

    const stdfs::path kept = put(ground.down, "Heat (1995).mkv", "kopia");

    const Plan copy = ticked(approving(dropped(ground.quiet(), {kept}, ground.root, false, coded()).get()));

    OUGHT(carried(chronicle(ground.root), copy, {}, coded()).get().has_value());
    SAME(inside(kept), std::string{"kopia"});

    // F5 of an empty folder: it is made in the library and the source stays; cleaning up follows F6 only.
    std::error_code why;

    stdfs::create_directories(ground.down / "Pusty", why);

    const Plan empty = ticked(brought_in(dropped(ground.on, {ground.down / "Pusty"}, ground.root, false, coded()).get()));

    OUGHT(carried(chronicle(ground.root), empty, {}, coded()).get().has_value());
    OUGHT(there(ground.down / "Pusty"));
    OUGHT(stdfs::is_directory(ground.root / "Pusty"));
    SAME(inside(ground.root / "Heat (1995)" / "Heat (1995).mkv"), std::string{"kopia"});
}

// A target that appeared between the plan and the execution is skipped, and the source, also with
// F6, stays untouched. A source folder with something left in it does not go. Every file F6 brings
// keeps the folder it was dropped from, which F6 never removes.
TRIAL("Drop in: a target taken at execution time is skipped, the source stays") {
    const Ground ground{"twa-wrzut-wyscig"};

    const stdfs::path video = put(ground.down, "notes.txt", "moje");

    const Plan plan = ticked(brought_in(dropped(ground.on, {video}, ground.root, true, coded()).get()));

    put(ground.root, "notes.txt", "cudze");

    const std::optional<Entry> entry = carried(chronicle(ground.root), plan, {}, coded()).get();

    OUGHT(entry.has_value());
    OUGHT(entry->steps.empty());
    SAME(entry->missed, (std::vector<Missed>{Missed{pathed("notes.txt"), Amiss::taken}}));
    SAME(inside(video), std::string{"moje"});
    SAME(inside(ground.root / "notes.txt"), std::string{"cudze"});
}

// Undoing a drop in is the trash: every brought file and made folder, from the end, while the
// source after F5 stays where it was. The undo rows say what goes.
TRIAL("Drop in: undo puts what was brought into the trash, the source after F5 stays") {
    const Ground ground{"twa-wrzut-cofniecie"};

    const stdfs::path video = put(ground.down, "Heat (1995).mkv", "wideo");
    const stdfs::path subs = put(ground.down, "Heat (1995).srt", "napisy");

    const Plan plan = ticked(approving(dropped(ground.quiet(), {video}, ground.root, false, coded()).get()));

    const std::optional<Entry> entry = carried(chronicle(ground.root), plan, {}, coded()).get();

    OUGHT(entry.has_value());

    const Plan back = reversed(chronicle(ground.root), *entry).get();

    SAME(back.placements.size(), std::size_t{1});

    const Placement& one = back.placements.front();

    OUGHT(one.standing == Standing::certain);
    SAME(one.from, pathed("Heat (1995)"));
    OUGHT(has(one.steps, Trashed{pathed("Heat (1995)/Heat (1995).mkv")}));
    OUGHT(has(one.steps, Trashed{pathed("Heat (1995)/Heat (1995).srt")}));
    SAME(one.steps.back(), Step{Trashed{pathed("Heat (1995)")}});

    const std::optional<Entry> undone = carried(chronicle(ground.root), back, {}, coded()).get();

    OUGHT(undone.has_value());
    OUGHT(undone->missed.empty());
    OUGHT(!there(ground.root / "Heat (1995)"));
    SAME(inside(video), std::string{"wideo"});
    SAME(inside(subs), std::string{"napisy"});
}

// Undoing F6 sends each file back where it came from, making again, under the folder it was dropped
// from, the folders F6 removed once it had emptied them; the film's folder in the library goes to
// the trash. Redoing, from the history as it was written, brings the files in again.
TRIAL("Drop in: undoing F6 sends the files back into the folders F6 removed, redoing brings them in") {
    const Ground ground{"twa-wrzut-powrot"};

    const stdfs::path folder = ground.down / "Alien (1979)";
    const stdfs::path video = put(folder, "Alien.1979.mkv", "wideo");
    const stdfs::path subs = put(folder, "Subs/en.srt", "napisy");

    const Plan plan = ticked(approving(dropped(ground.quiet(), {folder}, ground.root, true, coded()).get()));

    OUGHT(carried(chronicle(ground.root), plan, {}, coded()).get().has_value());
    OUGHT(!there(folder));

    const Plan back = reversed(chronicle(ground.root), chronicle(ground.root).entries().get().back()).get();

    SAME(back.placements.size(), std::size_t{1});

    const Placement& one = back.placements.front();

    OUGHT(one.standing == Standing::certain);
    OUGHT(one.stranded.empty());
    OUGHT(has(one.steps, Returned{pathed("Alien (1979)/Alien (1979).mkv"), video, ground.down}));
    OUGHT(has(one.steps, Returned{pathed("Alien (1979)/Subs/en.srt"), subs, ground.down}));

    const std::optional<Entry> undone = carried(chronicle(ground.root), back, {}, coded()).get();

    OUGHT(undone.has_value() && undone->missed.empty());
    SAME(inside(video), std::string{"wideo"});
    SAME(inside(subs), std::string{"napisy"});
    OUGHT(!there(ground.root / "Alien (1979)"));

    const Plan again = reversed(chronicle(ground.root), chronicle(ground.root).entries().get().back()).get();

    OUGHT(again.placements.size() == 1 && again.placements.front().standing == Standing::certain);

    const std::optional<Entry> redone = carried(chronicle(ground.root), again, {}, coded()).get();

    OUGHT(redone.has_value() && redone->missed.empty());
    SAME(inside(ground.root / "Alien (1979)" / "Alien (1979).mkv"), std::string{"wideo"});
    SAME(inside(ground.root / "Alien (1979)" / "Subs" / "en.srt"), std::string{"napisy"});
    OUGHT(!there(video));
}

// A file taken with F6 that cannot go back goes to the library's trash, and the undo plan says why:
// the folder it was dropped from is out of reach (here removed, as an unplugged drive would be), or
// something else stands at its place now.
TRIAL("Drop in: undoing F6 without a way back sends the file to the trash and says why") {
    const Ground ground{"twa-wrzut-bez-powrotu"};
    const stdfs::path away = nooked("twa-wrzut-bez-powrotu-pendrive");

    const stdfs::path heat = put(away, "Heat (1995).mkv", "wideo heat");
    const stdfs::path ronin = put(ground.down, "Ronin (1998).mkv", "wideo ronin");

    for (const stdfs::path& one : {heat, ronin}) {
        const Plan plan = ticked(approving(dropped(ground.quiet(), {one}, ground.root, true, coded()).get()));

        OUGHT(carried(chronicle(ground.root), plan, {}, coded()).get().has_value());
    }

    std::error_code why;

    stdfs::remove_all(away, why);

    (void)put(ground.down, "Ronin (1998).mkv", "cudzy");

    const std::vector<Entry> read = chronicle(ground.root).entries().get();

    OUGHT(read.size() >= 2);

    const Plan heat_back = reversed(chronicle(ground.root), read[read.size() - 2]).get();
    const Plan ronin_back = reversed(chronicle(ground.root), read.back()).get();

    OUGHT(heat_back.placements.size() == 1 && ronin_back.placements.size() == 1);

    const Placement& gone = heat_back.placements.front();
    const Placement& taken = ronin_back.placements.front();

    OUGHT(gone.standing == Standing::certain);
    SAME(gone.stranded, (std::vector<Stranded>{Stranded{heat, away, Amiss::gone}}));
    OUGHT(has(gone.steps, Trashed{pathed("Heat (1995)/Heat (1995).mkv")}));
    SAME(taken.stranded, (std::vector<Stranded>{Stranded{ronin, ronin, Amiss::taken}}));

    const std::optional<Entry> undone = carried(chronicle(ground.root), heat_back, {}, coded()).get();

    OUGHT(undone.has_value() && undone->missed.empty());
    OUGHT(!there(ground.root / "Heat (1995)"));
    OUGHT(there(chronicle(ground.root).trash(*undone, pathed("Heat (1995)/Heat (1995).mkv"))));
    OUGHT(!there(away));
    SAME(inside(ground.down / "Ronin (1998).mkv"), std::string{"cudzy"});
}

// Matching a drop in neither reads nor writes the library's memory: its items lie in the library,
// and a drop-in plan would remove the records of all the items it does not contain.
TRIAL("Drop in: matching does not touch the library's memory of choices") {
    const Ground ground{"twa-wrzut-pamiec"};

    const std::string memory = R"({"version": 1, "entries": {"Inny (2000).mkv": {"size": 1, "written": 1, "asked": 1, "candidates": []}}})";

    put(ground.root, ".twa/matches.json", memory);

    const stdfs::path video = put(ground.down, "heat.1995.1080p.mkv");

    Search search;

    search.sources.push_back(talcite::Seam<Source>{std::make_shared<Answering>()});
    search.tongue = Tongue{"pl-PL", "en-US"};

    const Plan plan = dropped(ground.on, {video}, ground.root, false, coded()).get();
    const Plan got = matched(plan, search, twa::codecs::json()).get();

    SAME(got.placements.front().candidates.size(), std::size_t{1});
    SAME(inside(ground.root / ".twa" / "matches.json"), memory);
}

// A drop-in record in the history window: the brought files as rows, under the name they came from.
TRIAL("Drop in: the history window shows the brought files") {
    Entry one;

    one.number = 3;
    one.cause = Cause::drop;
    one.finished = true;
    one.steps = {Made{pathed("Heat (1995)")},
                 Brought{pathed("/dl/heat.1995.mkv"), pathed("Heat (1995)/Heat (1995).mkv"), true}};
    one.starts = {0};

    talcite::ui::Root top;

    const auto modals = std::make_shared<talcite::ui::Modals>();

    top.children().add(modals);

    (void)top.render({{0, 0}, {100, 30}});

    modals->open(std::make_shared<twa::ui::HistoryDialog>(std::vector<Entry>{one}, pathed("/filmy")));

    (void)top.render({{0, 0}, {100, 30}});

    OUGHT(pressed(top, talcite::ui::Code::tab));
    OUGHT(pressed(top, talcite::ui::Code::right));

    const talcite::Snapshot seen = top.render({{0, 0}, {100, 30}});

    OUGHT(anywhere(seen, "Drop in, items: 1"));

    bool folder = false;

    for (int y = 0; y < seen.size().high; ++y)
        folder = folder || (read(seen, y).find(native("Heat (1995)/")) != std::string::npos &&
                            read(seen, y).find(".mkv") == std::string::npos);

    OUGHT(folder);
    OUGHT(anywhere(seen, "heat.1995.mkv"));
    OUGHT(anywhere(seen, native("Heat (1995)/Heat (1995).mkv")));
}

// F5 into a library opens a drop in instead of a plain copy. A film nobody has said anything about
// waits unticked and would stay outside, and the pane says what Space approves; Enter and Keep the
// guess put it in its place from the layout with an NFO. "Drop in" carries it out, the result
// window of the drop-in tells the result, and the source panel is read again without marks.
TRIAL("Drop in: F5 into a library opens the plan, a decision puts the film in place") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    // Certain items going without a plan apply to Alt+U only; a drop in shows the plan even then.
    settings.set("shelf", "tidy", std::string{"certain"});

    talcite::Loop loop;

    const Ground ground{"twa-wrzut-ekran"};

    const stdfs::path video = put(ground.down, "Heat (1995).mkv", "wideo");

    twa::ui::Panels one{settings, coded()};

    one.visit(one.left(), ground.down);
    one.visit(one.right(), ground.root);

    OUGHT(turned(loop, *one.left(), ground.down));
    OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(pressed(one, talcite::ui::Code::insert));
    SAME(one.left()->marked().size(), std::size_t{1});
    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));

    const talcite::Snapshot plan = one.render({{0, 0}, {100, 30}});

    OUGHT(anywhere(plan, "Drop into:"));
    OUGHT(anywhere(plan, "Drop in 0 · 1 waiting >"));
    OUGHT(!listed(plan, "[ ]", "Heat (1995).mkv").empty());
    OUGHT(!anywhere(plan, "lands as it is"));
    OUGHT(anywhere(plan, "stays outside the library"));
    OUGHT(!anywhere(plan, "Space approves"));
    OUGHT(button(*one.modals()->current(), "Plain copy") != nullptr);

    // Enter, then Keep the guess: the film goes to its place.
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "Keep the guess: Heat (1995)"));
    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(awaited(loop, [&one] {
        const talcite::Snapshot seen = one.render({{0, 0}, {100, 30}});

        return anywhere(seen, "· decided") && !anywhere(seen, "computing");
    }));

    // The result window of the drop-in tells the result once the work is done: the drop-in as a
    // group, the film in it where it stands now.
    OUGHT(pressed(one, U'd'));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "Dropped in 1 of 1 item."); }));
    OUGHT(dynamic_cast<twa::ui::OutcomeDialog*>(one.modals()->current()) != nullptr);

    const talcite::Snapshot result = one.render({{0, 0}, {100, 30}});

    OUGHT(anywhere(result, "═ Drop-in result: twa-wrzut-ekran-lib"));
    OUGHT(anywhere(result, "from “twa-wrzut-ekran-dl” · 1 of 1"));
    OUGHT(anywhere(result, native("Heat (1995)/")));
    OUGHT(button(*one.modals()->current(), "Undo ticked") != nullptr);
    SAME(inside(ground.root / "Heat (1995)" / "Heat (1995).mkv"), std::string{"wideo"});
    OUGHT(there(ground.root / "Heat (1995)" / "Heat (1995).nfo"));
    SAME(inside(video), std::string{"wideo"});
    OUGHT(awaited(loop, [&one] { return one.left()->marked().empty(); }));

    one.modals()->close();
    settled(loop);
}

// Quitting while a drop-in is carried out asks first and names it; after Stop and quit the program
// waits for the drop-in, which ends where it stops safely: the film whole in its place or not
// there at all, the history without an entry left open, the source untouched.
TRIAL("Drop in: quitting while it runs waits for it, and it ends safely") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);
    settings.set("shelf", "tidy", std::string{"certain"});

    talcite::Loop loop;

    const Ground ground{"twa-wrzut-wyjscie"};

    const stdfs::path video = put(ground.down, "Heat (1995).mkv", "wideo");

    twa::ui::Panels one{settings, coded()};

    int ended = 0;

    const talcite::ui::Hook heard_quit = one.on<twa::ui::QuitEvent>([&ended](twa::ui::QuitEvent&) {
        ++ended;

        return true;
    });

    one.visit(one.left(), ground.down);
    one.visit(one.right(), ground.root);

    OUGHT(turned(loop, *one.left(), ground.down));
    OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(pressed(one, talcite::ui::Code::insert));
    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(awaited(loop, [&one] {
        const talcite::Snapshot seen = one.render({{0, 0}, {100, 30}});

        return anywhere(seen, "· decided") && !anywhere(seen, "computing");
    }));

    OUGHT(pressed(one, U'd'));
    OUGHT(one.hauling());

    // The drop-in checks the room first and does not know yet how many items it brings.
    OUGHT(pressed(one, talcite::ui::Code::f10));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "• bringing into “twa-wrzut-wyjscie-lib” — under way"));

    OUGHT(pressed(one, U'S'));
    SAME(ended, 0);
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "Stopping safely: bringing into “twa-wrzut-wyjscie-lib”."));

    OUGHT(awaited(loop, [&ended] { return ended == 1; }));
    OUGHT(!one.hauling());

    settled(loop);

    const bool came = there(ground.root / "Heat (1995)" / "Heat (1995).mkv");

    if (came) {
        SAME(inside(ground.root / "Heat (1995)" / "Heat (1995).mkv"), std::string{"wideo"});
        OUGHT(there(ground.root / "Heat (1995)" / "Heat (1995).nfo"));
    }

    for (const Entry& each : chronicle(ground.root).entries().get()) OUGHT(each.finished);

    SAME(inside(video), std::string{"wideo"});
}

// A drop-in takes the mark off an entry only when the plan brings something of it, the moment its
// job joins the queue: the film carried in loses it, the one left outside unticked keeps it, since
// no job ever had it.
TRIAL("Drop in: what came loses its mark, what stayed outside keeps it") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const Ground ground{"twa-wrzut-znaki"};

    (void)put(ground.down, "Heat (1995).mkv", "wideo");
    (void)put(ground.down, "Zodiac (2007).mkv", "wideo");

    twa::ui::Panels one{settings, coded()};

    one.visit(one.left(), ground.down);
    one.visit(one.right(), ground.root);

    OUGHT(turned(loop, *one.left(), ground.down));
    OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(pressed(one, talcite::ui::Code::insert));
    OUGHT(pressed(one, talcite::ui::Code::insert));
    SAME(one.left()->marked().size(), std::size_t{2});
    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "Drop in 0 · 2 waiting >"));

    // Space approves the first row, Heat, as its name says.
    OUGHT(pressed(one, U' '));
    OUGHT(awaited(loop, [&one] {
        const talcite::Snapshot seen = one.render({{0, 0}, {100, 30}});

        return anywhere(seen, "Drop in 1 · 1 waiting >") && !anywhere(seen, "computing");
    }));

    OUGHT(pressed(one, U'd'));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "Dropped in 1 of 1 item."); }));
    OUGHT(there(ground.root / "Heat (1995)" / "Heat (1995).mkv"));
    OUGHT(awaited(loop, [&one] { return one.left()->marked().size() == 1; }));

    const std::vector<const talcite::fs::Entry*> kept = one.left()->marked();

    OUGHT(!kept.empty() && kept.front()->where.filename() == "Zodiac (2007).mkv");

    one.modals()->close();
    settled(loop);
}

// The result window says what stayed outside and offers to decide on it: Decide on the rest opens
// the plan of a drop-in over the film left unticked, above the window, which stays. Carried out,
// that drop-in joins the window as a group of its own; the row of the film in the first group says
// it was decided on later, and nothing is left outside.
TRIAL("Drop in: the result window decides on the rest, and its drop-in joins the window") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const Ground ground{"twa-wrzut-reszta"};

    // Two contents, so the library does not take one film for the other's copy.
    (void)put(ground.down, "Heat (1995).mkv", "wideo heat");
    (void)put(ground.down, "Zodiac (2007).mkv", "wideo zodiac");

    twa::ui::Panels one{settings, coded()};

    one.visit(one.left(), ground.down);
    one.visit(one.right(), ground.root);

    OUGHT(turned(loop, *one.left(), ground.down));
    OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    (void)one.render({{0, 0}, {100, 30}});

    one.left()->mark(twa::ui::Filter{"*.mkv", false}, true);

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "Drop in 0 · 2 waiting >"); }));

    // Heat approved, Zodiac left unticked.
    OUGHT(pressed(one, U' '));
    OUGHT(awaited(loop, [&one] {
        const talcite::Snapshot seen = one.render({{0, 0}, {100, 30}});

        return anywhere(seen, "Drop in 1 · 1 waiting >") && !anywhere(seen, "computing");
    }));
    OUGHT(pressed(one, U'd'));
    OUGHT(showing<twa::ui::OutcomeDialog>(loop, one));

    const talcite::Snapshot first = one.render({{0, 0}, {100, 30}});

    OUGHT(anywhere(first, "Dropped in 1 of 1 item."));
    OUGHT(anywhere(first, "Outside the library: 1 (left unticked 1)."));
    OUGHT(row(first, "outside the library").find("Zodiac (2007).mkv") != std::string::npos);
    OUGHT(button(*one.modals()->current(), "Decide on the rest (1)") != nullptr);

    auto* window = dynamic_cast<twa::ui::OutcomeDialog*>(one.modals()->current());

    // The plan of the rest comes above the window: Zodiac alone.
    OUGHT(pressed(one, U'D'));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));

    const auto* plan = dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current());

    OUGHT(plan != nullptr && plan->plan().placements.size() == 1);
    OUGHT(plan != nullptr && plan->plan().placements.front().from.filename() == "Zodiac (2007).mkv");
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "Drop in 0 · 1 waiting >"); }));
    OUGHT(pressed(one, U' '));
    OUGHT(awaited(loop, [&one] {
        const talcite::Snapshot seen = one.render({{0, 0}, {100, 30}});

        return anywhere(seen, "Drop in 1 >") && !anywhere(seen, "computing");
    }));
    OUGHT(pressed(one, U'd'));

    // The same window, with the second drop-in as a group of its own.
    OUGHT(awaited(loop, [window] { return window->droppings().size() == 2; }));
    OUGHT(dynamic_cast<twa::ui::OutcomeDialog*>(one.modals()->current()) == window);
    OUGHT(there(ground.root / "Zodiac (2007)" / "Zodiac (2007).mkv"));

    const talcite::Snapshot second = one.render({{0, 0}, {100, 30}});

    OUGHT(anywhere(second, "Dropped in 2 of 2 items in 2 drop-ins."));
    OUGHT(!anywhere(second, "Outside the library"));
    OUGHT(row(second, "decided on at").find("Zodiac (2007).mkv") != std::string::npos);
    OUGHT(button(*one.modals()->current(), "Decide on the rest") != nullptr && !button(*one.modals()->current(), "Decide on the rest")->enabled());

    one.modals()->close();

    OUGHT(one.modals()->current() == nullptr);

    settled(loop);
}

// A file of the rest that leaves the disk while the window is open leaves the rest: the button
// counts without it and its row says so; one that comes back counts again. Decide on the rest
// looks at the files first, so a file gone before the window noticed opens no plan.
TRIAL("Drop in: a file of the rest gone from the disk no longer counts to the rest") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const Ground ground{"twa-wrzut-reszta-znika"};

    (void)put(ground.down, "Heat (1995).mkv", "wideo heat");
    (void)put(ground.down, "Zodiac (2007).mkv", "wideo zodiac");

    twa::ui::Panels one{settings, coded()};

    one.visit(one.left(), ground.down);
    one.visit(one.right(), ground.root);

    OUGHT(turned(loop, *one.left(), ground.down));
    OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    (void)one.render({{0, 0}, {100, 30}});

    one.left()->mark(twa::ui::Filter{"*.mkv", false}, true);

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "Drop in 0 · 2 waiting >"); }));
    OUGHT(pressed(one, U' '));
    OUGHT(awaited(loop, [&one] {
        const talcite::Snapshot seen = one.render({{0, 0}, {100, 30}});

        return anywhere(seen, "Drop in 1 · 1 waiting >") && !anywhere(seen, "computing");
    }));
    OUGHT(pressed(one, U'd'));
    OUGHT(showing<twa::ui::OutcomeDialog>(loop, one));
    OUGHT(awaited(loop, [&one] { return button(*one.modals()->current(), "Decide on the rest (1)") != nullptr; }));

    auto* window = dynamic_cast<twa::ui::OutcomeDialog*>(one.modals()->current());

    if (window == nullptr) return;

    // Zodiac leaves the disk behind twa's back.
    const stdfs::path zodiac = ground.down / "Zodiac (2007).mkv";
    const stdfs::path aside = ground.down.parent_path() / "twa-wrzut-reszta-znika-obok.mkv";

    stdfs::rename(zodiac, aside);

    OUGHT(awaited(loop, [&one] {
        talcite::ui::Button* rest = nullptr;

        if (auto* found = button(*one.modals()->current(), "Decide on the rest")) rest = found;

        return rest != nullptr && !rest->enabled();
    }));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "no longer on the disk"));

    // It comes back, and counts again.
    stdfs::rename(aside, zodiac);

    OUGHT(awaited(loop, [&one] { return button(*one.modals()->current(), "Decide on the rest (1)") != nullptr; }));
    OUGHT(!anywhere(one.render({{0, 0}, {100, 30}}), "no longer on the disk"));

    // Gone just before the press: the press looks first and opens no plan.
    stdfs::rename(zodiac, aside);

    OUGHT(pressed(one, U'D'));

    settled(loop);

    OUGHT(dynamic_cast<twa::ui::OutcomeDialog*>(one.modals()->current()) == window);
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "no longer on the disk"); }));

    stdfs::rename(aside, zodiac);

    one.modals()->close();
    settled(loop);
}

// A film whose place another file took between the plan and the run is skipped: the result window
// says so on its row and in the summary, counts it as the rest to decide on, and has nothing to
// undo. Both files stay as they were.
TRIAL("Drop in: the result window tells an item skipped at its taken place, as the rest") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const Ground ground{"twa-wrzut-pominiety"};

    (void)put(ground.down, "Heat (1995).mkv", "wideo heat");

    twa::ui::Panels one{settings, coded()};

    one.visit(one.left(), ground.down);
    one.visit(one.right(), ground.root);

    OUGHT(turned(loop, *one.left(), ground.down));
    OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    (void)one.render({{0, 0}, {100, 30}});

    one.left()->table()->which(1);

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "Drop in 0 · 1 waiting >"); }));
    OUGHT(pressed(one, U' '));
    OUGHT(awaited(loop, [&one] {
        const talcite::Snapshot seen = one.render({{0, 0}, {100, 30}});

        return anywhere(seen, "Drop in 1 >") && !anywhere(seen, "computing");
    }));

    // Someone else's file takes the place before the run.
    (void)put(ground.root, "Heat (1995)/Heat (1995).mkv", "cudze");

    OUGHT(pressed(one, U'd'));
    OUGHT(showing<twa::ui::OutcomeDialog>(loop, one));

    const talcite::Snapshot result = one.render({{0, 0}, {100, 30}});

    OUGHT(anywhere(result, "Dropped in 0 of 1 item."));
    OUGHT(anywhere(result, "Outside the library: 1 (skipped 1)."));
    OUGHT(row(result, "skipped: ").find("Heat (1995).mkv") != std::string::npos);
    OUGHT(button(*one.modals()->current(), "Decide on the rest (1)") != nullptr);
    OUGHT(!button(*one.modals()->current(), "Undo ticked")->enabled());
    SAME(inside(ground.root / "Heat (1995)" / "Heat (1995).mkv"), std::string{"cudze"});
    SAME(inside(ground.down / "Heat (1995).mkv"), std::string{"wideo heat"});

    one.modals()->close();
    settled(loop);
}

// A refusal of the system says in the pane what the system said, so the person knows why the film
// stayed outside; an item missed for another reason keeps its own sentence.
TRIAL("Drop in: the result window gives the system's own words for a refusal") {
    talcite::ui::Root top;

    const auto modals = std::make_shared<talcite::ui::Modals>();
    const auto window = std::make_shared<twa::ui::OutcomeDialog>(stdfs::path{"/filmy"}, std::chrono::days{30});

    twa::ui::Dropping one;

    one.entry = 142;
    one.into = "/filmy";
    one.arrivals.push_back(twa::ui::Arrival{"First Blood (1982)", {}, "/pobrane/Rambo.mp4", {}, twa::ui::Fate::skipped, Amiss::refused, "Access is denied."});

    window->gathered(std::move(one));

    top.children().add(modals);
    (void)top.render({{0, 0}, {120, 40}});
    modals->open(window);

    bool told = false;

    for (int step = 0; step < 4 && !told; ++step) {
        told = anywhere(top.render({{0, 0}, {120, 40}}), "Skipped: the system refused: Access is denied.");

        talcite::ui::KeyEvent down{talcite::ui::Key{talcite::ui::Code::down}};

        (void)top.dispatch(down);
    }

    OUGHT(told);
}

// A film taken with F6 and undone from the result window goes back where it came from, and its row
// says so; one whose folder is out of reach meanwhile goes to the library's trash, and the window
// says why, where it lies and for how long. The folder has a long name, as paths on Windows are
// long: the reason stands before the path, which the line cuts at its end.
TRIAL("Drop in: the result window undoes F6 back to the folder, or tells why the file went to the trash") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const Ground ground{"twa-wrzut-f6-okno"};
    const stdfs::path pen = ground.down / stdfs::path{"pendrive " + std::string(80, 'x')};

    const stdfs::path heat = put(ground.down, "Heat (1995).mkv", "wideo heat");
    const stdfs::path zodiac = put(pen, "Zodiac (2007).mkv", "wideo zodiac");

    twa::ui::Panels one{settings, coded()};

    one.visit(one.right(), ground.root);

    OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    // Each film with F6 from its folder, approved and carried out; the result window of each.
    for (const stdfs::path& film : {heat, zodiac}) {
        one.visit(one.left(), film.parent_path());

        OUGHT(turned(loop, *one.left(), film.parent_path()));

        (void)one.render({{0, 0}, {100, 30}});

        one.left()->mark(twa::ui::Filter{talcite::fs::to_string(film.filename()), false}, true);

        OUGHT(pressed(one, talcite::ui::Code::f6));
        OUGHT(pressed(one, talcite::ui::Code::enter));
        OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
        OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "Drop in 0 · 1 waiting >"); }));
        OUGHT(pressed(one, U' '));
        OUGHT(awaited(loop, [&one] {
            const talcite::Snapshot seen = one.render({{0, 0}, {100, 30}});

            return anywhere(seen, "Drop in 1 >") && !anywhere(seen, "computing");
        }));
        OUGHT(pressed(one, U'd'));
        OUGHT(showing<twa::ui::OutcomeDialog>(loop, one));
        OUGHT(!there(film));

        if (film == zodiac) break;

        // Heat: ticked and undone at once, back in its folder.
        OUGHT(pressed(one, talcite::ui::Code::down));
        OUGHT(pressed(one, U' '));
        OUGHT(pressed(one, U'U'));
        OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "Undone: 1."); }));
        SAME(inside(heat), std::string{"wideo heat"});
        OUGHT(!there(ground.root / "Heat (1995)"));
        OUGHT(row(one.render({{0, 0}, {100, 30}}), "undone · back in").find("“twa-wrzut-f6-okno-dl”") != std::string::npos);

        one.modals()->close();
        settled(loop);
    }

    // Zodiac's folder out of reach: it goes to the library's trash, and the window says why. The
    // panel leaves the folder first, so its own complaint about the folder does not cover the
    // window.
    one.visit(one.left(), ground.down);

    OUGHT(turned(loop, *one.left(), ground.down));

    std::error_code why;

    stdfs::remove_all(pen, why);

    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(pressed(one, U' '));
    OUGHT(pressed(one, U'U'));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "Undone: 1."); }));

    const talcite::Snapshot result = one.render({{0, 0}, {100, 30}});

    OUGHT(anywhere(result, "Not back where they came from: 1 — in the library's trash."));
    OUGHT(anywhere(result, "could not go back to"));
    OUGHT(anywhere(result, "Not reachable (a drive or a share that is not connected): "));
    OUGHT(anywhere(result, "It lies in the library's trash for 30 days"));
    OUGHT(anywhere(result, "undone · in the library's trash"));
    OUGHT(!there(ground.root / "Zodiac (2007)"));
    OUGHT(!there(pen));

    one.modals()->close();
    settled(loop);
}

// Ctrl+Z after F6, with the folder the film came from out of reach: the undo plan says before
// anything moves that the film goes to the library's trash and why, the reason before the long
// path, and the result counts it.
TRIAL("Drop in: Ctrl+Z after F6 without a way back says beforehand the file goes to the trash") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const Ground ground{"twa-wrzut-f6-cofnij"};
    const stdfs::path pen = ground.down / stdfs::path{"pendrive " + std::string(80, 'x')};

    (void)put(pen, "Heat (1995).mkv", "wideo heat");

    twa::ui::Panels one{settings, coded()};

    one.visit(one.left(), pen);
    one.visit(one.right(), ground.root);

    OUGHT(turned(loop, *one.left(), pen));
    OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    (void)one.render({{0, 0}, {110, 30}});

    one.left()->table()->which(1);

    OUGHT(pressed(one, talcite::ui::Code::f6));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {110, 30}}), "Drop in 0 · 1 waiting >"); }));
    OUGHT(pressed(one, U' '));
    OUGHT(awaited(loop, [&one] {
        const talcite::Snapshot seen = one.render({{0, 0}, {110, 30}});

        return anywhere(seen, "Drop in 1 >") && !anywhere(seen, "computing");
    }));
    OUGHT(pressed(one, U'd'));
    OUGHT(showing<twa::ui::OutcomeDialog>(loop, one));

    one.modals()->close();

    one.visit(one.left(), ground.down);

    OUGHT(turned(loop, *one.left(), ground.down));

    std::error_code why;

    stdfs::remove_all(pen, why);

    one.visit(one.right(), ground.root);

    OUGHT(awaited(loop, [&one] {
        const std::vector<talcite::fs::Entry>& seen = one.right()->entries();

        return std::any_of(seen.begin(), seen.end(), [](const talcite::fs::Entry& each) { return each.where.filename() == "Heat (1995)"; });
    }));
    OUGHT(pressed(one, talcite::ui::Code::tab));
    OUGHT(pressed(one, U'z', talcite::ui::Mods{.ctrl = true}));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {110, 30}}), "to the library's trash: "); }));
    OUGHT(anywhere(one.render({{0, 0}, {110, 30}}), "to the library's trash: out of reach — "));
    OUGHT(pressed(one, U'U'));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {110, 30}}), "Not back where they came from: 1 — in the library's trash."); }));
    OUGHT(!there(ground.root / "Heat (1995)"));

    one.modals()->close();
    settled(loop);
}

// Enter on an item outside the library plans that item alone, of all the rest.
TRIAL("Drop in: Enter on an item of the rest plans it alone") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const Ground ground{"twa-wrzut-enter"};

    (void)put(ground.down, "Heat (1995).mkv", "wideo heat");
    (void)put(ground.down, "Ronin (1998).mkv", "wideo ronin");
    (void)put(ground.down, "Zodiac (2007).mkv", "wideo zodiac");

    twa::ui::Panels one{settings, coded()};

    one.visit(one.left(), ground.down);
    one.visit(one.right(), ground.root);

    OUGHT(turned(loop, *one.left(), ground.down));
    OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    (void)one.render({{0, 0}, {100, 30}});

    one.left()->mark(twa::ui::Filter{"*.mkv", false}, true);

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "Drop in 0 · 3 waiting >"); }));

    // Heat approved, Ronin and Zodiac left unticked.
    OUGHT(pressed(one, U' '));
    OUGHT(awaited(loop, [&one] {
        const talcite::Snapshot seen = one.render({{0, 0}, {100, 30}});

        return anywhere(seen, "Drop in 1 · 2 waiting >") && !anywhere(seen, "computing");
    }));
    OUGHT(pressed(one, U'd'));
    OUGHT(showing<twa::ui::OutcomeDialog>(loop, one));
    OUGHT(button(*one.modals()->current(), "Decide on the rest (2)") != nullptr);

    // The rows: the heading, Heat, then the two outside. Enter on the first of them.
    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));

    const auto* plan = dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current());

    OUGHT(plan != nullptr && plan->plan().placements.size() == 1);

    one.modals()->close();
    one.modals()->close();
    settled(loop);
}

// Undo ticked undoes only what is ticked: of two films brought in by one drop-in, the one ticked
// goes to the library's trash and its row says so, the other stays where it came.
TRIAL("Drop in: the result window undoes the ticked items and leaves the rest of the drop-in") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const Ground ground{"twa-wrzut-cofanie"};

    // Two contents, so the library does not take one film for the other's copy.
    (void)put(ground.down, "Heat (1995).mkv", "wideo heat");
    (void)put(ground.down, "Zodiac (2007).mkv", "wideo zodiac");

    twa::ui::Panels one{settings, coded()};

    one.visit(one.left(), ground.down);
    one.visit(one.right(), ground.root);

    OUGHT(turned(loop, *one.left(), ground.down));
    OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    (void)one.render({{0, 0}, {100, 30}});

    one.left()->mark(twa::ui::Filter{"*.mkv", false}, true);

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "Drop in 0 · 2 waiting >"); }));
    OUGHT(pressed(one, U'+'));
    OUGHT(awaited(loop, [&one] {
        const talcite::Snapshot seen = one.render({{0, 0}, {100, 30}});

        return anywhere(seen, "Drop in 2 >") && !anywhere(seen, "computing");
    }));
    OUGHT(pressed(one, U'd'));
    OUGHT(showing<twa::ui::OutcomeDialog>(loop, one));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "Dropped in 2 of 2 items."));
    OUGHT(there(ground.root / "Zodiac (2007)" / "Zodiac (2007).mkv"));

    // The rows: the heading, Heat, Zodiac. Nothing ticked, Undo is dimmed.
    OUGHT(!button(*one.modals()->current(), "Undo ticked")->enabled());
    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(pressed(one, U' '));
    OUGHT(button(*one.modals()->current(), "Undo ticked (1)") != nullptr && button(*one.modals()->current(), "Undo ticked (1)")->enabled());
    OUGHT(pressed(one, U'U'));

    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "Undone: 1."); }));
    OUGHT(!stdfs::exists(ground.root / "Zodiac (2007)" / "Zodiac (2007).mkv"));
    OUGHT(there(ground.root / "Heat (1995)" / "Heat (1995).mkv"));
    OUGHT(there(ground.down / "Zodiac (2007).mkv"));

    const talcite::Snapshot after = one.render({{0, 0}, {100, 30}});

    OUGHT(row(after, "in the library's trash").find("Zodiac (2007)") != std::string::npos);
    OUGHT(anywhere(after, "· 2 of 2 · 1 undone"));
    OUGHT(button(*one.modals()->current(), "Undo ticked") != nullptr && !button(*one.modals()->current(), "Undo ticked")->enabled());

    one.modals()->close();
    settled(loop);
}

// F5 towards a library says under the field that the plan comes first, and
// Enter opens it. Towards an ordinary folder, or with the setting for plain copies, the window has
// no such sentence.
TRIAL("Drop in: F5 towards a library says beforehand that the plan comes first") {
    twa::Settings settings;

    talcite::Loop loop;

    const Ground ground{"twa-wrzut-zapowiedz"};
    const stdfs::path plain = nooked("twa-wrzut-zapowiedz-zwykly");

    put(ground.down, "Heat (1995).mkv", "wideo");

    const std::string said = "Into the library “" + talcite::fs::to_string(ground.root.filename()) + "”: the plan comes first";

    twa::ui::Panels one{settings, coded()};

    one.visit(one.left(), ground.down);
    one.visit(one.right(), ground.root);

    OUGHT(turned(loop, *one.left(), ground.down));
    OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), said));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));

    one.modals()->close();
    settled(loop);

    // The same window towards an ordinary folder says nothing of a plan.
    one.visit(one.right(), plain);

    OUGHT(awaited(loop, [&one, &plain] { return one.right()->where() == plain; }));

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "Copy file"));
    OUGHT(!anywhere(one.render({{0, 0}, {100, 30}}), "Into the library"));
    OUGHT(pressed(one, talcite::ui::Code::escape));

    // With plain copies set, a library is an ordinary target too.
    settings.set("shelf", "drop", std::string{"copy"});

    one.visit(one.right(), ground.root);

    OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "Copy file"));
    OUGHT(!anywhere(one.render({{0, 0}, {100, 30}}), "Into the library"));
    OUGHT(pressed(one, talcite::ui::Code::escape));

    settled(loop);
}

// What already lies in the library goes as an ordinary copy, by the queue's rule, so F5 from a
// folder of the library to its root says nothing of a plan.
TRIAL("Drop in: F5 within a library says nothing of a plan") {
    twa::Settings settings;

    talcite::Loop loop;

    const Ground ground{"twa-wrzut-wewnatrz"};

    put(ground.root, "Inne/notatki.txt", "x");

    twa::ui::Panels one{settings, coded()};

    one.visit(one.left(), ground.root / "Inne");
    one.visit(one.right(), ground.root);

    OUGHT(turned(loop, *one.left(), ground.root / "Inne"));
    OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "Copy file"));
    OUGHT(!anywhere(one.render({{0, 0}, {100, 30}}), "Into the library"));
    OUGHT(pressed(one, talcite::ui::Code::escape));

    settled(loop);
}

// The sentence follows a place chosen with Browse...: a folder of the library chosen in the tree
// brings it, an ordinary folder chosen after it takes it away again, by the rule the queue goes by;
// so does a new name in the library, which the queue copies as a plain file.
TRIAL("Drop in: the plan's sentence follows the place chosen with Browse…") {
    twa::Settings settings;

    talcite::Loop loop;

    const Ground ground{"twa-wrzut-przegladaj"};
    const stdfs::path plain = nooked("twa-wrzut-przegladaj-zwykly");

    put(ground.down, "Heat (1995).mkv", "wideo");

    const std::string said = "Into the library “" + talcite::fs::to_string(ground.root.filename()) + "”: the plan comes first";

    twa::ui::Panels one{settings, coded()};

    // The right panel goes through the library, so that the tree knows it.
    one.visit(one.left(), ground.down);
    one.visit(one.right(), ground.root);

    OUGHT(turned(loop, *one.left(), ground.down));
    OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    one.visit(one.right(), plain);

    OUGHT(awaited(loop, [&one, &plain] { return one.right()->where() == plain; }));

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(!anywhere(one.render({{0, 0}, {100, 30}}), "Into the library"));

    const auto chosen = [&one, &loop](const stdfs::path& folder) {
        if (!pressed(one, talcite::ui::Code::tab) || !pressed(one, talcite::ui::Code::enter)) return false;

        if (!awaited(loop, [&one] { return dynamic_cast<twa::ui::TreeDialog*>(one.modals()->current()) != nullptr; })) return false;

        dynamic_cast<twa::ui::TreeDialog*>(one.modals()->current())->view()->select(folder);

        return pressed(one, talcite::ui::Code::enter);
    };

    OUGHT(chosen(ground.root));
    OUGHT(awaited(loop, [&one, &said] { return anywhere(one.render({{0, 0}, {100, 30}}), said); }));

    OUGHT(chosen(plain));
    OUGHT(awaited(loop, [&one] {
        return dynamic_cast<twa::ui::Prompt*>(one.modals()->current()) != nullptr && !anywhere(one.render({{0, 0}, {100, 30}}), "Into the library");
    }));

    OUGHT(pressed(one, talcite::ui::Code::end));

    typed(one, "/nowy.mkv");

    OUGHT(chosen(ground.root));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "nowy.mkv"); }));

    settled(loop);

    OUGHT(!anywhere(one.render({{0, 0}, {100, 30}}), "Into the library"));
    OUGHT(pressed(one, talcite::ui::Code::escape));

    settled(loop);
}

namespace {

// Lets a holding reader go when the trial ends, before the panels go: the work it holds is the
// panels', and they wait for it.
template <typename Held>
struct Freed {
    std::shared_ptr<Held> held;

    // Lets go.
    ~Freed() { held->let_go(); }
};

// An XML reader that holds every NFO with the mark in it until it is let go, so a plan that reads
// such an NFO on the pool stands still, as long as a trial needs it to, and the trial does not
// depend on how fast the pool is. Everything else it reads at once. It lets go when it goes, so a
// trial that fails leaves no worker waiting.
class Holding : public talcite::Codec<talcite::xml::Document> {
public:
    // The mark an NFO carries to be held.
    static constexpr std::string_view mark = "twa-held";

    // Lets go of what waits.
    ~Holding() override { let_go(); }

    Holding(const Holding&) = delete;
    Holding& operator=(const Holding&) = delete;
    Holding(Holding&&) = delete;
    Holding& operator=(Holding&&) = delete;

    Holding() = default;

    // The reader's name.
    [[nodiscard]] std::string_view name() const override { return "held pugixml"; }

    // Reads the document; one with the mark waits first until `let_go`.
    [[nodiscard]] std::string decode(const talcite::Bytes& given, talcite::xml::Document& into) override {
        const std::string text = talcite::text(given);

        if (text.find(mark) != std::string::npos) {
            std::unique_lock<std::mutex> lock{guard_};

            reached_ = true;

            freed_.wait(lock, [this] { return free_; });
        }

        return real_->decode(given, into);
    }

    // Writes the document as the real reader does.
    [[nodiscard]] std::string encode(const talcite::xml::Document& given, talcite::Bytes& into) override {
        return real_->encode(given, into);
    }

    // Whether a document with the mark has been asked for.
    [[nodiscard]] bool reached() {
        const std::lock_guard<std::mutex> lock{guard_};

        return reached_;
    }

    // Lets the held documents be read, and those that come later at once.
    void let_go() {
        {
            const std::lock_guard<std::mutex> lock{guard_};

            free_ = true;
        }

        freed_.notify_all();
    }

private:
    std::shared_ptr<talcite::Codec<talcite::xml::Document>> real_ = talcite::adapters::pugixml::codec();
    std::mutex guard_;
    std::condition_variable freed_;
    bool reached_ = false;
    bool free_ = false;
};

}

// A second drop into a library while the plan of the first is still being made is refused: the
// hint line says what is looked through, beside the bar and Cancel of the first, and only the first
// plan's window comes, with the first film alone. The first plan reads the film's NFO, which the
// reader holds, so the second drop comes while the first is planned however fast the pool is.
TRIAL("Drop in: a second drop while one is planned is refused, and only the first plan comes") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const Ground ground{"twa-wrzut-drugi"};

    put(ground.down, "Heat (1995).mkv", "wideo");
    put(ground.down, "Heat (1995).nfo", "<movie><title>Heat</title><year>1995</year><tag>" + std::string{Holding::mark} + "</tag></movie>");
    put(ground.down, "Ronin (1998).mkv", "wideo");

    const std::string library = talcite::fs::to_string(ground.root.filename());

    const auto reader = std::make_shared<Holding>();

    twa::ui::Panels one{settings, twa::codecs::Xml{reader}};

    const Freed<Holding> freed{reader};

    one.visit(one.left(), ground.down);
    one.visit(one.right(), ground.root);

    OUGHT(turned(loop, *one.left(), ground.down));
    OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    (void)one.render({{0, 0}, {120, 30}});

    // The left panel: `..`, then the files by name.
    one.left()->table()->which(1);

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one, &library, &reader] {
        return reader->reached() && anywhere(one.render({{0, 0}, {120, 30}}), "Planning the drop into " + library + "…");
    }));

    one.left()->table()->which(3);

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one, &library] { return anywhere(one.render({{0, 0}, {120, 30}}), "Still looking through " + library + "."); }));
    OUGHT(one.modals()->current() == nullptr);
    OUGHT(anywhere(one.render({{0, 0}, {120, 30}}), "Planning the drop into " + library + "…"));

    reader->let_go();

    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));

    const auto* window = dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current());

    OUGHT(window != nullptr && window->plan().placements.size() == 1);
    OUGHT(window != nullptr && window->plan().placements.front().from.filename() == "Heat (1995).mkv");

    one.modals()->close();

    settled(loop, 60);

    OUGHT(one.modals()->current() == nullptr);
}

namespace {

// A reader of media descriptions that holds the first description asked for until it is let go: a
// copy that meets a film of the same name asks for the descriptions of both before its clash
// window, so it stands still in the middle of its job, as long as a trial needs it to. Whatever
// asks later (the plan window, for running times) gets its answer at once. It describes nothing.
class Described : public talcite::MetaProvider {
public:
    Described() = default;

    // Lets go of what waits.
    ~Described() override { let_go(); }

    Described(const Described&) = delete;
    Described& operator=(const Described&) = delete;
    Described(Described&&) = delete;
    Described& operator=(Described&&) = delete;

    // The reader's name.
    [[nodiscard]] std::string_view name() const override { return "held descriptions"; }

    // The first time waits until `let_go`; then, and every other time, says that it has no
    // description.
    [[nodiscard]] std::string describe(talcite::meta::Reader&, talcite::meta::Description&) override {
        std::unique_lock<std::mutex> lock{guard_};

        if (reached_) return "no description";

        reached_ = true;

        freed_.wait(lock, [this] { return free_; });

        return "no description";
    }

    // No pictures.
    [[nodiscard]] std::string picture(talcite::meta::Reader&, std::size_t, talcite::Bytes&) override { return "no picture"; }

    // Whether the first description has been asked for.
    [[nodiscard]] bool reached() {
        const std::lock_guard<std::mutex> lock{guard_};

        return reached_;
    }

    // Lets the held description go.
    void let_go() {
        {
            const std::lock_guard<std::mutex> lock{guard_};

            free_ = true;
        }

        freed_.notify_all();
    }

private:
    std::mutex guard_;
    std::condition_variable freed_;
    bool reached_ = false;
    bool free_ = false;
};

}

// One queue for everything that writes: a drop carried out while a copy runs waits behind it, and
// goes once the copy has ended. The copy meets a film of the same name and stands still asking for
// the descriptions of both, which the reader holds, so the drop is carried out while the copy runs
// however fast the pool is.
TRIAL("Queue: a plan carried out while a copy runs waits behind it, and goes after it") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const Ground ground{"twa-kolejka-plan"};
    const stdfs::path aside = nooked("twa-kolejka-plan-cel");

    put(ground.down, "Ronin (1998).mkv", "wideo");
    put(ground.down, "x.mkv", "nowy");
    put(aside, "x.mkv", "stary");

    const auto reader = std::make_shared<Described>();

    twa::ui::Panels one{settings, twa::codecs::Readers{coded(), twa::codecs::Meta{reader}}};

    const Freed<Described> freed{reader};

    one.visit(one.left(), ground.down);
    one.visit(one.right(), aside);

    OUGHT(turned(loop, *one.left(), ground.down));
    OUGHT(awaited(loop, [&one, &aside] { return one.right()->where() == aside; }));

    (void)one.render({{0, 0}, {120, 30}});

    // The left panel: `..`, Ronin (1998).mkv, x.mkv. The copy of x.mkv runs into its clash.
    one.left()->table()->which(2);

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&reader] { return reader->reached(); }));
    OUGHT(one.hauling());
    OUGHT(anywhere(one.render({{0, 0}, {120, 30}}), "Copying 1/1"));

    // Ronin into the library, through the plan, approved and carried out.
    one.visit(one.right(), ground.root);

    OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    one.left()->table()->which(1);

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(awaited(loop, [&one] { return !anywhere(one.render({{0, 0}, {120, 30}}), "computing"); }));
    OUGHT(pressed(one, U' '));
    OUGHT(awaited(loop, [&one] {
        const talcite::Snapshot now = one.render({{0, 0}, {120, 30}});

        return anywhere(now, "Drop in 1") && !anywhere(now, "computing");
    }));
    OUGHT(pressed(one, U'd'));
    OUGHT(awaited(loop, [&one] { return one.modals()->current() == nullptr; }));

    const talcite::Snapshot waiting = one.render({{0, 0}, {120, 30}});

    OUGHT(anywhere(waiting, "Copying 1/1"));
    OUGHT(anywhere(waiting, "+1 waiting"));

    settled(loop, 30);

    OUGHT(!stdfs::exists(ground.root / "Ronin (1998)"));

    // The copy goes on to its clash window; Skip ends it, and the plan takes its turn.
    reader->let_go();

    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {120, 30}}), "already has a file named"); }));
    OUGHT(pressed(one, U'S'));
    OUGHT(awaited(loop, [&ground] { return stdfs::exists(ground.root / "Ronin (1998)" / "Ronin (1998).mkv"); }));
    OUGHT(awaited(loop, [&one] { return !one.hauling(); }));

    SAME(inside(aside / "x.mkv"), std::string{"stary"});

    one.modals()->close();

    settled(loop, 60);
}

// Drop-ins into one library that follow one another in the queue end in one result window: the
// first one's result waits while the next one waits or runs, and the window holds both, each as a
// group, with the sum of both above them. Closing it leaves no other window behind. A copy that
// meets a film of the same name stands still asking for the descriptions of both, which the reader
// holds, so both drop-ins are carried out while it runs and wait behind it.
TRIAL("Queue: drop-ins one after another into one library end in one result window") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const Ground ground{"twa-kolejka-wynik"};
    const stdfs::path aside = nooked("twa-kolejka-wynik-cel");

    put(ground.down, "Heat (1995).mkv", "wideo heat");
    put(ground.down, "Ronin (1998).mkv", "wideo ronin");
    put(ground.down, "x.mkv", "nowy");
    put(aside, "x.mkv", "stary");

    const auto reader = std::make_shared<Described>();

    twa::ui::Panels one{settings, twa::codecs::Readers{coded(), twa::codecs::Meta{reader}}};

    const Freed<Described> freed{reader};

    one.visit(one.left(), ground.down);
    one.visit(one.right(), aside);

    OUGHT(turned(loop, *one.left(), ground.down));
    OUGHT(awaited(loop, [&one, &aside] { return one.right()->where() == aside; }));

    (void)one.render({{0, 0}, {120, 30}});

    // The left panel: `..`, Heat (1995).mkv, Ronin (1998).mkv, x.mkv. The copy of x.mkv runs into
    // its clash.
    one.left()->table()->which(3);

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&reader] { return reader->reached(); }));

    one.visit(one.right(), ground.root);

    OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    // Heat, then Ronin, each through its plan, approved and carried out.
    for (const std::size_t at : {std::size_t{1}, std::size_t{2}}) {
        one.left()->table()->which(at);

        OUGHT(pressed(one, talcite::ui::Code::f5));
        OUGHT(pressed(one, talcite::ui::Code::enter));
        OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
        OUGHT(awaited(loop, [&one] { return !anywhere(one.render({{0, 0}, {120, 30}}), "computing"); }));
        OUGHT(pressed(one, U' '));
        OUGHT(awaited(loop, [&one] {
            const talcite::Snapshot now = one.render({{0, 0}, {120, 30}});

            return anywhere(now, "Drop in 1") && !anywhere(now, "computing");
        }));
        OUGHT(pressed(one, U'd'));
        OUGHT(awaited(loop, [&one] { return one.modals()->current() == nullptr; }));
    }

    OUGHT(anywhere(one.render({{0, 0}, {120, 30}}), "+2 waiting"));

    // The copy goes on to its clash window; Skip ends it, and both drop-ins go.
    reader->let_go();

    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {120, 30}}), "already has a file named"); }));
    OUGHT(pressed(one, U'S'));
    OUGHT(showing<twa::ui::OutcomeDialog>(loop, one));
    OUGHT(!one.hauling());
    OUGHT(there(ground.root / "Heat (1995)" / "Heat (1995).mkv"));
    OUGHT(there(ground.root / "Ronin (1998)" / "Ronin (1998).mkv"));

    const auto* window = dynamic_cast<twa::ui::OutcomeDialog*>(one.modals()->current());

    OUGHT(window != nullptr && window->droppings().size() == 2);

    const talcite::Snapshot result = one.render({{0, 0}, {120, 30}});

    OUGHT(anywhere(result, "Dropped in 2 of 2 items in 2 drop-ins."));

    int headings = 0;

    for (int y = 0; y < 30; ++y)
        if (const std::string line = read(result, y); line.find("Drop-in at ") != std::string::npos && line.find(" · 1 of 1") != std::string::npos)
            ++headings;

    SAME(headings, 2);

    one.modals()->close();

    OUGHT(one.modals()->current() == nullptr);

    settled(loop, 60);

    OUGHT(one.modals()->current() == nullptr);
}

// A refresh while the scan of a library folder runs reads the listing alone, and the rows keep what
// the library's memory says of them until the scan brings their items. The reader holds the scan
// at the film's NFO, so the refresh comes while it runs.
TRIAL("Panel: a refresh during the scan keeps what the library's memory says of a row") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const Ground ground{"twa-pamiec-odswiez"};
    const stdfs::path memory = nooked("twa-pamiec-odswiez-pamiec");

    put(ground.root, "Heat (1995)/Heat (1995).mkv", "wideo");
    put(ground.root, "Heat (1995)/Heat (1995).nfo",
        "<movie><title>Heat</title><year>1995</year><tag>" + std::string{Holding::mark} + "</tag></movie>");

    // The row of the film as the memory knows it: the entry's time and size, another title.
    const std::vector<talcite::fs::Entry> listed = talcite::fs::list(ground.root).get();
    const auto film = std::find_if(listed.begin(), listed.end(), [](const talcite::fs::Entry& one) { return one.where.filename() == "Heat (1995)"; });

    OUGHT(film != listed.end());

    if (film == listed.end()) return;

    Identity known;

    known.kind = Kind::movie;
    known.title = "Gorączka";
    known.years.from = 1995;

    twa::shelf::Recall kept;

    kept.rows[stdfs::path{"."}] = {twa::shelf::Recalled{"Heat (1995)", film->modified, film->size, known}};

    twa::shelf::written_recall(twa::shelf::recall_file(memory, ground.root), std::make_shared<const twa::shelf::Recall>(kept), twa::codecs::json()).get();

    const auto reader = std::make_shared<Holding>();

    twa::ui::Panels one{settings, twa::codecs::Xml{reader}};

    const Freed<Holding> freed{reader};

    one.recall_at(memory);
    one.visit(one.left(), ground.root);

    OUGHT(awaited(loop, [&one, &reader] { return reader->reached() && anywhere(one.render({{0, 0}, {120, 30}}), "Gorączka"); }));

    one.revisit(ground.root);

    settled(loop, 30);

    OUGHT(anywhere(one.render({{0, 0}, {120, 30}}), "Gorączka"));

    reader->let_go();

    settled(loop, 60);
}

// The person comes first: while a plan the person asked for is counted, the queue rests, and a
// copy that starts meanwhile rests at its first place of rest (after at most one piece of the file:
// its work starts at once); the hint line says the queue waits for the plan. The reader holds the
// plan, so the copy stands still for as long as the trial needs, however fast the disk is; when
// the plan window comes, the copy goes on and ends.
TRIAL("Queue: a copy rests while a plan the person asked for is counted, and goes on when its window comes") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const Ground ground{"twa-kolejka-ustep"};
    const stdfs::path aside = nooked("twa-kolejka-ustep-cel");

    put(ground.down, "Heat (1995).mkv", "wideo");
    put(ground.down, "Heat (1995).nfo", "<movie><title>Heat</title><year>1995</year><tag>" + std::string{Holding::mark} + "</tag></movie>");
    bulky(ground.down, "zwykly.bin", std::size_t{64} << 20);

    const std::string library = talcite::fs::to_string(ground.root.filename());

    const auto reader = std::make_shared<Holding>();

    twa::ui::Panels one{settings, twa::codecs::Xml{reader}};

    const Freed<Holding> freed{reader};

    one.visit(one.left(), ground.down);
    one.visit(one.right(), ground.root);

    OUGHT(turned(loop, *one.left(), ground.down));
    OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    (void)one.render({{0, 0}, {120, 30}});

    // The left panel: `..`, Heat (1995).mkv, Heat (1995).nfo, zwykly.bin.
    one.left()->table()->which(1);

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one, &library, &reader] {
        return reader->reached() && anywhere(one.render({{0, 0}, {120, 30}}), "Planning the drop into " + library + "…");
    }));

    // A plain copy elsewhere while the plan is counted.
    one.visit(one.right(), aside);

    OUGHT(awaited(loop, [&one, &aside] { return one.right()->where() == aside; }));

    one.left()->table()->which(3);

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one] {
        const talcite::Snapshot now = one.render({{0, 0}, {160, 30}});

        return anywhere(now, "Copying 1/1") && anywhere(now, "waits for the plan");
    }));

    settled(loop, 30);

    // How far the copy got, as the hint line counts it. Not the size of the target: Windows'
    // own copy (`CopyFileExW`) gives the target its whole size at the start.
    const auto copied = [&one] {
        const std::string line = row(one.render({{0, 0}, {160, 30}}), "Copying 1/1");
        const std::size_t from = line.find("Copying 1/1 · ");
        const std::size_t to = line.find(" of 64.0 MB");

        return from == std::string::npos || to == std::string::npos ? std::string{} : line.substr(from, to - from);
    };

    const std::string rested = copied();

    settled(loop, 30);

    OUGHT(!rested.empty());
    OUGHT(rested != "Copying 1/1 · 64.0 MB");
    SAME(copied(), rested);
    OUGHT(one.hauling());

    reader->let_go();

    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(awaited(loop, [&one] { return !one.hauling(); }));

    SAME(stdfs::file_size(aside / "zwykly.bin"), std::uintmax_t{64 << 20});
    OUGHT(!anywhere(one.render({{0, 0}, {160, 30}}), "waits for the plan"));

    // Done with, the copied entry is the queue's no longer: Insert marks it again.
    one.modals()->close();
    one.left()->table()->which(3);

    OUGHT(pressed(one, talcite::ui::Code::insert));

    SAME(one.left()->marked().size(), std::size_t{1});

    one.modals()->close();

    settled(loop, 60);
}

// A copy that goes into the panels' history rests for a plan as any other: its intent is in the
// history before it starts, the bar stands still with the bytes, and the entry with the copy comes
// once the plan window has come and the copy has ended.
TRIAL("Queue: a copy kept in the panels' history rests for a plan, and its entry comes at its end") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const Ground ground{"twa-kolejka-ustep-historia"};
    const stdfs::path aside = nooked("twa-kolejka-ustep-historia-cel");
    const stdfs::path kept = nooked("twa-kolejka-ustep-historia-dziennik");

    put(ground.down, "Heat (1995).mkv", "wideo");
    put(ground.down, "Heat (1995).nfo", "<movie><title>Heat</title><year>1995</year><tag>" + std::string{Holding::mark} + "</tag></movie>");
    bulky(ground.down, "zwykly.bin", std::size_t{64} << 20);

    const auto reader = std::make_shared<Holding>();

    twa::ui::Panels one{settings, twa::codecs::Xml{reader}};

    const Freed<Holding> freed{reader};

    one.panel_history_at(kept);
    one.visit(one.left(), ground.down);
    one.visit(one.right(), ground.root);

    OUGHT(turned(loop, *one.left(), ground.down));
    OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    (void)one.render({{0, 0}, {120, 30}});

    one.left()->table()->which(1);

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&reader] { return reader->reached(); }));

    one.visit(one.right(), aside);

    OUGHT(awaited(loop, [&one, &aside] { return one.right()->where() == aside; }));

    one.left()->table()->which(3);

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));

    const auto copied = [&one] {
        const std::string line = row(one.render({{0, 0}, {160, 30}}), "Copying 1/1");
        const std::size_t from = line.find("Copying 1/1 · ");
        const std::size_t to = line.find(" of 64.0 MB");

        return from == std::string::npos || to == std::string::npos ? std::string{} : line.substr(from, to - from);
    };

    OUGHT(awaited(loop, [&one, &copied] { return anywhere(one.render({{0, 0}, {160, 30}}), "waits for the plan") && !copied().empty(); }));

    settled(loop, 30);

    const std::string rested = copied();

    settled(loop, 30);

    OUGHT(rested != "Copying 1/1 · 64.0 MB");
    SAME(copied(), rested);
    OUGHT(History{kept, twa::codecs::json()}.entries().get().size() == 1);

    reader->let_go();

    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(awaited(loop, [&one] { return !one.hauling(); }));

    std::vector<Entry> all;

    OUGHT(awaited(loop, [&all, &kept] {
        all = History{kept, twa::codecs::json()}.entries().get();

        return all.size() == 1 && all.front().finished;
    }));

    if (all.size() != 1) return;

    OUGHT(all.front().cause == Cause::copy);

    const auto* made = all.front().steps.empty() ? nullptr : std::get_if<Copied>(&all.front().steps.front());

    OUGHT(made != nullptr && made->at == aside / "zwykly.bin" && made->pieces.size() == 1 && made->pieces.front().size == (std::size_t{64} << 20));

    one.modals()->close();

    settled(loop, 60);
}

// Quitting does not wait for a plan the person asked for: a copy under way, resting for it, goes on
// once the person has chosen Stop and quit, ends whole, and the program quits while the plan is
// still being counted.
TRIAL("Queue: quitting while a copy rests for a plan lets the copy go on to its end, then quits") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const Ground ground{"twa-kolejka-ustep-wyjscie"};
    const stdfs::path aside = nooked("twa-kolejka-ustep-wyjscie-cel");

    put(ground.down, "Heat (1995).mkv", "wideo");
    put(ground.down, "Heat (1995).nfo", "<movie><title>Heat</title><year>1995</year><tag>" + std::string{Holding::mark} + "</tag></movie>");
    bulky(ground.down, "zwykly.bin", std::size_t{64} << 20);

    const auto reader = std::make_shared<Holding>();

    twa::ui::Panels one{settings, twa::codecs::Xml{reader}};

    const Freed<Holding> freed{reader};

    int ended = 0;

    const talcite::ui::Hook heard_quit = one.on<twa::ui::QuitEvent>([&ended](twa::ui::QuitEvent&) {
        ++ended;

        return true;
    });

    one.visit(one.left(), ground.down);
    one.visit(one.right(), ground.root);

    OUGHT(turned(loop, *one.left(), ground.down));
    OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    (void)one.render({{0, 0}, {120, 30}});

    one.left()->table()->which(1);

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&reader] { return reader->reached(); }));

    one.visit(one.right(), aside);

    OUGHT(awaited(loop, [&one, &aside] { return one.right()->where() == aside; }));

    one.left()->table()->which(3);

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one, &ground] {
        const stdfs::path copying = ground.down / "zwykly.bin";

        return anywhere(one.render({{0, 0}, {160, 30}}), "waits for the plan") && !one.left()->queued(copying) &&
               one.left()->busy(copying);
    }));

    OUGHT(pressed(one, talcite::ui::Code::f10));
    OUGHT(anywhere(one.render({{0, 0}, {160, 30}}), "• copying “zwykly.bin” — now 1 of 1"));
    OUGHT(pressed(one, U'S'));

    OUGHT(awaited(loop, [&ended] { return ended == 1; }));
    OUGHT(!one.hauling());
    OUGHT(anywhere(one.render({{0, 0}, {160, 30}}), "Planning the drop into"));

    SAME(stdfs::file_size(aside / "zwykly.bin"), std::uintmax_t{64 << 20});

    reader->let_go();

    settled(loop, 60);

    one.modals()->close();

    settled(loop, 60);
}

// Cancel stops a copy that rests: the copy is let go of, talcite removes what it wrote, and it does
// not go on when the plan window comes.
TRIAL("Queue: Cancel stops a copy that rests, and it does not go on when the plan comes") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const Ground ground{"twa-kolejka-ustep-stop"};
    const stdfs::path aside = nooked("twa-kolejka-ustep-stop-cel");

    put(ground.down, "Heat (1995).mkv", "wideo");
    put(ground.down, "Heat (1995).nfo", "<movie><title>Heat</title><year>1995</year><tag>" + std::string{Holding::mark} + "</tag></movie>");
    bulky(ground.down, "zwykly.bin", std::size_t{64} << 20);

    const auto reader = std::make_shared<Holding>();

    twa::ui::Panels one{settings, twa::codecs::Xml{reader}};

    const Freed<Holding> freed{reader};

    one.visit(one.left(), ground.down);
    one.visit(one.right(), ground.root);

    OUGHT(turned(loop, *one.left(), ground.down));
    OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    (void)one.render({{0, 0}, {120, 30}});

    one.left()->table()->which(1);

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&reader] { return reader->reached(); }));

    one.visit(one.right(), aside);

    OUGHT(awaited(loop, [&one, &aside] { return one.right()->where() == aside; }));

    one.left()->table()->which(3);

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {160, 30}}), "waits for the plan"); }));

    // The copy began last, so the key of Cancel stops it.
    OUGHT(pressed(one, U'x', talcite::ui::Mods{.ctrl = true}));
    OUGHT(pressed(one, U'c'));
    OUGHT(awaited(loop, [&one] { return !one.hauling(); }));

    reader->let_go();

    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));

    settled(loop, 60);

    OUGHT(!stdfs::exists(aside / "zwykly.bin"));

    one.modals()->close();

    settled(loop, 60);
}

// The screen going away mid-copy (`~Queue`) lets go of the work: a copy that rests for a plan is
// cancelled, talcite removes what it wrote under its own name, and the file stays only where it
// was.
TRIAL("Queue: a copy that rests for a plan is cancelled when the screen goes away") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const Ground ground{"twa-kolejka-ustep-koniec"};
    const stdfs::path aside = nooked("twa-kolejka-ustep-koniec-cel");

    put(ground.down, "Heat (1995).mkv", "wideo");
    put(ground.down, "Heat (1995).nfo", "<movie><title>Heat</title><year>1995</year><tag>" + std::string{Holding::mark} + "</tag></movie>");
    bulky(ground.down, "zwykly.bin", std::size_t{64} << 20);

    const auto reader = std::make_shared<Holding>();

    auto one = std::make_unique<twa::ui::Panels>(settings, twa::codecs::Xml{reader});

    const Freed<Holding> freed{reader};

    one->visit(one->left(), ground.down);
    one->visit(one->right(), ground.root);

    OUGHT(turned(loop, *one->left(), ground.down));
    OUGHT(awaited(loop, [&one, &ground] { return one->right()->where() == ground.root; }));

    (void)one->render({{0, 0}, {120, 30}});

    one->left()->table()->which(1);

    OUGHT(pressed(*one, talcite::ui::Code::f5));
    OUGHT(pressed(*one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&reader] { return reader->reached(); }));

    one->visit(one->right(), aside);

    OUGHT(awaited(loop, [&one, &aside] { return one->right()->where() == aside; }));

    one->left()->table()->which(3);

    OUGHT(pressed(*one, talcite::ui::Code::f5));
    OUGHT(pressed(*one, talcite::ui::Code::enter));
    // The copy writes under a name of its own (`.part`) until it ends.
    OUGHT(awaited(loop, [&one, &aside] {
        return anywhere(one->render({{0, 0}, {160, 30}}), "waits for the plan") && !stdfs::is_empty(aside);
    }));
    OUGHT(one->hauling());

    one.reset();

    OUGHT(awaited(loop, [&aside] { return stdfs::is_empty(aside); }));

    settled(loop, 60);

    OUGHT(stdfs::is_empty(aside));
    SAME(stdfs::file_size(ground.down / "zwykly.bin"), std::uintmax_t{64 << 20});
}

// The same for a drop-in under way (`Carriage`): the screen going away cancels it while it rests
// before its copy. The film's place in the library, held for it, goes, and the entry of the history
// ends as cut, with the folder the drop-in made as its step.
TRIAL("Queue: a drop-in that rests for a plan is cancelled when the screen goes away") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const Ground ground{"twa-kolejka-wrzut-koniec"};
    const stdfs::path held = ground.root / "Heat (1995)" / "Heat (1995).mkv";

    bulky(ground.down, "Heat (1995).mkv", std::size_t{64} << 20);
    put(ground.down, "Ronin (1998).mkv", "wideo");
    put(ground.down, "Ronin (1998).nfo", "<movie><title>Ronin</title><year>1998</year><tag>" + std::string{Holding::mark} + "</tag></movie>");

    const auto reader = std::make_shared<Holding>();

    auto one = std::make_unique<twa::ui::Panels>(settings, twa::codecs::Xml{reader});

    const Freed<Holding> freed{reader};

    one->visit(one->left(), ground.down);
    one->visit(one->right(), ground.root);

    OUGHT(turned(loop, *one->left(), ground.down));
    OUGHT(awaited(loop, [&one, &ground] { return one->right()->where() == ground.root; }));

    (void)one->render({{0, 0}, {120, 30}});

    // The left panel: `..`, Heat (1995).mkv, Ronin (1998).mkv, Ronin (1998).nfo. Heat goes first.
    one->left()->table()->which(1);

    OUGHT(pressed(*one, talcite::ui::Code::f5));
    OUGHT(pressed(*one, talcite::ui::Code::enter));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, *one));
    OUGHT(awaited(loop, [&one] { return !anywhere(one->render({{0, 0}, {120, 30}}), "computing"); }));
    OUGHT(pressed(*one, U' '));
    OUGHT(awaited(loop, [&one] {
        const talcite::Snapshot now = one->render({{0, 0}, {120, 30}});

        return anywhere(now, "Drop in 1") && !anywhere(now, "computing");
    }));
    OUGHT(pressed(*one, U'd'));
    OUGHT(one->modals()->current() == nullptr);

    // Ronin's plan, which the reader holds, makes the drop-in of Heat rest.
    one->left()->table()->which(2);

    OUGHT(pressed(*one, talcite::ui::Code::f5));
    OUGHT(pressed(*one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one, &reader, &held] {
        const talcite::Snapshot now = one->render({{0, 0}, {160, 30}});

        return reader->reached() && anywhere(now, "Bringing in 1/1") && anywhere(now, "waits for the plan") && !gone(held);
    }));
    OUGHT(one->hauling());

    one.reset();

    OUGHT(awaited(loop, [&held] { return gone(held); }));

    // The entry closes in the background after the drop-in ends; a busy machine takes longer than a
    // fixed number of turns.
    std::vector<Entry> all;

    (void)awaited(loop, [&all, &ground] {
        all = chronicle(ground.root).entries().get();

        return all.size() == 1 && all.front().finished;
    });

    SAME(all.size(), std::size_t{1});

    if (all.empty()) return;

    OUGHT(all.front().finished);
    SAME(all.front().ended, Ended::cut);
    SAME(all.front().steps.size(), std::size_t{1});
    OUGHT(gone(held));
    SAME(stdfs::file_size(ground.down / "Heat (1995).mkv"), std::uintmax_t{64 << 20});
}

// Cancel in the middle of a drop-in's copy, here while it rests for a plan: the copy is cut short,
// the folder made for the film is taken back, and the result window tells the film as not carried
// out, not as skipped, since nothing refused it (`Carriage::dropping`).
TRIAL("Queue: Cancel cuts a drop-in short in its copy, and the film is not carried out") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const Ground ground{"twa-kolejka-wrzut-stop"};
    const stdfs::path held = ground.root / "Heat (1995)" / "Heat (1995).mkv";

    bulky(ground.down, "Heat (1995).mkv", std::size_t{64} << 20);
    put(ground.down, "Ronin (1998).mkv", "wideo");
    put(ground.down, "Ronin (1998).nfo", "<movie><title>Ronin</title><year>1998</year><tag>" + std::string{Holding::mark} + "</tag></movie>");

    const auto reader = std::make_shared<Holding>();

    twa::ui::Panels one{settings, twa::codecs::Xml{reader}};

    const Freed<Holding> freed{reader};

    one.visit(one.left(), ground.down);
    one.visit(one.right(), ground.root);

    OUGHT(turned(loop, *one.left(), ground.down));
    OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    (void)one.render({{0, 0}, {120, 30}});

    // The left panel: `..`, Heat (1995).mkv, Ronin (1998).mkv, Ronin (1998).nfo. Heat goes first.
    one.left()->table()->which(1);

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(awaited(loop, [&one] { return !anywhere(one.render({{0, 0}, {120, 30}}), "computing"); }));
    OUGHT(pressed(one, U' '));
    OUGHT(awaited(loop, [&one] {
        const talcite::Snapshot now = one.render({{0, 0}, {120, 30}});

        return anywhere(now, "Drop in 1") && !anywhere(now, "computing");
    }));
    OUGHT(pressed(one, U'd'));
    OUGHT(one.modals()->current() == nullptr);

    // Ronin's plan, which the reader holds, makes the drop-in of Heat rest in its copy.
    one.left()->table()->which(2);

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one, &reader, &held] {
        const talcite::Snapshot now = one.render({{0, 0}, {160, 30}});

        return reader->reached() && anywhere(now, "Bringing in 1/1") && anywhere(now, "waits for the plan") && stdfs::exists(held);
    }));

    // The Cancel of the drop-in is the one after its bar on the hint line, the mouse's way to it.
    const talcite::Snapshot hint = one.render({{0, 0}, {160, 30}});
    const std::string line = row(hint, "Bringing in 1/1");
    const std::size_t bar = line.find("Bringing in 1/1");
    const std::size_t cancel = line.find("[Cancel]", bar);

    OUGHT(cancel != std::string::npos);

    int y = 0;

    while (y < hint.size().high && read(hint, y) != line) ++y;

    talcite::ui::ClickEvent click{{static_cast<int>(talcite::measured(line.substr(0, cancel)).wide) + 1, y}, talcite::ui::Mouse::left};

    OUGHT(one.dispatch(click));
    OUGHT(showing<twa::ui::OutcomeDialog>(loop, one));

    const talcite::Snapshot result = one.render({{0, 0}, {120, 30}});

    OUGHT(anywhere(result, "Stopped after 0 of 1 item."));
    OUGHT(!row(result, "not carried out").empty());
    OUGHT(!anywhere(result, "skipped"));
    OUGHT(!stdfs::exists(ground.root / "Heat (1995)"));

    one.modals()->close();
    reader->let_go();

    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));

    one.modals()->close();

    settled(loop, 60);
}

// Stop and quit during a drop-in: the drop-in stops safely and its result window does not come,
// since the program ends a moment later and the window would only flash; the result stays in the
// library's history. The drop-in rests for a plan first, so it is still under way when F10 comes.
TRIAL("Queue: quitting during a drop-in ends without its result window") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const Ground ground{"twa-kolejka-wrzut-wyjscie"};
    const stdfs::path held = ground.root / "Heat (1995)" / "Heat (1995).mkv";

    bulky(ground.down, "Heat (1995).mkv", std::size_t{64} << 20);
    put(ground.down, "Ronin (1998).mkv", "wideo");
    put(ground.down, "Ronin (1998).nfo", "<movie><title>Ronin</title><year>1998</year><tag>" + std::string{Holding::mark} + "</tag></movie>");

    const auto reader = std::make_shared<Holding>();

    twa::ui::Panels one{settings, twa::codecs::Xml{reader}};

    const Freed<Holding> freed{reader};

    int ended = 0;

    const talcite::ui::Hook heard_quit = one.on<twa::ui::QuitEvent>([&ended](twa::ui::QuitEvent&) {
        ++ended;

        return true;
    });

    one.visit(one.left(), ground.down);
    one.visit(one.right(), ground.root);

    OUGHT(turned(loop, *one.left(), ground.down));
    OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    (void)one.render({{0, 0}, {120, 30}});

    // The left panel: `..`, Heat (1995).mkv, Ronin (1998).mkv, Ronin (1998).nfo. Heat goes first.
    one.left()->table()->which(1);

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(awaited(loop, [&one] { return !anywhere(one.render({{0, 0}, {120, 30}}), "computing"); }));
    OUGHT(pressed(one, U' '));
    OUGHT(awaited(loop, [&one] {
        const talcite::Snapshot now = one.render({{0, 0}, {120, 30}});

        return anywhere(now, "Drop in 1") && !anywhere(now, "computing");
    }));
    OUGHT(pressed(one, U'd'));
    OUGHT(one.modals()->current() == nullptr);

    one.left()->table()->which(2);

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one, &reader, &held] {
        return reader->reached() && anywhere(one.render({{0, 0}, {160, 30}}), "waits for the plan") && stdfs::exists(held);
    }));

    OUGHT(pressed(one, talcite::ui::Code::f10));
    OUGHT(pressed(one, U'S'));
    OUGHT(awaited(loop, [&ended] { return ended == 1; }));

    settled(loop, 30);

    OUGHT(one.modals()->current() == nullptr);
    OUGHT(!chronicle(ground.root).entries().get().empty());

    reader->let_go();

    settled(loop, 60);

    one.modals()->close();

    settled(loop, 60);
}

// What the queue still has is not taken again. An entry a job moves away (F6 under way) is not
// deleted by F8 nor toggled by Insert, and the hint line says it is in the queue already; a film
// another drop-in brings into the library (F5, waiting behind the move) is not planned again, so a
// second drop of it alone says the same, and one together with another film plans only the other.
// The move stands still asking for the descriptions of both files of its clash, which the reader
// holds, so all of this happens while it runs.
TRIAL("Drop in: what the queue moves away or already brings in is not taken again") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const Ground ground{"twa-kolejka-raz"};
    const stdfs::path aside = nooked("twa-kolejka-raz-cel");

    put(ground.down, "Heat (1995).mkv", "wideo");
    put(ground.down, "Ronin (1998).mkv", "wideo");
    put(ground.down, "x.mkv", "nowy");
    put(aside, "x.mkv", "stary");

    const auto reader = std::make_shared<Described>();

    twa::ui::Panels one{settings, twa::codecs::Readers{coded(), twa::codecs::Meta{reader}}};

    const Freed<Described> freed{reader};

    one.visit(one.left(), ground.down);
    one.visit(one.right(), aside);

    OUGHT(turned(loop, *one.left(), ground.down));
    OUGHT(awaited(loop, [&one, &aside] { return one.right()->where() == aside; }));

    (void)one.render({{0, 0}, {120, 30}});

    // The left panel: `..`, Heat (1995).mkv, Ronin (1998).mkv, x.mkv. The move of x.mkv runs into
    // its clash and stands still.
    one.left()->table()->which(3);

    OUGHT(pressed(one, talcite::ui::Code::f6));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&reader] { return reader->reached(); }));
    OUGHT(anywhere(one.render({{0, 0}, {120, 30}}), "Moving 1/1"));

    OUGHT(pressed(one, talcite::ui::Code::f8));
    OUGHT(one.modals()->current() == nullptr);
    OUGHT(anywhere(one.render({{0, 0}, {120, 30}}), "These are in the queue already."));
    OUGHT(pressed(one, talcite::ui::Code::insert));
    OUGHT(one.left()->marked().empty());

    // Ronin into the library with F5, approved and carried out: it waits behind the move.
    one.visit(one.right(), ground.root);

    OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    one.left()->table()->which(2);

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(awaited(loop, [&one] { return !anywhere(one.render({{0, 0}, {120, 30}}), "computing"); }));
    OUGHT(pressed(one, U' '));
    OUGHT(awaited(loop, [&one] {
        const talcite::Snapshot now = one.render({{0, 0}, {120, 30}});

        return anywhere(now, "Drop in 1") && !anywhere(now, "computing");
    }));
    OUGHT(pressed(one, U'd'));
    OUGHT(awaited(loop, [&one] { return one.modals()->current() == nullptr; }));
    OUGHT(anywhere(one.render({{0, 0}, {120, 30}}), "+1 waiting"));

    // A drop with F5 only copies Ronin, so F8 may still wait behind it; No leaves it.
    one.left()->table()->which(2);

    OUGHT(pressed(one, talcite::ui::Code::f8));
    OUGHT(anywhere(one.render({{0, 0}, {120, 30}}), "Delete file"));
    OUGHT(pressed(one, U'N'));
    OUGHT(one.modals()->current() == nullptr);

    // Of x.mkv, which goes away, and Heat, F8 asks only about Heat.
    one.left()->mark(twa::ui::Filter{"x.mkv", false}, true);
    one.left()->mark(twa::ui::Filter{"Heat*", false}, true);

    OUGHT(pressed(one, talcite::ui::Code::f8));
    OUGHT(anywhere(one.render({{0, 0}, {120, 30}}), "\"Heat (1995).mkv\"?"));
    OUGHT(pressed(one, U'N'));

    one.left()->mark(twa::ui::Filter{"*", false}, false);

    // Ronin alone again: nothing to plan.
    one.left()->table()->which(2);

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {120, 30}}), "These are in the queue already."); }));

    settled(loop, 30);

    OUGHT(one.modals()->current() == nullptr);

    // Ronin and Heat: only Heat is planned.
    one.left()->mark(twa::ui::Filter{"*(19*", false}, true);

    SAME(one.left()->marked().size(), std::size_t{2});

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));

    const auto* window = dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current());

    OUGHT(window != nullptr && window->plan().placements.size() == 1);
    OUGHT(window != nullptr && window->plan().placements.front().from.filename() == "Heat (1995).mkv");

    one.modals()->close();

    // The move goes on to its clash window; Skip ends it, and Ronin comes, once.
    reader->let_go();

    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {120, 30}}), "already has a file named"); }));
    OUGHT(pressed(one, U'S'));
    OUGHT(awaited(loop, [&ground] { return stdfs::exists(ground.root / "Ronin (1998)" / "Ronin (1998).mkv"); }));
    OUGHT(awaited(loop, [&one] { return !one.hauling(); }));
    OUGHT(!stdfs::exists(ground.root / "Heat (1995)"));

    one.modals()->close();

    settled(loop, 60);
}

// The setting "Plain copy" and the button of that name in the drop-in window lead to the plain copy
// queue: the file lands under its own name where it was pointed.
TRIAL("Drop in: the copy setting and the Plain copy button make a plain copy") {
    talcite::Loop loop;

    const Ground ground{"twa-wrzut-zwykle"};

    put(ground.down, "Heat (1995).mkv", "wideo");

    {
        twa::Settings settings;

    settings.set("panel", "guard", 0);

        settings.set("shelf", "drop", std::string{"copy"});

        twa::ui::Panels one{settings, coded()};

        one.visit(one.left(), ground.down);
        one.visit(one.right(), ground.root);

        OUGHT(turned(loop, *one.left(), ground.down));
        OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

        (void)one.render({{0, 0}, {100, 30}});

        OUGHT(pressed(one, talcite::ui::Code::down));
        OUGHT(pressed(one, talcite::ui::Code::f5));
        OUGHT(pressed(one, talcite::ui::Code::enter));
        OUGHT(awaited(loop, [&ground] { return there(ground.root / "Heat (1995).mkv"); }));
        OUGHT(dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()) == nullptr);

        settled(loop);
    }

    std::error_code why;

    stdfs::remove(ground.root / "Heat (1995).mkv", why);

    // A target that is not a folder (a new name in the library), a source from the same library, and
    // a target in a book library: each time the plain queue.
    {
        twa::Settings settings;

        twa::ui::Panels one{settings, coded()};

        one.visit(one.left(), ground.down);
        one.visit(one.right(), ground.root);

        OUGHT(turned(loop, *one.left(), ground.down));
        OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

        (void)one.render({{0, 0}, {100, 30}});

        OUGHT(pressed(one, talcite::ui::Code::down));
        OUGHT(pressed(one, talcite::ui::Code::f5));
        typed(one, "/Inna nazwa.mkv");
        OUGHT(pressed(one, talcite::ui::Code::enter));
        OUGHT(awaited(loop, [&ground] { return there(ground.root / "Inna nazwa.mkv"); }));
        OUGHT(dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()) == nullptr);

        settled(loop);
    }

    {
        put(ground.root, "Sub/.keep");

        twa::Settings settings;

        twa::ui::Panels one{settings, coded()};

        one.visit(one.left(), ground.root);
        one.visit(one.right(), ground.root / "Sub");

        OUGHT(turned(loop, *one.left(), ground.root));
        OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root / "Sub"; }));

        (void)one.render({{0, 0}, {100, 30}});

        twa::ui::Filter only;

        only.pattern = "Inna nazwa.mkv";
        one.left()->mark(only, true);

        OUGHT(pressed(one, talcite::ui::Code::f5));
        OUGHT(pressed(one, talcite::ui::Code::enter));
        OUGHT(awaited(loop, [&ground] { return there(ground.root / "Sub" / "Inna nazwa.mkv"); }));
        OUGHT(dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()) == nullptr);

        settled(loop);
    }

    {
        const stdfs::path books = nooked("twa-wrzut-ksiazki");

        founded(Library{books, Layout::neutral, Realm::book, true}, twa::codecs::json()).get();

        twa::Settings settings;

        twa::ui::Panels one{settings, coded()};

        one.visit(one.left(), ground.down);
        one.visit(one.right(), books);

        OUGHT(turned(loop, *one.left(), ground.down));
        OUGHT(awaited(loop, [&one, &books] { return one.right()->where() == books; }));

        (void)one.render({{0, 0}, {100, 30}});

        OUGHT(pressed(one, talcite::ui::Code::down));
        OUGHT(pressed(one, talcite::ui::Code::f5));
        OUGHT(pressed(one, talcite::ui::Code::enter));
        OUGHT(awaited(loop, [&books] { return there(books / "Heat (1995).mkv"); }));
        OUGHT(dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()) == nullptr);

        settled(loop);
    }

    twa::Settings settings;

    settings.set("panel", "guard", 0);

    twa::ui::Panels one{settings, coded()};

    one.visit(one.left(), ground.down);
    one.visit(one.right(), ground.root);

    OUGHT(turned(loop, *one.left(), ground.down));
    OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(pressed(one, U'l'));
    OUGHT(awaited(loop, [&ground] { return there(ground.root / "Heat (1995).mkv"); }));
    OUGHT(!there(ground.root / "Heat (1995)"));

    settled(loop);
}

// The drop-in window: one section of what comes in, with its own heading, nothing ticked (what is
// not approved stays outside), rows saying what each is, under their own names, also a thing nothing
// is known about, and a pane with what the item is, that it stays outside and what Space approves.
// Space approves the row and the pane then says where it goes.
TRIAL("Drop in: the window ticks nothing, and Space approves a row, which then goes to its place") {
    talcite::Loop loop;

    const Ground ground{"twa-wrzut-okno"};

    std::error_code why;

    stdfs::create_directories(ground.root / "Zajety", why);

    const stdfs::path folder = ground.down / "Alien (1979)";

    put(folder, "Alien.1979.mkv");
    put(folder, "Subs/en.srt");

    const stdfs::path doubtful = put(ground.down, "heat.1995.1080p.mkv");
    const stdfs::path notes = put(ground.down, "notes.txt");
    const stdfs::path taken = put(ground.down, "Zajety/a.txt").parent_path();

    const Plan plan = dropped(ground.on, {folder, doubtful, notes, taken}, ground.root, false, coded()).get();

    talcite::ui::Root top;

    const auto modals = std::make_shared<talcite::ui::Modals>();

    top.children().add(modals);

    (void)top.render({{0, 0}, {100, 40}});

    modals->open(std::make_shared<twa::ui::ReviewDialog>(defaults(), plan));

    const talcite::Snapshot seen = top.render({{0, 0}, {100, 40}});

    OUGHT(anywhere(seen, "Drop in 0 · 4 waiting >"));
    OUGHT(!listed(seen, "[ ]", native("Alien (1979)/")).empty());
    OUGHT(!listed(seen, "[ ]", "heat.1995.1080p.mkv").empty());
    OUGHT(!listed(seen, "[ ]", "notes.txt").empty());
    OUGHT(!listed(seen, "[ ]", "Zajety").empty());
    OUGHT(listed(seen, "[ ]", "heat.1995.1080p.mkv").find("lands as it is") == std::string::npos);
    OUGHT(listed(seen, "[ ]", "Zajety").find("the name tells nothing") != std::string::npos);
    OUGHT(anywhere(seen, "Drop in 0"));

    // The pane of the first item: what it is and that it stays outside; what Space approves the
    // first line says already, so the last one stays empty.
    OUGHT(anywhere(seen, "Alien (1979) · recognized from the file name"));
    OUGHT(anywhere(seen, "stays outside the library"));
    OUGHT(!anywhere(seen, "Space approves"));

    OUGHT(pressed(top, U' '));
    OUGHT(awaited(loop, [&top] {
        const talcite::Snapshot now = top.render({{0, 0}, {100, 40}});

        return anywhere(now, native("Goes to: Alien (1979)/")) && !anywhere(now, "computing");
    }));

    const talcite::Snapshot after = top.render({{0, 0}, {100, 40}});

    OUGHT(anywhere(after, "Drop in 1 · 3 waiting >"));
    OUGHT(listed(after, "[x]", native("Alien (1979)/")).find("approved") != std::string::npos);
    OUGHT(anywhere(after, "Drop in 1"));

    modals->close();
    settled(loop);
}

// A drop in with sources: the window asks about an item nobody decided, the source's candidate
// stands first in the decision window, and taking it arranges the item with an NFO that holds the
// details from the source.
TRIAL("Drop in: with a source a candidate taken in the window gives the NFO its details") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const Ground ground{"twa-wrzut-zrodlo"};

    put(ground.down, "heat.1995.1080p.mkv", "wideo");

    twa::ui::Panels one{settings, coded(), {talcite::Seam<Source>{std::make_shared<Answering>()}}};

    one.visit(one.left(), ground.down);
    one.visit(one.right(), ground.root);

    OUGHT(turned(loop, *one.left(), ground.down));
    OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));

    // The window opens while the source is still asked; its sure answer ticks the row by itself.
    OUGHT(awaited(loop, [&one] {
        const talcite::Snapshot now = one.render({{0, 0}, {100, 30}});

        return anywhere(now, "Drop in 1 >") && !anywhere(now, "computing");
    }));

    // Enter offers the source's candidate first, and Enter on it decides.
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "Gorączka"));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one] {
        const auto* window = dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current());

        return window != nullptr && approved(window->plan().placements.front()) &&
               !anywhere(one.render({{0, 0}, {100, 30}}), "computing");
    }));

    OUGHT(pressed(one, U'd'));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "Dropped in 1 of 1 item."); }));
    SAME(inside(ground.root / "Heat (1995)" / "Heat (1995).mkv"), std::string{"wideo"});
    OUGHT(inside(ground.root / "Heat (1995)" / "Heat (1995).nfo").find("Ze szczegółów.") != std::string::npos);

    one.modals()->close();
    settled(loop);
}

// Cancel while the descriptions of the run are asked for carries nothing out: the result window
// says where it stopped, the film's row that it was not carried out, and counts it as the rest;
// nothing came, so nothing can be undone.
TRIAL("Drop in: Cancel before the run leaves the item outside, not carried out, as the rest") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const Ground ground{"twa-wrzut-przerwij"};

    put(ground.down, "heat.1995.1080p.mkv", "wideo");

    const auto source = std::make_shared<Answering>();

    source->holding.store(true);

    twa::ui::Panels one{settings, coded(), {talcite::Seam<Source>{source}}};

    const Freed<Answering> freed{source};

    one.visit(one.left(), ground.down);
    one.visit(one.right(), ground.root);

    OUGHT(turned(loop, *one.left(), ground.down));
    OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(awaited(loop, [&one] {
        const talcite::Snapshot now = one.render({{0, 0}, {100, 30}});

        return anywhere(now, "Drop in 1 >") && !anywhere(now, "computing");
    }));
    OUGHT(pressed(one, U'd'));
    OUGHT(awaited(loop, [&source] { return source->parked() == 1; }));

    OUGHT(pressed(one, U'x', talcite::ui::Mods{.ctrl = true}));
    OUGHT(pressed(one, U'c'));

    source->released();

    OUGHT(showing<twa::ui::OutcomeDialog>(loop, one));

    const talcite::Snapshot result = one.render({{0, 0}, {100, 30}});

    OUGHT(anywhere(result, "Stopped after 0 of 1 item."));
    OUGHT(anywhere(result, "Outside the library: 1 (not carried out 1)."));
    bool told = false;

    for (int y = 0; y < 30; ++y)
        if (const std::string line = read(result, y); line.find("heat.1995.1080p.mkv") != std::string::npos && line.find("not carried out") != std::string::npos)
            told = true;

    OUGHT(told);
    OUGHT(anywhere(result, " · stopped"));
    OUGHT(button(*one.modals()->current(), "Decide on the rest (1)") != nullptr);
    OUGHT(!button(*one.modals()->current(), "Undo ticked")->enabled());
    OUGHT(!stdfs::exists(ground.root / "Heat (1995)"));

    one.modals()->close();
    settled(loop);
}

// Details the source does not give leave the NFO made from the search results: the film comes, and
// the result window tells the gap in its summary.
TRIAL("Drop in: an NFO without the source's details is told as a gap") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const Ground ground{"twa-wrzut-luka"};

    put(ground.down, "heat.1995.1080p.mkv", "wideo");

    const auto source = std::make_shared<Answering>();

    source->silent.store(true);

    twa::ui::Panels one{settings, coded(), {talcite::Seam<Source>{source}}};

    one.visit(one.left(), ground.down);
    one.visit(one.right(), ground.root);

    OUGHT(turned(loop, *one.left(), ground.down));
    OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(awaited(loop, [&one] {
        const talcite::Snapshot now = one.render({{0, 0}, {100, 30}});

        return anywhere(now, "Drop in 1 >") && !anywhere(now, "computing");
    }));
    OUGHT(pressed(one, U'd'));
    OUGHT(showing<twa::ui::OutcomeDialog>(loop, one));

    const talcite::Snapshot result = one.render({{0, 0}, {100, 30}});

    OUGHT(anywhere(result, "Dropped in 1 of 1 item."));
    OUGHT(anywhere(result, "NFO without source details: 1"));
    OUGHT(there(ground.root / "Heat (1995)" / "Heat (1995).mkv"));

    one.modals()->close();
    settled(loop);
}

// A drop in with a source whose answer is sure: once the answer is in and the row computed, the
// window ticks the item by itself, as Space would, so Drop in puts the film in its place with no
// word from the person. Unticked by the person, it stays unticked.
TRIAL("Drop in: what the sources recognize with high confidence comes ticked, and stays as the person leaves it") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    for (const bool untick : {true, false}) {
        const Ground ground{untick ? "twa-wrzut-pewne-odznaczone" : "twa-wrzut-pewne"};

        put(ground.down, "heat.1995.1080p.mkv", "wideo");

        twa::ui::Panels one{settings, coded(), {talcite::Seam<Source>{std::make_shared<Answering>()}}};

        one.visit(one.left(), ground.down);
        one.visit(one.right(), ground.root);

        OUGHT(turned(loop, *one.left(), ground.down));
        OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

        (void)one.render({{0, 0}, {100, 30}});

        OUGHT(pressed(one, talcite::ui::Code::down));
        OUGHT(pressed(one, talcite::ui::Code::f5));
        OUGHT(pressed(one, talcite::ui::Code::enter));
        OUGHT(showing<twa::ui::ReviewDialog>(loop, one));

        OUGHT(awaited(loop, [&one] {
            const talcite::Snapshot now = one.render({{0, 0}, {100, 30}});

            return anywhere(now, "Drop in 1 >") && !anywhere(now, "computing");
        }));
        OUGHT(!listed(one.render({{0, 0}, {100, 30}}), "[x]", "heat.1995.1080p.mkv").empty());

        if (untick) {
            OUGHT(pressed(one, U' '));

            settled(loop, 40);

            OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "Drop in 0 · 1 waiting >"));

            one.modals()->close();
            settled(loop);

            OUGHT(!there(ground.root / "Heat (1995)"));

            continue;
        }

        OUGHT(pressed(one, U'd'));
        OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "Dropped in 1 of 1 item."); }));
        SAME(inside(ground.root / "Heat (1995)" / "Heat (1995).mkv"), std::string{"wideo"});

        one.modals()->close();
        settled(loop);
    }
}

// What waits for approval in a drop keeps the place the layout gives what it is, so that its rows
// show what approving does; only an item brought in as it is (`Change::brought`) goes, under its
// own name, into the folder pointed at, and back to its place once it is no longer brought.
TRIAL("Drop in: what waits for approval keeps its place from the layout, only a bring-in lays it down as it is") {
    const Ground ground{"twa-wrzut-miejsce"};

    const stdfs::path video = put(ground.down, "Heat.1995.1080p.mkv");

    const Plan plan = dropped(ground.on, {video}, ground.root, false, coded()).get();
    const Placement& one = plan.placements.front();

    SAME(one.standing, Standing::doubtful);
    OUGHT(!one.as_is);
    SAME(one.to, pathed("Heat (1995)"));
    OUGHT(has(one.steps, Brought{video, pathed("Heat (1995)/Heat (1995).mkv"), false}));

    Change bringing;
    bringing.candidates = one.candidates;
    bringing.chosen = one.chosen;
    bringing.brought = true;

    const Plan brought = drawn(plan, {bringing}, Search{}, twa::codecs::json()).get();

    OUGHT(brought.placements.front().as_is);
    OUGHT(has(brought.placements.front().steps, Brought{video, pathed("Heat.1995.1080p.mkv"), false}));

    Change back = bringing;
    back.brought = false;

    const Plan again = drawn(brought, {back}, Search{}, twa::codecs::json()).get();

    OUGHT(!again.placements.front().as_is);
    SAME(again.placements.front().to, pathed("Heat (1995)"));
}

// Two dropped and approved films whose targets differ only in case are two copies of one film: the
// second by name faces the first as another version at its place, spelled as the first spells it;
// waiting for approval, they do not block each other. Approved, a folder with a Jellyfin id marker
// comes under the layout name with the marker, and a loose film carries its marker in the file
// name.
TRIAL("Drop in: targets differing only in case are one place, and id markers stay") {
    const Ground ground{"twa-wrzut-unicode"};

    const stdfs::path upper = put(ground.down, "Heat (1995).mkv");
    const stdfs::path lower = put(ground.down, "inne/heat (1995).mkv");

    const Plan waiting = dropped(ground.on, {upper, lower}, ground.root, false, coded()).get();

    OUGHT(waiting.clashes.empty());

    const Plan both = approving(dropped(ground.quiet(), {upper, lower}, ground.root, false, coded()).get());

    OUGHT(both.clashes.empty());
    OUGHT(!from(both, upper).rival.has_value());
    SAME(from(both, lower).rival, std::optional<stdfs::path>{pathed("Heat (1995)/Heat (1995).mkv")});
    OUGHT(from(both, lower).standing == Standing::doubtful);

    const stdfs::path folder = ground.down / "Alien (1979) [imdbid=tt0078748]";
    const stdfs::path video = put(folder, "Alien.1979.mkv");
    const stdfs::path loose = put(ground.down, "Rocky (1976) {tmdb-1366}.mkv");

    const Plan marked = approving(dropped(ground.quiet(), {folder, loose}, ground.root, false, coded()).get());

    SAME(from(marked, folder).to, pathed("Alien (1979) [imdbid=tt0078748]"));
    OUGHT(has(from(marked, folder).steps,
              Brought{video, pathed("Alien (1979) [imdbid=tt0078748]/Alien (1979).mkv"), false}));
    SAME(from(marked, loose).to, pathed("Rocky (1976)"));
    OUGHT(has(from(marked, loose).steps, Brought{loose, pathed("Rocky (1976)/Rocky (1976) {tmdb-1366}.mkv"), false}));
}

// F5 into a music library also opens a drop in, with the album unticked: decided with Keep the
// guess, it goes to its place in the layout with the tracks under names from the layout. The panel
// has no tag seam, so the album and tracks speak by their names.
TRIAL("Drop in: F5 into a music library puts the album in place with track names") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path root = nooked("twa-wrzut-muzyka-lib");
    const stdfs::path down = nooked("twa-wrzut-muzyka-dl");

    founded(Library{root, Layout::jellyfin, Realm::music, true}, twa::codecs::json()).get();

    put(down, "Album (1999)/1 - Song.flac", "dzwiek");

    twa::ui::Panels one{settings, coded()};

    one.visit(one.left(), down);
    one.visit(one.right(), root);

    OUGHT(turned(loop, *one.left(), down));
    OUGHT(awaited(loop, [&one, &root] { return one.right()->where() == root; }));

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "Drop in 0 · 1 waiting >"));

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));
    OUGHT(awaited(loop, [&one] {
        const talcite::Snapshot seen = one.render({{0, 0}, {100, 30}});

        return anywhere(seen, "· decided") && !anywhere(seen, "computing");
    }));

    OUGHT(pressed(one, U'd'));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "Dropped in 1 of 1 item."); }));
    SAME(inside(root / "Album (1999)" / "01 - Song.flac"), std::string{"dzwiek"});

    one.modals()->close();
    settled(loop);
}

// A folder of things: not one film, but films and a series sorted into folders at any depth. Each
// becomes its own item, recognized as if it had been pointed at, marked with the folder; the
// folders on the way and the rest stay behind. A folder that is one film stays one item, and a
// folder with nothing to recognize stays one item that can only come in as it is, neither of them
// marked.
TRIAL("Drop in: a folder of things gives each film and series inside as an item, without the folders on the way") {
    const Ground ground{"twa-wrzut-zbior"};

    const stdfs::path pack = ground.down / "Paczka";

    put(pack, "Filmy 2020/Akcja/Heat.1995.1080p/Heat.1995.1080p.mkv");
    put(pack, "Filmy 2020/Akcja/Heat.1995.1080p/Heat.1995.1080p.srt");
    put(pack, "Filmy 2020/Dramat/Rejs (1970)/Rejs (1970).avi");
    put(pack, "Stare/Lalka.1968.mkv");
    put(pack, "Stare/Lalka.1968.pl.srt");
    put(pack, "Stare/Vabank.1981.mkv");
    put(pack, "Seriale/Breaking Bad/Season 01/Breaking.Bad.S01E01.mkv");
    put(pack, "info.txt");

    const stdfs::path single = ground.down / "Alien (1979)";
    const stdfs::path notes = ground.down / "Notatki";

    put(single, "Alien.1979.mkv");
    put(notes, "Rok 2020/lista.txt");

    const Plan plan = dropped(ground.on, {pack, single, notes}, ground.root, false, coded()).get();

    SAME(plan.placements.size(), std::size_t{7});

    for (const char* one :
         {"Filmy 2020/Akcja/Heat.1995.1080p", "Filmy 2020/Dramat/Rejs (1970)", "Stare/Lalka.1968.mkv", "Stare/Vabank.1981.mkv", "Seriale/Breaking Bad"}) {
        const stdfs::path at = pack / pathed(one);
        const Placement& item = from(plan, at);

        SAME(item.container, pack);
        OUGHT(item.recognition.has_value());
    }

    SAME(from(plan, pack / "Filmy 2020/Akcja/Heat.1995.1080p").to, pathed("Heat (1995)"));
    SAME(from(plan, pack / "Stare/Lalka.1968.mkv").to, pathed("Lalka (1968)"));

    const std::vector<Step>& lalka = from(plan, pack / "Stare/Lalka.1968.mkv").steps;

    OUGHT(std::any_of(lalka.begin(), lalka.end(), [&pack](const Step& one) {
        const auto* in = std::get_if<Brought>(&one);

        return in != nullptr && in->origin == pack / "Stare/Lalka.1968.pl.srt";
    }));
    SAME(from(plan, pack / "Seriale/Breaking Bad").recognition->identity.kind, Kind::series);

    OUGHT(from(plan, single).container.empty());
    OUGHT(from(plan, single).recognition.has_value());
    OUGHT(from(plan, notes).container.empty());
    OUGHT(!from(plan, notes).recognition.has_value());

    for (const Placement& one : plan.placements) OUGHT(one.from != pack / "info.txt" && one.from != pack);

    // Computed anew, as the window has its items computed, an item keeps its folder.
    const Plan approved = approving(plan);

    SAME(from(approved, pack / "Stare/Vabank.1981.mkv").container, pack);
}

// What a folder of things is made of, told apart: a film on a disc image or on discs is one film,
// never looked into; a release folder with a year is the film's own folder, whatever its file is
// called; a folder on the way with one film gives the film by its own name; a series with seasons
// is one series, a film inside it included, while a folder of episodes of two shows gives each
// episode; extras folders stay behind, and the library itself, lying inside what was pointed at, is
// never searched.
TRIAL("Drop in: a folder of things tells films on discs, own folders, series and folders on the way apart") {
    const Ground ground{"twa-wrzut-zbior-rodzaje"};

    const stdfs::path pack = ground.down / "Paczka";

    put(pack, "Dyski/Heat (1995)/BDMV/STREAM/00000.m2ts");
    put(pack, "Dyski/Heat (1995)/BDMV/STREAM/00001.m2ts");
    put(pack, "Dyski/Ran (1985)/VIDEO_TS/VTS_01_1.VOB");
    put(pack, "Wydania/Alien.1979.1080p.BluRay.x264-GRUPA/grupa-alien-1080p.mkv");
    put(pack, "Wydania/Alien.1979.1080p.BluRay.x264-GRUPA/Sample/sample.mkv");
    put(pack, "Kino/Vabank.1981.mkv");
    put(pack, "Kino/Extras/Deleted Scenes.mkv");
    put(pack, "Seriale/Breaking Bad/Season 01/Breaking.Bad.S01E01.mkv");
    put(pack, "Seriale/Breaking Bad/El Camino.mkv");
    put(pack, "Mieszane/Dark.S01E01.mkv");
    put(pack, "Mieszane/Lost.S01E01.mkv");

    const Plan plan = dropped(ground.on, {pack}, ground.root, false, coded()).get();

    std::vector<stdfs::path> items;

    for (const Placement& one : plan.placements) {
        items.push_back(one.from);

        SAME(one.container, pack);
    }

    std::sort(items.begin(), items.end());

    SAME(items, (std::vector<stdfs::path>{pack / "Dyski/Heat (1995)", pack / "Dyski/Ran (1985)", pack / "Kino/Vabank.1981.mkv",
                                          pack / "Mieszane/Dark.S01E01.mkv", pack / "Mieszane/Lost.S01E01.mkv",
                                          pack / "Seriale/Breaking Bad", pack / "Wydania/Alien.1979.1080p.BluRay.x264-GRUPA"}));

    SAME(from(plan, pack / "Seriale/Breaking Bad").recognition->identity.kind, Kind::series);
    SAME(from(plan, pack / "Wydania/Alien.1979.1080p.BluRay.x264-GRUPA").recognition->identity.title, std::string{"Alien"});

    // A folder that holds the library: the library's own films are not brought in again.
    const Ground nested{"twa-wrzut-zbior-z-biblioteka"};
    const stdfs::path above = nested.root.parent_path() / "twa-wrzut-zbior-nad";

    std::error_code why;

    stdfs::remove_all(above, why);
    put(above, "Nowe/Heat.1995.mkv");

    const Library inner{above / "Filmy", Layout::jellyfin, Realm::film, true};

    founded(inner, twa::codecs::json()).get();
    put(inner.root, "Rejs (1970)/Rejs (1970).avi");

    const Plan holding = dropped(inner, {above}, nested.root, false, coded()).get();

    SAME(holding.placements.size(), std::size_t{1});
    SAME(holding.placements.front().from, above / "Nowe/Heat.1995.mkv");
}

// F6 out of a folder of things: each film goes to its place; a folder on the way that held films
// and was emptied goes, and so does the folder of things itself when nothing is left in it; a
// folder that held no films stays, empty or not, and so does anything else left behind. F5 leaves
// it all.
TRIAL("Drop in: F6 out of a folder of things removes the folders emptied of films, and only those") {
    const Ground ground{"twa-wrzut-zbior-f6"};

    const stdfs::path pack = ground.down / "Paczka";
    const stdfs::path other = ground.down / "Obwoluta" / "Druga";

    put(pack, "Filmy 2020/Akcja/Heat.1995.1080p/Heat.1995.1080p.mkv", "heat");
    put(pack, "Filmy 2020/Dramat/Rejs (1970)/Rejs (1970).avi", "rejs");
    put(pack, "Stare/Lalka.1968.mkv", "lalka");
    put(pack, "Stare/info.txt", "zostaje");
    put(pack, "Dokumenty/readme.txt", "zostaje");

    std::error_code why;

    stdfs::create_directories(pack / "Puste", why);

    put(other, "A/B/Vabank.1981.mkv", "vabank");
    put(other, "C/Ran.1985.mkv", "ran");

    const Plan plan = ticked(approving(dropped(ground.quiet(), {pack, other}, ground.root, true, coded()).get()));

    const std::optional<Entry> entry = carried(chronicle(ground.root), plan, {}, coded()).get();

    OUGHT(entry.has_value());
    OUGHT(entry->missed.empty());
    SAME(inside(ground.root / "Heat (1995)" / "Heat (1995).mkv"), std::string{"heat"});
    SAME(inside(ground.root / "Rejs (1970)" / "Rejs (1970).avi"), std::string{"rejs"});
    SAME(inside(ground.root / "Lalka (1968)" / "Lalka (1968).mkv"), std::string{"lalka"});
    SAME(inside(ground.root / "Vabank (1981)" / "Vabank (1981).mkv"), std::string{"vabank"});

    OUGHT(!there(pack / "Filmy 2020"));
    OUGHT(there(pack / "Stare" / "info.txt"));
    OUGHT(there(pack / "Dokumenty" / "readme.txt"));
    OUGHT(stdfs::is_directory(pack / "Puste"));
    OUGHT(!there(other));

    // The folder of things itself goes when emptied, but nothing above it: the folder it lay in
    // stays, empty.
    OUGHT(stdfs::is_directory(ground.down / "Obwoluta"));

    // F5 takes the copies and leaves every folder as it was.
    const Ground copied{"twa-wrzut-zbior-f5"};

    const stdfs::path kept = copied.down / "Paczka";

    put(kept, "Filmy/Akcja/Heat.1995.1080p/Heat.1995.1080p.mkv", "heat");
    put(kept, "Filmy/Stare/Lalka.1968.mkv", "lalka");

    const Plan copy = ticked(approving(dropped(copied.quiet(), {kept}, copied.root, false, coded()).get()));

    OUGHT(carried(chronicle(copied.root), copy, {}, coded()).get().has_value());
    SAME(inside(copied.root / "Heat (1995)" / "Heat (1995).mkv"), std::string{"heat"});
    SAME(inside(kept / "Filmy/Akcja/Heat.1995.1080p/Heat.1995.1080p.mkv"), std::string{"heat"});
    SAME(inside(kept / "Filmy/Stare/Lalka.1968.mkv"), std::string{"lalka"});
}

// In the window a folder of things is one line, folded: its tick (full, empty or half), its name,
// and how many items it holds and how many are ticked. The arrow right or Enter unfolds it, its
// items under it by their own names without the folders on the way, each a row as any other; Space
// on the folder ticks them all as Space would each, and again unticks them; the arrow left on an
// item folds the folder, the cursor going to its line. A click on the folder's tick ticks too, and
// a click on its name unfolds and folds it; a double click on the name does what its first click
// did, and no more. The window's title says where things are dropped.
TRIAL("Drop in: the window gathers a folder of things on one line, unfolds it and ticks all it holds") {
    talcite::Loop loop;

    const Ground ground{"twa-wrzut-zbior-okno"};

    const stdfs::path pack = ground.down / "Paczka";

    put(pack, "Filmy 2020/Akcja/Heat.1995.1080p/Heat.1995.1080p.mkv");
    put(pack, "Filmy 2020/Dramat/Rejs (1970)/Rejs (1970).avi");
    put(pack, "Stare/Lalka.1968.mkv");
    put(pack, "Stare/info.txt");

    const stdfs::path loose = put(ground.down, "Vabank.1981.mkv");

    const Plan plan = dropped(ground.on, {pack, loose}, ground.root, false, coded()).get();

    talcite::ui::Root top;

    const auto modals = std::make_shared<talcite::ui::Modals>();

    top.children().add(modals);

    (void)top.render({{0, 0}, {100, 40}});

    modals->open(std::make_shared<twa::ui::ReviewDialog>(defaults(), plan));

    const auto seen = [&top] { return top.render({{0, 0}, {100, 40}}); };

    const talcite::Snapshot folded = seen();

    OUGHT(anywhere(folded, "Drop in 0 · 4 waiting >"));
    OUGHT(anywhere(folded, "Drop into: " + talcite::fs::to_string(ground.root.filename())));
    OUGHT(row(folded, "Paczka").find("[ ]") != std::string::npos);
    OUGHT(row(folded, "Paczka").find("3 items · ticked 0") != std::string::npos);
    OUGHT(!anywhere(folded, "Heat.1995.1080p"));
    OUGHT(!anywhere(folded, "Filmy 2020"));
    OUGHT(anywhere(folded, "Vabank.1981.mkv"));
    OUGHT(anywhere(folded, "From: " + talcite::fs::to_string(pack)));
    OUGHT(anywhere(folded, "Ticked 0 of 3"));

    OUGHT(pressed(top, talcite::ui::Code::right));

    const talcite::Snapshot unfolded = seen();

    OUGHT(row(unfolded, "Heat.1995.1080p").find("  Heat.1995.1080p") != std::string::npos);
    OUGHT(anywhere(unfolded, "Rejs (1970)"));
    OUGHT(anywhere(unfolded, "Lalka.1968.mkv"));
    OUGHT(!anywhere(unfolded, "Filmy 2020"));
    OUGHT(!anywhere(unfolded, "Akcja"));
    OUGHT(line_of(unfolded, "Paczka") < line_of(unfolded, "Heat.1995.1080p"));

    OUGHT(pressed(top, U' '));
    OUGHT(awaited(loop, [&seen] {
        const talcite::Snapshot now = seen();

        return anywhere(now, "Drop in 3 · 1 waiting >") && !anywhere(now, "computing");
    }));
    OUGHT(row(seen(), "Paczka").find("[x]") != std::string::npos);
    OUGHT(row(seen(), "Vabank.1981.mkv").find("[ ]") != std::string::npos);

    // An item of it unticked leaves the folder half ticked.
    OUGHT(pressed(top, talcite::ui::Code::down));
    OUGHT(pressed(top, U' '));
    OUGHT(awaited(loop, [&seen] { return row(seen(), "Paczka").find("[-]") != std::string::npos && !anywhere(seen(), "computing"); }));

    // Space on the folder ticks what is left; again, it unticks all.
    OUGHT(pressed(top, talcite::ui::Code::up));
    OUGHT(pressed(top, U' '));
    OUGHT(awaited(loop, [&seen] { return anywhere(seen(), "Drop in 3 · 1 waiting >") && !anywhere(seen(), "computing"); }));
    OUGHT(pressed(top, U' '));
    OUGHT(awaited(loop, [&seen] { return anywhere(seen(), "Drop in 0 · 4 waiting >") && !anywhere(seen(), "computing"); }));

    // The arrow left on an item folds the folder, and Enter unfolds it again.
    OUGHT(pressed(top, talcite::ui::Code::down));
    OUGHT(pressed(top, talcite::ui::Code::left));
    OUGHT(!anywhere(seen(), "Heat.1995.1080p"));
    OUGHT(anywhere(seen(), "Ticked 0 of 3"));
    OUGHT(pressed(top, talcite::ui::Code::enter));
    OUGHT(anywhere(seen(), "Heat.1995.1080p"));
    OUGHT(pressed(top, talcite::ui::Code::enter));
    OUGHT(!anywhere(seen(), "Heat.1995.1080p"));

    // A click on the folder's tick ticks all it holds.
    const talcite::Snapshot now = seen();
    const int y = line_of(now, "Paczka");

    int x = 0;

    while (x < now.size().wide && now.at({x, y}).letter != U'[') ++x;

    clicked(top, {x + 1, y});

    OUGHT(awaited(loop, [&seen] { return anywhere(seen(), "Drop in 3 · 1 waiting >") && !anywhere(seen(), "computing"); }));

    // A click on the folder's name unfolds it and leaves the ticks; another, later, folds it.
    const int name = column_of(now, y, U"Paczka");
    const auto after = [](int seconds) { return std::chrono::steady_clock::now() + std::chrono::seconds{seconds}; };

    OUGHT(name > 0);

    clicked(top, {name, y}, after(5));

    OUGHT(anywhere(seen(), "Heat.1995.1080p"));
    OUGHT(anywhere(seen(), "Drop in 3 · 1 waiting >"));
    OUGHT(anywhere(seen(), "From: " + talcite::fs::to_string(pack)));

    clicked(top, {name, y}, after(10));

    OUGHT(!anywhere(seen(), "Heat.1995.1080p"));
    OUGHT(anywhere(seen(), "Drop in 3 · 1 waiting >"));

    // A double click unfolds it once and opens nothing: the arrow left folds it again.
    clicked(top, {name, y}, after(15));
    clicked(top, {name, y}, after(15));

    OUGHT(anywhere(seen(), "Heat.1995.1080p"));
    OUGHT(pressed(top, talcite::ui::Code::left));
    OUGHT(!anywhere(seen(), "Heat.1995.1080p"));
    OUGHT(anywhere(seen(), "From: " + talcite::fs::to_string(pack)));

    modals->close();
    settled(loop);
}

// A folder of things unfolded or folded with the arrows or a click keeps the list where it stands
// on the screen: the folder's line stays on its row and the cursor on it, also when the list is
// scrolled down. Ctrl with an arrow does it to the whole section, the cursor staying on the folder.
TRIAL("Drop in: a folder of things unfolds and folds where it stands on the screen") {
    const Ground ground{"twa-wrzut-zbior-miejsce"};

    const stdfs::path pack = ground.down / "Paczka";

    put(pack, "Akcja/Heat.1995.1080p/Heat.1995.1080p.mkv");
    put(pack, "Stare/Lalka.1968.mkv");

    std::vector<stdfs::path> these{pack};

    for (int at = 1; at <= 30; ++at) {
        these.push_back(put(ground.down, std::format("Film {:02} ({}).mkv", at, 1950 + at)));
        these.push_back(put(ground.down, std::format("Zfilm {:02} ({}).mkv", at, 1950 + at)));
    }

    const Plan plan = dropped(ground.on, these, ground.root, false, coded()).get();

    talcite::Loop loop;
    talcite::ui::Root top;

    const auto modals = std::make_shared<talcite::ui::Modals>();

    top.children().add(modals);

    (void)top.render({{0, 0}, {100, 40}});

    modals->open(std::make_shared<twa::ui::ReviewDialog>(defaults(), plan));

    const auto seen = [&top] { return top.render({{0, 0}, {100, 40}}); };
    const std::string from = "From: " + talcite::fs::to_string(pack);

    // The cursor goes down to the folder, past the bottom of the list, and further, then back to
    // it: the list is scrolled and the folder's line stands inside it.
    for (int step = 0; step < 100 && !anywhere(seen(), from); ++step) OUGHT(pressed(top, talcite::ui::Code::down));

    OUGHT(anywhere(seen(), from));
    OUGHT(!anywhere(seen(), "Film 01 (1951)"));

    for (int step = 0; step < 8; ++step) OUGHT(pressed(top, talcite::ui::Code::down));
    for (int step = 0; step < 8; ++step) OUGHT(pressed(top, talcite::ui::Code::up));

    OUGHT(anywhere(seen(), from));

    const int y = line_of(seen(), "Paczka");
    const std::string top_line = read(seen(), 4);

    OUGHT(y > 4);
    OUGHT(!anywhere(seen(), "Heat.1995.1080p"));

    const auto stood = [&] {
        const talcite::Snapshot now = seen();

        return line_of(now, "Paczka") == y && read(now, 4) == top_line && anywhere(now, from);
    };

    OUGHT(pressed(top, talcite::ui::Code::right));
    OUGHT(anywhere(seen(), "Heat.1995.1080p"));
    OUGHT(stood());

    OUGHT(pressed(top, talcite::ui::Code::left));
    OUGHT(!anywhere(seen(), "Heat.1995.1080p"));
    OUGHT(stood());

    const int name = column_of(seen(), y, U"Paczka");

    OUGHT(name > 0);

    clicked(top, {name, y});
    OUGHT(anywhere(seen(), "Heat.1995.1080p"));
    OUGHT(stood());

    clicked(top, {name, y}, std::chrono::steady_clock::now() + std::chrono::seconds{5});
    OUGHT(!anywhere(seen(), "Heat.1995.1080p"));
    OUGHT(stood());

    // Ctrl with an arrow unfolds the whole section, the folder with it, and folds it back; the
    // files unfolded above push the folder down, and the cursor stays on it all the time.
    OUGHT(pressed(top, talcite::ui::Code::right, talcite::ui::Mods{.ctrl = true}));
    OUGHT(anywhere(seen(), from));
    OUGHT(pressed(top, talcite::ui::Code::down));
    OUGHT(row(seen(), "Heat.1995.1080p").find("  Heat.1995.1080p") != std::string::npos);
    OUGHT(pressed(top, talcite::ui::Code::up));
    OUGHT(anywhere(seen(), from));

    OUGHT(pressed(top, talcite::ui::Code::left, talcite::ui::Mods{.ctrl = true}));
    OUGHT(!anywhere(seen(), "Heat.1995.1080p"));
    OUGHT(anywhere(seen(), from));

    modals->close();
    settled(loop);
}

// Music the same way: an artist's folder, and a collection sorted into folders, give each album
// inside as its own item, marked with the folder, and each loose track as an item that comes in as
// it is; other files stay behind.
TRIAL("Drop in: a folder of albums gives each album inside as an item") {
    const stdfs::path root = nooked("twa-wrzut-zbior-muzyka-lib");
    const stdfs::path down = nooked("twa-wrzut-zbior-muzyka-dl");

    const Library on{root, Layout::jellyfin, Realm::music, true};

    founded(on, twa::codecs::json()).get();

    const stdfs::path artist = down / "Artysta";
    const stdfs::path shelf = down / "Kolekcja";

    put(artist, "Album (1999)/1 - Song.flac");
    put(artist, "Inny (2001)/1 - Utwor.flac");
    put(artist, "Single.flac");
    put(artist, "notatki.txt");
    put(shelf, "Rock/Ktos/Trzeci (2005)/1 - Raz.flac");

    const Plan plan = dropped(on, {artist, shelf}, root, false, coded()).get();

    SAME(plan.placements.size(), std::size_t{4});
    SAME(from(plan, artist / "Single.flac").container, artist);
    OUGHT(!from(plan, artist / "Single.flac").recognition.has_value());
    SAME(from(plan, artist / "Album (1999)").container, artist);
    SAME(from(plan, artist / "Inny (2001)").container, artist);
    SAME(from(plan, shelf / "Rock/Ktos/Trzeci (2005)").container, shelf);
    OUGHT(from(plan, artist / "Album (1999)").recognition.has_value());
}

namespace {

// Whether two drop plans say the same: every item's target, standing, steps, rival and presence,
// and every clash with its sources, in their order.
bool alike(const Plan& one, const Plan& two) {
    if (one.placements.size() != two.placements.size() || one.clashes.size() != two.clashes.size()) return false;

    for (std::size_t at = 0; at < one.placements.size(); ++at) {
        const Placement& left = one.placements[at];
        const Placement& right = two.placements[at];

        if (left.to != right.to || left.standing != right.standing || left.steps != right.steps || left.rival != right.rival ||
            left.present != right.present)
            return false;
    }

    for (std::size_t at = 0; at < one.clashes.size(); ++at)
        if (one.clashes[at].at != two.clashes[at].at || one.clashes[at].from != two.clashes[at].from) return false;

    return true;
}

// A film candidate from TMDB with a title and a year.
Candidate filmed(const std::string& title, int year, const std::string& id) {
    Candidate made;

    made.source = "tmdb";
    made.id = id;
    made.card.identity.kind = Kind::movie;
    made.card.identity.title = title;
    made.card.identity.years.from = year;

    return made;
}

}

// A choice about one dropped item asks the disk only about that item, and the plan is the one a
// settling of everything from the disk gives: onto a free place, onto a place another item aims
// at, onto a folder that stands, onto another version of a film, and through a chain of choices.
TRIAL("Drop in: a choice settles as the whole plan settled anew would") {
    const Ground ground{"twa-wrzut-wybor-czesciowy"};

    put(ground.root, "Heat (1995)/Heat (1995).mkv", "old bytes");
    put(ground.root, "Zodiac (2007)/notes.txt");

    const std::vector<stdfs::path> things{put(ground.down, "heat.1995.1080p.mkv", "new bytes"), put(ground.down, "zodiac.mkv"),
                                          put(ground.down, "alien.mkv"), put(ground.down, "notes.txt"),
                                          put(ground.down, "Up.2009/Up.2009.mkv").parent_path()};

    Plan made = dropped(ground.on, things, ground.root, false, coded()).get();

    const std::vector<Ranked> offered{Ranked{filmed("Heat", 1995, "949"), 0.9}, Ranked{filmed("Zodiac", 2007, "1949"), 0.9},
                                      Ranked{filmed("Alien", 1979, "348"), 0.9}, Ranked{filmed("Up", 2009, "14160"), 0.9}};

    for (Placement& one : made.placements) one.candidates = offered;

    const auto anew = [](Plan one) {
        for (Placement& each : one.placements) each.findings.reset();

        settle(one.library, one);

        return one;
    };

    for (std::size_t item = 0; item < made.placements.size(); ++item)
        for (std::size_t candidate = 0; candidate < offered.size(); ++candidate) {
            const Plan picked = chosen(made, item, candidate).get();

            OUGHT(alike(picked, anew(picked)));
        }

    Plan chain = made;

    for (std::size_t step = 0; step < 10; ++step) {
        chain = chosen(chain, (step * 3) % chain.placements.size(), (step * 7) % offered.size()).get();

        OUGHT(alike(chain, anew(chain)));
    }
}

// A series dropped in, with the candidate the person chose from the list, comes with its
// tvshow.nfo, and the ids in it approve the series afterwards, as the ids of a film's NFO approve
// the film: the lens shows it in order, not as a guess.
TRIAL("Drop in: a series approved with a source stays approved once it came") {
    const Ground ground{"twa-wrzut-serial-zatwierdzony"};

    put(ground.down, "Breaking Bad/Breaking.Bad.S01E01.720p.mkv", "pierwszy");
    put(ground.down, "Breaking Bad/Breaking.Bad.S01E02.720p.mkv", "drugi");

    Candidate show;

    show.source = "tmdb";
    show.id = "1396";
    show.card.identity.kind = Kind::series;
    show.card.identity.title = "Breaking Bad";
    show.card.identity.years.from = 2008;
    show.card.description.set(Trait::ids, std::map<std::string, std::string>{{"tmdb", "1396"}, {"imdb", "tt0903747"}});

    Plan plan = dropped(ground.on, {ground.down / "Breaking Bad"}, ground.root, false, coded()).get();

    SAME(plan.placements.size(), std::size_t{1});

    plan.placements.front().candidates = {Ranked{show, 1.0}};

    OUGHT(carried(chronicle(ground.root), ticked(chosen(plan, 0, 0).get()), {}, coded()).get().has_value());
    OUGHT(there(ground.root / "Breaking Bad (2008)" / "tvshow.nfo"));

    const Plan lens = reckoned(ground.on, coded(), Search{}, twa::codecs::json()).get();

    SAME(lens.placements.size(), std::size_t{1});
    OUGHT(approved(lens.placements.front()));
    SAME(verdict(lens.placements.front()), Verdict::tidy);
}

// The execution weighs the plan before it starts: a series dropped in by copying is one item, and
// the tally counts the bytes of all its episodes, so that the bar goes once from 0 to 100% for the
// whole series and ends full.
TRIAL("Drop in: the execution counts a series by the bytes of all its episodes") {
    const Ground ground{"twa-wrzut-serial-bajty"};

    put(ground.down, "Breaking Bad/Breaking.Bad.S01E01.720p.mkv", "pierwszy");
    put(ground.down, "Breaking Bad/Breaking.Bad.S01E02.720p.mkv", "drugi");

    const Plan plan = ticked(approving(dropped(ground.quiet(), {ground.down / "Breaking Bad"}, ground.root, false, coded()).get()));

    SAME(plan.placements.size(), std::size_t{1});

    const auto tally = std::make_shared<Tally>();

    OUGHT(carried(chronicle(ground.root), plan, tally, coded()).get().has_value());

    SAME(tally->whole.load(), std::size_t{1});
    SAME(tally->share(), 1.0);
    SAME(tally->borne(), (std::optional<std::pair<std::uint64_t, std::uint64_t>>{std::pair<std::uint64_t, std::uint64_t>{13, 13}}));
}

namespace {

// An XML writer that holds the NFO of one film, named by `title`, until it is let go: a drop-in
// writes the NFO of each film as it puts the film in its place, so the drop-in stands still before
// that film, with the films before it already in place, as long as a trial needs it to. Everything
// else it reads and writes at once. It lets go when it goes, so a trial that fails leaves no worker
// waiting.
class Writing : public talcite::Codec<talcite::xml::Document> {
public:
    // Holds the NFO of the film named `title`.
    explicit Writing(std::string title) : title_(std::move(title)) {}

    // Lets go of what waits.
    ~Writing() override { let_go(); }

    Writing(const Writing&) = delete;
    Writing& operator=(const Writing&) = delete;
    Writing(Writing&&) = delete;
    Writing& operator=(Writing&&) = delete;

    // The writer's name.
    [[nodiscard]] std::string_view name() const override { return "held writing"; }

    // Reads the document as the real reader does.
    [[nodiscard]] std::string decode(const talcite::Bytes& given, talcite::xml::Document& into) override { return real_->decode(given, into); }

    // Writes the document; the one of the held film waits first until `let_go`.
    [[nodiscard]] std::string encode(const talcite::xml::Document& given, talcite::Bytes& into) override {
        std::string told = real_->encode(given, into);

        if (talcite::text(into).find(title_) != std::string::npos) {
            std::unique_lock<std::mutex> lock{guard_};

            reached_ = true;

            freed_.wait(lock, [this] { return free_; });
        }

        return told;
    }

    // Whether the held film's NFO has been asked for.
    [[nodiscard]] bool reached() {
        const std::lock_guard<std::mutex> lock{guard_};

        return reached_;
    }

    // Lets the held document be written, and those that come later at once.
    void let_go() {
        {
            const std::lock_guard<std::mutex> lock{guard_};

            free_ = true;
        }

        freed_.notify_all();
    }

private:
    std::string title_;
    std::shared_ptr<talcite::Codec<talcite::xml::Document>> real_ = talcite::adapters::pugixml::codec();
    std::mutex guard_;
    std::condition_variable freed_;
    bool reached_ = false;
    bool free_ = false;
};

}

// A film the drop-in has put in its place shows its title and year at once, while the drop-in
// still carries the next one: the panel on the library takes them from the plan, before the scan
// the end of the drop-in brings. The writer holds the NFO of the second film, so the first stands
// in its place while the second waits, however fast the disk is.
TRIAL("Drop in: a film in its place shows its title and year while the next one still comes") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const Ground ground{"twa-wrzut-w-toku"};

    (void)put(ground.down, "Heat (1995).mkv", "wideo");
    (void)put(ground.down, "Zodiac (2007).mkv", "wideo");

    const auto writer = std::make_shared<Writing>("Zodiac");

    twa::ui::Panels one{settings, twa::codecs::Xml{writer}};

    const Freed<Writing> freed{writer};

    one.visit(one.left(), ground.down);
    one.visit(one.right(), ground.root);

    OUGHT(turned(loop, *one.left(), ground.down));
    OUGHT(awaited(loop, [&one, &ground] { return one.right()->where() == ground.root; }));

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(pressed(one, talcite::ui::Code::insert));
    OUGHT(pressed(one, talcite::ui::Code::insert));
    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(showing<twa::ui::ReviewDialog>(loop, one));

    // Space approves each film as its name says.
    OUGHT(pressed(one, U' '));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "Drop in 1 · 1 waiting >"); }));
    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(pressed(one, U' '));
    OUGHT(awaited(loop, [&one] {
        const talcite::Snapshot seen = one.render({{0, 0}, {100, 30}});

        return anywhere(seen, "Drop in 2 >") && !anywhere(seen, "computing");
    }));

    OUGHT(pressed(one, U'd'));
    OUGHT(awaited(loop, [&writer] { return writer->reached(); }));
    OUGHT(there(ground.root / "Heat (1995)" / "Heat (1995).mkv"));

    one.modals()->close();

    // The row of Heat in the library: its name, then its title and its year in their columns.
    const auto described = [&one] {
        const talcite::Snapshot seen = one.render({{0, 0}, {100, 30}});
        const int y = line_of(seen, "/Heat (1995)");

        if (y < 0) return false;

        const std::string row = read(seen, y);
        const std::size_t after = row.find("/Heat (1995)") + std::string_view{"/Heat (1995)"}.size();

        return row.find("Heat", after) != std::string::npos && row.find("1995", after) != std::string::npos;
    };

    // The listing of the library takes the folder in as it comes; the screen's schedule has not run
    // yet, so the row has the name alone, as the scan has not come.
    OUGHT(awaited(loop, [&one] { return line_of(one.render({{0, 0}, {100, 30}}), "/Heat (1995)") >= 0; }));
    settled(loop, 30);
    OUGHT(!described());

    // The schedule runs as the terminal runs it, before a frame: the next look at what has landed
    // gives the row its title and year, with nothing else coming meanwhile.
    std::this_thread::sleep_for(std::chrono::milliseconds{300});

    (void)one.elapse();

    OUGHT(described());

    writer->let_go();

    OUGHT(awaited(loop, [&ground] { return there(ground.root / "Zodiac (2007)" / "Zodiac (2007).mkv"); }));

    settled(loop, 30);
}
