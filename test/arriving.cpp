#include <algorithm>
#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/clipboard.hpp"
#include "tal/controls.hpp"
#include "tal/desktop.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/scene.hpp"
#include "tal/text.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "folder.hpp"
#include "incoming.hpp"
#include "journal.hpp"
#include "library.hpp"
#include "operations.hpp"
#include "options.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "tidying.hpp"

// Films coming into a library: the releases of a film compared from many factors, the same bytes
// told by samples; entries pasted into a library planned as they come in (recognized, with their
// targets and the files of their names), carried in by the queue and taken back by the journal at
// once; a plain copy one key away; a film or a series that is there already, settled by its
// window; a coming in stopped half way.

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
using twa::TidyCard;
using twa::trial::Desk;

// The text of the file `where` on the disk of `desk`.
std::string text_at(Desk& desk, const std::string& where) { return tal::text::of(tal::wait(desk.loop, desk.memory->read(Path{where}))); }

// Whether `where` is on the disk of `desk`.
bool on_disk(Desk& desk, const std::string& where) {
    try {
        (void)tal::wait(desk.loop, desk.memory->look(Path{where}));
    } catch (const tal::Trouble&) {
        return false;
    }

    return true;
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
void furnished(Desk& desk) {
    desk.folder("/Filmy/Alien (1979)");
    desk.file("/Filmy/Alien (1979)/Alien (1979).mkv", "a");
    tal::wait(desk.loop, twa::founded(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, twa::Library{}));
    desk.folder("/Oczekujące/Solaris.1972.DVD");
    desk.file("/Oczekujące/Diuna.2021.2160p.WEB-DL.mkv", "dddd");
    desk.file("/Oczekujące/Diuna.2021.2160p.WEB-DL.pl.srt", "1");
    desk.file("/Oczekujące/Solaris.1972.DVD/Solaris.1972.DVD.mkv", "ssss");
    desk.file("/Oczekujące/Solaris.1972.DVD/poster.jpg", "p");
    desk.file("/Oczekujące/Heat [1080p].mkv", "h");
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
        screen->begun();
        settled();
        screen->workspace().lay("cols2");

        for (twa::Pane* one : screen->workspace().panes())
            if (one->cards().empty()) (void)screen->workspace().add(std::make_shared<twa::FolderCard>(files, Path{"/Filmy"}), *one);

        settled();
    }

    // Settles the loop of the desk and then the scene, twice.
    void settled() const {
        QUIETED(desk_.loop);
        scene_.wait(0ms);
        QUIETED(desk_.loop);
        scene_.wait(0ms);
    }

    // The folder card shown in the pane numbered `number`.
    [[nodiscard]] twa::FolderCard& folder(std::size_t number) const { return dynamic_cast<twa::FolderCard&>(*screen->workspace().panes()[number - 1]->card()); }

    // The entries named `names` of /Oczekujące, cut (`cut`) or copied, pasted into /Filmy with
    // Ctrl+V in the second pane; the plan of their coming in shows in the first. A second goes by,
// so that a click after it is no double click.
    void pasted(std::vector<std::string> names, bool cut) const {
        tal::Handed held;

        for (const std::string& one : names) held.paths.push_back(Path{"/Oczekujące"} / one);

        held.how = cut ? tal::Handing::cut : tal::Handing::copy;
        desk_.clipboard->files = held;
        screen->workspace().activate(*screen->workspace().panes()[1]);
        scene_.press(Key{U'v', Mods{.ctrl = true}});
        settled();
        scene_.wait(1s);
    }

    // The card of the plan of what comes in, active; none when there is none.
    [[nodiscard]] TidyCard* plan() const {
        twa::Pane* pane = screen->workspace().active();

        return pane != nullptr ? dynamic_cast<TidyCard*>(pane->card()) : nullptr;
    }

    // The item of the plan named `name`; the trial fails without one.
    [[nodiscard]] const TidyCard::Item& item(const std::string& name) const {
        static const TidyCard::Item none;
        const TidyCard* card = plan();

        OUGHT(card != nullptr);

        if (card == nullptr) return none;

        for (const TidyCard::Item& one : card->items())
            if (one.name == name) return one;

        OUGHT(false);

        return none;
    }

    // The index of the item of the plan named `name`.
    [[nodiscard]] std::size_t index(const std::string& name) const {
        const TidyCard* card = plan();
        std::size_t at = 0;

        while (card != nullptr && at < card->items().size() && card->items()[at].name != name) ++at;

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

    desk.file("/a.mkv", big);
    desk.file("/b.mkv", big);

    OUGHT(tal::wait(desk.loop, twa::same_bytes(files, Path{"/a.mkv"}, Path{"/b.mkv"})));

    big[big.size() / 2] = 'y';
    desk.file("/c.mkv", big);

    OUGHT(!tal::wait(desk.loop, twa::same_bytes(files, Path{"/a.mkv"}, Path{"/c.mkv"})));

    big[big.size() / 2] = 'x';
    big[big.size() / 4] = 'y';
    desk.file("/d.mkv", big);

    OUGHT(tal::wait(desk.loop, twa::same_bytes(files, Path{"/a.mkv"}, Path{"/d.mkv"})));

    desk.file("/e.mkv", "small");
    desk.file("/f.mkv", "smalL");
    desk.file("/g.mkv", "small");

    OUGHT(!tal::wait(desk.loop, twa::same_bytes(files, Path{"/e.mkv"}, Path{"/f.mkv"})));
    OUGHT(tal::wait(desk.loop, twa::same_bytes(files, Path{"/e.mkv"}, Path{"/g.mkv"})));
    OUGHT(!tal::wait(desk.loop, twa::same_bytes(files, Path{"/e.mkv"}, Path{"/a.mkv"})));
    OUGHT(!tal::wait(desk.loop, twa::same_bytes(files, Path{"/e.mkv"}, Path{"/none.mkv"})));

    desk.file("/h.mkv", std::string(static_cast<std::size_t>(3 * twa::sample_bytes), 'x'));
    desk.file("/i.mkv", std::string(static_cast<std::size_t>(5 * twa::sample_bytes), 'x'));

    OUGHT(!tal::wait(desk.loop, twa::same_bytes(files, Path{"/h.mkv"}, Path{"/i.mkv"})));
}

// A film coming whose title is in the root of the library under another year is another film: no
// clash; under its own year it is the one there.
TRIAL("Arriving: a film of the same title and another year is no clash") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};

    furnished(desk);
    desk.file("/Filmy/Heat (1986).mkv", "old heat");

    tal::fs::Entry coming = tal::wait(desk.loop, desk.memory->look(Path{"/Oczekujące/Heat [1080p].mkv"}));
    twa::Recognized known{Standing::moving, {}, "Heat [1080p].mkv", "Heat (1995)/Heat (1995).mkv"};

    known.name.title = "Heat";
    known.name.year = 1995;

    OUGHT(!tal::wait(desk.loop, twa::clash_of(files, Path{"/Filmy"}, coming, known, false, 2026)).has_value());

    desk.file("/Filmy/Heat (1995).mkv", "heat");

    OUGHT(tal::wait(desk.loop, twa::clash_of(files, Path{"/Filmy"}, coming, known, false, 2026)).has_value());
}

// Films cut and pasted into the library: a plan of their coming in instead of a move, the certain
// ones chosen with their targets, the one without a year to be decided; carried in, each goes to
// its target with the files of its name named after it and the rest of its folder beside it, the
// folder it came from taken away; the journal keeps it as one record, and Ctrl+Z takes it all back.
TRIAL("Arriving: films pasted into a library, planned, carried in and taken back") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};

    furnished(desk);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.pasted({"Diuna.2021.2160p.WEB-DL.mkv", "Diuna.2021.2160p.WEB-DL.pl.srt", "Solaris.1972.DVD", "Heat [1080p].mkv"}, true);

    TidyCard* plan = shown.plan();

    OUGHT(plan != nullptr && plan->incoming().has_value());

    if (plan == nullptr) return;

    OUGHT(!plan->recognizing());
    SAME(plan->items().size(), std::size_t{3});
    SAME(shown.item("Diuna.2021.2160p.WEB-DL.mkv").known.target, std::string{"Diuna (2021)/Diuna (2021).mkv"});
    OUGHT(shown.item("Diuna.2021.2160p.WEB-DL.mkv").chosen);
    OUGHT(!shown.item("Diuna.2021.2160p.WEB-DL.mkv").clash.has_value());
    SAME(shown.item("Solaris.1972.DVD").known.target, std::string{"Solaris (1972)/Solaris (1972).mkv"});
    SAME(shown.item("Heat [1080p].mkv").known.standing, Standing::deciding);
    OUGHT(!shown.item("Heat [1080p].mkv").chosen);
    SAME(plan->chosen(), std::size_t{2});
    OUGHT(scene.where(twa::said::incoming::heading("Filmy", "3")).has_value());
    OUGHT(scene.where(twa::said::incoming::run("2")).has_value());
    OUGHT(on_disk(desk, "/Oczekujące/Diuna.2021.2160p.WEB-DL.mkv"));

    scene.click(*scene.where(twa::said::incoming::run("2")));
    shown.settled();

    SAME(plan->stage(), TidyCard::Stage::queued);
    SAME(text_at(desk, "/Filmy/Diuna (2021)/Diuna (2021).mkv"), std::string{"dddd"});
    OUGHT(on_disk(desk, "/Filmy/Diuna (2021)/Diuna (2021).pl.srt"));
    SAME(text_at(desk, "/Filmy/Solaris (1972)/Solaris (1972).mkv"), std::string{"ssss"});
    OUGHT(on_disk(desk, "/Filmy/Solaris (1972)/poster.jpg"));
    OUGHT(!on_disk(desk, "/Oczekujące/Diuna.2021.2160p.WEB-DL.mkv"));
    OUGHT(!on_disk(desk, "/Oczekujące/Solaris.1972.DVD"));
    OUGHT(on_disk(desk, "/Oczekujące/Heat [1080p].mkv"));
    SAME(shown.screen->journal().records().size(), std::size_t{1});
    OUGHT(shown.screen->journal().records()[0].act == twa::Journal::Act::shelve);
    SAME(shown.screen->journal().entry(0, 1).text, twa::said::journal::shelve(2, "2"));

    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settled();

    SAME(text_at(desk, "/Oczekujące/Diuna.2021.2160p.WEB-DL.mkv"), std::string{"dddd"});
    OUGHT(on_disk(desk, "/Oczekujące/Diuna.2021.2160p.WEB-DL.pl.srt"));
    SAME(text_at(desk, "/Oczekujące/Solaris.1972.DVD/Solaris.1972.DVD.mkv"), std::string{"ssss"});
    OUGHT(on_disk(desk, "/Oczekujące/Solaris.1972.DVD/poster.jpg"));
    OUGHT(!on_disk(desk, "/Filmy/Diuna (2021)"));
    OUGHT(!on_disk(desk, "/Filmy/Solaris (1972)"));
}

// A copy into the library keeps what it came from, the subtitles of a film's name going with it
// unasked; a title given to the film without a year chooses it; K in the plan makes the plain copy
// instead, into the folder it was pasted on, and the plan goes; entries from inside the library
// move as they always did.
TRIAL("Arriving: copied in, a title given, a plain copy one key away") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};

    furnished(desk);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.pasted({"Heat [1080p].mkv", "Diuna.2021.2160p.WEB-DL.mkv"}, false);

    TidyCard* plan = shown.plan();

    OUGHT(plan != nullptr);

    if (plan == nullptr) return;

    plan->name("Heat [1080p].mkv", "Heat (1995)");
    shown.settled();

    SAME(shown.item("Heat [1080p].mkv").known.target, std::string{"Heat (1995)/Heat (1995).mkv"});
    OUGHT(shown.item("Heat [1080p].mkv").chosen);

    scene.click(*scene.where(twa::said::incoming::run("2")));
    shown.settled();

    SAME(text_at(desk, "/Filmy/Heat (1995)/Heat (1995).mkv"), std::string{"h"});
    OUGHT(on_disk(desk, "/Oczekujące/Heat [1080p].mkv"));
    OUGHT(on_disk(desk, "/Filmy/Diuna (2021)/Diuna (2021).mkv"));
    OUGHT(on_disk(desk, "/Filmy/Diuna (2021)/Diuna (2021).pl.srt"));
    OUGHT(on_disk(desk, "/Oczekujące/Diuna.2021.2160p.WEB-DL.pl.srt"));

    shown.pasted({"Solaris.1972.DVD"}, false);

    const TidyCard* second = shown.plan();
    const auto standing = [&shown](const TidyCard* card) {
        const std::vector<twa::Card*> all = shown.screen->workspace().cards();

        return std::find(all.begin(), all.end(), card) != all.end();
    };

    OUGHT(second != nullptr && second != plan);

    scene.press(Key{U'k'});
    shown.settled();

    OUGHT(!standing(second));
    OUGHT(on_disk(desk, "/Filmy/Solaris.1972.DVD/Solaris.1972.DVD.mkv"));

    const std::size_t cards = shown.screen->workspace().cards().size();

    desk.clipboard->files = tal::Handed{{Path{"/Filmy/Solaris.1972.DVD"}}, tal::Handing::cut};
    shown.screen->workspace().activate(*shown.screen->workspace().panes()[1]);
    shown.folder(2).go(Path{"/Filmy/Alien (1979)"});
    shown.settled();
    scene.press(Key{U'v', Mods{.ctrl = true}});
    shown.settled();

    SAME(shown.screen->workspace().cards().size(), cards);
    OUGHT(on_disk(desk, "/Filmy/Alien (1979)/Solaris.1972.DVD/Solaris.1972.DVD.mkv"));

    desk.file("/Oczekujące/VID_2024_wesele.mp4", "v");
    shown.screen->workspace().activate(*shown.screen->workspace().panes()[0]);
    shown.settled();
    shown.pasted({"VID_2024_wesele.mp4"}, false);

    TidyCard* snapshot = shown.plan();

    OUGHT(snapshot != nullptr);

    if (snapshot == nullptr) return;

    const bool before = shown.item("VID_2024_wesele.mp4").chosen;

    SAME(shown.item("VID_2024_wesele.mp4").known.standing, Standing::unknown);

    snapshot->toggle(shown.index("VID_2024_wesele.mp4"));

    SAME(shown.item("VID_2024_wesele.mp4").chosen, !before);
}

// A film coming in where it is already: compared, settled as proposed (two releases that cannot be
// told apart both stay) or as chosen in its window; Replace puts the one there into the library's
// trash and Ctrl+Z brings it back; Keep both names the second version; the same bytes copied in are
// skipped, and not chosen, moved in they go to the trash. A series there already gets only the
// episodes it misses.
TRIAL("Arriving: a film or a series already there, settled in its window") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};

    furnished(desk);
    desk.folder("/Filmy/Solaris (1972)");
    desk.file("/Filmy/Solaris (1972)/Solaris (1972).mkv", "old");
    desk.file("/Oczekujące/Solaris.1972.1080p.mkv", "new release");

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.pasted({"Solaris.1972.1080p.mkv"}, true);

    OUGHT(shown.plan() != nullptr);

    if (shown.plan() == nullptr) return;

    const TidyCard::Item& coming = shown.item("Solaris.1972.1080p.mkv");

    OUGHT(coming.clash.has_value());

    if (!coming.clash) return;

    SAME(coming.clash->present.text(), Path{"/Filmy/Solaris (1972)/Solaris (1972).mkv"}.text());
    SAME(coming.clash->settling, Settling::both);
    OUGHT(scene.where(twa::said::incoming::clashes("1")).has_value());

    shown.plan()->ask(shown.index("Solaris.1972.1080p.mkv"));
    shown.settled();

    twa::ClashForm* window = shown.top<twa::ClashForm>();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    SAME(window->offered(), (std::vector<Settling>{Settling::both, Settling::replace, Settling::discard, Settling::skip}));
    OUGHT(scene.where(twa::said::incoming::there_column()).has_value());

    scene.click(*scene.where("[ " + twa::said::incoming::answer_replace() + " ]"));
    shown.settled();

    OUGHT(shown.top<twa::ClashForm>() == nullptr);
    SAME(shown.item("Solaris.1972.1080p.mkv").clash->settling, Settling::replace);

    scene.click(*scene.where(twa::said::incoming::run("1")));
    shown.settled();

    SAME(text_at(desk, "/Filmy/Solaris (1972)/Solaris (1972).mkv"), std::string{"new release"});

    const std::vector<tal::fs::Entry> trash = tal::wait(desk.loop, desk.memory->list(twa::library_trash(Path{"/Filmy"})));

    SAME(trash.size(), std::size_t{1});
    SAME(text_at(desk, trash.front().where.text()), std::string{"old"});

    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settled();

    SAME(text_at(desk, "/Filmy/Solaris (1972)/Solaris (1972).mkv"), std::string{"old"});
    SAME(text_at(desk, "/Oczekujące/Solaris.1972.1080p.mkv"), std::string{"new release"});

    shown.pasted({"Solaris.1972.1080p.mkv"}, false);
    scene.click(*scene.where(twa::said::incoming::run("1")));
    shown.settled();

    SAME(text_at(desk, "/Filmy/Solaris (1972)/Solaris (1972) - 2.mkv"), std::string{"new release"});
    SAME(text_at(desk, "/Filmy/Solaris (1972)/Solaris (1972).mkv"), std::string{"old"});

    desk.file("/Oczekujące/Alien.1979.mkv", "a");
    shown.pasted({"Alien.1979.mkv"}, false);

    SAME(shown.item("Alien.1979.mkv").clash->settling, Settling::skip);
    OUGHT(!shown.item("Alien.1979.mkv").chosen);

    shown.pasted({"Alien.1979.mkv"}, true);

    OUGHT(shown.item("Alien.1979.mkv").clash.has_value() && shown.item("Alien.1979.mkv").clash->comparison.same);
    SAME(shown.item("Alien.1979.mkv").clash->settling, Settling::discard);

    scene.click(*scene.where(twa::said::incoming::run("1")));
    shown.settled();

    OUGHT(!on_disk(desk, "/Oczekujące/Alien.1979.mkv"));
    SAME(text_at(desk, "/Filmy/Alien (1979)/Alien (1979).mkv"), std::string{"a"});

    desk.folder("/Filmy/Poirot (1989)/Season 01");
    desk.file("/Filmy/Poirot (1989)/Season 01/Poirot S01E01 - The Adventure of the Clapham Cook.mkv", "1");
    desk.folder("/Oczekujące/Poirot (1989)/Season 01");
    desk.file("/Oczekujące/Poirot (1989)/Season 01/Poirot (1989) S01E01 - The Adventure of the Clapham Cook.mkv", "1");
    desk.file("/Oczekujące/Poirot (1989)/Season 01/Poirot (1989) S01E02 - Murder in the Mews.mkv", "2");
    desk.file("/Oczekujące/Poirot (1989)/Season 01/Poirot (1989) S01E02 - Murder in the Mews.pl.srt", "s");
    shown.pasted({"Poirot (1989)"}, true);

    const TidyCard::Item& series = shown.item("Poirot (1989)");

    OUGHT(series.clash.has_value() && series.clash->series);

    if (!series.clash) return;

    SAME(series.clash->episodes_there, std::size_t{1});
    SAME(series.clash->episodes_coming, std::size_t{2});
    SAME(series.clash->episodes_both, std::size_t{1});

    scene.click(*scene.where(twa::said::incoming::run("1")));
    shown.settled();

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

    furnished(desk);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.slow}};

    shown.pasted({"Diuna.2021.2160p.WEB-DL.mkv", "Solaris.1972.DVD"}, true);

    OUGHT(shown.plan() != nullptr);

    desk.slow->freeze();
    scene.click(*scene.where(twa::said::incoming::run("2")));
    shown.settled();

    OUGHT(desk.slow->stalled() > 0);

    for (int turns = 0; turns < 40 && !on_disk(desk, "/Filmy/Diuna (2021)/Diuna (2021).mkv"); ++turns) {
        desk.slow->thaw();
        desk.slow->freeze();
        shown.settled();
    }

    const std::shared_ptr<twa::Operation> going = shown.screen->operations().all().back();

    OUGHT(!going->finished());

    going->cancel();
    desk.slow->thaw();
    shown.settled();

    OUGHT(on_disk(desk, "/Filmy/Diuna (2021)/Diuna (2021).mkv"));
    OUGHT(!on_disk(desk, "/Filmy/Solaris (1972)/Solaris (1972).mkv"));
    SAME(shown.screen->journal().records().size(), std::size_t{1});

    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settled();

    OUGHT(on_disk(desk, "/Oczekujące/Diuna.2021.2160p.WEB-DL.mkv"));
    OUGHT(!on_disk(desk, "/Filmy/Diuna (2021)"));
}

namespace {

// A coming in of Diuna into /Filmy of `desk`, moved, through `files`: its folder made, the film
// and its subtitles placed under their names.
twa::Operation::Shelving diuna_coming(Desk& desk, const tal::Port<tal::fs::Files>& files) {
    twa::Operation::Shelving made;

    made.before.push_back(twa::Operation::Trace{twa::Operation::Deed::made, {}, Path{"/Filmy/Diuna (2021)"}, {}, {}, {}});
    made.placings.push_back(twa::Operation::Placing{tal::wait(desk.loop, files->look(Path{"/Oczekujące/Diuna.2021.2160p.WEB-DL.mkv"})), Path{"/Filmy/Diuna (2021)/Diuna (2021).mkv"}});
    made.placings.push_back(twa::Operation::Placing{tal::wait(desk.loop, files->look(Path{"/Oczekujące/Diuna.2021.2160p.WEB-DL.pl.srt"})), Path{"/Filmy/Diuna (2021)/Diuna (2021).pl.srt"}});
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

    furnished(desk);
    desk.folder("/Filmy/Diuna (2021)");
    desk.file("/Filmy/Diuna (2021)/Diuna (2021).mkv", "stary");

    twa::Operation::Shelving coming = diuna_coming(desk, files);

    coming.before = {twa::Operation::Trace{twa::Operation::Deed::trashed, Path{"/Filmy/Diuna (2021)/Diuna (2021).mkv"}, {}, {}, {}, {}}};

    auto queue = std::make_shared<twa::Operations>();

    desk.slow->freeze();
    (void)queue->shelve(twa::Operation::Kind::move, files, coming);

    const auto arrived = [&desk] {
        try {
            return tal::text::of(tal::wait(desk.loop, desk.memory->read(Path{"/Filmy/Diuna (2021)/Diuna (2021).mkv"}))) == "dddd";
        } catch (const tal::Trouble&) {
            return false;
        }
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

    tal::wait(desk.loop, twa::taken_back(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, std::make_shared<twa::TidyLog>(*log)));

    SAME(tal::text::of(tal::wait(desk.loop, desk.memory->read(Path{"/Filmy/Diuna (2021)/Diuna (2021).mkv"}))), std::string{"stary"});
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

    furnished(desk);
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
    shown.settled();

    OUGHT(on_disk(desk, "/Filmy/Diuna (2021)/Diuna (2021).pl.srt"));
    OUGHT(!on_disk(desk, "/Oczekujące/Diuna.2021.2160p.WEB-DL.pl.srt"));
    OUGHT(!tal::wait(desk.loop, twa::pending_tidy(files, Path{"/Filmy"})).has_value());
    SAME(std::string{twa::act_name(shown.screen->journal().records().back().act)}, std::string{"shelve"});

    tal::wait(desk.loop, files->move(Path{"/Filmy/Diuna (2021)/Diuna (2021).mkv"}, Path{"/Oczekujące/Diuna.2021.2160p.WEB-DL.mkv"}));
    tal::wait(desk.loop, files->move(Path{"/Filmy/Diuna (2021)/Diuna (2021).pl.srt"}, Path{"/Oczekujące/Diuna.2021.2160p.WEB-DL.pl.srt"}));
    desk.gone("/Filmy/Diuna (2021)");
    cut_short(desk);
    shown.folder(2).refresh();
    shown.settled();
    scene.wait(1s);

    const std::optional<twa::TidyLog> again = tal::wait(desk.loop, twa::pending_tidy(files, Path{"/Filmy"}));

    OUGHT(again.has_value());

    if (!again) return;

    scene.click(*scene.where(twa::said::tidy::take_back(std::to_string(again->done()))));
    shown.settled();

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

    furnished(desk);

    Shown shown{desk, scene, files};
    twa::Operation::Shelving onto = diuna_coming(desk, files);

    onto.before.clear();
    onto.placings.resize(1);
    onto.placings.front().to = Path{"/Filmy/Alien (1979)/Alien (1979).mkv"};

    const std::shared_ptr<twa::Operation> clashing = shown.screen->operations().shelve(twa::Operation::Kind::move, files, onto);

    UNTIL(desk.loop, clashing->question().has_value());
    OUGHT(tal::wait(desk.loop, twa::pending_tidy(files, Path{"/Filmy"})).has_value());

    shown.folder(2).refresh();
    shown.settled();

    OUGHT(shown.folder(2).interrupted() == nullptr);
    OUGHT(!scene.where(twa::said::tidy::finish("1")).has_value());

    clashing->answer(twa::Answer::abort);
    shown.settled();

    OUGHT(clashing->finished() && shown.folder(2).interrupted() == nullptr);
}

// W8a. A coming in that stopped on a trouble (its subtitles gone) has its record in the journal,
// the steps it did noted so in its log; finished once the subtitles are back, the record of the
// finishing has only the step that was left.
TRIAL("Arriving: stopped on a trouble, then finished, each step in one record") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};
    const tal::Port<tal::fs::Files> files{desk.memory};

    furnished(desk);

    Shown shown{desk, scene, files};
    const std::shared_ptr<twa::Operation> coming = shown.screen->operations().shelve(twa::Operation::Kind::move, files, diuna_coming(desk, files));

    desk.gone("/Oczekujące/Diuna.2021.2160p.WEB-DL.pl.srt");
    UNTIL(desk.loop, coming->question().has_value());

    SAME(coming->question()->concern, twa::Question::Concern::trouble);

    coming->answer(twa::Answer::abort);
    shown.settled();

    const std::optional<twa::TidyLog> log = tal::wait(desk.loop, twa::pending_tidy(files, Path{"/Filmy"}));

    SAME(coming->stage(), twa::Stage::failed);
    SAME(shown.screen->journal().records().back().steps.size(), std::size_t{2});
    OUGHT(log.has_value() && log->steps[0].noted && log->steps[1].noted && !log->steps[2].noted);

    desk.file("/Oczekujące/Diuna.2021.2160p.WEB-DL.pl.srt", "napisy");
    shown.folder(2).refresh();
    shown.settled();

    OUGHT(shown.folder(2).interrupted() != nullptr);

    shown.folder(2).resume();
    shown.settled();

    OUGHT(on_disk(desk, "/Filmy/Diuna (2021)/Diuna (2021).pl.srt"));
    SAME(shown.screen->journal().records().back().steps.size(), std::size_t{1});
    SAME(shown.screen->journal().records().back().steps.front().trace.to.text(), std::string{"/Filmy/Diuna (2021)/Diuna (2021).pl.srt"});
}

// W8b. A film coming in with a folder full of junk and a program beside it: the film, its
// subtitles and its poster go in; the note, the link, the sample, a picture not named as artwork
// and the program stay where they were, and so does the folder they came in, which the move does
// not take away. An entry not recognized goes in file by file, its folders made, its junk left; one
// with no junk is taken away whole, its folders the deepest first.
TRIAL("Arriving: the sieve leaves the junk and the programs where they were") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};
    const std::string film = "\x1A\x45\xDF\xA3" + std::string(4096, 'f');

    desk.folder("/Filmy");
    tal::wait(desk.loop, twa::founded(files, Path{"/Filmy"}, twa::Library{}));
    desk.folder("/In/Dune.2024/Sample");
    desk.file("/In/Dune.2024/Dune.2024.mkv", film);
    desk.file("/In/Dune.2024/Dune.2024.pl.srt", "1");
    desk.file("/In/Dune.2024/poster.jpg", "p");
    desk.file("/In/Dune.2024/RARBG.txt", "r");
    desk.file("/In/Dune.2024/www.YTS.url", "u");
    desk.file("/In/Dune.2024/screen1.jpg", "s");
    desk.file("/In/Dune.2024/setup.mkv", "MZ program");
    desk.file("/In/Dune.2024/Sample/sample.mkv", film);
    desk.folder("/In/Odd/sub");
    desk.file("/In/Odd/a.mkv", film);
    desk.file("/In/Odd/notes.txt", "n");
    desk.file("/In/Odd/sub/b.srt", "1");
    desk.folder("/In/Clean/sub");
    desk.file("/In/Clean/sub/c.srt", "1");

    const twa::Arrival dune{tal::wait(desk.loop, files->look(Path{"/In/Dune.2024"})), twa::Recognized{twa::Standing::moving, {}, "Dune.2024", "Dune (2024)/Dune (2024).mkv"}};
    const twa::Arrival odd{tal::wait(desk.loop, files->look(Path{"/In/Odd"})), twa::Recognized{twa::Standing::unknown}};
    const twa::Arrival clean{tal::wait(desk.loop, files->look(Path{"/In/Clean"})), twa::Recognized{twa::Standing::unknown}};
    const twa::Operation::Shelving made = tal::wait(desk.loop, twa::shelving_of(files, Path{"/Filmy"}, twa::Library{}, twa::Operation::Kind::move, {dune, odd, clean}, twa::Options{}.vetting(), 2026));
    std::vector<std::string> targets;

    for (const twa::Operation::Placing& one : made.placings) targets.push_back(one.to.text());

    std::sort(targets.begin(), targets.end());

    SAME(targets, (std::vector<std::string>{"/Filmy/Clean/sub/c.srt", "/Filmy/Dune (2024)/Dune (2024).mkv", "/Filmy/Dune (2024)/Dune (2024).pl.srt", "/Filmy/Dune (2024)/poster.jpg", "/Filmy/Odd/a.mkv",
                                            "/Filmy/Odd/sub/b.srt"}));

    auto queue = std::make_shared<twa::Operations>();
    const std::shared_ptr<twa::Operation> going = queue->shelve(twa::Operation::Kind::move, files, made);

    QUIETED(desk.loop);

    SAME(going->stage(), twa::Stage::done);

    for (const char* in : {"/Filmy/Dune (2024)/Dune (2024).mkv", "/Filmy/Odd/sub/b.srt", "/In/Dune.2024/RARBG.txt", "/In/Dune.2024/www.YTS.url", "/In/Dune.2024/screen1.jpg", "/In/Dune.2024/setup.mkv",
                           "/In/Dune.2024/Sample/sample.mkv", "/In/Odd/notes.txt"})
        OUGHT(on_disk(desk, in));

    for (const char* out : {"/In/Dune.2024/Dune.2024.mkv", "/In/Odd/sub", "/In/Clean", "/Filmy/Dune (2024)/RARBG.txt", "/Filmy/Dune (2024)/Sample", "/Filmy/Odd/notes.txt"}) OUGHT(!on_disk(desk, out));
}
