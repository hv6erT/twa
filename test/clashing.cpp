#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/fs.hpp"
#include "talcite/meta.hpp"
#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "talcite/select.hpp"
#include "talcite/tick.hpp"
#include "twa/clashdialog.hpp"
#include "twa/skins.hpp"
#include "proving.hpp"
#include "stage.hpp"

// The window of a name clash on its own, without a job behind it: which choice it recommends and
// where Enter stands, what it says about the choice under the cursor, the second step with the
// names and their check, Back and Esc, and the answer it gives.

using twa::ui::ClashDialog;

namespace {

namespace meta = talcite::meta;

// An 80×24 root with a modal layer, in the skin underneath every skin of the program, which has
// the window's glyphs.
struct Stage : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();

    // Rendered once, so that the window opens on a laid-out screen.
    Stage() {
        skin(twa::skins::read("mono").get());
        unicode(true);

        children().add(modals);
        (void)render({{0, 0}, {80, 24}});
    }

    // Renders the whole screen.
    [[nodiscard]] talcite::Snapshot seen() { return render({{0, 0}, {80, 24}}); }
};

// A picture stream of the codec and size.
meta::Stream picture(std::string codec, std::uint32_t wide, std::uint32_t high) {
    meta::Stream made;

    made.kind = meta::Stream::Kind::video;
    made.codec = std::move(codec);
    made.width = wide;
    made.height = high;

    return made;
}

// A sound stream of the codec and channels, in English.
meta::Stream voice(std::string codec, std::uint16_t channels) {
    meta::Stream made;

    made.kind = meta::Stream::Kind::audio;
    made.codec = std::move(codec);
    made.channels = channels;
    made.language = "eng";

    return made;
}

// A film of the name and size that lasts `minutes`, with the streams.
twa::shelf::Look film(std::string name, std::uintmax_t size, int minutes, std::vector<meta::Stream> streams) {
    twa::shelf::Look made;

    made.name = talcite::fs::from_string(name);
    made.size = size;
    made.changed = std::chrono::sys_seconds{std::chrono::seconds{1'700'000'000}};
    made.told.emplace();
    made.told->properties.duration = std::chrono::minutes{minutes};
    made.told->streams = std::move(streams);

    return made;
}

// Heat in 2160p with a lossless sound in 7.1.
twa::shelf::Look better() { return film("Heat (1995).mkv", 24'000'000'000, 170, {picture("hevc", 3840, 2160), voice("truehd", 8)}); }

// Heat in 1080p with an AC-3 sound in 5.1.
twa::shelf::Look worse() { return film("Heat (1995).mkv", 8'000'000'000, 170, {picture("h264", 1920, 1080), voice("ac3", 6)}); }

// The setting of a copy of one file into "Filmy", proposing "Heat (1995) (2).mkv".
ClashDialog::Setting copying(ClashDialog::Place place = ClashDialog::Place::copy) {
    ClashDialog::Setting made;

    made.place = place;
    made.title = "Copy";
    made.source = "Pobrane";
    made.target = "Filmy";
    made.proposed = "Heat (1995) (2).mkv";

    return made;
}

// The names taken in the target folder.
std::vector<std::string> taken() { return {"Heat (1995).mkv", "Heat (1995).nfo"}; }

// The first button whose text contains `text`, or null.
talcite::ui::Button* button(talcite::ui::Node& under, const std::string& text) {
    if (auto* mine = dynamic_cast<talcite::ui::Button*>(&under); mine != nullptr && mine->text().find(text) != std::string::npos) return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Button* found = button(*under.children()[at], text); found != nullptr) return found;

    return nullptr;
}

// The fields under the node, in the order of the tree.
void fields(talcite::ui::Node& under, std::vector<talcite::ui::Field*>& into) {
    if (auto* mine = dynamic_cast<talcite::ui::Field*>(&under)) into.push_back(mine);

    for (std::size_t at = 0; at < under.children().many(); ++at) fields(*under.children()[at], into);
}

// The fields of the window, the new name first.
std::vector<talcite::ui::Field*> named(talcite::ui::Node& under) {
    std::vector<talcite::ui::Field*> made;

    fields(under, made);

    return made;
}

// The name of the button that has the focus, or empty.
std::string standing(talcite::ui::Root& top) {
    const auto* now = dynamic_cast<const talcite::ui::Button*>(top.focused_node());

    return now != nullptr ? now->text() : std::string{};
}

}

// Outside a library a better new file is recommended (▲ on Replace), but Replace is final, so Enter
// stands on Skip, and the window says why. The comparison lights the better side and the verdict
// names its grounds.
// Keep the better, as copying, the clashes of an album and the window weigh it alike: equal files and
// a better one already there are skipped, a new one better in everything replaces, and anything
// less clear is asked.
TRIAL("Clash rule: keep the better skips the equal and the worse, replaces only a clear winner") {
    using Way = ClashDialog::Answer::Way;
    using twa::shelf::Weighing;

    const auto kept = [](Weighing::Way way, twa::shelf::Side side, bool losing) {
        Weighing made;

        made.way = way;
        made.side = side;

        if (losing) made.against.push_back(twa::shelf::Ground::resolution);

        return ClashDialog::kept_better(made);
    };

    ought(kept(Weighing::Way::equal, twa::shelf::Side::neither, false) == std::optional{Way::skip});
    ought(kept(Weighing::Way::better, twa::shelf::Side::present, false) == std::optional{Way::skip});
    ought(kept(Weighing::Way::better, twa::shelf::Side::incoming, false) == std::optional{Way::replace});
    ought(!kept(Weighing::Way::better, twa::shelf::Side::incoming, true).has_value());
    ought(!kept(Weighing::Way::identical, twa::shelf::Side::neither, false).has_value());
    ought(!kept(Weighing::Way::apart, twa::shelf::Side::neither, false).has_value());
    ought(!kept(Weighing::Way::facts, twa::shelf::Side::neither, false).has_value());
}

TRIAL("Clash window: a better file is recommended, but Enter stands on Skip outside a library") {
    Stage stage;

    const auto window = std::make_shared<ClashDialog>(copying(), better(), worse(), std::nullopt, taken());

    stage.modals->open(window);

    const talcite::Snapshot seen = stage.seen();

    ought(anywhere(seen, "The folder “Filmy” already has a file named “Heat (1995).mkv”."));
    ought(anywhere(seen, "NEW from Pobrane"));
    ought(anywhere(seen, "THERE in Filmy"));
    ought(row(seen, "Picture").find("3840×2160 HEVC ▲") != std::string::npos);
    ought(anywhere(seen, "The new file is better: 2160p instead of 1080p"));
    ought(anywhere(seen, "[ ▲ Replace ]"));
    ought(button(*window, "Abort") != nullptr);
    same(standing(stage), std::string{"Skip"});
    ought(anywhere(seen, "Enter stands on Skip: Replace cannot be undone."));
    ought(anywhere(seen, "Esc aborts"));

    // One file alone: no row for the rest.
    ought(!anywhere(seen, "Next clashes"));
}

// In a library Replace sends the old file to the library's trash, so Enter may stand on it; there
// is no Abort, and Esc leaves the clash undecided.
TRIAL("Clash window: in a library Enter stands on the recommendation, and Esc leaves it undecided") {
    Stage stage;

    const auto window = std::make_shared<ClashDialog>(copying(ClashDialog::Place::library), better(), worse(), std::nullopt, taken());

    stage.modals->open(window);

    const talcite::Snapshot seen = stage.seen();

    same(standing(stage), std::string{"▲ Replace"});
    ought(anywhere(seen, "the file there goes to the library's trash"));
    ought(button(*window, "Abort") == nullptr);
    ought(anywhere(seen, "Esc leaves it undecided"));
}

// A worse new file: Skip is recommended and Enter stands on it. Other material (a cut of its own):
// Keep both… is, and Enter opens the names.
// A new file better in its picture but worse in its sound wins, yet loses on something: keep the
// better cannot say Replace, and the window recommends Keep both, so neither is lost.
TRIAL("Clash window: Keep both for a better file that loses on something") {
    Stage stage;

    const twa::shelf::Look mixed = film("Heat (1995).mkv", 20'000'000'000, 170, {picture("hevc", 3840, 2160), voice("ac3", 2)});
    const twa::shelf::Look present = film("Heat (1995).mkv", 9'000'000'000, 170, {picture("h264", 1920, 1080), voice("truehd", 8)});

    stage.modals->open(std::make_shared<ClashDialog>(copying(), mixed, present, std::nullopt, taken()));

    same(standing(stage), std::string{"▲ Keep both…"});
}

TRIAL("Clash window: Skip for a worse file, Keep both for other material") {
    {
        Stage stage;

        stage.modals->open(std::make_shared<ClashDialog>(copying(), worse(), better(), std::nullopt, taken()));

        same(standing(stage), std::string{"▲ Skip"});
        ought(anywhere(stage.seen(), "The file there is better"));
    }

    Stage stage;

    twa::shelf::Look cut = better();

    cut.told->properties.duration = std::chrono::minutes{190};

    const auto window = std::make_shared<ClashDialog>(copying(), cut, worse(), std::nullopt, taken());

    stage.modals->open(window);

    same(standing(stage), std::string{"▲ Keep both…"});
    ought(anywhere(stage.seen(), "Other material: the running times differ by 20 min."));
    ought(anywhere(stage.seen(), "Keep both: the new file comes in as “Heat (1995) (2).mkv”"));

    pressed(stage, talcite::ui::Code::enter);

    const std::vector<talcite::ui::Field*> both = named(*window);

    same(both.size(), std::size_t{2});
    same(both[0]->text(), std::string{"Heat (1995) (2).mkv"});
    same(both[1]->text(), std::string{"Heat (1995).mkv"});
    ought(stage.focused_node() == both[0]);
    ought(anywhere(stage.seen(), "Both names are free."));
}

// The names are checked as they are typed: a name taken in the folder or one Windows cannot keep
// dims Keep both, an extension that changes only warns. Enter in a name is Keep both, and the
// answer carries both names.
TRIAL("Clash window: the names are checked as they are typed, and Enter keeps both") {
    Stage stage;

    const auto window = std::make_shared<ClashDialog>(copying(), better(), worse(), std::nullopt, taken());

    stage.modals->open(window);

    pressed(stage, U'K');

    talcite::ui::Button* keep = button(*window, "Keep both");

    ought(keep != nullptr && keep->enabled());

    // The cursor stands before the extension, as in Explorer: a typed character goes there.
    pressed(stage, U'?');

    const std::vector<talcite::ui::Field*> both = named(*window);

    same(both[0]->text(), std::string{"Heat (1995) (2)?.mkv"});
    ought(anywhere(stage.seen(), "New: a name Windows cannot keep."));
    ought(!keep->enabled());

    // Enter on a blocked name does nothing.
    pressed(stage, talcite::ui::Code::enter);

    ought(!window->answer().has_value());

    pressed(stage, talcite::ui::Code::backspace);

    ought(keep->enabled());

    // The old name changed to the new one's: taken by the new file.
    pressed(stage, talcite::ui::Code::down);

    ought(stage.focused_node() == both[1]);

    for (int at = 0; at < 4; ++at) pressed(stage, talcite::ui::Code::backspace);

    typed(stage, ".txt");

    same(both[1]->text(), std::string{"Heat (1995).txt"});
    ought(anywhere(stage.seen(), "Old: the extension changes from .mkv to .txt."));
    ought(keep->enabled());

    pressed(stage, talcite::ui::Code::enter);

    const std::optional<ClashDialog::Answer> answer = window->answer();

    ought(answer.has_value());
    ought(answer->way == ClashDialog::Answer::Way::both);
    same(answer->incoming, std::string{"Heat (1995) (2).mkv"});
    same(answer->present, std::string{"Heat (1995).txt"});
}

// Esc in a changed name brings back its proposal; Esc in an unchanged one, or Back, returns to the
// choices, and the names typed stay until the window closes. Esc among the choices closes the
// window without an answer.
TRIAL("Clash window: Esc and Back go back a step, and the typed names stay") {
    Stage stage;

    const auto window = std::make_shared<ClashDialog>(copying(), better(), worse(), std::nullopt, taken());

    stage.modals->open(window);

    pressed(stage, U'K');

    const std::vector<talcite::ui::Field*> both = named(*window);

    typed(stage, "x");

    same(both[0]->text(), std::string{"Heat (1995) (2)x.mkv"});

    pressed(stage, talcite::ui::Code::escape);

    same(both[0]->text(), std::string{"Heat (1995) (2).mkv"});

    typed(stage, "y");

    // Down to the old name, then to Keep both and Back; Back returns to the choices.
    pressed(stage, talcite::ui::Code::down);
    pressed(stage, talcite::ui::Code::down);
    pressed(stage, talcite::ui::Code::down);

    same(standing(stage), std::string{"Back"});

    pressed(stage, talcite::ui::Code::enter);

    ought(button(*window, "Replace") != nullptr);
    same(standing(stage), std::string{"Skip"});

    // The sentence of Keep both… tells the name as typed, and the names come back as they were.
    pressed(stage, talcite::ui::Code::up);

    ought(anywhere(stage.seen(), "the new file comes in as “Heat (1995) (2)y.mkv”"));

    pressed(stage, talcite::ui::Code::enter);

    same(named(*window)[0]->text(), std::string{"Heat (1995) (2)y.mkv"});

    pressed(stage, talcite::ui::Code::down);
    pressed(stage, talcite::ui::Code::escape);

    // The old name was unchanged, so Esc went back.
    ought(button(*window, "Replace") != nullptr);

    pressed(stage, talcite::ui::Code::escape);

    ought(stage.modals->current() == nullptr);
    ought(!window->answer().has_value());
}

// With more clashes to come the window asks what to do with them, starting from what the job holds,
// and the answer carries it.
TRIAL("Clash window: the row of the rest goes with the answer") {
    Stage stage;

    ClashDialog::Setting setting = copying();

    setting.more = true;

    const auto window = std::make_shared<ClashDialog>(setting, better(), worse(), std::nullopt, taken());

    stage.modals->open(window);

    ought(anywhere(stage.seen(), "Next clashes:"));
    ought(anywhere(stage.seen(), "[x] skip identical files"));

    // Enter stands on Skip, not on the first stop of the window, which is the row of the rest.
    same(standing(stage), std::string{"Skip"});

    pressed(stage, U'i');

    pressed(stage, U'R');

    const std::optional<ClashDialog::Answer> answer = window->answer();

    ought(answer.has_value());
    ought(answer->way == ClashDialog::Answer::Way::replace);
    ought(answer->rest == ClashDialog::Answer::Rest::ask);
    ought(!answer->identical);
}

// A file against a folder: neither can replace the other, so Replace is not offered.
TRIAL("Clash window: a file and a folder offer no Replace") {
    Stage stage;

    ClashDialog::Setting setting = copying();

    setting.kinds = true;

    twa::shelf::Look folder;

    folder.name = talcite::fs::from_string("Heat (1995).mkv");
    folder.folder = true;

    const auto window = std::make_shared<ClashDialog>(setting, better(), folder, std::nullopt, taken());

    stage.modals->open(window);

    const talcite::Snapshot seen = stage.seen();

    ought(anywhere(seen, "The folder “Filmy” already has a folder named “Heat (1995).mkv”."));
    ought(anywhere(seen, "A file and a folder: neither can replace the other."));
    ought(row(seen, "Kind").find("folder") != std::string::npos);
    ought(button(*window, "Replace") == nullptr);
    ought(button(*window, "Keep both…") != nullptr);
}

// The row of the rest shows the choice an earlier clash made, so it stands until it is changed; a
// window without the row answers with that choice too.
TRIAL("Clash window: the row of the rest starts from the job's choice") {
    {
        Stage stage;

        ClashDialog::Setting setting = copying();

        setting.more = true;
        setting.rest = ClashDialog::Answer::Rest::better;
        setting.identical = false;

        const auto window = std::make_shared<ClashDialog>(setting, better(), worse(), std::nullopt, taken());

        stage.modals->open(window);

        ought(anywhere(stage.seen(), "keep the better"));
        ought(anywhere(stage.seen(), "[ ] skip identical files"));

        pressed(stage, U'S');

        ought(window->answer().has_value());
        ought(window->answer()->rest == ClashDialog::Answer::Rest::better);
        ought(!window->answer()->identical);
    }

    Stage stage;

    ClashDialog::Setting setting = copying();

    setting.rest = ClashDialog::Answer::Rest::same;

    const auto window = std::make_shared<ClashDialog>(setting, better(), worse(), std::nullopt, taken());

    stage.modals->open(window);

    pressed(stage, U'S');

    ought(window->answer().has_value());
    ought(window->answer()->rest == ClashDialog::Answer::Rest::same);
}

// Channels as people name them, and a count that names no layout as a count.
TRIAL("Clash window: channels by their layout or their count") {
    Stage stage;

    twa::shelf::Look quad = worse();

    quad.told->streams[1].channels = 4;

    stage.modals->open(std::make_shared<ClashDialog>(copying(), better(), quad, std::nullopt, taken()));

    const std::string sound = row(stage.seen(), "Sound");

    ought(sound.find("TrueHD 7.1 eng") != std::string::npos);
    ought(sound.find("AC-3 4 ch eng") != std::string::npos);
}

// In a library the check says how the servers show two versions: Kodi joins them only by hand, and
// in Plex a name with "{edition-…}" is an edition in a folder of its own; What is it… answers as
// itself.
TRIAL("Clash window: in a library the servers' word on the names, and What is it…") {
    {
        Stage stage;

        ClashDialog::Setting setting = copying(ClashDialog::Place::library);

        setting.naming.library = true;
        setting.naming.film = true;
        setting.naming.layout = twa::shelf::Layout::kodi;
        setting.naming.folder = "Heat (1995)";
        setting.proposed = "Heat (1995) - 2160p.mkv";

        const auto window = std::make_shared<ClashDialog>(setting, better(), worse(), std::nullopt, taken());

        stage.modals->open(window);

        ought(anywhere(stage.seen(), "already holds another version of this film"));
        ought(anywhere(stage.seen(), "THERE in the library"));

        pressed(stage, U'K');

        ought(anywhere(stage.seen(), "Kodi shows two films here"));
    }

    {
        Stage stage;

        ClashDialog::Setting setting = copying(ClashDialog::Place::library);

        setting.naming.library = true;
        setting.naming.film = true;
        setting.naming.layout = twa::shelf::Layout::plex;
        setting.naming.folder = "Heat (1995)";
        setting.proposed = "Heat (1995) {edition-Director's Cut}.mkv";

        twa::shelf::Look cut = better();

        cut.told->properties.duration = std::chrono::minutes{190};

        const auto window = std::make_shared<ClashDialog>(setting, cut, worse(), std::nullopt, taken());

        stage.modals->open(window);

        ought(anywhere(stage.seen(), "comes in as an edition, in a folder of its own"));

        pressed(stage, talcite::ui::Code::enter);

        ought(anywhere(stage.seen(), "Plex shows it as an edition of the film"));
    }

    Stage stage;

    const auto window = std::make_shared<ClashDialog>(copying(ClashDialog::Place::library), better(), worse(), std::nullopt, taken());

    stage.modals->open(window);

    pressed(stage, U'W');

    ought(window->answer().has_value());
    ought(window->answer()->way == ClashDialog::Answer::Way::identity);
}
