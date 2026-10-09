#include "twa/setting.hpp"

#include <cstddef>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "talcite/event.hpp"
#include "talcite/root.hpp"
#include "talcite/view.hpp"
#include "twa/event.hpp"
#include "twa/settings.hpp"

#include "proving.hpp"
#include "stage.hpp"

using talcite::View;
using twa::ui::Setting;
using twa::ui::SettingEvent;

namespace {

// Korzeń liczy zawiadomienia: zdarzenie idzie w górę drzewa i okno (tu: korzeń) łapie je bez
// znajomości węzła — tak samo, jak zrobi to formularz opcji.
struct Sheet : talcite::ui::Root {
    std::vector<const talcite::ui::Handler*> heard;

    Sheet() {
        (void)on<SettingEvent>([this](SettingEvent& what) {
            heard.push_back(what.target());

            return true;
        });
    }
};

}

// --- Wartość i wbudowana --------------------------------------------------------------------------

TRIAL("Ustawienie: rodzi się z wartością bieżącą i zna wbudowaną") {
    twa::Settings settings;

    const auto one = std::make_shared<Setting<bool>>(settings, "Show hidden", std::vector<std::string>{"panel", "hidden"});

    same(one->value(), false);
    same(one->plain(), false);
    ought(!one->differs());
    same(one->label(), std::string{"Show hidden"});
    same(one->road().size(), std::size_t{2});

    settings.set("share", "port", 7000);

    const auto port = std::make_shared<Setting<int>>(settings, "Port", std::vector<std::string>{"share", "port"});

    same(port->value(), 7000);
    same(port->plain(), 9418);
    ought(port->differs());
}

TRIAL("Ustawienie: droga krótsza niż sekcja i klucz to pomyłka programisty") {
    twa::Settings settings;

    threw((void)Setting<bool>(settings, "x", std::vector<std::string>{"panel"}));
    threw((void)Setting<bool>(settings, "x", std::vector<std::string>{}));

    // Lista słów tylko dla napisu, zakres tylko dla liczby.
    Setting<bool> flag{settings, "x", std::vector<std::string>{"panel", "hidden"}};

    threw(flag.options({"a", "b"}));
    threw(flag.range(0, 1));

    Setting<std::string> text{settings, "x", std::vector<std::string>{"keys", "tmdb"}};

    threw(text.range(0, 1));

    // Ukryć da się tylko napis bez listy: flaga i wybór nie mają czego ukrywać.
    threw(flag.concealed(true));

    Setting<std::string> choice{settings, "x", std::vector<std::string>{"panel", "sort"}};

    choice.options({"name", "size"});

    threw(choice.concealed(true));
}

// --- Wiersz ---------------------------------------------------------------------------------------

// Etykieta, kontrolka i gwiazdka, która stoi **tylko wtedy, gdy wartość odbiega**; wbudowaną oddaje
// `fallback` (pustą, gdy wartość jest wbudowana) — mówi ją wiersz podpowiedzi okna.
TRIAL("Ustawienie: gwiazdka w wierszu tylko przy odstępstwie") {
    twa::Settings settings;

    Sheet top;

    const auto one = std::make_shared<Setting<bool>>(settings, "Show hidden", std::vector<std::string>{"panel", "hidden"});

    top.children().add(one);

    std::string shown = read(top.render({{0, 0}, {60, 1}}), 0);

    ought(shown.find("Show hidden") != std::string::npos);
    ought(shown.find("[ ]") != std::string::npos);
    ought(shown.find('*') == std::string::npos);
    same(one->fallback(), std::string{});

    one->value(true);

    shown = read(top.render({{0, 0}, {60, 1}}), 0);

    ought(shown.find("[x]") != std::string::npos);
    ought(shown.find('*') != std::string::npos);
    same(one->fallback(), std::string{"off"});

    one->value(false);

    shown = read(top.render({{0, 0}, {60, 1}}), 0);

    ought(shown.find('*') == std::string::npos);
    same(one->fallback(), std::string{});
}

TRIAL("Ustawienie: napis z listą słów to wybór, bez listy pole") {
    twa::Settings settings;

    Sheet top;

    const auto sort = std::make_shared<Setting<std::string>>(settings, "Sort by", std::vector<std::string>{"panel", "sort"});

    sort->options({"name", "size", "written"});

    top.children().add(sort);

    same(sort->value(), std::string{"name"});

    sort->value("size");

    same(sort->value(), std::string{"size"});
    ought(sort->differs());

    const std::string shown = read(top.render({{0, 0}, {60, 1}}), 0);

    ought(shown.find("size") != std::string::npos);
    ought(shown.find('*') != std::string::npos);
    same(sort->fallback(), std::string{"name"});

    // Słowo spoza listy nie wchodzi — wybór zostaje przy tym, co miał.
    sort->value("nonsense");

    same(sort->value(), std::string{"size"});

    Sheet other;

    const auto key = std::make_shared<Setting<std::string>>(settings, "Key", std::vector<std::string>{"keys", "tmdb"});

    other.children().add(key);
    (void)other.render({{0, 0}, {60, 1}});

    key->focus();
    typed(other, "abc");

    same(key->value(), std::string{"abc"});
    ought(key->differs());
}

// Wbudowana mówi etykietą, tak jak lista — `Auto`, a nie surowe `auto`.
TRIAL("Ustawienie: wbudowana mówi etykietą z listy") {
    twa::Settings settings;

    Sheet top;

    const auto colors =
        std::make_shared<Setting<std::string>>(settings, "Colors", std::vector<std::string>{"appearance", "colors"});

    colors->options({"auto", "16"}, {"Auto", "16 colors"});

    top.children().add(colors);

    colors->value("16");

    const std::string shown = read(top.render({{0, 0}, {60, 1}}), 0);

    same(colors->fallback(), std::string{"Auto"});
    ought(shown.find('*') != std::string::npos);
}

// --- Zawiadomienia --------------------------------------------------------------------------------

// `Tick` i `Select` mówią przez `PickEvent`, pole nie mówi wcale — obie drogi mają kończyć się tym
// samym `SettingEvent`, złapanym wyżej w drzewie, z ustawieniem jako nadawcą.
TRIAL("Ustawienie: zmiana z klawiatury i z programu zawiadamia z nadawcą") {
    twa::Settings settings;

    Sheet top;

    const auto one = std::make_shared<Setting<bool>>(settings, "Show hidden", std::vector<std::string>{"panel", "hidden"});

    top.children().add(one);
    (void)top.render({{0, 0}, {60, 1}});

    one->focus();
    typed(top, " ");

    same(one->value(), true);
    same(top.heard.size(), std::size_t{1});
    ought(top.heard.front() == one.get());

    one->value(true);

    // Ta sama wartość ustawiona z programu też zawiadamia — okno ma wiedzieć, że ktoś ją postawił.
    same(top.heard.size(), std::size_t{2});

    Sheet other;

    const auto port = std::make_shared<Setting<int>>(settings, "Port", std::vector<std::string>{"share", "port"});

    other.children().add(port);
    (void)other.render({{0, 0}, {60, 1}});

    port->focus();
    pressed(other, talcite::ui::Code::end);
    typed(other, "1");

    same(port->value(), 94181);
    same(other.heard.size(), std::size_t{1});

    // Klawisz, który nic nie zmienia, nie zawiadamia.
    pressed(other, talcite::ui::Code::left);

    same(other.heard.size(), std::size_t{1});
}

TRIAL("Ustawienie: liczba trzyma się zakresu, a litera do pola nie wchodzi") {
    twa::Settings settings;

    Sheet top;

    const auto port = std::make_shared<Setting<int>>(settings, "Port", std::vector<std::string>{"share", "port"});

    port->range(1, 65535);

    top.children().add(port);
    (void)top.render({{0, 0}, {60, 1}});

    port->value(70000);

    same(port->value(), 65535);

    port->focus();
    pressed(top, talcite::ui::Code::end);
    typed(top, "x9");

    same(port->value(), 65535);

    const std::string shown = read(top.render({{0, 0}, {60, 1}}), 0);

    ought(shown.find("655359") != std::string::npos);
    same(port->fallback(), std::string{"9418"});
}

// --- Lista słów -----------------------------------------------------------------------------------

// Lista słów to pole ze słowami po przecinku, jak w karcie pozycji: odstępy nie znaczą nic, puste
// słowa odpadają. Lista wartości jest **słownikiem**, nie wyborem — pole zostaje polem, a słowo
// spoza słownika nie wychodzi z `value()`; bez słownika przechodzi wszystko. Wbudowana w kolumnie
// wbudowana (`fallback`) też po przecinku.
TRIAL("Ustawienie: lista słów to pole po przecinku, słownik odrzuca nieznane") {
    twa::Settings settings;

    Sheet top;

    using Words = std::vector<std::string>;

    const auto columns = std::make_shared<Setting<Words>>(settings, "Columns", std::vector<std::string>{"panel", "columns"});

    top.children().add(columns);

    std::string shown = read(top.render({{0, 0}, {80, 1}}), 0);

    ought(shown.find("name, size, written") != std::string::npos);
    ought(shown.find('*') == std::string::npos);
    same(columns->fallback(), std::string{});
    same(columns->value(), (Words{"name", "size", "written"}));

    columns->value(Words{"name", "title"});

    shown = read(top.render({{0, 0}, {80, 1}}), 0);

    ought(shown.find("name, title ") != std::string::npos);
    ought(shown.find('*') != std::string::npos);
    same(columns->fallback(), std::string{"name, size, written"});
    ought(columns->differs());

    // Z klawiatury: odstępy i puste słowa nie liczą się; bez słownika słowo obce przechodzi.
    columns->focus();
    pressed(top, talcite::ui::Code::end);
    typed(top, " ,  year,,");

    same(columns->value(), (Words{"name", "title", "year"}));

    typed(top, ", sise");

    same(columns->value(), (Words{"name", "title", "year", "sise"}));

    // Słownik: literówka odpada, reszta zostaje, pole dalej pokazuje, co wpisano.
    columns->options({"name", "size", "written", "title", "year"});

    same(columns->value(), (Words{"name", "title", "year"}));

    shown = read(top.render({{0, 0}, {80, 1}}), 0);

    ought(shown.find("sise") == std::string::npos || shown.find("name, title, year") != std::string::npos);

    // Zapis: wektor idzie do magazynu; Ctrl+D wraca do wbudowanej.
    columns->apply(settings);

    same(settings.get<Words>("panel", "columns"), (Words{"name", "title", "year"}));

    columns->focus();
    pressed(top, U'd', talcite::ui::Mods{.ctrl = true});

    same(columns->value(), (Words{"name", "size", "written"}));
    ought(!columns->differs());

    columns->apply(settings);

    ought(!settings.changed("panel", "columns"));

    // Zakres na liście to pomyłka programisty.
    threw(columns->range(0, 1));
}

// --- Przywracanie i zapis -------------------------------------------------------------------------

TRIAL("Ustawienie: Ctrl+D przywraca wbudowaną, apply wpisuje do magazynu") {
    twa::Settings settings;

    Sheet top;

    const auto one = std::make_shared<Setting<bool>>(settings, "Show hidden", std::vector<std::string>{"panel", "hidden"});

    top.children().add(one);
    (void)top.render({{0, 0}, {60, 1}});

    one->value(true);

    ought(!settings.changed("panel", "hidden"));

    one->apply(settings);

    ought(settings.changed("panel", "hidden"));
    same(settings.get<bool>("panel", "hidden"), true);

    one->focus();
    pressed(top, U'd', talcite::ui::Mods{.ctrl = true});

    same(one->value(), false);
    ought(!one->differs());
    same(top.heard.size(), std::size_t{2});

    // Przywrócenie jest w brudnopisie: magazyn dalej trzyma prawdę, aż do apply().
    same(settings.get<bool>("panel", "hidden"), true);

    one->apply(settings);

    ought(!settings.changed("panel", "hidden"));
}

// Klucz do usługi stoi w kropkach, a wartość i zapis idą jak w każdym polu. Kolumna wbudowanej
// pokazuje wbudowaną — tu pustą — a nie to, co wpisano.
TRIAL("Ustawienie: ukryte pokazuje kropki, a wartość zostaje jawna dla zapisu") {
    twa::Settings settings;

    settings.set("keys", "tmdb", "abc123");

    Sheet top;

    const auto key = std::make_shared<Setting<std::string>>(settings, "Key", std::vector<std::string>{"keys", "tmdb"});

    key->concealed(true);

    top.children().add(key);

    View shown = top.render({{0, 0}, {60, 1}});

    ought(!anywhere(shown, "abc123"));
    ought(anywhere(shown, "••••••"));

    key->focus();
    typed(top, "x");

    same(key->value(), std::string{"abc123x"});

    shown = top.render({{0, 0}, {60, 1}});

    ought(!anywhere(shown, "abc123"));
    ought(anywhere(shown, "•••••••"));

    twa::Settings into;

    key->apply(into);

    same(into.get<std::string>("keys", "tmdb"), std::string{"abc123x"});

    // Przywrócenie wbudowanej ukrycia nie zdejmuje.
    key->restore();
    key->value("nowy");

    ought(!anywhere(top.render({{0, 0}, {60, 1}}), "nowy"));
}
