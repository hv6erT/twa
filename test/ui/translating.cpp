#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/clipboard.hpp"
#include "tal/controls.hpp"
#include "tal/desktop.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/scene.hpp"
#include "tal/settings.hpp"
#include "tal/text.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "options.hpp"
#include "optionsheet.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "speaking.hpp"
#include "translations.hpp"

// The person's languages: files beside twa's in the folder "texts" of the settings, a file of a
// language twa carries over twa's own, those that do not read said, the share translated, the
// template and the texts missing written, and a change in a file spoken at once.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Path;
using tal::testing::Scene;
using twa::OptionsPart;
using twa::OptionsView;
using twa::Screen;
using twa::trial::Desk;

// The folder of the person's languages in the trials.
constexpr std::string_view texts = "/settings/twa/texts";

// A German file: its name, a text, a text for a number, a text and a text for a number whose {}
// do not match English, the text of a menu item with a letter of its key that is two, and a text
// English does not have.
constexpr std::string_view german = R"({
  "meta": {"name": "Deutsch"},
  "commands": {"quit": "Beenden", "menu": "Menü {}"},
  "folder": {"summary": {"one": "{} Eintrag", "other": "{} Einträge"}, "marked": {"one": "{} markiert", "other": "{} markiert"}},
  "menu": {"card-close": {"text": "Schließen", "key": "Sc"}},
  "extra": "x"
})";

// The person's languages of `desk` read from their folder.
twa::Translations read(Desk& desk) {
    twa::Translations made;

    tal::wait(desk.loop, made.read(tal::Port<tal::fs::Files>{desk.memory}, Path{std::string{texts}}));

    return made;
}

// Puts the person's files of languages in the folder of `desk`.
void furnish(Desk& desk) {
    for (const std::string_view folder : {std::string_view{"/settings"}, std::string_view{"/settings/twa"}, texts}) desk.make_folder(folder);

    const auto put = [&desk](std::string_view name, std::string_view text) { desk.write_file(std::string{texts} + "/" + std::string{name}, text); };

    put("de-DE.json", german);
    put("pl-PL.json", R"({"commands": {"quit": "Koniec", "menu": "Menu {}", "about": "O programie"}})");
    put("1de.json", R"({"meta": {"name": "Eins"}})");
    put("eo.json", R"({"meta": {"name": "Esperanto"}})");
    put("de_AT.json", R"({"meta": {"name": "Österreichisch"}})");
    put("fr-FR.json", "{");
    put("it-IT.json", "[]");
    put("es-ES.json", R"({"commands": {"quit": "Salir"}})");
    put("_template.json", "{");
    put("notes.txt", "x");
}

// A screen over the disk of `desk`, home at /home, with the settings kept there (their folder made
// first when `placed`), shown on `scene`.
struct Shown {
    Shown(Desk& desk, Scene& scene, std::shared_ptr<const twa::Translations> translations = nullptr, bool placed = true) : document(scene.time()) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                          tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"}, std::nullopt,
                                          placed ? twa::trial::settings_of(desk, "{}") : twa::trial::settings_of(desk), nullptr, std::move(translations));
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        QUIETED(desk.loop);
        scene.wait(0ms);
    }

    // The view of the options in the active pane.
    [[nodiscard]] OptionsView& view() const { return dynamic_cast<OptionsView&>(*screen->workspace().active()->view()); }

    // The text of the row `row` of the list of the part shown.
    [[nodiscard]] std::string cell(std::size_t row) const { return view().list()->model().entry(row, 0).text; }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<Screen> screen;
};

// Settles the loop of `desk` and then the scene.
void settle(Desk& desk, Scene& scene) {
    QUIETED(desk.loop);
    scene.wait(0ms);
}

// The text of the file `where` on the disk of `desk`.
std::string text_of(Desk& desk, std::string_view where) { return tal::text::of(tal::wait(desk.loop, desk.memory->read(Path{std::string{where}})).value()); }

}

// The files: German a language of its own after twa's, with the share of English it translates
// (a text whose {} do not match stays English); Polish over twa's, by the texts it changes; a
// language whose plural tal does not know, a name that is no code, no JSON, no object, no name of
// the language said and left out; the template and other files passed over; no folder, none.
// "Fill in missing" gives German in the order of English with the rest in English, what it had
// kept, the plural forms of German; the template is twa's English.
TRIAL("Languages: the person's files beside twa's, broken ones said") {
    Desk desk;

    furnish(desk);

    const twa::Translations all = read(desk);

    SAME(all.all().size(), std::size_t{3});
    SAME(all.all()[0].code, std::string{"en-US"});
    OUGHT(all.all()[0].file.empty());
    SAME(all.all()[1].code, std::string{"pl-PL"});
    SAME(all.all()[1].file, std::string{"pl-PL.json"});
    SAME(all.all()[1].texts, std::size_t{1});
    OUGHT(!all.all()[1].own);
    SAME(all.all()[2].code, std::string{"de-DE"});
    SAME(all.all()[2].name, std::string{"Deutsch"});
    OUGHT(all.all()[2].own);
    SAME(all.all()[2].texts, std::size_t{3});
    SAME(twa::share_of(all.all()[2]), std::size_t{0});
    SAME(twa::share_of(twa::Translation{"x", "x", "x.json", true, 99, 100}), std::size_t{99});
    SAME(twa::share_of(twa::Translation{"x", "x", "x.json", true, 999, 1000}), std::size_t{99});
    SAME(twa::share_of(twa::Translation{"x", "x", "x.json", true, 0, 0}), std::size_t{100});
    SAME(twa::share_of(twa::Translation{"x", "x", "x.json", true, 100, 100}), std::size_t{100});
    SAME(twa::share_of(twa::Translation{"x", "x", "x.json", true, 46, 50}), std::size_t{92});

    std::vector<std::string> files;

    for (const twa::TranslationTrouble& one : all.troubles()) files.push_back(one.file);

    SAME(files, (std::vector<std::string>{"1de.json", "de_AT.json", "eo.json", "es-ES.json", "fr-FR.json", "it-IT.json"}));
    SAME(all.troubles()[0].why, twa::said::translations::uncoded());
    SAME(all.troubles()[1].why, twa::said::translations::uncoded());
    SAME(all.troubles()[2].why, twa::said::translations::plural());
    SAME(all.troubles()[3].why, twa::said::translations::nameless());
    SAME(all.troubles()[5].why, twa::said::translations::shapeless());
    OUGHT(twa::plural_known("pl-PL") && twa::plural_known("hu") && twa::plural_known("zh-Hant") && !twa::plural_known("eo") && !twa::plural_known("ar-EG"));

    const tal::json::Value polish = tal::json::parsed(*all.text("pl-PL"));
    const tal::json::Value carried = tal::json::parsed(*twa::Translations{}.text("pl-PL"));

    SAME(polish.find("commands")->find("quit")->string(), std::string{"Koniec"});
    SAME(polish.find("commands")->find("menu")->string(), carried.find("commands")->find("menu")->string());
    SAME(polish.find("meta")->find("name")->string(), std::string{"Polski"});
    SAME(tal::json::written(*polish.find("folder")), tal::json::written(*carried.find("folder")));
    SAME(*all.text("de-DE"), std::string{german});
    OUGHT(!all.text("eo"));

    std::size_t added = 0;
    const tal::json::Value filled = tal::json::parsed(*all.filled("de-DE", added));

    SAME(added, all.all()[2].of - 6);
    SAME(filled.names().front(), std::string{"meta"});
    SAME(filled.find("commands")->find("quit")->string(), std::string{"Beenden"});
    SAME(filled.find("commands")->find("menu")->string(), std::string{"Menü {}"});
    SAME(filled.find("commands")->find("about")->string(), std::string{"About"});
    SAME(filled.find("folder")->find("summary")->find("other")->string(), std::string{"{} Einträge"});
    SAME(filled.find("folder")->find("volumes")->find("one")->string(), tal::json::parsed(twa::template_text()).find("folder")->find("volumes")->find("one")->string());
    SAME(filled.find("folder")->find("volumes")->find("other")->string(), tal::json::parsed(twa::template_text()).find("folder")->find("volumes")->find("other")->string());
    SAME(filled.find("menu")->find("card-close")->find("key")->string(), std::string{"Sc"});
    SAME(filled.find("extra")->string(), std::string{"x"});
    OUGHT(!all.filled("pl-PL", added));

    desk.write_file(std::string{texts} + "/en-US.json", R"x({"meta": {"name": "English (mine)"}, "commands": {"quit": "Exit"}})x");

    const twa::Translations mine = read(desk);

    SAME(mine.all()[0].name, std::string{"English (mine)"});
    SAME(mine.all()[0].file, std::string{"en-US.json"});
    SAME(tal::json::parsed(*mine.text("en-US")).find("commands")->find("quit")->string(), std::string{"Exit"});
    SAME(tal::json::parsed(*mine.text("en-US")).find("commands")->find("menu")->string(), std::string{"Menu"});

    twa::Translations again;

    (void)tal::wait(desk.loop, again.read(tal::Port<tal::fs::Files>{desk.memory}, Path{"/nowhere"}));

    SAME(again.all().size(), std::size_t{2});
    OUGHT(again.troubles().empty());
    SAME(tal::json::parsed(twa::template_text()).find("commands")->find("quit")->string(), std::string{"Quit"});
}

// In the options the languages show what the person's files do: German as their own with its
// share, Polish with the texts it changes, the files not read. German chosen is spoken; a change in
// its file is spoken at once; Polish speaks the person's texts over twa's. ↓ from the last language
// goes to the buttons: "Save the template" writes it into the folder and says where, "Fill in
// missing" writes the texts German lacks and says how many, after which it lacks none. The screen
// says the files that did not read at the start.
TRIAL("Languages: chosen, spoken, changed in their file, the template and the texts missing written") {
    Desk desk;
    Scene scene{{.screen = {140, 40}}};

    furnish(desk);

    auto given = std::make_shared<twa::Translations>(read(desk));
    Shown shown{desk, scene, given};

    SAME(shown.screen->notices().size(), std::size_t{6});
    SAME(shown.screen->notices().front(), twa::said::translations::broken("1de.json", twa::said::translations::uncoded()));
    OUGHT(scene.where(twa::said::translations::broken("eo.json", twa::said::translations::plural()).substr(0, 24)).has_value());

    scene.press(Key{Code::enter});
    settle(desk, scene);

    shown.screen->show_options(OptionsPart::language);
    settle(desk, scene);

    SAME(shown.cell(1), std::string{"English"});
    SAME(shown.cell(2), "Polski · " + twa::said::options::file_changes(1, "pl-PL.json", "1"));
    SAME(shown.cell(3), "Deutsch · " + twa::said::options::own_share("0") + " · de-DE.json");
    OUGHT(scene.where(twa::said::options::unread()).has_value());
    OUGHT(scene.where(twa::said::options::unread_line("eo.json", twa::said::translations::plural())).has_value());

    shown.view().list()->current = 3;
    scene.press(*Key::from_string("Space"));
    settle(desk, scene);
    SAME(shown.screen->options().language(), std::string{"de-DE"});
    UNTIL(desk.loop, twa::said::dictionary().code() == "de-DE");
    settle(desk, scene);

    SAME(twa::said::commands::quit(), std::string{"Beenden"});
    SAME(twa::said::folder::summary(2, "2"), std::string{"2 Einträge"});
    OUGHT(scene.where("“Fill in missing” adds to de-DE.json").has_value());

    desk.write_file(std::string{texts} + "/de-DE.json", R"({"meta": {"name": "Deutsch"}, "commands": {"quit": "Schluss"}})");
    settle(desk, scene);
    UNTIL(desk.loop, twa::said::commands::quit() == "Schluss");
    settle(desk, scene);

    shown.screen->options().set_journal_most(200);
    settle(desk, scene);

    int unread = 0;

    for (int y = 0; y < 40; ++y)
        if (scene.row(y).find("eo.json — ") != std::string::npos) ++unread;

    SAME(unread, 1);

    SAME(shown.document.focused(), static_cast<tal::Node*>(shown.view().list()));
    SAME(*shown.view().list()->current, std::size_t{3});
    scene.press(Key{Code::down});
    settle(desk, scene);
    SAME(shown.document.focused(), static_cast<tal::Node*>(shown.view().sheets().at(1)));
    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(text_of(desk, std::string{texts} + "/" + std::string{twa::template_file}), twa::template_text());
    OUGHT(scene.where(twa::said::options::sampled(std::string{texts} + "/" + std::string{twa::template_file}).substr(0, 30)).has_value());

    scene.press(Key{Code::enter});
    settle(desk, scene);
    scene.press(Key{Code::down});
    scene.press(Key{Code::enter});
    settle(desk, scene);

    const std::size_t of = shown.screen->options().translations().all()[2].of;

    OUGHT(scene.where(twa::said::options::filled(of - 1, std::to_string(of - 1), "de-DE.json").substr(0, 20)).has_value());

    scene.press(Key{Code::enter});
    settle(desk, scene);
    UNTIL(desk.loop, shown.screen->options().translations().all()[2].texts == of);

    SAME(tal::json::parsed(text_of(desk, std::string{texts} + "/de-DE.json")).find("commands")->find("quit")->string(), std::string{"Schluss"});
    SAME(twa::share_of(shown.screen->options().translations().all()[2]), std::size_t{100});

    settle(desk, scene);
    shown.view().sheets().at(1)->focus();
    shown.view().sheets().at(1)->current = 1;
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(scene.where(twa::said::options::full("de-DE.json")).has_value());

    scene.press(Key{Code::enter});
    settle(desk, scene);
    scene.press(Key{Code::up});
    scene.press(Key{Code::up});
    settle(desk, scene);

    SAME(shown.document.focused(), static_cast<tal::Node*>(shown.view().list()));

    shown.screen->options().set_language("pl-PL");
    settle(desk, scene);
    UNTIL(desk.loop, twa::said::dictionary().code() == "pl-PL");

    SAME(twa::said::commands::quit(), std::string{"Koniec"});
    settle(desk, scene);

    // Every command says what it does in the language spoken now.
    const tal::json::Value polish = tal::json::parsed(*twa::Translations{}.text("pl-PL"));
    const twa::Commands& commands = shown.screen->commands();
    std::size_t told = 0;

    for (const std::string& id : commands.ids()) {
        const tal::json::Value* text = polish.find("commands")->find(id);

        OUGHT(!commands.find(id)->text().empty());

        if (text == nullptr || id == "quit" || id == "menu" || id == "about") continue;

        SAME(commands.find(id)->text(), text->string());
        ++told;
    }

    SAME(told, std::size_t{95});
    SAME(commands.find("quit")->text(), std::string{"Koniec"});
    SAME(commands.find("pane-3")->text(), twa::said::commands::pane_number("3"));
    SAME(commands.find("sort-title")->text(), twa::said::commands::sort_column(twa::order_title(twa::Order::title, std::nullopt)));

    shown.screen->options().set_language("en-US");
    settle(desk, scene);
    UNTIL(desk.loop, twa::said::dictionary().code() == "en-US");
    settle(desk, scene);

    OUGHT(scene.where("“Fill in missing” adds the missing").has_value());
}

// Where there is no folder of languages yet, nor twa's folder of settings, "Save the template"
// makes them and writes the template there; the folder is watched from then on, and a language put
// into it is offered at once.
TRIAL("Languages: the folder made by the template, then watched") {
    Desk desk;
    Scene scene{{.screen = {140, 40}}};

    desk.make_folder("/settings");

    Shown shown{desk, scene, nullptr, false};

    shown.screen->show_options(OptionsPart::language);
    settle(desk, scene);
    shown.view().list()->current = 2;
    scene.press(Key{Code::down});
    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(text_of(desk, std::string{texts} + "/" + std::string{twa::template_file}), twa::template_text());

    scene.press(Key{Code::enter});
    settle(desk, scene);
    desk.write_file(std::string{texts} + "/de-DE.json", german);
    settle(desk, scene);
    UNTIL(desk.loop, shown.screen->options().translations().find("de-DE") != nullptr);
    settle(desk, scene);

    SAME(shown.cell(3), "Deutsch · " + twa::said::options::own_share("0") + " · de-DE.json");
}

// Where twa's folder of settings holds no folder of languages, it is watched for one: a folder of
// languages made there by hand, with a language in it, is offered at once.
TRIAL("Languages: a folder of languages made by hand, then read") {
    Desk desk;
    Scene scene{{.screen = {140, 40}}};
    Shown shown{desk, scene};

    desk.make_folder(texts);
    desk.write_file(std::string{texts} + "/de-DE.json", german);
    settle(desk, scene);
    UNTIL(desk.loop, shown.screen->options().translations().find("de-DE") != nullptr);
}
