#include <algorithm>
#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/clipboard.hpp"
#include "tal/desktop.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/key.hpp"
#include "tal/meta.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/scene.hpp"
#include "tal/text.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "album.hpp"
#include "desk.hpp"
#include "folder.hpp"
#include "following.hpp"
#include "itemforms.hpp"
#include "journal.hpp"
#include "library.hpp"
#include "music.hpp"
#include "pictures.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "sheet.hpp"
#include "sieve.hpp"
#include "workspace.hpp"
#include "searching.hpp"

// The card of an album of a library of music: how it lies, its releases from MusicBrainz weighed
// and chosen by a digit, its tracks now and after the tags, a title changed in its row, the tags
// written at once and taken back by the journal; the covers of the Cover Art Archive chosen, kept
// as cover.jpg and taken back. W7a: the card beside follows the active folder card, the album in
// a library of music and the properties elsewhere.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Mods;
using tal::Path;
using tal::testing::Scene;
using twa::AlbumCard;
using twa::Journal;
using twa::trial::Desk;
using twa::trial::mp3;
using Line = twa::trial::ScriptedWeb::Line;

// The text of the file `where` on the disk of `desk`.
std::string text_at(Desk& desk, const std::string& where) { return tal::text::of(tal::wait(desk.loop, desk.memory->read(Path{where}))); }

// The track at `where` on the disk of `desk` as its tags say it.
twa::Track track_at(Desk& desk, const std::string& where) {
    const tal::meta::Description told = tal::wait(desk.loop, tal::meta::described(Path{where}, tal::Port<tal::fs::Files>{desk.memory}));

    return twa::track_of(Path{where}, told, 2026);
}

// The library of music /Muzyka: the nocturnes of Chopin in their folder, two tracks named only by
// their numbers, with a cover.
void stocked(Desk& desk) {
    desk.folder("/Muzyka/Chopin/Nokturny (1996)");
    desk.file("/Muzyka/Chopin/Nokturny (1996)/01 - Track 1.mp3", mp3({{"TPE2", "Chopin"}, {"TALB", "Nokturny"}, {"TIT2", "Track 1"}, {"TRCK", "1"}, {"TDRC", "1996-03-01"}}));
    desk.file("/Muzyka/Chopin/Nokturny (1996)/02 - Track 2.mp3", mp3({{"TPE2", "Chopin"}, {"TALB", "Nokturny"}, {"TIT2", "Track 2"}, {"TRCK", "2"}, {"TDRC", "1996-03-01"}}));
    desk.file("/Muzyka/Chopin/Nokturny (1996)/cover.jpg", "old cover");
    tal::wait(desk.loop, twa::founded(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Muzyka"}, twa::Library{twa::Holding::music}));
}

// MusicBrainz and the Cover Art Archive as the script of the network gives them: one release of
// the nocturnes with the titles of the tracks, its front cover.
void scripted(Desk& desk) {
    desk.web->script = {
        Line{"/ws/2/release/?", 200, R"({"releases": [{"id": "r-1"}]})"},
        Line{"/ws/2/release/r-1?", 200,
             R"({"id": "r-1", "title": "Nokturny", "date": "1996", "country": "DE", "artist-credit": [{"name": "Chopin"}], "release-group": {"id": "g-1", "first-release-date": "1996"},
                 "media": [{"position": 1, "format": "CD", "tracks": [{"position": 1, "title": "Nokturn b-moll", "recording": {"id": "rec-1"}}, {"position": 2, "title": "Nokturn Es-dur", "recording": {"id": "rec-2"}}]}]})"},
        Line{"coverartarchive.org/release/r-1", 200, R"({"images": [{"front": true, "image": "https://c/front.jpg", "thumbnails": {"250": "https://c/front-250.jpg", "1200": "https://c/front-1200.jpg"}}]})"},
        Line{"https://c/front-250.jpg", 200, std::string{twa::pictures::tmdb}},
        Line{"https://c/front-1200.jpg", 200, "new cover"},
    };
}

// A screen over the disk of `desk`, home at /Muzyka/Chopin, in two columns, shown on `scene`.
struct Shown {
    Shown(Desk& desk, Scene& scene) : document(scene.time()), desk_(desk), scene_(scene) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<twa::Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                               tal::Port<tal::Desktop>{desk.desktop}, Path{"/Muzyka/Chopin"}, std::nullopt, twa::trial::settings_of(desk));
        (void)layers->open(screen);
        scene.show(document);
        screen->begun();
        settled();
        screen->workspace().lay("cols2");
        settled();
    }

    // Settles the loop of the desk and then the scene, twice.
    void settled() const {
        QUIETED(desk_.loop);
        scene_.wait(0ms);
        QUIETED(desk_.loop);
        scene_.wait(0ms);
    }

    // Points the folder card at `name` and opens the card beside it with Alt+I, which becomes
    // active; an album card once the sources answered it (one question a second).
    void opened(std::string_view name) const {
        screen->workspace().activate(*screen->workspace().panes()[0]);
        folder().point(name);
        settled();
        scene_.press(Key{U'i', Mods{.alt = true}});
        settled();
        screen->workspace().activate(*screen->workspace().panes()[1]);
        settled();

        if (AlbumCard* card = album()) UNTIL(desk_.loop, card->stage() == AlbumCard::Stage::ready && !card->asking());

        settled();
    }

    // The folder card of the first pane.
    [[nodiscard]] twa::FolderCard& folder() const { return dynamic_cast<twa::FolderCard&>(*screen->workspace().panes()[0]->card()); }

    // The card of the second pane, an album card or none.
    [[nodiscard]] AlbumCard* album() const { return dynamic_cast<AlbumCard*>(screen->workspace().panes()[1]->card()); }

    // The view of the album card of the second pane.
    [[nodiscard]] twa::AlbumView& view() const { return dynamic_cast<twa::AlbumView&>(*screen->workspace().panes()[1]->view()); }

    // The line of the view that holds `text`, or none.
    [[nodiscard]] std::optional<std::size_t> line_with(const std::string& text) const {
        const std::vector<std::string> lines = view().lines();

        for (std::size_t at = 0; at < lines.size(); ++at)
            if (lines[at].find(text) != std::string::npos) return at;

        return std::nullopt;
    }

    // Whether the state in the head of the view holds `text`.
    [[nodiscard]] bool standing_has(const std::string& text) const { return view().standing().text->find(text) != std::string::npos; }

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

// Alt+I on an album in a library of music: the album card, its state and the release MusicBrainz
// gives, chosen as close; the tracks now and after the tags. Enter on a track changes its title in
// its row; the digit leaves the release and takes it again; Ctrl+S writes the tags of both tracks
// at once, the date of the file kept where the year stays, one record of the journal that Ctrl+Z
// takes back and Ctrl+Y does again.
TRIAL("Album: the card of an album, its tags written and taken back") {
    Desk desk;
    Scene scene{{.screen = {150, 44}}};

    stocked(desk);
    scripted(desk);

    Shown shown{desk, scene};

    shown.opened("Nokturny (1996)");

    AlbumCard* card = shown.album();

    OUGHT(card != nullptr);

    if (card == nullptr) return;

    SAME(card->tracks().size(), std::size_t{2});
    SAME(card->releases().size(), std::size_t{1});
    SAME(card->picked(), std::optional<std::size_t>{0});
    SAME(card->cover(), tal::bytes("old cover"));
    OUGHT(card->cover_there());
    OUGHT(shown.line_with("Track 1  → Nokturn b-moll").has_value());
    OUGHT(shown.standing_has(twa::said::album::releases(1, "1")));
    OUGHT(shown.line_with(twa::said::album::in_place()).has_value());
    SAME(card->changes(), std::size_t{2});

    const std::optional<std::size_t> second = shown.line_with("Track 2  → Nokturn Es-dur");

    OUGHT(second.has_value());

    shown.view().table().current = second.value_or(0);
    scene.press(Key{Code::enter});
    scene.wait(0ms);

    OUGHT(shown.view().editor() != nullptr);

    if (shown.view().editor() != nullptr) shown.view().editor()->text = "Nokturn Es-dur op. 9 nr 2";

    scene.press(Key{Code::enter});
    shown.settled();

    OUGHT(shown.view().editor() == nullptr);
    OUGHT(shown.line_with("Track 2  → Nokturn Es-dur op. 9 nr 2").has_value());

    scene.press(Key{U'1'});
    shown.settled();

    SAME(card->picked(), std::optional<std::size_t>{});
    SAME(card->changes(), std::size_t{1});

    scene.press(Key{U'1'});
    scene.press(Key{U's', Mods{.ctrl = true}});
    shown.settled();

    const twa::Track first = track_at(desk, "/Muzyka/Chopin/Nokturny (1996)/01 - Track 1.mp3");
    const twa::Track other = track_at(desk, "/Muzyka/Chopin/Nokturny (1996)/02 - Track 2.mp3");

    SAME(first.title, std::string{"Nokturn b-moll"});
    SAME(first.recording_id, std::string{"rec-1"});
    SAME(first.numbers, std::optional<int>{2});
    SAME(first.date, std::string{"1996-03-01"});
    SAME(other.title, std::string{"Nokturn Es-dur op. 9 nr 2"});
    SAME(shown.screen->journal().records().size(), std::size_t{1});
    OUGHT(shown.screen->journal().records()[0].act == Journal::Act::alter);
    OUGHT(shown.standing_has(twa::said::album::written("2")));
    SAME(card->changes(), std::size_t{0});

    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settled();

    SAME(track_at(desk, "/Muzyka/Chopin/Nokturny (1996)/01 - Track 1.mp3").title, std::string{"Track 1"});
    SAME(track_at(desk, "/Muzyka/Chopin/Nokturny (1996)/01 - Track 1.mp3").recording_id, std::string{});
    SAME(track_at(desk, "/Muzyka/Chopin/Nokturny (1996)/02 - Track 2.mp3").title, std::string{"Track 2"});

    scene.press(Key{U'y', Mods{.ctrl = true}});
    shown.settled();

    SAME(track_at(desk, "/Muzyka/Chopin/Nokturny (1996)/02 - Track 2.mp3").title, std::string{"Nokturn Es-dur op. 9 nr 2"});
}

// "Search…" opens the window that searches MusicBrainz for it, by its artist and
// title from the tags, asked at once: the release it knows. Another title typed is asked once the
// typing rests and gives another release, with its tracks beside it; chosen, it joins the releases
// of the card, picked for the tags, the titles of its tracks after the arrows.
TRIAL("Album: another release found by a search") {
    Desk desk;
    Scene scene{{.screen = {150, 44}}};

    stocked(desk);
    scripted(desk);
    desk.web->script.insert(desk.web->script.begin(), Line{"Nocturnes", 200, R"({"releases": [{"id": "r-2"}]})"});
    desk.web->script.insert(desk.web->script.begin(),
                            Line{"/ws/2/release/r-2?", 200,
                                 R"({"id": "r-2", "title": "Nocturnes", "date": "2001", "country": "PL", "artist-credit": [{"name": "Chopin"}], "release-group": {"id": "g-2", "first-release-date": "2001"},
                                     "media": [{"position": 1, "format": "CD", "tracks": [{"position": 1, "title": "Nocturne in B-flat minor", "recording": {"id": "rec-3"}}, {"position": 2, "title": "Nocturne in E-flat major", "recording": {"id": "rec-4"}}]}]})"});

    Shown shown{desk, scene};

    shown.opened("Nokturny (1996)");

    AlbumCard* card = shown.album();

    OUGHT(card != nullptr);

    if (card == nullptr) return;

    const std::optional<tal::Spot> search = scene.where(twa::said::album::search());

    OUGHT(search.has_value());

    if (!search) return;

    scene.click(*search);
    shown.settled();

    auto* form = shown.top<twa::AlbumSearchForm>();

    OUGHT(form != nullptr);

    if (form == nullptr) return;

    UNTIL(desk.loop, !form->searching());
    shown.settled();

    SAME(*form->artist().text, std::string{"Chopin"});
    SAME(*form->album().text, std::string{"Nokturny"});
    SAME(form->found().size(), std::size_t{1});

    form->album().text = std::string{"Nocturnes"};
    shown.settled();

    SAME(form->found().front().id, std::string{"r-1"});

    UNTIL(desk.loop, form->found().size() == std::size_t{1} && form->found().front().id == "r-2" && !form->searching());
    shown.settled();

    OUGHT(form->about().text->find("1. Nocturne in B-flat minor") != std::string::npos);
    SAME(form->judged().certainties.size(), std::size_t{1});

    form->results().focus();
    scene.press(Key{Code::enter});
    shown.settled();

    OUGHT(shown.top<twa::AlbumSearchForm>() == nullptr);
    SAME(card->releases().size(), std::size_t{2});
    SAME(card->picked(), std::optional<std::size_t>{1});
    OUGHT(shown.line_with("Track 1  → Nocturne in B-flat minor").has_value());
}

// A track that cannot be written stops the writing there: its trouble said, the tracks after it
// left as they were, nothing for the journal when nothing was written.
TRIAL("Album: a track that cannot be written stops the writing") {
    Desk desk;
    Scene scene{{.screen = {150, 44}}};

    stocked(desk);
    scripted(desk);

    Shown shown{desk, scene};

    shown.opened("Nokturny (1996)");

    AlbumCard* card = shown.album();

    OUGHT(card != nullptr);

    if (card == nullptr) return;

    SAME(card->changes(), std::size_t{2});

    desk.file("/Muzyka/Chopin/Nokturny (1996)/01 - Track 1.mp3", "nie dźwięk");
    scene.press(Key{U's', Mods{.ctrl = true}});
    shown.settled();

    OUGHT(!card->trouble().empty() && shown.standing_has(twa::said::album::failed(card->trouble())));
    SAME(card->written(), std::size_t{0});
    SAME(track_at(desk, "/Muzyka/Chopin/Nokturny (1996)/02 - Track 2.mp3").title, std::string{"Track 2"});
    SAME(shown.screen->journal().records().size(), std::size_t{0});
}

// Alt+K on the album card: the window of the covers of the release from the Cover Art Archive,
// its thumbnail fetched; Enter keeps the cover of 1200 as cover.jpg, the one there was in the
// library's trash, and the card shows it; Ctrl+Z gives the old one back. Outside a library of
// music Alt+I opens the card of properties as before.
TRIAL("Album: the cover of the source chosen, kept and taken back") {
    Desk desk;
    Scene scene{{.screen = {150, 50}}};

    stocked(desk);
    scripted(desk);

    Shown shown{desk, scene};

    shown.opened("Nokturny (1996)");

    OUGHT(shown.album() != nullptr);

    scene.press(Key{U'k', Mods{.alt = true}});
    shown.settled();

    twa::PosterForm* form = shown.top<twa::PosterForm>();

    OUGHT(form != nullptr);

    if (form == nullptr) return;

    SAME(form->posters().size(), std::size_t{1});
    SAME(form->posters()[0].large, std::string{"https://c/front-1200.jpg"});

    scene.press(Key{Code::enter});
    shown.settled();

    OUGHT(shown.top<twa::PosterForm>() == nullptr);
    SAME(text_at(desk, "/Muzyka/Chopin/Nokturny (1996)/cover.jpg"), std::string{"new cover"});
    SAME(shown.album()->cover(), tal::bytes("new cover"));
    SAME(shown.screen->journal().records().size(), std::size_t{1});
    OUGHT(shown.screen->journal().records()[0].act == Journal::Act::rewrite);

    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settled();

    SAME(text_at(desk, "/Muzyka/Chopin/Nokturny (1996)/cover.jpg"), std::string{"old cover"});
}

// W7a. The card beside, opened on an album, follows the folder card out of the library of music and
// becomes the properties there, in the same place of its pane (before another card there); back in
// the library it is the album card again, which Alt+I shows rather than open another, and the
// properties come back with their filter pinned. While a change of the properties waits it stays as
// it is, and becomes the album card once the change is thrown away, or saved. It follows the folder
// card active last: a new card of the folder in its pane, the first one picked again, a folder card
// in a third pane; once unfollowed, none.
TRIAL("Album: the card beside follows the active folder card, an album in music and the properties elsewhere") {
    Desk desk;
    Scene scene{{.screen = {180, 44}}};

    stocked(desk);
    scripted(desk);
    desk.folder("/Filmy");
    desk.file("/Filmy/film.txt", "film");

    Shown shown{desk, scene};
    twa::Workspace& space = shown.screen->workspace();
    const auto beside = [&space]() -> twa::Card& { return *space.panes()[1]->cards().front(); };
    const auto follows = [&beside](const twa::Card& folder) {
        const auto* following = dynamic_cast<const twa::Following*>(&beside());

        return following != nullptr && following->source() == &folder;
    };
    const auto went = [&](twa::FolderCard& folder, const char* where) {
        space.activate(*space.pane_of(folder));
        folder.go(Path{where});
        shown.settled();
    };

    shown.opened("Nokturny (1996)");

    twa::FolderCard& first = shown.folder();

    SAME(beside().kind(), std::string{"album"});

    shown.screen->commands().find("card-new")->run();
    shown.settled();
    space.pick(beside());
    space.activate(*space.panes()[0]);
    shown.settled();

    OUGHT(follows(first) && space.panes()[1]->cards().size() == 2);

    went(first, "/Filmy");

    SAME(beside().kind(), std::string{"properties"});
    OUGHT(follows(first) && space.panes()[1]->cards().size() == 2 && space.panes()[1]->card() == &beside());

    if (auto* properties = dynamic_cast<twa::PropertiesCard*>(&beside())) {
        properties->filter(twa::PropertyFilter{"film"});
        properties->pin(true);
    }

    went(first, "/Muzyka/Chopin");

    SAME(beside().kind(), std::string{"album"});
    OUGHT(follows(first) && space.panes()[1]->cards().size() == 2);

    scene.press(Key{U'i', Mods{.alt = true}});
    shown.settled();

    SAME(space.panes()[1]->cards().size(), std::size_t{2});

    went(first, "/Filmy");

    auto* properties = dynamic_cast<twa::PropertiesCard*>(&beside());

    if (properties == nullptr) {
        OUGHT(false);

        return;
    }

    SAME(properties->filter().text(), std::string{"film"});
    OUGHT(properties->pinned());

    first.point("film.txt");
    shown.settled();

    const twa::SheetRow* named = twa::row_in(properties->sheet(), "file.name");

    OUGHT(named != nullptr && !properties->give(*named, "kino.txt").has_value());

    went(first, "/Muzyka/Chopin");

    SAME(beside().kind(), std::string{"properties"});
    OUGHT(follows(first) && !properties->pending().empty());

    properties->discard();
    shown.settled();

    SAME(beside().kind(), std::string{"album"});
    OUGHT(follows(first));

    went(first, "/Filmy");
    first.point("film.txt");
    shown.settled();
    properties = dynamic_cast<twa::PropertiesCard*>(&beside());

    if (properties == nullptr) {
        OUGHT(false);

        return;
    }

    named = twa::row_in(properties->sheet(), "file.name");

    OUGHT(named != nullptr && !properties->give(*named, "kino.txt").has_value());

    went(first, "/Muzyka/Chopin");

    SAME(beside().kind(), std::string{"properties"});

    properties->save();
    shown.settled();

    SAME(beside().kind(), std::string{"album"});
    OUGHT(follows(first));

    space.activate(*space.panes()[0]);
    shown.screen->commands().find("card-new")->run();
    shown.settled();

    auto& second = dynamic_cast<twa::FolderCard&>(*space.panes()[0]->card());

    OUGHT(&second != &first && follows(second));

    went(second, "/Filmy");

    SAME(beside().kind(), std::string{"properties"});

    space.pick(first);
    shown.settled();

    OUGHT(follows(first));
    SAME(beside().kind(), std::string{"album"});

    space.lay("cols3");
    shown.settled();
    space.activate(*space.panes()[2]);
    shown.screen->commands().find("card-new")->run();
    shown.settled();

    auto& third = dynamic_cast<twa::FolderCard&>(*space.panes()[2]->card());

    OUGHT(follows(third));

    went(third, "/Filmy");

    SAME(beside().kind(), std::string{"properties"});

    dynamic_cast<twa::Following&>(beside()).unfollow();
    space.pick(first);
    shown.settled();

    SAME(beside().kind(), std::string{"properties"});
    OUGHT(!follows(first) && dynamic_cast<twa::Following&>(beside()).source_id().empty());
}

// W7b: the cursor on the folder of an album, the card shows the album; inside that folder, the
// cursor on "..", the same album. In the strip of the pane the album has ♫ before its title, the
// properties ◆.
TRIAL("Album: the album of its own folder on \"..\" and the sign of the card") {
    Desk desk;
    Scene scene{{.screen = {180, 44}}};

    stocked(desk);
    scripted(desk);
    desk.folder("/Filmy");

    Shown shown{desk, scene};
    twa::Workspace& space = shown.screen->workspace();

    shown.opened("Nokturny (1996)");

    const Path album{"/Muzyka/Chopin/Nokturny (1996)"};
    const auto shows = [&](const Path& where) {
        AlbumCard* card = shown.album();

        if (card == nullptr) return false;

        UNTIL(desk.loop, card->stage() == AlbumCard::Stage::ready && !card->asking());

        return card->folder().has_value() && card->folder()->same(where) && card->tracks().size() == 2;
    };

    OUGHT(shows(album));
    OUGHT(scene.where("♫ " + twa::said::album::title() + " → 1").has_value());

    space.activate(*space.panes()[0]);
    shown.folder().go(album);
    shown.settled();
    shown.folder().cursor(0);
    shown.settled();

    OUGHT(!shown.folder().current().has_value() && shows(album));

    shown.folder().go(Path{"/Filmy"});
    shown.settled();

    SAME(space.panes()[1]->card()->kind(), std::string{"properties"});
    OUGHT(scene.where("◆ " + twa::said::sheet::title() + " → 1").has_value() && !scene.where("♫").has_value());
}

// W7c: the head of the album card as the properties of a film have theirs. The cover at the top on
// the left; beside it the artist and the album with the year after them, the chips (the format, the
// tracks, MusicBrainz, lit while it is asked) and the state: the standing, MusicBrainz asked, then
// its releases. An empty line parts the cover from the strip of the pane above it and from the
// lines under the head, which go across the card from the release. Without a cover an empty frame
// keeps its room, "no cover" in it (W8d). A folder of no tracks (the library itself, on "..") is no album: the head says so,
// alone.
TRIAL("Album: the head with the cover at the left, as the properties of a film") {
    Desk desk;
    Scene scene{{.screen = {180, 44}}};

    stocked(desk);
    desk.file("/Muzyka/Chopin/Nokturny (1996)/cover.jpg", std::string{twa::pictures::tmdb});
    scripted(desk);
    desk.web->hold();

    Shown shown{desk, scene};

    shown.folder().point("Nokturny (1996)");
    shown.settled();
    scene.press(Key{U'i', Mods{.alt = true}});
    shown.settled();

    AlbumCard* card = shown.album();

    OUGHT(card != nullptr && card->asking());

    if (card == nullptr) return;

    const twa::AlbumView& view = shown.view();
    const std::string placed = std::string{twa::standing_sign(twa::Standing::placed)} + " " + twa::said::item::placed();

    OUGHT(view.chips().texts().back() == twa::said::album::chips::asking() && view.chips().lit().back());
    SAME(*view.standing().text, placed + " · " + twa::said::album::asking());

    desk.web->release();
    UNTIL(desk.loop, card->stage() == AlbumCard::Stage::ready && !card->asking());
    shown.settled();

    SAME(*view.title().text, std::string{"Chopin · Nokturny"});
    SAME(*view.year().text, std::string{"(1996)"});
    SAME(view.chips().texts(), (std::vector<std::string>{"MP3", twa::said::shelf::tracks(2, "2"), twa::said::album::chips::brainz("1")}));
    SAME(view.chips().lit(), (std::vector<bool>{false, false, false}));
    SAME(*view.standing().text, placed + " · " + twa::said::album::releases(1, "1"));
    SAME(view.lines().front(), twa::said::album::release_group());

    const tal::Size cover = view.picture().area().size;
    const tal::Spot title = scene.where("Chopin · Nokturny").value_or(tal::Spot{});
    const tal::Spot release = scene.where(twa::said::album::release_group()).value_or(tal::Spot{});

    OUGHT(cover.wide > 2 && cover.high > 2 && title.x > release.x + cover.wide && release.y >= title.y + cover.high);
    OUGHT(!view.picture().framed() && !scene.where(twa::said::item::no_cover()).has_value());

    const tal::Cell blank = scene.at(tal::Spot{title.x + 50, title.y + 1});
    bool above = true;
    bool below = true;
    bool painted = false;

    for (int x = release.x; x < release.x + cover.wide; ++x) {
        above = above && scene.at(tal::Spot{x, title.y}) == blank;
        below = below && scene.at(tal::Spot{x, title.y + cover.high - 1}) == blank;
        painted = painted || scene.at(tal::Spot{x, title.y + 1}) != blank;
    }

    OUGHT(above && below && painted);

    (void)tal::wait(desk.loop, desk.memory->remove(Path{"/Muzyka/Chopin/Nokturny (1996)/cover.jpg"}));
    shown.folder().refresh();
    UNTIL(desk.loop, card->stage() == AlbumCard::Stage::ready && !card->asking() && card->cover().empty());
    shown.settled();

    const tal::Spot bare = scene.where("Chopin · Nokturny").value_or(tal::Spot{});

    OUGHT(view.picture().framed() && view.picture().area().size.wide > 2 && bare.x > release.x + view.picture().area().size.wide && bare.y == title.y);
    OUGHT(scene.where(twa::said::item::no_cover()).has_value());

    shown.folder().go(Path{"/Muzyka"});
    shown.settled();
    UNTIL(desk.loop, card->stage() == AlbumCard::Stage::none);
    shown.settled();

    OUGHT(view.title().text->empty() && view.chips().texts().empty() && view.lines().empty());
    SAME(*view.standing().text, twa::said::album::none());
}
