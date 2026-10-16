#include "twa/preferences.hpp"

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/listitem.hpp"
#include "talcite/loop.hpp"
#include "talcite/root.hpp"
#include "talcite/modals.hpp"
#include "talcite/select.hpp"
#include "talcite/span.hpp"
#include "talcite/view.hpp"
#include "twa/event.hpp"
#include "twa/lang.hpp"
#include "twa/setting.hpp"
#include "twa/skins.hpp"
#include "twa/settings.hpp"
#include "twa/shortcuts.hpp"

#include "dialogs.hpp"
#include "picker.hpp"
#include "sights.hpp"
#include "strokes.hpp"
#include "text.hpp"

#include "proving.hpp"
#include "stage.hpp"

using talcite::View;
using twa::ui::Preferences;

namespace {

// The window lives in curtains above the root, as in the program; otherwise it has no focus and no
// keys. The root wears the built-in skin of twa, whose glyphs the window draws, on a terminal with
// Unicode. It is offered a local base, so the Metadata page shows its part in every trial. The root
// does what the screen does: after a close with OK it applies the changes to its `Settings&`, and
// when the libraries page asked for the `Library settings` window (`shelved`), it remembers the
// root.
struct Stage : talcite::ui::Root {
    twa::Settings& settings;
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    std::shared_ptr<Preferences> window;
    std::vector<std::filesystem::path> asked;
    twa::ui::Hooks hooks;

    // Opens the Options window on the given settings and renders it once at 80×24.
    explicit Stage(twa::Settings& given)
        : settings(given),
          window(std::make_shared<Preferences>(
              given, twa::ui::Offers{.skins = twa::skins::all().get(),
                                     .languages = twa::Lang::named().get(),
                                     .stocked = {twa::ui::Stocked{"imdb", "IMDb", {std::chrono::sys_days{std::chrono::year{2026} / 1 / 2}, 123, "PL"}}},
                                     .restocks = std::make_shared<twa::ui::Restocks>()})) {
        skin(twa::skins::plain());
        unicode(true);
        children().add(modals);
        (void)render({{0, 0}, {80, 24}});
        modals->open(window);
        (void)render({{0, 0}, {80, 24}});

        hooks.push_back(window->on<talcite::ui::CloseEvent>([this](talcite::ui::CloseEvent&) {
            if (!window->changed()) return false;

            window->apply(settings);

            if (window->shelved().has_value()) asked.push_back(*window->shelved());

            return false;
        }));
    }
};

// A button by its text, anywhere in the tree. The libraries page has two of them per row, and they
// cannot be pointed at other than the way a person sees them.
talcite::ui::Button* button(talcite::ui::Node& under, const std::string& text) {
    if (auto* mine = dynamic_cast<talcite::ui::Button*>(&under); mine != nullptr && mine->text() == text)
        return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Button* found = button(*under.children()[at], text); found != nullptr) return found;

    return nullptr;
}

// How many list choices stand under the node: a text field and a choice look alike on screen and
// differ only in their class.
std::size_t choices(talcite::ui::Node& under) {
    std::size_t made = dynamic_cast<talcite::ui::Select*>(&under) != nullptr ? 1 : 0;

    for (std::size_t at = 0; at < under.children().many(); ++at) made += choices(*under.children()[at]);

    return made;
}

// The first list choice under the node, or null.
talcite::ui::Select* first_select(talcite::ui::Node& under) {
    if (auto* one = dynamic_cast<talcite::ui::Select*>(&under)) return one;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Select* found = first_select(*under.children()[at]); found != nullptr) return found;

    return nullptr;
}

// A press the way a person makes it: focus on the button and Enter through the root. `Root` then
// keeps removed nodes alive until the end of the event, and Forget rebuilds the page in its own
// handler, together with the row it stands in. Calling `pick()` directly would bypass the root, and
// the event would travel up through a row already released.
void pressed(Stage& stage, talcite::ui::Button& one) {
    one.focus();

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    (void)stage.dispatch(enter);
}

// A key pressed through the root, as from the keyboard.
void pressed(Stage& stage, talcite::ui::Code code) {
    talcite::ui::KeyEvent one{talcite::ui::Key{code}};

    (void)stage.dispatch(one);
}

// The label of the first setting row whose control got less than its column, or empty. Every row
// lays its parts in the grid of the settings (the margin, the label, the gap, the control), so a
// page whose rows come short of it shows the controls out of their column.
std::string squeezed(const talcite::ui::Node& under) {
    if (dynamic_cast<const twa::ui::Knob*>(&under) != nullptr && under.children().many() == 1) {
        const talcite::ui::Node& row = *under.children()[0];

        if (row.area().size.wide > 0 && row.area().size.high > 0 && row.children().many() == 4 &&
            row.children()[3]->area().size.wide < twa::ui::controls_wide) {
            const talcite::ui::Node& titled = *row.children()[1];
            const auto* label = titled.children().empty() ? nullptr : dynamic_cast<const talcite::ui::Span*>(titled.children()[0].get());

            return label != nullptr ? label->text() : std::string{"?"};
        }
    }

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (std::string found = squeezed(*under.children()[at]); !found.empty()) return found;

    return {};
}

// The first row of the screen that holds the text, or -1.
int line_of(const View& shown, const std::string& text) {
    for (int y = 0; y < shown.size().high; ++y)
        if (read(shown, y).find(text) != std::string::npos) return y;

    return -1;
}

// The first node of the given class under `under` that the test accepts, depth first, or null.
template <typename T>
T* found(talcite::ui::Node& under, const std::function<bool(const T&)>& accepted) {
    if (auto* one = dynamic_cast<T*>(&under); one != nullptr && accepted(*one)) return one;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (T* deeper = found<T>(*under.children()[at], accepted); deeper != nullptr) return deeper;

    return nullptr;
}

// Whether a heading with the text stands under the node.
bool headed(talcite::ui::Node& under, const std::string& text) {
    return found<twa::ui::Heading>(under, [&text](const twa::ui::Heading& one) { return one.text() == text; }) != nullptr;
}

// Puts the exclamation mark on every setting under the node, or takes it away, so that every row
// shows a mark: the widest the rows ever get.
void flagged(talcite::ui::Node& under, bool on) {
    if (auto* one = dynamic_cast<twa::ui::Setting<std::string>*>(&under)) one->flagged(on);
    if (auto* one = dynamic_cast<twa::ui::Setting<bool>*>(&under)) one->flagged(on);
    if (auto* one = dynamic_cast<twa::ui::Setting<int>*>(&under)) one->flagged(on);
    if (auto* one = dynamic_cast<twa::ui::Setting<std::vector<std::string>>*>(&under)) one->flagged(on);

    for (std::size_t at = 0; at < under.children().many(); ++at) flagged(*under.children()[at], on);
}

// The text setting at the given path, anywhere under the node, or null.
twa::ui::Setting<std::string>* setting(talcite::ui::Node& under, const std::vector<std::string>& road) {
    if (auto* mine = dynamic_cast<twa::ui::Setting<std::string>*>(&under); mine != nullptr && mine->road() == road)
        return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (twa::ui::Setting<std::string>* found = setting(*under.children()[at], road); found != nullptr) return found;

    return nullptr;
}

// The ellipses on the screen, cell by cell.
int ellipses(const View& shown) {
    int made = 0;

    for (int y = 0; y < shown.size().high; ++y)
        for (int x = 0; x < shown.size().wide; ++x)
            if (shown.at({x, y}).letter == U'…') ++made;

    return made;
}

// The fields without the focus whose text is wider than the field, the rows of lists whose first
// name does not fit beside the count of the rest, and Find with its word ("Find…") while it is
// empty: each of them shows an ellipsis on purpose, and that is no label cut short.
int resting(const talcite::ui::Node& under) {
    int made = 0;

    if (const auto* one = dynamic_cast<const talcite::ui::Field*>(&under);
        one != nullptr && !one->focused() && talcite::measured(one->text()).wide > one->area().size.wide)
        ++made;

    if (const auto* one = dynamic_cast<const twa::ui::Prompted*>(&under);
        one != nullptr && one->prompting() && one->word().find("\u2026") != std::string::npos)
        ++made;

    if (const auto* one = dynamic_cast<const twa::ui::Chooser*>(&under);
        one != nullptr && one->shown(one->area().size.wide - 2).find("\u2026") != std::string::npos)
        ++made;

    for (std::size_t at = 0; at < under.children().many(); ++at) made += resting(*under.children()[at]);

    return made;
}

// The row of the screen that holds the TMDB key, or an empty text.
std::string keyline(const View& shown) {
    for (int y = 0; y < shown.size().high; ++y)
        if (const std::string row = read(shown, y); row.find("TMDB") != std::string::npos) return row;

    return {};
}

// The field of an action on the keys page.
twa::ui::Setting<std::string>* keyed(Stage& stage, const char* name) {
    return setting(*stage.window, {"shortcuts", "panels", name});
}

// A single-line text that does not fit is cut without an ellipsis and without a trace; this is how
// the default of a setting shown in its row can vanish. We look for nodes that want more room than
// they got.
std::string clipped(const talcite::ui::Node& under) {
    if (const auto* one = dynamic_cast<const talcite::ui::Span*>(&under); one != nullptr && !one->wrapped()) {
        const talcite::ui::Size has = one->area().size;

        if (has.wide > 0 && has.high > 0 && talcite::measured(one->text()).wide > has.wide) return one->text();
    }

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (std::string found = clipped(*under.children()[at]); !found.empty()) return found;

    return {};
}

}

TRIAL("Options: sections in file order, opening on appearance") {
    twa::Settings settings;

    Stage stage{settings};

    const std::vector<std::string> sections = stage.window->sections();

    same(sections.size(), std::size_t{10});
    same(sections.front(), std::string{"appearance"});
    same(sections[2], std::string{"editor"});
    same(sections[3], std::string{"shortcuts.panels"});
    same(sections[4], std::string{"shortcuts.editor"});
    same(sections[5], std::string{"shortcuts.viewer"});
    same(sections[6], std::string{"libraries"});
    same(sections[8], std::string{"share"});
    same(sections.back(), std::string{"keys"});
    same(stage.window->shown(), std::string{"appearance"});

    const View shown = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Options"));
    ought(anywhere(shown, "Skin"));
    ought(anywhere(shown, "Keys"));
    ought(anywhere(shown, "Sharing"));
    ought(!anywhere(shown, "Log"));
    ought(anywhere(shown, "Ctrl+D"));
}

// The libraries page holds the list of libraries and, under it, how the panel works in one, in
// blocks with headings; there is no page of its own for that. The three pages of keys stand under
// one heading on the list, and the arrows on the list step over the heading.
TRIAL("Options: libraries and the panel in a library on one page, the keys pages under a heading") {
    twa::Settings settings;

    Stage stage{settings};

    stage.window->show("libraries");

    View shown = stage.render({{0, 0}, {80, 40}});

    ought(anywhere(shown, "Add..."));
    ought(anywhere(shown, "What the panel shows"));
    ought(anywhere(shown, "Recognized only"));
    ought(anywhere(shown, "Copying in and tidying up"));
    ought(anywhere(shown, "Erasing and free room"));
    ought(anywhere(shown, "Keep free on the disk"));
    ought(anywhere(shown, "512  MB"));
    ought(!anywhere(shown, "Shelf"));

    // The focus on the list of pages, at the editor; down goes to the keys of the panels.
    stage.window->show("editor");

    std::vector<talcite::ui::ListItem*> items;

    const std::function<void(talcite::ui::Node&)> gather = [&gather, &items](talcite::ui::Node& under) {
        if (auto* one = dynamic_cast<talcite::ui::ListItem*>(&under)) items.push_back(one);

        for (std::size_t at = 0; at < under.children().many(); ++at) gather(*under.children()[at]);
    };

    gather(*stage.window);

    talcite::ui::ListItem* editor = nullptr;

    for (talcite::ui::ListItem* one : items)
        if (one->text() == "Editor") editor = one;

    ought(editor != nullptr);

    if (editor == nullptr) return;

    editor->focus();

    talcite::ui::KeyEvent down{talcite::ui::Key{talcite::ui::Code::down}};

    (void)stage.dispatch(down);

    same(stage.window->shown(), std::string{"shortcuts.panels"});

    talcite::ui::KeyEvent up{talcite::ui::Key{talcite::ui::Code::up}};

    (void)stage.dispatch(up);

    same(stage.window->shown(), std::string{"editor"});

    // Find names the page of a hit by its title.
    stage.window->find("mark block");

    (void)stage.render({{0, 0}, {80, 40}});

    ought(headed(*stage.window, "Editor"));
}

// On a page the up and down arrows move between the rows, as in the dialogs of Midnight Commander,
// also from a choice: the choice keeps its value. The side arrows change the value.
TRIAL("Options: up and down move between the rows, the side arrows change a choice") {
    twa::Settings settings;

    Stage stage{settings};

    stage.window->show("panel");

    (void)stage.render({{0, 0}, {80, 24}});

    talcite::ui::Select* sort = first_select(*stage.window);

    ought(sort != nullptr);

    if (sort == nullptr) return;

    const std::optional<std::size_t> was = sort->which();

    sort->focus();

    pressed(stage, talcite::ui::Code::down);

    ought(!sort->focused());
    same(sort->which(), was);

    pressed(stage, talcite::ui::Code::up);

    ought(sort->focused());
    same(sort->which(), was);

    pressed(stage, talcite::ui::Code::right);

    ought(sort->which() != was);
}

// An arrow in the Find field switches the page, and `show()` does the same from the program; an
// unknown section changes nothing. The page title changes with it.
TRIAL("Options: arrows and show switch the page") {
    twa::Settings settings;

    Stage stage{settings};

    pressed(stage, talcite::ui::Code::down);

    same(stage.window->shown(), std::string{"panel"});
    ought(anywhere(stage.render({{0, 0}, {80, 24}}), "Show hidden files"));

    pressed(stage, talcite::ui::Code::up);

    same(stage.window->shown(), std::string{"appearance"});

    pressed(stage, talcite::ui::Code::up);

    same(stage.window->shown(), std::string{"keys"});

    stage.window->show("metadata");

    same(stage.window->shown(), std::string{"metadata"});
    ought(anywhere(stage.render({{0, 0}, {80, 24}}), "Results shown"));

    // There is no page without a function, such as the log (`log`), so `show` treats it like any
    // unknown section. Sharing already has a page.
    stage.window->show("share");

    same(stage.window->shown(), std::string{"share"});

    stage.window->show("log");

    same(stage.window->shown(), std::string{"share"});

    stage.window->show("nonsense");

    same(stage.window->shown(), std::string{"share"});
}

// Word lists on the pages: the columns of the panel and the shelf stand under their names, with the
// value from the store; OK writes a vector. The columns have a vocabulary from the panel, so a
// foreign word does not reach the file. A list without a vocabulary shows its words the same way.
TRIAL("Options: word lists stand on the pages, apply writes a vector, a vocabulary guards the columns") {
    twa::Settings settings;

    Stage stage{settings};

    stage.window->show("panel");

    ought(anywhere(stage.render({{0, 0}, {80, 24}}), "Name, Size +1"));

    stage.window->show("libraries");

    // The list shows its first names and the count of the rest.
    ought(anywhere(stage.render({{0, 0}, {80, 24}}), "State in"));

    // Dropping into a library stands on the same page, as a choice.
    ought(anywhere(stage.render({{0, 0}, {80, 24}}), "Copying into a library"));
    ought(anywhere(stage.render({{0, 0}, {80, 24}}), "Through the plan"));

    settings.set("panel", "columns", std::vector<std::string>{"name", "sise", "year"});

    stage.window->revert();
    settings.reset();
    stage.window->apply(settings);

    same(settings.get<std::vector<std::string>>("panel", "columns"),
         (std::vector<std::string>{"name", "year"}));

    stage.window->show("share");

    ought(anywhere(stage.render({{0, 0}, {80, 24}}), "*.exe, *.com"));

}

// A number from the page table gets its range from the same table: a result count out of range,
// read from the store, comes back clamped to 50 on confirmation, as when typed into the field.
TRIAL("Options: numbers from the page table have their range") {
    twa::Settings settings;

    Stage stage{settings};

    settings.set("metadata", "results", 999);

    stage.window->revert();
    settings.reset();
    stage.window->apply(settings);

    same(settings.get<int>("metadata", "results"), 50);

}

// Posters and covers are fetched as the options say (metadata.pictures), on by default; the plan
// window has no tick of its own for them. The flag stands on the metadata page, and a value taken
// off in the store comes back off on confirmation.
TRIAL("Options: posters and covers are a flag on the metadata page, on by default") {
    twa::Settings settings;

    Stage stage{settings};

    ought(settings.get<bool>("metadata", "pictures"));

    stage.window->show("metadata");

    ought(anywhere(stage.render({{0, 0}, {80, 24}}), "Posters and covers"));

    settings.set("metadata", "pictures", false);

    stage.window->revert();
    settings.reset();

    ought(settings.get<bool>("metadata", "pictures"));

    stage.window->apply(settings);

    same(settings.get<bool>("metadata", "pictures"), false);
}

// Typed text turns the right side into a list of matches from all sections, by label and by key,
// ignoring case, under a heading for each page they stand on. Esc clears the filter, a second Esc
// closes.
TRIAL("Options: Find shows matches from all sections, Esc clears, then closes") {
    twa::Settings settings;

    Stage stage{settings};

    typed(stage, "lang");

    same(stage.window->found(), std::string{"lang"});

    View shown = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Matches"));
    ought(headed(*stage.window, "Appearance"));
    ought(headed(*stage.window, "Metadata"));
    ought(!headed(*stage.window, "Panel"));
    ought(!anywhere(shown, "Skin"));

    // By key, not only by label: `metadata.results` matches "results", and so does the label.
    stage.window->find("METADATA.RES");

    shown = stage.render({{0, 0}, {80, 24}});

    ought(headed(*stage.window, "Metadata"));
    ought(!headed(*stage.window, "Appearance"));
    ought(anywhere(shown, "Results shown"));

    // The libraries page has no label, so it does not appear among the matches, not even by its
    // section key.
    stage.window->find("librar");

    ought(!anywhere(stage.render({{0, 0}, {80, 24}}), "Add..."));

    stage.window->find("METADATA.RES");

    shown = stage.render({{0, 0}, {80, 24}});

    pressed(stage, talcite::ui::Code::escape);

    same(stage.window->found(), std::string{});
    ought(stage.modals->current() != nullptr);
    ought(anywhere(stage.render({{0, 0}, {80, 24}}), "Skin"));

    pressed(stage, talcite::ui::Code::escape);

    ought(stage.modals->current() == nullptr);
}

// Keys have a page of their own, and a key stands on it as dots. Searching goes over the labels and
// keys of the settings, never over the values: typing a piece of a key into Find finds nothing.
TRIAL("Options: a key on the keys page stands as dots, Find does not give it away") {
    twa::Settings settings;

    settings.set("keys", "tmdb", "sekretny123");

    Stage stage{settings};

    stage.window->show("keys");

    View shown = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Keys"));
    ought(anywhere(shown, "TMDB"));
    ought(anywhere(shown, "•••••••••••"));
    ought(!anywhere(shown, "sekretny"));
    same(keyline(shown).find("saved") != std::string::npos, true);

    stage.window->find("sekretny");

    shown = stage.render({{0, 0}, {80, 24}});

    ought(!anywhere(shown, "TMDB"));
    ought(!anywhere(shown, "sekretny123"));

    stage.window->find("tmdb");

    shown = stage.render({{0, 0}, {80, 24}});

    ought(headed(*stage.window, "Keys"));
    ought(!anywhere(shown, "sekretny"));
}

// The window keeps its height while the pages are turned: the frame and the buttons stand in the
// same rows on a short page and on the long keys page.
TRIAL("Options: the window does not change its height between pages") {
    twa::Settings settings;

    Stage stage{settings};

    // The rows of the window's upper edge and of its buttons on the page shown now.
    const auto edges = [&stage] {
        const View shown = stage.render({{0, 0}, {80, 24}});

        int top = -1;
        int buttons = -1;

        for (int y = 0; y < shown.size().high; ++y) {
            const std::string row = read(shown, y);

            if (top < 0 && row.find("╔") != std::string::npos) top = y;
            if (row.find("[< OK >]") != std::string::npos) buttons = y;
        }

        return std::pair{top, buttons};
    };

    stage.window->show("editor");

    const auto shorter = edges();

    stage.window->show("shortcuts.panels");

    const auto longer = edges();

    ought(shorter.first >= 0 && shorter.second > shorter.first);
    same(shorter.first, longer.first);
    same(shorter.second, longer.second);
}

// Empty dots say nothing, so the row of a key says whether the settings hold one. It speaks of the
// stored key, not of the draft: typing into the field leaves the word as it was until OK.
TRIAL("Options: the row of a key says whether one is stored") {
    twa::Settings settings;

    Stage stage{settings};

    stage.window->show("keys");

    View shown = stage.render({{0, 0}, {80, 24}});

    ought(keyline(shown).find("none") != std::string::npos);
    ought(keyline(shown).find("saved") == std::string::npos);

    settings.set("keys", "tmdb", "abc");
    stage.window->revert();

    shown = stage.render({{0, 0}, {80, 24}});

    ought(keyline(shown).find("saved") != std::string::npos);
    ought(anywhere(shown, "•••"));
}

// Images: pixels by default, and that is a list choice with its own text, not a word from the file.
// The text fits in the choice field whole; a longer one ("…, if the terminal allows") was cut off.
TRIAL("Options: images default to pixels, with a text from the language") {
    twa::Settings settings;

    Stage stage{settings};

    ought(anywhere(stage.render({{0, 0}, {80, 24}}), "Pixels if possible"));
}

// Description languages are a list choice in the sources' notation ("pl-PL"), with System at the
// top, since the built-in description language is the system's; an old value from outside the list
// is added to it instead of vanishing.
TRIAL("Options: description languages are a choice, and an old value stays on the list") {
    twa::Settings settings;

    Stage stage{settings};

    stage.window->show("metadata");

    ought(anywhere(stage.render({{0, 0}, {80, 24}}), "System"));
    ought(anywhere(stage.render({{0, 0}, {80, 24}}), "en-US"));

    // The language and the fallback are choices, not fields.
    same(choices(*stage.window), std::size_t{2});

    settings.set("metadata", "language", "xx-XX");

    Stage older{settings};

    older.window->show("metadata");

    ought(anywhere(older.render({{0, 0}, {80, 24}}), "xx-XX"));

    settings.reset();
    older.window->apply(settings);

    same(settings.get<std::string>("metadata", "language"), std::string{"xx-XX"});
}

// The draft lives in the nodes: `revert()` puts the values from the store into them, `apply()`
// writes all of them to the store, and a value equal to the default disappears from it. The screen
// writes the file, because the promise of the write has to outlive the closed window.
TRIAL("Options: apply writes every page, revert goes back to the store") {
    twa::Settings settings;

    Stage stage{settings};

    settings.set("metadata", "results", 17);
    settings.set("panel", "hidden", true);

    stage.window->revert();

    settings.reset();

    ought(!settings.changed("metadata", "results"));

    stage.window->apply(settings);

    same(settings.get<int>("metadata", "results"), 17);
    same(settings.get<bool>("panel", "hidden"), true);

    // The screen calls `apply`, and it does not close the window; `changed` speaks only of a close
    // with OK.
    ought(!stage.window->changed());

    settings.reset();
    stage.window->revert();
    stage.window->apply(settings);

    ought(!settings.changed("metadata", "results"));
    ought(!settings.changed("panel", "hidden"));
}

TRIAL("Options: the libraries page shows the list, and says so when there are none") {
    twa::Settings settings;

    {
        Stage stage{settings};

        stage.window->show("libraries");

        const View shown = stage.render({{0, 0}, {80, 24}});

        ought(anywhere(shown, "No libraries yet"));
        ought(anywhere(shown, "Add..."));
        ought(button(stage, "Edit...") != nullptr && !button(stage, "Edit...")->enabled());
        ought(button(stage, "Forget") != nullptr && !button(stage, "Forget")->enabled());
    }

    using Listed = std::vector<std::map<std::string, std::string>>;

    settings.set("libraries", Listed{{{"root", "/media/films"}, {"layout", "jellyfin"}, {"realm", "film"}},
                                     {{"root", "/media/a/very/long/path/to/the/music/of/the/house"}, {"layout", "neutral"}, {"realm", "music"}}});

    Stage stage{settings};

    stage.window->show("appearance");
    stage.window->show("libraries");

    const View shown = stage.render({{0, 0}, {80, 24}});

    // One row a library, the kinds padded, so the roots stand in one column; a long root keeps its
    // end.
    const int films = line_of(shown, "/media/films");
    const int music = line_of(shown, "of/the/house");

    ought(films > 0 && music == films + 1);
    ought(anywhere(shown, "Jellyfin"));
    same(read(shown, films).find("/media/films"), read(shown, music).find("\u2026"));
    ought(button(stage, "Edit...") != nullptr && button(stage, "Edit...")->enabled());
    ought(anywhere(shown, "Forget"));

    // Enter on a row asks for the window of its library, as Edit... does.
    auto* table = found<talcite::ui::List>(*stage.window, [](const talcite::ui::List& one) { return one.children().many() == 2; });

    ought(table != nullptr);

    if (table == nullptr) return;

    table->which(1);
    table->current()->focus();
    pressed(stage, talcite::ui::Code::enter);

    same(stage.asked.size(), std::size_t{1});

    if (!stage.asked.empty()) same(stage.asked.front(), std::filesystem::path{"/media/a/very/long/path/to/the/music/of/the/house"});
}

// `Forget` works on the draft like any setting: it shows at once, reaches the store with OK, and
// Cancel (revert) brings back the list from the store.
TRIAL("Options: Forget removes a library from the draft, OK writes, revert restores") {
    twa::Settings settings;

    using Listed = std::vector<std::map<std::string, std::string>>;

    settings.set(
        "libraries", Listed{{{"root", "/media/films"}, {"layout", "jellyfin"}, {"realm", "film"}},
                            {{"root", "/media/music"}, {"layout", "neutral"}, {"realm", "music"}}});

    Stage stage{settings};

    stage.window->show("libraries");

    talcite::ui::Button* forget = button(stage, "Forget");

    ought(forget != nullptr);

    pressed(stage, *forget);

    View shown = stage.render({{0, 0}, {80, 24}});

    ought(!anywhere(shown, "/media/films"));
    ought(anywhere(shown, "/media/music"));
    same(settings.get<Listed>("libraries").size(), std::size_t{2});

    stage.window->revert();

    shown = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "/media/films"));
    same(settings.get<Listed>("libraries").size(), std::size_t{2});

    // Forget works on the row at the cursor: the second one now.
    auto* table = found<talcite::ui::List>(*stage.window, [](const talcite::ui::List& one) { return one.children().many() == 2; });

    ought(table != nullptr);

    if (table != nullptr) table->which(1);

    forget = button(stage, "Forget");

    ought(forget != nullptr);

    pressed(stage, *forget);
    stage.window->apply(settings);

    const Listed kept = settings.get<Listed>("libraries");

    same(kept.size(), std::size_t{1});
    same(kept.front().at("root"), std::string{"/media/films"});
    ought(!stage.window->changed());

    // The last one forgotten: the list returns to the default, and the entry leaves the store
    // rather than becoming [] in the file.
    forget = button(stage, "Forget");

    ought(forget != nullptr);

    pressed(stage, *forget);
    stage.window->apply(settings);

    ought(settings.get<Listed>("libraries").empty());
    ought(!settings.changed("libraries"));

}

// Forget on the last row leaves the cursor on the row that is last now, not at the top.
TRIAL("Options: Forget on the last library keeps the cursor at the end of the table") {
    twa::Settings settings;

    using Listed = std::vector<std::map<std::string, std::string>>;

    settings.set("libraries", Listed{{{"root", "/media/a"}, {"layout", "jellyfin"}, {"realm", "film"}},
                                     {{"root", "/media/b"}, {"layout", "jellyfin"}, {"realm", "film"}},
                                     {{"root", "/media/c"}, {"layout", "jellyfin"}, {"realm", "film"}}});

    Stage stage{settings};

    stage.window->show("libraries");
    (void)stage.render({{0, 0}, {80, 24}});

    auto* table = found<talcite::ui::List>(*stage.window, [](const talcite::ui::List& one) { return one.children().many() == 3; });

    ought(table != nullptr);

    if (table == nullptr) return;

    table->which(2);

    talcite::ui::Button* forget = button(stage, "Forget");

    ought(forget != nullptr);

    if (forget == nullptr) return;

    pressed(stage, *forget);
    (void)stage.render({{0, 0}, {80, 24}});

    table = found<talcite::ui::List>(*stage.window, [](const talcite::ui::List& one) { return one.children().many() == 2; });

    ought(table != nullptr);

    if (table != nullptr) same(table->which(), std::optional<std::size_t>{1});
}

// `Add` and `Edit` open nothing themselves: they write the draft, ask for the library window by an
// event (with an empty root or with the entry's root) and close.
TRIAL("Options: Add and Edit write, ask for the library window by an event and close") {
    twa::Settings settings;

    using Listed = std::vector<std::map<std::string, std::string>>;

    settings.set(
        "libraries", Listed{{{"root", "/media/films"}, {"layout", "jellyfin"}, {"realm", "film"}}});

    {
        Stage stage{settings};

        stage.window->show("libraries");
        typed(stage, "");

        talcite::ui::Button* add = button(stage, "Add...");

        ought(add != nullptr);

        pressed(stage, *add);

        same(stage.asked.size(), std::size_t{1});
        ought(stage.asked.front().empty());
        ought(stage.modals->current() == nullptr);
        ought(stage.window->changed());
    }

    Stage stage{settings};

    stage.window->show("libraries");

    talcite::ui::Button* edit = button(stage, "Edit...");

    ought(edit != nullptr);

    pressed(stage, *edit);

    same(stage.asked.size(), std::size_t{1});
    same(stage.asked.front(), std::filesystem::path{"/media/films"});
    ought(stage.modals->current() == nullptr);

}

// A page longer than the window scrolls along with the focused field, and the buttons stay: the
// scroller sits in a box that leaves them two rows. The window's height does not grow beyond the
// room. The list of matches scrolls the same way.
TRIAL("Options: a page longer than the window scrolls with the focus, the buttons stay") {
    twa::Settings settings;

    Stage stage{settings};

    stage.window->show("panel");

    View shown = stage.render({{0, 0}, {80, 12}});

    ought(anywhere(shown, "Show hidden files"));
    ought(!anywhere(shown, "Executables first"));
    ought(anywhere(shown, "OK"));
    ought(anywhere(shown, "Cancel"));

    for (int tries = 0; tries < 6; ++tries) {
        pressed(stage, talcite::ui::Code::tab);

        shown = stage.render({{0, 0}, {80, 12}});

        if (anywhere(shown, "Executables first")) break;
    }

    ought(anywhere(shown, "Executables first"));
    ought(!anywhere(shown, "Show hidden files"));
    ought(anywhere(shown, "OK"));
    ought(anywhere(shown, "Cancel"));

    // Nothing goes beyond the frame: the last row of the room is the window's bottom edge or empty.
    const std::string last = [&] {
        std::string made;

        for (int x = 0; x < 80; ++x)
            if (const char32_t letter = shown.at({x, 11}).letter; letter != 0) made += talcite::spelled(letter);

        return made;
    }();

    ought(last.find("╚") != std::string::npos || last.find_first_not_of(' ') == std::string::npos);

    stage.window->find("e");

    shown = stage.render({{0, 0}, {80, 12}});

    ought(anywhere(shown, "Matches"));
    ought(anywhere(shown, "OK"));

}


namespace {

// The shipped languages, straight from the project folder, so that the trial asks about every one
// of them and not only those that happen to lie next to the program.
std::vector<std::string> shipped_tongues() {
    std::vector<std::string> made;

    std::error_code why;

    for (const auto& file : std::filesystem::directory_iterator{
             std::filesystem::path{__FILE__}.parent_path().parent_path() / "lang", why})
        if (file.path().extension() == ".json") made.push_back(talcite::fs::to_string(file.path().stem()));

    return made;
}

}

// The texts fit in the window in every language, including the hint line with the default and every
// single-line text that would be cut without an ellipsis. A choice field has a fixed width in the
// grid of the settings, a long label wraps in its column, and the list of pages must leave the page
// room for the grid and a bar; a cut text ends with an ellipsis. A field at rest whose value is
// longer than the field ends with one on purpose (a long list of sources), so only ellipses beyond
// those count. Every page of the options, every item of every choice, in every shipped language, at
// 80×24.
TRIAL("Options: in every language the texts fit on every page") {
    talcite::Loop loop;

    const std::vector<std::string> tongues = shipped_tongues();

    ought(tongues.size() >= 14);

    const std::function<void(talcite::ui::Node&, std::vector<talcite::ui::Select*>&)> selects =
        [&selects](talcite::ui::Node& under, std::vector<talcite::ui::Select*>& into) {
            if (auto* one = dynamic_cast<talcite::ui::Select*>(&under)) into.push_back(one);

            for (std::size_t at = 0; at < under.children().many(); ++at) selects(*under.children()[at], into);
        };

    for (const std::string& code : tongues) {
        // English already lies in place as the base; planted and cleaned up, it would take the base
        // away with it.
        std::optional<Bundled> tongue;

        if (code != "en-US") tongue.emplace(code);

        same(outcome(loop, twa::Lang::instance().read(code)), std::string{});
        same(twa::Lang::instance().code(), code);

        twa::Settings settings;

        Stage stage{settings};

        for (const std::string& section : stage.window->sections()) {
            stage.window->show(section);

            const View shown = stage.render({{0, 0}, {80, 24}});

            if (ellipses(shown) > resting(*stage.window))
                ::proving::fell(__FILE__, __LINE__, code + ": cut text on page " + section + ": " + row(shown, "…"));

            if (const std::string cut = clipped(*stage.window); !cut.empty())
                ::proving::fell(__FILE__, __LINE__, code + ": text without room on page " + section + ": " + cut);

            // The list of pages leaves the page room for the grid and a bar beside it.
            if (const std::string tight = squeezed(*stage.window); !tight.empty())
                ::proving::fell(__FILE__, __LINE__, code + ": control out of its column on page " + section + ": " + tight);

            // Every row with its mark, on a screen tall enough to lay out the lower rows of a long
            // page: every control keeps its column, whatever the label beside it.
            flagged(*stage.window, true);

            (void)stage.render({{0, 0}, {80, 100}});

            if (const std::string tight = squeezed(*stage.window); !tight.empty())
                ::proving::fell(__FILE__, __LINE__, code + ": control out of its column on page " + section + ": " + tight);

            if (const std::string cut = clipped(*stage.window); !cut.empty())
                ::proving::fell(__FILE__, __LINE__, code + ": text without room on page " + section + ": " + cut);

            flagged(*stage.window, false);

            (void)stage.render({{0, 0}, {80, 24}});

            std::vector<talcite::ui::Select*> found;

            selects(*stage.window, found);

            // By keys, as a person would: the choice notifies the setting, and the setting the hint
            // line, which for a value other than the default tells the default; that line has to
            // fit too.
            for (talcite::ui::Select* one : found) {
                if (one->area().size.wide <= 0) continue;

                one->focus();
                pressed(stage, talcite::ui::Code::home);

                for (std::size_t at = 0; at < one->options().many(); ++at) {
                    if (at > 0) pressed(stage, talcite::ui::Code::right);

                    same(one->which(), std::optional<std::size_t>{at});

                    const View picked = stage.render({{0, 0}, {80, 24}});

                    if (ellipses(picked) > resting(*stage.window))
                        ::proving::fell(__FILE__, __LINE__,
                                        code + ": cut choice on page " + section + ": " + row(picked, "…"));

                    if (const std::string cut = clipped(*stage.window); !cut.empty())
                        ::proving::fell(__FILE__, __LINE__, code + ": text without room on page " + section + ": " + cut);
                }
            }
        }
    }

    same(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}

// Languages on the list under their own names, with the code in parentheses; the chosen one is
// written by its code.
TRIAL("Options: languages on the list under their own names") {
    const Bundled german{"de-DE"};
    const Bundled polish{"pl-PL"};

    twa::Settings settings;

    settings.set("appearance", "language", "de-DE");

    Stage stage{settings};

    ought(anywhere(stage.render({{0, 0}, {80, 24}}), "Deutsch (de-DE)"));

    // A file planted without a name shows the code alone, without empty parentheses.
    std::error_code why;

    std::filesystem::create_directories(twa::Lang::where(), why);
    std::ofstream{twa::Lang::where() / "xx-XX.json", std::ios::binary} << R"({"menu": {"quit": "Raus"}})";

    settings.set("appearance", "language", "xx-XX");

    Stage nameless{settings};

    const View shown = nameless.render({{0, 0}, {80, 24}});

    std::filesystem::remove(twa::Lang::where() / "xx-XX.json", why);

    ought(anywhere(shown, "xx-XX"));
    ought(!anywhere(shown, "(xx-XX)"));
}

// The languages of descriptions from the sources stand under their own names with the code too, as
// the languages of the program do; a code outside the list, written in the file, stands alone.
TRIAL("Options: languages of descriptions under their own names") {
    twa::Settings settings;

    settings.set("metadata", "language", "uk-UA");

    Stage stage{settings};

    stage.window->show("metadata");

    View shown = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Українська (uk-UA)"));
    ought(anywhere(shown, "English (en-US)"));

    settings.set("metadata", "fallback", "eo");

    Stage other{settings};

    other.window->show("metadata");

    shown = other.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "eo"));
    ought(!anywhere(shown, "(eo)"));
}

// The hint line tells the default of the focused setting; the setting's row has only a mark in its
// margin. With focus outside a setting, or with the default value, the plain hint shows.
TRIAL("Options: the hint line tells the default of the focused setting") {
    twa::Settings settings;

    settings.set("appearance", "glyphs", std::string{"ascii"});

    Stage stage{settings};

    const std::string plain = twa::Lang::instance().get("settings", "hint");

    std::vector<talcite::ui::Select*> found;

    const std::function<void(talcite::ui::Node&)> walked = [&](talcite::ui::Node& under) {
        if (auto* one = dynamic_cast<talcite::ui::Select*>(&under)) found.push_back(one);

        for (std::size_t at = 0; at < under.children().many(); ++at) walked(*under.children()[at]);
    };

    walked(*stage.window);

    talcite::ui::Select* glyphs = nullptr;
    talcite::ui::Select* colors = nullptr;

    for (talcite::ui::Select* one : found) {
        if (one->options().find("ASCII").has_value()) glyphs = one;
        if (one->options().find("Monochrome").has_value()) colors = one;
    }

    ought(glyphs != nullptr && colors != nullptr);

    if (glyphs == nullptr || colors == nullptr) return;

    View shown = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, plain));

    glyphs->focus();
    shown = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Ctrl+D restores the default: Auto"));
    ought(anywhere(shown, "ASCII"));

    colors->focus();
    shown = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, plain));
    ought(!anywhere(shown, "restores the default:"));

    // A change on the focused setting updates the text at once; Ctrl+D removes it.
    pressed(stage, talcite::ui::Code::end);
    shown = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Ctrl+D restores the default: Auto"));
    ought(anywhere(shown, "16M colors"));

    talcite::ui::KeyEvent back{talcite::ui::Key{U'd', talcite::ui::Mods{.ctrl = true}}};

    (void)stage.dispatch(back);
    shown = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, plain));
}

// A number tells its range in the hint line, with its unit, after the default or the plain hint;
// the label of the focused setting is lit and goes back when the focus leaves. A group opens with
// an empty row before its heading.
TRIAL("Options: a number tells its range in the hint, and the focused label is lit") {
    twa::Settings settings;

    Stage stage{settings};

    stage.window->show("panel");

    View shown = stage.render({{0, 0}, {80, 24}});

    const int heading = line_of(shown, "Windows that pop up by themselves");
    const int guard = line_of(shown, "Ignore keys for");

    ought(heading > 0 && guard == heading + 1);
    // Right of the line between the list and the page, the row before the heading is empty.
    const std::string before = read(shown, heading - 1);
    const std::string bar = "\u2502";
    const std::string right = before.substr(before.find(bar) + bar.size());

    ought(twa::trimmed(right.substr(0, right.rfind("\u2551"))).empty());

    auto* field = found<twa::ui::Setting<int>>(*stage.window, [](const twa::ui::Setting<int>& one) {
        return one.road() == std::vector<std::string>{"panel", "guard"};
    });

    ought(field != nullptr);

    if (field == nullptr) return;

    const int at = static_cast<int>(talcite::measured(read(shown, guard).substr(0, read(shown, guard).find("Ignore keys for"))).wide);

    ought(!shown.at({at, guard}).style.bold);

    field->focus();
    shown = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Ctrl+D restores the default · from 0 to 5000 ms"));
    ought(shown.at({at, guard}).style.bold);
    ought(anywhere(shown, "750  ms"));

    typed(stage, "0");
    shown = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Ctrl+D restores the default: 750 ms · from 0 to 5000 ms"));
    ought(anywhere(shown, "7500  ms") || anywhere(shown, "5000  ms"));

    stage.window->show("appearance");
    (void)stage.render({{0, 0}, {80, 24}});
    first_select(*stage.window)->focus();
    stage.window->show("panel");
    shown = stage.render({{0, 0}, {80, 24}});

    ought(!shown.at({at, guard}).style.bold);
}

// The page shown has its mark on the list of pages, and only that one; the mark follows the page.
// Find says what it is for while it is empty, and the word goes with the first letter.
TRIAL("Options: the page shown is marked on the list, and Find says what it is for") {
    twa::Settings settings;

    Stage stage{settings};

    View shown = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Find…"));

    const int appearance = line_of(shown, "Appearance");
    const int panel = line_of(shown, "Panel");

    ought(read(shown, appearance).find("Appearance ›") != std::string::npos);
    ought(read(shown, panel).find("›") == std::string::npos);

    stage.window->show("panel");
    shown = stage.render({{0, 0}, {80, 24}});

    ought(read(shown, appearance).find("›") == std::string::npos);
    ought(read(shown, panel).find("Panel      ›") != std::string::npos);

    typed(stage, "l");
    shown = stage.render({{0, 0}, {80, 24}});

    ought(!anywhere(shown, "Find…"));
}

// The keys page: a field for every action of the panel screen in the written form of the settings,
// and OK writes a changed field under shortcuts.panels, the path the screen reads.
TRIAL("Options: the keys page has a field for every action, and OK writes it under shortcuts.panels") {
    twa::Settings settings;

    Stage stage{settings};

    stage.window->show("shortcuts.panels");

    const View shown = stage.render({{0, 0}, {80, 40}});

    ought(anywhere(shown, "Copy"));
    ought(anywhere(shown, "Ins, Ctrl+T"));

    for (const twa::ui::Act act : twa::ui::Shortcuts::acts())
        ought(setting(*stage.window, {"shortcuts", "panels", std::string{twa::ui::Shortcuts::name(act)}}) != nullptr);

    // The fields of the editor and the viewer stand on their own pages.
    stage.window->show("shortcuts.editor");

    for (const twa::ui::Deed act : twa::ui::Keys<twa::ui::Deed>::acts())
        ought(setting(*stage.window, {"shortcuts", "editor", std::string{twa::ui::Keys<twa::ui::Deed>::name(act)}}) != nullptr);

    stage.window->show("shortcuts.viewer");

    for (const twa::ui::Sight act : twa::ui::Keys<twa::ui::Sight>::acts())
        ought(setting(*stage.window, {"shortcuts", "viewer", std::string{twa::ui::Keys<twa::ui::Sight>::name(act)}}) != nullptr);

    stage.window->show("shortcuts.panels");

    twa::ui::Setting<std::string>* copy = keyed(stage, "copy");
    twa::ui::Setting<std::string>* menu = keyed(stage, "menu");

    ought(copy != nullptr && menu != nullptr);

    if (copy == nullptr || menu == nullptr) return;

    same(copy->value(), std::string{"F5"});

    menu->value({});
    copy->value("F2, Ctrl+K");

    talcite::ui::Button* ok = button(*stage.window, twa::Lang::instance().get("dialog", "ok", "text"));

    ought(ok != nullptr);

    if (ok != nullptr) pressed(stage, *ok);

    ought(stage.modals->current() == nullptr);
    same(settings.get<std::string>("shortcuts", "panels", "copy"), std::string{"F2, Ctrl+K"});
    same(settings.get<std::string>("shortcuts", "panels", "menu"), std::string{});
    ought(!settings.changed("shortcuts", "panels", "move"));
}

// "auto" on the keys page says beside it which key it stands for, and a field without a key gets a
// dash; both follow the draft as it is typed, and typing keeps the focus in the field.
TRIAL("Options: auto shows its key beside the field, an action without a key a dash") {
    twa::Settings settings;

    Stage stage{settings};

    stage.window->show("shortcuts.panels");

    twa::ui::Setting<std::string>* card = keyed(stage, "card");
    twa::ui::Setting<std::string>* copy = keyed(stage, "copy");

    ought(card != nullptr && copy != nullptr);

    if (card == nullptr || copy == nullptr) return;

    same(card->value(), std::string{"auto"});

    // The screen row of the setting, on a screen tall enough for the whole page.
    const auto line = [&stage](const twa::ui::Setting<std::string>& one) {
        const View shown = stage.render({{0, 0}, {100, 200}});
        const std::optional<talcite::ui::Area> there = one.screen_area();

        return there.has_value() ? read(shown, there->at.y) : std::string{};
    };

    const std::string dash = "\xe2\x80\x94";

    ought(line(*card).find("(Alt+C)") != std::string::npos);
    ought(line(*copy).find(dash) == std::string::npos);
    ought(line(*copy).find('(') == std::string::npos);

    // Emptied by keys: the dash comes, and the field keeps the focus, so typing goes on in it.
    card->focus();

    for (int at = 0; at < 4; ++at) pressed(stage, talcite::ui::Code::backspace);

    same(card->value(), std::string{});
    ought(line(*card).find(dash) != std::string::npos);
    ought(line(*card).find("(Alt+C)") == std::string::npos);

    typed(stage, "auto");

    same(card->value(), std::string{"auto"});
    ought(line(*card).find("(Alt+C)") != std::string::npos);
    ought(line(*card).find(dash) == std::string::npos);
}

// Keys that cannot be read get an exclamation mark, the hint line says why when the field has the
// focus, and OK does not close until they are fixed; "auto" counts only where the language has a
// key.
TRIAL("Options: keys that cannot be read get a mark, the hint says why, and OK waits") {
    twa::Settings settings;

    Stage stage{settings};

    // The fields stand in the tree only while their page is shown; the window keeps them all.
    stage.window->show("shortcuts.panels");

    twa::ui::Setting<std::string>* copy = keyed(stage, "copy");
    twa::ui::Setting<std::string>* card = keyed(stage, "card");
    talcite::ui::Button* ok = button(*stage.window, twa::Lang::instance().get("dialog", "ok", "text"));

    ought(copy != nullptr && card != nullptr && ok != nullptr);

    if (copy == nullptr || card == nullptr || ok == nullptr) return;

    same(card->value(), std::string{"auto"});

    copy->value("auto");

    // OK from another page goes back to the field that holds it up.
    stage.window->show("appearance");

    pressed(stage, *ok);

    ought(stage.modals->current() == stage.window.get());
    ought(!stage.window->changed());
    same(stage.window->shown(), std::string{"shortcuts.panels"});

    View shown = stage.render({{0, 0}, {80, 40}});

    ought(anywhere(shown, "These keys cannot be read: auto"));
    ought(anywhere(shown, "!"));

    copy->value("Ctrl+");

    shown = stage.render({{0, 0}, {80, 40}});

    ought(anywhere(shown, "These keys cannot be read: Ctrl+"));

    copy->value("F5, Ctrl+K");

    shown = stage.render({{0, 0}, {80, 40}});

    ought(!anywhere(shown, "cannot be read"));

    // A key of the editor that cannot be read takes OK to the editor's page.
    stage.window->show("shortcuts.editor");

    twa::ui::Setting<std::string>* block = setting(*stage.window, {"shortcuts", "editor", "copy"});

    ought(block != nullptr);

    if (block == nullptr) return;

    block->value("Ctrl+");

    stage.window->show("appearance");

    pressed(stage, *ok);

    ought(stage.modals->current() == stage.window.get());
    same(stage.window->shown(), std::string{"shortcuts.editor"});
    ought(anywhere(stage.render({{0, 0}, {80, 40}}), "These keys cannot be read: Ctrl+"));

    block->value("F5");

    pressed(stage, *ok);

    ought(stage.modals->current() == nullptr);
    same(settings.get<std::string>("shortcuts", "panels", "copy"), std::string{"F5, Ctrl+K"});
}

// Two actions that want one key both get a mark, and each says who the other one is: the earlier
// keeps the key. A clash is a warning, not an error, so OK still closes.
TRIAL("Options: two actions with one key both get a mark, and the hint names the other") {
    twa::Settings settings;

    Stage stage{settings};

    stage.window->show("shortcuts.panels");

    twa::ui::Setting<std::string>* copy = keyed(stage, "copy");
    twa::ui::Setting<std::string>* rescan = keyed(stage, "rescan");

    ought(copy != nullptr && rescan != nullptr);

    if (copy == nullptr || rescan == nullptr) return;

    rescan->value("F5");

    rescan->focus();

    ought(anywhere(stage.render({{0, 0}, {80, 40}}), "F5 stays with \"Copy\", which is higher on the list"));

    copy->focus();

    ought(anywhere(stage.render({{0, 0}, {80, 40}}), "F5 is also wanted by \"Reread the panel\"; the key stays here"));

    rescan->value("Ctrl+R");
    copy->focus();

    ought(!anywhere(stage.render({{0, 0}, {80, 40}}), "wanted by"));

    rescan->value("F5");

    talcite::ui::Button* ok = button(*stage.window, twa::Lang::instance().get("dialog", "ok", "text"));

    ought(ok != nullptr);

    if (ok != nullptr) pressed(stage, *ok);

    ought(stage.modals->current() == nullptr);
    same(settings.get<std::string>("shortcuts", "panels", "rescan"), std::string{"F5"});
}

// The page holds the keys of the panels, the editor and the viewer under three headings; a clash is
// checked within one screen, so the editor's F2 does not clash with the panels' F2, and the hint
// names the other action by the editor's own label.
TRIAL("Options: the keys page has the panels, the editor and the viewer, each checked on its own") {
    twa::Settings settings;

    Stage stage{settings};

    stage.window->show("shortcuts.panels");

    View shown = stage.render({{0, 0}, {80, 100}});

    // The list of pages groups the three under one heading, which is no page of its own.
    ought(anywhere(shown, "Shortcuts"));
    ought(anywhere(shown, "  Panels"));
    ought(anywhere(shown, "  Editor"));
    ought(anywhere(shown, "  Viewer"));
    ought(anywhere(shown, "Keys of the panels."));
    ought(!anywhere(shown, "Mark block"));

    stage.window->show("shortcuts.viewer");

    ought(anywhere(stage.render({{0, 0}, {80, 100}}), "Pause or play"));

    stage.window->show("shortcuts.editor");

    shown = stage.render({{0, 0}, {80, 100}});

    ought(anywhere(shown, "Mark block"));
    ought(!anywhere(shown, "Pause or play"));

    twa::ui::Setting<std::string>* copy = setting(*stage.window, {"shortcuts", "editor", "copy"});
    twa::ui::Setting<std::string>* save = setting(*stage.window, {"shortcuts", "editor", "save"});

    ought(copy != nullptr && save != nullptr);

    if (copy == nullptr || save == nullptr) return;

    copy->value("F2");
    copy->focus();

    ought(anywhere(stage.render({{0, 0}, {80, 100}}), "F2 stays with \"Save\", which is higher on the list"));

    save->focus();

    ought(anywhere(stage.render({{0, 0}, {80, 100}}), "F2 is also wanted by \"Copy block\"; the key stays here"));

    talcite::ui::Button* ok = button(*stage.window, twa::Lang::instance().get("dialog", "ok", "text"));

    ought(ok != nullptr);

    if (ok != nullptr) pressed(stage, *ok);

    same(settings.get<std::string>("shortcuts", "editor", "copy"), std::string{"F2"});
}
