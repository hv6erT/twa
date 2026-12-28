#include <algorithm>
#include <chrono>
#include <ctime>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "tal/checksums.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/key.hpp"
#include "tal/meta.hpp"
#include "tal/pixels.hpp"
#include "tal/process.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/scene.hpp"
#include "tal/text.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "edits.hpp"
#include "folder.hpp"
#include "forms.hpp"
#include "info.hpp"
#include "journal.hpp"
#include "languagenames.hpp"
#include "media.hpp"
#include "mediasaid.hpp"
#include "music.hpp"
#include "photos.hpp"
#include "properties.hpp"
#include "report.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "sheet.hpp"
#include "soundtags.hpp"
#include "sounds.hpp"
#include "spinner.hpp"
#include "workspace.hpp"

// W3c: the card of properties of any entry, alone or several marked together, with every value
// that changes changed in its row: the change waits (●, what it was beside it) while the card keeps
// its entries, Ctrl+S saves all of them as one operation of the queue and one record of the
// journal, which Ctrl+Z takes back whole; a value refused turns its field red; a row that cannot
// change now says why. The sheets of a file, a photo, a sound, a PDF and several together; the
// fields of photos and the tags of sounds changed, the values of several entry by entry and the
// tracks numbered; rows picked copied and carried; a save that fails half way; closing and
// quitting with changes waiting; the languages of tracks. W4b: files checked whole (Alt+Y), their
// sums compared, the files of sums beside them, the loudness measured written into the tags (of an
// album too), the new fields of tags and the other fields by their keys. W4c: what MusicBrainz says
// of sound tagged with its release, beside the tags, taken by Ctrl+B, one file or several; the
// release asked for once and kept; MusicBrainz off, a release it does not know, the network
// unreachable and Ctrl+R asking again. W5a and W7: MediaInfo copied and saved from the card. W5b:
// two files compared, side by side, by the rules of coming in. W7: the actions under the sections
// and the spinner of what is still worked out.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Mods;
using tal::Path;
using tal::testing::Scene;
using twa::FolderCard;
using twa::Journal;
using twa::PropertiesCard;
using twa::PropertySheet;
using twa::RowKind;
using twa::RowState;
using twa::Screen;
using twa::SheetRow;
using twa::SheetSource;
using twa::trial::Desk;
namespace said = twa::said;

// A home of a folder, two files and a link to the first of them.
void furnish(Desk& desk) {
    desk.make_folder("/home/A");
    desk.write_file("/home/b.txt", "bee");
    desk.write_file("/home/c.txt", "sea!");
    (void)tal::wait(desk.loop, desk.memory->link(Path{"/home/l"}, Path{"/home/b.txt"}));
}

// The entry at `where` on the disk of `desk`.
tal::fs::Entry entry_of(Desk& desk, const char* where) { return tal::wait(desk.loop, desk.memory->look(Path{where})).value(); }

// The moment written in local time at year `year`, month `month`, day `day`, `hour`:`minute`.
std::chrono::system_clock::time_point local(int year, int month, int day, int hour, int minute) {
    std::tm made{};

    made.tm_year = year - 1900;
    made.tm_mon = month - 1;
    made.tm_mday = day;
    made.tm_hour = hour;
    made.tm_min = minute;
    made.tm_isdst = -1;

    return std::chrono::system_clock::from_time_t(std::mktime(&made));
}

// The keys of the rows of `sheet`, in order.
std::vector<std::string> keys_of(const PropertySheet& sheet) {
    std::vector<std::string> made;

    for (const twa::SheetSection& section : sheet.sections)
        for (const twa::SheetGroup& group : section.groups)
            for (const SheetRow& one : group.rows) made.push_back(one.key);

    return made;
}

// The row of `key` in `sheet`; an empty row, failing the trial, without one.
SheetRow row_of(const PropertySheet& sheet, const std::string& key) {
    const SheetRow* one = twa::row_in(sheet, key);

    if (one == nullptr) SAME(key, std::string{"a row of the sheet"});

    return one != nullptr ? *one : SheetRow{};
}

// The sheet of `entry`, with `described` when given.
PropertySheet sheet_of(const tal::fs::Entry& entry, const tal::meta::Description* described = nullptr) { return twa::sheet_of(SheetSource{entry, described, nullptr, {}, {}}); }

// A screen over `files`, home at /home, shown on `scene` (its settings `settings` when given, the
// pages it opens started on the desk), with the card of properties following the folder card of
// the first pane in a second pane (Alt+I on b.txt).
struct Shown {
    Shown(Desk& desk, Scene& scene, tal::Port<tal::fs::Files> given, std::shared_ptr<tal::Settings> settings = nullptr)
        : document(scene.time(), tal::Port<tal::Processes>{desk.processes}), files(std::move(given)), desk_(desk), scene_(scene) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<Screen>(files, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes}, tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"},
                                          std::nullopt, std::move(settings));
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        settle();
        folder().point("b.txt");
        scene.press(Key{U'i', Mods{.alt = true}});
        settle();
    }

    // Settles the loop of the desk and then the scene, twice.
    void settle() const {
        QUIETED(desk_.loop);
        scene_.wait(0ms);
        QUIETED(desk_.loop);
        scene_.wait(0ms);
    }

    // The folder card of the first pane.
    [[nodiscard]] FolderCard& folder() const { return dynamic_cast<FolderCard&>(*screen->workspace().panes()[0]->card()); }

    // The card of properties of the second pane.
    [[nodiscard]] PropertiesCard& card() const { return dynamic_cast<PropertiesCard&>(*screen->workspace().panes()[1]->card()); }

    // The view of the second pane.
    [[nodiscard]] twa::PropertiesView& view() const { return dynamic_cast<twa::PropertiesView&>(*screen->workspace().panes()[1]->view()); }

    // The field changing a row; the trial fails without one.
    [[nodiscard]] tal::Field& field() const {
        tal::Field* one = view().editor();

        OUGHT(one != nullptr);

        return *one;
    }

    // The row of `key` of the card; the trial fails without one.
    [[nodiscard]] SheetRow row(const std::string& key) const { return row_of(card().sheet(), key); }

    // Two files marked shown both at once rather than compared (Ctrl+D), so that both change.
    void show_together() const {
        OUGHT(card().comparing());
        OUGHT(card().toggle_comparison());
        settle();
    }

    // Makes the pane numbered `number` (from 1) active.
    void activate(std::size_t number) const {
        screen->workspace().activate(*screen->workspace().panes()[number - 1]);
        scene_.wait(0ms);
    }

    // Opens the field of the row of `key` in the active card, with Enter.
    void open_field(const std::string& key) const {
        activate(2);
        view().go_to(key);
        scene_.press(Key{Code::enter});
        scene_.wait(0ms);
    }

    // Changes the row of `key` to `text` in its field, with Enter; the change waits.
    void change(const std::string& key, const std::string& text) const {
        open_field(key);

        if (view().editor() == nullptr) {
            OUGHT(false);

            return;
        }

        view().editor()->text = text;
        scene_.press(Key{Code::enter});
        settle();
    }

    // Ctrl+S in the card: what waits is saved.
    void save() const {
        activate(2);
        scene_.press(Key{U's', Mods{.ctrl = true}});
        settle();
    }

    // The window on top of the screen, of the type `W`, or none.
    template <typename W>
    [[nodiscard]] W* top() const {
        return dynamic_cast<W*>(layers->top());
    }

    tal::Document document;
    tal::Port<tal::fs::Files> files;
    tal::Layers* layers = nullptr;
    std::shared_ptr<Screen> screen;

private:
    Desk& desk_;
    Scene& scene_;
};

// A description of a photo taken with a phone, with the fields its edit wrote.
tal::meta::Description photo_described() {
    tal::meta::Description made;

    made.type = "image/jpeg";
    made.photo = tal::meta::Photo{4032, 3024, 6, "Apple", "Apple iPhone 13", "2026-08-12T18:04:00+02:00", tal::meta::Place{54.352, -18.6466, std::nullopt}};
    made.fields = {{tal::meta::Scheme::xmp, "Xmp.xmp.Rating", std::string{"4"}},
                   {tal::meta::Scheme::exif, "Exif.Image.ImageDescription", std::string{"Zachód"}},
                   {tal::meta::Scheme::xmp, "Xmp.dc.subject", std::string{"morze"}},
                   {tal::meta::Scheme::xmp, "Xmp.dc.subject", std::string{"zachód"}},
                   {tal::meta::Scheme::exif, "Exif.Image.Artist", std::string{"hv6erT"}}};

    return made;
}

// A PNG of four grey pixels at `where` on the disk of `desk`, with `edit` written into it.
void write_photo(Desk& desk, const char* where, const tal::meta::Edit& edit) {
    const tal::media::Pixels dot{tal::media::Size{2, 2}, {tal::media::Still{tal::Bytes(16, std::byte{0x80}), {}}}};

    tal::wait(desk.loop, desk.memory->write(Path{where}, tal::media::encoded(dot)));
    tal::wait(desk.loop, tal::meta::write_edit(Path{where}, edit, {}, tal::Port<tal::fs::Files>{desk.memory}));
}

// What the disk of `desk` says of `where`.
tal::meta::Description described_at(Desk& desk, const char* where) { return tal::wait(desk.loop, tal::meta::described(Path{where}, tal::Port<tal::fs::Files>{desk.memory})); }

}

// A file shows its name, folder, kind, size, last change, birth and rights, a folder no size, a
// link its target, and the sums a check counts; without rights from the system, read-only, hidden
// and system come instead as flags. The name changes as a text, the last change as a date, the
// rights as a number (three octal digits, with their letters); days are read in the ways people
// write them.
TRIAL("Properties: the rows of a file, a folder and a link, with rights or attributes") {
    Desk desk;

    furnish(desk);

    const PropertySheet file = sheet_of(entry_of(desk, "/home/b.txt"));

    OUGHT(keys_of(file) == (std::vector<std::string>{"file.name", "file.where", "file.kind", "file.size", "file.modified", "file.created", "file.rights", "sums.crc32", "sums.md5", "sums.sha1",
                                                     "sums.sha256", "sums.sha512", "sums.compare"}));
    OUGHT(row_of(file, "file.name").kind == RowKind::text);
    OUGHT(row_of(file, "file.modified").kind == RowKind::date);
    OUGHT(row_of(file, "file.rights").kind == RowKind::number);
    OUGHT(row_of(file, "file.where").kind == RowKind::read);
    SAME(row_of(file, "file.rights").value, said::info::rights_value("rw-r--r--", "644"));
    SAME(row_of(file, "file.rights").raw, std::string{"644"});
    SAME(row_of(file, "file.kind").value, said::info::file());
    SAME(file.sections.front().groups.size(), std::size_t{4});
    SAME(file.head.title, std::string{"b.txt"});
    SAME(file.head.line, std::string{"/home"});

    const PropertySheet folder = sheet_of(entry_of(desk, "/home/A"));

    OUGHT(keys_of(folder) == (std::vector<std::string>{"file.name", "file.where", "file.kind", "file.modified", "file.created", "file.rights"}));
    SAME(sheet_of(entry_of(desk, "/home/l")).sections.front().groups.front().rows.back().value, std::string{"/home/b.txt"});

    desk.slow->rightless = true;

    const PropertySheet bare = sheet_of(tal::wait(desk.loop, desk.slow->look(Path{"/home/b.txt"})).value());

    OUGHT(row_of(bare, "file.readonly").kind == RowKind::flag);
    SAME(row_of(bare, "file.hidden").value, said::info::no());
    SAME(row_of(bare, "file.hidden").raw, std::string{"0"});
    SAME(bare.sections.front().groups[2].title, said::sheet::groups::attributes());

    OUGHT(twa::stamped("2024-03-05 14:07") == local(2024, 3, 5, 14, 7));
    OUGHT(twa::stamped("5.3.2024 14:07") == local(2024, 3, 5, 14, 7));
    OUGHT(twa::stamped("3/5/2024 2:07 PM") == local(2024, 3, 5, 14, 7));
    OUGHT(twa::stamped("3/5/2024 12:07 am") == local(2024, 3, 5, 0, 7));
    OUGHT(twa::stamped(" 2024-03-05 ") == local(2024, 3, 5, 0, 0));
    OUGHT(!twa::stamped("31.2.2024"));
    OUGHT(!twa::stamped("2024-03-05 25:00"));
    OUGHT(!twa::stamped("5.3.2024 2:07 PM"));
    OUGHT(!twa::stamped("3/5/2024 13:07 PM"));
    OUGHT(!twa::stamped("3/5/2024 0:07 am"));
    OUGHT(!twa::stamped("tomorrow"));
    OUGHT(!twa::stamped("3001-03-05"));
    SAME(twa::rights_text(0755), std::string{"rwxr-xr-x"});
    SAME(twa::rights_text(0), std::string{"---------"});
}

// What a row takes: a name or a title of an episode that can be a name, a moment, rights of three
// octal digits, a rating 0 to 5, a track or a disc as "1" or "1/21", a date of a tag (a year, a
// month or a day), a year and a length of a description, a choice on its list, a flag on or off;
// how a row says a value it takes.
TRIAL("Properties: the values a row takes, and how it says them") {
    const int now = 2026;
    const SheetRow name{"file.name", "", "", "", RowKind::text};
    const SheetRow rights{"file.rights", "", "", "", RowKind::number};
    const SheetRow rating{"photo.rating", "", "", "", RowKind::number};
    const SheetRow track{"tags.track", "", "", "", RowKind::number};
    const SheetRow date{"tags.date", "", "", "", RowKind::text};
    const SheetRow year{"nfo.year", "", "", "", RowKind::text};
    const SheetRow runtime{"nfo.runtime", "", "", "", RowKind::text};
    const SheetRow day{"file.modified", "", "", "", RowKind::date};
    const SheetRow flag{"file.hidden", "", "", "", RowKind::flag};
    const SheetRow choice{"photo.orientation", "", "", "", RowKind::choice, "1", {{"1", "pozioma"}, {"6", "w prawo"}}};

    SAME(twa::refusal(name, "a/b", now), twa::flaw("a/b"));
    SAME(twa::refusal(SheetRow{"episode.S01E02", "", "", "", RowKind::text}, "a/b", now), twa::flaw("a/b"));
    OUGHT(!twa::refusal(name, "d.txt", now));
    OUGHT(!twa::refusal(rights, "640", now));
    SAME(twa::refusal(rights, "800", now), std::optional<std::string>{said::sheet::wrong::rights()});
    SAME(twa::refusal(rights, "64", now), std::optional<std::string>{said::sheet::wrong::rights()});
    OUGHT(!twa::refusal(rating, "", now) && !twa::refusal(rating, "5", now));
    SAME(twa::refusal(rating, "7", now), std::optional<std::string>{said::info::rating_wrong()});

    for (const char* good : {"", "3", "3/12", "12/12"}) OUGHT(!twa::refusal(track, good, now));

    for (const char* bad : {"0", "2/1", "a", "1/", "/2"}) SAME(twa::refusal(track, bad, now), std::optional<std::string>{said::sheet::wrong::track()});

    for (const char* good : {"", "1996", "1996-03", "1996-03-01"}) OUGHT(!twa::refusal(date, good, now));

    for (const char* bad : {"96", "1996-3", "1996/03/01", "3000"}) SAME(twa::refusal(date, bad, now), std::optional<std::string>{said::sheet::wrong::date()});

    SAME(twa::refusal(year, "82", now), std::optional<std::string>{said::item::year_wrong()});
    OUGHT(!twa::refusal(year, "1982", now) && !twa::refusal(year, "", now));
    SAME(twa::refusal(runtime, "12345", now), std::optional<std::string>{said::item::runtime_wrong()});
    SAME(twa::refusal(day, "someday", now), std::optional<std::string>{said::forms::date_wrong()});
    OUGHT(!twa::refusal(day, "2020-01-02 03:04", now));
    OUGHT(!twa::refusal(flag, "1", now));
    SAME(twa::refusal(flag, "x", now), std::optional<std::string>{said::sheet::wrong::choice()});
    OUGHT(!twa::refusal(choice, "6", now));
    SAME(twa::refusal(choice, "9", now), std::optional<std::string>{said::sheet::wrong::choice()});

    SAME(twa::shown_value(flag, "1"), said::info::yes());
    SAME(twa::shown_value(choice, "6"), std::string{"w prawo"});
    SAME(twa::shown_value(rights, "640"), said::info::rights_value("rw-r-----", "640"));
    SAME(twa::shown_value(rating, "3"), std::string{"★★★☆☆"});
    SAME(twa::shown_value(rating, ""), std::string{"☆☆☆☆☆"});
    SAME(twa::shown_value(name, "x"), std::string{"x"});
}

// In the card, a value changes in its row: Enter on a row that does not change does nothing; on the
// last change, a field over the value with how it goes under the row; Enter with the value as it
// came changes nothing; text that is no day turns the field red with why under it and Enter does
// nothing then; a day waits (● and what it was), the file unchanged. The rights by their octal
// digits, with their letters under the row; Ctrl+Z takes back the last change waiting. Ctrl+S saves
// both as one operation and one record of the journal, which keeps what they were and became; the
// rows are saved (✓) until the next move. Ctrl+Z then undoes the record, Ctrl+Y does it again. A
// name the disk cannot take is refused at once; the name saved renames the file and the card shows
// it. The switch "editable" is off: every row is in sight.
TRIAL("Properties: the last change, the rights and the name changed, waiting, saved, undone") {
    Desk desk;
    Scene scene{{.screen = {120, 36}}};

    furnish(desk);
    tal::wait(desk.loop, desk.memory->change(Path{"/home/b.txt"}, tal::fs::Changing{std::nullopt, std::nullopt, std::uint16_t{02644}}));

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.card().set_sieving(twa::Sieving{});
    const auto before = entry_of(desk, "/home/b.txt");

    shown.open_field("file.where");

    OUGHT(shown.view().editor() == nullptr);

    shown.open_field("file.modified");

    SAME(shown.view().editing(), std::string{"file.modified"});
    OUGHT(shown.field().focused());
    SAME(shown.view().note(), said::sheet::notes::date());
    OUGHT(shown.view().has_class("editing"));
    OUGHT(shown.view().bar().has_class("editing"));

    scene.press(Key{Code::enter});
    shown.settle();

    OUGHT(shown.view().editor() == nullptr);
    OUGHT(shown.card().pending().empty());

    shown.open_field("file.modified");
    shown.field().text = std::string{"someday"};
    scene.press(Key{Code::enter});
    shown.settle();

    OUGHT(shown.view().editor() != nullptr && shown.field().has_class("wrong") && shown.view().wrong());
    SAME(shown.view().note(), "✗ " + said::forms::date_wrong());
    OUGHT(shown.view().bar().has_class("wrong"));

    scene.press(Key{Code::enter});
    shown.settle();

    OUGHT(shown.view().editor() != nullptr);

    shown.field().text = std::string{"2020-01-02 03:04"};

    OUGHT(!shown.field().has_class("wrong"));

    scene.press(Key{Code::enter});
    shown.settle();

    const std::string day = tal::text::date(local(2020, 1, 2, 3, 4), tal::text::Style::stamp);

    OUGHT(shown.view().editor() == nullptr);
    SAME(shown.card().pending().size(), std::size_t{1});
    SAME(shown.row("file.modified").value, day);
    SAME(shown.row("file.modified").aside, said::sheet::was(tal::text::date(before.modified, tal::text::Style::stamp)));
    OUGHT(shown.card().state_of(shown.row("file.modified")) == RowState::changed);
    const std::vector<std::string> lines = shown.view().lines();

    OUGHT(std::find(lines.begin(), lines.end(), said::info::names::modified() + " | " + day + " ● | " + shown.row("file.modified").aside) != lines.end());
    OUGHT(scene.where(" ●").has_value());
    OUGHT(entry_of(desk, "/home/b.txt").modified == before.modified);
    SAME(*shown.view().standing().text, said::sheet::waiting(1, "1"));
    OUGHT(shown.view().bar().has_class("changed"));

    shown.open_field("file.rights");

    SAME(*shown.field().text, std::string{"644"});
    SAME(shown.view().note(), said::sheet::notes::rights("rw-r--r--"));

    shown.field().text = std::string{"600"};

    SAME(shown.view().note(), said::sheet::notes::rights("rw-------"));

    scene.press(Key{Code::enter});
    shown.settle();

    SAME(shown.card().pending().size(), std::size_t{2});
    SAME(shown.row("file.rights").value, said::info::rights_value("rw-------", "600"));

    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settle();

    SAME(shown.card().pending().size(), std::size_t{1});
    SAME(shown.row("file.rights").raw, std::string{"644"});
    OUGHT(shown.screen->journal().records().empty());

    shown.change("file.rights", "600");
    shown.save();

    OUGHT(shown.card().pending().empty());
    OUGHT(entry_of(desk, "/home/b.txt").modified == local(2020, 1, 2, 3, 4));
    SAME(entry_of(desk, "/home/b.txt").rights, std::optional<std::uint16_t>{02600});
    SAME(shown.screen->journal().records().size(), std::size_t{1});
    OUGHT(shown.screen->journal().records()[0].act == Journal::Act::alter);
    SAME(shown.screen->journal().entry(0, 1).text, said::journal::alter_named("b.txt"));
    OUGHT(shown.card().state_of(shown.row("file.rights")) == RowState::saved);
    OUGHT(shown.view().bar().has_class("saved"));
    SAME(*shown.view().bar().text, said::sheet::bars::saved(2, "2"));

    Journal read;

    OUGHT(read.read(shown.screen->journal().written()));
    OUGHT(read.records()[0].steps == shown.screen->journal().records()[0].steps);
    OUGHT(read.records()[0].steps[0].trace.before.modified == before.modified);
    OUGHT(read.records()[0].steps[0].trace.before.rights == std::optional<std::uint16_t>{02644});
    OUGHT(read.records()[0].steps[0].trace.after.rights == std::optional<std::uint16_t>{02600});

    scene.press(Key{Code::up});
    shown.settle();

    OUGHT(shown.card().state_of(shown.row("file.rights")) == RowState::editable);

    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settle();

    SAME(entry_of(desk, "/home/b.txt").rights, std::optional<std::uint16_t>{02644});
    OUGHT(entry_of(desk, "/home/b.txt").modified == before.modified);

    scene.press(Key{U'y', Mods{.ctrl = true}});
    shown.settle();

    OUGHT(entry_of(desk, "/home/b.txt").modified == local(2020, 1, 2, 3, 4));

    shown.open_field("file.name");

    SAME(*shown.field().cursor, std::size_t{1});

    shown.field().text = std::string{"a/b"};
    scene.press(Key{Code::enter});
    scene.wait(0ms);

    OUGHT(shown.field().has_class("wrong"));
    SAME(shown.view().note(), "✗ " + *twa::flaw("a/b"));

    scene.press(Key{Code::escape});
    scene.wait(0ms);

    OUGHT(shown.view().editor() == nullptr);
    OUGHT(shown.card().pending().empty());

    shown.change("file.name", "d.txt");
    shown.save();

    SAME(std::string{entry_of(desk, "/home/d.txt").where.name()}, std::string{"d.txt"});
    SAME(shown.row("file.name").value, std::string{"d.txt"});
    SAME(shown.screen->journal().records().size(), std::size_t{2});

    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settle();

    OUGHT(!entry_of(desk, "/home/b.txt").where.empty());
}

// While changes wait, the card keeps its entry when the cursor of the folder moves, and its head
// says how many wait; Esc throws them away and the card follows the cursor again. Closing the card
// with changes waiting asks: Stay keeps it, Discard closes it, Save saves and then closes it.
// Quitting asks the same.
TRIAL("Properties: the card holds its entry while changes wait, and asks before closing") {
    Desk desk;
    Scene scene{{.screen = {120, 36}}};

    furnish(desk);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.change("file.modified", "2020-01-02 03:04");
    shown.folder().point("c.txt");
    shown.settle();

    SAME(shown.card().entries().front().where.text(), std::string{"/home/b.txt"});
    OUGHT(shown.card().busy());

    shown.activate(2);
    scene.press(Key{Code::escape});
    shown.settle();

    OUGHT(shown.card().pending().empty());
    SAME(shown.card().entries().front().where.text(), std::string{"/home/c.txt"});

    shown.change("file.modified", "2020-01-02 03:04");
    shown.screen->commands().find("card-close")->run();
    shown.settle();

    OUGHT(shown.top<tal::Message>() != nullptr);
    OUGHT(scene.where(said::forms::unsaved::title()).has_value());

    scene.press(Key{Code::escape});
    shown.settle();

    OUGHT(shown.top<tal::Message>() == nullptr);
    SAME(shown.card().pending().size(), std::size_t{1});

    shown.screen->commands().find("quit")->run();
    shown.settle();

    OUGHT(scene.where(said::forms::unsaved::quitting(1, "1")).has_value());

    scene.press(Key{Code::escape});
    shown.settle();
    shown.screen->commands().find("card-close")->run();
    shown.settle();

    const std::optional<tal::Spot> save = scene.where(said::forms::unsaved::save());

    OUGHT(save.has_value());

    if (save) scene.click(*save);

    shown.settle();

    OUGHT(entry_of(desk, "/home/c.txt").modified == local(2020, 1, 2, 3, 4));
    SAME(shown.screen->workspace().cards().size(), std::size_t{1});
    SAME(shown.screen->journal().records().size(), std::size_t{1});

    shown.activate(1);
    shown.folder().point("b.txt");
    scene.press(Key{U'i', Mods{.alt = true}});
    shown.settle();
    shown.change("file.modified", "2021-01-02 03:04");
    shown.screen->commands().find("card-close")->run();
    shown.settle();

    const std::optional<tal::Spot> discard = scene.where(said::forms::unsaved::discard());

    OUGHT(discard.has_value());

    if (discard) scene.click(*discard);

    shown.settle();

    SAME(shown.screen->workspace().cards().size(), std::size_t{1});
    OUGHT(entry_of(desk, "/home/b.txt").modified != local(2021, 1, 2, 3, 4));
}

// A save in steps: the content first, then the days and rights, the names last. One that fails ends
// the save: what was written stays in the journal, the change that failed waits still and the line
// at the bottom says why; Ctrl+Z takes it back, and then undoes the record.
TRIAL("Properties: a step that fails ends the save, what was written stays in the journal") {
    Desk desk;
    Scene scene{{.screen = {120, 36}}};

    furnish(desk);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};
    const auto before = entry_of(desk, "/home/b.txt");

    shown.change("file.name", "c.txt");
    shown.change("file.modified", "2020-01-02 03:04");
    shown.save();

    OUGHT(entry_of(desk, "/home/b.txt").modified == local(2020, 1, 2, 3, 4));
    SAME(shown.card().pending().size(), std::size_t{1});
    SAME(shown.card().pending().front().key, std::string{"file.name"});
    OUGHT(!shown.card().trouble().empty());
    OUGHT(shown.view().bar().has_class("wrong"));
    OUGHT(shown.view().bar().text->starts_with(said::sheet::bars::failed("").substr(0, 4)));
    SAME(shown.screen->journal().records().size(), std::size_t{1});
    SAME(shown.screen->journal().records()[0].steps.size(), std::size_t{1});
    SAME(tal::text::of(tal::wait(desk.loop, desk.memory->read(Path{"/home/c.txt"})).value()), std::string{"sea!"});

    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settle();

    OUGHT(shown.card().pending().empty());

    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settle();

    OUGHT(entry_of(desk, "/home/b.txt").modified == before.modified);
}

// Several entries marked are shown together: the head counts them, a value they share stands as it
// is, the same in each; one that differs says how many hold which. Without rights, an attribute
// turns (Enter, ⇄) for all of them, waiting for Ctrl+S, which writes each one, one record of the
// journal; one that only some have turns on for all. With the marks gone, the entry under the
// cursor is shown alone.
TRIAL("Properties: attributes of several entries marked, turned on and off") {
    Desk desk;
    Scene scene{{.screen = {120, 36}}};

    furnish(desk);
    desk.slow->rightless = true;

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.slow}};

    shown.folder().point("b.txt");
    shown.folder().toggle();
    shown.folder().point("c.txt");
    shown.folder().toggle();
    shown.settle();
    shown.show_together();

    SAME(shown.card().entries().size(), std::size_t{2});
    SAME(shown.card().sheet().head.title, said::sheet::many(2, "2"));
    SAME(shown.row("file.readonly").value, said::info::no());
    SAME(shown.row("file.readonly").aside, said::sheet::same_in("2"));
    OUGHT(twa::row_in(shown.card().sheet(), "file.name") == nullptr);
    SAME(shown.row("file.size").value, tal::text::size(7));

    shown.open_field("file.readonly");

    OUGHT(shown.view().editor() == nullptr);
    SAME(shown.card().pending().size(), std::size_t{1});
    SAME(shown.row("file.readonly").value, said::info::yes());
    SAME(shown.row("file.readonly").aside, said::sheet::was(said::info::no()) + " · " + said::sheet::changes(2, "2"));

    shown.save();

    OUGHT(entry_of(desk, "/home/b.txt").attributes.readonly && entry_of(desk, "/home/c.txt").attributes.readonly);
    SAME(shown.screen->journal().entry(0, 1).text, said::journal::alter(2, "2"));

    tal::fs::Attributes some;

    some.system = true;
    tal::wait(desk.loop, desk.memory->change(Path{"/home/c.txt"}, tal::fs::Changing{some, std::nullopt, std::nullopt}));
    shown.card().relook();
    shown.settle();

    SAME(shown.row("file.system").value, twa::differing({said::info::no(), said::info::yes()}));
    SAME(shown.row("file.system").value, said::sheet::different(said::sheet::times(said::info::no(), "1") + ", " + said::sheet::times(said::info::yes(), "1")));

    shown.open_field("file.system");
    shown.save();

    OUGHT(entry_of(desk, "/home/b.txt").attributes.system && entry_of(desk, "/home/c.txt").attributes.system);
    SAME(shown.screen->journal().records().size(), std::size_t{2});

    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settle();

    OUGHT(!entry_of(desk, "/home/b.txt").attributes.system && entry_of(desk, "/home/c.txt").attributes.system);

    shown.folder().select_all(false);
    shown.settle();

    SAME(shown.card().entries().size(), std::size_t{1});
}

// Ctrl+C copies the rows in sight; with rows picked by Space (•), the lines of those picked, a
// value alone for one. The switch "editable" is off: every row is in sight.
TRIAL("Properties: Ctrl+C copies the rows picked, or those in sight") {
    Desk desk;
    Scene scene{{.screen = {120, 36}}};

    furnish(desk);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.card().set_sieving(twa::Sieving{});

    shown.activate(2);
    scene.press(Key{U'c', Mods{.ctrl = true}});
    shown.settle();

    std::string all;

    for (const std::string& line : shown.card().lines()) all += (all.empty() ? "" : "\n") + line;

    SAME(desk.clipboard->copied.empty() ? std::string{} : desk.clipboard->copied.back(), all);

    shown.view().go_to("file.name");
    scene.press(*Key::from_string("Space"));
    shown.settle();
    scene.press(Key{U'c', Mods{.ctrl = true}});
    shown.settle();

    SAME(desk.clipboard->copied.back(), std::string{"b.txt"});
    OUGHT(scene.where("• " + said::info::names::name()).has_value());

    shown.view().go_to("file.kind");
    scene.press(*Key::from_string("Space"));
    scene.press(Key{U'c', Mods{.ctrl = true}});
    shown.settle();

    OUGHT(shown.card().picked() == (std::set<std::string>{"file.name", "file.kind"}));
    SAME(desk.clipboard->copied.back(), said::info::names::name() + ": b.txt\n" + said::info::names::kind() + ": " + said::info::file());
}

// Alt+P, in the card or in the folder card it follows, carries the rows picked that change from
// the entry under the cursor onto the others marked, as changes that wait for Ctrl+S (a name
// never carries); with nothing to carry, or nothing marked to take it, a window says how it goes.
// The rights of several entries change from those of the first (one that has them already takes
// no change), in one record of the journal.
TRIAL("Carry: the rows picked carried onto the entries marked, waiting") {
    Desk desk;
    Scene scene{{.screen = {120, 36}}};

    furnish(desk);
    tal::wait(desk.loop, desk.memory->change(Path{"/home/b.txt"}, tal::fs::Changing{std::nullopt, local(2021, 6, 7, 8, 9), std::uint16_t{0600}}));
    tal::wait(desk.loop, desk.memory->change(Path{"/home/A"}, tal::fs::Changing{std::nullopt, std::nullopt, std::uint16_t{0600}}));

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};
    const auto none = [&] {
        scene.press(Key{U'p', Mods{.alt = true}});
        scene.wait(0ms);

        const bool said = shown.top<tal::Message>() != nullptr && scene.where(said::forms::carry_none().substr(0, 20)).has_value();

        scene.press(Key{Code::escape});
        scene.wait(0ms);

        return said;
    };

    shown.card().pick("file.modified");

    OUGHT(none());

    shown.folder().point("c.txt");
    shown.folder().toggle();
    shown.folder().point("A");
    shown.folder().toggle();
    shown.folder().point("b.txt");
    shown.folder().toggle();
    shown.folder().point("b.txt");
    shown.settle();
    shown.card().pick("file.rights");
    shown.card().pick("file.name");
    shown.activate(1);
    scene.press(Key{U'p', Mods{.alt = true}});
    shown.settle();

    OUGHT(shown.top<tal::Message>() == nullptr);
    SAME(shown.card().pending().size(), std::size_t{3});
    SAME(shown.card().files_pending(), std::size_t{2});
    OUGHT(entry_of(desk, "/home/c.txt").rights == std::optional<std::uint16_t>{0644});

    shown.save();

    OUGHT(entry_of(desk, "/home/c.txt").modified == local(2021, 6, 7, 8, 9));
    SAME(entry_of(desk, "/home/c.txt").rights, std::optional<std::uint16_t>{0600});
    SAME(entry_of(desk, "/home/A").rights, std::optional<std::uint16_t>{0600});
    SAME(shown.screen->journal().records().size(), std::size_t{1});
    SAME(shown.screen->journal().entry(0, 1).text, said::journal::alter(2, "2"));

    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settle();

    SAME(entry_of(desk, "/home/c.txt").rights, std::optional<std::uint16_t>{0644});
    SAME(entry_of(desk, "/home/A").rights, std::optional<std::uint16_t>{0600});
}

// The sheets of media: a photo with its dimensions, camera, moment and place taken (a date),
// orientation (a choice of eight), stars (a number), caption, keywords and author (texts, the
// copyright it lacks empty); a sound with its tags (texts, the track a number), its sound and its
// covers; a PDF by its version, pages and size of page. A film in MP4 has its tracks locked, as has
// any content of a file that cannot be written, and the tags of a sound twa does not write. Several
// of one medium show what they share, what differs with how many hold which, the values that are
// each one's own apart, their sizes and lengths summed; those that stand out are named.
TRIAL("Properties: the sheets of a photo, a sound, a PDF and several together") {
    using tal::meta::Description;
    using tal::meta::Stream;

    tal::fs::Entry entry;

    entry.where = Path{"/home/p.jpg"};
    entry.type = tal::fs::Type::file;
    entry.size = 2000;
    entry.rights = 0644;

    const Description photo = photo_described();
    const PropertySheet photos = sheet_of(entry, &photo);

    OUGHT(keys_of(photos).front() == "photo.dimensions");
    SAME(photos.sections.front().id, std::string{"photo"});
    SAME(row_of(photos, "photo.dimensions").value, said::info::pixels("4032", "3024"));
    SAME(row_of(photos, "photo.camera").value, std::string{"Apple iPhone 13"});
    SAME(row_of(photos, "photo.taken").value, tal::text::date(local(2026, 8, 12, 18, 4), tal::text::Style::stamp));
    OUGHT(row_of(photos, "photo.taken").kind == RowKind::date);
    SAME(row_of(photos, "photo.place").value, said::info::spot(tal::text::number(54.352, 4), "N", tal::text::number(18.6466, 4), "W"));
    SAME(row_of(photos, "photo.orientation").value, said::info::orientations::right());
    SAME(row_of(photos, "photo.orientation").raw, std::string{"6"});
    SAME(row_of(photos, "photo.orientation").choices.size(), std::size_t{8});
    SAME(row_of(photos, "photo.rating").value, std::string{"★★★★☆"});
    SAME(row_of(photos, "photo.rating").raw, std::string{"4"});
    SAME(row_of(photos, "photo.keywords").value, std::string{"morze, zachód"});
    OUGHT(row_of(photos, "photo.copyright").value.empty());
    OUGHT(row_of(photos, "photo.caption").locked.empty());
    SAME(photos.head.line, "Apple iPhone 13 · " + tal::text::date(local(2026, 8, 12, 18, 4), tal::text::Style::stamp));

    tal::fs::Entry locked = entry;

    locked.rights = 0444;
    SAME(row_of(sheet_of(locked, &photo), "photo.caption").locked, said::sheet::locked::readonly());
    OUGHT(row_of(sheet_of(locked, &photo), "file.rights").locked.empty());

    Description song;

    song.type = "audio/flac";
    song.properties = tal::meta::Properties{std::chrono::milliseconds{3852000}, 96000, 2, 24, 2914000};
    song.fields = {{tal::meta::Scheme::vorbis, "TITLE", std::string{"Nokturny"}}, {tal::meta::Scheme::vorbis, "ARTIST", std::string{"Pires"}},
                   {tal::meta::Scheme::vorbis, "DATE", std::string{"1996"}}, {tal::meta::Scheme::vorbis, "TRACKNUMBER", std::string{"3"}},
                   {tal::meta::Scheme::vorbis, "TRACKTOTAL", std::string{"21"}}};
    song.pictures = {tal::meta::Picture{tal::meta::Role::front, "image/jpeg", "", 1000}};

    const PropertySheet songs = sheet_of(entry, &song);
    std::vector<std::string> ids;

    for (const twa::SheetSection& one : songs.sections) ids.push_back(one.id);

    OUGHT(ids == (std::vector<std::string>{"tags", "sound", "loudness", "covers", "file", "mediainfo"}));
    SAME(row_of(songs, "tags.title").value, std::string{"Nokturny"});
    SAME(row_of(songs, "tags.artist").value, std::string{"Pires"});
    SAME(row_of(songs, "tags.date").value, std::string{"1996"});
    SAME(row_of(songs, "tags.track").value, std::string{"3/21"});
    OUGHT(row_of(songs, "tags.track").kind == RowKind::number);
    OUGHT(row_of(songs, "tags.album").value.empty());
    SAME(row_of(songs, "sound.sampling").value, said::info::kilohertz("96") + " · " + said::info::bits("24"));
    SAME(row_of(songs, "sound.channels").value, said::info::stereo());
    SAME(row_of(songs, "sound.duration").value, std::string{"1:04:12.000"});
    SAME(row_of(songs, "cover1").label, said::info::held_picture("image/jpeg"));
    SAME(songs.head.title, std::string{"Nokturny"});
    SAME(songs.head.line, "Pires · " + said::sheet::tracked("3/21"));

    tal::meta::Stream pcm;

    pcm.kind = tal::meta::Stream::Kind::audio;
    pcm.codec = "flac";
    pcm.lossless = true;
    song.streams = {pcm};
    OUGHT(row_of(sheet_of(entry, &song), "sound.bitrate").aside.find("63%") != std::string::npos);
    song.streams.front().lossless = false;
    OUGHT(row_of(sheet_of(entry, &song), "sound.bitrate").aside.find('%') == std::string::npos);
    song.streams.clear();

    song.type = "audio/x-wavpack";
    SAME(row_of(sheet_of(entry, &song), "tags.title").locked, said::sheet::locked::tags());
    song.type = "audio/flac";

    Description pdf;

    pdf.type = "application/pdf";
    pdf.document = tal::meta::Document{"1.7", 12, {tal::meta::Sheet{595.28, 841.89, 12}}, 11, 3, 1, 8, 0, false, false};

    const PropertySheet pdfs = sheet_of(entry, &pdf);

    SAME(row_of(pdfs, "document.version").value, std::string{"1.7"});
    SAME(row_of(pdfs, "document.pages").value, std::string{"12"});
    SAME(row_of(pdfs, "document.page_size").value, std::string{"A4"});
    SAME(row_of(pdfs, "document.text").value, said::info::of("11", "12"));
    SAME(row_of(pdfs, "document.encrypted").value, said::info::no());
    OUGHT(std::find(pdfs.head.chips.begin(), pdfs.head.chips.end(), twa::SheetChip{"PDF 1.7"}) != pdfs.head.chips.end());

    pdf.document->sheets.front() = tal::meta::Sheet{300, 400, 1};
    SAME(row_of(sheet_of(entry, &pdf), "document.page_size").value, said::info::millimetres("106", "141"));

    Description mp4;

    mp4.type = "video/mp4";
    mp4.streams = {Stream{Stream::Kind::video, "h264", "", "", 1920, 1080}, Stream{Stream::Kind::audio, "aac", "pol", "", std::nullopt, std::nullopt, std::nullopt, std::nullopt, 2}};
    mp4.container = tal::meta::Container{.format = "MPEG-4", .version = "isom"};

    const PropertySheet films = sheet_of(entry, &mp4);

    SAME(row_of(films, "audio1.language").locked, said::sheet::locked::format());
    SAME(row_of(films, "general.title").locked, said::sheet::locked::format());
    OUGHT(row_of(films, "audio1.codec").locked.empty());

    Description other = photo_described();
    tal::fs::Entry second = entry;

    other.photo->model = "Pixel 8";
    other.photo->make = "Google";
    other.fields.erase(other.fields.begin());
    second.where = Path{"/home/q.jpg"};
    second.size = 3000;

    const PropertySheet two = twa::sheet_of(std::vector<SheetSource>{SheetSource{entry, &photo, nullptr, {}, {}}, SheetSource{second, &other, nullptr, {}, {}}});

    SAME(two.head.title, said::sheet::many(2, "2"));
    SAME(row_of(two, "photo.camera").value, said::sheet::different(said::sheet::times("Apple iPhone 13", "1") + ", " + said::sheet::times("Google Pixel 8", "1")));
    SAME(row_of(two, "photo.rating").values, (std::vector<std::string>{"4", ""}));
    SAME(row_of(two, "photo.rating").aside, said::sheet::one_for_all());
    SAME(row_of(two, "photo.keywords").value, std::string{"morze, zachód"});
    SAME(row_of(two, "photo.keywords").aside, said::sheet::same_in("2"));
    OUGHT(row_of(two, "photo.caption").own);
    SAME(row_of(two, "file.size").value, tal::text::size(5000));
    OUGHT(twa::row_in(two, "file.name") == nullptr);

    bool apart = false;

    for (const twa::SheetGroup& group : two.sections.front().groups)
        if (group.title == said::sheet::groups::each(said::sheet::groups::photo())) apart = group.rows.size() == 1 && group.rows.front().key == "photo.caption";

    OUGHT(apart);

    Description low = song;

    low.properties.rate = 44100;

    const PropertySheet sounds = twa::sheet_of(std::vector<SheetSource>{SheetSource{entry, &song, nullptr, {}, {}}, SheetSource{second, &song, nullptr, {}, {}}, SheetSource{entry, &low, nullptr, {}, {}}});

    SAME(row_of(sounds, "sound.duration").value, said::sheet::together("3:12:36.000"));
    SAME(row_of(sounds, "tags.title").aside, said::sheet::same_in("3"));
    OUGHT(sounds.head.standing.starts_with("⚠"));
    OUGHT(sounds.head.standing.find("p.jpg") != std::string::npos);
    OUGHT(std::any_of(sounds.head.chips.begin(), sounds.head.chips.end(), [](const twa::SheetChip& one) { return one.text.find("×2") != std::string::npos; }));
    SAME(twa::differing({"a", "b", "c", "d"}), said::sheet::different("4"));
    SAME(twa::differing({"1997", "1996", "1996"}), said::sheet::different(said::sheet::times("1996", "2") + ", " + said::sheet::times("1997", "1")));
    SAME(two.sections.front().groups.front().title, said::sheet::groups::shared(said::sheet::groups::photo()));

    Description lone = mp4;
    Description pair = mp4;

    lone.container->format = "Matroska";
    pair.container->format = "Matroska";
    pair.streams.push_back(pair.streams.back());

    const PropertySheet uneven = twa::sheet_of(std::vector<SheetSource>{SheetSource{entry, &lone, nullptr, {}, {}}, SheetSource{second, &pair, nullptr, {}, {}}});

    SAME(row_of(uneven, "audio2.name").locked, said::sheet::locked::some());
    OUGHT(row_of(uneven, "audio1.name").locked.empty());

    const PropertySheet mixed = twa::sheet_of(std::vector<SheetSource>{SheetSource{entry, &song, nullptr, {}, {}}, SheetSource{second, &photo, nullptr, {}, {}}});

    SAME(mixed.sections.size(), std::size_t{1});
    SAME(mixed.sections.front().id, std::string{"file"});

    SAME(twa::taken_stamp("2024-07-08T09:10:11+02:00"), twa::taken_stamp("2024-07-08T09:10:11"));
    OUGHT(!twa::taken_stamp("2024-07-08"));
    SAME(twa::turned(2, true), std::uint8_t{7});
    SAME(twa::turned(8, true), std::uint8_t{1});
    SAME(twa::primaries_named(12), std::string{"Display P3"});
    SAME(twa::matrix_named(10), std::string{"BT.2020 CL"});
}

// A photo in the card shows its fields once read; its caption changes in its row, an empty one
// clears it, the digit of a rating gives it, ← and → turn the photo (and back to as it was is no
// change), the orientation is chosen from its list, a rating out of 0 to 5 is refused, a moment it
// was taken given; all wait and Ctrl+S writes them as one change of the photo, one record of the
// journal, which Ctrl+Z takes back whole, its last change too. Two photos marked take one set of
// keywords for both.
TRIAL("Properties: the fields of photos changed in their rows, saved, undone") {
    Desk desk;
    Scene scene{{.screen = {120, 36}}};

    furnish(desk);

    tal::meta::Edit first;

    first.description = "Morze";
    first.keywords = std::vector<std::string>{"lato"};
    write_photo(desk, "/home/p.png", first);
    write_photo(desk, "/home/q.png", tal::meta::Edit{});

    const auto before = entry_of(desk, "/home/p.png");

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.folder().point("p.png");
    shown.settle();

    SAME(shown.row("photo.caption").value, std::string{"Morze"});

    shown.change("photo.caption", "Bałtyk");

    SAME(shown.row("photo.caption").value, std::string{"Bałtyk"});

    shown.view().go_to("photo.rating");
    scene.press(Key{U'4'});
    shown.settle();

    SAME(shown.row("photo.rating").value, std::string{"★★★★☆"});

    shown.open_field("photo.rating");

    SAME(*shown.field().text, std::string{"4"});

    shown.field().text = std::string{"7"};
    scene.press(Key{Code::enter});
    scene.wait(0ms);

    SAME(shown.view().note(), "✗ " + said::info::rating_wrong());

    scene.press(Key{Code::escape});
    shown.view().go_to("photo.orientation");
    scene.press(Key{Code::right});
    shown.settle();

    SAME(shown.row("photo.orientation").value, said::info::orientations::right());

    scene.press(Key{Code::left});
    shown.settle();

    OUGHT(std::none_of(shown.card().pending().begin(), shown.card().pending().end(), [](const twa::Change& one) { return one.key == "photo.orientation"; }));

    shown.open_field("photo.orientation");

    OUGHT(shown.view().editor() != nullptr);
    OUGHT(scene.where("› " + said::info::orientations::normal()).has_value());

    scene.press(Key{Code::down});
    scene.press(Key{Code::down});
    scene.press(Key{Code::enter});
    shown.settle();

    SAME(shown.row("photo.orientation").raw, std::string{"3"});

    shown.change("photo.taken", "2025-01-02 03:04");
    shown.change("photo.author", "");

    SAME(shown.card().pending().size(), std::size_t{4});

    shown.change("photo.caption", "");
    shown.save();

    const tal::meta::Description written = described_at(desk, "/home/p.png");

    OUGHT(!twa::photo_text(written, twa::PhotoField::caption));
    SAME(twa::photo_rating(written), std::optional<std::int64_t>{4});
    SAME(written.photo->orientation, std::uint8_t{3});
    SAME(shown.row("photo.taken").value, tal::text::date(local(2025, 1, 2, 3, 4), tal::text::Style::stamp));
    SAME(shown.screen->journal().records().size(), std::size_t{1});
    SAME(shown.screen->journal().entry(0, 1).text, said::journal::alter_named("p.png"));

    Journal read;

    OUGHT(read.read(shown.screen->journal().written()));
    OUGHT(read.records()[0].steps == shown.screen->journal().records()[0].steps);

    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settle();

    const tal::meta::Description back = described_at(desk, "/home/p.png");

    SAME(twa::photo_text(back, twa::PhotoField::caption), std::optional<std::string>{"Morze"});
    OUGHT(!twa::photo_rating(back));
    OUGHT(!twa::photo_text(back, twa::PhotoField::taken));
    SAME(back.photo->orientation, std::uint8_t{1});
    OUGHT(entry_of(desk, "/home/p.png").modified == before.modified);

    shown.folder().point("p.png");
    shown.folder().toggle();
    shown.folder().point("q.png");
    shown.folder().toggle();
    shown.settle();
    shown.show_together();

    SAME(shown.row("photo.keywords").value, twa::differing({"lato", ""}));

    shown.change("photo.keywords", "lato, morze, góry");
    shown.save();

    const auto keywords_of = [&desk](const char* where) { return twa::photo_keywords(described_at(desk, where)); };

    OUGHT(keywords_of("/home/p.png") == (std::vector<std::string>{"lato", "morze", "góry"}));
    OUGHT(keywords_of("/home/q.png") == (std::vector<std::string>{"lato", "morze", "góry"}));
    SAME(shown.screen->journal().entry(0, 1).text, said::journal::alter(2, "2"));
}

// Alt+P carries the fields of a photo picked in the card onto the photos marked, each as the photo
// under the cursor holds it and one it lacks cleared; an entry that is no photo is passed over.
// They wait, and Ctrl+S writes them as one change undone together.
TRIAL("Carry: the fields of a photo carried onto the photos marked") {
    Desk desk;
    Scene scene{{.screen = {120, 36}}};

    furnish(desk);

    tal::meta::Edit model;
    tal::meta::Edit other;

    model.description = "Morze";
    model.rating = 3;
    model.orientation = 6;
    other.description = "Stare";
    other.creator = "Ktoś";
    other.keywords = std::vector<std::string>{"stare"};
    write_photo(desk, "/home/p.png", model);
    write_photo(desk, "/home/q.png", other);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};
    const auto text = [](const tal::meta::Description& one, twa::PhotoField field) { return twa::photo_text(one, field).value_or("none"); };

    shown.folder().point("p.png");
    shown.settle();

    for (const char* one : {"photo.caption", "photo.author", "photo.rating", "photo.keywords", "photo.orientation"}) shown.card().pick(one);

    shown.folder().point("q.png");
    shown.folder().toggle();
    shown.folder().point("c.txt");
    shown.folder().toggle();
    shown.folder().point("p.png");
    shown.settle();
    shown.activate(1);
    scene.press(Key{U'p', Mods{.alt = true}});
    shown.settle();

    SAME(shown.card().files_pending(), std::size_t{1});
    SAME(text(described_at(desk, "/home/q.png"), twa::PhotoField::caption), std::string{"Stare"});

    shown.save();

    const tal::meta::Description carried = described_at(desk, "/home/q.png");

    SAME(text(carried, twa::PhotoField::caption), std::string{"Morze"});
    SAME(text(carried, twa::PhotoField::author), std::string{"none"});
    SAME(twa::photo_rating(carried), std::optional<std::int64_t>{3});
    OUGHT(twa::photo_keywords(carried).empty());
    SAME(carried.photo->orientation, std::uint8_t{6});
    SAME(shown.screen->journal().records().size(), std::size_t{1});
    SAME(shown.screen->journal().entry(0, 1).text, said::journal::alter_named("q.png"));

    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settle();

    const tal::meta::Description back = described_at(desk, "/home/q.png");

    SAME(text(back, twa::PhotoField::caption), std::string{"Stare"});
    SAME(text(back, twa::PhotoField::author), std::string{"Ktoś"});
    OUGHT(!twa::photo_rating(back));
    OUGHT(twa::photo_keywords(back) == (std::vector<std::string>{"stare"}));
    SAME(back.photo->orientation, std::uint8_t{1});
}

// The tags of a sound change in their rows and Ctrl+S writes them. Two sounds marked: a tag they
// share stands as it is; one that differs takes one value for both; a title, each one's own, opens
// the window of their values, entry by entry, which Ctrl+Z takes back together and refuses a value
// not of its form; the track numbers are numbered from 1 in the order of the panel. One record of
// the journal, taken back whole.
TRIAL("Properties: the tags of sounds, their values entry by entry and numbered") {
    Desk desk;
    Scene scene{{.screen = {140, 40}}};

    furnish(desk);
    desk.write_file("/home/m1.mp3", twa::trial::mp3({{"TIT2", "Jeden"}, {"TALB", "Album"}, {"TRCK", "5"}, {"TDRC", "1996"}}));
    desk.write_file("/home/m2.mp3", twa::trial::mp3({{"TIT2", "Dwa"}, {"TALB", "Album"}, {"TRCK", "7"}, {"TDRC", "1997"}}));

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};
    const auto track = [&desk](const char* where) { return twa::track_of(Path{where}, described_at(desk, where), 2026); };

    shown.folder().point("m1.mp3");
    shown.settle();

    SAME(shown.row("tags.title").value, std::string{"Jeden"});
    OUGHT(shown.row("tags.title").locked.empty());

    shown.change("tags.album", "Nokturny");
    shown.save();

    SAME(track("/home/m1.mp3").album, std::string{"Nokturny"});

    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settle();

    SAME(track("/home/m1.mp3").album, std::string{"Album"});

    shown.folder().point("m1.mp3");
    shown.folder().toggle();
    shown.folder().point("m2.mp3");
    shown.folder().toggle();
    shown.settle();
    shown.show_together();

    SAME(shown.row("tags.album").aside, said::sheet::same_in("2"));
    SAME(shown.row("tags.date").value, twa::differing({"1996", "1997"}));
    OUGHT(shown.row("tags.title").own && shown.row("tags.track").own);

    shown.change("tags.date", "1998");

    SAME(shown.row("tags.date").value, std::string{"1998"});

    shown.open_field("tags.title");

    twa::ValuesForm* form = shown.top<twa::ValuesForm>();

    OUGHT(form != nullptr);

    if (form == nullptr) return;

    OUGHT(form->values() == (std::vector<std::string>{"Jeden", "Dwa"}));
    OUGHT(form->field().focused());

    form->field().text = std::string{"Raz"};
    scene.press(Key{Code::enter});
    scene.wait(0ms);
    form->field().text = std::string{"Drugi"};
    scene.press(Key{Code::enter, Mods{.ctrl = true}});
    shown.settle();

    OUGHT(shown.top<twa::ValuesForm>() == nullptr);
    SAME(shown.row("tags.title").value, twa::differing({"Raz", "Drugi"}));
    SAME(shown.card().pending().size(), std::size_t{3});

    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settle();

    SAME(shown.card().pending().size(), std::size_t{1});

    shown.open_field("tags.title");
    form = shown.top<twa::ValuesForm>();

    OUGHT(form != nullptr);

    if (form == nullptr) return;

    scene.press(Key{Code::enter});
    scene.wait(0ms);
    form->field().text = std::string{"Drugi"};
    scene.press(Key{Code::enter, Mods{.ctrl = true}});
    shown.settle();
    shown.open_field("tags.track");
    form = shown.top<twa::ValuesForm>();

    OUGHT(form != nullptr);

    if (form == nullptr) return;

    form->field().text = std::string{"0"};
    scene.press(Key{Code::enter, Mods{.ctrl = true}});
    shown.settle();

    OUGHT(shown.top<twa::ValuesForm>() == form);
    SAME(shown.card().pending().size(), std::size_t{2});

    scene.press(Key{U'n', Mods{.alt = true}});
    scene.wait(0ms);

    OUGHT(form->values() == (std::vector<std::string>{"1/2", "2/2"}));

    scene.press(Key{Code::enter, Mods{.ctrl = true}});
    shown.settle();
    shown.save();

    SAME(track("/home/m1.mp3").date, std::string{"1998"});
    SAME(track("/home/m2.mp3").title, std::string{"Drugi"});
    SAME(track("/home/m1.mp3").title, std::string{"Jeden"});
    SAME(track("/home/m2.mp3").number, std::optional<int>{2});
    SAME(track("/home/m2.mp3").numbers, std::optional<int>{2});
    SAME(shown.screen->journal().records().size(), std::size_t{2});
    SAME(shown.screen->journal().records().back().steps.size(), std::size_t{2});

    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settle();

    SAME(track("/home/m2.mp3").title, std::string{"Dwa"});
    SAME(track("/home/m2.mp3").number, std::optional<int>{7});
    SAME(track("/home/m1.mp3").date, std::string{"1996"});
}

// The languages of tracks: known by their codes of ISO 639-2 (B and T) and 639-1, and by the first
// part of a tag of BCP 47, in any case; said by their names with the code; their tags of BCP 47;
// the list narrowed by the letters typed, the code itself first.
TRIAL("Properties: the languages of tracks") {
    const twa::LanguageName* polish = twa::language_known("pol");

    OUGHT(polish != nullptr);

    if (polish == nullptr) return;

    SAME(polish->polish, std::string{"polski"});
    SAME(polish->english, std::string{"Polish"});
    OUGHT(twa::language_known("pl") == polish && twa::language_known("POL") == polish && twa::language_known("pl-PL") == polish);
    OUGHT(twa::language_known("ger") == twa::language_known("deu"));
    SAME(twa::language_tag(*twa::language_known("ger")), std::string{"de"});
    SAME(twa::language_tag(*twa::language_known("ace")), std::string{"ace"});
    OUGHT(twa::language_known("xx") == nullptr && twa::language_known("") == nullptr);
    SAME(twa::language_named("xyz"), std::string{"xyz"});
    OUGHT(twa::language_named("pol").ends_with(" (pol)"));
    SAME(twa::language_named("pl-PL"), twa::language_named("pol").substr(0, twa::language_named("pol").size() - 6) + " (pl-PL)");
    SAME(twa::languages_matching("pol").front()->code, std::string{"pol"});
    SAME(twa::languages_matching("pl").front()->code, std::string{"pol"});
    SAME(twa::languages_matching("").size(), twa::language_names().size());
    OUGHT(twa::languages_matching("qqqqq").empty());
    OUGHT(twa::language_names().size() > 400);

    const bool polish_said = tal::text::current().base() == "pl";

    SAME(twa::languages_matching(polish_said ? "angielski" : "english").front()->code, std::string{"eng"});

    const std::vector<const twa::LanguageName*> found = twa::languages_matching("pols");

    OUGHT(!found.empty() && found.front()->code == "pol");
}

// In the field of a moment, ↑ and ↓ step the part under the cursor (the year, the month, the day,
// the hour, the minute), the calendar following; Ctrl+N writes now. Tab takes the value and opens
// the next row that changes. While the card saves, the rows being saved are so (the spinner
// turning), and no row takes a value (the card is saving).
TRIAL("Properties: a moment stepped by its parts, Tab to the next field, the rows locked while saving") {
    Desk desk;
    Scene scene{{.screen = {120, 36}}};

    furnish(desk);
    tal::wait(desk.loop, desk.memory->change(Path{"/home/b.txt"}, tal::fs::Changing{std::nullopt, local(2024, 12, 31, 23, 59), std::nullopt}));

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};
    const auto said_as = [](int year, int month, int day, int hour, int minute) { return tal::text::date(local(year, month, day, hour, minute), tal::text::Style::stamp); };

    shown.open_field("file.modified");

    SAME(*shown.field().text, said_as(2024, 12, 31, 23, 59));

    const std::string& text = *shown.field().text;
    const std::size_t year = text.find("2024");

    shown.field().cursor = year;
    scene.press(Key{Code::up});
    scene.wait(0ms);

    SAME(*shown.field().text, said_as(2025, 12, 31, 23, 59));

    shown.field().cursor = shown.field().text->find("59");
    scene.press(Key{Code::up});
    scene.wait(0ms);

    SAME(*shown.field().text, said_as(2026, 1, 1, 0, 0));

    scene.press(Key{Code::down});
    scene.wait(0ms);

    SAME(*shown.field().text, said_as(2025, 12, 31, 23, 59));

    scene.press(Key{U'n', Mods{.ctrl = true}});
    scene.wait(0ms);

    OUGHT(twa::stamped(*shown.field().text).has_value());
    OUGHT(*twa::stamped(*shown.field().text) > local(2026, 1, 1, 0, 0));

    shown.field().text = said_as(2025, 12, 31, 23, 59);
    scene.press(Key{Code::tab});
    scene.wait(0ms);

    SAME(shown.view().editing(), std::string{"file.rights"});
    SAME(shown.card().pending().size(), std::size_t{1});

    shown.field().text = std::string{"600"};
    scene.press(Key{Code::enter});
    shown.settle();
    scene.press(Key{U's', Mods{.ctrl = true}});
    scene.wait(0ms);

    OUGHT(shown.card().saving() && shown.view().spinning() && !scene.where("⠹").has_value());
    OUGHT(shown.card().state_of(shown.row("file.rights")) == RowState::saving);
    OUGHT(shown.card().state_of(shown.row("file.name")) == RowState::locked);
    SAME(shown.card().give(shown.row("file.name"), "x.txt"), std::optional<std::string>{said::sheet::locked::saving()});

    shown.settle();

    OUGHT(!shown.card().saving() && !shown.view().spinning());
    OUGHT(entry_of(desk, "/home/b.txt").modified == local(2025, 12, 31, 23, 59));
    SAME(entry_of(desk, "/home/b.txt").rights, std::optional<std::uint16_t>{0600});
}

// The plan of a save, step by step: one revision of the headers of a film, its language given with
// the tag of BCP 47 when the track had one, and the revision before keeping what each track had
// (its language, its tag, its flags); one edit of the tags of a sound, its genre as it was beside;
// the keywords of a photo cleared by an empty value; the days and rights after the content, the
// names last, a name only for the entry it is of; an episode named as the library names it already
// is no rename.
TRIAL("Properties: the plan of a save, step by step") {
    using tal::meta::Description;
    using tal::meta::Stream;

    Desk desk;

    furnish(desk);

    const tal::Port<tal::fs::Files> files{desk.memory};
    Description film;
    Stream picture{Stream::Kind::video, "hevc"};
    Stream sound{Stream::Kind::audio, "ac3", "pl-PL", "Lektor"};

    picture.number = 1;
    sound.number = 2;
    sound.by_default = false;
    film.type = "video/x-matroska";
    film.streams = {picture, sound};
    film.container = tal::meta::Container{.format = "Matroska"};

    Description song;

    song.type = "audio/flac";
    song.fields = {{tal::meta::Scheme::vorbis, "GENRE", std::string{"Rock"}}};

    Description photo = photo_described();
    twa::Edited first{entry_of(desk, "/home/b.txt"), film};
    twa::Edited second{entry_of(desk, "/home/c.txt"), song};
    twa::Edited third{entry_of(desk, "/home/A"), photo};
    const std::vector<tal::Path> one{Path{"/home/b.txt"}};
    const std::vector<twa::Change> changes{
        {"file.name", "", "d.txt", "", one, 1},
        {"audio1.language", "", "eng", "", one, 1},
        {"audio1.default", "", "1", "", one, 1},
        {"file.rights", "", "600", "", one, 1},
        {"tags.genre", "", "Jazz", "", {Path{"/home/c.txt"}}, 1},
        {"tags.track", "", "3", "", {Path{"/home/c.txt"}}, 1},
        {"photo.keywords", "", " , ", "", {Path{"/home/A"}}, 1},
    };
    const twa::Plan plan = tal::wait(desk.loop, twa::planned(files, changes, {first, second, third}, std::nullopt, 2026));

    SAME(plan.steps.size(), std::size_t{5});
    SAME(plan.by.size(), plan.steps.size());

    const tal::meta::Revision& after = *plan.steps[0].after.revision;
    const tal::meta::Revision& before = *plan.steps[0].before.revision;

    SAME(after.tracks.size(), std::size_t{1});
    SAME(after.tracks[0].number, std::uint32_t{2});
    SAME(after.tracks[0].language, std::optional<std::string>{"eng"});
    SAME(after.tracks[0].language_bcp47, std::optional<std::string>{"en"});
    SAME(after.tracks[0].by_default, std::optional<bool>{true});
    SAME(before.tracks[0].language, std::optional<std::string>{"pol"});
    SAME(before.tracks[0].language_bcp47, std::optional<std::string>{"pl-PL"});
    SAME(before.tracks[0].by_default, std::optional<bool>{false});
    OUGHT(plan.by[0] == (std::vector<std::size_t>{1, 2}));

    SAME(plan.steps[1].after.tags->genre, std::optional<std::string>{"Jazz"});
    SAME(plan.steps[1].before.tags->genre, std::optional<std::string>{"Rock"});
    SAME(plan.steps[1].after.tags->track, std::optional<std::uint32_t>{3});
    OUGHT(!plan.steps[1].after.tags->tracks);

    OUGHT(plan.steps[2].after.photo->cleared == (std::vector<twa::PhotoField>{twa::PhotoField::keywords}));
    OUGHT(plan.steps[2].before.modified.has_value());

    SAME(plan.steps[3].after.rights, std::optional<std::uint16_t>{0600});
    OUGHT(plan.steps[3].from.same(Path{"/home/b.txt"}));

    OUGHT(plan.steps[4].deed == twa::Operation::Deed::moved);
    OUGHT(plan.steps[4].to.same(Path{"/home/d.txt"}));

    twa::Item show;

    desk.write_file("/home/Poirot S01E02 - Murder in Mews.mkv", "e");
    show.kind = twa::NfoKind::tvshow;
    show.where = Path{"/home"};
    show.episodes = {twa::DiskEpisode{1, 2, "Murder in Mews", Path{"/home/Poirot S01E02 - Murder in Mews.mkv"}}};

    const std::vector<twa::Change> same{{"episode.S01E02", "", "Murder in Mews", "", {Path{"/home"}}, 1}};
    const std::vector<twa::Change> other{{"episode.S01E02", "", "Murder in the Mews", "", {Path{"/home"}}, 1}};

    OUGHT(tal::wait(desk.loop, twa::planned(files, same, {}, show, 2026)).steps.empty());
    SAME(tal::wait(desk.loop, twa::planned(files, other, {}, show, 2026)).steps.size(), std::size_t{1});
}

namespace {

// The MD5 and SHA-1 of `text` in hexadecimal.
std::pair<std::string, std::string> md5_sha1(std::string_view text) {
    const std::array<tal::checksums::Kind, 2> kinds{tal::checksums::Kind::md5, tal::checksums::Kind::sha1};
    tal::checksums::Checksums sums{kinds};
    std::vector<std::string> made;

    sums.feed(tal::bytes(std::string{text}));

    for (const tal::Bytes& one : sums.done()) {
        std::string hex;

        for (const std::byte part : one) {
            hex += "0123456789abcdef"[std::to_integer<unsigned>(part) >> 4];
            hex += "0123456789abcdef"[std::to_integer<unsigned>(part) & 15u];
        }

        made.push_back(hex);
    }

    return {made[0], made[1]};
}

}

// Alt+Y in the card of a FLAC file: before, the rows say what a check would tell; the check runs as
// an operation of the queue, and then the sound is whole by its MD5, the head says so, the five
// sums stand, a sum pasted finds its kind (or none), a file of sums beside it agrees. The check is
// kept: shown again, the file has it at once.
TRIAL("Properties: Alt+Y checks a FLAC file whole, its sums compared and those beside it") {
    Desk desk;
    Scene scene{{.screen = {150, 44}}};
    const auto [md5, sha1] = md5_sha1(twa::sounds::stereo);

    furnish(desk);
    desk.write_file("/home/n.flac", std::string{twa::sounds::stereo});
    desk.write_file("/home/album.md5", md5 + " *n.flac\n");

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.folder().point("n.flac");
    shown.settle();

    SAME(shown.row("sound.integrity").value, std::string{"—"});
    SAME(shown.row("sound.integrity").aside, said::sheet::check::press());
    SAME(shown.row("sums.md5").value, std::string{"—"});
    SAME(shown.row("sums.beside1").label, std::string{"album.md5"});
    SAME(shown.row("sums.beside1").value, said::sheet::sums::beside_waiting("MD5"));
    SAME(shown.row("loud.measured").aside, said::sheet::loud::press());
    SAME(shown.row("sound.blocks").value, said::sheet::samples(4608, "4608"));

    scene.press(Key{U'y', Mods{.alt = true}});
    shown.settle();

    SAME(shown.row("sound.integrity").value, said::sheet::check::whole(5, "5"));
    SAME(shown.row("sums.md5").value, md5);
    SAME(shown.row("sums.sha1").value, sha1);
    SAME(shown.row("sums.beside1").value, said::sheet::sums::beside_agrees("MD5"));
    OUGHT(shown.row("sound.md5").value.ends_with(said::sheet::check::md5_agrees()));
    OUGHT(shown.card().sheet().head.standing.find(said::sheet::head::md5()) != std::string::npos);
    OUGHT(shown.row("loud.measured").kind == RowKind::action);
    SAME(shown.screen->checks().size(), std::size_t{1});
    OUGHT(shown.screen->operations().all().back()->kind() == twa::Operation::Kind::check);

    shown.change("sums.compare", sha1);

    SAME(shown.row("sums.compare").aside, said::sheet::sums::agrees("SHA-1"));
    SAME(shown.row("sums.sha1").aside, said::sheet::sums::matched());
    OUGHT(shown.card().pending().empty());

    shown.change("sums.compare", "ffff");

    SAME(shown.row("sums.compare").aside, said::sheet::sums::fits_none());

    shown.folder().point("b.txt");
    shown.settle();
    shown.folder().point("n.flac");
    shown.settle();

    SAME(shown.row("sound.integrity").value, said::sheet::check::whole(5, "5"));
    OUGHT(shown.row("sums.compare").value.empty());

    // A sum or a measure is the file's own: Alt+P carries none of it.
    shown.folder().point("b.txt");
    shown.folder().toggle();
    shown.folder().point("n.flac");
    shown.settle();
    shown.change("sums.compare", sha1);
    shown.card().pick("sums.compare");
    shown.card().pick("sums.md5");
    shown.card().pick("loud.measured");
    shown.activate(1);
    scene.press(Key{U'p', Mods{.alt = true}});
    shown.settle();

    OUGHT(shown.top<tal::Message>() != nullptr && scene.where(said::forms::carry_none().substr(0, 20)).has_value());
    OUGHT(shown.card().pending().empty());
}

// A damaged FLAC file: the check finds the damaged frame, says where, and the head says it is
// damaged. A pasted sum before any check starts one.
TRIAL("Properties: a damaged FLAC found so, a sum pasted before the check starting it") {
    Desk desk;
    Scene scene{{.screen = {150, 44}}};
    std::string spoiled{twa::sounds::stereo};

    spoiled[23816] = static_cast<char>(spoiled[23816] ^ 0x10);
    furnish(desk);
    desk.write_file("/home/x.flac", spoiled);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.folder().point("x.flac");
    shown.settle();
    shown.change("sums.compare", md5_sha1(spoiled).first);
    shown.settle();

    SAME(shown.row("sums.compare").aside, said::sheet::sums::agrees("MD5"));
    OUGHT(shown.row("sound.integrity").value.starts_with("✗"));
    OUGHT(shown.row("sound.integrity").value.find("20") != std::string::npos);
    OUGHT(shown.card().sheet().head.standing.find(said::sheet::head::damaged()) != std::string::npos);
}

// The loudness measured goes into the tags: Enter on it makes the gain and the peak of the track
// wait, Ctrl+S writes them; the check of the sound stays with the file after its tags were
// written. The new fields of tags change like the others, an ISRC out of its form is refused, the
// other fields fold out and change by their keys, and Ctrl+Z takes it all back.
TRIAL("Properties: the loudness measured written into the tags, composer, ISRC and the other fields") {
    Desk desk;
    Scene scene{{.screen = {150, 50}}};

    furnish(desk);
    desk.write_file("/home/t.flac", std::string{twa::sounds::tone});

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};
    const auto fields = [&desk] { return described_at(desk, "/home/t.flac").fields; };
    const auto holding = [&](const std::string& key, const std::string& value) {
        const std::vector<tal::meta::Field> now = fields();

        return std::any_of(now.begin(), now.end(), [&](const tal::meta::Field& one) { return one.key == key && one.value == tal::meta::Value{value}; });
    };
    const auto keyed = [&](const std::string& key) {
        const std::vector<tal::meta::Field> now = fields();

        return std::any_of(now.begin(), now.end(), [&](const tal::meta::Field& one) { return one.key == key; });
    };

    shown.folder().point("t.flac");
    shown.settle();
    shown.activate(2);
    scene.press(Key{U'y', Mods{.alt = true}});
    shown.settle();

    OUGHT(shown.row("loud.measured").value.starts_with(said::sheet::loud::lufs(tal::text::number(-23.0, 1))));

    shown.open_field("loud.measured");
    shown.settle();

    const std::string gain = twa::gain_written(-18.0 - shown.card().checks().front()->loudness.value_or(0));

    SAME(shown.row("tags.track_gain").value, gain);
    SAME(shown.card().pending().size(), std::size_t{2});

    shown.change("tags.composer", "Chopin");
    shown.change("tags.album_gain", "\xE2\x88\x92" "3,5");
    shown.change("tags.isrc", "PL-A01-12-34567");
    shown.open_field("tags.isrc");
    shown.view().editor()->text = std::string{"PL-A0"};
    scene.press(Key{Code::enter});
    scene.wait(0ms);

    SAME(shown.view().note(), "✗ " + said::sheet::wrong::isrc());

    scene.press(Key{Code::escape});
    shown.save();

    OUGHT(holding("REPLAYGAIN_TRACK_GAIN", gain));
    OUGHT(holding("COMPOSER", "Chopin"));
    OUGHT(holding("REPLAYGAIN_ALBUM_GAIN", "-3.50 dB"));
    OUGHT(holding("ISRC", "PLA011234567"));
    OUGHT(keyed("REPLAYGAIN_TRACK_PEAK"));
    SAME(shown.row("sound.integrity").value, said::sheet::check::whole(21, "21"));

    shown.open_field("tags.others");
    shown.settle();

    SAME(shown.row("tags.raw:vorbis:ENCODER").value.substr(0, 4), std::string{"Lavf"});

    shown.change("tags.raw:vorbis:ENCODER", "twa");
    shown.save();

    OUGHT(holding("ENCODER", "twa"));

    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settle();

    OUGHT(!holding("ENCODER", "twa"));

    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settle();

    OUGHT(!holding("COMPOSER", "Chopin"));
    OUGHT(!keyed("REPLAYGAIN_TRACK_GAIN"));
}

// Two FLAC files of one album, marked, nothing else of it in their folder: checked together, the
// head counts what agrees; the album measured gives each its track and both the album; a third of
// the album left out of the marks makes them no whole album.
TRIAL("Properties: an album checked together, its loudness measured into the tags of all") {
    Desk desk;
    Scene scene{{.screen = {150, 50}}};
    tal::meta::Edit album;

    album.album = "Nokturny";
    album.album_artist = "Pires";
    furnish(desk);
    desk.make_folder("/home/al");

    for (const char* where : {"/home/al/1.flac", "/home/al/2.flac"}) {
        desk.write_file(where, std::string{twa::sounds::stereo});
        tal::wait(desk.loop, tal::meta::write_edit(Path{where}, album, {}, tal::Port<tal::fs::Files>{desk.memory}));
    }

    desk.write_file("/home/al/3.flac", std::string{twa::sounds::tone});

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.folder().go(Path{"/home/al"});
    shown.settle();
    shown.folder().point("1.flac");
    shown.folder().toggle();
    shown.folder().point("2.flac");
    shown.folder().toggle();
    shown.settle();
    shown.show_together();
    OUGHT(shown.card().sheet().head.standing.find(said::sheet::many_checks::unchecked(2, "2")) == std::string::npos);

    shown.activate(2);
    scene.press(Key{U'y', Mods{.alt = true}});
    shown.settle();

    OUGHT(shown.card().sheet().head.standing.find(said::sheet::many_checks::sound(2, "2")) != std::string::npos);
    OUGHT(shown.row("loud.album").kind == RowKind::action);

    std::vector<tal::meta::Loudness> parts;

    for (const std::optional<twa::Checked>& one : shown.card().checks()) parts.push_back(twa::loudness_of(*one));

    const tal::meta::Loudness whole = tal::meta::together(parts);
    const std::string gain = said::sheet::loud::db(tal::text::number(-18.0 - whole.integrated.value_or(0), 2));

    SAME(shown.row("loud.album").aside, said::sheet::loud::album_aside(gain, tal::text::number(whole.peak, 6)));

    shown.open_field("loud.album");
    shown.settle();

    SAME(shown.card().pending().size(), std::size_t{6});

    shown.save();

    for (const char* where : {"/home/al/1.flac", "/home/al/2.flac"}) {
        const std::vector<tal::meta::Field> now = described_at(desk, where).fields;

        OUGHT(std::any_of(now.begin(), now.end(), [](const tal::meta::Field& one) { return one.key == "REPLAYGAIN_ALBUM_GAIN"; }));
        SAME(twa::tag_text(described_at(desk, where), "album_peak"), twa::peak_written(whole.peak));
    }

    // Marked with a track of another album, they are no album.
    tal::meta::Edit other = album;

    other.album = "Inne";
    tal::wait(desk.loop, tal::meta::write_edit(Path{"/home/al/3.flac"}, other, {}, tal::Port<tal::fs::Files>{desk.memory}));
    shown.folder().point("2.flac");
    shown.folder().toggle();
    shown.folder().point("3.flac");
    shown.folder().toggle();
    shown.settle();
    shown.show_together();

    OUGHT(!twa::row_in(shown.card().sheet(), "loud.album"));

    shown.folder().point("3.flac");
    shown.folder().toggle();
    shown.folder().point("2.flac");
    shown.folder().toggle();
    shown.settle();
    shown.show_together();

    OUGHT(twa::row_in(shown.card().sheet(), "loud.album"));

    tal::wait(desk.loop, tal::meta::write_edit(Path{"/home/al/3.flac"}, album, {}, tal::Port<tal::fs::Files>{desk.memory}));
    shown.card().relook();
    shown.settle();

    OUGHT(!twa::row_in(shown.card().sheet(), "loud.album"));
}

namespace {

using Line = twa::trial::ScriptedWeb::Line;
using State = twa::Brainz::State;

// The release r-1 as MusicBrainz gives it: the nocturnes, two tracks of one disc, with the label,
// the catalogue number and the ISRC of the first recording.
constexpr std::string_view nocturnes = R"({"id": "r-1", "title": "Nokturny", "date": "1996-03-01", "country": "DE",
    "artist-credit": [{"name": "Fryderyk Chopin", "artist": {"id": "a-1"}}], "release-group": {"id": "g-1", "first-release-date": "1990"},
    "label-info": [{"catalog-number": "447 096-2", "label": {"name": "Deutsche Grammophon"}}],
    "media": [{"position": 1, "format": "CD", "tracks": [
        {"position": 1, "title": "Nokturn b-moll", "length": 312400, "artist-credit": [{"name": "Maria João Pires"}], "recording": {"id": "rec-1", "isrcs": ["DEF069612345"]}},
        {"position": 2, "title": "Nokturn Es-dur", "length": 270000, "artist-credit": [{"name": "Maria João Pires"}], "recording": {"id": "rec-2"}}]}]})";

// The tags of the track `number` of r-1 as MusicBrainz says them but the title `title`, the date
// only its year, and the release and the recording by their numbers (`release`, `recording`).
tal::meta::Edit nocturne(std::uint32_t number, std::string title, std::string release, std::string recording) {
    tal::meta::Edit made;

    made.title = std::move(title);
    made.artist = "Maria João Pires";
    made.album = "Nokturny";
    made.album_artist = "Fryderyk Chopin";
    made.track = number;
    made.tracks = 2;
    made.date = "1996";
    made.label = "Deutsche Grammophon";
    made.catalog = "447 096-2";
    made.release_id = std::move(release);
    made.recording_id = std::move(recording);

    if (number == 1) made.isrc = "DEF069612345";

    return made;
}

// A FLAC file at `where` tagged with `tags`.
void write_flac(Desk& desk, const char* where, const tal::meta::Edit& tags) {
    desk.write_file(where, std::string{twa::sounds::stereo});
    tal::wait(desk.loop, tal::meta::write_edit(Path{where}, tags, {}, tal::Port<tal::fs::Files>{desk.memory}));
}

// The loop of `desk` turned for a second and a half: longer than MusicBrainz is waited for between
// two questions, so that one asked twice would be asked by then.
void linger(Desk& desk) {
    const auto until = std::chrono::steady_clock::now() + 1500ms;

    while (std::chrono::steady_clock::now() < until) (void)desk.loop.turn(std::chrono::steady_clock::now() + 10ms);
}

}

// A FLAC of the release r-1: MusicBrainz asked once, its section with the pages of the recording,
// release, group and artist (Enter opens one); the title and the date differ, each with what
// MusicBrainz says beside it, and the head counts them; while it is asked, its section loads.
// Ctrl+B (or the action under the sections, there only then) takes what it says on a row that
// differs, not on one that agrees; saved, all agrees, from the release kept; Ctrl+R asks again.
TRIAL("Properties: MusicBrainz asked for a sound of its release, the tags compared, Ctrl+B taking what it says") {
    Desk desk;
    Scene scene{{.screen = {150, 50}}};

    furnish(desk);
    write_flac(desk, "/home/n.flac", nocturne(1, "Nokturn B-moll", "r-1", "rec-1"));
    desk.web->script = {Line{"/ws/2/release/r-1?", 200, std::string{nocturnes}}};

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    desk.web->hold();
    shown.folder().point("n.flac");
    shown.settle();
    shown.card().relook();
    shown.settle();

    OUGHT(shown.card().brainz().front().state == State::asking);
    OUGHT(shown.row("mb.state").loading && shown.row("mb.state").value.empty());
    OUGHT(shown.card().sheet().head.standing.find("MusicBrainz") == std::string::npos);

    desk.web->release();
    UNTIL(desk.loop, shown.card().brainz().front().state == State::found);
    linger(desk);
    shown.settle();

    SAME(desk.web->asked.size(), std::size_t{1});
    OUGHT(shown.row("mb.recording").value.starts_with("Nokturn b-moll"));
    SAME(shown.row("mb.recording").aside, twa::brainz_address("recording", "rec-1"));
    OUGHT(shown.row("mb.recording").kind == RowKind::action);
    OUGHT(shown.row("mb.release").value.find("1996-03-01") != std::string::npos);
    SAME(shown.row("mb.group").value, said::sheet::brainz::first("1990"));
    SAME(shown.row("mb.artist").raw, twa::brainz_address("artist", "a-1"));
    SAME(shown.row("tags.title").aside, said::sheet::brainz::differs("Nokturn b-moll"));
    SAME(shown.row("tags.date").aside, said::sheet::brainz::differs("1996-03-01"));
    OUGHT(shown.row("tags.album").aside.empty() && shown.row("tags.isrc").aside.empty() && shown.row("tags.disc").aside.empty());
    OUGHT(shown.card().sheet().head.standing.find(said::sheet::head::brainz_differs(2, "2")) != std::string::npos);

    shown.activate(2);
    shown.view().go_to("mb.release");
    scene.press(Key{Code::enter});
    shown.settle();

    OUGHT(!desk.processes->started().empty() && desk.processes->started().back().arguments == std::vector<std::string>{twa::brainz_address("release", "r-1")});

    shown.view().go_to("tags.album");
    scene.press(Key{U'b', Mods{.ctrl = true}});
    scene.wait(0ms);

    const std::vector<std::string> agreeing = shown.view().acts();

    OUGHT(shown.card().pending().empty());
    OUGHT(std::none_of(agreeing.begin(), agreeing.end(), [](const std::string& one) { return one.starts_with(said::sheet::acts::brainz()); }));

    shown.view().go_to("tags.title");
    scene.wait(0ms);

    SAME(shown.view().acts().back(), said::sheet::acts::brainz() + " " + said::sheet::acts::brainz_key());
    SAME(shown.view().actions().area().size.high, static_cast<int>(shown.view().acts().size()));

    scene.click(scene.where(said::sheet::acts::brainz()).value_or(tal::Spot{}));
    shown.view().go_to("tags.date");
    scene.press(Key{U'b', Mods{.ctrl = true}});
    scene.wait(0ms);

    SAME(shown.card().pending().size(), std::size_t{2});
    SAME(shown.card().pending().front().raw, std::string{"Nokturn b-moll"});

    shown.save();

    SAME(twa::tag_text(described_at(desk, "/home/n.flac"), "title"), std::string{"Nokturn b-moll"});
    SAME(twa::tag_text(described_at(desk, "/home/n.flac"), "date"), std::string{"1996-03-01"});
    OUGHT(shown.card().sheet().head.standing.find(said::sheet::head::brainz_agrees()) != std::string::npos);
    SAME(desk.web->asked.size(), std::size_t{1});

    shown.activate(2);
    scene.press(Key{U'r', Mods{.ctrl = true}});
    shown.settle();
    UNTIL(desk.loop, desk.web->asked.size() == 2 && shown.card().brainz().front().state == State::found);

    shown.card().relook();
    shown.settle();
    linger(desk);

    SAME(desk.web->asked.size(), std::size_t{2});
}

// Two tracks of r-1 marked, the title of one as MusicBrainz says it: the release asked for once;
// beside the title, in how many of them it agrees, and Ctrl+B gives the other its title, and each
// its own date. Then, one at a time, a release MusicBrainz does not
// know (kept, so not asked again), one it cannot be reached for until Ctrl+R asks again, and a
// track not on its release.
TRIAL("Properties: tracks of one release asked for once, Ctrl+B giving each its own; a release unknown, unreachable, a track not on it") {
    Desk desk;
    Scene scene{{.screen = {150, 50}}};

    furnish(desk);
    desk.make_folder("/home/al");
    write_flac(desk, "/home/al/1.flac", nocturne(1, "Track 1", "r-1", "rec-1"));
    write_flac(desk, "/home/al/2.flac", nocturne(2, "Nokturn Es-dur", "r-1", "rec-2"));
    write_flac(desk, "/home/al/3.flac", nocturne(3, "Track 3", "r-1", "rec-3"));
    write_flac(desk, "/home/al/x.flac", nocturne(1, "X", "r-404", "rec-1"));
    write_flac(desk, "/home/al/y.flac", nocturne(1, "Y", "r-500", "rec-1"));
    desk.web->script = {Line{"/ws/2/release/r-1?", 200, std::string{nocturnes}}, Line{"/ws/2/release/r-404?", 404, "{}"}, Line{"/ws/2/release/r-500?", 500, "{}", {}, 1},
                        Line{"/ws/2/release/r-500?", 200, R"({"id": "r-500", "title": "Y", "media": []})"}};

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    desk.web->hold();
    shown.folder().go(Path{"/home/al"});
    shown.settle();
    shown.folder().point("1.flac");
    shown.folder().toggle();
    shown.folder().point("2.flac");
    shown.folder().toggle();
    shown.settle();
    shown.show_together();
    UNTIL(desk.loop, shown.card().brainz().size() == 2 && shown.card().brainz()[1].state == State::asking);

    OUGHT(shown.card().sheet().head.loading);

    desk.web->release();
    UNTIL(desk.loop, shown.card().brainz().size() == 2 && shown.card().brainz()[1].state == State::found);
    shown.settle();

    OUGHT(!shown.card().sheet().head.loading);
    SAME(desk.web->asked.size(), std::size_t{1});
    SAME(shown.row("tags.title").aside, said::sheet::brainz::agree("1", "2"));
    OUGHT(shown.row("tags.album").aside != said::sheet::brainz::agree("2", "2"));
    OUGHT(shown.card().sheet().head.standing.find(said::sheet::many_brainz::said(said::sheet::many_brainz::differ(2, "2"))) != std::string::npos);

    shown.activate(2);
    shown.view().go_to("tags.title");
    scene.press(Key{U'b', Mods{.ctrl = true}});
    scene.wait(0ms);

    SAME(shown.card().pending().size(), std::size_t{1});
    SAME(shown.card().pending()[0].raw, std::string{"Nokturn b-moll"});
    OUGHT(shown.card().pending()[0].paths.size() == 1 && shown.card().pending()[0].paths.front().same(Path{"/home/al/1.flac"}));

    shown.view().go_to("tags.date");
    scene.press(Key{U'b', Mods{.ctrl = true}});
    scene.wait(0ms);

    SAME(shown.card().pending().size(), std::size_t{3});
    SAME(shown.card().pending()[2].raw, std::string{"1996-03-01"});
    OUGHT(shown.card().pending()[2].paths.front().same(Path{"/home/al/2.flac"}));

    shown.card().discard();
    shown.folder().point("1.flac");
    shown.folder().toggle();
    shown.folder().point("2.flac");
    shown.folder().toggle();
    shown.folder().point("3.flac");
    shown.settle();

    SAME(shown.row("mb.recording").value, said::sheet::brainz::unmatched());
    OUGHT(shown.card().sheet().head.standing.find(said::sheet::head::brainz_unmatched()) != std::string::npos);

    shown.folder().point("x.flac");
    shown.settle();
    UNTIL(desk.loop, shown.card().brainz().front().state == State::missing);
    shown.settle();

    SAME(shown.row("mb.state").value, said::sheet::brainz::missing());

    shown.folder().point("y.flac");
    shown.settle();
    UNTIL(desk.loop, shown.card().brainz().front().state == State::offline);
    shown.settle();

    SAME(shown.row("mb.state").value, said::sheet::brainz::offline());
    OUGHT(shown.card().sheet().head.standing.find(said::sheet::head::brainz_offline()) != std::string::npos);

    shown.folder().point("x.flac");
    shown.settle();

    SAME(desk.web->asked.size(), std::size_t{3});

    shown.folder().point("y.flac");
    shown.settle();

    OUGHT(shown.card().brainz().front().state == State::offline);

    shown.activate(2);
    scene.press(Key{U'r', Mods{.ctrl = true}});
    shown.settle();
    UNTIL(desk.loop, shown.card().brainz().front().state == State::unmatched);
}

// MusicBrainz turned off in the options: the section says so, and nothing is asked; a sound that
// names no release has no section.
TRIAL("Properties: MusicBrainz turned off, nothing asked") {
    Desk desk;
    Scene scene{{.screen = {150, 50}}};

    furnish(desk);
    write_flac(desk, "/home/n.flac", nocturne(1, "N", "r-1", "rec-1"));
    desk.write_file("/home/plain.flac", std::string{twa::sounds::stereo});

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}, twa::trial::settings_of(desk, R"({"sources": {"off": ["imdb", "musicbrainz"]}})")};

    shown.folder().point("n.flac");
    shown.settle();

    SAME(shown.row("mb.state").value, said::sheet::brainz::off());
    OUGHT(shown.card().sheet().head.standing.find("MusicBrainz") == std::string::npos);
    OUGHT(desk.web->asked.empty());

    shown.folder().point("plain.flac");
    shown.settle();

    OUGHT(!twa::row_in(shown.card().sheet(), "mb.state") && !twa::row_in(shown.card().sheet(), "mb.recording"));
}

// Ctrl+E in the card of a FLAC file: a popup asks what to do with its report in the form of
// MediaInfo, and the bar of the card says how it went: its text copied (as `report_text` gives
// it), its JSON copied, the text and the JSON saved beside the file. A file there already is not
// written over: the bar asks, and the next save there writes over it, unless the cursor moved in
// between. A folder has no report, and nothing pops up.
TRIAL("Properties: MediaInfo copied and saved from the card") {
    namespace choices = said::report::choices;
    Desk desk;
    Scene scene{{.screen = {150, 50}}};

    furnish(desk);
    desk.write_file("/home/n.flac", std::string{twa::sounds::stereo});

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};
    twa::Workspace& workspace = shown.screen->workspace();
    const auto chosen = [&](char32_t letter) {
        scene.press(Key{U'e', Mods{.ctrl = true}});
        scene.wait(0ms);
        scene.press(Key{letter});
        shown.settle();
    };
    const auto held = [&desk](const char* path) { return tal::text::of(tal::wait(desk.loop, desk.memory->read(Path{path})).value()); };

    shown.folder().point("A");
    shown.settle();
    shown.activate(2);
    scene.press(Key{U'e', Mods{.ctrl = true}});
    shown.settle();

    OUGHT(!scene.where(choices::copy_text::text()).has_value());

    shown.folder().point("n.flac");
    shown.settle();
    shown.activate(2);

    auto* card = dynamic_cast<PropertiesCard*>(workspace.panes()[1]->card());
    auto* view = dynamic_cast<twa::PropertiesView*>(workspace.panes()[1]->view());

    if (card == nullptr || view == nullptr || card->described().empty() || !card->described().front()) {
        OUGHT(false);

        return;
    }

    const std::vector<twa::Report> reports{twa::report_of(card->entries().front(), *card->described().front())};
    const std::string text = twa::report_text(reports);
    const std::string json = twa::report_json(reports);

    scene.press(Key{U'e', Mods{.ctrl = true}});
    scene.wait(0ms);

    OUGHT(scene.where(choices::copy_text::text()).has_value() && scene.where(choices::save_json::text()).has_value());

    scene.press(Key{choices::copy_text::key()});
    shown.settle();

    SAME(desk.clipboard->copied.back(), text);
    OUGHT(text.starts_with("General\n") && text.find(twa::report_line("Format", "FLAC") + "\n") != std::string::npos);
    SAME(*view->bar().text, said::report::copied());
    OUGHT(!scene.where(choices::copy_text::text()).has_value());

    chosen(choices::copy_json::key());

    SAME(desk.clipboard->copied.back(), json);
    OUGHT(json.starts_with("{"));

    desk.clipboard->takes = false;
    chosen(choices::copy_text::key());

    SAME(*view->bar().text, said::report::uncopied());
    OUGHT(view->bar().has_class("wrong"));

    desk.clipboard->takes = true;

    chosen(choices::save_text::key());

    SAME(held("/home/n.flac.txt"), text);
    SAME(*view->bar().text, said::report::saved("n.flac.txt"));
    OUGHT(view->bar().has_class("saved"));

    chosen(choices::save_json::key());

    SAME(held("/home/n.flac.json"), json);

    tal::wait(desk.loop, desk.memory->write(Path{"/home/n.flac.txt"}, tal::bytes("old")));
    shown.settle();
    chosen(choices::save_text::key());

    SAME(held("/home/n.flac.txt"), std::string{"old"});
    SAME(*view->bar().text, said::report::overwrite("n.flac.txt"));
    OUGHT(view->bar().has_class("wrong"));
    OUGHT(card->overwrites(Path{"/home/n.flac.txt"}) && !card->overwrites(Path{"/home/n.flac.json"}));

    view->table().focus();
    scene.press(Key{Code::down});
    shown.settle();

    OUGHT(!card->overwrites(Path{"/home/n.flac.txt"}) && card->reported().empty());

    chosen(choices::save_text::key());

    SAME(held("/home/n.flac.txt"), std::string{"old"});

    chosen(choices::save_text::key());

    SAME(held("/home/n.flac.txt"), text);
    SAME(*view->bar().text, said::report::saved("n.flac.txt"));
}

// The actions under the sections, only those that make sense, with no cursor of their own: Check
// and MediaInfo for a sound, a click doing one. While the check goes on there is no Check, and its
// rows (the sums, the integrity, the loudness of a FLAC) load with how far it is: after 150 ms the
// spinner turns before their values and beside their sections, and it goes with the check, to start
// anew with the next. A click on Check checks. Two files: both at once by the action, and the
// comparison back. The switch "editable" is off: every row is in sight.
TRIAL("Properties: the actions under the sections and the spinner of what is worked out") {
    namespace acts = said::sheet::acts;
    namespace sections = said::sheet::sections;
    Desk desk;
    Scene scene{{.screen = {150, 50}}};

    furnish(desk);
    desk.write_file("/home/n.flac", std::string{twa::sounds::stereo});
    desk.write_file("/home/t.flac", std::string{twa::sounds::tone});

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.card().set_sieving(twa::Sieving{});
    const std::string check = acts::check() + " " + acts::check_key();
    const std::string mediainfo = acts::mediainfo() + " " + acts::mediainfo_key();
    const auto framed = [&scene](const std::string& text) {
        for (std::size_t tick = 0; tick < 10; ++tick)
            if (scene.where(std::string{twa::spinner_frame(tick)} + " " + text).has_value() || scene.where(text + " " + std::string{twa::spinner_frame(tick)}).has_value()) return true;

        return false;
    };

    shown.folder().point("n.flac");
    shown.settle();

    SAME(shown.view().acts(), (std::vector<std::string>{check, mediainfo}));
    SAME(shown.view().actions().area().size.high, 2);
    SAME(*shown.view().actions().current, std::size_t{2});
    OUGHT(!shown.view().spinning());

    scene.click(scene.where(acts::mediainfo()).value_or(tal::Spot{}));
    scene.wait(0ms);

    OUGHT(scene.where(said::report::choices::copy_text::text()).has_value());

    scene.press(Key{Code::escape});
    scene.wait(0ms);

    OUGHT(!scene.where(said::report::choices::copy_text::text()).has_value());

    shown.card().set_checking(42);
    shown.view().go_to("sound.integrity");
    scene.wait(0ms);

    SAME(shown.view().acts(), std::vector<std::string>{mediainfo});
    OUGHT(shown.row("sums.md5").loading && shown.row("sound.integrity").loading && shown.row("loud.measured").loading && !shown.row("sound.channels").loading);
    SAME(shown.row("sound.integrity").value, said::sheet::check::counting("42"));
    OUGHT(shown.view().spinning());
    OUGHT(scene.where("42%").has_value() && !framed("42%") && !framed(sections::sound()));

    scene.wait(160ms);

    OUGHT(framed("42%") && framed(sections::sound()) && framed(sections::file()) && framed(sections::loudness()) && !framed(sections::tags()));

    shown.card().set_checking(std::nullopt);
    scene.wait(0ms);

    OUGHT(!shown.view().spinning() && !framed(sections::sound()) && !shown.row("sound.integrity").loading);
    SAME(shown.view().acts(), (std::vector<std::string>{check, mediainfo}));

    shown.card().set_checking(43);
    scene.wait(0ms);

    OUGHT(scene.where("43%").has_value() && !framed("43%"));

    shown.card().set_checking(std::nullopt);
    scene.wait(0ms);
    scene.click(scene.where(acts::check()).value_or(tal::Spot{}));
    shown.settle();

    OUGHT(!shown.card().checks().empty() && shown.card().checks().front().has_value());

    shown.folder().point("n.flac");
    shown.folder().toggle();
    shown.folder().point("t.flac");
    shown.folder().toggle();
    shown.settle();

    OUGHT(shown.card().comparing());
    SAME(shown.view().acts().back(), acts::both() + " " + acts::both_key());

    scene.click(scene.where(acts::both()).value_or(tal::Spot{}));
    shown.settle();

    OUGHT(!shown.card().comparing());
    SAME(shown.view().acts().back(), acts::compared() + " " + acts::both_key());

    scene.click(scene.where(acts::compared()).value_or(tal::Spot{}));
    shown.settle();

    OUGHT(shown.card().comparing());
}

// While the card reads what a file holds, the list of its sections ends with a line for those still
// to come: empty for the first 150 ms, then the spinner alone; it goes once the file is read, the
// list as high as its sections. Two files of one size: the head turns the spinner until their
// bytes are compared. A third marked: no MediaInfo while it is read, the other two read already. A
// row being saved turns the spinner in place of its sign.
TRIAL("Properties: the spinner under the sections while the file is read") {
    Desk desk;
    Scene scene{{.screen = {150, 50}}};

    furnish(desk);
    desk.write_file("/home/n.flac", std::string{twa::sounds::stereo});

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.slow}};
    const tal::Model& parts = shown.view().sections().model();
    const auto spinner = [](const std::string& text) {
        for (std::size_t tick = 0; tick < 10; ++tick)
            if (text == twa::spinner_frame(tick)) return true;

        return false;
    };

    desk.slow->late = 400ms;
    shown.folder().point("n.flac");
    scene.wait(0ms);

    OUGHT(shown.card().reading() && parts.rows() > 0);
    SAME(parts.entry(parts.rows() - 1, 0).text, std::string{});

    scene.wait(160ms);

    OUGHT(shown.card().reading() && shown.view().spinning());
    OUGHT(spinner(parts.entry(parts.rows() - 1, 0).text));

    UNTIL(desk.loop, !shown.card().reading());
    shown.settle();

    OUGHT(!shown.view().spinning());
    SAME(parts.entry(parts.rows() - 1, 0).text, said::sheet::sections::mediainfo());
    SAME(shown.view().sections().area().size.high, static_cast<int>(parts.rows()));

    desk.write_file("/home/m.flac", std::string{twa::sounds::stereo});
    desk.write_file("/home/t.flac", std::string{twa::sounds::tone});
    shown.folder().refresh();
    shown.settle();
    shown.folder().point("m.flac");
    shown.folder().toggle();
    shown.folder().point("n.flac");
    shown.folder().toggle();
    UNTIL(desk.loop, shown.card().entries().size() == 2 && !shown.card().reading());
    scene.wait(160ms);

    const std::string standing = *shown.view().standing().text;

    OUGHT(shown.card().sheet().head.loading && spinner(standing.substr(standing.rfind(' ') + 1)));

    UNTIL(desk.loop, !shown.card().sheet().head.loading);
    shown.settle();

    OUGHT(!shown.view().spinning());

    shown.folder().point("t.flac");
    shown.folder().toggle();
    UNTIL(desk.loop, shown.card().entries().size() == 3);

    const std::vector<std::string> reading = shown.view().acts();

    OUGHT(shown.card().reading() && shown.card().described().front().has_value());
    OUGHT(std::none_of(reading.begin(), reading.end(), [](const std::string& one) { return one.starts_with(said::sheet::acts::mediainfo()); }));

    UNTIL(desk.loop, !shown.card().reading());
    shown.settle();
    shown.folder().toggle();
    shown.folder().point("m.flac");
    shown.folder().toggle();
    shown.folder().point("n.flac");
    UNTIL(desk.loop, shown.card().entries().size() == 1 && !shown.card().reading());
    shown.settle();

    OUGHT(!shown.card().give(shown.row("file.name"), "o.flac").has_value());

    desk.slow->freeze();
    shown.card().save();
    shown.view().go_to("file.name");
    scene.wait(160ms);

    const tal::Spot named = scene.where("o.flac").value_or(tal::Spot{});

    OUGHT(shown.card().saving() && shown.view().spinning());
    OUGHT(spinner(scene.at(tal::Spot{named.x + 7, named.y}).cluster));

    desk.slow->thaw();
    UNTIL(desk.loop, !shown.card().saving());
    shown.settle();

    OUGHT(!shown.view().spinning());
}

// Ctrl+S while the queue works on the file shown: nothing is saved, the card says why and keeps its
// changes, and once the queue is done the same Ctrl+S saves them.
TRIAL("Properties: a save refused while the queue works on the file") {
    Desk desk;
    Scene scene{{.screen = {150, 50}}};

    furnish(desk);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.slow}};

    shown.change("file.name", "d.txt");
    desk.slow->freeze();

    const std::shared_ptr<twa::Operation> going = shown.screen->operations().add(twa::Operation::Kind::copy, tal::Port<tal::fs::Files>{desk.slow}, {entry_of(desk, "/home/b.txt")}, Path{"/home/A"});

    shown.save();

    OUGHT(!going->finished());
    OUGHT(!shown.card().saving());
    SAME(shown.card().trouble(), said::operations::occupied());
    SAME(shown.card().pending().size(), std::size_t{1});
    OUGHT(scene.where(said::operations::occupied()).has_value());

    going->cancel();
    desk.slow->thaw();
    UNTIL(desk.loop, going->finished());
    shown.settle();
    shown.save();
    UNTIL(desk.loop, !shown.card().saving());
    shown.settle();

    OUGHT(shown.card().pending().empty() && shown.card().trouble().empty());
    SAME(entry_of(desk, "/home/d.txt").size, std::uint64_t{3});
}

// A card closed while its save goes on takes nothing with it: what was asked is written.
TRIAL("Properties: a card closed while its save goes on") {
    Desk desk;
    Scene scene{{.screen = {150, 50}}};

    furnish(desk);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.slow}};

    shown.change("file.name", "d.txt");
    desk.slow->freeze();
    shown.save();

    OUGHT(shown.card().saving());

    (void)shown.screen->workspace().close(shown.card(), true);
    shown.settle();
    desk.slow->thaw();
    UNTIL(desk.loop, shown.screen->operations().all().front()->finished());
    shown.settle();

    SAME(entry_of(desk, "/home/d.txt").size, std::uint64_t{3});
}

// The button "Save" at the right of the bar while changes wait, none before, none while a row
// changes: thrown away, the changes take it with them; a click on it saves them as Ctrl+S does,
// none while they are saved, and it goes with them.
TRIAL("Properties: the button Save while changes wait") {
    Desk desk;
    Scene scene{{.screen = {150, 50}}};

    furnish(desk);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};
    const std::string button = " " + said::sheet::save() + " ";

    OUGHT(!shown.view().saving_shown() && !scene.where(button).has_value());
    OUGHT(!shown.card().give(shown.row("file.name"), "d.txt").has_value());
    shown.settle();

    OUGHT(shown.view().saving_shown() && scene.where(button).has_value() && shown.view().save_button().has_class("save") && *shown.view().save_button().primary);

    shown.open_field("file.name");

    OUGHT(shown.view().editor() != nullptr && !shown.view().saving_shown());

    scene.press(Key{Code::escape});
    scene.wait(0ms);

    OUGHT(shown.view().editor() == nullptr && shown.view().saving_shown());

    shown.card().discard();
    shown.settle();

    OUGHT(!shown.view().saving_shown() && !scene.where(button).has_value());
    OUGHT(!shown.card().give(shown.row("file.name"), "d.txt").has_value());
    shown.settle();
    scene.click(scene.where(button).value_or(tal::Spot{}));
    scene.wait(0ms);

    OUGHT(shown.card().saving() && !shown.view().saving_shown());

    shown.settle();

    OUGHT(shown.card().pending().empty() && !shown.view().saving_shown() && !scene.where(button).has_value());
    SAME(entry_of(desk, "/home/d.txt").size, std::uint64_t{3});
}

// Two files marked are compared: A and B side by side in columns headed by their names, the rules
// of coming in first with ▲ on the better side and the cursor on them, only the rows that differ in
// sight. ← and → choose the side; Enter shows the card of its file alone in the pane, Esc goes
// back; Ctrl+D shows both at once, all their rows in sight, and back; Del asks before the file of
// the side goes to the trash (Enter on Cancel keeps it), then one file is left marked and the card
// follows the cursor of the panel. A switch shows all rows. The better B has ▲ beside it; two
// copies are the same bytes; two sounds have no rules, and while a change of both at once waits
// they stay so; a folder with a file, or three files, are shown as many. The switch "editable" is
// off: every row is in sight.
TRIAL("Properties: two files compared side by side, their sides, cards, trash and both at once") {
    namespace compare = said::sheet::compare;
    Desk desk;
    Scene scene{{.screen = {160, 44}}};

    furnish(desk);
    desk.write_file("/home/a.mkv", std::string{twa::media::matroska});
    desk.write_file("/home/b.mp4", std::string{twa::media::mpeg4});
    desk.write_file("/home/c.mkv", std::string{twa::media::matroska});
    desk.write_file("/home/d.mkv", std::string{twa::media::matroska});
    desk.write_file("/home/n.flac", std::string{twa::sounds::stereo});
    desk.write_file("/home/t.flac", std::string{twa::sounds::tone});

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.card().set_sieving(twa::Sieving{});
    twa::Workspace& workspace = shown.screen->workspace();
    const auto toggled = [&shown](std::initializer_list<const char*> names) {
        shown.activate(1);

        for (const char* name : names) {
            shown.folder().point(name);
            shown.folder().toggle();
        }

        shown.settle();
    };
    const auto heading = [&shown](std::size_t column) { return (*shown.view().table().columns)[column].title; };

    toggled({"a.mkv", "b.mp4"});

    PropertiesCard& comparison = shown.card();

    OUGHT(comparison.comparing());
    SAME(comparison.sheet().head.title, compare::title());
    SAME(comparison.sheet().sections.front().id, std::string{"rules"});
    OUGHT(comparison.sieving().differing && shown.view().switches()[3]->has_class("on"));
    OUGHT(*shown.view().table().heading);
    SAME(*shown.view().table().current, std::size_t{1});
    SAME(shown.view().lines().front(), compare::rules() + " › " + compare::rules_group());
    SAME(heading(2), "▸ " + compare::side("A", "a.mkv"));
    SAME(heading(3), "  " + compare::side("B", "b.mp4"));

    const std::vector<std::string> lines = shown.view().lines();
    const twa::SievedSheet sifted = comparison.sifted();
    std::size_t marked = 0;

    for (const twa::SheetRow& row : comparison.sheet().sections.front().groups.front().rows) {
        if (row.better == 0) continue;

        const std::string line = row.label + " | " + row.value + (row.better > 0 ? " ▲" : "") + " | " + row.aside + (row.better < 0 ? " ▲" : "");

        OUGHT(std::ranges::find(lines, line) != lines.end());
        ++marked;
    }

    OUGHT(marked > 0);
    SAME(shown.view().count(), said::sheet::shown(std::to_string(sifted.shown), std::to_string(sifted.total)));
    OUGHT(comparison.lines().size() > 1 && comparison.lines()[1].find(" | ") != std::string::npos);

    shown.activate(2);
    scene.press(Key{Code::right});
    scene.wait(0ms);

    SAME(comparison.side(), std::size_t{1});
    SAME(heading(3), "▸ " + compare::side("B", "b.mp4"));
    SAME(*shown.view().bar().text, said::sheet::bars::compare());

    scene.press(Key{Code::enter});
    shown.settle();

    OUGHT(&shown.card() != &comparison && shown.card().entries().size() == 1 && shown.card().entries().front().where.name() == "b.mp4" && !shown.card().lasting());

    scene.press(Key{Code::escape});
    shown.settle();

    OUGHT(&shown.card() == &comparison && workspace.panes()[1]->card() == &comparison);

    scene.press(Key{U'd', Mods{.ctrl = true}});
    shown.settle();

    OUGHT(!comparison.comparing() && !comparison.sieving().differing && !*shown.view().table().heading);
    SAME(comparison.sheet().head.title, said::sheet::many(2, "2"));

    scene.press(Key{U'd', Mods{.ctrl = true}});
    shown.settle();

    OUGHT(comparison.comparing() && comparison.sieving().differing);

    scene.click(*shown.view().switches()[3]);
    shown.settle();

    OUGHT(!comparison.sieving().differing && !shown.view().switches()[3]->has_class("on"));

    scene.press(Key{Code::left});
    scene.press(Key{Code::remove});
    scene.wait(0ms);

    OUGHT(scene.where(said::forms::trash_title()).has_value());

    scene.press(Key{Code::enter});
    shown.settle();

    OUGHT(desk.memory->trashed().empty());

    scene.press(Key{Code::remove});
    scene.wait(0ms);
    scene.press(Key{Code::tab, Mods{.shift = true}});
    scene.press(Key{Code::enter});
    shown.settle();

    SAME(desk.memory->trashed(), std::vector<Path>{Path{"/home/a.mkv"}});
    SAME(shown.folder().marked().size(), std::size_t{1});
    OUGHT(shown.folder().current() && shown.card().entries().size() == 1 && shown.card().entries().front().where.same(shown.folder().current()->where));
    OUGHT(!shown.card().comparing());

    toggled({"c.mkv"});

    const std::vector<std::string> turned = shown.view().lines();
    std::size_t bettered = 0;

    for (const twa::SheetRow& row : shown.card().sheet().sections.front().groups.front().rows)
        if (row.better < 0) {
            OUGHT(std::ranges::find(turned, row.label + " | " + row.value + " | " + row.aside + " ▲") != turned.end());
            ++bettered;
        }

    OUGHT(bettered > 0);

    toggled({"b.mp4", "d.mkv"});

    OUGHT(shown.card().comparing());
    SAME(shown.card().entries().size(), std::size_t{2});
    UNTIL(desk.loop, shown.card().sheet().head.standing.starts_with(compare::same() + " · "));

    toggled({"c.mkv", "d.mkv", "n.flac", "t.flac"});

    OUGHT(shown.card().comparing());
    OUGHT(twa::row_in(shown.card().sheet(), "rules.resolution") == nullptr);
    OUGHT(shown.card().sheet().head.standing.find(compare::keeps_a()) == std::string::npos);

    shown.activate(2);
    scene.press(Key{U'd', Mods{.ctrl = true}});
    shown.settle();
    shown.change("tags.album", "Nokturny");
    scene.press(Key{U'd', Mods{.ctrl = true}});
    shown.settle();

    OUGHT(!shown.card().comparing() && shown.card().pending().size() == 1);

    scene.press(Key{Code::escape});
    shown.settle();
    scene.press(Key{U'd', Mods{.ctrl = true}});
    shown.settle();

    OUGHT(shown.card().comparing() && shown.card().pending().empty());

    toggled({"t.flac", "A"});

    OUGHT(shown.card().entries().size() == 2 && !shown.card().comparing());

    toggled({"A", "b.txt", "c.txt"});

    OUGHT(shown.card().entries().size() == 3 && !shown.card().comparing());
}

// W7b: on ".." the card shows the folder itself, as the last read of the folder looked it up, and
// the next folder once the card goes there, also when it follows the folder card anew; the cursor
// on an entry again shows the entry, a volume of this computer nothing. The name of the folder
// changed there and saved, the folder card goes along into the folder renamed, with no step in its
// history (Alt+← goes where it was before); taken back from the journal, back again.
TRIAL("Properties: the folder itself on \"..\", renamed with the folder card in it") {
    Desk desk;
    Scene scene{{.screen = {150, 50}}};

    furnish(desk);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};
    FolderCard& folder = shown.folder();
    const auto shows = [&shown](const char* where) { return shown.card().entries().size() == 1 && shown.card().entries().front().where.same(Path{where}); };

    folder.set_cursor(0);
    shown.settle();

    OUGHT(shows("/home"));
    SAME(shown.row("file.kind").value, said::info::folder());

    folder.go(Path{"/home/A"});
    shown.settle();

    OUGHT(shows("/home/A") && !folder.current().has_value());

    folder.go(Path{"/home"});
    shown.settle();
    folder.point("b.txt");
    shown.settle();

    OUGHT(shows("/home/b.txt"));

    folder.go(Path{"/home/A"});
    shown.settle();

    OUGHT(shows("/home/A"));

    shown.card().unfollow();
    folder.go(Path{"/home"});
    shown.settle();

    OUGHT(shows("/home/A"));

    shown.card().follow(folder);
    shown.settle();

    OUGHT(shows("/home"));

    folder.go(Path{"/home/A"});
    shown.settle();

    OUGHT(shows("/home/A"));
    OUGHT(!shown.card().give(shown.row("file.name"), "Z").has_value());

    shown.card().save();
    shown.settle();

    SAME(folder.folder().text(), std::string{"/home/Z"});
    OUGHT(shows("/home/Z") && folder.reaching().stage != twa::Reaching::Stage::offline && folder.trouble().empty());

    shown.screen->commands().find("undo")->run();
    shown.settle();

    SAME(folder.folder().text(), std::string{"/home/A"});
    OUGHT(shows("/home/A"));

    shown.screen->commands().find("redo")->run();
    shown.settle();

    SAME(folder.folder().text(), std::string{"/home/Z"});

    folder.back();
    shown.settle();

    SAME(folder.folder().text(), std::string{"/home"});

    folder.go(Path{});
    shown.settle();

    // On this computer the card shows the folder of the row under the cursor, the frequent ones
    // among them; nothing on a heading or a drive.
    const std::optional<tal::fs::Entry> under = folder.current();

    OUGHT(folder.computer());
    OUGHT(under ? shown.card().entries().size() == 1 && shown.card().entries().front().where.same(under->where) : shown.card().entries().empty());
}

// W7b: while the folder gone into is looked up, the card on ".." shows nothing rather than the
// folder left; then the folder gone into.
TRIAL("Properties: nothing on \"..\" while the folder is looked up") {
    Desk desk;
    Scene scene{{.screen = {150, 50}}};

    furnish(desk);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.slow}};
    FolderCard& folder = shown.folder();

    folder.set_cursor(0);
    shown.settle();

    OUGHT(shown.card().entries().size() == 1 && shown.card().entries().front().where.same(Path{"/home"}));

    desk.slow->late = 300ms;
    folder.go(Path{"/home/A"});
    UNTIL(desk.loop, folder.folder().same(Path{"/home/A"}));

    OUGHT(shown.card().entries().empty());

    UNTIL(desk.loop, shown.card().entries().size() == 1 && shown.card().entries().front().where.same(Path{"/home/A"}));
}
