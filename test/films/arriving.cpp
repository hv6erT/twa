#include <algorithm>
#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/clipboard.hpp"
#include "tal/controls.hpp"
#include "tal/desktop.hpp"
#include "tal/document.hpp"
#include "tal/elevation.hpp"
#include "tal/fs.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/scene.hpp"
#include "tal/text.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "countrynames.hpp"
#include "decisions.hpp"
#include "desk.hpp"
#include "folder.hpp"
#include "incoming.hpp"
#include "intake.hpp"
#include "intakeform.hpp"
#include "journal.hpp"
#include "library.hpp"
#include "measured.hpp"
#include "operations.hpp"
#include "options.hpp"
#include "pictures.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "seeking.hpp"
#include "seeksections.hpp"
#include "spinner.hpp"
#include "tidying.hpp"

// Films coming into a library: the releases of a film compared from many factors, the same bytes
// told by samples; entries pasted into a library weighed in the window of their coming in
// (recognized, with their targets and the files of their names, what stays out and why), carried
// in by the queue and taken back by the journal at once; a film or a series that is there already,
// settled in that window; a coming in stopped half way.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Mods;
using tal::Path;
using tal::testing::Scene;
using twa::Comparison;
using twa::Merit;
using twa::Release;
using twa::Settling;
using twa::Standing;
using twa::Bound;
using twa::Kept;
using twa::trial::Desk;
using twa::trial::spinner_first;

// The text of the file `where` on the disk of `desk`.
std::string text_at(Desk& desk, const std::string& where) { return tal::text::of(tal::wait(desk.loop, desk.memory->read(Path{where})).value()); }

// Whether `where` is on the disk of `desk`.
bool on_disk(Desk& desk, const std::string& where) {
    return tal::wait(desk.loop, desk.memory->look(Path{where})).has_value();
}

// A release of `wide` by `high` in `codec`, with `sounds` and `subtitles` by language, `minutes`
// long.
Release release(std::uint32_t wide, std::uint32_t high, std::string codec, std::vector<std::string> sounds = {}, std::vector<std::string> subtitles = {}, int minutes = 120) {
    Release made;

    made.wide = wide;
    made.high = high;
    made.codec = std::move(codec);
    made.sounds = std::move(sounds);
    made.subtitles = std::move(subtitles);
    made.length = std::chrono::minutes{minutes};

    return made;
}

// The library of films /Filmy and the folder /Oczekujące beside it, of what waits to come in: a
// loose film with its subtitles, a film in its folder with its poster, a film without a year.
void furnish(Desk& desk) {
    desk.make_folder("/Filmy/Alien (1979)");
    desk.write_file("/Filmy/Alien (1979)/Alien (1979).mkv", "a");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, twa::Library{}));
    desk.make_folder("/Oczekujące/Solaris.1972.DVD");
    desk.write_file("/Oczekujące/Diuna.2021.2160p.WEB-DL.mkv", "dddd");
    desk.write_file("/Oczekujące/Diuna.2021.2160p.WEB-DL.pl.srt", "1");
    desk.write_file("/Oczekujące/Solaris.1972.DVD/Solaris.1972.DVD.mkv", "ssss");
    desk.write_file("/Oczekujące/Solaris.1972.DVD/poster.jpg", "p");
    desk.write_file("/Oczekujące/Heat [1080p].mkv", "h");
}

// A screen over the disk of `desk` (through `files`), home at /Oczekujące, in two columns, the
// second showing /Filmy, shown on `scene`.
struct Shown {
    Shown(Desk& desk, Scene& scene, tal::Port<tal::fs::Files> files) : document(scene.time()), desk_(desk), scene_(scene) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<twa::Screen>(files, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes}, tal::Port<tal::Desktop>{desk.desktop},
                                               Path{"/Oczekujące"}, std::nullopt, twa::trial::settings_of(desk));
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        settle();
        screen->workspace().lay("cols2");

        for (twa::Pane* one : screen->workspace().panes())
            if (one->cards().empty()) (void)screen->workspace().add(std::make_shared<twa::FolderCard>(files, Path{"/Filmy"}), *one);

        settle();
    }

    // Settles the loop of the desk and then the scene, twice.
    void settle() const {
        QUIETED(desk_.loop);
        scene_.wait(0ms);
        QUIETED(desk_.loop);
        scene_.wait(0ms);
    }

    // The folder card shown in the pane numbered `number`.
    [[nodiscard]] twa::FolderCard& folder(std::size_t number) const { return dynamic_cast<twa::FolderCard&>(*screen->workspace().panes()[number - 1]->card()); }

    // The entries named `names` of /Oczekujące, cut (`cut`) or copied, pasted with Ctrl+V into the
    // folder of the second pane; the window of their coming in opens over the screen. A second goes
    // by, so that a click after it is no double click.
    void paste(std::vector<std::string> names, bool cut) const {
        tal::Handed held;

        for (const std::string& one : names) held.paths.push_back(Path{"/Oczekujące"} / one);

        held.how = cut ? tal::Handing::cut : tal::Handing::copy;
        desk_.clipboard->files = held;
        screen->workspace().activate(*screen->workspace().panes()[1]);
        scene_.press(Key{U'v', Mods{.ctrl = true}});
        settle();
        scene_.wait(1s);
    }

    // The window of what comes in, on top; none when there is none.
    [[nodiscard]] twa::IntakeForm* window() const { return top<twa::IntakeForm>(); }

    // The item of what comes in named `name`; the trial fails without one.
    [[nodiscard]] const twa::Intake::Item& item(const std::string& name) const {
        static const twa::Intake::Item none;
        const twa::IntakeForm* shown_now = window();

        OUGHT(shown_now != nullptr);

        if (shown_now == nullptr) return none;

        for (const twa::Intake::Item& one : shown_now->intake()->items())
            if (one.name == name) return one;

        OUGHT(false);

        return none;
    }

    // The index of the item of what comes in named `name`.
    [[nodiscard]] std::size_t index(const std::string& name) const {
        const twa::IntakeForm* shown_now = window();
        std::size_t at = 0;

        while (shown_now != nullptr && at < shown_now->intake()->items().size() && shown_now->intake()->items()[at].name != name) ++at;

        return at;
    }

    // The window on top of the screen, of the type `W`, or none.
    template <typename W>
    [[nodiscard]] W* top() const {
        return dynamic_cast<W*>(layers->top());
    }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<twa::Screen> screen;

private:
    Desk& desk_;
    Scene& scene_;
};

}

namespace {

// The key that answers a clash `how` in the window of what comes in, by the letters of the
// language.
Key answer(Settling how) { return Key{static_cast<char32_t>(twa::said::intake::letters().at(static_cast<std::size_t>(how)))}; }

}

// The languages as the streams and the names of subtitles say them; the tiers of pictures; one
// release against another, factor by factor: a better tier replaces, a worse one is skipped, HDR,
// the codec and the bitrate at one tier, the Polish sound and subtitles weigh, even ones both stay,
// a length apart is another version, the same bytes are thrown away when moving.
TRIAL("Arriving: releases compared from many factors") {
    SAME(twa::language_of("pol"), std::string{"pl"});
    SAME(twa::language_of("Polish"), std::string{"pl"});
    SAME(twa::language_of("eng"), std::string{"en"});
    SAME(twa::subtitle_language("Heat (1995).pl.srt"), std::string{"pl"});
    SAME(twa::subtitle_language("Heat (1995).srt"), std::string{});
    SAME(twa::resolution_tier(release(1920, 800, "h264")), 2);
    SAME(twa::resolution_tier(release(3840, 1600, "hevc")), 3);
    SAME(twa::resolution_tier(release(720, 576, "mpeg2")), 0);
    SAME(twa::resolution_tier(Release{}), -1);
    SAME(twa::resolution_said(release(1280, 536, "h264")), std::string{"720p"});
    SAME(twa::resolution_said(release(1800, 750, "h264")), std::string{"1080p"});

    const Comparison sharper = twa::compared(release(1920, 800, "h264"), release(1280, 536, "h264"), false, true);

    SAME(sharper.proposed, Settling::replace);
    SAME(sharper.better, std::vector<Merit>{Merit::resolution});

    const Comparison blurred = twa::compared(release(1280, 536, "h264"), release(1920, 800, "h264"), false, true);

    SAME(blurred.proposed, Settling::skip);
    SAME(blurred.worse, std::vector<Merit>{Merit::resolution});

    Release hdr = release(3840, 2160, "hevc");

    hdr.hdr = true;
    hdr.depth = 10;

    const Comparison brighter = twa::compared(hdr, release(3840, 2160, "hevc"), false, false);

    SAME(brighter.better, (std::vector<Merit>{Merit::hdr}));
    SAME(brighter.proposed, Settling::replace);

    SAME(twa::compared(release(1920, 1080, "hevc"), release(1920, 1080, "h264"), false, false).better, std::vector<Merit>{Merit::codec});
    SAME(twa::compared(release(1920, 1080, "hevc"), release(1280, 720, "av1"), false, false).better, std::vector<Merit>{Merit::resolution});

    const Comparison wider = twa::compared(release(1920, 1080, "hevc"), release(3840, 2160, "h264"), false, false);

    SAME(wider.better, std::vector<Merit>{});
    SAME(wider.worse, std::vector<Merit>{Merit::resolution});

    const Comparison unmeasured = twa::compared(release(1920, 1080, "h264"), release(0, 0, "h264"), false, false);

    OUGHT(std::find(unmeasured.better.begin(), unmeasured.better.end(), Merit::resolution) == unmeasured.better.end());

    Release richer = release(1920, 1080, "h264");
    Release poorer = release(1920, 1080, "h264");

    richer.bitrate = 12000000;
    poorer.bitrate = 6000000;

    SAME(twa::compared(richer, poorer, false, false).better, std::vector<Merit>{Merit::bitrate});

    poorer.bitrate = 11000000;

    SAME(twa::compared(richer, poorer, false, false).proposed, Settling::both);

    const Comparison polish = twa::compared(release(1280, 720, "h264", {"pl", "en"}, {"pl"}), release(1920, 1080, "h264", {"en"}), false, false);

    SAME(polish.better, (std::vector<Merit>{Merit::polish_sound, Merit::polish_subtitles, Merit::sounds}));
    SAME(polish.worse, std::vector<Merit>{Merit::resolution});
    SAME(polish.score, 2);
    SAME(polish.proposed, Settling::replace);

    const Comparison cut = twa::compared(release(1920, 1080, "h264", {}, {}, 171), release(1280, 720, "h264", {}, {}, 155), false, false);

    OUGHT(cut.version);
    SAME(cut.proposed, Settling::both);
    SAME(twa::compared(release(1920, 1080, "h264", {}, {}, 122), release(1920, 1080, "h264", {}, {}, 120), false, false).version, false);
    SAME(twa::compared(Release{}, Release{}, true, true).proposed, Settling::discard);
    SAME(twa::compared(Release{}, Release{}, true, false).proposed, Settling::skip);
    OUGHT(twa::compared(Release{}, Release{}, true, false).same);
    SAME(twa::compared(Release{}, Release{}, false, false).proposed, Settling::both);

    twa::Clash clash;

    clash.coming = release(1920, 1080, "h264");
    clash.there = release(1280, 720, "h264");

    SAME(twa::version_label(clash, "Solaris.1972.1080p"), std::string{"1080p"});
    SAME(twa::version_label(clash, "Solaris (1972) - Director's Cut"), std::string{"Director's Cut"});
    SAME(twa::version_label(clash, "Solaris.1972.Directors.Cut.1080p"), std::string{"Director's Cut"});

    clash.there = release(1920, 1080, "hevc");

    SAME(twa::version_label(clash, "Solaris"), std::string{"2"});
}

// Two files hold the same bytes when their sizes and their samples (start, middle, end) agree; a
// byte apart in a sample, another size (even of samples alike) or a file that is not there is not
// the same; a small file is compared whole.
TRIAL("Arriving: the same bytes told by samples") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};
    std::string big(static_cast<std::size_t>(4 * twa::sample_bytes), 'x');

    desk.write_file("/a.mkv", big);
    desk.write_file("/b.mkv", big);

    OUGHT(tal::wait(desk.loop, twa::same_bytes(files, Path{"/a.mkv"}, Path{"/b.mkv"})));

    big[big.size() / 2] = 'y';
    desk.write_file("/c.mkv", big);

    OUGHT(!tal::wait(desk.loop, twa::same_bytes(files, Path{"/a.mkv"}, Path{"/c.mkv"})));

    big[big.size() / 2] = 'x';
    big[big.size() / 4] = 'y';
    desk.write_file("/d.mkv", big);

    OUGHT(tal::wait(desk.loop, twa::same_bytes(files, Path{"/a.mkv"}, Path{"/d.mkv"})));

    desk.write_file("/e.mkv", "small");
    desk.write_file("/f.mkv", "smalL");
    desk.write_file("/g.mkv", "small");

    OUGHT(!tal::wait(desk.loop, twa::same_bytes(files, Path{"/e.mkv"}, Path{"/f.mkv"})));
    OUGHT(tal::wait(desk.loop, twa::same_bytes(files, Path{"/e.mkv"}, Path{"/g.mkv"})));
    OUGHT(!tal::wait(desk.loop, twa::same_bytes(files, Path{"/e.mkv"}, Path{"/a.mkv"})));
    OUGHT(!tal::wait(desk.loop, twa::same_bytes(files, Path{"/e.mkv"}, Path{"/none.mkv"})));

    desk.write_file("/h.mkv", std::string(static_cast<std::size_t>(3 * twa::sample_bytes), 'x'));
    desk.write_file("/i.mkv", std::string(static_cast<std::size_t>(5 * twa::sample_bytes), 'x'));

    OUGHT(!tal::wait(desk.loop, twa::same_bytes(files, Path{"/h.mkv"}, Path{"/i.mkv"})));
}

// A film coming whose title is in the root of the library under another year is another film: no
// clash; under its own year it is the one there.
TRIAL("Arriving: a film of the same title and another year is no clash") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};

    furnish(desk);
    desk.write_file("/Filmy/Heat (1986).mkv", "old heat");

    tal::fs::Entry coming = tal::wait(desk.loop, desk.memory->look(Path{"/Oczekujące/Heat [1080p].mkv"})).value();
    twa::Recognized known{Standing::moving, {}, "Heat [1080p].mkv", "Heat (1995)/Heat (1995).mkv"};

    known.name.title = "Heat";
    known.name.year = 1995;

    OUGHT(!tal::wait(desk.loop, twa::clash_of(files, Path{"/Filmy"}, coming, known, false, 2026)).has_value());

    desk.write_file("/Filmy/Heat (1995).mkv", "heat");

    OUGHT(tal::wait(desk.loop, twa::clash_of(files, Path{"/Filmy"}, coming, known, false, 2026)).has_value());
}

// An episode coming into a series there clashes only with that same episode: another episode of its
// season, or the folder of the series in the root, is no clash (it would be put in as a second
// version, " - 2"); the same episode there is one.
TRIAL("Arriving: an episode clashes only with the same episode there") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};

    furnish(desk);
    desk.make_folder("/Filmy/Lalka (1978)/Season 01");
    desk.write_file("/Filmy/Lalka (1978)/Season 01/Lalka S01E03.avi", "three");
    desk.write_file("/Oczekujące/Lalka - odc.avi", "coming");

    tal::fs::Entry coming = tal::wait(desk.loop, desk.memory->look(Path{"/Oczekujące/Lalka - odc.avi"})).value();
    twa::Recognized known{Standing::moving, {}, "Lalka - odc.avi", "Lalka (1978)/Season 01/Lalka S01E06.avi"};

    known.name.title = "Lalka";
    known.name.year = 1978;
    known.name.season = 1;
    known.name.episode = 6;

    OUGHT(!tal::wait(desk.loop, twa::clash_of(files, Path{"/Filmy"}, coming, known, false, 2026)).has_value());

    known.target = "Lalka (1978)/Season 01/Lalka S01E03.avi";
    known.name.episode = 3;

    const std::optional<twa::Clash> met = tal::wait(desk.loop, twa::clash_of(files, Path{"/Filmy"}, coming, known, false, 2026));

    OUGHT(met.has_value() && met->present.same(Path{"/Filmy/Lalka (1978)/Season 01/Lalka S01E03.avi"}));
}

// Two items of one coming in that would go to one place stand to be decided, not chosen even by
// Space, each saying which item it meets; neither overwrites the other. Films whose titles end in
// a number after " - ", two or more of one title, are episodes of those numbers, to be decided; a
// single one stays a film. An episode whose name says no number is of a series, to be decided.
TRIAL("Arriving: two items of one place, numbered runs, episodes without numbers") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};

    furnish(desk);
    desk.make_folder("/Oczekujące/x");
    desk.make_folder("/Oczekujące/y");
    desk.write_file("/Oczekujące/x/Rejs (1970).mkv", "one");
    desk.write_file("/Oczekujące/y/Rejs (1970).mkv", "two");

    for (const char* one : {"Lalka - 05.avi", "Lalka - 06.avi", "Rambo - 2.avi", "Kariera Nikodema Dyzmy odc.avi"}) desk.write_file(std::string{"/Oczekujące/"} + one, one);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.paste({"x", "y", "Lalka - 05.avi", "Lalka - 06.avi", "Rambo - 2.avi", "Kariera Nikodema Dyzmy odc.avi"}, false);

    twa::IntakeForm* window = shown.window();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    const std::shared_ptr<twa::Intake> intake = window->intake();

    SAME(shown.item("x").known.target, std::string{"Rejs (1970)/Rejs (1970).mkv"});
    SAME(intake->twin(shown.index("x")), std::optional<std::size_t>{shown.index("y")});
    SAME(intake->twin(shown.index("y")), std::optional<std::size_t>{shown.index("x")});
    SAME(intake->bound(shown.index("x")), Bound::deciding);
    OUGHT(!shown.item("x").chosen && !shown.item("y").chosen);

    intake->toggle(shown.index("x"));

    OUGHT(!shown.item("x").chosen);

    window->point(shown.index("y"));
    scene.wait(0ms);

    OUGHT(scene.where(twa::said::intake::twin_chip()).has_value());

    const twa::Named fifth = shown.item("Lalka - 05.avi").found.name;

    SAME(fifth.title, std::string{"Lalka"});
    SAME(fifth.episode, std::optional<int>{5});
    SAME(shown.item("Lalka - 06.avi").found.name.episode, std::optional<int>{6});
    SAME(intake->bound(shown.index("Lalka - 06.avi")), Bound::deciding);
    SAME(intake->unnumbered(shown.index("Lalka - 05.avi")).size(), std::size_t{2});
    SAME(shown.item("Rambo - 2.avi").found.name.title, std::string{"Rambo - 2"});
    OUGHT(!shown.item("Rambo - 2.avi").found.name.serial());
    OUGHT(shown.item("Kariera Nikodema Dyzmy odc.avi").found.name.episodic);
    SAME(intake->bound(shown.index("Kariera Nikodema Dyzmy odc.avi")), Bound::deciding);
    SAME(intake->unnumbered(shown.index("Kariera Nikodema Dyzmy odc.avi")), std::vector<std::size_t>{shown.index("Kariera Nikodema Dyzmy odc.avi")});

    window->point(shown.index("Kariera Nikodema Dyzmy odc.avi"));
    scene.wait(0ms);

    OUGHT(scene.where(twa::said::intake::unnumbered_chip(1, "1")).has_value());
    OUGHT(scene.where(twa::said::intake::series_chip()).has_value());
}

// W8c. Films cut and pasted into the library: the window of their coming in instead of a move.
// The certain ones are in "Coming in", with their targets, chosen; the subtitles of a film's name
// go with it unasked, with no item of their own, a name too long cut in its middle; the one without
// a year waits to be decided, not chosen; the cursor steps over the groups; the foot counts what
// goes in. "Carry in 2" closes the window and puts one coming in into the queue: each film goes to
// its target with the files of its name named after it and the rest of its folder beside it, the
// folder it came from taken away. The foot of the screen says it went in, the journal keeps it as
// one record, and Ctrl+Z takes it all back.
TRIAL("Arriving: films pasted into a library, weighed in a window, carried in and taken back") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};

    furnish(desk);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.paste({"Diuna.2021.2160p.WEB-DL.mkv", "Diuna.2021.2160p.WEB-DL.pl.srt", "Solaris.1972.DVD", "Heat [1080p].mkv"}, true);

    twa::IntakeForm* window = shown.window();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    const twa::Intake& intake = *window->intake();

    OUGHT(!intake.recognizing());
    SAME(intake.items().size(), std::size_t{3});
    SAME(shown.item("Diuna.2021.2160p.WEB-DL.mkv").known.target, std::string{"Diuna (2021)/Diuna (2021).mkv"});
    OUGHT(shown.item("Diuna.2021.2160p.WEB-DL.mkv").chosen);
    OUGHT(!shown.item("Diuna.2021.2160p.WEB-DL.mkv").clash.has_value());
    SAME(intake.bound(shown.index("Diuna.2021.2160p.WEB-DL.mkv")), Bound::coming);
    SAME(shown.item("Solaris.1972.DVD").known.target, std::string{"Solaris (1972)/Solaris (1972).mkv"});
    SAME(intake.bound(shown.index("Heat [1080p].mkv")), Bound::deciding);
    OUGHT(!shown.item("Heat [1080p].mkv").chosen);
    SAME(intake.chosen(), std::size_t{2});
    OUGHT(scene.where(twa::said::intake::title("Filmy")).has_value());
    OUGHT(scene.where(twa::said::intake::from_moving("/Oczekujące")).has_value());
    OUGHT(scene.where("── " + twa::said::intake::coming() + " ──").has_value());
    OUGHT(scene.where("── " + twa::said::intake::deciding() + " ──").has_value());
    OUGHT(!scene.where("── " + twa::said::intake::out() + " ──").has_value());
    OUGHT(scene.where(twa::said::intake::go("2")).has_value());
    SAME(window->summary(), twa::said::intake::summary_moving("2", "0", "Oczekujące", "1", "0"));

    window->point(shown.index("Diuna.2021.2160p.WEB-DL.mkv"));
    shown.settle();
    scene.press(Key{Code::up});
    shown.settle();

    SAME(window->item(), std::optional<std::size_t>{shown.index("Diuna.2021.2160p.WEB-DL.mkv")});

    window->point(shown.index("Solaris.1972.DVD"));
    shown.settle();
    scene.press(Key{Code::down});
    shown.settle();

    SAME(window->item(), std::optional<std::size_t>{shown.index("Heat [1080p].mkv")});

    scene.press(Key{Code::up});
    shown.settle();

    SAME(window->item(), std::optional<std::size_t>{shown.index("Solaris.1972.DVD")});

    window->point(shown.index("Diuna.2021.2160p.WEB-DL.mkv"));
    shown.settle();

    OUGHT(std::find(window->detail().begin(), window->detail().end(), "✔ Diuna.2021.2160p.WEB-DL.mkv   → Diuna (2021).mkv") != window->detail().end());
    OUGHT(std::find(window->detail().begin(), window->detail().end(), "✔ Diuna.2021.21….WEB-DL.pl.srt  → Diuna (2021).pl.srt") != window->detail().end());
    OUGHT(on_disk(desk, "/Oczekujące/Diuna.2021.2160p.WEB-DL.mkv"));

    scene.click(*scene.where(twa::said::intake::go("2")));
    shown.settle();

    OUGHT(shown.window() == nullptr);
    SAME(text_at(desk, "/Filmy/Diuna (2021)/Diuna (2021).mkv"), std::string{"dddd"});
    OUGHT(on_disk(desk, "/Filmy/Diuna (2021)/Diuna (2021).pl.srt"));
    SAME(text_at(desk, "/Filmy/Solaris (1972)/Solaris (1972).mkv"), std::string{"ssss"});
    OUGHT(on_disk(desk, "/Filmy/Solaris (1972)/poster.jpg"));
    OUGHT(!on_disk(desk, "/Oczekujące/Diuna.2021.2160p.WEB-DL.mkv"));
    OUGHT(!on_disk(desk, "/Oczekujące/Solaris.1972.DVD"));
    OUGHT(on_disk(desk, "/Oczekujące/Heat [1080p].mkv"));
    OUGHT(scene.where(twa::said::intake::done("2")).has_value());
    SAME(shown.screen->journal().records().size(), std::size_t{1});
    OUGHT(shown.screen->journal().records()[0].act == twa::Journal::Act::shelve);
    SAME(shown.screen->journal().entry(0, 1).text, twa::said::journal::shelve(2, "2"));

    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settle();

    SAME(text_at(desk, "/Oczekujące/Diuna.2021.2160p.WEB-DL.mkv"), std::string{"dddd"});
    OUGHT(on_disk(desk, "/Oczekujące/Diuna.2021.2160p.WEB-DL.pl.srt"));
    SAME(text_at(desk, "/Oczekujące/Solaris.1972.DVD/Solaris.1972.DVD.mkv"), std::string{"ssss"});
    OUGHT(on_disk(desk, "/Oczekujące/Solaris.1972.DVD/poster.jpg"));
    OUGHT(!on_disk(desk, "/Filmy/Diuna (2021)"));
    OUGHT(!on_disk(desk, "/Filmy/Solaris (1972)"));
}

// The folder of twa itself, chosen among the films of another library, does not come in and is not
// waited for; alone, it opens no window and the foot of the screen says why.
TRIAL("Arriving: the folder of twa stays out") {
    Desk desk;

    furnish(desk);
    desk.make_folder("/Oczekujące/.twa/trash");
    desk.make_folder("/Oczekujące/.twa-stara/trash");

    Scene scene{{.screen = {140, 40}}};
    const Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.paste({".twa", ".twa-stara", "Solaris.1972.DVD"}, false);
    OUGHT(shown.window() != nullptr);

    if (shown.window() == nullptr) return;

    SAME(shown.window()->intake()->items().size(), std::size_t{1});
    SAME(shown.item("Solaris.1972.DVD").known.target, std::string{"Solaris (1972)/Solaris (1972).mkv"});
    OUGHT(!shown.window()->intake()->recognizing());
    scene.press(*Key::from_string("Esc"));
    shown.settle();
    OUGHT(shown.window() == nullptr);

    shown.paste({".twa"}, false);
    OUGHT(shown.window() == nullptr);
    OUGHT(scene.where(twa::said::library::den_stays()).has_value());
    OUGHT(tal::wait(desk.loop, desk.memory->look(Path{"/Filmy/.twa/library.json"})).has_value());
}

// W8s: the poster of an item read off a slow disk in the window: its frame empty at first, then a
// spinner over "loading…"; a poster that is no picture then says "unreadable cover", and an item
// whose poster was read before shows it at once.
TRIAL("Arriving: a poster loads in its frame in the window, then says it cannot be read") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};

    furnish(desk);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.slow}};

    shown.paste({"Diuna.2021.2160p.WEB-DL.mkv", "Diuna.2021.2160p.WEB-DL.pl.srt", "Solaris.1972.DVD", "Heat [1080p].mkv"}, true);

    twa::IntakeForm* window = shown.window();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    desk.slow->held_files = {Path{"/Oczekujące/Solaris.1972.DVD/poster.jpg"}.text()};
    window->point(shown.index("Solaris.1972.DVD"));
    shown.settle();

    const std::string unreadable = twa::said::item::unreadable_cover();
    const auto broken = [&] { return scene.where(unreadable.substr(0, unreadable.find(' '))).has_value(); };

    OUGHT(desk.slow->waiting() > 0);
    OUGHT(window->picture().loading() && window->picture().framed());
    OUGHT(!scene.where(twa::said::item::loading_cover()).has_value() && !scene.where(twa::said::item::no_cover()).has_value());

    scene.wait(300ms);

    OUGHT(scene.where(twa::said::item::loading_cover()).has_value());

    desk.slow->held_files.clear();
    desk.slow->release();
    shown.settle();

    OUGHT(!window->picture().loading() && window->picture().failed());
    OUGHT(!scene.where(twa::said::item::loading_cover()).has_value() && broken());

    window->point(shown.index("Heat [1080p].mkv"));
    shown.settle();
    window->point(shown.index("Solaris.1972.DVD"));
    shown.settle();

    OUGHT(!window->picture().loading() && broken());
}

// W8c. Copied in: Enter on the film without a year goes to its search in the pane (W9b), and Alt+R
// there asks its name in the pane in place of the search (W9e); a title without a year is refused
// there, the pane saying what it wants, and one with a year names the film, chosen, the focus back
// on the list, which stays where it was (the film decided goes up among those coming in, the cursor
// on the last row, now Diuna's), and it goes in under it (Ctrl+Enter); the copy keeps what it came
// from. Esc closes the window and nothing moves. Entries from inside the library move as they
// always did, without a window. A film the disk knows nothing of waits, not chosen, until Space
// turns it in.
TRIAL("Arriving: copied in, a title given in the window, from inside the library as before") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};

    furnish(desk);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.paste({"Heat [1080p].mkv", "Diuna.2021.2160p.WEB-DL.mkv"}, false);

    twa::IntakeForm* window = shown.window();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    SAME(window->intake()->items().size(), std::size_t{2});
    OUGHT(scene.where(twa::said::intake::from_copying("/Oczekujące")).has_value());

    window->point(shown.index("Heat [1080p].mkv"));
    shown.settle();
    scene.press(Key{Code::enter});
    shown.settle();

    OUGHT(window->pane().seeking() != nullptr);

    scene.press(*tal::Key::from_string("Alt+R"));
    shown.settle();

    OUGHT(window->pane().naming());

    tal::Field& named = window->pane().manual().field();

    SAME(shown.document.focused(), static_cast<tal::Node*>(&named));

    named.text = std::string{"Heat"};
    scene.press(Key{Code::enter});
    shown.settle();

    OUGHT(window->pane().naming());
    SAME(*window->pane().manual().note().text, twa::said::search::manual_unparsed());

    named.text = std::string{"Heat (1995)"};
    scene.press(Key{Code::enter});
    shown.settle();

    OUGHT(!window->pane().naming());
    SAME(shown.document.focused(), static_cast<tal::Node*>(&window->list()));
    OUGHT(shown.top<twa::IntakeForm>() == window);
    SAME(shown.item("Heat [1080p].mkv").known.target, std::string{"Heat (1995)/Heat (1995).mkv"});
    OUGHT(shown.item("Heat [1080p].mkv").chosen && shown.item("Heat [1080p].mkv").manual);
    SAME(window->item(), std::optional<std::size_t>{shown.index("Diuna.2021.2160p.WEB-DL.mkv")});

    scene.press(*tal::Key::from_string("Ctrl+Enter"));
    shown.settle();

    OUGHT(shown.window() == nullptr);
    SAME(text_at(desk, "/Filmy/Heat (1995)/Heat (1995).mkv"), std::string{"h"});
    OUGHT(on_disk(desk, "/Oczekujące/Heat [1080p].mkv"));
    OUGHT(on_disk(desk, "/Filmy/Diuna (2021)/Diuna (2021).mkv"));
    OUGHT(on_disk(desk, "/Filmy/Diuna (2021)/Diuna (2021).pl.srt"));
    OUGHT(on_disk(desk, "/Oczekujące/Diuna.2021.2160p.WEB-DL.pl.srt"));

    const std::size_t queued = shown.screen->operations().all().size();

    OUGHT(scene.where(twa::said::intake::done("2")).has_value());

    shown.paste({"Solaris.1972.DVD"}, false);

    OUGHT(shown.window() != nullptr);
    OUGHT(!scene.where(twa::said::intake::done("2")).has_value());

    scene.press(Key{Code::escape});
    shown.settle();

    OUGHT(shown.window() == nullptr);
    SAME(shown.screen->operations().all().size(), queued);
    OUGHT(!on_disk(desk, "/Filmy/Solaris (1972)"));

    const std::size_t cards = shown.screen->workspace().cards().size();

    desk.clipboard->files = tal::Handed{{Path{"/Filmy/Heat (1995)"}}, tal::Handing::cut};
    shown.screen->workspace().activate(*shown.screen->workspace().panes()[1]);
    shown.folder(2).go(Path{"/Filmy/Alien (1979)"});
    shown.settle();
    scene.press(Key{U'v', Mods{.ctrl = true}});
    shown.settle();

    OUGHT(shown.window() == nullptr);
    SAME(shown.screen->workspace().cards().size(), cards);
    OUGHT(on_disk(desk, "/Filmy/Alien (1979)/Heat (1995)/Heat (1995).mkv"));

    desk.write_file("/Oczekujące/VID_2024_wesele.mp4", "v");
    shown.folder(2).go(Path{"/Filmy"});
    shown.settle();
    shown.paste({"VID_2024_wesele.mp4"}, false);
    window = shown.window();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    SAME(shown.item("VID_2024_wesele.mp4").known.standing, Standing::unknown);
    SAME(window->intake()->bound(0), Bound::deciding);
    OUGHT(!shown.item("VID_2024_wesele.mp4").chosen);
    const std::vector<std::string> chips = window->pane().head().chips();

    OUGHT(std::find(chips.begin(), chips.end(), twa::said::intake::unknown_chip()) != chips.end());
    SAME(window->pane().head().whither(), std::string{"—"});

    scene.press(*tal::Key::from_string("Space"));
    shown.settle();

    OUGHT(shown.item("VID_2024_wesele.mp4").chosen);
    OUGHT(scene.where(twa::said::intake::go("1")).has_value());
}

// W8c. A film coming in where it is already: in "Already there", compared side by side with what is
// better, and settled as proposed (two releases that cannot be told apart both stay); Z in the
// window (its letter) replaces it, the one there going to the library's trash, and Ctrl+Z brings it
// back; as proposed, both stay under a second name; the same bytes copied in are skipped, not
// chosen, "keep both" turning them in, "skip" leaving them out again and Space turning them in as
// both; moved in they are thrown away. A series there already
// gets only the episodes it misses.
TRIAL("Arriving: a film or a series already there, settled in the window") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};

    furnish(desk);
    desk.make_folder("/Filmy/Solaris (1972)");
    desk.write_file("/Filmy/Solaris (1972)/Solaris (1972).mkv", "old");
    desk.write_file("/Oczekujące/Solaris.1972.1080p.mkv", "new release");

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.paste({"Solaris.1972.1080p.mkv"}, true);

    twa::IntakeForm* window = shown.window();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    const twa::Intake::Item& coming = shown.item("Solaris.1972.1080p.mkv");

    OUGHT(coming.clash.has_value());

    if (!coming.clash) return;

    SAME(coming.clash->present.text(), Path{"/Filmy/Solaris (1972)/Solaris (1972).mkv"}.text());
    SAME(coming.clash->settling, Settling::both);
    SAME(window->intake()->bound(0), Bound::clash);
    OUGHT(scene.where("── " + twa::said::intake::clashing() + " ──").has_value());
    const std::vector<std::string> chips = window->pane().head().chips();

    OUGHT(std::find(chips.begin(), chips.end(), twa::said::intake::clash_chip()) != chips.end());
    SAME(window->pane().head().whither(), std::string{"Solaris (1972)/Solaris (1972).mkv"});
    OUGHT(scene.where(twa::said::intake::there_column()).has_value());
    OUGHT(std::find(window->detail().begin(), window->detail().end(), twa::said::intake::now_settled(twa::settling_said(Settling::both, false))) != window->detail().end());

    scene.press(answer(Settling::replace));
    shown.settle();

    SAME(shown.item("Solaris.1972.1080p.mkv").clash->settling, Settling::replace);
    OUGHT(shown.item("Solaris.1972.1080p.mkv").chosen);
    OUGHT(std::find(window->detail().begin(), window->detail().end(), "✔ Solaris.1972.1080p.mkv  → Solaris (1972).mkv") != window->detail().end());

    scene.click(*scene.where(twa::said::intake::go("1")));
    shown.settle();

    SAME(text_at(desk, "/Filmy/Solaris (1972)/Solaris (1972).mkv"), std::string{"new release"});

    const std::vector<tal::fs::Entry> trash = tal::wait(desk.loop, desk.memory->list(twa::library_trash(Path{"/Filmy"})));

    SAME(trash.size(), std::size_t{1});
    SAME(text_at(desk, trash.front().where.text()), std::string{"old"});

    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settle();

    SAME(text_at(desk, "/Filmy/Solaris (1972)/Solaris (1972).mkv"), std::string{"old"});
    SAME(text_at(desk, "/Oczekujące/Solaris.1972.1080p.mkv"), std::string{"new release"});

    shown.paste({"Solaris.1972.1080p.mkv"}, false);
    scene.click(*scene.where(twa::said::intake::go("1")));
    shown.settle();

    SAME(text_at(desk, "/Filmy/Solaris (1972)/Solaris (1972) - 2.mkv"), std::string{"new release"});
    SAME(text_at(desk, "/Filmy/Solaris (1972)/Solaris (1972).mkv"), std::string{"old"});

    desk.write_file("/Oczekujące/Alien.1979.mkv", "a");
    shown.paste({"Alien.1979.mkv"}, false);

    SAME(shown.item("Alien.1979.mkv").clash->settling, Settling::skip);
    OUGHT(!shown.item("Alien.1979.mkv").chosen);
    OUGHT(scene.where(twa::said::intake::go("0")).has_value());
    OUGHT(!shown.window()->go().enabled());

    scene.press(answer(Settling::both));
    shown.settle();

    SAME(shown.item("Alien.1979.mkv").clash->settling, Settling::both);
    OUGHT(shown.item("Alien.1979.mkv").chosen);

    scene.press(answer(Settling::skip));
    shown.settle();

    OUGHT(!shown.item("Alien.1979.mkv").chosen);
    OUGHT(std::find(shown.window()->detail().begin(), shown.window()->detail().end(), "– Alien.1979.mkv  " + twa::said::intake::stays("Oczekujące", twa::said::incoming::settle_skip())) !=
          shown.window()->detail().end());

    scene.press(*tal::Key::from_string("Space"));
    shown.settle();

    OUGHT(shown.item("Alien.1979.mkv").chosen);
    SAME(shown.item("Alien.1979.mkv").clash->settling, Settling::both);

    scene.press(Key{Code::escape});
    shown.settle();
    shown.paste({"Alien.1979.mkv"}, true);

    OUGHT(shown.item("Alien.1979.mkv").clash.has_value() && shown.item("Alien.1979.mkv").clash->comparison.same);
    SAME(shown.item("Alien.1979.mkv").clash->settling, Settling::discard);

    scene.click(*scene.where(twa::said::intake::go("1")));
    shown.settle();

    OUGHT(!on_disk(desk, "/Oczekujące/Alien.1979.mkv"));
    SAME(text_at(desk, "/Filmy/Alien (1979)/Alien (1979).mkv"), std::string{"a"});

    desk.make_folder("/Filmy/Poirot (1989)/Season 01");
    desk.write_file("/Filmy/Poirot (1989)/Season 01/Poirot S01E01 - The Adventure of the Clapham Cook.mkv", "1");
    desk.make_folder("/Oczekujące/Poirot (1989)/Season 01");
    desk.write_file("/Oczekujące/Poirot (1989)/Season 01/Poirot (1989) S01E01 - The Adventure of the Clapham Cook.mkv", "1");
    desk.write_file("/Oczekujące/Poirot (1989)/Season 01/Poirot (1989) S01E02 - Murder in the Mews.mkv", "2");
    desk.write_file("/Oczekujące/Poirot (1989)/Season 01/Poirot (1989) S01E02 - Murder in the Mews.pl.srt", "s");
    shown.paste({"Poirot (1989)"}, true);

    const twa::Intake::Item& series = shown.item("Poirot (1989)");

    OUGHT(series.clash.has_value() && series.clash->series);

    if (!series.clash) return;

    SAME(series.clash->episodes_there, std::size_t{1});
    SAME(series.clash->episodes_coming, std::size_t{2});
    SAME(series.clash->episodes_both, std::size_t{1});
    OUGHT(scene.where(twa::said::incoming::answer_add()).has_value());

    scene.click(*scene.where(twa::said::intake::go("1")));
    shown.settle();

    OUGHT(on_disk(desk, "/Filmy/Poirot (1989)/Season 01/Poirot S01E02 - Murder in the Mews.mkv"));
    OUGHT(on_disk(desk, "/Filmy/Poirot (1989)/Season 01/Poirot S01E02 - Murder in the Mews.pl.srt"));
    OUGHT(on_disk(desk, "/Oczekujące/Poirot (1989)/Season 01/Poirot (1989) S01E01 - The Adventure of the Clapham Cook.mkv"));
}

// A coming in stopped half way, while the disk holds a step (the disk let on a step at a time
// until the first film is in): what was done stays and is in the journal, and Ctrl+Z takes back
// that much.
TRIAL("Arriving: stopped half way, what was done is in the journal") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};

    furnish(desk);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.slow}};

    shown.paste({"Diuna.2021.2160p.WEB-DL.mkv", "Solaris.1972.DVD"}, true);

    OUGHT(shown.window() != nullptr);

    desk.slow->freeze();
    scene.click(*scene.where(twa::said::intake::go("2")));
    shown.settle();

    OUGHT(desk.slow->stalled() > 0);
    OUGHT(scene.where(twa::described(*shown.screen->operations().all().back())).has_value());

    for (int turns = 0; turns < 40 && !on_disk(desk, "/Filmy/Diuna (2021)/Diuna (2021).mkv"); ++turns) {
        desk.slow->thaw();
        desk.slow->freeze();
        shown.settle();
    }

    const std::shared_ptr<twa::Operation> going = shown.screen->operations().all().back();

    OUGHT(!going->finished());

    going->cancel();
    desk.slow->thaw();
    shown.settle();

    OUGHT(scene.where(twa::said::intake::stopped(twa::staged(twa::Stage::cancelled))).has_value());

    OUGHT(on_disk(desk, "/Filmy/Diuna (2021)/Diuna (2021).mkv"));
    OUGHT(!on_disk(desk, "/Filmy/Solaris (1972)/Solaris (1972).mkv"));
    SAME(shown.screen->journal().records().size(), std::size_t{1});

    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settle();

    OUGHT(on_disk(desk, "/Oczekujące/Diuna.2021.2160p.WEB-DL.mkv"));
    OUGHT(!on_disk(desk, "/Filmy/Diuna (2021)"));
}

namespace {

// A coming in of Diuna into /Filmy of `desk`, moved, through `files`: its folder made, the film
// and its subtitles placed under their names.
twa::Operation::Shelving diuna_coming(Desk& desk, const tal::Port<tal::fs::Files>& files) {
    twa::Operation::Shelving made;

    made.before.push_back(twa::Operation::Trace{twa::Operation::Deed::made, {}, Path{"/Filmy/Diuna (2021)"}, {}, {}, {}});
    made.placings.push_back(twa::Operation::Placing{tal::wait(desk.loop, files->look(Path{"/Oczekujące/Diuna.2021.2160p.WEB-DL.mkv"})).value(), Path{"/Filmy/Diuna (2021)/Diuna (2021).mkv"}});
    made.placings.push_back(twa::Operation::Placing{tal::wait(desk.loop, files->look(Path{"/Oczekujące/Diuna.2021.2160p.WEB-DL.pl.srt"})).value(), Path{"/Filmy/Diuna (2021)/Diuna (2021).pl.srt"}});
    made.library = "Filmy";
    made.root = Path{"/Filmy"};

    return made;
}

// Starts the coming in of Diuna on a queue over the slow disk of `desk` and cuts it short, as a
// power cut would, once the film is in: the disk let on a step at a time, then the queue gone with
// the subtitles still to come.
void cut_short(Desk& desk) {
    const tal::Port<tal::fs::Files> files{desk.slow};
    auto queue = std::make_shared<twa::Operations>();

    desk.slow->freeze();
    (void)queue->shelve(twa::Operation::Kind::move, files, diuna_coming(desk, files));

    for (int turns = 0; turns < 40 && !on_disk(desk, "/Filmy/Diuna (2021)/Diuna (2021).mkv"); ++turns) {
        desk.slow->thaw();
        desk.slow->freeze();
        QUIETED(desk.loop);
    }

    queue.reset();
    desk.slow->thaw();
    QUIETED(desk.loop);
}

}

// A coming in that throws the film there was into the trash, cut short past it: the log keeps where
// the trash keeps the film, so that taking the coming in back brings it back. One given up at a
// clash, by the answer, leaves no log: there is nothing to finish.
TRIAL("Arriving: cut short past the trash, taken back with the film there was") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.slow};

    furnish(desk);
    desk.make_folder("/Filmy/Diuna (2021)");
    desk.write_file("/Filmy/Diuna (2021)/Diuna (2021).mkv", "stary");

    twa::Operation::Shelving coming = diuna_coming(desk, files);

    coming.before = {twa::Operation::Trace{twa::Operation::Deed::trashed, Path{"/Filmy/Diuna (2021)/Diuna (2021).mkv"}, {}, {}, {}, {}}};

    auto queue = std::make_shared<twa::Operations>();

    desk.slow->freeze();
    (void)queue->shelve(twa::Operation::Kind::move, files, coming);

    const auto arrived = [&desk] {
        const std::optional<tal::Bytes> got = tal::wait(desk.loop, desk.memory->read(Path{"/Filmy/Diuna (2021)/Diuna (2021).mkv"}));

        return got && tal::text::of(*got) == "dddd";
    };

    for (int turns = 0; turns < 40 && !arrived(); ++turns) {
        desk.slow->thaw();
        desk.slow->freeze();
        QUIETED(desk.loop);
    }

    queue.reset();
    desk.slow->thaw();
    QUIETED(desk.loop);

    const std::optional<twa::TidyLog> log = tal::wait(desk.loop, twa::pending_tidy(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}));

    OUGHT(log.has_value());

    if (!log) return;

    SAME(log->steps.front().deed, twa::TidyStep::Deed::trash);
    OUGHT(log->steps.front().done && !log->steps.front().to.empty());

    tal::wait(desk.loop, twa::take_back_steps(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, std::make_shared<twa::TidyLog>(*log)));

    SAME(tal::text::of(tal::wait(desk.loop, desk.memory->read(Path{"/Filmy/Diuna (2021)/Diuna (2021).mkv"})).value()), std::string{"stary"});
    OUGHT(on_disk(desk, "/Oczekujące/Diuna.2021.2160p.WEB-DL.mkv"));

    twa::Operation::Shelving onto = diuna_coming(desk, tal::Port<tal::fs::Files>{desk.memory});

    onto.before.clear();
    onto.placings.resize(1);
    onto.placings.front().to = Path{"/Filmy/Alien (1979)/Alien (1979).mkv"};

    auto again = std::make_shared<twa::Operations>();
    const std::shared_ptr<twa::Operation> clashing = again->shelve(twa::Operation::Kind::move, tal::Port<tal::fs::Files>{desk.memory}, onto);

    UNTIL(desk.loop, clashing->question().has_value());
    clashing->answer(twa::Answer::abort);
    QUIETED(desk.loop);

    OUGHT(clashing->finished());
    OUGHT(!tal::wait(desk.loop, twa::pending_tidy(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"})).has_value());
}

// A coming in into a library keeps a log of its steps there: cut short, the log says how far it
// went; the folder card of the library says it stopped, "Finish" carries in the rest and the
// journal gets it, the log gone; cut short again, "Undo" takes back what was done. A coming in
// that ends leaves no log.
TRIAL("Arriving: cut short, finished or taken back from the library") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};
    const tal::Port<tal::fs::Files> files{desk.memory};

    furnish(desk);
    cut_short(desk);

    const std::optional<twa::TidyLog> log = tal::wait(desk.loop, twa::pending_tidy(files, Path{"/Filmy"}));

    OUGHT(log.has_value() && log->shelving);

    if (!log) return;

    SAME(log->steps.size(), std::size_t{3});
    OUGHT(log->steps[1].done || log->steps[1].doing);
    OUGHT(!log->steps[2].done);

    Shown shown{desk, scene, files};

    OUGHT(shown.folder(2).interrupted() != nullptr && shown.folder(2).interrupted()->shelving);
    OUGHT(scene.where(twa::said::incoming::interrupted(tal::text::date(log->when, tal::text::Style::stamp), std::to_string(log->done()), "3", log->trouble).substr(0, 24)).has_value());
    OUGHT(scene.where(twa::said::tidy::finish(std::to_string(3 - log->done()))).has_value());

    scene.click(*scene.where(twa::said::tidy::finish(std::to_string(3 - log->done()))));
    shown.settle();

    OUGHT(on_disk(desk, "/Filmy/Diuna (2021)/Diuna (2021).pl.srt"));
    OUGHT(!on_disk(desk, "/Oczekujące/Diuna.2021.2160p.WEB-DL.pl.srt"));
    OUGHT(!tal::wait(desk.loop, twa::pending_tidy(files, Path{"/Filmy"})).has_value());
    SAME(std::string{twa::act_name(shown.screen->journal().records().back().act)}, std::string{"shelve"});

    tal::wait(desk.loop, files->move(Path{"/Filmy/Diuna (2021)/Diuna (2021).mkv"}, Path{"/Oczekujące/Diuna.2021.2160p.WEB-DL.mkv"}));
    tal::wait(desk.loop, files->move(Path{"/Filmy/Diuna (2021)/Diuna (2021).pl.srt"}, Path{"/Oczekujące/Diuna.2021.2160p.WEB-DL.pl.srt"}));
    desk.remove("/Filmy/Diuna (2021)");
    cut_short(desk);
    shown.folder(2).refresh();
    shown.settle();
    scene.wait(1s);

    const std::optional<twa::TidyLog> again = tal::wait(desk.loop, twa::pending_tidy(files, Path{"/Filmy"}));

    OUGHT(again.has_value());

    if (!again) return;

    scene.click(*scene.where(twa::said::tidy::take_back(std::to_string(again->done()))));
    shown.settle();

    OUGHT(on_disk(desk, "/Oczekujące/Diuna.2021.2160p.WEB-DL.mkv"));
    OUGHT(!on_disk(desk, "/Filmy/Diuna (2021)"));
    OUGHT(!tal::wait(desk.loop, twa::pending_tidy(files, Path{"/Filmy"})).has_value());

    const tal::Port<tal::fs::Files> through{desk.memory};
    auto queue = std::make_shared<twa::Operations>();

    (void)queue->shelve(twa::Operation::Kind::move, through, diuna_coming(desk, through));
    QUIETED(desk.loop);

    OUGHT(on_disk(desk, "/Filmy/Diuna (2021)/Diuna (2021).pl.srt"));
    OUGHT(!tal::wait(desk.loop, twa::pending_tidy(files, Path{"/Filmy"})).has_value());
}

// W8a. While a coming in goes on in the queue, its log in the library is not one that stopped: the
// folder card of the library, read again while the queue asks about a clash, says nothing of it;
// the coming in stopped, the card reads its folder again and says nothing more either.
TRIAL("Arriving: a coming in under way is not one that stopped") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};
    const tal::Port<tal::fs::Files> files{desk.memory};

    furnish(desk);

    Shown shown{desk, scene, files};
    twa::Operation::Shelving onto = diuna_coming(desk, files);

    onto.before.clear();
    onto.placings.resize(1);
    onto.placings.front().to = Path{"/Filmy/Alien (1979)/Alien (1979).mkv"};

    const std::shared_ptr<twa::Operation> clashing = shown.screen->operations().shelve(twa::Operation::Kind::move, files, onto);

    UNTIL(desk.loop, clashing->question().has_value());
    OUGHT(tal::wait(desk.loop, twa::pending_tidy(files, Path{"/Filmy"})).has_value());

    shown.folder(2).refresh();
    shown.settle();

    OUGHT(shown.folder(2).interrupted() == nullptr);
    OUGHT(!scene.where(twa::said::tidy::finish("1")).has_value());

    clashing->answer(twa::Answer::abort);
    shown.settle();

    OUGHT(clashing->finished() && shown.folder(2).interrupted() == nullptr);
}

// W8a. A coming in that stopped on a trouble (its subtitles gone) has its record in the journal,
// the steps it did noted so in its log; finished once the subtitles are back, the record of the
// finishing has only the step that was left.
TRIAL("Arriving: stopped on a trouble, then finished, each step in one record") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};
    const tal::Port<tal::fs::Files> files{desk.memory};

    furnish(desk);

    Shown shown{desk, scene, files};
    const std::shared_ptr<twa::Operation> coming = shown.screen->operations().shelve(twa::Operation::Kind::move, files, diuna_coming(desk, files));

    desk.remove("/Oczekujące/Diuna.2021.2160p.WEB-DL.pl.srt");
    UNTIL(desk.loop, coming->question().has_value());

    SAME(coming->question()->concern, twa::Question::Concern::trouble);

    coming->answer(twa::Answer::abort);
    shown.settle();

    const std::optional<twa::TidyLog> log = tal::wait(desk.loop, twa::pending_tidy(files, Path{"/Filmy"}));

    SAME(coming->stage(), twa::Stage::failed);
    SAME(shown.screen->journal().records().back().steps.size(), std::size_t{2});
    OUGHT(log.has_value() && log->steps[0].noted && log->steps[1].noted && !log->steps[2].noted);

    desk.write_file("/Oczekujące/Diuna.2021.2160p.WEB-DL.pl.srt", "napisy");
    shown.folder(2).refresh();
    shown.settle();

    OUGHT(shown.folder(2).interrupted() != nullptr);

    shown.folder(2).resume();
    shown.settle();

    OUGHT(on_disk(desk, "/Filmy/Diuna (2021)/Diuna (2021).pl.srt"));
    SAME(shown.screen->journal().records().back().steps.size(), std::size_t{1});
    SAME(shown.screen->journal().records().back().steps.front().trace.to.text(), std::string{"/Filmy/Diuna (2021)/Diuna (2021).pl.srt"});
}

// W: the sieve of one window reads each file once: what it read weighing a film coming in
// (`sifted_of`) serves when the film is put in (`shelving_of`), the sample in its folder too. A
// file changed meanwhile is read again, and what it is now decides: a subtitle become a program
// stays out.
TRIAL("Arriving: the sieve reads each file once, again one changed since") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.slow};
    const std::string film = "\x1A\x45\xDF\xA3" + std::string(4096, 'f');
    const auto memory = std::make_shared<twa::SieveMemory>();

    desk.make_folder("/Filmy");
    tal::wait(desk.loop, twa::found_library(files, Path{"/Filmy"}, twa::Library{}));
    desk.make_folder("/In/Dune.2024/Sample");
    desk.write_file("/In/Dune.2024/Dune.2024.mkv", film);
    desk.write_file("/In/Dune.2024/Other.pl.srt", "2");
    desk.write_file("/In/Dune.2024/poster.jpg", "p");
    desk.write_file("/In/Dune.2024/Sample/sample.mkv", film);

    const auto read_of = [&desk](const std::string& where) {
        return std::count_if(desk.slow->reads.begin(), desk.slow->reads.end(), [&where](const auto& one) { return one.first == where && one.second.much.has_value(); });
    };
    const auto arrival = [&desk, &files] {
        return twa::Arrival{tal::wait(desk.loop, files->look(Path{"/In/Dune.2024"})).value(), twa::Recognized{twa::Standing::moving, {}, "Dune.2024", "Dune (2024)/Dune (2024).mkv"}};
    };
    const auto targets_of = [](const twa::Operation::Shelving& made) {
        std::vector<std::string> made_to;

        for (const twa::Operation::Placing& one : made.placings) made_to.push_back(one.to.text());

        std::sort(made_to.begin(), made_to.end());

        return made_to;
    };

    (void)tal::wait(desk.loop, twa::sifted_of(files, Path{"/Filmy"}, twa::Library{}, twa::Operation::Kind::copy, arrival(), twa::Options{}.vetting(), memory, 2026));

    const twa::Operation::Shelving first = tal::wait(desk.loop, twa::shelving_of(files, Path{"/Filmy"}, twa::Library{}, twa::Operation::Kind::copy, {arrival()}, twa::Options{}.vetting(), memory, 2026));

    for (const char* one : {"/In/Dune.2024/Dune.2024.mkv", "/In/Dune.2024/Other.pl.srt", "/In/Dune.2024/poster.jpg", "/In/Dune.2024/Sample/sample.mkv"}) SAME(read_of(one), std::ptrdiff_t{1});

    SAME(targets_of(first), (std::vector<std::string>{"/Filmy/Dune (2024)/Dune (2024).mkv", "/Filmy/Dune (2024)/Dune (2024).pl.srt", "/Filmy/Dune (2024)/poster.jpg"}));

    desk.write_file("/In/Dune.2024/Other.pl.srt", "MZ program");

    const twa::Operation::Shelving again = tal::wait(desk.loop, twa::shelving_of(files, Path{"/Filmy"}, twa::Library{}, twa::Operation::Kind::copy, {arrival()}, twa::Options{}.vetting(), memory, 2026));

    SAME(read_of("/In/Dune.2024/Other.pl.srt"), std::ptrdiff_t{2});
    SAME(read_of("/In/Dune.2024/Dune.2024.mkv"), std::ptrdiff_t{1});
    SAME(targets_of(again), (std::vector<std::string>{"/Filmy/Dune (2024)/Dune (2024).mkv", "/Filmy/Dune (2024)/poster.jpg"}));
}

// W8b. A film coming in with a folder full of junk and a program beside it: the film, its
// subtitles (those of another name named after it with their language, W8c, unless the name is
// taken) and its poster go in. Copied, the note, the link, the sample, a picture not named as
// artwork and the program stay where they were; moved (W8g), they go into the library's trash and
// the folder they came in goes too. An entry not recognized goes in file by file, its folders made,
// its junk into the trash; one with no junk is taken away whole, its folders the deepest first.
TRIAL("Arriving: the sieve keeps the junk and the programs out, moved into the trash") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};
    const std::string film = "\x1A\x45\xDF\xA3" + std::string(4096, 'f');

    desk.make_folder("/Filmy");
    tal::wait(desk.loop, twa::found_library(files, Path{"/Filmy"}, twa::Library{}));
    desk.make_folder("/In/Dune.2024/Sample");
    desk.write_file("/In/Dune.2024/Dune.2024.mkv", film);
    desk.write_file("/In/Dune.2024/Dune.2024.pl.srt", "1");
    desk.write_file("/In/Dune.2024/Other.pl.srt", "2");
    desk.write_file("/In/Dune.2024/English.en.srt", "3");
    desk.write_file("/In/Dune.2024/poster.jpg", "p");
    desk.write_file("/In/Dune.2024/RARBG.txt", "r");
    desk.write_file("/In/Dune.2024/www.YTS.url", "u");
    desk.write_file("/In/Dune.2024/screen1.jpg", "s");
    desk.write_file("/In/Dune.2024/setup.mkv", "MZ program");
    desk.write_file("/In/Dune.2024/Sample/sample.mkv", film);
    desk.make_folder("/In/Odd/sub");
    desk.write_file("/In/Odd/a.mkv", film);
    desk.write_file("/In/Odd/notes.txt", "n");
    desk.write_file("/In/Odd/sub/b.srt", "1");
    desk.make_folder("/In/Clean/sub");
    desk.write_file("/In/Clean/sub/c.srt", "1");

    const twa::Arrival dune{tal::wait(desk.loop, files->look(Path{"/In/Dune.2024"})).value(), twa::Recognized{twa::Standing::moving, {}, "Dune.2024", "Dune (2024)/Dune (2024).mkv"}};
    const twa::Arrival odd{tal::wait(desk.loop, files->look(Path{"/In/Odd"})).value(), twa::Recognized{twa::Standing::unknown}};
    const twa::Arrival clean{tal::wait(desk.loop, files->look(Path{"/In/Clean"})).value(), twa::Recognized{twa::Standing::unknown}};
    const twa::Operation::Shelving copied = tal::wait(desk.loop, twa::shelving_of(files, Path{"/Filmy"}, twa::Library{}, twa::Operation::Kind::copy, {dune, odd, clean}, twa::Options{}.vetting(), std::make_shared<twa::SieveMemory>(), 2026));

    OUGHT(std::none_of(copied.before.begin(), copied.before.end(), [](const twa::Operation::Trace& one) { return one.deed == twa::Operation::Deed::moved; }));

    const twa::Operation::Shelving made = tal::wait(desk.loop, twa::shelving_of(files, Path{"/Filmy"}, twa::Library{}, twa::Operation::Kind::move, {dune, odd, clean}, twa::Options{}.vetting(), std::make_shared<twa::SieveMemory>(), 2026));
    std::vector<std::string> targets;

    for (const twa::Operation::Placing& one : made.placings) targets.push_back(one.to.text());

    std::sort(targets.begin(), targets.end());

    SAME(targets, (std::vector<std::string>{"/Filmy/Clean/sub/c.srt", "/Filmy/Dune (2024)/Dune (2024).en.srt", "/Filmy/Dune (2024)/Dune (2024).mkv", "/Filmy/Dune (2024)/Dune (2024).pl.srt",
                                            "/Filmy/Dune (2024)/Other.pl.srt", "/Filmy/Dune (2024)/poster.jpg", "/Filmy/Odd/a.mkv", "/Filmy/Odd/sub/b.srt"}));

    auto queue = std::make_shared<twa::Operations>();
    const std::shared_ptr<twa::Operation> going = queue->shelve(twa::Operation::Kind::move, files, made);

    QUIETED(desk.loop);

    SAME(going->stage(), twa::Stage::done);

    for (const char* in : {"/Filmy/Dune (2024)/Dune (2024).mkv", "/Filmy/Odd/sub/b.srt"}) OUGHT(on_disk(desk, in));

    for (const char* out : {"/In/Dune.2024", "/In/Odd", "/In/Clean", "/Filmy/Dune (2024)/RARBG.txt", "/Filmy/Dune (2024)/Sample", "/Filmy/Odd/notes.txt"}) OUGHT(!on_disk(desk, out));

    std::vector<std::string> trashed;

    for (const tal::fs::Entry& one : tal::wait(desk.loop, desk.memory->list(twa::library_trash(Path{"/Filmy"})))) {
        const std::string name{one.where.name()};

        trashed.push_back(name.substr(name.find("-was-") + 5));
    }

    std::sort(trashed.begin(), trashed.end());

    SAME(trashed, (std::vector<std::string>{"RARBG.txt", "notes.txt", "sample.mkv", "screen1.jpg", "setup.mkv", "www.YTS.url"}));
}

// W8c. What does not go in stays where it was, with the reason: among films a program (blocked by
// its ending), an album (its files are sound) and a note on its own, in "Not going in", each with
// its sign, the album and the films with an empty frame for their picture, the program without;
// Space does not turn them in, nor Enter ask their title. A film coming in with junk in its folder
// goes in without it: its files say what goes where (subtitles of another name named after the
// film) and, moved (W8g), that the rest goes into the library's trash, a program among them too.
// The foot counts what goes in, the files into the trash (of the film only while it goes in) and
// the items staying; carried in, those are where they were, the film's junk in the trash, and
// Ctrl+Z brings it all back where it came from. A film pasted into a library of music does not go
// in either.
TRIAL("Arriving: what does not go in stays where it was, with the reason") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};
    const std::string film = "\x1A\x45\xDF\xA3" + std::string(64, 'f');

    furnish(desk);
    desk.write_file("/Oczekujące/Avatar.2.FULL.HD.exe", "MZ program");
    desk.make_folder("/Oczekujące/Chopin - Nocturnes");
    desk.write_file("/Oczekujące/Chopin - Nocturnes/01 - Nokturn.flac", "fLaC");
    desk.write_file("/Oczekujące/RARBG.txt", "r");
    desk.make_folder("/Oczekujące/Dune.2024/Sample");
    desk.write_file("/Oczekujące/Dune.2024/Dune.2024.mkv", film);
    desk.write_file("/Oczekujące/Dune.2024/Polish.pl.srt", "1");
    desk.write_file("/Oczekujące/Dune.2024/RARBG.txt", "r");
    desk.write_file("/Oczekujące/Dune.2024/setup.mkv", "MZ program");
    desk.write_file("/Oczekujące/Dune.2024/Sample/sample.mkv", film);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.paste({"Avatar.2.FULL.HD.exe", "Chopin - Nocturnes", "RARBG.txt", "Dune.2024"}, true);

    twa::IntakeForm* window = shown.window();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    const twa::Intake& intake = *window->intake();

    SAME(shown.item("Avatar.2.FULL.HD.exe").kept, Kept::blocked);
    SAME(shown.item("Chopin - Nocturnes").kept, Kept::kind);
    SAME(shown.item("RARBG.txt").kept, Kept::junk);
    SAME(shown.item("Dune.2024").kept, Kept::none);
    SAME(intake.bound(shown.index("Avatar.2.FULL.HD.exe")), Bound::out);
    SAME(twa::bound_sign(*window->intake(), shown.index("Avatar.2.FULL.HD.exe"), twa::spinner_frame(0)), std::string{"✗"});
    SAME(twa::bound_sign(*window->intake(), shown.index("Chopin - Nocturnes"), twa::spinner_frame(0)), std::string{"↷"});
    SAME(twa::bound_sign(*window->intake(), shown.index("RARBG.txt"), twa::spinner_frame(0)), std::string{"–"});
    OUGHT(scene.where("── " + twa::said::intake::out() + " ──").has_value());

    window->point(shown.index("Chopin - Nocturnes"));
    shown.settle();
    scene.press(*tal::Key::from_string("Space"));
    shown.settle();

    OUGHT(!shown.item("Chopin - Nocturnes").chosen);
    OUGHT(scene.where(twa::said::intake::not_film()).has_value());
    OUGHT(scene.where(twa::said::item::no_cover()).has_value());

    scene.press(Key{Code::enter});
    shown.settle();

    OUGHT(!window->pane().naming());
    SAME(intake.chosen(), std::size_t{1});
    SAME(window->summary(), twa::said::intake::summary_moving("1", "3", "Oczekujące", "3", "0"));

    window->point(shown.index("Dune.2024"));
    shown.settle();
    scene.press(*tal::Key::from_string("Space"));
    shown.settle();

    SAME(window->summary(), twa::said::intake::summary_moving("0", "0", "Oczekujące", "4", "0"));

    scene.press(*tal::Key::from_string("Space"));
    shown.settle();

    const std::vector<std::string>& detail = window->detail();
    const auto said_so = [&detail](const std::string& line) { return std::find(detail.begin(), detail.end(), line) != detail.end(); };

    OUGHT(scene.where(twa::said::item::no_cover()).has_value());

    window->point(shown.index("Avatar.2.FULL.HD.exe"));
    shown.settle();

    OUGHT(!scene.where(twa::said::item::no_cover()).has_value());

    window->point(shown.index("Dune.2024"));
    shown.settle();

    const auto row = [](const std::string& sign, std::string place, const std::string& where) {
        place.resize(17, ' ');

        return sign + " " + place + "  " + where;
    };

    OUGHT(said_so(row("✔", "Dune.2024.mkv", "→ Dune (2024).mkv")));
    OUGHT(said_so(row("✔", "Polish.pl.srt", "→ Dune (2024).pl.srt")));
    OUGHT(said_so(row("–", "RARBG.txt", twa::said::review::to_trash(twa::said::vetting::note()))));
    OUGHT(said_so(row("–", "Sample/sample.mkv", twa::said::review::to_trash(twa::said::vetting::sample()))));
    OUGHT(said_so(row("✗", "setup.mkv", twa::said::review::to_trash(twa::said::vetting::program()))));

    scene.click(*scene.where(twa::said::intake::go("1")));
    shown.settle();

    OUGHT(on_disk(desk, "/Filmy/Dune (2024)/Dune (2024).mkv"));
    OUGHT(on_disk(desk, "/Filmy/Dune (2024)/Dune (2024).pl.srt"));

    for (const char* left : {"/Oczekujące/Avatar.2.FULL.HD.exe", "/Oczekujące/Chopin - Nocturnes/01 - Nokturn.flac", "/Oczekujące/RARBG.txt"}) OUGHT(on_disk(desk, left));

    OUGHT(!on_disk(desk, "/Oczekujące/Dune.2024"));

    std::vector<std::string> trashed;

    for (const tal::fs::Entry& one : tal::wait(desk.loop, desk.memory->list(twa::library_trash(Path{"/Filmy"})))) {
        const std::string name{one.where.name()};

        trashed.push_back(name.substr(name.find("-was-") + 5));
    }

    std::sort(trashed.begin(), trashed.end());
    SAME(trashed, (std::vector<std::string>{"RARBG.txt", "sample.mkv", "setup.mkv"}));

    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settle();

    for (const char* back : {"/Oczekujące/Dune.2024/Dune.2024.mkv", "/Oczekujące/Dune.2024/Polish.pl.srt", "/Oczekujące/Dune.2024/RARBG.txt", "/Oczekujące/Dune.2024/setup.mkv",
                             "/Oczekujące/Dune.2024/Sample/sample.mkv"})
        OUGHT(on_disk(desk, back));

    OUGHT(!on_disk(desk, "/Filmy/Dune (2024)"));

    desk.make_folder("/Muzyka");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Muzyka"}, twa::Library{.holding = twa::Holding::music}));
    shown.folder(2).go(Path{"/Muzyka"});
    shown.settle();
    shown.paste({"Heat [1080p].mkv"}, false);
    window = shown.window();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    SAME(shown.item("Heat [1080p].mkv").kept, Kept::kind);
    OUGHT(scene.where(twa::said::intake::title("Muzyka")).has_value());
    OUGHT(scene.where(twa::said::intake::not_album()).has_value());
    OUGHT(!window->go().enabled());
}

// W8c. A film the sources are unsure of waits in "To be decided", yet goes in under the candidate
// they give most, marked ✔ among the results of its pane, the others numbered; a digit past them
// does nothing, one of them picks another, marked ✔ then, which names the film, and it goes in
// under it.
TRIAL("Arriving: the candidates of the sources picked by a digit in the window") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};

    furnish(desk);
    desk.secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";
    desk.web->script = {
        {"query=Heat", 200, R"({"results": [{"id": 949, "title": "Heat", "release_date": "1995-12-15"}, {"id": 10652, "title": "Heat", "release_date": "1986-03-14"}]})"},
        {"/movie/949?", 200, R"({"runtime": 170})"},
        {"/movie/10652?", 200, R"({"runtime": 101})"}};

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.paste({"Heat [1080p].mkv"}, false);

    twa::IntakeForm* window = shown.window();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    SAME(window->intake()->bound(0), Bound::deciding);
    OUGHT(shown.item("Heat [1080p].mkv").chosen);
    SAME(shown.item("Heat [1080p].mkv").known.target, std::string{"Heat (1995)/Heat (1995).mkv"});
    const tal::Table& results = window->pane().results().results();

    OUGHT(scene.where("── " + twa::said::search::results()).has_value());
    SAME(results.model().rows(), std::size_t{2});
    SAME(results.model().entry(0, 1).text, std::string{"✔"});
    SAME(results.model().entry(1, 1).text, std::string{"2"});
    SAME(results.model().entry(1, 3).text, std::string{"1986"});

    scene.press(Key{U'3'});
    shown.settle();

    SAME(shown.item("Heat [1080p].mkv").known.target, std::string{"Heat (1995)/Heat (1995).mkv"});

    scene.press(Key{U'2'});
    shown.settle();

    SAME(shown.item("Heat [1080p].mkv").known.target, std::string{"Heat (1986)/Heat (1986).mkv"});
    SAME(results.model().entry(0, 1).text, std::string{"1"});
    SAME(results.model().entry(1, 1).text, std::string{"✔"});
    SAME(window->heading(), std::string{"Heat (1986)"});

    scene.click(*scene.where(twa::said::intake::go("1")));
    shown.settle();

    OUGHT(on_disk(desk, "/Filmy/Heat (1986)/Heat (1986).mkv"));
}

namespace {

// TMDB as the script of the network gives it: Heat (1995), Solaris (1972), Alien (1979) and Ronin
// (1998), each found by its title and year, with its details (directors, genres, plot, the number
// at IMDb), its poster and its background (but Ronin's pictures fail); the posters a picture, the
// backgrounds the word "fanart".
void script_films(Desk& desk) {
    desk.secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";
    desk.web->script.clear();

    for (const auto& [title, id, year, director, imdb] : std::vector<std::tuple<std::string, std::string, std::string, std::string, std::string>>{
             {"Heat", "949", "1995", "Michael Mann", "tt0113277"},
             {"Solaris", "593", "1972", "Andriej Tarkowski", "tt0069293"},
             {"Alien", "348", "1979", "Ridley Scott", "tt0078748"},
             {"Ronin", "8195", "1998", "John Frankenheimer", "tt0122690"}}) {
        desk.web->script.push_back({"/movie/" + id + "/images", 200, R"({"posters": [{"file_path": "/p)" + id + R"(.jpg", "iso_639_1": "pl"}], "backdrops": [{"file_path": "/b)" + id + R"(.jpg", "iso_639_1": null}]})"});
        desk.web->script.push_back({"/movie/" + id + "?append_to_response=credits", 200,
                                    R"({"id": )" + id + R"(, "title": ")" + title + R"(", "original_title": ")" + title + R"(", "release_date": ")" + year + R"(-01-01", "runtime": 120, "overview": "O )" + title +
                                        R"(.", "genres": [{"name": "Dramat"}], "credits": {"crew": [{"job": "Director", "name": ")" + director + R"("}]}, "external_ids": {"imdb_id": ")" + imdb + R"("}})"});
        desk.web->script.push_back({"/movie/" + id + "?", 200, R"({"runtime": 120})"});
        desk.web->script.push_back({"query=" + title, 200, R"({"results": [{"id": )" + id + R"(, "title": ")" + title + R"(", "release_date": ")" + year + R"(-01-01"}]})"});
    }

    for (twa::trial::ScriptedWeb::Line& line : desk.web->script)
        if (line.piece == "/movie/8195/images") line.status = 500;

    desk.web->script.push_back({"/t/p/w780/", 200, std::string{twa::pictures::tmdb}});
    desk.web->script.push_back({"/t/p/w1280/b", 200, "fanart"});
}

}

// Episodes of one series copied in apart each add the series' poster, background and description:
// the foot counts them once, and they go in once, the rest left out without a question. What
// furnishes them moves out of the library's trash though the episodes are copied, so nothing of it
// stays there; Ctrl+Z takes it all back, the episodes staying where they came from.
TRIAL("Arriving: the episodes of a series coming in apart add its poster once") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};

    furnish(desk);
    script_films(desk);
    desk.web->script.insert(desk.web->script.begin(),
                            {{"/search/tv", 200, R"({"results": [{"id": 70523, "name": "Dark", "original_name": "Dark", "first_air_date": "2017-12-01"}]})"},
                             {"/tv/70523/images", 200, R"({"posters": [{"file_path": "/p70523.jpg", "iso_639_1": "pl"}], "backdrops": [{"file_path": "/b70523.jpg", "iso_639_1": null}]})"},
                             {"/tv/70523?append_to_response=credits", 200,
                              R"({"id": 70523, "name": "Dark", "original_name": "Dark", "first_air_date": "2017-12-01", "overview": "O Dark.", "external_ids": {"imdb_id": "tt5753856"}})"},
                             {"/tv/70523", 200, R"({"episode_run_time": [50]})"}});

    const std::vector<std::string> names{"Dark.2017.S01E01.mkv", "Dark.2017.S01E02.mkv", "Dark.2017.S02E01.mkv"};

    for (const std::string& name : names) desk.write_file("/Oczekujące/" + name, name);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.paste(names, false);

    twa::IntakeForm* window = shown.window();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    for (const std::string& name : names) SAME(shown.item(name).adds.size(), std::size_t{3});

    SAME(window->intake()->added(), std::size_t{3});

    scene.click(*scene.where(twa::said::intake::go("3")));
    shown.settle();

    for (const std::shared_ptr<twa::Operation>& one : shown.screen->operations().all()) {
        OUGHT(!one->question().has_value());
        OUGHT(one->troubles().empty());
    }

    SAME(text_at(desk, "/Filmy/Dark (2017)/poster.jpg"), std::string{twa::pictures::tmdb});
    SAME(text_at(desk, "/Filmy/Dark (2017)/fanart.jpg"), std::string{"fanart"});
    OUGHT(on_disk(desk, "/Filmy/Dark (2017)/tvshow.nfo"));

    for (const tal::fs::Entry& one : tal::wait(desk.loop, desk.memory->list(twa::library_trash(Path{"/Filmy"}))))
        OUGHT(std::string{one.where.name()}.find("furnished-") == std::string::npos);

    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settle();

    OUGHT(!on_disk(desk, "/Filmy/Dark (2017)/poster.jpg"));

    for (const std::string& name : names) OUGHT(on_disk(desk, "/Oczekujące/" + name));
}

// A poster twa furnished that finds one standing where it goes (put there by someone else since
// the window weighed it) gives way without a question: the library's poster stays, and the one
// waiting in the library's trash goes.
TRIAL("Arriving: a furnished poster gives way to one standing there") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};

    furnish(desk);

    const tal::Port<tal::fs::Files> files{desk.memory};
    const Path staged = twa::library_trash(Path{"/Filmy"}) / "20261207-010203-004-was-furnished-1-poster.jpg";

    desk.make_folder(twa::library_trash(Path{"/Filmy"}).text());
    desk.write_file(staged.text(), "furnished");
    desk.write_file("/Filmy/Alien (1979)/poster.jpg", "standing");

    Shown shown{desk, scene, files};
    twa::Operation::Shelving onto;

    onto.placings.push_back(twa::Operation::Placing{tal::wait(desk.loop, files->look(staged)).value(), Path{"/Filmy/Alien (1979)/poster.jpg"}});
    onto.library = "Filmy";
    onto.root = Path{"/Filmy"};

    const std::shared_ptr<twa::Operation> going = shown.screen->operations().shelve(twa::Operation::Kind::copy, files, onto);

    shown.settle();

    OUGHT(!going->question().has_value());
    SAME(going->stage(), twa::Stage::done);
    SAME(text_at(desk, "/Filmy/Alien (1979)/poster.jpg"), std::string{"standing"});
    OUGHT(!on_disk(desk, staged.text()));
}

// A film furnished with a poster into a library the person may not change: what furnishes it goes
// into the library's trash ahead of the steps, so a window asks before anything is queued. Cancel
// carries nothing in and says why at the foot; agreed to there, the steps ask for nothing more.
TRIAL("Arriving: furnished in a library only an administrator may change") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};

    furnish(desk);
    script_films(desk);
    desk.write_file("/Oczekujące/Heat.1995.mkv", "h");
    desk.slow->guarded = {"/Filmy"};

    const auto elevation = std::make_shared<tal::fs::ScriptedElevation>(desk.memory);
    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.slow}};

    shown.screen->set_elevation(tal::Port<tal::fs::Elevation>{elevation});

    for (const Key answer : {Key{Code::escape}, Key{Code::enter}}) {
        shown.paste({"Heat.1995.mkv"}, true);

        OUGHT(shown.window() != nullptr);

        scene.press(*tal::Key::from_string("Ctrl+Enter"));
        shown.settle();

        OUGHT(shown.window() == nullptr);
        OUGHT(scene.where(twa::said::forms::answers::elevate::text()).has_value());

        scene.press(answer);
        shown.settle();

        if (answer != Key{Code::escape}) break;

        SAME(elevation->started, std::size_t{0});
        OUGHT(shown.screen->operations().all().empty());
        OUGHT(scene.where(twa::said::intake::stopped(twa::said::operations::no_rights("/Filmy/.twa/trash")).substr(0, 40)).has_value());
    }

    SAME(elevation->started, std::size_t{1});
    OUGHT(shown.screen->operations().all().size() == 1 && shown.screen->operations().all().back()->stage() == twa::Stage::done);
    SAME(text_at(desk, "/Filmy/Heat (1995)/Heat (1995).mkv"), std::string{"h"});
    SAME(text_at(desk, "/Filmy/Heat (1995)/poster.jpg"), std::string{twa::pictures::tmdb});
    OUGHT(!on_disk(desk, "/Oczekujące/Heat.1995.mkv"));
}

// W8d. What comes in is furnished as it goes: a film the source names gets its poster, its
// background and its description (Kodi's, with its directors, genres, plot and numbers at the
// sources), each said under "Adds" and counted at the foot, the poster in the head; carried in they
// are where the film is, and Ctrl+Z takes them back into the library's trash with the film. A film
// bringing its own poster and description keeps the poster, and its description is completed, not
// replaced; one in place of a film there keeps the library's description, completed, the old one in
// the trash, and the library's poster; one beside it, both staying, adds nothing the folder has.
// Not chosen, its adds are not counted; dropped (D), it adds nothing. Switched off in the options,
// nothing is added; a source that fails leaves out what it should give and says why, also when the
// film is weighed anew. Named by hand, a film is furnished by the number its own description gives,
// not by the film the source named before; without one, with nothing.
TRIAL("Arriving: furnished with posters, backgrounds and descriptions") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};

    furnish(desk);
    script_films(desk);
    desk.write_file("/Oczekujące/Heat.1995.mkv", "h");

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.paste({"Heat.1995.mkv"}, true);

    twa::IntakeForm* window = shown.window();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    const twa::Intake::Item& heat = shown.item("Heat.1995.mkv");
    std::vector<std::string> added;

    for (const twa::Furnishing& one : heat.adds) added.push_back(one.to.text());

    SAME(added, (std::vector<std::string>{"/Filmy/Heat (1995)/poster.jpg", "/Filmy/Heat (1995)/fanart.jpg", "/Filmy/Heat (1995)/movie.nfo"}));
    OUGHT(scene.where("── " + twa::said::intake::adds() + " ──").has_value());
    OUGHT(scene.where(twa::said::intake::poster_from("TMDB")).has_value());
    SAME(window->summary(), twa::said::intake::summary_moving("1", "0", "Oczekujące", "0", "3"));
    OUGHT(window->picture().held() && !window->picture().framed());

    scene.press(*tal::Key::from_string("Ctrl+Enter"));
    shown.settle();

    SAME(text_at(desk, "/Filmy/Heat (1995)/poster.jpg"), std::string{twa::pictures::tmdb});
    SAME(text_at(desk, "/Filmy/Heat (1995)/fanart.jpg"), std::string{"fanart"});

    const std::string nfo = text_at(desk, "/Filmy/Heat (1995)/movie.nfo");

    for (const char* part : {"<movie>", "<title>Heat</title>", "<director>Michael Mann</director>", "<genre>Dramat</genre>", "<plot>O Heat.</plot>", R"(type="tmdb">949<)", R"(type="imdb">tt0113277<)"})
        OUGHT(nfo.find(part) != std::string::npos);

    SAME(shown.screen->journal().records().size(), std::size_t{1});

    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settle();

    OUGHT(!on_disk(desk, "/Filmy/Heat (1995)"));
    OUGHT(on_disk(desk, "/Oczekujące/Heat.1995.mkv"));

    std::size_t kept_in_trash = 0;

    for (const tal::fs::Entry& one : tal::wait(desk.loop, desk.memory->list(twa::library_trash(Path{"/Filmy"}))))
        if (std::string{one.where.name()}.find("furnished-") != std::string::npos) ++kept_in_trash;

    SAME(kept_in_trash, std::size_t{3});

    desk.write_file("/Oczekujące/Solaris.1972.DVD/movie.nfo", "<?xml version=\"1.0\"?><movie><title>Solaris (własny)</title></movie>");
    shown.paste({"Solaris.1972.DVD"}, false);
    window = shown.window();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    added.clear();

    for (const twa::Furnishing& one : shown.item("Solaris.1972.DVD").adds) added.push_back(one.to.text() + " · " + one.from);

    SAME(added, (std::vector<std::string>{"/Filmy/Solaris (1972)/fanart.jpg · " + twa::said::intake::fanart_from("TMDB"), "/Filmy/Solaris (1972)/movie.nfo · " + twa::said::intake::own_completed()}));

    scene.press(*tal::Key::from_string("Ctrl+Enter"));
    shown.settle();

    const std::string own = text_at(desk, "/Filmy/Solaris (1972)/movie.nfo");

    OUGHT(own.find("<title>Solaris (własny)</title>") != std::string::npos && own.find("<director>Andriej Tarkowski</director>") != std::string::npos);
    SAME(text_at(desk, "/Oczekujące/Solaris.1972.DVD/movie.nfo"), std::string{"<?xml version=\"1.0\"?><movie><title>Solaris (własny)</title></movie>"});
    SAME(text_at(desk, "/Filmy/Solaris (1972)/poster.jpg"), std::string{"p"});

    desk.write_file("/Filmy/Alien (1979)/movie.nfo", "<?xml version=\"1.0\"?><movie><title>Obcy</title></movie>");
    desk.write_file("/Filmy/Alien (1979)/poster.jpg", "the library's poster");
    desk.write_file("/Oczekujące/Alien.1979.1080p.mkv", "a new release");
    shown.paste({"Alien.1979.1080p.mkv"}, true);
    window = shown.window();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    scene.press(answer(Settling::replace));
    shown.settle();

    added.clear();

    for (const twa::Furnishing& one : shown.item("Alien.1979.1080p.mkv").adds) added.push_back(one.to.text() + " · " + one.from + " · " + one.aside.text());

    SAME(added.back(), "/Filmy/Alien (1979)/movie.nfo · " + twa::said::intake::library_completed() + " · /Filmy/Alien (1979)/movie.nfo");
    OUGHT(std::none_of(added.begin(), added.end(), [](const std::string& one) { return one.starts_with("/Filmy/Alien (1979)/poster.jpg"); }));

    const std::shared_ptr<twa::Intake> alien = window->intake();

    SAME(alien->added(), added.size());

    alien->toggle(0);

    SAME(alien->added(), std::size_t{0});

    alien->toggle(0);
    scene.press(answer(Settling::discard));
    shown.settle();

    OUGHT(shown.item("Alien.1979.1080p.mkv").adds.empty());

    scene.press(answer(Settling::replace));
    shown.settle();

    SAME(alien->added(), added.size());

    scene.press(*tal::Key::from_string("Ctrl+Enter"));
    shown.settle();

    const std::string library = text_at(desk, "/Filmy/Alien (1979)/movie.nfo");

    OUGHT(library.find("<title>Obcy</title>") != std::string::npos && library.find("<director>Ridley Scott</director>") != std::string::npos);
    SAME(text_at(desk, "/Filmy/Alien (1979)/Alien (1979).mkv"), std::string{"a new release"});
    SAME(text_at(desk, "/Filmy/Alien (1979)/poster.jpg"), std::string{"the library's poster"});

    desk.write_file("/Oczekujące/Alien.1979.720p.mkv", "another release");
    shown.paste({"Alien.1979.720p.mkv"}, false);

    OUGHT(shown.window() != nullptr && shown.item("Alien.1979.720p.mkv").clash.has_value());
    SAME(shown.item("Alien.1979.720p.mkv").clash->settling, Settling::both);
    OUGHT(shown.item("Alien.1979.720p.mkv").adds.empty());

    scene.press(Key{Code::escape});
    shown.settle();

    shown.screen->options().furnish(twa::Furnish{false, false, false, false});
    desk.write_file("/Oczekujące/Heat.1995.mkv", "h");
    shown.paste({"Heat.1995.mkv"}, false);

    OUGHT(shown.window() != nullptr && shown.item("Heat.1995.mkv").adds.empty());
    OUGHT(!scene.where("── " + twa::said::intake::adds() + " ──").has_value());

    scene.press(Key{Code::escape});
    shown.settle();
    shown.screen->options().furnish(twa::Furnish{});
    desk.write_file("/Oczekujące/Ronin.1998.mkv", "r");
    shown.paste({"Ronin.1998.mkv"}, false);

    added.clear();

    for (const twa::Furnishing& one : shown.item("Ronin.1998.mkv").adds) added.push_back(one.to.text());

    SAME(added, (std::vector<std::string>{"/Filmy/Ronin (1998)/movie.nfo"}));
    OUGHT(!shown.item("Ronin.1998.mkv").unfurnished.empty());
    OUGHT(scene.where(twa::said::intake::unfurnished("").substr(0, 8)).has_value());

    shown.window()->intake()->pick(0, 0);
    shown.settle();

    OUGHT(!shown.item("Ronin.1998.mkv").unfurnished.empty());

    scene.press(Key{Code::escape});
    shown.settle();
    shown.paste({"Heat.1995.mkv"}, false);

    OUGHT(shown.window() != nullptr && !shown.item("Heat.1995.mkv").adds.empty());
    OUGHT(shown.window()->intake()->name(0, "Gorączka (1995)"));
    shown.settle();

    OUGHT(shown.item("Heat.1995.mkv").adds.empty());

    scene.press(Key{Code::escape});
    shown.settle();
    desk.make_folder("/Oczekujące/Heat.1995.DVD");
    desk.write_file("/Oczekujące/Heat.1995.DVD/Heat.1995.mkv", "h");
    desk.write_file("/Oczekujące/Heat.1995.DVD/movie.nfo", R"(<?xml version="1.0"?><movie><title>Heat</title><uniqueid type="tmdb">949</uniqueid></movie>)");
    shown.paste({"Heat.1995.DVD"}, false);

    OUGHT(shown.window() != nullptr && shown.window()->intake()->name(0, "Gorączka (1995)"));
    shown.settle();

    added.clear();

    for (const twa::Furnishing& one : shown.item("Heat.1995.DVD").adds) added.push_back(one.to.text());

    SAME(added, (std::vector<std::string>{"/Filmy/Gorączka (1995)/poster.jpg", "/Filmy/Gorączka (1995)/fanart.jpg", "/Filmy/Gorączka (1995)/movie.nfo"}));
}

// W8d. An album coming into a library of music, its release known by the tags of its tracks, is
// furnished from MusicBrainz and the Cover Art Archive: its cover, its description (album.nfo, with
// its numbers and its tracks) and its artist's (artist.nfo, in the artist's folder); a cover of
// its own is kept, and nothing is fetched for it; switched off, no description is fetched either.
TRIAL("Arriving: an album furnished with its cover and its descriptions") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};
    const auto tagged = [](const std::string& title, const std::string& number) {
        return twa::trial::mp3({{"TPE2", "Chopin"}, {"TALB", "Nokturny"}, {"TIT2", title}, {"TRCK", number}, {"TDRC", "1996"}, {"TXXX", std::string{"MusicBrainz Album Id\0r-1", 24}}});
    };

    furnish(desk);
    desk.make_folder("/Muzyka");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Muzyka"}, twa::Library{twa::Holding::music}));
    desk.make_folder("/Oczekujące/Chopin - Nokturny");
    desk.write_file("/Oczekujące/Chopin - Nokturny/01.mp3", tagged("Nokturn b-moll", "1"));
    desk.write_file("/Oczekujące/Chopin - Nokturny/02.mp3", tagged("Nokturn Es-dur", "2"));
    desk.web->script = {
        {"/ws/2/release/r-1?", 200,
         R"({"id": "r-1", "title": "Nokturny", "date": "1996", "artist-credit": [{"name": "Chopin", "artist": {"id": "a-1"}}], "release-group": {"id": "g-1", "first-release-date": "1996"},
             "label-info": [{"label": {"name": "DG"}}],
             "media": [{"position": 1, "tracks": [{"position": 1, "title": "Nokturn b-moll", "length": 361000, "recording": {"id": "rec-1"}}, {"position": 2, "title": "Nokturn Es-dur", "recording": {"id": "rec-2"}}]}]})"},
        {"coverartarchive.org/release/r-1", 200, R"({"images": [{"front": true, "image": "https://c/front.jpg", "thumbnails": {"250": "https://c/front-250.jpg", "1200": "https://c/front-1200.jpg"}}]})"},
        {"https://c/front-1200.jpg", 200, "cover"}};

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.folder(2).go(Path{"/Muzyka"});
    shown.settle();
    shown.paste({"Chopin - Nokturny"}, false);

    twa::IntakeForm* window = shown.window();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    std::vector<std::string> added;

    for (const twa::Furnishing& one : shown.item("Chopin - Nokturny").adds) added.push_back(one.to.text() + " · " + one.from);
    SAME(added, (std::vector<std::string>{"/Muzyka/Chopin/Nokturny (1996)/cover.jpg · " + twa::said::intake::cover_from(), "/Muzyka/Chopin/Nokturny (1996)/album.nfo · " + twa::said::intake::album_from(),
                                          "/Muzyka/Chopin/artist.nfo · " + twa::said::intake::artist_from()}));

    scene.press(*tal::Key::from_string("Ctrl+Enter"));
    shown.settle();

    SAME(text_at(desk, "/Muzyka/Chopin/Nokturny (1996)/cover.jpg"), std::string{"cover"});

    const std::string album = text_at(desk, "/Muzyka/Chopin/Nokturny (1996)/album.nfo");

    for (const char* part : {"<album>", "<title>Nokturny</title>", "<musicbrainzalbumid>r-1</musicbrainzalbumid>", "<musicbrainzreleasegroupid>g-1</musicbrainzreleasegroupid>",
                             "<musicBrainzArtistID>a-1</musicBrainzArtistID>", "<label>DG</label>", "<year>1996</year>", "<position>1</position>", "<title>Nokturn b-moll</title>", "<duration>6:01</duration>"})
        OUGHT(album.find(part) != std::string::npos);

    const std::string artist = text_at(desk, "/Muzyka/Chopin/artist.nfo");

    OUGHT(artist.find("<name>Chopin</name>") != std::string::npos && artist.find("<musicBrainzArtistID>a-1</musicBrainzArtistID>") != std::string::npos);

    desk.web->script.push_back({"/ws/2/release/r-2?", 200,
                                R"({"id": "r-2", "title": "Ballady", "date": "1997", "artist-credit": [{"name": "Chopin", "artist": {"id": "a-1"}}], "release-group": {"id": "g-2"},
                                    "media": [{"position": 1, "tracks": [{"position": 1, "title": "Ballada g-moll", "recording": {"id": "rec-3"}}]}]})"});
    desk.web->script.push_back({"coverartarchive.org/release/r-2", 200, R"({"images": [{"front": true, "image": "https://c/ballady.jpg", "thumbnails": {}}]})"});
    desk.web->script.push_back({"https://c/ballady.jpg", 200, "cover"});
    desk.make_folder("/Oczekujące/Chopin - Ballady");
    desk.write_file("/Oczekujące/Chopin - Ballady/01.mp3",
              twa::trial::mp3({{"TPE2", "Chopin"}, {"TALB", "Ballady"}, {"TIT2", "Ballada g-moll"}, {"TRCK", "1"}, {"TDRC", "1997"}, {"TXXX", std::string{"MusicBrainz Album Id\0r-2", 24}}}));
    desk.write_file("/Oczekujące/Chopin - Ballady/folder.jpg", "own");
    shown.screen->options().furnish(twa::Furnish{true, true, true, false});
    shown.paste({"Chopin - Ballady"}, false);

    OUGHT(shown.window() != nullptr);

    if (shown.window() == nullptr) return;

    UNTIL(desk.loop, !shown.window()->intake()->recognizing());

    OUGHT(shown.item("Chopin - Ballady").adds.empty());

    scene.press(Key{Code::escape});
    shown.settle();
    shown.screen->options().furnish(twa::Furnish{});
    shown.paste({"Chopin - Ballady"}, false);

    OUGHT(shown.window() != nullptr);

    if (shown.window() == nullptr) return;

    UNTIL(desk.loop, !shown.window()->intake()->recognizing());

    added.clear();

    for (const twa::Furnishing& one : shown.item("Chopin - Ballady").adds) added.push_back(one.to.text());

    SAME(added, (std::vector<std::string>{"/Muzyka/Chopin/Ballady (1997)/album.nfo"}));
}

namespace {

// The release of MusicBrainz `id` of the group `group` (titled `group_title`, first out in
// `first`), "Radiohead – `title`" of `year` from `country` on CD, its tracks of `lengths` (in
// tenths of a second) named from `names`.
std::string ok_release(const std::string& id, const std::string& group, const std::string& group_title, const std::string& title, int year, int first, const std::string& country,
                       const std::vector<int>& lengths, const std::vector<std::string>& names) {
    std::string tracks;

    for (std::size_t at = 0; at < lengths.size(); ++at)
        tracks += (tracks.empty() ? "" : ", ") + std::string{R"({"position": )"} + std::to_string(at + 1) + R"(, "title": ")" + names[at % names.size()] + R"(", "length": )" + std::to_string(lengths[at] * 100) +
                  R"(, "recording": {"id": "rec-)" + std::to_string(at + 1) + "\"}}";

    return R"({"id": ")" + id + R"(", "title": ")" + title + R"(", "date": ")" + std::to_string(year) + R"(", "country": ")" + country + R"(", "status": "Official",
               "artist-credit": [{"name": "Radiohead", "artist": {"id": "a-r"}}], "release-group": {"id": ")" + group + R"(", "title": ")" + group_title + R"(", "first-release-date": ")" +
           std::to_string(first) + R"("}, "media": [{"position": 1, "format": "CD", "tracks": [)" + tracks + "]}]}";
}

}

// An album without tags, named by its folder alone: MusicBrainz is asked by that name, and of the
// albums it gives the one whose tracks are as long as the files is certain, chosen at once, its
// first country's CD the edition; the folder and the tracks named by it. Its pane lists the
// releases with their fit, the tracks of the one under the cursor paired with the files and what
// speaks for it (W9d); a digit on the list picks another release, the tracks it lacks left out of
// it, or back.
TRIAL("Arriving: an album without tags told by the lengths of its tracks") {
    Desk desk;
    Scene scene{{.screen = {150, 46}}};
    const std::vector<std::string> names{"Airbag", "Paranoid Android", "Subterranean Homesick Alien", "Exit Music", "Let Down"};

    furnish(desk);
    desk.make_folder("/Muzyka");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Muzyka"}, twa::Library{twa::Holding::music}));
    desk.make_folder("/Oczekujące/ok_computer_rip");
    desk.write_file("/Oczekujące/ok_computer_rip/track01.mp3", twa::trial::mp3({}, 201000ms));
    desk.write_file("/Oczekujące/ok_computer_rip/track02.mp3", twa::trial::mp3({}, 179200ms));
    desk.write_file("/Oczekujące/ok_computer_rip/track03.mp3", twa::trial::mp3({}, 240600ms));
    desk.web->script = {
        {"/ws/2/release/?", 200, R"({"releases": [{"id": "r-gb"}, {"id": "r-us"}, {"id": "r-ox"}]})"},
        {"/ws/2/release/r-gb?", 200, ok_release("r-gb", "g-ok", "OK Computer", "OK Computer", 1997, 1997, "GB", {2004, 1796, 2401}, names)},
        {"/ws/2/release/r-us?", 200, ok_release("r-us", "g-ok", "OK Computer", "OK Computer", 1997, 1997, "US", {2004, 1796, 2401}, names)},
        {"/ws/2/release/r-ox?", 200, ok_release("r-ox", "g-ox", "OK Computer OKNOTOK 1997 2017", "OK Computer OKNOTOK 1997 2017", 2017, 2017, "GB", {2004, 1796, 2401, 3000, 1500}, names)}};

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.folder(2).go(Path{"/Muzyka"});
    shown.settle();
    shown.paste({"ok_computer_rip"}, false);

    twa::IntakeForm* window = shown.window();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    UNTIL(desk.loop, !window->intake()->recognizing());
    shown.settle();

    const auto release = [&shown]() {
        const twa::Intake::Item& one = shown.item("ok_computer_rip");

        return one.album && one.album->release ? one.album->releases[*one.album->release].id : std::string{};
    };

    SAME(release(), std::string{"r-gb"});
    SAME(shown.item("ok_computer_rip").album->judged.verdict, twa::Verdict::certain);
    SAME(shown.item("ok_computer_rip").album->judged.groups.size(), std::size_t{2});
    SAME(shown.item("ok_computer_rip").known.target, std::string{"Radiohead/OK Computer (1997)"});
    SAME(shown.item("ok_computer_rip").known.inside.back(),
         (std::pair<std::string, std::string>{"/Oczekujące/ok_computer_rip/track03.mp3", "Radiohead/OK Computer (1997)/03 - Subterranean Homesick Alien.mp3"}));
    OUGHT(shown.item("ok_computer_rip").chosen);

    window->point(shown.index("ok_computer_rip"));
    scene.wait(0ms);

    const twa::AlbumSeeking* seeking = window->pane().album();

    OUGHT(seeking != nullptr);

    if (seeking == nullptr) return;

    const tal::Table& releases = window->pane().releases().results();
    const auto place_of = [seeking](const std::string& id) {
        for (std::size_t at = 0; at < seeking->order().size(); ++at)
            if (seeking->found()[seeking->order()[at]].id == id) return at;

        return seeking->order().size();
    };
    const auto digit = [&](const std::string& id) {
        window->list().focus();
        scene.press(Key{static_cast<char32_t>(U'1' + place_of(id))});
        shown.settle();
    };

    SAME(releases.model().rows(), std::size_t{3});
    SAME(place_of("r-gb"), std::size_t{0});
    SAME(releases.model().entry(0, 1).text, std::string{"✔"});
    SAME(releases.model().entry(0, 2).text, std::string{"OK Computer · Radiohead"});
    SAME(releases.model().entry(0, 5).text, "CD · " + twa::country_named("GB"));
    SAME(window->pane().tracks().named(), "── " + twa::said::search::tracks("1") + " ");
    SAME(window->pane().tracks().tracks().model().rows(), std::size_t{3});
    SAME(window->pane().tracks().tracks().model().entry(2, 3).text, std::string{"Subterranean Homesick Alien"});

    const std::string& evidence = window->pane().tracks().evidence();

    OUGHT(evidence.find("✓ " + twa::said::intake::ev_lengths()) != std::string::npos);
    OUGHT(evidence.find(twa::said::intake::ev_year()) != std::string::npos);
    OUGHT(evidence.find(twa::said::intake::ev_artist()) == std::string::npos);
    OUGHT(scene.where(twa::said::intake::untagged()).has_value());

    digit("r-ox");

    SAME(release(), std::string{"r-ox"});
    SAME(shown.item("ok_computer_rip").known.target, std::string{"Radiohead/OK Computer OKNOTOK 1997 2017 (2017)"});

    digit("r-gb");

    SAME(release(), std::string{"r-gb"});

    digit("r-us");

    SAME(release(), std::string{"r-us"});
    OUGHT(shown.item("ok_computer_rip").chosen);

    digit("r-gb");

    SAME(release(), std::string{"r-gb"});
}

// W10f. A film without a year that the sources are nearly sure of: under the library's threshold of
// choosing alone (off at first) it waits to be decided; over it, well before anything else, it
// chooses itself, chosen, and its chip says so with its share. A pick by hand takes its place.
TRIAL("Arriving: a film the sources are nearly sure of chosen alone over the library's threshold") {
    for (const int threshold : {0, 70, 80}) {
        Desk desk;
        Scene scene{{.screen = {140, 44}}};
        twa::Library library;

        library.choosing = threshold;
        furnish(desk);
        script_films(desk);
        desk.write_file("/Filmy/.twa/library.json", twa::written(library));

        Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

        shown.paste({"Heat [1080p].mkv"}, true);

        twa::IntakeForm* window = shown.window();

        OUGHT(window != nullptr);

        if (window == nullptr) return;

        const std::size_t heat = shown.index("Heat [1080p].mkv");

        if (threshold != 70) {
            OUGHT(!shown.item("Heat [1080p].mkv").alone.has_value());
            SAME(window->intake()->bound(heat), Bound::deciding);

            continue;
        }

        SAME(shown.item("Heat [1080p].mkv").alone, std::optional<int>{71});
        SAME(window->intake()->bound(heat), Bound::coming);
        OUGHT(shown.item("Heat [1080p].mkv").chosen);

        window->point(heat);
        shown.settle();

        const std::vector<std::string> chips = window->pane().head().chips();

        OUGHT(std::find(chips.begin(), chips.end(), twa::said::intake::alone_chip("71")) != chips.end());

        window->intake()->pick(heat, 0);
        shown.settle();

        OUGHT(!shown.item("Heat [1080p].mkv").alone.has_value());
    }
}

// W10f. In a library that corrects tags, an album without tags carried in has the tags of its
// tracks written from the release chosen for it before it moves (its title, artist, album, numbers
// and the numbers of MusicBrainz); undone, the files go back without them. Off, no tag is written.
TRIAL("Arriving: an album carried in with its tags written from its release, and taken back") {
    for (const bool retag : {true, false}) {
        Desk desk;
        Scene scene{{.screen = {150, 46}}};
        const std::vector<std::string> names{"Airbag", "Paranoid Android", "Subterranean Homesick Alien"};
        twa::Library library{twa::Holding::music};

        library.retag = retag;
        furnish(desk);
        desk.make_folder("/Muzyka");
        tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Muzyka"}, library));
        desk.make_folder("/Oczekujące/ok_computer_rip");
        desk.write_file("/Oczekujące/ok_computer_rip/track01.mp3", twa::trial::mp3({}, 201000ms));
        desk.write_file("/Oczekujące/ok_computer_rip/track02.mp3", twa::trial::mp3({}, 179200ms));
        desk.write_file("/Oczekujące/ok_computer_rip/track03.mp3", twa::trial::mp3({}, 240600ms));
        desk.web->script = {{"/ws/2/release/?", 200, R"({"releases": [{"id": "r-gb"}]})"},
                            {"/ws/2/release/r-gb?", 200, ok_release("r-gb", "g-ok", "OK Computer", "OK Computer", 1997, 1997, "GB", {2004, 1796, 2401}, names)}};

        Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

        shown.screen->options().furnish(twa::Furnish{false, false, false, false});
        shown.folder(2).go(Path{"/Muzyka"});
        shown.settle();
        shown.paste({"ok_computer_rip"}, true);

        twa::IntakeForm* window = shown.window();

        OUGHT(window != nullptr);

        if (window == nullptr) return;

        UNTIL(desk.loop, !window->intake()->recognizing());
        shown.settle();

        OUGHT(shown.item("ok_computer_rip").chosen);

        scene.press(*tal::Key::from_string("Ctrl+Enter"));
        shown.settle();

        const Path placed{"/Muzyka/Radiohead/OK Computer (1997)/01 - Airbag.mp3"};
        const twa::Track tagged = twa::track_of(placed, tal::wait(desk.loop, tal::meta::described(placed, tal::Port<tal::fs::Files>{desk.memory})), 2026);

        SAME(tagged.title, std::string{retag ? "Airbag" : ""});
        SAME(tagged.album, std::string{retag ? "OK Computer" : ""});
        SAME(tagged.number, retag ? std::optional<int>{1} : std::nullopt);
        SAME(tagged.release_id, std::string{retag ? "r-gb" : ""});

        if (!retag) continue;

        shown.screen->commands().find("undo")->run();
        shown.settle();

        const Path back{"/Oczekujące/ok_computer_rip/track01.mp3"};
        const twa::Track untagged = twa::track_of(back, tal::wait(desk.loop, tal::meta::described(back, tal::Port<tal::fs::Files>{desk.memory})), 2026);

        SAME(untagged.title, std::string{});
        SAME(untagged.release_id, std::string{});
    }
}

// An album copied into a library that corrects tags: the tags go into the tracks in the library,
// and those it came from stay as they were, byte for byte.
TRIAL("Arriving: an album copied in with its tags written leaves what it came from alone") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};
    twa::Library library{twa::Holding::music};
    twa::AlbumRelease release;
    twa::Arrival coming;

    library.retag = true;
    desk.make_folder("/Muzyka");
    tal::wait(desk.loop, twa::found_library(files, Path{"/Muzyka"}, library));
    desk.make_folder("/P/rip");
    desk.write_file("/P/rip/track01.mp3", twa::trial::mp3({}, 201000ms));

    const std::optional<tal::Bytes> was = tal::wait(desk.loop, desk.memory->read(Path{"/P/rip/track01.mp3"}));

    release.id = "r";
    release.title = "OK Computer";
    release.artist = "Radiohead";
    release.first_year = 1997;
    release.tracks.push_back(twa::Released{.number = 1, .title = "Airbag"});
    coming.entry = tal::wait(desk.loop, desk.memory->look(Path{"/P/rip"})).value();
    coming.known = twa::album_named(Path{"/Muzyka"}, Path{"/P/rip"}, twa::retagged(tal::wait(desk.loop, twa::album_tracks(files, Path{"/P/rip"}, 2026)), release), {}, 2026);
    coming.retag = release;

    twa::Operations queue;
    const std::shared_ptr<twa::Operation> made =
        queue.shelve(twa::Operation::Kind::copy, files, tal::wait(desk.loop, twa::shelving_of(files, Path{"/Muzyka"}, library, twa::Operation::Kind::copy, {coming}, twa::Options{}.vetting(), std::make_shared<twa::SieveMemory>(), 2026)));

    QUIETED(desk.loop);
    SAME(made->stage(), twa::Stage::done);
    OUGHT(tal::wait(desk.loop, desk.memory->read(Path{"/P/rip/track01.mp3"})) == was);

    const Path placed{"/Muzyka/Radiohead/OK Computer (1997)/01 - Airbag.mp3"};

    SAME(twa::track_of(placed, tal::wait(desk.loop, tal::meta::described(placed, files)), 2026).title, std::string{"Airbag"});
}

// W10f. What the person decided is remembered in the library (decisions.json), by the name and the
// size of the film, under the name it came with and the one it was given, as the review of the
// library meets it in its place; the same film coming again is given it at once, its chip saying
// so; one of another size is not.
TRIAL("Arriving: a film picked by hand, the same film coming again picked as before") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};

    furnish(desk);
    script_films(desk);

    {
        Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

        shown.paste({"Heat [1080p].mkv"}, false);

        twa::IntakeForm* window = shown.window();

        OUGHT(window != nullptr);

        if (window == nullptr) return;

        const std::size_t heat = shown.index("Heat [1080p].mkv");

        SAME(window->intake()->bound(heat), Bound::deciding);

        window->intake()->pick(heat, 0);
        shown.settle();
        scene.press(*tal::Key::from_string("Ctrl+Enter"));
        shown.settle();

        const auto& all = shown.screen->operations().all();

        OUGHT(!all.empty());

        if (!all.empty()) {
            SAME(twa::described(*all.back()), twa::said::operations::bring(1, "1", "Filmy"));
            OUGHT(!all.back()->tidying());
        }
    }

    const std::string kept = tal::text::of(tal::wait(desk.loop, desk.memory->read(Path{"/Filmy/.twa/decisions.json"})).value_or(tal::Bytes{}));
    const twa::Decisions read = twa::decisions_read(kept);

    SAME(read.size(), std::size_t{2});
    SAME(read.count(twa::decision_key(Path{"/Oczekujące/Heat [1080p].mkv"}, false, 1, 2026)), std::size_t{1});
    SAME(read.count(twa::decision_key(Path{"/Filmy/Heat (1995)"}, true, 1, 2026)), std::size_t{1});

    for (const auto& [key, decision] : read) SAME(decision, (twa::Decision{"tmdb", "949", {}, false, {}}));

    for (const bool same : {true, false}) {
        Scene again{{.screen = {140, 44}}};

        desk.write_file("/Oczekujące/Heat [1080p].mkv", same ? "h" : "hh");

        Shown shown{desk, again, tal::Port<tal::fs::Files>{desk.memory}};

        shown.paste({"Heat [1080p].mkv"}, false);

        twa::IntakeForm* window = shown.window();

        OUGHT(window != nullptr);

        if (window == nullptr) return;

        const std::size_t heat = shown.index("Heat [1080p].mkv");

        SAME(shown.item("Heat [1080p].mkv").remembered, same);

        if (!same) {
            SAME(window->intake()->bound(heat), Bound::deciding);

            continue;
        }

        SAME(shown.item("Heat [1080p].mkv").picked, std::optional<std::size_t>{0});

        window->point(heat);
        shown.settle();

        const std::vector<std::string> chips = window->pane().head().chips();

        OUGHT(std::find(chips.begin(), chips.end(), twa::said::intake::remembered_chip()) != chips.end());
    }
}

// An album coming in without two of the tracks its playlist lists says so by a chip, while no
// release is chosen for it; its playlist goes in with it.
TRIAL("Arriving: an album short of tracks its playlist lists") {
    Desk desk;
    Scene scene{{.screen = {150, 46}}};
    const std::string folder = "/Oczekujące/Kult";

    furnish(desk);
    desk.make_folder("/Muzyka");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Muzyka"}, twa::Library{twa::Holding::music}));
    desk.make_folder(folder);

    for (const auto& [number, title] : std::vector<std::pair<std::string, std::string>>{{"1", "Hej"}, {"2", "Axe"}, {"3", "Arahja"}})
        desk.write_file(folder + "/" + number + ".mp3", twa::trial::mp3({{"TPE2", "Kult"}, {"TALB", "Spokojnie"}, {"TIT2", title}, {"TRCK", number}, {"TDRC", "1988"}}, 200000ms));

    desk.write_file(folder + "/kult.m3u", "1.mp3\n2.mp3\n3.mp3\n4 - Krew.mp3\n5 - Tan.mp3\n");

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.folder(2).go(Path{"/Muzyka"});
    shown.settle();
    shown.paste({"Kult"}, true);

    twa::IntakeForm* window = shown.window();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    UNTIL(desk.loop, !window->intake()->recognizing());
    shown.settle();

    const twa::Intake::Item& one = shown.item("Kult");
    const std::vector<std::string> chips = window->pane().head().chips();

    SAME(one.known.order.absent, std::size_t{2});
    OUGHT(std::find(chips.begin(), chips.end(), twa::said::review::missing_chip("2")) != chips.end());
    OUGHT(std::any_of(one.files.begin(), one.files.end(), [](const twa::Sifted& file) { return file.place.ends_with("kult.m3u") && file.said.lot == twa::Lot::kept; }));

    scene.press(*tal::Key::from_string("Ctrl+Enter"));
    shown.settle();

    SAME(text_at(desk, "/Muzyka/Kult/Spokojnie (1988)/kult.m3u"), std::string{"01 - Hej.mp3\n02 - Axe.mp3\n03 - Arahja.mp3\n4 - Krew.mp3\n5 - Tan.mp3\n"});
}

// W10b. An album without tags with its album.nfo: MusicBrainz is asked for the release it names and
// for the releases of the group it names, and for the catalogue number the name of its folder
// gives; the release album.nfo names is chosen, and what speaks for it says album.nfo.
TRIAL("Arriving: an album named by its album.nfo and the catalogue number of its folder") {
    Desk desk;
    Scene scene{{.screen = {150, 46}}};
    const std::vector<std::string> names{"Airbag", "Paranoid Android", "Subterranean Homesick Alien"};
    const std::string folder = "/Oczekujące/Radiohead - OK Computer [NODATA 02]";

    furnish(desk);
    desk.make_folder("/Muzyka");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Muzyka"}, twa::Library{twa::Holding::music}));
    desk.make_folder(folder);
    desk.write_file(folder + "/track01.mp3", twa::trial::mp3({}, 201000ms));
    desk.write_file(folder + "/track02.mp3", twa::trial::mp3({}, 179200ms));
    desk.write_file(folder + "/track03.mp3", twa::trial::mp3({}, 240600ms));
    desk.write_file(folder + "/album.nfo", R"(<?xml version="1.0"?><album><title>OK Computer</title><musicbrainzalbumid>R-US</musicbrainzalbumid>
                                         <musicbrainzreleasegroupid>g-ok</musicbrainzreleasegroupid></album>)");
    desk.web->script = {
        {"&release-group=g-ok", 200, R"({"releases": [{"id": "r-gb"}, {"id": "r-us"}]})"},
        {"query=catno", 200, R"({"releases": [{"id": "r-ox"}]})"},
        {"/ws/2/release/r-gb?", 200, ok_release("r-gb", "g-ok", "OK Computer", "OK Computer", 1997, 1997, "GB", {2004, 1796, 2401}, names)},
        {"/ws/2/release/r-us?", 200, ok_release("r-us", "g-ok", "OK Computer", "OK Computer", 1997, 1997, "US", {2004, 1796, 2401}, names)},
        {"/ws/2/release/r-ox?", 200, ok_release("r-ox", "g-ox", "OK Computer OKNOTOK 1997 2017", "OK Computer OKNOTOK 1997 2017", 2017, 2017, "GB", {2004, 1796, 2401, 3000}, names)}};

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.folder(2).go(Path{"/Muzyka"});
    shown.settle();
    shown.paste({"Radiohead - OK Computer [NODATA 02]"}, false);

    twa::IntakeForm* window = shown.window();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    UNTIL(desk.loop, !window->intake()->recognizing());
    shown.settle();

    const twa::Intake::Item& one = shown.item("Radiohead - OK Computer [NODATA 02]");
    const auto asked = [&desk](const std::string& piece) {
        return std::count_if(desk.web->asked.begin(), desk.web->asked.end(), [&piece](const tal::net::Request& each) { return each.url.text().find(piece) != std::string::npos; });
    };

    OUGHT(one.album.has_value() && one.album->release.has_value());

    if (!one.album || !one.album->release) return;

    SAME(one.album->releases[*one.album->release].id, std::string{"r-us"});
    SAME(one.album->judged.verdict, twa::Verdict::certain);
    SAME(one.album->clues.catalog, std::string{"NODATA 02"});
    SAME(one.album->clues.described, (std::set<std::string>{"r-us", "g-ok"}));
    SAME(one.known.target, std::string{"Radiohead/OK Computer (1997)"});
    SAME(asked("catno%3A%22NODATA%2002%22"), std::ptrdiff_t{1});
    SAME(asked("/ws/2/recording/"), std::ptrdiff_t{0});

    window->point(shown.index("Radiohead - OK Computer [NODATA 02]"));
    scene.wait(0ms);

    const std::string& evidence = window->pane().tracks().evidence();

    OUGHT(evidence.find("✓ " + twa::said::intake::ev_nfo()) != std::string::npos);
}

// W8f: what comes in with a description of another film (Ronin bringing Heat's: another title,
// another year) is not chosen, the chip says why, its numbers do not name it; the source names it
// by its name, and the source's description takes the place of that one, which is left behind
// (moved in, it goes into the library's trash).
TRIAL("Arriving: a description of another film left behind, the source's in its place") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};

    furnish(desk);
    script_films(desk);
    desk.make_folder("/Oczekujące/Ronin.1998");
    desk.write_file("/Oczekujące/Ronin.1998/Ronin.1998.mkv", "r");
    desk.write_file("/Oczekujące/Ronin.1998/movie.nfo", R"(<?xml version="1.0"?><movie><title>Heat</title><year>1995</year><uniqueid type="tmdb">949</uniqueid></movie>)");

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.paste({"Ronin.1998"}, true);

    twa::IntakeForm* window = shown.window();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    const twa::Intake::Item& ronin = shown.item("Ronin.1998");

    SAME(ronin.known.misdescribed, std::string{"movie.nfo"});
    OUGHT(!ronin.chosen && ronin.known.known.empty());
    SAME(ronin.known.target, std::string{"Ronin (1998)/Ronin (1998).mkv"});

    const auto replacing = std::find_if(ronin.adds.begin(), ronin.adds.end(), [](const twa::Furnishing& one) { return one.to.same(Path{"/Filmy/Ronin (1998)/movie.nfo"}); });

    OUGHT(replacing != ronin.adds.end() && replacing->replacing.same(Path{"/Oczekujące/Ronin.1998/movie.nfo"}));
    OUGHT(scene.where(twa::said::review::misdescribed()).has_value());

    scene.press(Key{U' '});
    scene.wait(0ms);
    scene.press(*tal::Key::from_string("Ctrl+Enter"));
    shown.settle();

    const std::string nfo = text_at(desk, "/Filmy/Ronin (1998)/movie.nfo");

    OUGHT(nfo.find("<title>Ronin</title>") != std::string::npos && nfo.find("Heat") == std::string::npos);
    OUGHT(!on_disk(desk, "/Oczekujące/Ronin.1998/movie.nfo"));

    bool trashed = false;

    for (const tal::fs::Entry& one : tal::wait(desk.loop, desk.memory->list(twa::library_trash(Path{"/Filmy"}))))
        trashed = trashed || std::string{one.where.name()}.ends_with("-was-movie.nfo");

    OUGHT(trashed);
}

// W9a: the pane of an item longer than its room scrolls with PgDn and PgUp, its bar drawn at its
// right and the keys saying so; scrolled from its top, the head stays over the pane in one line,
// the title and the chips.
TRIAL("Arriving: the pane of an item scrolls, its head staying over it in one line") {
    Desk desk;
    Scene scene{{.screen = {140, 24}}};

    furnish(desk);

    for (int season = 1; season <= 5; ++season)
        for (int episode = 1; episode <= 2; ++episode) {
            const std::string number = "0" + std::to_string(season);

            desk.make_folder("/Oczekujące/Dark (2017)/Season " + number);
            desk.write_file("/Oczekujące/Dark (2017)/Season " + number + "/Dark S" + number + "E0" + std::to_string(episode) + ".mkv", std::string(static_cast<std::size_t>(100 + season * 10 + episode), 'x'));
        }

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.paste({"Dark (2017)"}, true);

    twa::IntakeForm* window = shown.window();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    const twa::ItemPane& pane = window->pane();
    const std::string episodes = " " + twa::said::shelf::episodes(10, "10") + " ";

    OUGHT(pane.scrolls());
    OUGHT(!pane.bar().raised());
    OUGHT(window->keys().find(twa::said::intake::keys_page()) != std::string::npos);
    OUGHT(scene.where(twa::said::intake::whither()).has_value());

    scene.press(Key{Code::pagedown});
    shown.settle();

    OUGHT(pane.view().top() > 0);
    OUGHT(pane.bar().raised());
    SAME(pane.bar().title(), std::string{"Dark (2017)"});
    OUGHT(scene.where(episodes).has_value() && scene.where(episodes)->y < scene.where("── " + twa::said::intake::files())->y);

    scene.press(Key{Code::pageup});
    shown.settle();

    SAME(pane.view().top(), std::size_t{0});
    OUGHT(!pane.bar().raised());
}

// W9a, R: while the sources are asked, an item not yet recognized says so with the spinner in the
// list and in its chips, and the top of the window, at its right, how far the recognizing got; the
// spinner turns a frame every tenth of a second, all in step; once the sources answer (at the pace
// each source keeps), none of it.
TRIAL("Arriving: an item being recognized says so with a turning spinner") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};

    furnish(desk);
    desk.web->hold();

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.paste({"Heat [1080p].mkv", "Solaris.1972.DVD"}, true);

    twa::IntakeForm* window = shown.window();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    const twa::Intake& intake = *window->intake();
    const std::size_t heat = shown.index("Heat [1080p].mkv");

    OUGHT(intake.recognizing());
    OUGHT(spinner_first(window->busy()));

    const std::optional<tal::Spot> busy = scene.where(window->busy());

    OUGHT(busy.has_value() && busy->x > 70);
    SAME(twa::bound_sign(intake, heat, twa::spinner_frame(3)), std::string{twa::spinner_frame(3)});

    window->point(heat);
    shown.settle();

    const std::vector<std::string> chips = window->pane().head().chips();
    const auto waiting = std::find_if(chips.begin(), chips.end(), [](const std::string& one) { return one.ends_with(" " + twa::said::intake::waiting_chip()); });

    OUGHT(waiting != chips.end() && spinner_first(*waiting));

    const std::string before = window->busy().substr(0, twa::spinner_frame(0).size());
    const std::optional<tal::Spot> sign = scene.where(before + " ");

    scene.wait(100ms);

    const std::string after = window->busy().substr(0, twa::spinner_frame(0).size());
    const std::vector<std::string> turned = window->pane().head().chips();

    OUGHT(after != before && spinner_first(after));
    OUGHT(std::find(turned.begin(), turned.end(), after + " " + twa::said::intake::waiting_chip()) != turned.end());
    OUGHT(sign.has_value());

    desk.web->release();
    UNTIL(desk.loop, !intake.recognizing());
    shown.settle();

    SAME(window->busy(), std::string{});
    OUGHT(!spinner_first(twa::bound_sign(intake, heat, twa::spinner_frame(0))));
}

// A whole series coming in, a folder of five seasons of two episodes each, stands in the window as
// the series it is: named by its title and year without the code of its first episode, its chips
// saying it is a series of ten episodes and giving no length, going into the folder of the series,
// its files each into its season. Carried in, every episode is in its season.
TRIAL("Arriving: a series of five seasons comes in as one series") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};

    furnish(desk);

    for (int season = 1; season <= 5; ++season)
        for (int episode = 1; episode <= 2; ++episode) {
            const std::string number = "0" + std::to_string(season);

            desk.make_folder("/Oczekujące/Dark (2017)/Season " + number);
            desk.write_file("/Oczekujące/Dark (2017)/Season " + number + "/Dark S" + number + "E0" + std::to_string(episode) + ".mkv", std::string(static_cast<std::size_t>(100 + season * 10 + episode), 'x'));
        }

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.paste({"Dark (2017)"}, true);

    twa::IntakeForm* window = shown.window();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    SAME(window->heading(), std::string{"Dark (2017)"});
    OUGHT(!scene.where("Dark (2017) · S01E01").has_value());
    OUGHT(scene.where(twa::said::intake::series_chip()).has_value());
    OUGHT(scene.where(twa::said::shelf::episodes(10, "10")).has_value());
    SAME(window->pane().head().whither(), std::string{"Dark (2017)/"});
    OUGHT(std::find(window->detail().begin(), window->detail().end(), "✔ Dark S04E02.mkv  → Season 04/Dark S04E02.mkv") != window->detail().end());
    OUGHT(std::find(window->detail().begin(), window->detail().end(), twa::said::intake::more_files("2")) != window->detail().end());

    scene.click(*scene.where(twa::said::intake::go("1")));
    shown.settle();

    for (int season = 1; season <= 5; ++season)
        for (int episode = 1; episode <= 2; ++episode) {
            const std::string number = "0" + std::to_string(season);

            OUGHT(on_disk(desk, "/Filmy/Dark (2017)/Season " + number + "/Dark S" + number + "E0" + std::to_string(episode) + ".mkv"));
        }
}

// W12c fix. A folder of one season, its episodes lying in it under a title without Polish letters,
// is a series TMDB spells with them: every episode goes into that series' folder, named by it,
// its subtitles with it, nothing left under the other spelling.
TRIAL("Arriving: a season's folder named without marks goes in as the series the source spells") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};

    furnish(desk);
    desk.secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";
    desk.web->script = {{"/search/tv", 200, R"({"results": [{"id": 83941, "name": "Ślepnąc od świateł", "original_name": "Ślepnąc od świateł", "first_air_date": "2018-10-26"}]})"},
                        {"/tv/83941", 200, R"({"episode_run_time": [50]})"}};

    const std::string from = "/Oczekujące/Slepnac.od.swiatel.2018.S01";

    desk.make_folder(from);
    desk.write_file(from + "/Slepnac.od.swiatel.2018.S01E04.mkv", "e4");
    desk.write_file(from + "/Slepnac.od.swiatel.2018.S01E05.mkv", "e5");
    desk.write_file(from + "/Slepnac.od.swiatel.2018.S01E05.pl.srt", "1");

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.paste({"Slepnac.od.swiatel.2018.S01"}, true);

    twa::IntakeForm* window = shown.window();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    SAME(window->pane().head().whither(), std::string{"Ślepnąc od świateł (2018)/"});
    OUGHT(scene.where(twa::said::intake::series_chip()).has_value());

    scene.click(*scene.where(twa::said::intake::go("1")));
    shown.settle();

    const std::string series = "/Filmy/Ślepnąc od świateł (2018)";

    OUGHT(on_disk(desk, series + "/Season 01/Ślepnąc od świateł S01E04.mkv"));
    OUGHT(on_disk(desk, series + "/Season 01/Ślepnąc od świateł S01E05.mkv"));
    OUGHT(on_disk(desk, series + "/Season 01/Ślepnąc od świateł S01E05.pl.srt"));
    OUGHT(!on_disk(desk, series + "/Slepnac.od.swiatel.2018.S01E05.mkv"));
    OUGHT(!on_disk(desk, "/Filmy/Slepnac od swiatel (2018)"));
    OUGHT(!on_disk(desk, from));
}

// A later season of a series named by the year it came out goes into the series the library holds
// under the year it began, as its season there; a remake of that title (its first season again)
// keeps a folder of its own.
TRIAL("Arriving: a later season under the year it came out joins the series there") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};

    furnish(desk);
    desk.make_folder("/Filmy/Nazwa (2016)/Season 01");
    desk.write_file("/Filmy/Nazwa (2016)/Season 01/Nazwa S01E01.mkv", "one");

    const std::string from = "/Oczekujące/Nazwa.2020.S03";

    desk.make_folder(from);
    desk.write_file(from + "/Nazwa.2020.S03E01.mkv", "three one");
    desk.write_file(from + "/Nazwa.2020.S03E02.mkv", "three two");
    desk.make_folder("/Oczekujące/Nazwa.2024.S01");
    desk.write_file("/Oczekujące/Nazwa.2024.S01/Nazwa.2024.S01E01.mkv", "remake one");
    desk.write_file("/Oczekujące/Nazwa.2024.S01/Nazwa.2024.S01E02.mkv", "remake two");

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.paste({"Nazwa.2020.S03", "Nazwa.2024.S01"}, true);

    OUGHT(shown.item("Nazwa.2020.S03").known.target.starts_with("Nazwa (2016)/Season 03/"));
    OUGHT(shown.item("Nazwa.2024.S01").known.target.starts_with("Nazwa (2024)/Season 01/"));

    scene.click(*scene.where(twa::said::intake::go("2")));
    shown.settle();

    OUGHT(on_disk(desk, "/Filmy/Nazwa (2016)/Season 03/Nazwa S03E01.mkv"));
    OUGHT(on_disk(desk, "/Filmy/Nazwa (2016)/Season 03/Nazwa S03E02.mkv"));
    OUGHT(on_disk(desk, "/Filmy/Nazwa (2024)/Season 01/Nazwa S01E01.mkv"));
    OUGHT(!on_disk(desk, "/Filmy/Nazwa (2020)"));
}

// A series seen with one episode of its season, which gets another while the folder of the series
// does not change: what comes in and what is reviewed checks the folder of the season too and
// counts both, a folder card takes what was seen; the season changed no more is not read again.
TRIAL("Arriving: a season filled after its series was seen") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};
    const auto measured = std::make_shared<twa::Measured>(desk.memory, true);
    const tal::Port<tal::fs::Files> files{measured};
    const std::string dark = "Dark (2017)";
    const auto fill = [&desk](const std::string& season, int episode) {
        tal::fs::Changing how;

        // A real disk stamps a folder that gets a file; the disk in memory does not.
        how.modified = std::chrono::system_clock::time_point{std::chrono::minutes{episode}};
        desk.write_file(season + "/Dark S01E0" + std::to_string(episode) + ".mkv", std::string(static_cast<std::size_t>(episode), 'e'));
        tal::wait(desk.loop, desk.memory->change(Path{season}, how));
    };
    const auto episodes = [&](const std::string& folder, bool checks) {
        twa::Recognition known{files, Path{"/Filmy"}, twa::Library{}};

        known.set_checks_beneath(checks);
        known.start(Path{folder}, tal::wait(desk.loop, desk.memory->list(Path{folder})));
        QUIETED(desk.loop);

        return known.of(dark)->episodes;
    };

    furnish(desk);

    for (const std::string folder : {"/Oczekujące", "/Filmy"}) {
        const std::string season = folder + "/" + dark + "/Season 01";

        desk.make_folder(season);
        fill(season, 1);

        SAME(episodes(folder, true), std::size_t{1});

        fill(season, 2);

        SAME(episodes(folder, false), std::size_t{1});
        SAME(episodes(folder, true), std::size_t{2});

        measured->reset();

        SAME(episodes(folder, true), std::size_t{2});
        SAME(measured->counts().lists, std::uint64_t{1});

        fill(season, 3);
    }

    const twa::Intake review{files, Path{"/Filmy"}, twa::Library{}, twa::Options{}.vetting(), {}, {}, {}};

    QUIETED(desk.loop);

    const auto reviewed = std::find_if(review.items().begin(), review.items().end(), [&dark](const twa::Intake::Item& one) { return one.name == dark; });

    OUGHT(reviewed != review.items().end() && reviewed->found.episodes == 3);

    Shown shown{desk, scene, files};

    shown.paste({dark}, false);

    SAME(shown.item(dark).found.episodes, std::size_t{3});
}

// An audiobook coming into a library of them: its series and narrator in the head, its files by
// their names; one nothing names waits, and is named by hand part by part in the pane: refused
// without an author, Tab going round the fields, then it goes in where its name lays it.
TRIAL("Arriving: an audiobook named by hand") {
    Desk desk;
    Scene scene{{.screen = {150, 44}}};
    const tal::Port<tal::fs::Files> files{desk.memory};
    twa::Library shelf;

    shelf.holding = twa::Holding::audiobooks;
    shelf.server = twa::Server::audiobookshelf;
    desk.make_folder("/Filmy");
    tal::wait(desk.loop, twa::found_library(files, Path{"/Filmy"}, shelf));
    desk.make_folder("/Oczekujące/potop");
    desk.make_folder("/Oczekujące/audiobook 7");
    desk.write_file("/Oczekujące/potop/1.mp3", twa::trial::mp3({{"TPE1", "Henryk Sienkiewicz"}, {"TALB", "Trylogia 2 - Potop"}, {"TCOM", "Anna Nowak"}, {"TIT2", "Rozdział 1"}, {"TRCK", "1/9"}}));
    desk.write_file("/Oczekujące/audiobook 7/a.mp3", twa::trial::mp3({}));

    Shown shown{desk, scene, files};

    shown.paste({"potop", "audiobook 7"}, true);

    twa::IntakeForm* window = shown.window();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    // The sources, silent here, are asked one book a second.
    UNTIL(desk.loop, !window->intake()->recognizing());
    shown.settle();
    SAME(window->intake()->bound(shown.index("audiobook 7")), Bound::deciding);
    window->point(shown.index("potop"));
    scene.wait(0ms);
    OUGHT(scene.where(twa::said::intake::series_said("Trylogia", "2")).has_value());
    OUGHT(scene.where("Anna Nowak").has_value());
    OUGHT(scene.where("→ 01 - Rozdział 1.mp3").has_value());

    window->point(shown.index("audiobook 7"));
    scene.wait(0ms);
    OUGHT(scene.where(twa::said::intake::narrator_none()).has_value());
    scene.press(Key{U'r', Mods{.alt = true}});
    shown.settle();

    const twa::ManualSection& manual = window->pane().manual();

    OUGHT(manual.of_book() && manual.field().focused());

    const std::vector<tal::Field*> fields = manual.fields();

    fields[1]->text = std::string{"Lalka"};
    scene.press(Key{Code::enter});
    SAME(*manual.note().text, twa::said::search::manual_unparsed_book());
    fields[0]->text = std::string{"Bolesław Prus"};
    fields[2]->text = std::string{"189"};
    scene.press(Key{Code::enter});
    SAME(*manual.note().text, twa::said::search::manual_unparsed_book());
    fields[2]->text = std::string{"1890"};
    fields[5]->text = std::string{"Jan Kowalski"};

    for (std::size_t at = 1; at <= 6; ++at) {
        scene.press(Key{Code::tab});
        OUGHT(fields[at % 6]->focused());
    }

    scene.press(Key{Code::enter});
    shown.settle();
    SAME(shown.item("audiobook 7").known.target, std::string{"Bolesław Prus/1890 - Lalka {Jan Kowalski}"});
    UNTIL(desk.loop, !window->intake()->recognizing());
    shown.settle();
    scene.press(Key{Code::enter, Mods{.ctrl = true}});
    shown.settle();

    for (const char* one : {"/Filmy/Bolesław Prus/1890 - Lalka {Jan Kowalski}/Lalka.mp3", "/Filmy/Henryk Sienkiewicz/Trylogia/Vol 2 - Potop {Anna Nowak}/01 - Rozdział 1.mp3"})
        OUGHT(tal::wait(desk.loop, desk.memory->look(Path{one})).has_value());

    OUGHT(!tal::wait(desk.loop, desk.memory->look(Path{"/Oczekujące/potop"})).has_value());
}

// A film that comes in under its Polish title while it lies in the library under its original
// one is named by the library's rule (the original, in the Latin script) and meets the film there.
TRIAL("Arriving: a film under its Polish title meets the one under its original title") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};

    furnish(desk);
    desk.secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";
    desk.web->script = {{"/search/movie", 200, R"({"results": [{"id": 311, "title": "Dawno temu w Ameryce", "original_title": "Once Upon a Time in America", "release_date": "1984-05-23"}]})"},
                        {"/movie/311", 200, R"({"runtime": 229, "release_dates": {"results": []}, "alternative_titles": {"titles": []}})"}};

    const std::string there = "/Filmy/Once Upon a Time in America (1984)/Once Upon a Time in America (1984).mkv";

    desk.make_folder("/Filmy/Once Upon a Time in America (1984)");
    desk.write_file(there, "old");
    desk.write_file("/Oczekujące/Dawno.temu.w.Ameryce.1984.mkv", "new release");

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.paste({"Dawno.temu.w.Ameryce.1984.mkv"}, true);

    twa::IntakeForm* window = shown.window();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    const twa::Intake::Item& coming = shown.item("Dawno.temu.w.Ameryce.1984.mkv");

    SAME(window->pane().head().whither(), std::string{"Once Upon a Time in America (1984)/Once Upon a Time in America (1984).mkv"});
    OUGHT(coming.clash.has_value());

    if (!coming.clash) return;

    SAME(coming.clash->present.text(), Path{there}.text());
    SAME(window->intake()->bound(0), Bound::clash);
}
