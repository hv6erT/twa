#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/clipboard.hpp"
#include "tal/desktop.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/scene.hpp"
#include "tal/settings.hpp"
#include "tal/style.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "folder.hpp"
#include "operations.hpp"
#include "panewords.hpp"
#include "workspace/layouts.hpp"
#include "forms.hpp"
#include "journal.hpp"
#include "options.hpp"
#include "optionsheet.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "skins.hpp"
#include "speaking.hpp"
#include "tiles.hpp"

// The card of the options: its parts and the way between them, the skins tried and chosen, the
// language spoken at once, the keys of the commands and the switches recorded anew, the rules of
// opening changed and taken away, how much the journal keeps, and the settings written after
// every change.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Mods;
using tal::Path;
using tal::testing::Scene;
using twa::OptionsCard;
using twa::OptionsPart;
using twa::OptionsView;
using twa::Screen;
using twa::trial::Desk;

// A screen over the disk of `desk` (or `files`), home at /home, with `settings` (kept in the
// memory of `desk`), shown on `scene` with the focus in its pane.
struct Shown {
    Shown(Desk& desk, Scene& scene, std::shared_ptr<tal::Settings> given = nullptr, std::shared_ptr<tal::fs::Files> files = nullptr)
        : document(scene.time()), settings(std::move(given)) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<Screen>(tal::Port<tal::fs::Files>{files != nullptr ? files : desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                          tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"}, std::nullopt, settings);
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        QUIETED(desk.loop);
        scene.wait(0ms);
    }

    // The view of the options in the active pane.
    [[nodiscard]] OptionsView& view() const { return dynamic_cast<OptionsView&>(*screen->workspace().active()->view()); }

    // The card of the options in the active pane.
    [[nodiscard]] OptionsCard& card() const { return dynamic_cast<OptionsCard&>(*screen->workspace().active()->card()); }

    // The text of the row `row` of the list of the part shown, in the column `column`.
    [[nodiscard]] std::string cell(std::size_t row, std::size_t column = 0) const { return view().list()->model().entry(row, column).text; }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<tal::Settings> settings;
    std::shared_ptr<Screen> screen;
};

// Settles the loop of `desk` and then the scene.
void settle(Desk& desk, Scene& scene) {
    QUIETED(desk.loop);
    scene.wait(0ms);
}

// The text of the settings file in the memory of `desk`, or nothing while there is none.
std::string settings_text(Desk& desk) {
    const std::optional<tal::Bytes> got = tal::wait(desk.loop, desk.memory->read(Path{"/settings/twa/settings.json"}));

    return got ? tal::text::of(*got) : std::string{};
}

// The row of the command `text` in the list of the part shown, or the number of rows.
std::size_t row_of(const Shown& shown, const std::string& text) {
    const tal::Model& model = shown.view().list()->model();
    std::size_t row = 0;

    while (row < model.rows() && model.entry(row, 0).text != text) ++row;

    return row;
}

}

// F8 opens the options on the look, the focus in the thumbnails of the skins, whose buttons stay
// inside the window drawn in them. ← goes to the parts, ↓ there shows the language, the layouts,
// the panes and cards, the trash and erasing, the library and the keys, Enter goes into them, Esc
// comes back. The card keeps its part in the layout and comes back on it; Help → Keyboard shortcuts
// turns the card there to the keys.
TRIAL("Options: the parts, the way between them, kept in the layout") {
    Desk desk;
    Scene scene{{.screen = {120, 34}}};
    std::optional<std::string> kept;

    {
        Shown shown{desk, scene};

        scene.press(Key{Code::f8});
        settle(desk, scene);

        OptionsView& view = shown.view();

        SAME(shown.document.focused(), static_cast<tal::Node*>(view.tiles()));
        OUGHT(scene.where(twa::said::options::skin()).has_value());

        const std::optional<tal::Spot> asked = scene.where(" " + twa::said::options::sample::question());

        OUGHT(asked.has_value());
        OUGHT(scene.at({asked->x + 9, asked->y + 1}) == scene.at({asked->x + 9, asked->y}));
        std::string buttons;

        for (int x = asked->x; x < asked->x + 9; ++x) buttons += scene.at({x, asked->y + 1}).cluster;

        OUGHT(buttons.find(twa::said::options::sample::no()) != std::string::npos);

        scene.press(Key{Code::left});
        settle(desk, scene);

        SAME(shown.document.focused(), static_cast<tal::Node*>(&view.parts()));

        scene.press(Key{Code::down});
        settle(desk, scene);

        OUGHT(shown.card().part() == OptionsPart::language);
        OUGHT(scene.where(twa::said::options::language_note()).has_value());

        scene.press(Key{Code::down});
        settle(desk, scene);

        OUGHT(shown.card().part() == OptionsPart::layouts);
        OUGHT(scene.where(twa::said::options::offered()).has_value());

        scene.press(Key{Code::down});
        settle(desk, scene);

        OUGHT(shown.card().part() == OptionsPart::panes);
        OUGHT(scene.where(twa::said::options::choices::card()).has_value());

        scene.press(Key{Code::down});
        settle(desk, scene);

        OUGHT(shown.card().part() == OptionsPart::keys);
        OUGHT(scene.where(twa::said::options::search()).has_value());

        scene.press(Key{Code::enter});
        settle(desk, scene);

        SAME(shown.document.focused(), static_cast<tal::Node*>(view.list()));

        scene.press(Key{Code::escape});
        settle(desk, scene);

        SAME(shown.document.focused(), static_cast<tal::Node*>(&view.parts()));

        // Past the name of the group "Files".
        scene.press(Key{Code::down});
        settle(desk, scene);

        OUGHT(shown.card().part() == OptionsPart::removing);
        OUGHT(scene.where(twa::said::options::choices::trashless()).has_value());

        scene.press(Key{Code::down});
        scene.press(Key{Code::down});
        scene.press(Key{Code::down});
        scene.press(Key{Code::down});
        settle(desk, scene);

        OUGHT(shown.card().part() == OptionsPart::library);
        OUGHT(scene.where(twa::said::library::options_none()).has_value());
        OUGHT(scene.where(twa::said::options::groups::library() + " · ").has_value() == false);

        scene.press(Key{Code::down});
        settle(desk, scene);

        OUGHT(shown.card().part() == OptionsPart::sources);
        OUGHT(scene.where(twa::said::options::groups::library() + " · " + twa::said::sources::heading()).has_value());

        // Back past the name of the group "Library".
        scene.press(Key{Code::up});
        scene.press(Key{Code::up});
        scene.press(Key{Code::up});
        settle(desk, scene);

        OUGHT(shown.card().part() == OptionsPart::journal);

        kept = shown.screen->layout();
    }

    OUGHT(kept.has_value() && kept->find(R"("part": "journal")") != std::string::npos);

    {
        Desk other;
        Scene elsewhere{{.screen = {120, 34}}};
        tal::Document document{elsewhere.time()};
        tal::Layers& layers = document.children().add<tal::Layers>();
        auto screen = std::make_shared<Screen>(tal::Port<tal::fs::Files>{other.memory}, tal::Port<tal::Clipboard>{other.clipboard}, tal::Port<tal::Processes>{other.processes},
                                               tal::Port<tal::Desktop>{other.desktop}, Path{"/home"}, kept);

        (void)layers.open(screen);
        elsewhere.show(document);
        screen->begin();
        settle(other, elsewhere);

        auto* card = dynamic_cast<OptionsCard*>(screen->workspace().active()->card());

        OUGHT(card != nullptr && card->part() == OptionsPart::journal);

        screen->commands().find("keys")->run();
        settle(other, elsewhere);

        OUGHT(card->part() == OptionsPart::keys);
        OUGHT(elsewhere.where(twa::said::options::search()).has_value());
        SAME(screen->workspace().cards().size(), std::size_t{2});
    }

    Shown shown{desk, scene};

    shown.screen->commands().find("keys")->run();
    settle(desk, scene);

    OUGHT(shown.card().part() == OptionsPart::keys);
}

// The keys: the commands of the main menu first, in its order, each with its key and "own" when
// the person's differs; the switches of the filter after a row of their own. Letters typed narrow
// the list, Backspace takes one away, Esc empties it. Del leaves a command without a key, in the
// menu too; Enter records a new one: a free key is assigned, one another command has is taken from
// it, Default gives back the built-in one, and Esc while recording changes nothing; Assign waits
// for a key. A switch takes a key a command has, its scope being its own, and the line of the
// filter takes it from then on. Every change goes to the file at once. Taking the card to the keys
// again keeps what was searched; ← in the field stays there, ↓ goes to the table, and nothing
// found leaves Enter and Del nothing to do.
TRIAL("Options: the keys listed, searched, recorded and kept") {
    Desk desk;
    Scene scene{{.screen = {120, 34}}};
    Shown shown{desk, scene, twa::trial::settings_of(desk, R"({"keys": {"copy-to": "Ctrl+K"}})")};
    const twa::Commands& commands = shown.screen->commands();

    shown.screen->show_options(OptionsPart::keys);
    settle(desk, scene);

    const std::string copy_to = commands.find("copy-to")->text();
    const std::string rename = commands.find("rename")->text();

    SAME(shown.cell(0), commands.find("open")->text());
    SAME(shown.cell(0, 1), std::string{"Enter"});
    SAME(shown.cell(row_of(shown, copy_to), 1), std::string{"Ctrl+K"});
    SAME(shown.cell(row_of(shown, copy_to), 2), twa::said::options::own());
    SAME(shown.cell(row_of(shown, rename), 2), std::string{});
    OUGHT(row_of(shown, twa::said::options::line()) < row_of(shown, twa::said::options::switching::cased()));
    OUGHT(row_of(shown, twa::said::options::switching::cased()) < shown.view().list()->model().rows());

    scene.type("ren");
    settle(desk, scene);

    SAME(*shown.view().field()->text, std::string{"ren"});
    SAME(shown.cell(0), rename);
    SAME(row_of(shown, twa::said::options::line()), shown.view().list()->model().rows());

    shown.screen->commands().find("keys")->run();
    settle(desk, scene);

    SAME(*shown.view().field()->text, std::string{"ren"});

    shown.view().field()->focus();
    scene.press(Key{Code::left});
    settle(desk, scene);

    SAME(shown.document.focused(), static_cast<tal::Node*>(shown.view().field()));

    scene.press(Key{Code::down});
    settle(desk, scene);

    SAME(shown.document.focused(), static_cast<tal::Node*>(shown.view().list()));

    shown.view().field()->text = twa::said::options::switching::cased();
    settle(desk, scene);

    SAME(shown.view().list()->model().rows(), std::size_t{1});
    SAME(shown.cell(0), twa::said::options::switching::cased());

    shown.view().field()->text = std::string{"qqqqq"};
    settle(desk, scene);
    scene.press(Key{Code::remove});
    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(shown.view().list()->model().rows(), std::size_t{0});
    OUGHT(shown.layers->top() == shown.screen.get());

    shown.view().field()->text = std::string{"ren"};
    settle(desk, scene);

    scene.press(Key{Code::backspace});
    settle(desk, scene);

    SAME(*shown.view().field()->text, std::string{"re"});

    scene.press(Key{Code::escape});
    settle(desk, scene);

    SAME(*shown.view().field()->text, std::string{});
    SAME(shown.document.focused(), static_cast<tal::Node*>(shown.view().list()));

    shown.view().list()->current = row_of(shown, rename);
    scene.press(Key{Code::remove});
    settle(desk, scene);

    OUGHT(!commands.find("rename")->key().has_value());
    OUGHT(!shown.screen->menu().position("rename")->key().has_value());
    SAME(shown.cell(row_of(shown, rename), 1), std::string{"—"});
    OUGHT(twa::trial::keep_settings(desk, *shown.settings).find(R"("rename": "")") != std::string::npos);

    scene.press(Key{Code::enter});
    settle(desk, scene);

    auto* form = dynamic_cast<twa::RecordForm*>(shown.layers->top());

    OUGHT(form != nullptr);

    scene.click(scene.where(twa::said::record::assign()).value_or(tal::Spot{}));
    settle(desk, scene);

    OUGHT(shown.layers->top() == form);

    scene.press(Key{Code::escape});
    settle(desk, scene);

    OUGHT(dynamic_cast<twa::RecordForm*>(shown.layers->top()) == nullptr);
    OUGHT(!commands.find("rename")->key().has_value());

    scene.press(Key{Code::enter});
    settle(desk, scene);
    scene.press(Key{Code::f6});
    settle(desk, scene);

    form = dynamic_cast<twa::RecordForm*>(shown.layers->top());

    OUGHT(form != nullptr && form->got() == std::optional<Key>{Key{Code::f6}} && form->holder() == nullptr);

    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(commands.find("rename")->key(), std::optional<Key>{Key{Code::f6}});

    shown.view().list()->current = row_of(shown, commands.find("undo")->text());
    scene.press(Key{Code::enter});
    settle(desk, scene);
    scene.press(Key{U'k', Mods{.ctrl = true}});
    settle(desk, scene);

    form = dynamic_cast<twa::RecordForm*>(shown.layers->top());

    OUGHT(form != nullptr && form->holder() != nullptr && form->holder()->id == "copy-to");
    OUGHT(scene.where(twa::said::record::take()).has_value());

    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(commands.find("undo")->key(), Key::from_string("Ctrl+K"));
    OUGHT(!commands.find("copy-to")->key().has_value());

    shown.view().list()->current = row_of(shown, copy_to);
    scene.press(Key{Code::enter});
    settle(desk, scene);
    scene.press(Key{Code::f7});
    settle(desk, scene);
    scene.press(Key{Code::tab});
    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(commands.find("copy-to")->key(), Key::from_string("Alt+C"));
    SAME(shown.cell(row_of(shown, copy_to), 2), std::string{});

    shown.view().list()->current = row_of(shown, twa::said::options::switching::cased());
    scene.press(Key{Code::enter});
    settle(desk, scene);
    scene.press(Key{U'o', Mods{.alt = true}});
    settle(desk, scene);

    form = dynamic_cast<twa::RecordForm*>(shown.layers->top());

    OUGHT(form != nullptr && form->holder() == nullptr);

    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(shown.screen->options().key("filter-cased"), Key::from_string("Alt+O"));
    SAME(commands.find("open-in")->key(), Key::from_string("Alt+O"));

    UNTIL(desk.loop, settings_text(desk).find(R"("filter-cased": "Alt+O")") != std::string::npos);

    const std::string file = settings_text(desk);

    OUGHT(file.find(R"("undo": "Ctrl+K")") != std::string::npos);
    OUGHT(file.find("copy-to") == std::string::npos);
    OUGHT(file.find(R"("filter-cased": "Alt+O")") != std::string::npos);

    shown.screen->workspace().pick(*shown.screen->workspace().active()->cards().front());
    settle(desk, scene);
    scene.press(Key{U'f', Mods{.ctrl = true}});
    settle(desk, scene);
    scene.press(Key{U'o', Mods{.alt = true}});
    settle(desk, scene);

    auto& folder = dynamic_cast<twa::FolderView&>(*shown.screen->workspace().active()->view());

    OUGHT(folder.switches()[2]->has_class("on"));
    OUGHT(!shown.screen->workspace().choosing());
}

// The opening: first the editor of F4, its program (Del takes it away: the system's editor) and
// whether it runs in a console (Space); then the rules by extension; Enter offers the programs the
// system has for the extension and the one taken becomes the rule, Del takes a rule away, and none
// left says how they come.
TRIAL("Options: the editor, and the rules of opening changed and taken away") {
    Desk desk;
    Scene scene{{.screen = {120, 34}}};
    Shown shown{desk, scene,
                twa::trial::settings_of(desk, R"({"rules": [{"extension": "txt", "name": "Notatnik", "application": "notepad"}], "editor": {"program": "/home/bin/ed"}})")};

    desk.desktop->offered[".txt"] = {tal::Application{"Edytor", "edytor", true, false}, tal::Application{"Vim", "vim", false, true}};
    shown.screen->show_options(OptionsPart::opening);
    settle(desk, scene);

    SAME(shown.cell(0), twa::said::options::editor_program());
    OUGHT(shown.cell(0, 1).starts_with(Path{"/home/bin/ed"}.text()));

    scene.press(Key{Code::remove});
    settle(desk, scene);

    OUGHT(shown.screen->options().editor().program.empty());
    OUGHT(shown.cell(0, 1).starts_with(twa::said::options::editor_system()));

    scene.press(Key{Code::down});
    scene.press(Key{U' '});
    settle(desk, scene);

    OUGHT(shown.screen->options().editor().console);

    scene.press(Key{Code::down});
    settle(desk, scene);

    SAME(shown.cell(0), std::string{".txt"});
    SAME(shown.cell(0, 1), std::string{"Notatnik"});

    scene.press(Key{Code::enter});
    settle(desk, scene);

    auto* form = dynamic_cast<twa::OpenWithForm*>(shown.layers->top());

    OUGHT(form != nullptr && form->always() == nullptr);
    SAME(form->list().model().rows(), std::size_t{3});

    scene.press(Key{Code::down});
    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(shown.screen->options().rule_for("txt"), (std::optional<twa::Rule>{twa::Rule{"Vim", "vim", {}}}));
    SAME(shown.cell(0, 1), std::string{"Vim"});

    scene.press(Key{Code::remove});
    settle(desk, scene);

    OUGHT(!shown.screen->options().rule_for("txt"));
    SAME(shown.cell(0), twa::said::options::no_rules());

    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(shown.layers->top() == shown.screen.get());
    OUGHT(twa::trial::keep_settings(desk, *shown.settings).find("rules") == std::string::npos);
}

// The journal: how many changes it keeps, 500 at first, a number on a line of its sheet. ← and →
// step it by tens; digits typed show in place of it and Enter keeps them, a number outside 10 to
// 10 000 going to the nearest bound; Esc drops what was typed. A number kept drops the oldest
// records at once and goes to the file by itself. What is being typed stays while other options
// change.
TRIAL("Options: how many changes the journal keeps") {
    Desk desk;
    Scene scene{{.screen = {120, 34}}};
    Shown shown{desk, scene, twa::trial::settings_of(desk)};

    for (int one = 0; one < 15; ++one)
        shown.screen->journal().note(twa::Journal::Act::make, {twa::Operation::Trace{twa::Operation::Deed::made, {}, Path{"/home/new" + std::to_string(one)}, {}, {}, {}}});

    shown.screen->show_options(OptionsPart::journal);
    settle(desk, scene);
    shown.view().focus_in();
    settle(desk, scene);

    twa::OptionSheet& sheet = *shown.view().sheets().front();
    const auto typed = [&](std::string_view digits) {
        for (const char one : digits) scene.press(Key{static_cast<char32_t>(one)});

        settle(desk, scene);
    };

    SAME(sheet.lines().front().value, std::string{"500"});
    SAME(shown.document.focused(), static_cast<tal::Node*>(&sheet));
    OUGHT(scene.where("500 " + std::string{"›"}).has_value());

    scene.press(Key{Code::left});
    settle(desk, scene);

    SAME(shown.screen->options().journal_most(), 490);

    scene.press(Key{Code::right});
    scene.press(Key{Code::right});
    settle(desk, scene);

    SAME(shown.screen->options().journal_most(), 510);

    typed("33");

    SAME(sheet.typing(), std::string{"33"});
    OUGHT(scene.where("33_").has_value());

    scene.press(Key{Code::escape});
    settle(desk, scene);

    SAME(sheet.typing(), std::string{});
    SAME(shown.document.focused(), static_cast<tal::Node*>(&sheet));
    SAME(shown.screen->options().journal_most(), 510);

    typed("12");
    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(shown.screen->options().journal_most(), 12);
    SAME(shown.screen->journal().records().size(), std::size_t{12});
    SAME(shown.screen->journal().most(), std::size_t{12});
    UNTIL(desk.loop, settings_text(desk).find(R"("most": 12)") != std::string::npos);

    typed("33");
    shown.screen->options().set_filtering(twa::Filtering{twa::Matching::mask});
    settle(desk, scene);

    SAME(sheet.typing(), std::string{"33"});

    scene.press(Key{Code::escape});
    typed("5");
    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(shown.screen->options().journal_most(), 10);

    typed("10001");
    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(shown.screen->options().journal_most(), 10000);
}

// The reading of the disk: how many entries the recognition of a folder of a library reads at
// once, 4 on this computer and 8 on the network at first, two numbers of a sheet; a number outside
// 1 to 32 goes to the nearest bound; one kept goes to the file and to the folder cards at once.
// Down goes to the line of the network, Up back.
TRIAL("Options: how many entries the recognition reads at once") {
    Desk desk;
    Scene scene{{.screen = {120, 34}}};
    Shown shown{desk, scene, twa::trial::settings_of(desk)};
    twa::Options& options = shown.screen->options();
    auto& home = dynamic_cast<twa::FolderCard&>(*shown.screen->workspace().active()->card());

    SAME(home.at_once(), (twa::Reads{4, 8}));

    shown.screen->show_options(OptionsPart::reading);
    settle(desk, scene);
    shown.view().focus_in();
    settle(desk, scene);

    twa::OptionSheet& sheet = *shown.view().sheets().front();

    SAME(sheet.lines().at(0).value, std::string{"4"});
    SAME(sheet.lines().at(1).value, std::string{"8"});
    SAME(shown.document.focused(), static_cast<tal::Node*>(&sheet));

    scene.press(Key{U'0'});
    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(options.reads(false), 1);

    scene.press(Key{U'6'});
    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(options.reads(false), 6);
    SAME(home.at_once(), (twa::Reads{6, 8}));

    scene.press(Key{Code::down});
    settle(desk, scene);

    SAME(*sheet.current, std::size_t{1});

    scene.press(Key{U'1'});
    scene.press(Key{U'6'});
    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(options.reads(true), 16);
    SAME(home.at_once(), (twa::Reads{6, 16}));
    UNTIL(desk.loop, settings_text(desk).find(R"("network": 16)") != std::string::npos && settings_text(desk).find(R"("local": 6)") != std::string::npos);

    scene.press(Key{U'4'});
    scene.press(Key{U'0'});
    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(options.reads(true), 32);

    scene.press(Key{Code::right});
    settle(desk, scene);

    SAME(options.reads(true), 32);

    scene.press(Key{Code::up});
    settle(desk, scene);

    SAME(*sheet.current, std::size_t{0});
}

// The options change only what differs: the same options of filtering, and taking away a rule
// there is not, tell nothing; a key given as the built-in one leaves nothing in the file; the
// journal's number stays within its bounds, given or read.
TRIAL("Options: the same options tell nothing, the built-in ones leave nothing") {
    Desk desk;
    twa::Options options{twa::trial::settings_of(desk)};
    int told = 0;
    const tal::Hook hook = options.on<twa::OptionsAltered>([&told](twa::OptionsAltered&) { ++told; });

    options.set_filtering(twa::Filtering{});

    SAME(told, 0);

    options.set_filtering(twa::Filtering{twa::Matching::mask});
    options.set_filtering(twa::Filtering{twa::Matching::mask});

    SAME(told, 1);

    options.unrule("png");

    SAME(told, 1);

    options.set_key("rename", Key{Code::f2});
    options.set_journal_most(3);

    SAME(options.journal_most(), twa::fewest_kept);
    OUGHT(twa::trial::keep_settings(desk, options.settings()).find(R"("most": 10)") != std::string::npos);
    SAME(twa::Options{twa::trial::settings_of(desk, R"({"journal": {"most": 3}})")}.journal_most(), twa::fewest_kept);
    SAME(twa::Options{twa::trial::settings_of(desk, R"({"journal": {"most": 99999}})")}.journal_most(), twa::most_kept);

    options.set_journal_most(20000);

    SAME(options.journal_most(), twa::most_kept);

    options.set_journal_most(500);

    const std::string file = twa::trial::keep_settings(desk, options.settings());

    OUGHT(file.find("rename") == std::string::npos);
    OUGHT(file.find("journal") == std::string::npos);
}

namespace {

// The classes of the screen as a sheet matches them.
const std::vector<std::vector<std::string>> screen_line{{"window", "screen"}};

// The classes of the active pane, which a thumbnail frames first.
const std::vector<std::vector<std::string>> pane_line{{"pane"}, {"workspace"}, {"window", "screen"}};

// The look `sheet` gives the classes `line` in the states `states`, in full color.
tal::Look look_in(const tal::StyleSheet& sheet, const std::vector<std::vector<std::string>>& line, tal::States states = {}) {
    return sheet.style(tal::Selection{line, states, {}}, tal::Colors::rgb).look;
}

}

// F8 opens the look, the cursor on the skin chosen (zmierzch), each skin a thumbnail in its own
// colors. The cursor on another skin shows it on the whole screen without keeping it; Esc gives the
// trial up. Enter, a click or Space chooses a skin, which goes to the file, and zmierzch again
// leaves the file without it.
TRIAL("Options: the skins as thumbnails, tried on the whole screen and chosen") {
    Desk desk;
    Scene scene{{.screen = {120, 40}}};
    Shown shown{desk, scene, twa::trial::settings_of(desk, "{}")};
    twa::Options& options = shown.screen->options();
    const twa::Skins& skins = options.skins();
    const auto ground = [&shown] { return look_in(shown.document.sheet(), screen_line).paper; };
    const auto ground_of = [&skins](std::string_view name) { return look_in(skins.named(name).sheet, screen_line).paper; };

    SAME(skins.all().size(), std::size_t{10});
    OUGHT(ground_of("zmierzch") != ground_of("papier") && ground_of("papier") != ground_of("default"));
    SAME(ground(), ground_of("zmierzch"));

    scene.press(Key{Code::f8});
    settle(desk, scene);

    OptionsView& view = shown.view();

    SAME(shown.document.focused(), static_cast<tal::Node*>(view.tiles()));
    SAME(*view.tiles()->at, std::size_t{0});
    OUGHT(scene.where("◉ zmierzch").has_value());

    const std::optional<tal::Spot> caption = scene.where("○ default");

    OUGHT(caption.has_value() && scene.where(twa::said::options::from_mc()).has_value());

    if (caption) {
        const tal::Look corner = scene.at({caption->x, caption->y - 7}).look;

        SAME(corner.ink, look_in(skins.named("default").sheet, pane_line, {tal::State::current}).ink);
        OUGHT(corner.ink != look_in(skins.named("zmierzch").sheet, pane_line, {tal::State::current}).ink);
    }

    scene.press(Key{Code::right});
    settle(desk, scene);

    SAME(options.tried(), std::optional<std::string>{"papier"});
    SAME(ground(), ground_of("papier"));
    SAME(options.skin(), std::string{"zmierzch"});

    scene.press(Key{Code::right});
    settle(desk, scene);

    SAME(ground(), ground_of("default"));

    scene.press(Key{Code::escape});
    settle(desk, scene);

    SAME(shown.document.focused(), static_cast<tal::Node*>(&view.parts()));
    SAME(options.tried(), std::nullopt);
    SAME(ground(), ground_of("zmierzch"));
    SAME(*view.tiles()->at, std::size_t{0});
    OUGHT(settings_text(desk).find("skin") == std::string::npos);

    scene.press(Key{Code::enter});
    scene.press(Key{Code::right});
    scene.press(Key{Code::right});
    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(options.skin(), std::string{"default"});
    SAME(options.tried(), std::nullopt);
    SAME(ground(), ground_of("default"));
    OUGHT(scene.where("◉ default").has_value());
    OUGHT(settings_text(desk).find(R"("skin": "default")") != std::string::npos);

    if (const std::optional<tal::Spot> papier = scene.where("○ papier")) scene.click(*papier);

    settle(desk, scene);

    SAME(options.skin(), std::string{"papier"});
    SAME(ground(), ground_of("papier"));
    SAME(*view.tiles()->at, std::size_t{1});

    scene.press(Key{Code::right});
    scene.press(Key{Code::left});
    settle(desk, scene);

    SAME(options.tried(), std::nullopt);

    scene.press(Key{Code::left});
    settle(desk, scene);

    SAME(options.tried(), std::optional<std::string>{"zmierzch"});

    scene.press(*Key::from_string("Space"));
    settle(desk, scene);

    SAME(options.skin(), std::string{"zmierzch"});
    SAME(ground(), ground_of("zmierzch"));
    OUGHT(settings_text(desk).find("skin") == std::string::npos);

    options.set_skin("gotar");

    SAME(ground(), ground_of("gotar"));

    scene.press(Key{Code::escape});
    scene.press(Key{Code::down});
    scene.press(Key{Code::up});
    settle(desk, scene);

    SAME(*shown.view().tiles()->at, std::size_t{4});

    options.set_skin("no such skin");

    SAME(options.shown_skin().name, std::string{"zmierzch"});
    SAME(ground(), ground_of("zmierzch"));
}

// The tiles in rows as many as fit: the arrows move along a row and down and up by rows, staying
// at the ends; the rows scroll to keep the cursor's in sight, and with the wheel, the cursor
// staying, the bar beside them showing where; a caption too long is cut with "…".
// The layouts are numbered; a click on one moves the cursor there and hides it, its panes shaded
// and its caption faded.
TRIAL("Options: tiles move by rows, scroll and cut their captions") {
    Desk desk;
    Scene scene{{.screen = {120, 28}}};
    Shown shown{desk, scene};

    scene.press(Key{Code::f8});
    settle(desk, scene);

    twa::Tiles& tiles = *shown.view().tiles();
    const std::size_t across = tiles.across();

    OUGHT(across > 1 && across < 10);
    OUGHT(scene.where("◉ zmierzch").has_value());

    scene.press(Key{Code::down});
    SAME(*tiles.at, across);
    scene.press(Key{Code::down});
    scene.press(Key{Code::down});
    scene.press(Key{Code::down});
    SAME(*tiles.at, 9 / across * across);

    for (int step = 0; step < 12; ++step) scene.press(Key{Code::right});

    SAME(*tiles.at, std::size_t{9});

    settle(desk, scene);

    OUGHT(!scene.where("◉ zmierzch").has_value());
    OUGHT(scene.where("○ xoria256").has_value());

    scene.press(Key{Code::up});
    scene.press(Key{Code::up});
    scene.press(Key{Code::up});
    scene.press(Key{Code::up});
    settle(desk, scene);

    SAME(*tiles.at, 9 % across);
    OUGHT(scene.where("◉ zmierzch").has_value());
    OUGHT(tiles.extent() > tiles.window());
    SAME(tiles.top(), std::size_t{0});

    const tal::Spot inside = tiles.local({0, 0}).value_or(tal::Spot{});
    const tal::Area box{{-inside.x, -inside.y}, tiles.area().size};
    const auto bar = [&scene, &box](int y) { return scene.at({box.at.x + box.size.wide + 1, box.at.y + y}).cluster; };

    SAME(bar(0), std::string{"█"});
    SAME(bar(box.size.high - 1), std::string{"│"});

    scene.wheel(*scene.where("◉ zmierzch"), -1);
    settle(desk, scene);

    SAME(tiles.top(), std::size_t{1});
    SAME(*tiles.at, 9 % across);
    OUGHT(!scene.where("◉ zmierzch").has_value());
    SAME(bar(0), std::string{"│"});

    scene.wheel(tal::Spot{box.at.x + 2, box.at.y + 2}, 1);
    settle(desk, scene);

    SAME(tiles.top(), std::size_t{0});
    OUGHT(scene.where("◉ zmierzch").has_value());

    scene.press(Key{Code::escape});
    shown.screen->show_options(OptionsPart::layouts);
    settle(desk, scene);

    twa::Options& options = shown.screen->options();
    twa::Tiles& layouts = *shown.view().tiles();
    const std::optional<tal::Spot> cut = scene.where("■ " + twa::named_layout("rows2").substr(0, 5));

    OUGHT(scene.where(twa::named_layout("one")).has_value());
    OUGHT(scene.where("┌ 6 ─").has_value());
    OUGHT(!scene.where(twa::named_layout("rows2")).has_value());
    OUGHT(cut.has_value() && scene.at({cut->x + 19, cut->y}).cluster == "…");
    OUGHT(!scene.where("░").has_value());

    const std::optional<tal::Spot> three = scene.where("■ " + twa::named_layout("cols3"));

    OUGHT(three.has_value());

    if (three) scene.click(*three);

    settle(desk, scene);

    SAME(*layouts.at, std::size_t{5});
    SAME(options.offered().size(), std::size_t{7});
    OUGHT(scene.where("░").has_value());

    layouts.at = 0;
    settle(desk, scene);

    // The wheel shows the row of the layout hidden, the cursor staying on the first.
    if (const std::optional<tal::Spot> first = scene.where(twa::named_layout("one"))) scene.wheel(*first, -1);

    settle(desk, scene);

    const std::optional<tal::Spot> hidden = scene.where("□ " + twa::named_layout("cols3"));
    const std::optional<tal::Spot> offered = scene.where("■ " + twa::named_layout("grid4"));

    OUGHT(hidden.has_value() && offered.has_value());

    if (hidden && offered) OUGHT(scene.at(*hidden).look.ink != scene.at(*offered).look.ink);
}

// The layouts carried with the mouse: pressed on one and moved onto another place, the others move
// over and the one carried is drawn there; the release keeps the new order in the settings and the
// cursor goes with it, and the click it ends in offers or hides nothing. Esc while carrying puts it
// back.
TRIAL("Options: the layouts carried with the mouse to another place, Esc puts one back") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};
    Shown shown{desk, scene, twa::trial::settings_of(desk)};

    shown.screen->show_options(OptionsPart::layouts);
    settle(desk, scene);

    twa::Options& options = shown.screen->options();
    twa::Tiles& layouts = *shown.view().tiles();
    const auto ids = [&options] {
        std::vector<std::string> made;

        for (const twa::LayoutOption& one : options.layouts()) made.push_back(one.id);

        return made;
    };
    const std::vector<std::string> before = ids();
    const auto centre = [&layouts](std::size_t which) {
        const tal::Spot inside = layouts.local({0, 0}).value_or(tal::Spot{});
        const tal::Area box = layouts.tile(which);

        return tal::Spot{box.at.x - inside.x + box.size.wide / 2, box.at.y - inside.y + box.size.high / 2};
    };

    shown.document.mouse(tal::Press::down, tal::MouseButton::left, centre(0));
    shown.document.mouse(tal::Press::move, tal::MouseButton::left, centre(1));
    shown.document.mouse(tal::Press::move, tal::MouseButton::left, centre(2));
    settle(desk, scene);

    const std::optional<tal::Spot> carried = scene.where("╔ 3 ═");
    const std::optional<tal::Spot> first = scene.where("┌ 1 ─");

    OUGHT(carried.has_value() && first.has_value());
    OUGHT(carried && scene.where(twa::named_layout(before.at(0))) && scene.where(twa::named_layout(before.at(0)))->x > carried->x - 2);
    SAME(ids(), before);

    shown.document.mouse(tal::Press::up, tal::MouseButton::left, centre(2));
    shown.document.mouse(tal::Press::click, tal::MouseButton::left, centre(2));
    settle(desk, scene);

    const std::vector<std::string> after = ids();

    SAME(after.at(2), before.at(0));
    SAME(after.at(0), before.at(1));
    SAME(after.at(1), before.at(2));
    SAME(*layouts.at, std::size_t{2});
    SAME(options.offered().size(), before.size());
    OUGHT(twa::trial::keep_settings(desk, options.settings()).find(after.at(0)) < twa::trial::keep_settings(desk, options.settings()).find(after.at(2)));

    shown.document.mouse(tal::Press::down, tal::MouseButton::left, centre(2));
    shown.document.mouse(tal::Press::move, tal::MouseButton::left, centre(0));
    scene.press(Key{Code::escape});
    shown.document.mouse(tal::Press::up, tal::MouseButton::left, centre(0));
    settle(desk, scene);

    SAME(ids(), after);
    OUGHT(shown.screen->workspace().active()->card()->kind() == "options");
}

// The person's skins in the folder: one of a new name after twa's, one of a name twa has in its
// place, files that are no skins (not JSON, no sheet, a sheet that does not read, where it comes
// from that is no text, more than a skin holds) said and left out, other files and folders passed
// over; no folder, no skins of the person. The screen says the broken ones at the start.
TRIAL("Options: the person's skins beside twa's, broken ones said") {
    Desk desk;
    const std::string sheet = R"({"rules": [{"select": "window.screen", "style": {"paper": "#102030"}}]})";

    for (const char* folder : {"/settings", "/settings/twa", "/settings/twa/skins", "/settings/twa/skins/folder.json"}) tal::wait(desk.loop, desk.memory->make(Path{folder}));

    const auto put = [&desk](std::string_view name, const std::string& text) { tal::wait(desk.loop, desk.memory->write(Path{"/settings/twa/skins"} / std::string{name}, tal::bytes(text))); };

    put("mine.json", R"({"from": "own", "sheet": )" + sheet + "}");
    put("papier.json", R"({"sheet": )" + sheet + "}");
    put("broken.json", "{");
    put("bare.json", R"({"from": "own"})");
    put("wrong.json", R"({"sheet": {"rules": 3}})");
    put("number.json", R"({"from": 3, "sheet": )" + sheet + "}");
    put("more.json", R"({"sheet": )" + sheet + R"(, "name": "x"})");
    put("list.json", "[]");
    put("notes.txt", "x");
    put(".json", R"({"sheet": )" + sheet + "}");

    auto skins = std::make_shared<twa::Skins>();

    tal::wait(desk.loop, skins->read(tal::Port<tal::fs::Files>{desk.memory}, Path{"/settings/twa/skins"}));

    SAME(skins->all().size(), std::size_t{11});
    SAME(skins->all()[1].name, std::string{"papier"});
    SAME(skins->all().back().name, std::string{"mine"});
    SAME(skins->all().back().from, std::string{"own"});
    const std::optional<tal::Color> paper{tal::Color{0x10, 0x20, 0x30}};

    SAME(look_in(skins->named("papier").sheet, screen_line).paper, paper);
    SAME(skins->troubles().size(), std::size_t{6});

    std::vector<std::string> files;

    for (const twa::SkinTrouble& one : skins->troubles()) files.push_back(one.file);

    SAME(files, (std::vector<std::string>{"bare.json", "broken.json", "list.json", "more.json", "number.json", "wrong.json"}));

    twa::Skins none;

    tal::wait(desk.loop, none.read(tal::Port<tal::fs::Files>{desk.memory}, Path{"/nowhere"}));

    SAME(none.all().size(), std::size_t{10});
    OUGHT(none.troubles().empty());

    Scene scene{{.screen = {120, 34}}};
    tal::Document document{scene.time()};
    auto screen = std::make_shared<Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                           tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"}, std::nullopt, nullptr, skins);

    SAME(screen->notices().size(), std::size_t{6});
    SAME(screen->notices().front(), twa::said::skins::broken("bare.json", skins->troubles().front().why));
    SAME(screen->options().skins().all().size(), std::size_t{11});
}

// The language: "System" with the language it speaks now, then the languages twa carries, each in
// its own. Choosing one speaks it at once, without a restart: the commands, the main menu, the
// card of the options made again on the language, the focus still in its list; the choice goes to
// the file, and "System" again leaves the file without it. Two choices one after another leave the
// last one spoken.
TRIAL("Options: the language chosen is spoken at once") {
    Desk desk;
    Scene scene{{.screen = {120, 34}}};
    Shown shown{desk, scene, twa::trial::settings_of(desk, "{}")};
    twa::Options& options = shown.screen->options();
    const std::string quit = twa::said::commands::quit();
    const std::string file = twa::said::mainmenu::file();
    std::string system;

    for (const tal::Spoken& one : twa::carried_languages())
        if (one.code == twa::system_language()) system = one.name;

    shown.screen->show_options(OptionsPart::language);
    settle(desk, scene);

    SAME(shown.document.focused(), static_cast<tal::Node*>(shown.view().list()));
    SAME(shown.cell(0), twa::said::options::system(system));
    SAME(shown.cell(0, 1), std::string{"◉"});
    SAME(shown.cell(1), std::string{"English"});
    SAME(shown.cell(1, 1), std::string{"○"});
    SAME(shown.cell(2), std::string{"Polski"});
    SAME(shown.cell(2, 1), std::string{"○"});

    scene.press(Key{Code::down});
    scene.press(Key{Code::down});
    scene.press(*Key::from_string("Space"));
    settle(desk, scene);
    UNTIL(desk.loop, twa::said::dictionary().code() == "pl-PL");
    settle(desk, scene);

    SAME(options.language(), std::string{"pl-PL"});
    OUGHT(scene.row(0).find(file) == std::string::npos);
    SAME(twa::said::dictionary().code(), std::string{"pl-PL"});
    OUGHT(settings_text(desk).find(R"("spoken": "pl-PL")") != std::string::npos);
    OUGHT(shown.screen->commands().find("quit")->text() != quit);
    SAME(shown.screen->commands().find("quit")->text(), twa::said::commands::quit());
    OUGHT(scene.where(twa::said::mainmenu::file()).has_value());
    OUGHT(scene.where(twa::said::options::title()).has_value());
    OUGHT(scene.where(twa::said::options::look()).has_value());
    OUGHT(shown.card().part() == OptionsPart::language);
    SAME(shown.document.focused(), static_cast<tal::Node*>(shown.view().list()));
    SAME(*shown.view().list()->current, std::size_t{2});
    SAME(shown.cell(2, 1), std::string{"◉"});

    scene.press(Key{Code::up});
    scene.press(Key{Code::up});
    scene.press(Key{Code::enter});
    settle(desk, scene);
    UNTIL(desk.loop, twa::said::dictionary().code() == twa::system_language());
    settle(desk, scene);

    SAME(options.language(), std::string{"auto"});
    SAME(twa::said::dictionary().code(), twa::system_language());

    if (const std::optional<tal::text::Language> spoken = tal::text::proposed()) OUGHT(tal::text::current() == *spoken);
    OUGHT(settings_text(desk).find("spoken") == std::string::npos);

    if (const std::optional<tal::Spot> english = scene.where("English ")) scene.click(*english);

    settle(desk, scene);
    UNTIL(desk.loop, twa::said::dictionary().code() == "en-US");
    settle(desk, scene);

    SAME(options.language(), std::string{"en-US"});
    SAME(twa::said::dictionary().code(), std::string{"en-US"});
    SAME(shown.screen->commands().find("quit")->text(), quit);
    OUGHT(scene.where(file).has_value());

    options.set_language("pl-PL");
    (void)desk.loop.turn();
    options.set_language("en-US");
    settle(desk, scene);
    UNTIL(desk.loop, !shown.screen->speaking());
    settle(desk, scene);

    SAME(twa::said::dictionary().code(), std::string{"en-US"});
    SAME(shown.screen->commands().find("quit")->text(), quit);
}

namespace {

// The sheet `at` of the part shown.
twa::OptionSheet& sheet_of(const Shown& shown, std::size_t at) { return *shown.view().sheets().at(at); }

// Chooses the line `row` of the sheet `at` of the part shown, by Space (or by `key`).
void pick(Shown& shown, Desk& desk, Scene& scene, std::size_t at, std::size_t row, Key key = *Key::from_string("Space")) {
    twa::OptionSheet& sheet = sheet_of(shown, at);

    sheet.focus();
    sheet.current = row;
    scene.press(key);
    settle(desk, scene);
}

// The texts of the column `column` of the rows of `card` without "..".
std::vector<std::string> column_of(const twa::FolderCard& card, std::size_t column) {
    const std::shared_ptr<tal::Model> rows = card.rows();
    std::vector<std::string> made;

    for (std::size_t row = 0; row < rows->rows(); ++row)
        if (rows->entry(row, 0).text != twa::said::folder::up()) made.push_back(rows->entry(row, column).text);

    return made;
}

}

// The panes and cards: groups of choices, one of a group picked and others on and off; what twa
// brings back at the start is one of them, kept in the settings. Hidden files go and come back in
// the cards at once, by the choice and by the command; the columns follow, the size in bytes
// grouped, the day of birth and the rights; a new card starts as chosen, in the order chosen;
// folders first or among the files in the cards already open. The file keeps only what differs from
// the built-in values.
TRIAL("Options: panes and cards chosen, the folder cards following at once") {
    Desk desk;
    Scene scene{{.screen = {120, 34}}};

    desk.make_folder("/home/B");
    desk.write_file("/home/a.txt", std::string(1500, 'a'));
    desk.write_file("/home/c.txt", "c");
    desk.write_file("/home/secret.txt", "s");
    tal::wait(desk.loop, desk.memory->change(Path{"/home/secret.txt"}, {tal::fs::Attributes{true, false, false, false}, {}, {}}));

    Shown shown{desk, scene, twa::trial::settings_of(desk, "{}")};
    twa::Options& options = shown.screen->options();
    auto& home = dynamic_cast<twa::FolderCard&>(*shown.screen->workspace().active()->card());

    SAME(column_of(home, 0), (std::vector<std::string>{"B", "a.txt", "c.txt", "secret.txt"}));

    shown.screen->show_options(OptionsPart::panes);
    settle(desk, scene);

    OUGHT(scene.where(twa::said::options::choices::restored()).has_value());
    OUGHT(sheet_of(shown, 0).lines().at(0).on);
    OUGHT(scene.where(twa::said::options::choices::restored_all()).has_value());

    pick(shown, desk, scene, 0, 1);

    OUGHT(options.restored() == twa::Restored::folders);
    OUGHT(settings_text(desk).find(R"("restored": "folders")") != std::string::npos);

    pick(shown, desk, scene, 0, 2);

    OUGHT(options.restored() == twa::Restored::none);

    pick(shown, desk, scene, 0, 0);

    OUGHT(options.restored() == twa::Restored::all);
    OUGHT(scene.where(twa::said::options::choices::card()).has_value());
    OUGHT(sheet_of(shown, 1).lines().at(0).on);
    SAME(sheet_of(shown, 2).lines().at(0).name, twa::said::options::choices::hidden());
    OUGHT(sheet_of(shown, 2).lines().at(0).on);
    OUGHT(scene.where(twa::said::options::choices::hidden_key("Alt+.")).has_value());

    pick(shown, desk, scene, 2, 0);

    SAME(column_of(home, 0), (std::vector<std::string>{"B", "a.txt", "c.txt"}));
    SAME(home.total(), std::size_t{3});
    OUGHT(!sheet_of(shown, 2).lines().at(0).on);
    OUGHT(settings_text(desk).find(R"("hidden": false)") != std::string::npos);

    shown.screen->commands().find("hidden")->run();
    settle(desk, scene);

    SAME(column_of(home, 0).size(), std::size_t{4});
    OUGHT(settings_text(desk).find("hidden") == std::string::npos);

    pick(shown, desk, scene, 2, 4);
    pick(shown, desk, scene, 2, 5);
    pick(shown, desk, scene, 2, 1);

    SAME(column_of(home, 1)[1], tal::text::number(1500, 0));
    SAME(column_of(home, 3)[1], tal::text::date(*tal::wait(desk.loop, desk.memory->look(Path{"/home/a.txt"})).value().created, tal::text::Style::date));
    SAME(column_of(home, 4)[1], std::string{"rw-r--r--"});

    pick(shown, desk, scene, 2, 2);
    pick(shown, desk, scene, 2, 1, Key{Code::left});

    SAME(column_of(home, 1)[1], tal::text::date(tal::wait(desk.loop, desk.memory->look(Path{"/home/a.txt"})).value().modified, tal::text::Style::date));
    OUGHT(settings_text(desk).find(R"("created")") != std::string::npos);
    OUGHT(settings_text(desk).find(R"("size")") == std::string::npos);

    pick(shown, desk, scene, 1, 5);

    SAME(column_of(home, 0), (std::vector<std::string>{"a.txt", "B", "c.txt", "secret.txt"}));

    pick(shown, desk, scene, 1, 3, Key{Code::right});
    pick(shown, desk, scene, 1, 4);
    pick(shown, desk, scene, 1, 2);

    OUGHT(options.sorting() == (twa::Sorting{twa::Order::size, true}));
    OUGHT(options.card_start() == twa::CardStart::computer);

    shown.screen->commands().find("card-new")->run();
    settle(desk, scene);

    auto* made = dynamic_cast<twa::FolderCard*>(shown.screen->workspace().active()->card());

    OUGHT(made != nullptr && made->computer() && made->sorting() == (twa::Sorting{twa::Order::size, true}));

    shown.screen->commands().find("card-close")->run();
    shown.screen->show_options(OptionsPart::panes);
    settle(desk, scene);
    pick(shown, desk, scene, 1, 1);
    shown.screen->commands().find("card-new")->run();
    settle(desk, scene);

    made = dynamic_cast<twa::FolderCard*>(shown.screen->workspace().active()->card());

    OUGHT(made != nullptr && made->folder() == Path{"/home"});
    if (made != nullptr) SAME(column_of(*made, 0), (std::vector<std::string>{"a.txt", "secret.txt", "c.txt", "B"}));

    const std::vector<std::pair<std::size_t, std::size_t>> back{{1, 0}, {2, 2}, {2, 4}, {2, 5}, {1, 4}, {1, 5}};

    for (const auto& [at, row] : back) {
        shown.screen->show_options(OptionsPart::panes);
        settle(desk, scene);
        pick(shown, desk, scene, at, row);
    }

    pick(shown, desk, scene, 1, 3, Key{Code::left});

    OUGHT(settings_text(desk).find("cards") == std::string::npos);
}

// The trash and erasing: Del asks when chosen, Shift+Del erases unasked when chosen; where there is
// no trash, the operation asks, skips or erases as chosen.
TRIAL("Options: the trash and erasing ask or not, and a place without a trash") {
    Desk desk;
    Scene scene{{.screen = {120, 34}}};

    for (const char* name : {"a.txt", "b.txt", "c.txt", "d.txt", "e.txt"}) desk.write_file(std::string{"/home/"} + name, "x");

    Shown shown{desk, scene, twa::trial::settings_of(desk, "{}"), desk.slow};
    twa::Options& options = shown.screen->options();
    auto& home = dynamic_cast<twa::FolderCard&>(*shown.screen->workspace().active()->card());
    const auto there = [&desk](const char* name) { return tal::wait(desk.loop, desk.memory->look(Path{"/home"} / name)).has_value(); };
    const auto pressed = [&](const char* name, Key key) {
        home.point(name);
        scene.press(key);
        settle(desk, scene);
    };

    options.set_trash_asks(true);
    pressed("a.txt", Key{Code::remove});

    OUGHT(scene.where(twa::said::forms::trash_title()).has_value());
    OUGHT(there("a.txt"));

    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(there("a.txt"));

    pressed("a.txt", Key{Code::remove});
    scene.press(Key{Code::tab, Mods{.shift = true}});
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(!there("a.txt"));

    options.set_trash_asks(false);
    options.erase_asks(false);
    pressed("b.txt", Key{Code::remove, Mods{.shift = true}});

    OUGHT(!there("b.txt"));
    OUGHT(!scene.where(twa::said::forms::erase_title()).has_value());

    desk.slow->trashless = true;
    options.set_trashless(twa::Trashless::skip);
    pressed("c.txt", Key{Code::remove});

    OUGHT(there("c.txt"));
    OUGHT(!scene.where(twa::said::forms::trashless()).has_value());
    SAME(shown.screen->operations().all().back()->skipped().size(), std::size_t{1});

    options.set_trashless(twa::Trashless::erase);
    pressed("d.txt", Key{Code::remove});

    OUGHT(!there("d.txt"));

    options.set_trashless(twa::Trashless::ask);
    pressed("e.txt", Key{Code::remove});

    OUGHT(scene.where(twa::said::forms::trashless()).has_value());

    scene.press(Key{Code::escape});
    settle(desk, scene);
    desk.slow->trashless = false;

    shown.screen->show_options(OptionsPart::removing);
    settle(desk, scene);

    OUGHT(!sheet_of(shown, 0).lines().at(0).on);
    OUGHT(!sheet_of(shown, 0).lines().at(1).on);
    OUGHT(sheet_of(shown, 1).lines().at(0).on);
    SAME(sheet_of(shown, 0).lines().at(0).name, twa::said::options::choices::trash("Del") + " · " + twa::said::options::choices::trash_asks());
    OUGHT(scene.where("□").has_value());

    pick(shown, desk, scene, 0, 0);

    OUGHT(settings_text(desk).find(R"("trash_asks": true)") != std::string::npos);

    pick(shown, desk, scene, 0, 1);
    pick(shown, desk, scene, 1, 2);

    OUGHT(options.trash_asks() && options.erase_asks());
    OUGHT(options.trashless() == twa::Trashless::erase);
    OUGHT(settings_text(desk).find(R"("trashless": "erase")") != std::string::npos);
    OUGHT(settings_text(desk).find("erase_asks") == std::string::npos);
}

// Settings twa does not know give the first choice; a new card, the first one and one opened in
// another pane, starts in the order chosen; a system file hides with the hidden ones; the columns
// shown go in their order, the title of the attributes, which do not sort, does nothing when
// clicked; the main menu
// checks hidden files while they show; a choice takes a click, and the key named in a note follows
// the key of its command.
TRIAL("Options: cards in the order chosen, columns, the menu, clicks and settings twa does not know") {
    Desk desk;
    Scene scene{{.screen = {120, 34}}};

    desk.make_folder("/home/B");
    desk.write_file("/home/a.txt", "aa");
    desk.write_file("/home/c.txt", "c");
    desk.write_file("/home/system.txt", "s");
    tal::wait(desk.loop, desk.memory->change(Path{"/home/system.txt"}, {tal::fs::Attributes{false, false, true, false}, {}, {}}));

    Shown shown{desk, scene,
                twa::trial::settings_of(desk, R"({"cards": {"start": "nowhere", "order": "size", "down": true, "hidden": false, "columns": ["size", "attributes", "x"]}})")};
    twa::Options& options = shown.screen->options();
    twa::Workspace& space = shown.screen->workspace();
    auto& home = dynamic_cast<twa::FolderCard&>(*space.active()->card());
    const twa::Sorting by_size{twa::Order::size, true};

    OUGHT(options.card_start() == twa::CardStart::current);
    OUGHT(home.sorting() == by_size);
    SAME(column_of(home, 0), (std::vector<std::string>{"B", "a.txt", "c.txt"}));
    SAME(column_of(home, 2)[1], std::string{"rw-r--r--"});
    OUGHT(!scene.where(twa::said::folder::created()).has_value());

    twa::Listing listing = options.listing();

    listing.columns.created = true;
    options.set_listing(listing);
    settle(desk, scene);

    const std::optional<tal::Spot> attributes = scene.where(twa::said::folder::attributes());

    OUGHT(scene.where(twa::said::folder::created()).has_value());
    OUGHT(attributes.has_value());

    if (attributes) scene.click(*attributes);

    settle(desk, scene);

    OUGHT(home.sorting() == by_size);

    shown.screen->commands().find("menu")->run();
    scene.press(Key{Code::escape});

    OUGHT(shown.screen->menu().position("hidden")->checked() == std::optional<bool>{false});

    shown.screen->commands().find("hidden")->run();
    shown.screen->commands().find("menu")->run();
    scene.press(Key{Code::escape});
    settle(desk, scene);

    OUGHT(shown.screen->menu().position("hidden")->checked() == std::optional<bool>{true});

    space.lay("cols2");
    (void)space.add(std::make_shared<twa::FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/home"}), *space.panes()[1]);
    (void)space.focus(1);
    settle(desk, scene);
    home.point("B");
    shown.screen->open_in();
    scene.press(Key{U'2'});
    settle(desk, scene);

    auto* opened = dynamic_cast<twa::FolderCard*>(space.panes()[1]->card());

    OUGHT(opened != nullptr && opened->folder() == Path{"/home/B"} && opened->sorting() == by_size);

    shown.screen->show_options(OptionsPart::panes);
    settle(desk, scene);
    options.set_key("hidden", Key::from_string("Ctrl+B"));
    settle(desk, scene);

    OUGHT(scene.where(twa::said::options::choices::hidden_key("Ctrl+B")).has_value());

    const std::optional<tal::Spot> home_row = scene.where(twa::said::options::choices::card_shows(twa::said::options::choices::start_home()));

    OUGHT(home_row.has_value());

    if (home_row) scene.click(*home_row);

    settle(desk, scene);

    OUGHT(options.card_start() == twa::CardStart::home);
}

// W7b: in every skin the button "Save" of the properties wears the colors of the changes waiting,
// those of the bar turned over and in bold, apart from any other button; under the mouse it is
// underlined.
TRIAL("Options: the button Save of the properties in the colors of the changes, in every skin") {
    const twa::Skins skins;
    const std::vector<std::vector<std::string>> save{{"button", "save"}, {"properties-view"}, {"window", "screen"}};
    const std::vector<std::vector<std::string>> button{{"button"}, {"properties-view"}, {"window", "screen"}};
    const std::vector<std::vector<std::string>> changed{{"label", "bar", "changed"}, {"properties-view"}, {"window", "screen"}};

    SAME(skins.all().size(), std::size_t{10});

    for (const twa::Skin& one : skins.all()) {
        const tal::Look made = look_in(one.sheet, save);

        OUGHT(made.paper == look_in(one.sheet, changed).ink && made.bold && made.paper != look_in(one.sheet, button).paper);
        OUGHT(look_in(one.sheet, save, {tal::State::hover}).under && !made.under);
    }
}

// W8f: in every skin a button is a filled box without brackets; the primary one stands apart in
// the colors of the accent, in a window of an error (and a button of the class "error") in those of
// a wrong field; the focus stands apart from both.
TRIAL("Options: buttons without brackets, the primary one apart, red for an error, in every skin") {
    const twa::Skins skins;
    const std::vector<std::vector<std::string>> plain{{"button"}, {"dialog"}, {"window", "popup"}};
    const std::vector<std::vector<std::string>> primary{{"button", "primary"}, {"dialog"}, {"window", "popup"}};
    const std::vector<std::vector<std::string>> erasing{{"button", "primary"}, {"dialog", "error"}, {"window", "popup"}};
    const std::vector<std::vector<std::string>> danger{{"button", "error"}, {"options"}, {"window", "popup"}};
    const std::vector<std::vector<std::string>> wrong{{"input", "wrong"}, {"dialog"}, {"window", "popup"}};

    for (const twa::Skin& one : skins.all()) {
        for (const char* name : {"button.left", "button.right", "button.primary.left", "button.primary.right"}) {
            SAME(one.sheet.glyph(name, true), std::string_view{});
            SAME(one.sheet.glyph(name, false), std::string_view{});
        }

        const tal::Look made = look_in(one.sheet, plain);
        const tal::Look main = look_in(one.sheet, primary);
        const tal::Look focused = look_in(one.sheet, plain, {tal::State::focus});

        OUGHT(made.paper.has_value() && main.paper != made.paper && main.bold);
        OUGHT(focused.paper != made.paper && focused.paper != main.paper);
        SAME(look_in(one.sheet, primary, {tal::State::focus}).paper, focused.paper);
        SAME(look_in(one.sheet, erasing).paper, look_in(one.sheet, wrong).paper);
        SAME(look_in(one.sheet, danger).paper, look_in(one.sheet, wrong).paper);
        OUGHT(look_in(one.sheet, primary, {tal::State::hover}).under);
    }
}

// W7c: in every skin the head of the album card looks as that of the properties: the title, the
// chips and the chips that stand out.
TRIAL("Options: the head of the album card as that of the properties, in every skin") {
    const twa::Skins skins;

    for (const twa::Skin& one : skins.all())
        for (const std::vector<std::string>& label : std::vector<std::vector<std::string>>{{"label", "title"}, {"label", "chip"}, {"label", "chip", "lit"}}) {
            const tal::Look album = look_in(one.sheet, {label, {"album"}, {"window", "screen"}});
            const tal::Look properties = look_in(one.sheet, {label, {"properties-view"}, {"window", "screen"}});

            OUGHT(album == properties && album != look_in(one.sheet, {label, {"window", "screen"}}));
        }
}

namespace {

// The fields of the lists of the sieve under `from`, in their order: those that go in, junk and
// blocked.
std::vector<tal::Field*> sieve_fields(tal::Node& from) {
    std::vector<tal::Field*> made;
    std::vector<tal::Node*> waiting{&from};

    while (!waiting.empty()) {
        tal::Node* one = waiting.front();

        waiting.erase(waiting.begin());

        if (auto* field = dynamic_cast<tal::Field*>(one); field != nullptr && field->has_class("sieve")) made.push_back(field);

        std::vector<tal::Node*> inside;

        for (tal::Node& child : one->children()) inside.push_back(&child);

        waiting.insert(waiting.begin(), inside.begin(), inside.end());
    }

    return made;
}

// Whether the line named `name` of a sheet of the part shown is on; nothing without one.
std::optional<bool> on_line(const Shown& shown, const std::string& name) {
    for (twa::OptionSheet* one : shown.view().sheets())
        for (const twa::OptionLine& line : one->lines())
            if (line.name == name) return line.on;

    return std::nullopt;
}

}

// W8b. The sieve shows its three lists as the options keep them, each a field in its group. A list
// typed is kept on Enter, read as endings and said back so, and goes to settings.json; one left by
// the focus is kept too. A list the options change shows at once, but not over the one typed.
TRIAL("Options: the lists of the sieve typed in their part") {
    Desk desk;
    Scene scene{{.screen = {120, 60}}};
    Shown shown{desk, scene, twa::trial::settings_of(desk)};
    twa::Options& options = shown.screen->options();

    shown.screen->show_options(OptionsPart::sieve);
    settle(desk, scene);

    const std::vector<tal::Field*> fields = sieve_fields(shown.view());

    SAME(fields.size(), std::size_t{3});

    if (fields.size() != 3) return;

    SAME(*fields[0]->text, twa::endings_said(options.vetting().kept));
    SAME(*fields[1]->text, twa::endings_said(options.vetting().junk));
    SAME(*fields[2]->text, twa::endings_said(options.vetting().blocked));
    OUGHT(scene.where(twa::said::options::sieve::heading()).has_value());

    fields[1]->focus();
    fields[1]->text = std::string{"txt, .NFO ttf"};
    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(options.vetting().junk, (std::vector<std::string>{"txt", "nfo", "ttf"}));
    SAME(*fields[1]->text, std::string{"txt, nfo, ttf"});
    UNTIL(desk.loop, settings_text(desk).find(R"("ttf")") != std::string::npos);

    fields[2]->focus();
    fields[2]->text = std::string{"exe"};
    fields[0]->focus();
    settle(desk, scene);

    SAME(options.vetting().blocked, std::vector<std::string>{"exe"});

    const std::string typed = *fields[0]->text;

    options.set_endings(twa::Lot::kept, {"mkv"});
    settle(desk, scene);

    SAME(*fields[0]->text, typed);

    fields[1]->focus();
    options.set_endings(twa::Lot::kept, {"mkv", "srt"});
    settle(desk, scene);

    SAME(*fields[0]->text, std::string{"mkv, srt"});
}

// W8d. Four switches of what the libraries furnish what comes in with, all on, in two groups: a
// click turns one off, which goes to settings.json, Space on it turns it on again; the options
// changed elsewhere show at once.
TRIAL("Options: what the libraries furnish, switched in their part") {
    Desk desk;
    Scene scene{{.screen = {120, 70}}};
    Shown shown{desk, scene, twa::trial::settings_of(desk)};
    twa::Options& options = shown.screen->options();

    shown.screen->show_options(OptionsPart::furnish);
    settle(desk, scene);

    OUGHT(scene.where(twa::said::options::films_series()).has_value());

    for (const std::string& one : {twa::said::options::furnish::artwork(), twa::said::options::furnish::descriptions(), twa::said::options::furnish::covers(), twa::said::options::furnish::music()})
        OUGHT(on_line(shown, one) == true);

    scene.click(*scene.where(twa::said::options::furnish::covers()));
    settle(desk, scene);

    SAME(options.furnish(), (twa::Furnish{true, true, false, true}));
    OUGHT(on_line(shown, twa::said::options::furnish::covers()) == false);
    UNTIL(desk.loop, settings_text(desk).find(R"("covers": false)") != std::string::npos);

    scene.press(*Key::from_string("Space"));
    settle(desk, scene);

    SAME(options.furnish(), twa::Furnish{});

    options.furnish(twa::Furnish{false, true, false, true});
    settle(desk, scene);

    SAME(options.furnish(), (twa::Furnish{false, true, false, true}));
    OUGHT(on_line(shown, twa::said::options::furnish::artwork()) == false);
}

// W8l. A sheet: a line to a row, its name on the left and its value on the right in the glyphs of
// its kind (on and off, one picked of a group, a value stepped through, a number, a window, a bare
// text). Space and Enter choose a line that can be chosen, ← → step a choice or a number, as does
// a click on the arrows of its value, digits typed show in place of a number and Enter tells them,
// Esc drops them; ↑ on the first line and ↓ on the last tell the sheet is left.
TRIAL("Options: the lines of a sheet, their values and keys") {
    Scene scene{{.screen = {60, 10}}};
    tal::Document document{scene.time()};
    twa::OptionSheet& sheet = document.children().add<twa::OptionSheet>();
    using Kind = twa::OptionLine::Kind;
    std::vector<std::string> told;
    tal::Hooks heard;

    sheet.set_lines({twa::OptionLine{Kind::toggle, "on", {}, true, {}}, twa::OptionLine{Kind::toggle, "off", {}, false, {}}, twa::OptionLine{Kind::pick, "picked", {}, true, {}},
                 twa::OptionLine{Kind::pick, "other", {}, false, {}}, twa::OptionLine{Kind::choice, "order", "by name", false, {}}, twa::OptionLine{Kind::number, "most", "500", false, {}},
                 twa::OptionLine{Kind::action, "key", "kept", false, {}}, twa::OptionLine{Kind::text, "place", "server", false, "hint"}});
    heard.add(sheet.on<twa::LineChosen>([&told](twa::LineChosen& what) { told.push_back("chosen " + std::to_string(what.row)); }));
    heard.add(sheet.on<twa::LineStepped>([&told](twa::LineStepped& what) { told.push_back("stepped " + std::to_string(what.row) + " " + std::to_string(what.by)); }));
    heard.add(sheet.on<twa::LineTyped>([&told](twa::LineTyped& what) { told.push_back("typed " + std::to_string(what.row) + " " + std::to_string(what.value)); }));
    heard.add(sheet.on<twa::SheetLeft>([&told](twa::SheetLeft& what) { told.push_back(what.up ? "left up" : "left down"); }));
    document.set_sheet(twa::Skins{}.named("zmierzch").sheet);
    scene.show(document);
    sheet.focus();
    scene.wait(0ms);

    const auto value = [&sheet](std::size_t row) { return sheet.model().entry(row, 1).text; };

    SAME(value(0), std::string{"■"});
    SAME(value(1), std::string{"□"});
    SAME(value(2), std::string{"◉"});
    SAME(value(3), std::string{"○"});
    SAME(value(4), std::string{"‹ by name ›"});
    SAME(value(5), std::string{"‹ 500 ›"});
    SAME(value(6), std::string{"kept ⏎"});
    SAME(value(7), std::string{"server"});
    SAME(sheet.model().entry(7, 0).part, std::string{"hint"});
    OUGHT(scene.where("on").has_value() && scene.where("‹ by name ›").has_value());

    scene.press(Key{Code::up});
    scene.press(*Key::from_string("Space"));
    scene.press(Key{Code::down});
    scene.press(Key{Code::enter});

    SAME(told, (std::vector<std::string>{"left up", "chosen 0", "chosen 1"}));

    told.clear();
    sheet.current = 4;
    scene.press(Key{Code::left});
    scene.press(*Key::from_string("Space"));
    sheet.current = 5;
    scene.press(Key{Code::right});
    scene.press(*Key::from_string("Space"));
    scene.press(Key{U'4'});
    scene.press(Key{U'2'});
    scene.wait(0ms);

    SAME(sheet.typing(), std::string{"42"});
    SAME(value(5), std::string{"‹ 42_ ›"});

    scene.press(Key{Code::backspace});
    scene.press(Key{Code::enter});
    scene.press(Key{U'7'});
    scene.press(Key{Code::escape});

    SAME(sheet.typing(), std::string{});
    SAME(told, (std::vector<std::string>{"stepped 4 -1", "chosen 4", "stepped 5 1", "typed 5 4"}));

    told.clear();
    sheet.current = 7;
    scene.press(*Key::from_string("Space"));
    scene.press(Key{Code::down});
    sheet.current = 6;
    scene.press(Key{Code::enter});
    scene.wait(0ms);

    const std::optional<tal::Spot> stepped = scene.where("‹ by name ›");

    if (stepped) {
        scene.click(*stepped);
        scene.wait(1s);
        scene.click(tal::Spot{stepped->x + 10, stepped->y});
    }

    SAME(told, (std::vector<std::string>{"left down", "chosen 6", "stepped 4 -1", "stepped 4 1"}));
}

// W8l. The tree of the parts: the names of the groups are passed over by the cursor; Ctrl+F looks
// for a word in the names, what the parts are for and their keys, the card going to the first part
// found, nothing found said; Esc gives the whole tree back. Below 100 columns the tree shows the
// icons alone.
TRIAL("Options: the tree of the parts, looked through, narrow") {
    Desk desk;
    Scene scene{{.screen = {120, 34}}};
    Shown shown{desk, scene};

    scene.press(Key{Code::f8});
    settle(desk, scene);

    OptionsView& view = shown.view();
    const tal::Model& tree = view.parts().model();
    const std::size_t all = tree.rows();

    SAME(all, std::size_t{20});
    SAME(tree.entry(0, 0).text, twa::said::options::groups::look());
    SAME(tree.entry(0, 0).part, std::string{"group"});
    SAME(*view.parts().current, std::size_t{1});

    view.parts().focus();
    scene.press(Key{Code::up});
    settle(desk, scene);

    SAME(*view.parts().current, std::size_t{1});
    OUGHT(shown.card().part() == OptionsPart::look);

    scene.press(*Key::from_string("Ctrl+F"));
    settle(desk, scene);

    SAME(shown.document.focused(), static_cast<tal::Node*>(&view.finder()));

    for (const char one : std::string{"shell"}) scene.press(Key{static_cast<char32_t>(one)});

    settle(desk, scene);

    OUGHT(shown.card().part() == OptionsPart::console);
    SAME(tree.rows(), std::size_t{2});

    for (const char one : std::string{"zz"}) scene.press(Key{static_cast<char32_t>(one)});

    settle(desk, scene);

    SAME(tree.rows(), std::size_t{1});
    SAME(tree.entry(0, 0).text, twa::said::options::found_none());

    scene.press(Key{Code::escape});
    settle(desk, scene);

    SAME(tree.rows(), all);
    OUGHT(tree.entry(*view.parts().current, 0).text.find(twa::said::options::console()) != std::string::npos);
    OUGHT(shown.card().part() == OptionsPart::console);

    scene.press(Key{Code::escape});
    settle(desk, scene);

    SAME(shown.document.focused(), static_cast<tal::Node*>(&view.parts()));

    scene.press(Key{U'k'});
    settle(desk, scene);

    SAME(shown.document.focused(), static_cast<tal::Node*>(&view.finder()));
    SAME(*view.finder().text, std::string{"k"});

    Desk other;
    Scene narrow{{.screen = {90, 30}}};
    Shown slim{other, narrow};

    narrow.press(Key{Code::f8});
    settle(other, narrow);

    SAME(slim.view().parts().area().size.wide, 4);
    SAME(slim.view().parts().model().entry(0, 0).text, std::string{" ◐"});
    SAME(slim.view().parts().model().rows(), std::size_t{15});
}

// The kind of link stands among the panes and cards where the system makes more than one: the
// shortcut until another is picked, and what is picked goes to the settings and is the kind twa
// makes. Where there is one kind, nothing is asked and the settings change nothing.
TRIAL("Options: the kind of link chosen where there are two") {
    Desk desk;
    Scene scene{{.screen = {120, 60}}};
    Shown shown{desk, scene, twa::trial::settings_of(desk, R"({"links": {"kind": "shortcut"}})")};
    twa::Options& options = shown.screen->options();

    shown.screen->show_options(OptionsPart::panes);
    settle(desk, scene);

    if (twa::Options::link_kinds().size() < 2) {
        OUGHT(!scene.where(twa::said::options::choices::links_symbolic()).has_value());
        OUGHT(options.link_kind() == twa::LinkKind::symbolic);

        return;
    }

    OUGHT(scene.where(twa::said::options::choices::links()).has_value());
    OUGHT(options.link_kind() == twa::LinkKind::shortcut);
    OUGHT(sheet_of(shown, 4).lines().at(0).on);

    pick(shown, desk, scene, 4, 1);

    OUGHT(options.link_kind() == twa::LinkKind::symbolic);
    OUGHT(sheet_of(shown, 4).lines().at(1).on && !sheet_of(shown, 4).lines().at(0).on);
    OUGHT(settings_text(desk).find(R"("kind": "symbolic")") != std::string::npos);

    pick(shown, desk, scene, 4, 0);

    OUGHT(options.link_kind() == twa::LinkKind::shortcut);
}

// W8l. A part taller than its room scrolls: the cursor going down the sheets of the panes and cards
// moves the view to keep it in sight, ↓ on the last line of a sheet goes to the first of the next
// one and ↑ back; the wheel moves the view, the bar beside it showing where.
TRIAL("Options: a part taller than its room scrolls, the cursor in sight") {
    Desk desk;
    Scene scene{{.screen = {120, 22}}};
    Shown shown{desk, scene};

    shown.screen->show_options(OptionsPart::panes);
    settle(desk, scene);
    shown.view().focus_in();
    settle(desk, scene);

    const std::vector<twa::OptionSheet*> sheets = shown.view().sheets();
    const bool linked = twa::Options::link_kinds().size() > 1;
    const std::string last = linked ? twa::said::options::choices::links_symbolic() : twa::said::options::choices::frequent_clear();

    SAME(sheets.size(), linked ? std::size_t{5} : std::size_t{4});
    OUGHT(!scene.where(last).has_value());

    scene.press(Key{Code::down});
    scene.press(Key{Code::down});
    scene.press(Key{Code::down});
    settle(desk, scene);

    SAME(shown.document.focused(), static_cast<tal::Node*>(sheets[1]));
    SAME(*sheets[1]->current, std::size_t{0});

    scene.press(Key{Code::up});
    settle(desk, scene);

    SAME(shown.document.focused(), static_cast<tal::Node*>(sheets[0]));
    SAME(*sheets[0]->current, std::size_t{2});

    for (int step = 0; step < 20; ++step) scene.press(Key{Code::down});

    settle(desk, scene);

    SAME(shown.document.focused(), static_cast<tal::Node*>(sheets.back()));
    OUGHT(scene.where(last).has_value());
    OUGHT(!scene.where(twa::said::options::choices::restored()).has_value());

    const std::optional<tal::Spot> seen = scene.where(last);

    if (seen) scene.wheel(*seen, 10);

    settle(desk, scene);

    OUGHT(scene.where(twa::said::options::choices::restored()).has_value());
    OUGHT(!scene.where(last).has_value());
}

// W8l. The icons: Unicode at first, letters only picked in the look and kept in the settings, and
// back again.
TRIAL("Options: the icons, Unicode or letters only") {
    Desk desk;
    Scene scene{{.screen = {120, 34}}};
    Shown shown{desk, scene, twa::trial::settings_of(desk)};
    twa::Options& options = shown.screen->options();

    scene.press(Key{Code::f8});
    settle(desk, scene);

    twa::OptionSheet& icons = *shown.view().sheets().at(0);

    OUGHT(options.unicode());
    OUGHT(icons.lines().at(0).on && !icons.lines().at(1).on);
    OUGHT(scene.where(twa::said::options::icons_letters()).has_value());

    icons.focus();
    icons.current = 1;
    scene.press(*Key::from_string("Space"));
    settle(desk, scene);

    OUGHT(!options.unicode());
    OUGHT(!icons.lines().at(0).on && icons.lines().at(1).on);
    UNTIL(desk.loop, settings_text(desk).find(R"("unicode": false)") != std::string::npos);

    scene.press(Key{Code::up});
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(options.unicode());
    UNTIL(desk.loop, settings_text(desk).find("unicode") == std::string::npos);
}
