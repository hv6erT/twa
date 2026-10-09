#include "twa/draft.hpp"
#include "talcite/fs.hpp"

#include <cstddef>
#include <string>

#include "talcite/event.hpp"
#include "talcite/root.hpp"

#include "proving.hpp"
#include "stage.hpp"

namespace {

using talcite::Bytes;
using talcite::View;

}

// Nazwa idzie do lewej, położenie do prawej, a ile między nimi — wiadomo dopiero przy malowaniu,
// bo dopiero wtedy znany jest przydzielony rozmiar.
TRIAL("Edycja: wiersz stanu rozpięty na całą szerokość, treść pod nim") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Draft>();

    top.children().add(one);

    same(read(top.render({{0, 0}, {40, 5}}), 0), std::string{""});

    one->await("/dom/plik.txt");
    one->show("/dom/plik.txt", talcite::bytes("abc\ndef\n"));

    const View made = top.render({{0, 0}, {40, 5}});

    const std::string said = read(made, 0);

    ought(said.starts_with("plik.txt"));
    ought(said.ends_with("1:1"));
    same(said.size(), std::size_t{40});

    same(read(made, 1), std::string{"abc"});
    same(read(made, 2), std::string{"def"});

    // Węższy prostokąt — ta sama nazwa, ten sam koniec, mniej miejsca w środku.
    same(read(top.render({{0, 0}, {20, 5}}), 0).size(), std::size_t{20});
}

TRIAL("Edycja: położenie idzie za kursorem, a gwiazdka za zmianą") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Draft>();

    top.children().add(one);

    one->await("/dom/plik.txt");
    one->show("/dom/plik.txt", talcite::bytes("abc\ndef\n"));

    (void)top.render({{0, 0}, {40, 5}});

    one->editor()->cursor(5);

    ought(read(top.render({{0, 0}, {40, 5}}), 0).ends_with("2:2"));
    ought(!one->editor()->dirty());
    ought(read(top.render({{0, 0}, {40, 5}}), 0).find("plik.txt *") == std::string::npos);

    one->editor()->insert("X");

    const std::string said = read(top.render({{0, 0}, {40, 5}}), 0);

    ought(said.starts_with("plik.txt *"));
    ought(one->editor()->dirty());
}

TRIAL("Edycja: wczytanie zaczyna od czysta, clear zwalnia dokument") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Draft>();

    top.children().add(one);

    one->await("/dom/plik.txt");
    one->show("/dom/plik.txt", talcite::bytes("abc\n"));
    one->editor()->insert("X");

    ought(one->editor()->dirty());

    // Nowy dokument to nowy dziennik — `hold` zaczyna od czysta.
    one->await("/dom/inny.txt");
    one->show("/dom/inny.txt", talcite::bytes("zzz\n"));

    ought(!one->editor()->dirty());
    same(read(top.render({{0, 0}, {40, 5}}), 1), std::string{"zzz"});

    one->clear();

    const View made = top.render({{0, 0}, {40, 5}});

    same(read(made, 0), std::string{""});
    same(read(made, 1), std::string{""});
    same(talcite::fs::to_string(one->where()), std::string{""});
}

// Kartka przed spełnieniem stoi ramką i mówi, że plik się czyta; spełnienie liczy się tylko dla
// ścieżki, na którą czeka. Ognisko trzyma kartka, a po spełnieniu przechodzi do dokumentu.
TRIAL("Edycja: zapowiedź stawia ramkę, spełnienie dla innej ścieżki jest ignorowane") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Draft>();

    top.children().add(one);
    (void)top.render({{0, 0}, {40, 5}});

    one->await("/dom/plik.txt");
    one->focus();

    ought(one->awaiting());
    same(top.focused_node(), static_cast<talcite::ui::Node*>(one.get()));

    View made = top.render({{0, 0}, {40, 5}});

    ought(read(made, 0).starts_with("plik.txt   loading"));
    ought(read(made, 1).find("plik.txt") != std::string::npos);

    one->show("/dom/inny.txt", talcite::bytes("zzz\n"));

    ought(one->awaiting());

    one->show("/dom/plik.txt", talcite::bytes("abc\n"));

    ought(!one->awaiting());
    ought(one->editor()->focused());

    made = top.render({{0, 0}, {40, 5}});

    same(read(made, 1), std::string{"abc"});
}
