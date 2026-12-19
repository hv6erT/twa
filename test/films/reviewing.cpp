#include <algorithm>
#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "tal/clipboard.hpp"
#include "tal/desktop.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/http.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/scene.hpp"
#include "tal/task.hpp"
#include "tal/text.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "gate.hpp"
#include "intake.hpp"
#include "folder.hpp"
#include "intakeform.hpp"
#include "itempane.hpp"
#include "journal.hpp"
#include "library.hpp"
#include "operations.hpp"
#include "options.hpp"
#include "pictures.hpp"
#include "queue.hpp"
#include "reviewreading.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "seeking.hpp"
#include "seeksections.hpp"
#include "spinner.hpp"

// The review of a library (Alt+U): the window of what comes in over the whole library, only what
// stands out of the rules in it, put right through the queue and taken back as one.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Path;
using tal::testing::Scene;
using twa::Bound;
using twa::Flaw;
using twa::Settling;
using twa::Standing;
using twa::trial::Desk;
using twa::trial::spinner_first;

// What is at `where` on the disk of `desk`, as text.
std::string text_at(Desk& desk, const std::string& where) { return tal::text::of(tal::wait(desk.loop, desk.memory->read(Path{where})).value()); }

// Whether `where` is on the disk of `desk`.
bool on_disk(Desk& desk, const std::string& where) {
    return tal::wait(desk.loop, desk.memory->look(Path{where})).has_value();
}

// The head of a picture in PNG `wide` pixels across: as much as tells its size.
std::string png_of(unsigned wide) {
    std::string made{"\x89PNG\r\n\x1a\n\0\0\0\x0dIHDR", 16};

    for (const unsigned value : {wide, 400U})
        for (int shift = 24; shift >= 0; shift -= 8) made += static_cast<char>((value >> shift) & 0xFFU);

    return made + std::string(8, '\0');
}

// The head of a picture in JPEG `wide` pixels across, its size told only after an EXIF block of
// `exif` bytes (at most 65533).
std::string jpeg_of(unsigned wide, std::size_t exif) {
    const auto two = [](std::size_t value) { return std::string{static_cast<char>((value >> 8) & 0xFFU), static_cast<char>(value & 0xFFU)}; };

    return "\xFF\xD8\xFF\xE1" + two(exif + 2) + std::string(exif, 'E') + "\xFF\xC0" + two(17) + "\x08" + two(400) + two(wide) + "\x03" + std::string(9, '\x01') + "\xFF\xD9";
}

// The description of a film `title` that TMDB numbers `id`.
std::string nfo_of(const std::string& title, const std::string& id) { return R"(<?xml version="1.0"?><movie><title>)" + title + R"(</title><uniqueid type="tmdb">)" + id + "</uniqueid></movie>"; }

// A film `name` in its own folder at `folder` of the library of films, numbered `id` at TMDB by its
// description (no number for none), with a poster `wide` pixels across (none for 0) and a
// background when `fanart`; the film of ffmpeg (Polish sound and subtitles) when `real`.
void write_film(Desk& desk, const std::string& folder, const std::string& name, const std::string& id, unsigned wide, bool fanart, bool real = false) {
    desk.make_folder(folder);
    desk.write_file(folder + "/" + name + ".mkv", real ? twa::trial::film_mkv() : "film " + name);
    desk.write_file(folder + "/movie.nfo", id.empty() ? R"(<?xml version="1.0"?><movie><title>)" + name + "</title></movie>" : nfo_of(name, id));

    if (wide > 0) desk.write_file(folder + "/poster.jpg", wide < 600 ? std::string{twa::pictures::tmdb} : png_of(wide));

    if (fanart) desk.write_file(folder + "/fanart.jpg", "fanart");
}

// A library of films: Heat (a film with Polish sound) with a poster too small (240 px), Upał a
// worse second copy of it (its poster of 800 px wide enough, no background); Solaris out of place in
// "Polskie" with junk of the same name as Alien's; Alien with junk and a program in its folder;
// Ronin without a background, its poster small but none wider at the source; Diuna in order (its
// description without numbers); Obsesja without a background nor numbers, the source sure of no
// film of its name; and Thumbs.db at the root. TMDB gives the posters of Heat (1000 px), the backgrounds
// of Heat and Ronin, and a poster of Ronin of 200 px.
void stock_library(Desk& desk) {
    desk.make_folder("/Filmy");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, twa::Library{}));
    write_film(desk, "/Filmy/Heat (1995)", "Heat (1995)", "949", 240, true, true);
    write_film(desk, "/Filmy/Upał (1995)", "Upał (1995)", "949", 800, false);
    desk.make_folder("/Filmy/Polskie");
    write_film(desk, "/Filmy/Polskie/Solaris 1972", "Solaris 1972", "593", 800, true);
    desk.write_file("/Filmy/Polskie/Solaris 1972/Torrent downloaded from.txt", "torrent");
    write_film(desk, "/Filmy/Alien (1979)", "Alien (1979)", "348", 800, true);
    desk.write_file("/Filmy/Alien (1979)/Torrent downloaded from.txt", "torrent");
    desk.write_file("/Filmy/Alien (1979)/setup.exe", "MZ program");
    write_film(desk, "/Filmy/Ronin (1998)", "Ronin (1998)", "8195", 240, false);
    write_film(desk, "/Filmy/Diuna (2021)", "Diuna (2021)", "", 800, true);
    write_film(desk, "/Filmy/Obsesja (1976)", "Obsesja (1976)", "", 800, false);
    desk.write_file("/Filmy/Thumbs.db", "thumbs");
    desk.secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";
    desk.web->script = {{"/movie/949/images", 200, R"({"posters": [{"file_path": "/p949.jpg", "iso_639_1": "pl"}], "backdrops": [{"file_path": "/b949.jpg", "iso_639_1": null}]})"},
                        {"/movie/8195/images", 200, R"({"posters": [{"file_path": "/p8195.jpg", "iso_639_1": "pl"}], "backdrops": [{"file_path": "/b8195.jpg", "iso_639_1": null}]})"},
                        {"/t/p/w780/p949.jpg", 200, png_of(1000)},
                        {"/t/p/w780/p8195.jpg", 200, png_of(200)},
                        {"/t/p/w1280/b949.jpg", 200, "the background of Heat"},
                        {"/t/p/w1280/b8195.jpg", 200, "the background of Ronin"},
                        {"query=Obsesja", 200, R"({"results": [{"id": 1, "title": "Obsession", "release_date": "1977-01-01"}]})"},
                        {"/movie/1?", 200, R"({"runtime": 98})"}};
}

// Goes through `gate`, then notes `number` in `passed`.
tal::Task<void> pass_through(twa::Gate& gate, std::vector<int>& passed, int number) {
    co_await gate.pass();
    passed.push_back(number);
}

// A screen over the disk of `desk`, home at `home`, its settings `settings`, shown on `scene`.
// The library at `root`, holding `holding`, written anew to report what `reports` says.
void stock_reports(Desk& desk, const std::string& root, twa::Holding holding, twa::Reports reports) {
    twa::Library made{holding};

    made.reports = reports;
    tal::wait(desk.loop, twa::rewrite_library(tal::Port<tal::fs::Files>{desk.memory}, Path{root}, made));
}

struct Shown {
    Shown(Desk& desk, Scene& scene, Path home = Path{"/Filmy"}, std::optional<std::string_view> settings = std::nullopt, bool counted = false)
        : document(scene.time()), desk_(desk), scene_(scene) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<twa::Screen>(counted ? tal::Port<tal::fs::Files>{desk.slow} : tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                               tal::Port<tal::Desktop>{desk.desktop}, std::move(home), std::nullopt, twa::trial::settings_of(desk, settings));
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        QUIETED(desk.loop);
        scene.wait(0ms);
        QUIETED(desk.loop);
    }

    // Alt+U, the review weighed whole: its window, or none.
    twa::IntakeForm* review() {
        scene_.press(*Key::from_string("Alt+U"));
        QUIETED(desk_.loop);
        scene_.wait(0ms);
        window = dynamic_cast<twa::IntakeForm*>(layers->top());

        if (window == nullptr) return nullptr;

        intake = window->intake();
        UNTIL(desk_.loop, !intake->recognizing());
        scene_.wait(0ms);

        return window;
    }

    // Settles the loop and the scene: the queue done.
    void settle() {
        QUIETED(desk_.loop);
        scene_.wait(0ms);
        QUIETED(desk_.loop);
    }

    // The place of the item named `name` of the review.
    [[nodiscard]] std::size_t at(const std::string& name) const {
        const auto found = std::find_if(intake->items().begin(), intake->items().end(), [&name](const twa::Intake::Item& one) { return one.name == name; });

        return static_cast<std::size_t>(found - intake->items().begin());
    }

    // The item of the review named `name`.
    [[nodiscard]] const twa::Intake::Item& item(const std::string& name) const { return intake->items().at(at(name)); }

    // Whether the item named `name` is out of the rules by `flaw`.
    [[nodiscard]] bool flawed(const std::string& name, Flaw flaw) const {
        const std::vector<Flaw>& all = item(name).flaws;

        return std::find(all.begin(), all.end(), flaw) != all.end();
    }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<twa::Screen> screen;
    twa::IntakeForm* window = nullptr;
    std::shared_ptr<twa::Intake> intake;

private:
    Desk& desk_;
    Scene& scene_;
};

}

// R. The top of the review's window counts what it does after the spinner: the folders gone through
// of those found so far while the disk is listed (the root, its list held); then, all along, every
// step says how far of how many (the item recognized, the item compared with what is there, the
// folder gone through), never more than there are.
TRIAL("Reviewing: the top of the window counts the folders gone through and the items compared") {
    Desk desk;
    Scene scene{{.screen = {150, 46}}};

    stock_library(desk);

    Shown shown{desk, scene, Path{"/Filmy"}, std::nullopt, true};

    desk.slow->hold();
    scene.press(*Key::from_string("Alt+U"));
    QUIETED(desk.loop);
    scene.wait(0ms);

    auto* window = dynamic_cast<twa::IntakeForm*>(shown.layers->top());

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    const twa::Intake& intake = *window->intake();

    UNTIL(desk.loop, window->busy().ends_with(" " + twa::said::intake::surveying_of("1", "1")));
    OUGHT(spinner_first(window->busy()));
    SAME(twa::review_step(intake, nullptr), (std::optional<twa::ReviewStep>{twa::ReviewStep{twa::ReviewPhase::surveying, 1, 1}}));

    bool counted = true;
    std::size_t steps = 0;

    const auto sampled = [&] {
        const std::optional<twa::ReviewStep> step = twa::review_step(intake, nullptr);

        if (!step) return;

        ++steps;
        counted = counted && step->total > 0 && step->done >= 1 && step->done <= step->total;
    };

    desk.slow->late = 5ms;
    desk.slow->release();
    UNTIL(desk.loop, (sampled(), !intake.recognizing()));

    OUGHT(counted);
    OUGHT(steps > 0);
}

// W8e. Alt+U reviews the whole library in the window of what comes in: every item found folder by
// folder, "Polskie" only a folder of others; the items in the rules (Diuna) last, in their place. Heat has a
// poster too small, which a wider one of TMDB replaces; Upał, a second copy of it (which the
// suggestions tell, W12b), lacks its background; Solaris lies out of place and moves to its folder at the root, "Polskie" going once
// empty; Alien keeps junk and a program, Thumbs.db is junk at the root: into the library's trash;
// Ronin and Upał lack their backgrounds, added. The chips say what is wrong, the head where it lies. Put right,
// it is one entry of the journal and a task of its own, "Tidying: Filmy", which says once it ends
// how many changes it made; the review stays among the finished, handed over to it, and a new
// review begins anew. Enter on the tidying in the list of tasks opens the history of the library,
// and Ctrl+Z takes it all back.
TRIAL("Reviewing: what stands out of the rules, put right and taken back") {
    Desk desk;
    Scene scene{{.screen = {150, 46}}};

    stock_library(desk);

    Shown shown{desk, scene};
    twa::IntakeForm* window = shown.review();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    const twa::Intake& intake = *shown.intake;

    OUGHT(intake.reviewing());
    SAME(*window->title, twa::said::review::title("Filmy"));
    OUGHT(shown.item("Polskie").container);
    SAME(intake.reviewed(), std::size_t{8});
    SAME(intake.deviating(), std::size_t{7});
    OUGHT(scene.where(twa::said::review::deviating("7", "8")).has_value());
    SAME(intake.bound(shown.at("Diuna (2021)")), Bound::fine);
    OUGHT(scene.where("▾ " + twa::said::review::fine() + " · 1").has_value() && scene.where("Diuna (2021)").has_value());
    OUGHT(shown.flawed("Heat (1995)", Flaw::narrow));
    SAME(shown.item("Heat (1995)").narrowest, 240);
    OUGHT(shown.flawed("Upał (1995)", Flaw::missing));
    OUGHT(!shown.item("Upał (1995)").clash);
    OUGHT(!shown.flawed("Ronin (1998)", Flaw::narrow));
    OUGHT(shown.flawed("Obsesja (1976)", Flaw::missing));
    OUGHT(shown.item("Obsesja (1976)").adds.empty() && !shown.item("Obsesja (1976)").unfurnished.empty());
    OUGHT(!shown.item("Obsesja (1976)").chosen);
    OUGHT(shown.flawed("Solaris 1972", Flaw::misplaced));
    OUGHT(shown.flawed("Alien (1979)", Flaw::junk));
    OUGHT(shown.flawed("Ronin (1998)", Flaw::missing));
    SAME(shown.item("Ronin (1998)").lacking, (std::vector<std::string>{"fanart.jpg"}));
    OUGHT(shown.flawed("Thumbs.db", Flaw::junk));
    OUGHT(scene.where("▾ " + twa::said::review::fix() + " · ").has_value());
    SAME(window->go().text(), twa::said::review::go("6"));
    SAME(window->summary(), twa::said::review::summary("6", "4", "3"));
    const auto asked = [&desk](const std::string& piece) {
        return std::count_if(desk.web->asked.begin(), desk.web->asked.end(), [&piece](const tal::net::Request& one) { return one.url.text().find(piece) != std::string::npos; });
    };

    SAME(asked("query=Diuna"), std::ptrdiff_t{0});
    SAME(asked("/movie/1/images"), std::ptrdiff_t{0});
    SAME(twa::bound_sign(*shown.intake, shown.at("Solaris 1972"), twa::spinner_frame(0)), std::string{"→"});
    SAME(twa::bound_sign(*shown.intake, shown.at("Alien (1979)"), twa::spinner_frame(0)), std::string{"!"});

    window->point(shown.at("Solaris 1972"));
    scene.wait(0ms);

    OUGHT(scene.where(twa::said::review::misplaced()).has_value());
    SAME(window->pane().head().whence(), std::string{"Polskie/Solaris 1972/"});
    SAME(window->pane().head().whither(), std::string{"Solaris (1972)/Solaris (1972).mkv"});

    window->point(shown.at("Alien (1979)"));
    scene.wait(0ms);

    OUGHT(scene.where(twa::said::review::junk()).has_value());
    SAME(window->pane().head().whither(), twa::said::review::unchanged());
    OUGHT(scene.where(twa::said::review::unchanged()).has_value());
    OUGHT(scene.where(twa::said::review::to_trash(twa::said::vetting::executable())).has_value());

    window->point(shown.at("Heat (1995)"));
    scene.wait(0ms);

    OUGHT(scene.where(twa::said::review::small_poster("240")).has_value());

    window->point(shown.at("Ronin (1998)"));
    scene.wait(0ms);

    OUGHT(scene.where(twa::said::review::lacks_fanart()).has_value());

    OUGHT(!shown.flawed("Upał (1995)", Flaw::narrow));

    window->point(shown.at("Thumbs.db"));
    scene.wait(0ms);

    OUGHT(scene.where("■ ! Thumbs.db").has_value());
    const std::vector<std::string> chips = window->pane().head().chips();

    OUGHT(std::find(chips.begin(), chips.end(), twa::said::vetting::system()) != chips.end());

    const std::size_t records = shown.screen->journal().records().size();

    scene.press(*Key::from_string("Ctrl+Enter"));
    shown.settle();

    OUGHT(shown.layers->top() == shown.screen.get());

    const auto& all = shown.screen->operations().all();
    const auto review = std::find_if(all.begin(), all.end(), [](const std::shared_ptr<twa::Operation>& one) { return one->kind() == twa::Operation::Kind::review; });
    const auto tidying = std::find_if(all.begin(), all.end(), [](const std::shared_ptr<twa::Operation>& one) { return one->tidying(); });

    OUGHT(review != all.end() && (*review)->handed_over() && (*review)->reading() == nullptr);
    OUGHT(tidying != all.end());

    if (review == all.end() || tidying == all.end()) return;

    const std::shared_ptr<twa::Operation> reviewed = *review;
    const std::shared_ptr<twa::Operation> tidied = *tidying;

    SAME(twa::described(*tidied), twa::said::operations::tidy("Filmy"));
    SAME(tidied->stage(), twa::Stage::done);
    SAME(twa::ended_said(*tidied), twa::said::operations::ended_tidy("Filmy"));
    SAME(twa::reasoned(*tidied, shown.screen->operations()), twa::said::operations::tidied(tidied->traces().size(), std::to_string(tidied->traces().size())));
    OUGHT(twa::reasoned(*reviewed, shown.screen->operations()).ends_with(twa::said::operations::review_handed()));
    OUGHT(on_disk(desk, "/Filmy/Solaris (1972)/Solaris (1972).mkv"));
    OUGHT(on_disk(desk, "/Filmy/Solaris (1972)/poster.jpg"));
    OUGHT(!on_disk(desk, "/Filmy/Polskie"));
    OUGHT(scene.where(twa::said::review::done("6")).has_value());
    OUGHT(!on_disk(desk, "/Filmy/Alien (1979)/setup.exe"));
    OUGHT(!on_disk(desk, "/Filmy/Alien (1979)/Torrent downloaded from.txt"));
    OUGHT(!on_disk(desk, "/Filmy/Thumbs.db"));
    SAME(text_at(desk, "/Filmy/Ronin (1998)/fanart.jpg"), std::string{"the background of Ronin"});
    SAME(text_at(desk, "/Filmy/Heat (1995)/poster.jpg"), png_of(1000));
    OUGHT(on_disk(desk, "/Filmy/Upał (1995)/Upał (1995).mkv"));
    SAME(text_at(desk, "/Filmy/Upał (1995)/fanart.jpg"), std::string{"the background of Heat"});
    SAME(shown.screen->journal().records().size(), records + 1);

    std::size_t trashed = 0;

    for (const tal::fs::Entry& one : tal::wait(desk.loop, desk.memory->list(twa::library_trash(Path{"/Filmy"}))))
        if (std::string{one.where.name()}.find("-was-") != std::string::npos) ++trashed;

    SAME(trashed, std::size_t{5});

    scene.press(Key{Code::f7});
    shown.settle();

    auto& tasks = dynamic_cast<twa::QueueView&>(*shown.screen->workspace().active()->view());

    tasks.table()->current = tasks.line_of(*tidied);
    tasks.focus_in();
    scene.press(Key{Code::enter});
    shown.settle();

    SAME(shown.screen->workspace().active()->card()->kind(), std::string{"history"});

    for (twa::Card* one : shown.screen->workspace().cards())
        if (one->kind() == "folder") shown.screen->workspace().pick(*one);

    shown.settle();
    scene.press(*Key::from_string("Alt+U"));
    shown.settle();

    const auto& now = shown.screen->operations().all();

    OUGHT(std::any_of(now.begin(), now.end(), [&reviewed](const std::shared_ptr<twa::Operation>& one) { return one->kind() == twa::Operation::Kind::review && one != reviewed && one->reading() != nullptr; }));

    scene.press(Key{Code::escape});
    shown.settle();
    scene.press(Key{U'z', tal::Mods{.ctrl = true}});
    shown.settle();

    OUGHT(on_disk(desk, "/Filmy/Polskie/Solaris 1972/Solaris 1972.mkv"));
    OUGHT(on_disk(desk, "/Filmy/Polskie/Solaris 1972/Torrent downloaded from.txt"));
    OUGHT(!on_disk(desk, "/Filmy/Solaris (1972)"));
    OUGHT(on_disk(desk, "/Filmy/Alien (1979)/setup.exe"));
    OUGHT(on_disk(desk, "/Filmy/Thumbs.db"));
    OUGHT(!on_disk(desk, "/Filmy/Ronin (1998)/fanart.jpg"));
    SAME(text_at(desk, "/Filmy/Heat (1995)/poster.jpg"), std::string{twa::pictures::tmdb});
}

// The second copy of a film is put right only when chosen: Space chooses it as the comparison
// proposes (the worse one thrown into the library's trash, whole); Z keeps it and throws the other
// one away. Space leaves an item out, and with nothing chosen nothing can be put right.
// A poster whose size stands far into it, after a large EXIF block, is measured all the same: the
// first glance at its head does not tell it, the longer read does. A poster whose size the sieve's
// glance tells (W1) is read once.
TRIAL("Reviewing: a poster whose size lies past a large EXIF block is measured") {
    Desk desk;
    Scene scene{{.screen = {150, 46}}};

    stock_library(desk);
    desk.write_file("/Filmy/Heat (1995)/poster.jpg", jpeg_of(240, 40000));
    desk.write_file("/Filmy/Upał (1995)/poster.jpg", jpeg_of(700, 100));

    Shown shown{desk, scene, Path{"/Filmy"}, std::nullopt, true};

    OUGHT(shown.review() != nullptr);

    if (shown.intake == nullptr) return;

    const auto heads_of = [&desk](const std::string& where) {
        return std::count_if(desk.slow->reads.begin(), desk.slow->reads.end(), [&where](const auto& one) { return one.first == where && one.second.much.has_value(); });
    };

    OUGHT(shown.flawed("Heat (1995)", Flaw::narrow));
    SAME(shown.item("Heat (1995)").narrowest, 240);
    OUGHT(!shown.flawed("Upał (1995)", Flaw::narrow));
    SAME(heads_of("/Filmy/Upał (1995)/poster.jpg"), std::ptrdiff_t{1});
    OUGHT(heads_of("/Filmy/Heat (1995)/poster.jpg") > 1);
}

// W12b. A second copy of a film is suggested to remove, its pane showing the factors of its
// quality, where the better copy lies and the chance it is kept: Space on the suggestion marks it, the
// count of the button and the foot say so, and putting right throws it whole into the library's
// trash with nothing else chosen; Ctrl+Z brings it back. In another review the letter of keeping
// marks it kept and the suggestion goes.
TRIAL("Reviewing: a second copy suggested to remove, thrown away and taken back") {
    Desk desk;
    Scene scene{{.screen = {150, 46}}};

    stock_library(desk);

    Shown shown{desk, scene};

    if (shown.review() == nullptr) {
        OUGHT(false);

        return;
    }

    UNTIL(desk.loop, !shown.window->suggestions()->counting());
    shown.settle();

    for (const std::string name : {"Heat (1995)", "Upał (1995)", "Solaris 1972", "Alien (1979)", "Ronin (1998)", "Thumbs.db"}) {
        shown.intake->toggle(shown.at(name));

        OUGHT(!shown.item(name).chosen);
    }

    SAME(shown.intake->chosen(), std::size_t{0});
    OUGHT(!shown.window->go().enabled());

    const auto row_of = [&shown](const std::string& key) -> std::optional<std::size_t> {
        for (std::size_t at = 0; at < shown.window->lines().size(); ++at) {
            const twa::IntakeForm::Line& line = shown.window->lines()[at];

            if (line.kind == twa::IntakeForm::Line::Kind::suggestion && shown.window->suggestions()->all()[line.at].key == key) return at;
        }

        return std::nullopt;
    };
    const std::optional<std::size_t> row = row_of("remove:Upał (1995)");

    OUGHT(row.has_value());

    if (!row) return;

    shown.window->list().focus();
    shown.window->list().current = *row;
    shown.settle();

    const twa::Suggestion* suggestion = shown.window->suggestion();

    OUGHT(suggestion != nullptr && suggestion->assessed && suggestion->assessed->copy && suggestion->assessed->copy_of == "Heat (1995)");
    OUGHT(scene.where("□ ✕ Upał (1995) · " + twa::said::review::reason_copy()).has_value());

    const std::vector<std::string>& detail = shown.window->detail();
    const auto begins = [&detail](const std::string& start) { return std::any_of(detail.begin(), detail.end(), [&start](const std::string& line) { return line.starts_with(start); }); };

    SAME(shown.window->heading(), std::string{"Upał (1995)"});

    for (const std::string& factor : {twa::said::review::factor_picture(), twa::said::review::factor_bits(), twa::said::review::factor_origin(), twa::said::review::factor_sound(),
                                      twa::said::review::factor_whole(), twa::said::review::factor_range()})
        OUGHT(begins(factor));

    const std::string better = twa::said::review::copy_better("Heat (1995)/", "");

    OUGHT(begins(better.substr(0, better.find("Heat (1995)/") + std::string{"Heat (1995)/"}.size())));
    OUGHT(begins(twa::said::review::keep_chance("").substr(0, 10)));

    scene.press(*Key::from_string("Space"));
    shown.settle();

    OUGHT(shown.item("Upał (1995)").removed);
    OUGHT(scene.where("■ ✕ Upał (1995) · " + twa::said::review::reason_copy()).has_value());
    SAME(shown.window->go().text(), twa::said::review::go("1"));
    OUGHT(shown.window->go().enabled());
    OUGHT(shown.window->summary().find(twa::said::review::removing("1", tal::text::size(suggestion->assessed->bytes))) != std::string::npos);

    scene.press(*Key::from_string("Ctrl+Enter"));
    shown.settle();

    OUGHT(!on_disk(desk, "/Filmy/Upał (1995)"));
    OUGHT(on_disk(desk, "/Filmy/Heat (1995)/Heat (1995).mkv"));
    OUGHT(on_disk(desk, "/Filmy/Polskie/Solaris 1972/Solaris 1972.mkv"));
    OUGHT(on_disk(desk, "/Filmy/Thumbs.db"));

    scene.press(Key{U'z', tal::Mods{.ctrl = true}});
    shown.settle();

    OUGHT(on_disk(desk, "/Filmy/Upał (1995)/Upał (1995).mkv"));

    if (shown.review() == nullptr) {
        OUGHT(false);

        return;
    }

    UNTIL(desk.loop, !shown.window->suggestions()->counting());
    shown.settle();

    const std::optional<std::size_t> again = row_of("remove:Upał (1995)");

    OUGHT(again.has_value());

    if (!again) return;

    shown.window->list().focus();
    shown.window->list().current = *again;
    shown.settle();
    scene.press(Key{static_cast<char32_t>(twa::said::review::letters().at(1))});
    shown.settle();

    OUGHT(!row_of("remove:Upał (1995)").has_value());
    SAME(shown.window->suggestions()->marks().size(), std::size_t{1});
    SAME(shown.window->suggestions()->marks().front().mark, twa::Mark::keep);
}

// A click on the box of an item turns it out and in, as Space does; on the box of a copy suggested
// to remove, it marks the copy to go.
TRIAL("Reviewing: a click on the box turns an item out and in") {
    Desk desk;
    Scene scene{{.screen = {150, 46}}};

    stock_library(desk);

    Shown shown{desk, scene};

    if (shown.review() == nullptr) {
        OUGHT(false);

        return;
    }

    UNTIL(desk.loop, !shown.window->suggestions()->counting());
    shown.settle();

    const std::optional<tal::Spot> ronin = scene.where("Ronin (1998)");

    OUGHT(ronin.has_value() && shown.item("Ronin (1998)").chosen);

    if (!ronin) return;

    scene.click(tal::Spot{ronin->x - 4, ronin->y});
    shown.settle();

    OUGHT(!shown.item("Ronin (1998)").chosen);

    scene.wait(1s);
    scene.click(tal::Spot{ronin->x - 4, ronin->y});
    shown.settle();

    OUGHT(shown.item("Ronin (1998)").chosen);

    const std::optional<tal::Spot> copy = scene.where("✕ Upał (1995)");

    OUGHT(copy.has_value() && !shown.item("Upał (1995)").removed);

    if (!copy) return;

    scene.wait(1s);
    scene.click(tal::Spot{copy->x - 2, copy->y});
    shown.settle();

    OUGHT(shown.item("Upał (1995)").removed);
}

// The disk of the library read whole before the sources are asked: with the network held, its three
// folders are gone through and Seksmisja, in "Polskie", known by its description, is there already;
// then the sources are asked of the six films in "Nowe" the disk does not settle, four films at
// once. Once the network answers, every one of them has what the sources said.
TRIAL("Reviewing: the disk read whole before the sources, asked four at once") {
    Desk desk;
    Scene scene{{.screen = {150, 46}}};

    desk.make_folder("/Filmy");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, twa::Library{}));

    const std::vector<std::string> films{"Heat", "Ronin", "Alien", "Diuna", "Solaris", "Obsesja"};

    for (const std::string& one : films) {
        desk.make_folder("/Filmy/Nowe/" + one);
        desk.write_file("/Filmy/Nowe/" + one + "/" + one + ".mkv", "f");
    }

    write_film(desk, "/Filmy/Polskie/Seksmisja (1984)", "Seksmisja (1984)", "1984", 800, true);
    desk.secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";
    desk.web->script = {{"/search/", 200, R"({"results": []})"}};

    Shown shown{desk, scene};
    const auto* card = dynamic_cast<const twa::FolderCard*>(shown.screen->workspace().active()->card());

    OUGHT(card != nullptr && card->recognition() != nullptr);

    if (card == nullptr || card->recognition() == nullptr) return;

    UNTIL(desk.loop, !card->recognition()->running() && !card->recognition()->asking());
    shown.settle();

    const std::size_t before = desk.web->asked.size();

    desk.web->hold();
    scene.press(*Key::from_string("Alt+U"));
    QUIETED(desk.loop);
    scene.wait(0ms);

    auto* window = dynamic_cast<twa::IntakeForm*>(shown.layers->top());

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    shown.window = window;
    shown.intake = window->intake();

    const auto searched = [&desk, before] {
        std::set<std::string> titles;

        for (std::size_t at = before; at < desk.web->asked.size(); ++at)
            if (const std::string address = desk.web->asked[at].url.text(); address.find("/search/movie") != std::string::npos) {
                const std::size_t from = address.find("query=") + 6;

                titles.insert(address.substr(from, address.find('&', from) - from));
            }

        return titles.size();
    };

    SAME(shown.intake->folders_known(), std::size_t{3});
    SAME(shown.intake->folders_seen(), std::size_t{3});
    OUGHT(std::any_of(shown.intake->items().begin(), shown.intake->items().end(), [](const twa::Intake::Item& one) { return one.name == "Seksmisja (1984)"; }));
    SAME(searched(), std::size_t{4});

    desk.web->pass();
    desk.web->release();
    UNTIL(desk.loop, !shown.intake->recognizing());
    shown.settle();

    for (const std::string& one : films) OUGHT(shown.item(one).found.consulted.has_value());
}

// An item under review thrown out at once into the library's trash: Del on Ronin, its key said in
// the line of the keys, takes it off the list and the counts, an operation of its own puts it there
// while the review goes on, said by its name, and Ctrl+Z brings it back. Del on a copy suggested to
// remove only marks it, as Space does. Diuna, in its place, carried with the mouse: the bin takes the
// place of the foot, the words by the pointer say the library's trash in the tone of taking away,
// and a drop throws it out as Del does; Heat carried and dropped on the list stays. Once the review
// carries in, nothing more can be thrown out, and Ctrl+Z, after taking back the tidying, brings
// Diuna back.
TRIAL("Reviewing: an item thrown out at once by Del and by carrying it onto the bin") {
    Desk desk;
    Scene scene{{.screen = {150, 46}}};

    stock_library(desk);

    Shown shown{desk, scene};

    if (shown.review() == nullptr) {
        OUGHT(false);

        return;
    }

    UNTIL(desk.loop, !shown.window->suggestions()->counting());
    shown.settle();

    const auto row_of = [&shown](const std::string& name) -> std::optional<std::size_t> {
        const std::vector<std::optional<std::size_t>>& rows = shown.window->rows();
        const auto found = std::find(rows.begin(), rows.end(), std::optional<std::size_t>{shown.at(name)});

        return found == rows.end() ? std::nullopt : std::optional<std::size_t>{static_cast<std::size_t>(found - rows.begin())};
    };
    const std::optional<std::size_t> ronin = row_of("Ronin (1998)");

    OUGHT(ronin.has_value());

    if (!ronin) return;

    const std::size_t deviating = shown.intake->deviating();
    const std::size_t chosen = shown.intake->chosen();

    shown.window->list().focus();
    shown.window->list().current = *ronin;
    shown.settle();

    OUGHT(shown.window->keys().find(twa::said::review::keys_throw()) != std::string::npos);

    scene.press(Key{Code::remove});
    shown.settle();

    OUGHT(shown.item("Ronin (1998)").thrown);
    OUGHT(!row_of("Ronin (1998)").has_value());
    SAME(shown.intake->deviating(), deviating - 1);
    SAME(shown.intake->chosen(), chosen - 1);
    OUGHT(!shown.intake->throwable(shown.at("Ronin (1998)")));
    OUGHT(shown.layers->top() == shown.window);
    OUGHT(!on_disk(desk, "/Filmy/Ronin (1998)"));

    const auto& all = shown.screen->operations().all();
    const auto thrown = std::find_if(all.begin(), all.end(), [](const std::shared_ptr<twa::Operation>& one) { return !one->thrown().empty(); });

    OUGHT(thrown != all.end());

    if (thrown == all.end()) return;

    const std::shared_ptr<twa::Operation> ronin_gone = *thrown;

    SAME(ronin_gone->thrown(), std::string{"Ronin (1998)"});
    OUGHT(ronin_gone->tidying());
    SAME(ronin_gone->stage(), twa::Stage::done);
    SAME(twa::described(*ronin_gone), twa::said::operations::throw_out("Ronin (1998)"));
    SAME(twa::ended_said(*ronin_gone), twa::said::operations::thrown_out("Ronin (1998)"));
    SAME(twa::reasoned(*ronin_gone, shown.screen->operations()), twa::said::operations::thrown_back());

    const auto copy = std::find_if(shown.window->lines().begin(), shown.window->lines().end(), [&shown](const twa::IntakeForm::Line& line) {
        return line.kind == twa::IntakeForm::Line::Kind::suggestion && shown.window->suggestions()->all()[line.at].key == "remove:Upał (1995)";
    });

    OUGHT(copy != shown.window->lines().end());

    if (copy == shown.window->lines().end()) return;

    shown.window->list().current = static_cast<std::size_t>(copy - shown.window->lines().begin());
    shown.settle();
    scene.press(Key{Code::remove});
    shown.settle();

    OUGHT(shown.item("Upał (1995)").removed && !shown.item("Upał (1995)").thrown);
    OUGHT(on_disk(desk, "/Filmy/Upał (1995)/Upał (1995).mkv"));

    const std::optional<std::size_t> diuna = row_of("Diuna (2021)");
    const std::optional<tal::Spot> named = scene.where("Diuna (2021)");

    OUGHT(diuna.has_value() && named.has_value());

    if (!diuna || !named) return;

    shown.document.mouse(tal::Press::down, tal::MouseButton::left, *named);
    shown.document.mouse(tal::Press::move, tal::MouseButton::left, tal::Spot{named->x, named->y + 3});
    scene.wait(0ms);

    SAME(shown.window->lifted(), std::optional<std::size_t>{shown.at("Diuna (2021)")});
    OUGHT(shown.document.carried() != nullptr);

    const std::optional<tal::Spot> bin = scene.where(twa::said::review::bin());

    OUGHT(bin.has_value());
    OUGHT(!scene.where(twa::said::review::go("1")).has_value());

    if (!bin) return;

    shown.document.mouse(tal::Press::move, tal::MouseButton::left, *bin);
    scene.wait(0ms);

    OUGHT(shown.document.carried() != nullptr && shown.document.carried()->said().starts_with("Diuna (2021) → " + twa::said::review::to_bin()));
    SAME(shown.document.carried() != nullptr ? shown.document.carried()->tone() : std::string{}, std::string{"remove"});

    shown.document.mouse(tal::Press::up, tal::MouseButton::left, *bin);
    shown.settle();

    OUGHT(shown.item("Diuna (2021)").thrown);
    OUGHT(!shown.window->lifted().has_value());
    OUGHT(!scene.where(twa::said::review::bin()).has_value());
    OUGHT(!on_disk(desk, "/Filmy/Diuna (2021)"));

    const std::optional<tal::Spot> heat = scene.where("Heat (1995)");

    OUGHT(heat.has_value());

    if (!heat) return;

    shown.document.mouse(tal::Press::down, tal::MouseButton::left, *heat);
    shown.document.mouse(tal::Press::move, tal::MouseButton::left, tal::Spot{heat->x, heat->y + 3});
    shown.document.mouse(tal::Press::up, tal::MouseButton::left, tal::Spot{heat->x, heat->y + 3});
    shown.settle();

    OUGHT(!shown.item("Heat (1995)").thrown);
    OUGHT(!scene.where(twa::said::review::bin()).has_value());

    scene.press(*Key::from_string("Ctrl+Enter"));
    shown.settle();

    OUGHT(!shown.intake->throwable(shown.at("Heat (1995)")));
    OUGHT(shown.layers->top() == shown.screen.get());

    scene.press(Key{U'z', tal::Mods{.ctrl = true}});
    shown.settle();
    scene.press(Key{U'z', tal::Mods{.ctrl = true}});
    shown.settle();

    OUGHT(on_disk(desk, "/Filmy/Diuna (2021)"));
    OUGHT(!on_disk(desk, "/Filmy/Ronin (1998)"));
}

// While the list is shown anew under the person (an item thrown out above the view, as when the
// review weighs it into another group), the cursor's line keeps its place on the screen; with the
// view moved away from the cursor, the view stays where it is. An item pressed and then carried
// off with the mouse is the one carried, though the list was shown anew in between and its row
// now holds another line.
TRIAL("Reviewing: the list holds still as lines go above it, the item pressed is the one carried") {
    Desk desk;
    Scene scene{{.screen = {150, 20}}};

    stock_library(desk);

    Shown shown{desk, scene};

    if (shown.review() == nullptr) {
        OUGHT(false);

        return;
    }

    UNTIL(desk.loop, !shown.window->suggestions()->counting());
    shown.settle();

    tal::Table& list = shown.window->list();
    const auto items_shown = [&shown] {
        std::vector<std::size_t> made;

        for (const std::optional<std::size_t>& one : shown.window->rows())
            if (one) made.push_back(*one);

        return made;
    };
    const auto row_of = [&shown](std::size_t item) {
        const std::vector<std::optional<std::size_t>>& rows = shown.window->rows();

        return static_cast<std::size_t>(std::find(rows.begin(), rows.end(), std::optional<std::size_t>{item}) - rows.begin());
    };
    std::vector<std::size_t> items = items_shown();

    OUGHT(list.extent() > list.window() && items.size() >= 6);

    if (list.extent() <= list.window() || items.size() < 6) return;

    // The cursor four lines under the top, an item above the view thrown out.
    list.focus();
    list.current = row_of(items[6]);
    list.set_top(*list.current - 4);
    shown.settle();

    SAME(*list.current - list.top(), std::size_t{4});

    shown.intake->throw_out(items[0], "first");
    shown.settle();

    SAME(shown.window->rows()[*list.current], std::optional<std::size_t>{items[6]});
    SAME(*list.current - list.top(), std::size_t{4});

    // The view at the top, the cursor on the last item, out of sight; another item thrown out.
    items = items_shown();
    list.current = row_of(items.back());
    list.set_top(0);
    shown.settle();

    OUGHT(*list.current >= list.window());

    shown.intake->throw_out(items[0], "second");
    shown.settle();

    SAME(list.top(), std::size_t{0});
    SAME(shown.window->rows()[*list.current], std::optional<std::size_t>{items.back()});

    // An item pressed, the list shown anew without the item above it, then the item carried off.
    items = items_shown();

    const std::size_t pressed = items[2];
    const std::optional<tal::Spot> named = scene.where(shown.intake->items()[pressed].name);

    OUGHT(named.has_value());

    if (!named) return;

    const std::size_t before = row_of(pressed);

    shown.document.mouse(tal::Press::down, tal::MouseButton::left, *named);
    shown.intake->throw_out(items[0], "third");
    shown.settle();

    SAME(list.top(), std::size_t{0});
    SAME(row_of(pressed) + 1, before);

    shown.document.mouse(tal::Press::move, tal::MouseButton::left, tal::Spot{named->x, named->y + 3});
    scene.wait(0ms);

    SAME(shown.window->lifted(), std::optional<std::size_t>{pressed});

    shown.document.mouse(tal::Press::up, tal::MouseButton::left, tal::Spot{named->x, named->y + 3});
    shown.settle();

    OUGHT(!shown.item(shown.intake->items()[pressed].name).thrown);
}

// The marks of a suggestion as buttons under it, a click as its key: Keep on a copy to remove
// is a lesson that it is kept, taken back with its mark. Removing it by Ctrl+Enter is a lesson that
// it goes, written into suggestions.json before the window closes; the review after the removal
// taken back weighs it by what it learned and says so.
TRIAL("Reviewing: the buttons of marks, the lessons of keeping and removing learned") {
    Desk desk;
    Scene scene{{.screen = {150, 46}}};

    stock_library(desk);

    Shown shown{desk, scene};

    if (shown.review() == nullptr) {
        OUGHT(false);

        return;
    }

    UNTIL(desk.loop, !shown.window->suggestions()->counting());
    shown.settle();

    for (const std::string name : {"Heat (1995)", "Upał (1995)", "Solaris 1972", "Alien (1979)", "Ronin (1998)", "Thumbs.db"}) shown.intake->toggle(shown.at(name));

    const auto row_of = [&shown](const std::string& key) -> std::optional<std::size_t> {
        for (std::size_t at = 0; at < shown.window->lines().size(); ++at) {
            const twa::IntakeForm::Line& line = shown.window->lines()[at];

            if (line.kind == twa::IntakeForm::Line::Kind::suggestion && shown.window->suggestions()->all()[line.at].key == key) return at;
        }

        return std::nullopt;
    };
    const auto focused = [&](const std::string& key) {
        const std::optional<std::size_t> row = row_of(key);

        if (row) {
            shown.window->list().focus();
            shown.window->list().current = *row;
            shown.settle();
        }

        return row.has_value();
    };

    OUGHT(focused("remove:Upał (1995)"));
    OUGHT(scene.where(twa::said::review::button_keep()).has_value());
    OUGHT(scene.where(twa::said::review::button_skip()).has_value());
    OUGHT(!scene.where(twa::said::review::button_best()).has_value());
    OUGHT(scene.where(twa::said::review::lessons_hint()).has_value());
    OUGHT(scene.where(twa::said::review::keep_chance("").substr(0, 10)).has_value());

    scene.click(*scene.where(twa::said::review::button_keep()));
    shown.settle();

    const twa::Suggestions& suggestions = *shown.window->suggestions();

    OUGHT(!row_of("remove:Upał (1995)").has_value());
    SAME(suggestions.marks().size(), std::size_t{1});
    SAME(suggestions.lessons().size(), std::size_t{1});
    OUGHT(suggestions.lessons().front().kept && suggestions.lessons().front().place == "Upał (1995)" && suggestions.lessons().front().features.copy);
    SAME(twa::review_memory_read(text_at(desk, "/Filmy/.twa/suggestions.json")).lessons, suggestions.lessons());

    shown.window->suggestions()->unmark(0);
    shown.settle();

    OUGHT(suggestions.lessons().empty());
    OUGHT(focused("remove:Upał (1995)"));

    scene.press(*Key::from_string("Space"));
    shown.settle();
    scene.press(*Key::from_string("Ctrl+Enter"));
    shown.settle();

    OUGHT(!on_disk(desk, "/Filmy/Upał (1995)"));

    const twa::ReviewMemory kept = twa::review_memory_read(text_at(desk, "/Filmy/.twa/suggestions.json"));

    SAME(kept.lessons.size(), std::size_t{1});
    OUGHT(!kept.lessons.front().kept && kept.lessons.front().place == "Upał (1995)");

    scene.press(Key{U'z', tal::Mods{.ctrl = true}});
    shown.settle();

    if (shown.review() == nullptr) {
        OUGHT(false);

        return;
    }

    UNTIL(desk.loop, !shown.window->suggestions()->counting());
    shown.settle();

    OUGHT(focused("remove:Upał (1995)"));

    const twa::Suggestion* again = shown.window->suggestion();

    OUGHT(again != nullptr && again->assessed && again->assessed->taught == 1);
    OUGHT(scene.where(twa::said::review::keep_chance_taught(1, "", "1").substr(0, 10)).has_value());

    const std::string chance = std::to_string(static_cast<int>(again->assessed->keep * 100.0 + 0.5));

    OUGHT(scene.where(twa::said::review::keep_chance_taught(1, chance, "1")).has_value());
}

// A film to replace offers the best possible as a button, its key the same: either puts it away
// while its files stay as they are.
TRIAL("Reviewing: the best possible version as a button") {
    Desk desk;
    Scene scene{{.screen = {150, 46}}};

    stock_library(desk);

    Shown shown{desk, scene};

    if (shown.review() == nullptr) {
        OUGHT(false);

        return;
    }

    UNTIL(desk.loop, !shown.window->suggestions()->counting());
    shown.settle();

    std::optional<std::size_t> row;

    for (std::size_t at = 0; at < shown.window->lines().size(); ++at) {
        const twa::IntakeForm::Line& line = shown.window->lines()[at];

        if (line.kind == twa::IntakeForm::Line::Kind::suggestion && shown.window->suggestions()->all()[line.at].group == twa::Suggested::upgrade) row = at;
    }

    OUGHT(row.has_value());

    if (!row) return;

    shown.window->list().focus();
    shown.window->list().current = *row;
    shown.settle();

    const twa::Suggestion upgrade = *shown.window->suggestion();

    SAME(tal::wait(desk.loop, twa::item_printed(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, Path{"/Filmy/" + upgrade.place}, true)), upgrade.print);

    OUGHT(scene.where(twa::said::review::button_best()).has_value());
    OUGHT(!scene.where(twa::said::review::button_keep()).has_value());
    OUGHT(scene.where(twa::said::review::best_hint()).has_value());

    scene.click(*scene.where(twa::said::review::button_best()));
    shown.settle();

    const twa::Suggestions& suggestions = *shown.window->suggestions();

    SAME(suggestions.marks().size(), std::size_t{1});
    OUGHT(suggestions.marks().front().mark == twa::Mark::best && suggestions.marks().front().print == upgrade.print);
    OUGHT(suggestions.lessons().empty());
    OUGHT(std::none_of(suggestions.all().begin(), suggestions.all().end(), [&upgrade](const twa::Suggestion& one) { return one.key == upgrade.key; }));
    OUGHT(scene.where(twa::said::review::mark_best()).has_value());
}

// What the options do not report stays out of the window: with every report off nothing stands
// out; without junk reported, no junk goes to the trash. Without the network the review says what lies on the disk all the same: Ronin lacks its
// background, said, but nothing is added, so it is not chosen; the poster too small of Heat is not
// told without a wider one.
TRIAL("Reviewing: the reports switched off, the network gone") {
    Desk desk;
    Scene scene{{.screen = {150, 46}}};

    stock_library(desk);

    {
        stock_reports(desk, "/Filmy", twa::Holding::films, twa::Reports{false, false, false, false, true});

        Shown shown{desk, scene, Path{"/Filmy"}};

        OUGHT(shown.review() != nullptr);
        SAME(shown.intake->deviating(), std::size_t{0});
        SAME(shown.intake->chosen(), std::size_t{0});
        OUGHT(scene.where(twa::said::review::deviating("0", "8")).has_value());

        scene.press(Key{Code::escape});
        shown.settle();
    }

    {
        stock_reports(desk, "/Filmy", twa::Holding::films, twa::Reports{true, true, true, false, true});

        Shown shown{desk, scene, Path{"/Filmy"}};

        OUGHT(shown.review() != nullptr);
        OUGHT(!shown.flawed("Alien (1979)", Flaw::junk));
        OUGHT(shown.item("Solaris 1972").chosen);
        SAME(shown.intake->trashed(), std::size_t{0});

        scene.press(Key{Code::escape});
        shown.settle();
    }

    desk.web->script.clear();

    Shown shown{desk, scene, Path{"/Filmy"}, "{}"};

    OUGHT(shown.review() != nullptr);
    OUGHT(shown.flawed("Ronin (1998)", Flaw::missing));
    OUGHT(shown.item("Ronin (1998)").adds.empty());
    OUGHT(!shown.item("Ronin (1998)").unfurnished.empty());
    OUGHT(!shown.item("Ronin (1998)").chosen);
    OUGHT(!shown.flawed("Heat (1995)", Flaw::narrow));
    OUGHT(shown.flawed("Solaris 1972", Flaw::misplaced));
    OUGHT(shown.item("Solaris 1972").chosen);
}

// A library of music: the folder of an artist is gone into, its album weighed in its place. A
// cover too small gives way to a wider one of the Cover Art Archive; the album lacks its
// description, which MusicBrainz gives, and so does the artist.
TRIAL("Reviewing: an album in its place, its cover too small, its descriptions missing") {
    Desk desk;
    Scene scene{{.screen = {150, 46}}};
    const auto tagged = [](const std::string& title, const std::string& number) {
        return twa::trial::mp3({{"TPE2", "Chopin"}, {"TALB", "Nokturny"}, {"TIT2", title}, {"TRCK", number}, {"TDRC", "1996"}, {"TXXX", std::string{"MusicBrainz Album Id\0r-1", 24}}});
    };

    desk.make_folder("/Muzyka");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Muzyka"}, twa::Library{twa::Holding::music}));
    desk.make_folder("/Muzyka/Chopin/Nokturny (1996)");
    desk.write_file("/Muzyka/Chopin/Nokturny (1996)/01 - Nokturn b-moll.mp3", tagged("Nokturn b-moll", "1"));
    desk.write_file("/Muzyka/Chopin/Nokturny (1996)/02 - Nokturn Es-dur.mp3", tagged("Nokturn Es-dur", "2"));
    desk.write_file("/Muzyka/Chopin/Nokturny (1996)/cover.jpg", std::string{twa::pictures::tmdb});
    desk.web->script = {
        {"/ws/2/release/r-1?", 200,
         R"({"id": "r-1", "title": "Nokturny", "date": "1996", "artist-credit": [{"name": "Chopin", "artist": {"id": "a-1"}}], "release-group": {"id": "g-1"},
             "media": [{"position": 1, "tracks": [{"position": 1, "title": "Nokturn b-moll", "recording": {"id": "x-1"}}, {"position": 2, "title": "Nokturn Es-dur", "recording": {"id": "x-2"}}]}]})"},
        {"coverartarchive.org/release/r-1", 200, R"({"images": [{"front": true, "image": "https://c/front.jpg", "thumbnails": {"1200": "https://c/front-1200.jpg"}}]})"},
        {"https://c/front-1200.jpg", 200, png_of(1200)}};

    Shown shown{desk, scene, Path{"/Muzyka"}};

    OUGHT(shown.review() != nullptr);
    OUGHT(shown.item("Chopin").container);
    OUGHT(shown.flawed("Nokturny (1996)", Flaw::narrow));
    OUGHT(shown.flawed("Nokturny (1996)", Flaw::missing));
    SAME(shown.item("Nokturny (1996)").lacking, (std::vector<std::string>{"album.nfo", "artist.nfo"}));
    OUGHT(shown.item("Nokturny (1996)").chosen);

    scene.press(*Key::from_string("Ctrl+Enter"));
    shown.settle();

    SAME(text_at(desk, "/Muzyka/Chopin/Nokturny (1996)/cover.jpg"), png_of(1200));
    OUGHT(text_at(desk, "/Muzyka/Chopin/Nokturny (1996)/album.nfo").find("<musicbrainzalbumid>r-1</musicbrainzalbumid>") != std::string::npos);
    OUGHT(text_at(desk, "/Muzyka/Chopin/artist.nfo").find("<name>Chopin</name>") != std::string::npos);
}

// An album in its place the sources are not sure of: furnished with nothing, not chosen. Its pane,
// without a question of its own to the sources, reads its tracks to weigh what it finds (U3). Its
// release chosen among the releases in its pane: one without tracks is refused there, the line
// under them saying why; another of its albums names it in its place, and since that release
// gives it a cover and a description, it is chosen.
TRIAL("Reviewing: an album in its place chosen in the search, checked for what it adds") {
    Desk desk;
    Scene scene{{.screen = {150, 46}}};
    const auto tagged = [](const std::string& title, const std::string& number, std::chrono::milliseconds length) {
        return twa::trial::mp3({{"TPE2", "Kult"}, {"TALB", "Spokojnie"}, {"TIT2", title}, {"TRCK", number}, {"TDRC", "1988"}}, length);
    };
    const auto release = [](const std::string& id, const std::string& group, const std::string& tracks) {
        return R"({"id": ")" + id + R"(", "title": "Spokojnie", "date": "1988", "artist-credit": [{"name": "Kult", "artist": {"id": "a-k"}}], "release-group": {"id": ")" + group +
               R"(", "title": "Spokojnie", "first-release-date": "1988"}, "media": [{"position": 1, "format": "CD", "tracks": [)" + tracks + "]}]}";
    };
    const std::string both = R"({"position": 1, "title": "Arahja", "length": 200100, "recording": {"id": "x-1"}}, {"position": 2, "title": "Polska", "length": 179900, "recording": {"id": "x-2"}})";

    desk.make_folder("/Muzyka");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Muzyka"}, twa::Library{twa::Holding::music}));
    desk.make_folder("/Muzyka/Kult/Spokojnie (1988)");
    desk.write_file("/Muzyka/Kult/Spokojnie (1988)/01 - Arahja.mp3", tagged("Arahja", "1", 200000ms));
    desk.write_file("/Muzyka/Kult/Spokojnie (1988)/02 - Polska.mp3", tagged("Polska", "2", 180000ms));
    desk.web->script = {{"/ws/2/release/?", 200, R"({"releases": [{"id": "r-a"}, {"id": "r-b"}, {"id": "r-c"}]})"},
                        {"/ws/2/release/r-a?", 200, release("r-a", "g-a", both)},
                        {"/ws/2/release/r-b?", 200, release("r-b", "g-b", both)},
                        {"/ws/2/release/r-c?", 200, release("r-c", "g-c", "")},
                        {"coverartarchive.org/release/r-b", 200, R"({"images": [{"front": true, "image": "https://c/b.jpg", "thumbnails": {"1200": "https://c/b-1200.jpg"}}]})"},
                        {"https://c/b-1200.jpg", 200, png_of(1200)}};

    Shown shown{desk, scene, Path{"/Muzyka"}};
    twa::IntakeForm* window = shown.review();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    OUGHT(shown.item("Spokojnie (1988)").adds.empty());
    SAME(shown.item("Spokojnie (1988)").unfurnished, twa::said::intake::album_unknown());
    OUGHT(!shown.item("Spokojnie (1988)").chosen);

    window->point(shown.at("Spokojnie (1988)"));
    scene.press(Key{Code::enter});
    shown.settle();

    const twa::ItemPane& pane = window->pane();
    const twa::AlbumSeeking* seeking = pane.album();

    OUGHT(seeking != nullptr);

    if (seeking == nullptr) return;

    SAME(shown.document.focused(), static_cast<tal::Node*>(&pane.album_seek().album()));

    scene.press(Key{Code::enter});
    UNTIL(desk.loop, !seeking->searching());
    shown.settle();

    SAME(seeking->found().size(), std::size_t{3});
    OUGHT(!shown.item("Spokojnie (1988)").album.has_value());
    SAME(seeking->clues().tracks.size(), std::size_t{2});
    SAME(seeking->found()[seeking->order().back()].id, std::string{"r-c"});

    const auto chosen = [&](const std::string& id) {
        tal::Table& releases = pane.releases().results();

        for (std::size_t at = 0; at < seeking->order().size(); ++at)
            if (seeking->found()[seeking->order()[at]].id == id) releases.current = at;

        releases.focus();
        scene.press(Key{Code::enter});
    };

    chosen("r-c");
    shown.settle();

    OUGHT(shown.layers->top() == window);
    SAME(*pane.releases().note().text, twa::said::intake::release_trackless());

    chosen("r-b");
    UNTIL(desk.loop, !shown.intake->recognizing());
    shown.settle();

    OUGHT(shown.layers->top() == window);

    const twa::Intake::Item& named = shown.item("Spokojnie (1988)");
    std::vector<std::string> added;

    for (const twa::Furnishing& one : named.adds) added.push_back(one.to.text());

    SAME(named.known.standing, Standing::placed);
    SAME(named.album->releases[*named.album->release].id, std::string{"r-b"});
    SAME(added, (std::vector<std::string>{"/Muzyka/Kult/Spokojnie (1988)/cover.jpg", "/Muzyka/Kult/Spokojnie (1988)/album.nfo", "/Muzyka/Kult/artist.nfo"}));
    OUGHT(named.chosen);
}

// W10f. The release of an album in its place chosen in its pane, the review closed without
// carrying in: the next review gives the album that release at once, its chip saying so.
TRIAL("Reviewing: the release of an album in its place chosen, kept for the next review") {
    Desk desk;
    const auto tagged = [](const std::string& title, const std::string& number, std::chrono::milliseconds length) {
        return twa::trial::mp3({{"TPE2", "Kult"}, {"TALB", "Spokojnie"}, {"TIT2", title}, {"TRCK", number}, {"TDRC", "1988"}}, length);
    };
    const auto release = [](const std::string& id, const std::string& group) {
        return R"({"id": ")" + id + R"(", "title": "Spokojnie", "date": "1988", "artist-credit": [{"name": "Kult", "artist": {"id": "a-k"}}], "release-group": {"id": ")" + group +
               R"(", "title": "Spokojnie", "first-release-date": "1988"}, "media": [{"position": 1, "format": "CD", "tracks": [{"position": 1, "title": "Arahja", "length": 200100, "recording": {"id": "x-1"}}, {"position": 2, "title": "Polska", "length": 179900, "recording": {"id": "x-2"}}]}]})";
    };

    desk.make_folder("/Muzyka");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Muzyka"}, twa::Library{twa::Holding::music}));
    desk.make_folder("/Muzyka/Kult/Spokojnie (1988)");
    desk.write_file("/Muzyka/Kult/Spokojnie (1988)/01 - Arahja.mp3", tagged("Arahja", "1", 200000ms));
    desk.write_file("/Muzyka/Kult/Spokojnie (1988)/02 - Polska.mp3", tagged("Polska", "2", 180000ms));
    desk.web->script = {{"/ws/2/release/?", 200, R"({"releases": [{"id": "r-a"}, {"id": "r-b"}]})"},
                        {"/ws/2/release/r-a?", 200, release("r-a", "g-a")},
                        {"/ws/2/release/r-b?", 200, release("r-b", "g-b")}};

    for (const bool first : {true, false}) {
        Scene scene{{.screen = {150, 46}}};
        Shown shown{desk, scene, Path{"/Muzyka"}};
        twa::IntakeForm* window = shown.review();

        OUGHT(window != nullptr);

        if (window == nullptr) return;

        UNTIL(desk.loop, !shown.intake->recognizing());
        shown.settle();

        const twa::Intake::Item& album = shown.item("Spokojnie (1988)");


        if (!first) {
            OUGHT(album.remembered);
            OUGHT(album.tagging.has_value() && album.tagging->id == "r-a");
            OUGHT(album.unfurnished != twa::said::intake::album_unknown());
            OUGHT(album.chosen);

            break;
        }

        window->point(shown.at("Spokojnie (1988)"));
        scene.press(Key{Code::enter});
        shown.settle();

        const twa::ItemPane& pane = window->pane();
        const twa::AlbumSeeking* seeking = pane.album();

        OUGHT(seeking != nullptr);

        if (seeking == nullptr) return;

        scene.press(Key{Code::enter});
        UNTIL(desk.loop, !seeking->searching() && seeking->found().size() == 2);
        shown.settle();

        tal::Table& releases = pane.releases().results();

        for (std::size_t at = 0; at < seeking->order().size(); ++at)
            if (seeking->found()[seeking->order()[at]].id == "r-a") releases.current = at;

        releases.focus();
        scene.press(Key{Code::enter});
        UNTIL(desk.loop, !shown.intake->recognizing());
        shown.settle();


        while (shown.layers->top() != shown.screen.get()) {
            scene.press(Key{Code::escape});
            shown.settle();
        }
    }

}

// An album whose tags disagree is to be decided; its release chosen in its pane settles it, and the
// next review gives it that release at once, settled, whether the review was closed or carried in,
// though twa had chosen a release of its own first.
TRIAL("Reviewing: an album to be decided, its release chosen, settled in the next review") {
    for (const bool carried : {false, true}) {
        Desk desk;
        const auto tagged = [](const std::string& album, const std::string& title, const std::string& number, std::chrono::milliseconds length) {
            return twa::trial::mp3({{"TPE2", "Kult"}, {"TALB", album}, {"TIT2", title}, {"TRCK", number}, {"TDRC", "1988"}}, length);
        };
        const auto release = [](const std::string& id, const std::string& group) {
            return R"({"id": ")" + id + R"(", "title": "Spokojnie", "date": "1988", "artist-credit": [{"name": "Kult", "artist": {"id": "a-k"}}], "release-group": {"id": ")" + group +
                   R"(", "title": "Spokojnie", "first-release-date": "1988"}, "media": [{"position": 1, "format": "CD", "tracks": [{"position": 1, "title": "Arahja", "length": 200100, "recording": {"id": "x-1"}}, {"position": 2, "title": "Polska", "length": 179900, "recording": {"id": "x-2"}}]}]})";
        };

        desk.make_folder("/Muzyka");
        tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Muzyka"}, twa::Library{twa::Holding::music}));
        desk.make_folder("/Muzyka/Kult/Spokojnie (1988)");
        desk.write_file("/Muzyka/Kult/Spokojnie (1988)/01 - Arahja.mp3", tagged("Spokojnie", "Arahja", "1", 200000ms));
        desk.write_file("/Muzyka/Kult/Spokojnie (1988)/02 - Polska.mp3", tagged("Posłuchaj", "Polska", "2", 180000ms));
        desk.web->script = {{"/ws/2/release/?", 200, R"({"releases": [{"id": "r-a"}, {"id": "r-b"}]})"},
                            {"/ws/2/release/r-a?", 200, release("r-a", "g-a")},
                            {"/ws/2/release/r-b?", 200, release("r-b", "g-b")}};

        for (const bool first : {true, false}) {
            Scene scene{{.screen = {150, 46}}};
            Shown shown{desk, scene, Path{"/Muzyka"}};
            twa::IntakeForm* window = shown.review();

            OUGHT(window != nullptr);

            if (window == nullptr) return;

            UNTIL(desk.loop, !shown.intake->recognizing());
            shown.settle();

            const std::size_t at = shown.at("Spokojnie (1988)");

            if (!first) {
                OUGHT(shown.item("Spokojnie (1988)").remembered);
                OUGHT(window->intake()->bound(at) != twa::Bound::deciding);

                break;
            }

            OUGHT(window->intake()->bound(at) == twa::Bound::deciding);

            window->point(shown.at("Spokojnie (1988)"));
            scene.press(Key{Code::enter});
            shown.settle();

            const twa::ItemPane& pane = window->pane();
            const twa::AlbumSeeking* seeking = pane.album();

            OUGHT(seeking != nullptr);

            if (seeking == nullptr) return;

            scene.press(Key{Code::enter});
            UNTIL(desk.loop, !seeking->searching() && seeking->found().size() == 2);
            shown.settle();

            tal::Table& releases = pane.releases().results();

            for (std::size_t place = 0; place < seeking->order().size(); ++place)
                if (seeking->found()[seeking->order()[place]].id == "r-a") releases.current = place;

            releases.focus();
            scene.press(Key{Code::enter});
            UNTIL(desk.loop, !shown.intake->recognizing());
            shown.settle();

            OUGHT(window->intake()->bound(at) != twa::Bound::deciding);

            if (carried) {
                scene.press(*tal::Key::from_string("Ctrl+Enter"));
                shown.settle();
            }

            while (shown.layers->top() != shown.screen.get()) {
                scene.press(Key{Code::escape});
                shown.settle();
            }
        }
    }
}

// Closed while it still goes through the library, the review leaves it as it was.
TRIAL("Reviewing: closed while it goes") {
    Desk desk;
    Scene scene{{.screen = {150, 46}}};

    stock_library(desk);

    Shown shown{desk, scene};

    scene.press(*Key::from_string("Alt+U"));
    scene.press(Key{Code::escape});
    shown.settle();

    OUGHT(shown.layers->top() == shown.screen.get());
    OUGHT(on_disk(desk, "/Filmy/Polskie/Solaris 1972/Solaris 1972.mkv"));
    OUGHT(on_disk(desk, "/Filmy/Thumbs.db"));
}

// F1. An open gate lets the work through at once; closed, it holds what comes to it, which goes on
// in the order it came once the gate opens.
TRIAL("Reviewing: a gate holds the work while it is closed") {
    Desk desk;
    twa::Gate gate;
    std::vector<int> passed;
    tal::Scope works;

    works.run(pass_through(gate, passed, 1));
    QUIETED(desk.loop);

    SAME(passed, (std::vector<int>{1}));

    gate.close();
    works.run(pass_through(gate, passed, 2));
    works.run(pass_through(gate, passed, 3));
    QUIETED(desk.loop);

    OUGHT(gate.closed());
    SAME(passed, (std::vector<int>{1}));

    gate.open();
    QUIETED(desk.loop);

    SAME(passed, (std::vector<int>{1, 2, 3}));
}

// F1. The review is a task in F7 from Alt+U: closed while it goes, it reads on and waits read among
// the finished, saying what it found; Alt+U, and Enter on the task, show its window again on what it read,
// with no new task and nothing of the library read anew (only the pictures the window shows); Del
// takes it off the list.
TRIAL("Reviewing: a task in F7, read with its window closed, shown again") {
    Desk desk;
    Scene scene{{.screen = {150, 46}}};

    stock_library(desk);

    Shown shown{desk, scene, Path{"/Filmy"}, std::nullopt, true};

    scene.press(*Key::from_string("Alt+U"));
    scene.press(Key{Code::escape});
    shown.settle();

    const twa::Operations& tasks = shown.screen->operations();

    SAME(tasks.all().size(), std::size_t{1});

    if (tasks.all().empty()) return;

    const std::shared_ptr<twa::Operation> review = tasks.all().front();
    const auto reading = std::dynamic_pointer_cast<twa::IntakeReading>(review->reading());

    OUGHT(review->kind() == twa::Operation::Kind::review);
    OUGHT(review->stage() == twa::Stage::done);
    SAME(twa::described(*review), twa::said::operations::review("Filmy"));
    OUGHT(reading != nullptr && reading->intake() != nullptr && !reading->intake()->recognizing());

    if (reading == nullptr || reading->intake() == nullptr) return;

    OUGHT(reading->summary().starts_with(twa::said::operations::review_fix("7") + " · "));
    SAME(twa::reasoned(*review, tasks), reading->summary() + " · " + twa::said::operations::review_read());
    OUGHT(shown.layers->top() == shown.screen.get());
    OUGHT(on_disk(desk, "/Filmy/Thumbs.db"));

    const auto read = [&desk] {
        return std::count_if(desk.slow->reads.begin(), desk.slow->reads.end(), [](const auto& one) { return !one.first.ends_with(".jpg") && !one.first.ends_with(".png"); });
    };
    const std::ptrdiff_t reads = read();
    twa::IntakeForm* window = shown.review();

    OUGHT(window != nullptr);
    SAME(tasks.all().size(), std::size_t{1});
    OUGHT(reading != nullptr && shown.intake == reading->intake());
    SAME(read(), reads);
    OUGHT(scene.where(twa::said::review::deviating("7", "8")).has_value());

    scene.press(Key{Code::escape});
    shown.settle();
    scene.press(Key{Code::f7});
    shown.settle();

    auto& view = dynamic_cast<twa::QueueView&>(*shown.screen->workspace().active()->view());

    view.table()->current = view.line_of(*review);
    view.focus_in();
    scene.press(Key{Code::enter});
    shown.settle();

    OUGHT(dynamic_cast<twa::IntakeForm*>(shown.layers->top()) != nullptr);
    SAME(read(), reads);

    scene.press(Key{Code::escape});
    shown.settle();
    view.focus_in();
    scene.press(Key{Code::remove});
    shown.settle();

    OUGHT(tasks.all().empty());
}

// F1. Paused in F7, the review rests at its gate, reading nothing more, its line saying that Enter
// opens its window; resumed, it reads to the end.
TRIAL("Reviewing: paused in F7, it rests and goes on") {
    Desk desk;
    Scene scene{{.screen = {150, 46}}};

    stock_library(desk);

    Shown shown{desk, scene, Path{"/Filmy"}, std::nullopt, true};

    scene.press(*Key::from_string("Alt+U"));
    scene.press(Key{Code::escape});

    const std::shared_ptr<twa::Operation> review = shown.screen->operations().all().empty() ? nullptr : shown.screen->operations().all().front();

    OUGHT(review != nullptr);

    if (review == nullptr) return;

    const auto reading = std::dynamic_pointer_cast<twa::IntakeReading>(review->reading());

    review->pause();
    shown.settle();

    const std::size_t reads = desk.slow->reads.size();

    OUGHT(review->stage() == twa::Stage::paused);
    SAME(twa::reasoned(*review, shown.screen->operations()), twa::said::operations::review_open());
    OUGHT(reading->intake()->gate()->closed());
    OUGHT(reading->intake()->recognizing());

    shown.settle();

    SAME(desk.slow->reads.size(), reads);

    review->resume();
    shown.settle();

    OUGHT(review->stage() == twa::Stage::done);
    OUGHT(!reading->intake()->gate()->closed());
    OUGHT(!reading->intake()->recognizing());
    OUGHT(!reading->suggestions()->counting());
}

// One name in two folders: the film in place at the root and another of its name in "Stare", which
// would go where the first is; neither takes what the other is. A folder the library does not
// recognize, with a film and a folder in it ("Nieznany"), is an item, not a folder of others; one
// without a film ("Puste"), chosen by hand while still unknown, stays where it is.
TRIAL("Reviewing: one name in two folders, an unknown folder with a folder in it") {
    Desk desk;
    Scene scene{{.screen = {150, 46}}};

    desk.make_folder("/Filmy");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, twa::Library{}));
    write_film(desk, "/Filmy/Heat (1995)", "Heat (1995)", "949", 800, true);
    desk.make_folder("/Filmy/Stare/Heat (1995)");
    desk.write_file("/Filmy/Stare/Heat (1995)/Heat (1995).mkv", "another Heat");
    desk.make_folder("/Filmy/Polskie/Nieznany/Extras");
    desk.write_file("/Filmy/Polskie/Nieznany/Nieznany.mkv", "n");
    desk.write_file("/Filmy/Polskie/Nieznany/Extras/Making of.mkv", "m");
    desk.make_folder("/Filmy/Polskie/Puste");
    desk.write_file("/Filmy/Polskie/Puste/opis.txt", "o");

    Shown shown{desk, scene};

    if (shown.review() == nullptr) {
        OUGHT(false);

        return;
    }

    SAME(shown.intake->bound(shown.at("Heat (1995)")), Bound::fine);
    OUGHT(!shown.flawed("Heat (1995)", Flaw::misplaced));
    OUGHT(shown.item("Stare").container && shown.item("Polskie").container);
    OUGHT(!shown.item("Nieznany").container);

    SAME(shown.intake->bound(shown.at("Nieznany")), Bound::deciding);

    for (std::size_t at = 0; at < shown.intake->items().size(); ++at)
        if (shown.intake->items()[at].chosen) shown.intake->toggle(at);

    SAME(shown.item("Puste").known.standing, Standing::unknown);

    shown.intake->toggle(shown.at("Puste"));

    OUGHT(shown.item("Puste").chosen);

    scene.press(*Key::from_string("Ctrl+Enter"));
    shown.settle();

    OUGHT(on_disk(desk, "/Filmy/Polskie/Puste/opis.txt"));
    OUGHT(!on_disk(desk, "/Filmy/Puste"));
}

// W8f: the folders in an item that are not needed. Diuna lies in place with its subtitles in Subs/
// (one named by its language, one with a number in front), a sample in Sample/ and an empty
// Screens/: Sample/ and Screens/ go whole into the library's trash, the subtitles go beside the
// film under its name with their language and Subs/ goes after them. Solaris moves with its own
// Subs/, its subtitles beside it under its new name. The chips and the lines say so; Ctrl+Z gives it
// all back. With junk not reported the folders stay and nothing is said of them.
TRIAL("Reviewing: folders not needed, the subtitles beside the film") {
    for (const bool junk : {true, false}) {
        Desk desk;
        Scene scene{{.screen = {150, 46}}};

        desk.make_folder("/Filmy");
        tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, twa::Library{}));
        write_film(desk, "/Filmy/Diuna (2021)", "Diuna (2021)", "", 800, true);
        desk.make_folder("/Filmy/Diuna (2021)/Subs");
        desk.write_file("/Filmy/Diuna (2021)/Subs/Polish.srt", "napisy");
        desk.write_file("/Filmy/Diuna (2021)/Subs/2_English.srt", "subtitles");
        desk.make_folder("/Filmy/Diuna (2021)/Sample");
        desk.write_file("/Filmy/Diuna (2021)/Sample/sample-dune.mkv", "sample");
        desk.make_folder("/Filmy/Diuna (2021)/Screens");
        desk.make_folder("/Filmy/Polskie");
        write_film(desk, "/Filmy/Polskie/Solaris 1972", "Solaris 1972", "593", 800, true);
        desk.make_folder("/Filmy/Polskie/Solaris 1972/Subs");
        desk.write_file("/Filmy/Polskie/Solaris 1972/Subs/pol.srt", "napisy Solaris");

        if (!junk) stock_reports(desk, "/Filmy", twa::Holding::films, twa::Reports{true, true, true, false, true});

        Shown shown{desk, scene, Path{"/Filmy"}};
        twa::IntakeForm* window = shown.review();

        OUGHT(window != nullptr);

        if (window == nullptr) return;

        const twa::Intake::Item& diuna = shown.item("Diuna (2021)");

        if (!junk) {
            OUGHT(!shown.flawed("Diuna (2021)", Flaw::nested) && diuna.nested == twa::Nested{});
            SAME(shown.intake->bound(shown.at("Diuna (2021)")), Bound::fine);

            continue;
        }

        OUGHT(shown.flawed("Diuna (2021)", Flaw::nested) && diuna.chosen);
        SAME(diuna.nested.aside.size(), std::size_t{2});
        SAME(diuna.nested.subtitles.size(), std::size_t{2});
        SAME(diuna.nested.emptied.size(), std::size_t{1});
        OUGHT(shown.flawed("Solaris 1972", Flaw::nested));

        window->point(shown.at("Diuna (2021)"));
        scene.wait(0ms);

        OUGHT(scene.where(twa::said::review::nested("Subs/")).has_value());
        OUGHT(scene.where(twa::said::review::nested("Sample/")).has_value());
        OUGHT(scene.where("→ Diuna (2021).pl.srt").has_value());
        OUGHT(scene.where("→ Diuna (2021).en.srt").has_value());
        OUGHT(scene.where(twa::said::review::to_trash(twa::said::review::nested_folder())).has_value());
        OUGHT(scene.where(twa::said::review::emptied()).has_value());

        window->point(shown.at("Solaris 1972"));
        scene.wait(0ms);

        OUGHT(scene.where("→ Solaris (1972).pl.srt").has_value());

        scene.press(*Key::from_string("Ctrl+Enter"));
        shown.settle();

        SAME(text_at(desk, "/Filmy/Diuna (2021)/Diuna (2021).pl.srt"), std::string{"napisy"});
        SAME(text_at(desk, "/Filmy/Diuna (2021)/Diuna (2021).en.srt"), std::string{"subtitles"});
        OUGHT(!on_disk(desk, "/Filmy/Diuna (2021)/Subs"));
        OUGHT(!on_disk(desk, "/Filmy/Diuna (2021)/Sample"));
        OUGHT(!on_disk(desk, "/Filmy/Diuna (2021)/Screens"));
        OUGHT(on_disk(desk, "/Filmy/Diuna (2021)/Diuna (2021).mkv"));
        SAME(text_at(desk, "/Filmy/Solaris (1972)/Solaris (1972).pl.srt"), std::string{"napisy Solaris"});
        OUGHT(!on_disk(desk, "/Filmy/Solaris (1972)/Subs"));

        std::vector<std::string> trashed;

        for (const tal::fs::Entry& one : tal::wait(desk.loop, desk.memory->list(twa::library_trash(Path{"/Filmy"})))) trashed.emplace_back(one.where.name());

        OUGHT(std::any_of(trashed.begin(), trashed.end(), [](const std::string& one) { return one.ends_with("-was-Sample"); }));
        OUGHT(std::any_of(trashed.begin(), trashed.end(), [](const std::string& one) { return one.ends_with("-was-Screens"); }));

        scene.press(Key{U'z', tal::Mods{.ctrl = true}});
        shown.settle();

        SAME(text_at(desk, "/Filmy/Diuna (2021)/Subs/Polish.srt"), std::string{"napisy"});
        OUGHT(on_disk(desk, "/Filmy/Diuna (2021)/Subs/2_English.srt"));
        OUGHT(on_disk(desk, "/Filmy/Diuna (2021)/Sample/sample-dune.mkv"));
        OUGHT(on_disk(desk, "/Filmy/Diuna (2021)/Screens"));
        OUGHT(!on_disk(desk, "/Filmy/Diuna (2021)/Diuna (2021).pl.srt"));
        OUGHT(on_disk(desk, "/Filmy/Polskie/Solaris 1972/Subs/pol.srt"));
    }
}

// W8f: a description beside a film that is of another one. Seksmisja keeps the description of
// Rejs (another title, another year): its numbers do not name it, the source names it by its name
// and its description from the source takes the place of that one, the old one into the library's
// trash; the item is not chosen, the chip and the comparison say why. Blade Runner's description
// under its Polish title of its year is its own. Chosen and put right, Ctrl+Z gives the old one back.
TRIAL("Reviewing: a description of another film, replaced from the source") {
    Desk desk;
    Scene scene{{.screen = {150, 46}}};
    const std::string rejs = R"(<?xml version="1.0"?><movie><title>Rejs</title><year>1970</year><uniqueid type="tmdb">7</uniqueid></movie>)";

    desk.make_folder("/Filmy");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, twa::Library{}));
    write_film(desk, "/Filmy/Seksmisja (1984)", "Seksmisja (1984)", "", 800, true);
    desk.write_file("/Filmy/Seksmisja (1984)/movie.nfo", rejs);
    write_film(desk, "/Filmy/Blade Runner (1982)", "Blade Runner (1982)", "78", 800, true);
    desk.write_file("/Filmy/Blade Runner (1982)/movie.nfo", R"(<?xml version="1.0"?><movie><title>Łowca androidów</title><year>1982</year><uniqueid type="tmdb">78</uniqueid></movie>)");
    desk.secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";
    desk.web->script = {{"query=Seksmisja", 200, R"({"results": [{"id": 1, "title": "Seksmisja", "release_date": "1984-05-14"}]})"},
                        {"/movie/1?append_to_response=credits", 200,
                         R"({"id": 1, "title": "Seksmisja", "original_title": "Seksmisja", "release_date": "1984-05-14", "runtime": 117, "overview": "O Seksmisji.", "genres": [{"name": "Komedia"}], "credits": {"crew": [{"job": "Director", "name": "Juliusz Machulski"}]}, "external_ids": {"imdb_id": "tt0088083"}})"},
                        {"/movie/1?", 200, R"({"runtime": 117})"}};

    Shown shown{desk, scene};
    twa::IntakeForm* window = shown.review();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    const twa::Intake::Item& seksmisja = shown.item("Seksmisja (1984)");

    OUGHT(shown.flawed("Seksmisja (1984)", Flaw::misdescribed) && !seksmisja.chosen);
    SAME(seksmisja.known.misdescribed, std::string{"movie.nfo"});
    OUGHT(seksmisja.known.known.empty());
    OUGHT(seksmisja.adds.size() == 1 && seksmisja.adds[0].to.same(Path{"/Filmy/Seksmisja (1984)/movie.nfo"}) && seksmisja.adds[0].aside.same(seksmisja.adds[0].to));
    OUGHT(!seksmisja.redescribed.empty() && seksmisja.redescribed[0].was == "Rejs" && seksmisja.redescribed[0].now == "Seksmisja");
    OUGHT(!shown.flawed("Blade Runner (1982)", Flaw::misdescribed));
    SAME(shown.intake->bound(shown.at("Blade Runner (1982)")), Bound::fine);

    window->point(shown.at("Seksmisja (1984)"));
    scene.wait(0ms);

    OUGHT(scene.where(twa::said::review::misdescribed()).has_value());
    SAME(window->pane().head().whither(), twa::said::review::unchanged());
    OUGHT(scene.where(twa::said::review::redescribed("movie.nfo")).has_value());
    const auto said_so = [window](const std::string& text) {
        return std::any_of(window->detail().begin(), window->detail().end(), [&text](const std::string& line) { return line.find(text) != std::string::npos; });
    };

    OUGHT(said_so(twa::said::review::to_trash(twa::said::review::misdescribed_said())));
    OUGHT(said_so(twa::said::intake::nfo_replaced("TMDB")));

    scene.press(Key{U' '});
    scene.wait(0ms);
    scene.press(*Key::from_string("Ctrl+Enter"));
    shown.settle();

    const std::string written = text_at(desk, "/Filmy/Seksmisja (1984)/movie.nfo");

    OUGHT(written.find("<title>Seksmisja</title>") != std::string::npos && written.find("Rejs") == std::string::npos);

    bool trashed = false;

    for (const tal::fs::Entry& one : tal::wait(desk.loop, desk.memory->list(twa::library_trash(Path{"/Filmy"}))))
        trashed = trashed || std::string{one.where.name()}.ends_with("-was-movie.nfo");

    OUGHT(trashed);

    scene.press(Key{U'z', tal::Mods{.ctrl = true}});
    shown.settle();

    SAME(text_at(desk, "/Filmy/Seksmisja (1984)/movie.nfo"), rejs);
}

// W10e, W12c. An album in its place whose tracks do not keep their order: track 3 missing and track
// 2 in FLAC and MP3. The gap is no flaw but a suggestion, by its tags (no release known); the chip
// says the twins, the worse of them goes into the library's trash as proposed, said in its files
// with the keys that settle it. The key of replacing keeps the worse in place of the better, and
// that is what Ctrl+Enter does. Not reported, none of it is said, nor suggested.
TRIAL("Reviewing: an album with a gap and a track in two formats, its twins settled") {
    Desk desk;
    Scene scene{{.screen = {150, 46}}};
    const std::string album = "/Muzyka/Kult/Spokojnie (1988)";
    const auto tagged = [](const std::string& title, const std::string& number) {
        return twa::trial::mp3({{"TPE2", "Kult"}, {"TALB", "Spokojnie"}, {"TIT2", title}, {"TRCK", number}, {"TDRC", "1988"}});
    };

    desk.make_folder("/Muzyka");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Muzyka"}, twa::Library{twa::Holding::music}));
    desk.make_folder(album);
    desk.write_file(album + "/01 - Hej.mp3", tagged("Hej", "1"));
    desk.write_file(album + "/02 - Wódka.mp3", tagged("Wódka", "2"));
    desk.write_file(album + "/02 - Wódka.flac", "fLaC");
    desk.write_file(album + "/04 - Arahja.mp3", tagged("Arahja", "4"));

    {
        Shown shown{desk, scene, Path{"/Muzyka"}};

        OUGHT(shown.review() != nullptr);

        if (shown.intake == nullptr) return;

        OUGHT(!shown.flawed("Spokojnie (1988)", Flaw::uneven));
        OUGHT(shown.flawed("Spokojnie (1988)", Flaw::twin));
        OUGHT(shown.item("Spokojnie (1988)").chosen);
        SAME(shown.intake->trashed(), std::size_t{1});

        shown.window->point(shown.at("Spokojnie (1988)"));
        scene.wait(0ms);

        const std::vector<std::string> chips = shown.window->pane().head().chips();

        UNTIL(desk.loop, !shown.window->suggestions()->counting());

        const std::vector<twa::Suggestion>& suggestions = shown.window->suggestions()->all();

        SAME(suggestions.size(), std::size_t{1});

        if (suggestions.size() == 1) {
            SAME(suggestions.front().key, std::string{"album:Kult/Spokojnie (1988)"});
            OUGHT(suggestions.front().album.has_value());

            if (suggestions.front().album) SAME(suggestions.front().album->tagged, (std::vector<std::pair<int, int>>{{1, 3}}));
        }

        OUGHT(std::find(chips.begin(), chips.end(), twa::said::review::twin("Wódka", "FLAC", "MP3")) != chips.end());
        OUGHT(scene.where(twa::said::review::kept_junk(twa::said::review::better_lossless())).has_value());
        OUGHT(scene.where(twa::said::review::to_trash(twa::said::review::copy())).has_value());
        OUGHT(scene.where("Wódka: ").has_value());

        scene.press(Key{static_cast<char32_t>(twa::said::intake::letters().at(static_cast<std::size_t>(twa::Settling::replace)))});
        shown.settle();

        SAME(shown.item("Spokojnie (1988)").twinning, twa::Settling::replace);
        OUGHT(shown.item("Spokojnie (1988)").chosen);

        scene.press(*Key::from_string("Ctrl+Enter"));
        shown.settle();

        OUGHT(!on_disk(desk, album + "/02 - Wódka.flac"));
        OUGHT(on_disk(desk, album + "/02 - Wódka.mp3"));
        OUGHT(on_disk(desk, album + "/01 - Hej.mp3"));
    }

    desk.write_file(album + "/02 - Wódka.flac", "fLaC");

    stock_reports(desk, "/Muzyka", twa::Holding::music, twa::Reports{true, true, true, true, false});

    Shown quiet{desk, scene, Path{"/Muzyka"}};

    OUGHT(quiet.review() != nullptr);

    if (quiet.intake == nullptr) return;

    OUGHT(!quiet.flawed("Spokojnie (1988)", Flaw::uneven));
    OUGHT(!quiet.flawed("Spokojnie (1988)", Flaw::twin));
    SAME(quiet.intake->trashed(), std::size_t{0});

    UNTIL(desk.loop, !quiet.window->suggestions()->counting());

    OUGHT(quiet.window->suggestions()->all().empty());
}

// A series in folders of the years its seasons came out, Nazwa (2016), (2020) and (2022): the
// review joins the later ones into the first, each season into its folder there, the folders left
// going; a remake, Inna (2019) beside Inna (2010), both with their first season, stays apart.
TRIAL("Reviewing: one series under the years of its seasons joined in the first") {
    Desk desk;
    Scene scene{{.screen = {150, 46}}};

    desk.make_folder("/Filmy");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, twa::Library{}));

    for (const auto& [year, season] : std::vector<std::pair<std::string, std::string>>{{"2016", "01"}, {"2016", "02"}, {"2020", "03"}, {"2022", "05"}}) {
        desk.make_folder("/Filmy/Nazwa (" + year + ")/Season " + season);

        for (const std::string episode : {"1", "2"})
            desk.write_file("/Filmy/Nazwa (" + year + ")/Season " + season + "/Nazwa S" + season + "E0" + episode + ".mkv", "Nazwa " + season + episode);
    }

    for (const std::string year : {"2010", "2019"}) {
        desk.make_folder("/Filmy/Inna (" + year + ")/Season 01");
        desk.write_file("/Filmy/Inna (" + year + ")/Season 01/Inna S01E01.mkv", "Inna " + year);
        desk.write_file("/Filmy/Inna (" + year + ")/Season 01/Inna S01E02.mkv", "Inna " + year + " 2");
    }

    Shown shown{desk, scene};

    if (shown.review() == nullptr) {
        OUGHT(false);

        return;
    }

    shown.settle();

    OUGHT(shown.item("Nazwa (2020)").known.target.starts_with("Nazwa (2016)/Season 03/Nazwa S03E0"));
    OUGHT(shown.item("Nazwa (2022)").known.target.starts_with("Nazwa (2016)/Season 05/Nazwa S05E0"));
    OUGHT(shown.flawed("Nazwa (2020)", Flaw::misplaced));
    OUGHT(!shown.flawed("Nazwa (2016)", Flaw::misplaced));
    OUGHT(!shown.flawed("Inna (2019)", Flaw::misplaced));
    OUGHT(!shown.flawed("Inna (2010)", Flaw::misplaced));

    scene.press(*Key::from_string("Ctrl+Enter"));
    shown.settle();

    for (const std::string season : {"01", "02", "03", "05"})
        for (const std::string episode : {"1", "2"}) OUGHT(on_disk(desk, "/Filmy/Nazwa (2016)/Season " + season + "/Nazwa S" + season + "E0" + episode + ".mkv"));

    OUGHT(!on_disk(desk, "/Filmy/Nazwa (2020)"));
    OUGHT(!on_disk(desk, "/Filmy/Nazwa (2022)"));
    OUGHT(on_disk(desk, "/Filmy/Inna (2019)/Season 01/Inna S01E01.mkv"));
}

// W12c fix. A series lies in two folders, one spelled with Polish letters and known by its
// tvshow.nfo, the other without them; a film's folder lacks the letters its movie.nfo has. The
// review sends the twin into the series' folder, its episodes named by the series; the episode both
// hold, the same bytes, goes into the library's trash, and the twin's folder goes. The film goes
// under the spelling of its description.
TRIAL("Reviewing: a series in two folders joined, a film spelled by its description") {
    Desk desk;
    Scene scene{{.screen = {150, 46}}};
    const std::string proper = "/Filmy/Ślepnąc od świateł (2018)";
    const std::string twin = "/Filmy/Slepnac od swiatel (2018)";

    desk.make_folder("/Filmy");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, twa::Library{}));
    desk.make_folder(proper + "/Season 01");
    desk.write_file(proper + "/tvshow.nfo", R"(<?xml version="1.0"?><tvshow><title>Ślepnąc od świateł</title><uniqueid type="tmdb">83941</uniqueid></tvshow>)");

    for (const std::string number : {"1", "2", "3"}) desk.write_file(proper + "/Season 01/Ślepnąc od świateł S01E0" + number + ".mkv", "episode " + number);

    desk.make_folder(twin + "/Season 01");

    for (const std::string number : {"4", "5"}) desk.write_file(twin + "/Season 01/Slepnac od swiatel S01E0" + number + ".mkv", "the twin's episode " + number);

    desk.write_file(twin + "/Season 01/Slepnac od swiatel S01E03.mkv", "episode 3");

    desk.make_folder("/Filmy/Zycie jest piekne (1997)");
    desk.write_file("/Filmy/Zycie jest piekne (1997)/Zycie jest piekne (1997).mkv", "life");
    desk.write_file("/Filmy/Zycie jest piekne (1997)/movie.nfo", R"(<?xml version="1.0"?><movie><title>Życie jest piękne</title><year>1997</year></movie>)");

    Shown shown{desk, scene};

    if (shown.review() == nullptr) {
        OUGHT(false);

        return;
    }

    shown.settle();

    const twa::Intake::Item& joining = shown.item("Slepnac od swiatel (2018)");

    OUGHT(joining.known.target.starts_with("Ślepnąc od świateł (2018)/Season 01/Ślepnąc od świateł S01E0"));
    OUGHT(shown.flawed("Slepnac od swiatel (2018)", Flaw::misplaced));
    OUGHT(joining.clash.has_value() && joining.clash->series);
    OUGHT(joining.chosen);
    OUGHT(!shown.flawed("Ślepnąc od świateł (2018)", Flaw::misplaced));
    SAME(shown.item("Zycie jest piekne (1997)").known.target, std::string{"Życie jest piękne (1997)/Życie jest piękne (1997).mkv"});
    OUGHT(shown.flawed("Zycie jest piekne (1997)", Flaw::misplaced));

    scene.press(*Key::from_string("Ctrl+Enter"));
    shown.settle();

    OUGHT(on_disk(desk, proper + "/Season 01/Ślepnąc od świateł S01E03.mkv"));
    OUGHT(on_disk(desk, proper + "/Season 01/Ślepnąc od świateł S01E04.mkv"));
    OUGHT(on_disk(desk, proper + "/Season 01/Ślepnąc od świateł S01E05.mkv"));
    OUGHT(!on_disk(desk, twin + "/Season 01/Slepnac od swiatel S01E04.mkv"));
    OUGHT(!on_disk(desk, twin));
    OUGHT(on_disk(desk, "/Filmy/Życie jest piękne (1997)/Życie jest piękne (1997).mkv"));
    OUGHT(!on_disk(desk, "/Filmy/Zycie jest piekne (1997)"));
}

// The head of the pane says "from" and "to" only before a place: a head of no item (the review
// still finding its items) says nothing.
TRIAL("Reviewing: the head of no item without its words") {
    Scene scene{{.screen = {60, 6}}};
    tal::Document document{scene.time()};
    twa::PaneHead& head = document.children().add<twa::PaneHead>();

    scene.show(document);
    head.show({}, {}, {}, {});
    scene.wait(0ms);

    OUGHT(!scene.where(twa::said::intake::whence()).has_value());
    OUGHT(!scene.where(twa::said::intake::whither()).has_value());

    head.show("Heat (1995)", {}, "Heat/", "Heat (1995)/");
    scene.wait(0ms);

    OUGHT(scene.where(twa::said::intake::whence() + " Heat/").has_value());
    OUGHT(scene.where(twa::said::intake::whither() + "   Heat (1995)/").has_value());
}

// A film lies in two folders: under its original title and under its Polish one, both described
// by the same movie.nfo. The review titles the Polish folder by the library's rule (the original
// title, from the description): it meets the film there, the copies to be compared. Titled in twa's
// language, the original folder goes under the Polish title instead.
TRIAL("Reviewing: one film in two folders, titled by the library's rule") {
    for (const twa::Titling titling : {twa::Titling::original_latin, twa::Titling::own}) {
        Desk desk;
        Scene scene{{.screen = {150, 46}}};
        const std::string original = "/Filmy/Once Upon a Time in America (1984)";
        const std::string polish = "/Filmy/Dawno temu w Ameryce (1984)";
        const std::string told =
            R"(<?xml version="1.0"?><movie><title>Dawno temu w Ameryce</title><originaltitle>Once Upon a Time in America</originaltitle><year>1984</year><uniqueid type="imdb">tt0087843</uniqueid></movie>)";
        twa::Library library;

        library.titling = titling;
        desk.make_folder("/Filmy");
        tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, library));
        desk.make_folder(original);
        desk.write_file(original + "/Once Upon a Time in America (1984).mkv", "the original");
        desk.write_file(original + "/movie.nfo", told);
        desk.make_folder(polish);
        desk.write_file(polish + "/Dawno temu w Ameryce (1984).mkv", "the polish one");
        desk.write_file(polish + "/movie.nfo", told);

        Shown shown{desk, scene};

        if (shown.review() == nullptr) {
            OUGHT(false);

            return;
        }

        shown.settle();

        const bool latin = titling == twa::Titling::original_latin;
        const std::string moving = latin ? "Dawno temu w Ameryce (1984)" : "Once Upon a Time in America (1984)";
        const std::string staying = latin ? "Once Upon a Time in America (1984)" : "Dawno temu w Ameryce (1984)";
        const twa::Intake::Item& retitled = shown.item(moving);

        SAME(retitled.known.target, staying + "/" + staying + ".mkv");
        OUGHT(shown.flawed(moving, Flaw::misplaced));
        OUGHT(retitled.clash.has_value());
        OUGHT(!shown.flawed(staying, Flaw::misplaced));
    }
}

// Under review, ← folds the group of the row under the cursor, which goes to its heading, and →
// unfolds it; Ctrl+← folds every group and Ctrl+→ unfolds them all, the library keeping what is
// folded; a click on ▾ or ▸ of a heading folds and unfolds it. Over a heading the pane says the
// group with how many it holds and the keys.
TRIAL("Reviewing: groups folded by the arrows, all at once and by a click") {
    Desk desk;
    Scene scene{{.screen = {150, 46}}};

    stock_library(desk);

    Shown shown{desk, scene};
    twa::IntakeForm* window = shown.review();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    const auto heading = [&window](const std::string& group) {
        for (std::size_t at = 0; at < window->lines().size(); ++at)
            if (window->lines()[at].kind == twa::IntakeForm::Line::Kind::group && window->lines()[at].group == group) return at;

        return window->lines().size();
    };
    const auto items_of = [&window](const std::string& group) {
        std::size_t made = 0;
        bool in = false;

        for (const twa::IntakeForm::Line& one : window->lines()) {
            if (one.kind == twa::IntakeForm::Line::Kind::group) in = one.group == group;
            else if (in) ++made;
        }

        return made;
    };
    const auto folded = [&desk] { return tal::wait(desk.loop, twa::shelf_at(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"})).library.folded; };
    const std::string fix = window->lines().front().group;

    OUGHT(items_of(fix) > 0);

    window->list().focus();
    window->list().current = heading(fix) + 1;
    shown.settle();
    scene.press(tal::Key{tal::Code::left});
    shown.settle();

    SAME(items_of(fix), std::size_t{0});
    SAME(*window->list().current, heading(fix));
    SAME(folded(), std::vector<std::string>{fix});
    OUGHT(std::find(window->detail().begin(), window->detail().end(), twa::said::review::fold_one()) != window->detail().end());

    scene.press(tal::Key{tal::Code::right});
    shown.settle();

    OUGHT(items_of(fix) > 0);
    OUGHT(folded().empty());

    scene.press(*tal::Key::from_string("Ctrl+Left"));
    shown.settle();

    for (const twa::IntakeForm::Line& one : window->lines()) OUGHT(one.kind == twa::IntakeForm::Line::Kind::group);

    SAME(folded().size(), window->lines().size());

    scene.press(*tal::Key::from_string("Ctrl+Right"));
    shown.settle();

    OUGHT(folded().empty());
    OUGHT(items_of(fix) > 0);

    const std::optional<tal::Spot> sign = scene.where("▾ " + twa::said::review::fix());

    OUGHT(sign.has_value());

    if (!sign) return;

    scene.click(*sign);
    shown.settle();

    SAME(items_of(fix), std::size_t{0});
    OUGHT(scene.where("▸ " + twa::said::review::fix()).has_value());
}

// A thousand films, known by their numbers, reviewed: the list is not built anew for every item
// weighed, only now and then while the review works (a pause of nine times what building it took),
// and whole once it is done.
TRIAL("Reviewing: a thousand items, the list built now and then while they are weighed") {
    Desk desk;
    Scene scene{{.screen = {150, 46}}};

    desk.make_folder("/Filmy");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, twa::Library{}));

    for (int at = 0; at < 1000; ++at) {
        const std::string title = "Film " + std::to_string(at) + " (" + std::to_string(1950 + at % 70) + ")";

        desk.make_folder("/Filmy/" + title);
        desk.write_file("/Filmy/" + title + "/" + title + ".mkv", "film");
        desk.write_file("/Filmy/" + title + "/movie.nfo", "<movie><title>Film " + std::to_string(at) + "</title><year>" + std::to_string(1950 + at % 70) + "</year><uniqueid type=\"imdb\">tt" +
                                                        std::to_string(1'000'000 + at) + "</uniqueid></movie>");
    }

    Shown shown{desk, scene};

    scene.press(*tal::Key::from_string("Alt+U"));
    shown.settle();

    auto* window = dynamic_cast<twa::IntakeForm*>(shown.layers->top());

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    tal::testing::wait_until(__FILE__, __LINE__, "never came: the review weighed", desk.loop, [&window] { return !window->intake()->recognizing() && !window->suggestions()->counting(); },
                         std::chrono::minutes{2});
    shown.settle();

    OUGHT(window->showings() < 300);

    std::size_t listed = 0;

    for (const twa::IntakeForm::Line& one : window->lines()) listed += one.kind == twa::IntakeForm::Line::Kind::item ? 1 : 0;

    SAME(listed, std::size_t{1000});
}
