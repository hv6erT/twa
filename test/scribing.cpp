#include "twa/editscreen.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "talcite/clipboard.hpp"
#include "talcite/editor.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/legend.hpp"
#include "talcite/legenditem.hpp"
#include "talcite/loop.hpp"
#include "talcite/menu.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/message.hpp"
#include "talcite/shape.hpp"
#include "talcite/tick.hpp"
#include "talcite/view.hpp"
#include "twa/event.hpp"
#include "talcite/frame.hpp"
#include "talcite/window.hpp"
#include "talcite/windows.hpp"
#include "twa/help.hpp"
#include "twa/lang.hpp"
#include "twa/skins.hpp"
#include "twa/searchdialog.hpp"
#include "twa/settings.hpp"

#include "proving.hpp"
#include "stage.hpp"

using talcite::View;
using twa::ui::EditScreen;

namespace {

// Rozwinięte menu paska: pasek mówi, które menu jest bieżące, a menu — czy jest rozwinięte.
talcite::ui::Menu* unfolded(const talcite::ui::Menubar& bar) {
    talcite::ui::Menu* one = bar.current();

    return one != nullptr && one->opened() ? one : nullptr;
}

namespace stdfs = std::filesystem;

// Katalog z plikiem `plik.txt` (`abc`), świeży przy każdym wołaniu.
stdfs::path nook() {
    const stdfs::path made = nooked("twa-edytor");

    std::ofstream{made / "plik.txt"} << "abc";

    return made;
}

std::string inside(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    std::ostringstream held;

    held << input.rdbuf();

    return held.str();
}

// Obracamy pętlę i malujemy, aż kartka przestanie czekać: plik czyta pula.
bool edited(talcite::Loop& loop, EditScreen& one) {
    return awaited(loop, [&one] {
        (void)one.render({{0, 0}, {80, 24}});

        return !one.draft()->awaiting();
    });
}

template <typename T>
void gathered(talcite::ui::Node& under, std::vector<T*>& into) {
    if (auto* one = dynamic_cast<T*>(&under)) into.push_back(one);

    for (std::size_t at = 0; at < under.children().many(); ++at) gathered<T>(*under.children()[at], into);
}

template <typename T>
std::vector<T*> all(talcite::ui::Node& under) {
    std::vector<T*> made;

    gathered<T>(under, made);

    return made;
}

// Ekran edytora z licznikami tego, co zgłosił — tak, jak słucha go `Program`.
struct Heard {
    int done = 0;
    int stay = 0;
    std::vector<stdfs::path> saved;

    explicit Heard(EditScreen& one) {
        (void)one.on<twa::ui::DoneEvent>([this](twa::ui::DoneEvent&) {
            ++done;

            return true;
        });

        (void)one.on<twa::ui::StayEvent>([this](twa::ui::StayEvent&) {
            ++stay;

            return true;
        });

        (void)one.on<twa::ui::SavedEvent>([this](twa::ui::SavedEvent& what) {
            saved.push_back(what.where());

            return true;
        });
    }
};

}

// --- Otwarcie, zapis, wyjście ---------------------------------------------------------------------

// Podpowiedzi w menu liczy `spelled` z klawisza w tabeli czynności — tego samego, który działa.
// Napisy są dokładnie takie jak w mcedicie i jak te, które dawniej stały w menu wpisane ręką.
TRIAL("Edytor: podpowiedzi w menu to klawisze z tabeli czynności") {
    twa::Settings settings;

    EditScreen one{settings};

    std::vector<std::string> hints;

    for (const std::shared_ptr<talcite::ui::Menu>& menu : one.menubar()->menus())
        for (std::size_t at = 0; at < menu->children().many(); ++at)
            if (auto* item = dynamic_cast<talcite::ui::MenuItem*>(menu->children()[at].get()))
                hints.push_back(item->hint());

    same(hints, (std::vector<std::string>{"", "F2", "F10", "C-u", "M-r", "F3", "F5", "F6", "F8", "C-Ins", "S-Del",
                                          "S-Ins", "F7", "S-F7", "F4", "M-l", "", "", "", "", "", "", ""}));
}

TRIAL("Edytor: edit czyta plik w tle, F2 zapisuje i mówi SavedEvent, F10 mówi DoneEvent") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    EditScreen one{settings};
    Heard heard{one};

    // Plik czyta pula: do przyjścia kartka stoi ramką i sama trzyma ognisko, potem ognisko
    // przechodzi do dokumentu.
    one.edit(where / "plik.txt");

    same(one.draft()->where(), where / "plik.txt");
    ought(one.draft()->awaiting());
    ought(one.draft()->focused());

    // Póki plik nie doszedł, czynności na treści nic nie robią: nie ma okna szukania ani skoku,
    // a zapis nie zaczyna się.
    one.search(twa::ui::SearchDialog::Mode::find);
    one.jump();
    one.save();

    ought(one.modals()->current() == nullptr);
    ought(!one.draft()->editor()->busy());

    // Wiersz 0 to pasek menu edytora, wiersz stanu pod nim.
    ought(read(one.render({{0, 0}, {80, 24}}), 0).find("File  Edit  Search") != std::string::npos);
    ought(read(one.render({{0, 0}, {80, 24}}), 1).starts_with("plik.txt   loading"));

    ought(edited(loop, one));
    ought(one.draft()->editor()->focused());

    View made = one.render({{0, 0}, {80, 24}});

    ought(read(made, 1).starts_with("plik.txt"));
    same(read(made, 2), std::string{"abc"});
    ought(read(made, 23).find("Save") != std::string::npos);

    // Czynności na treści czekają, póki treści nie ma — tu już jest.
    typed(one, "X");
    ought(one.draft()->editor()->dirty());

    // F2 zapisuje przez pulę: w trakcie edytor jest zajęty i brudny, a wiersz stanu mówi o zapisie;
    // dziennik pierze się po spełnieniu, gdy plik już stoi na dysku. Wtedy — i tylko wtedy —
    // ekran mówi `SavedEvent` ze ścieżką.
    ought(pressed(one, talcite::ui::Code::f2));

    ought(one.draft()->editor()->busy());
    ought(one.draft()->editor()->dirty());
    ought(heard.saved.empty());
    ought(read(one.render({{0, 0}, {80, 24}}), 1).find("saving") != std::string::npos);

    // Drugie F2 w trakcie nie zaczyna drugiego zapisu.
    ought(pressed(one, talcite::ui::Code::f2));

    same(one.draft()->where(), where / "plik.txt");

    ought(awaited(loop, [&heard] { return !heard.saved.empty(); }));
    ought(!one.draft()->editor()->dirty());
    ought(!one.draft()->editor()->busy());
    same(inside(where / "plik.txt"), std::string{"Xabc"});
    ought(!stdfs::exists(where / "plik.txt.new"));

    // Pętla obraca się dalej, a zdarzenie było jedno — drugie F2 nie zaczęło drugiego zapisu.
    for (int turns = 0; turns < 20; ++turns) (void)loop.turn();

    same(heard.saved.size(), std::size_t{1});
    same(heard.saved[0], where / "plik.txt");

    // F10 bez zmian odchodzi bez pytania: dokument zwolniony, `DoneEvent` raz.
    ought(pressed(one, talcite::ui::Code::f10));

    ought(one.modals()->current() == nullptr);
    ought(talcite::fs::to_string(one.draft()->where()).empty());
    same(heard.done, 1);
}

TRIAL("Edytor: F10 z niezapisanymi zmianami pyta — No odchodzi, Yes zapisuje i odchodzi, Esc zostaje") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    EditScreen one{settings};
    Heard heard{one};

    one.edit(where / "plik.txt");
    ought(edited(loop, one));

    typed(one, "X");

    // Esc zostawia w edytorze.
    ought(pressed(one, talcite::ui::Code::f10));
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "File was modified"));

    ought(pressed(one, talcite::ui::Code::escape));
    ought(one.modals()->current() == nullptr);
    same(one.draft()->where(), where / "plik.txt");
    same(heard.done, 0);

    // `No` odchodzi bez zapisu.
    ought(pressed(one, talcite::ui::Code::f10));
    ought(pressed(one, U'N'));

    ought(talcite::fs::to_string(one.draft()->where()).empty());
    same(inside(where / "plik.txt"), std::string{"abc"});
    same(heard.done, 1);
    ought(heard.saved.empty());

    // Jeszcze raz, tym razem `Yes`: zapisuje i odchodzi — dopiero po spełnieniu zapisu, więc tuż
    // po `Y` edytor jeszcze stoi, zajęty, a F10 w trakcie nic nie robi.
    one.edit(where / "plik.txt");
    ought(edited(loop, one));
    typed(one, "X");

    ought(pressed(one, talcite::ui::Code::f10));
    ought(pressed(one, U'Y'));

    same(one.draft()->where(), where / "plik.txt");
    ought(one.draft()->editor()->busy());
    same(heard.done, 1);

    ought(pressed(one, talcite::ui::Code::f10));
    ought(one.modals()->current() == nullptr);

    ought(awaited(loop, [&one] { return talcite::fs::to_string(one.draft()->where()).empty(); }));
    same(inside(where / "plik.txt"), std::string{"Xabc"});
    same(heard.done, 2);
    same(heard.saved.size(), std::size_t{1});
}

// Każdy plik dostaje **własne okno**, jak w mcedicie: pierwszy wchodzi do okna, które już jest,
// każdy następny otwiera nowe. Plik już otwarty wraca na wierzch, zamiast otwierać się drugi raz,
// a każde okno pamięta swoją treść i swoje zmiany.
TRIAL("Edytor: drugi plik to drugie okno, a otwarty wraca na wierzch") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::ofstream{where / "drugi.txt"} << "def";

    EditScreen one{settings};
    Heard heard{one};

    one.edit(where / "plik.txt");
    ought(edited(loop, one));

    same(one.many(), std::size_t{1});
    same(one.windows()->many(), std::size_t{1});

    typed(one, "X");

    ought(one.draft()->editor()->dirty());

    // Drugi plik: drugie okno, na wierzchu, z własną treścią.
    one.edit(where / "drugi.txt");

    same(one.many(), std::size_t{2});
    same(one.windows()->many(), std::size_t{2});
    same(one.draft()->where(), where / "drugi.txt");
    ought(one.modals()->current() == nullptr);
    ought(edited(loop, one));
    same(one.draft()->editor()->text(), std::string{"def"});
    ought(!one.draft()->editor()->dirty());

    // Ten sam plik jeszcze raz: wraca na wierzch, bez trzeciego okna i bez czytania z dysku.
    one.edit(where / "plik.txt");

    same(one.many(), std::size_t{2});
    same(one.draft()->where(), where / "plik.txt");
    ought(!one.draft()->awaiting());
    ought(one.draft()->editor()->dirty());
    same(one.draft()->editor()->text(), std::string{"Xabc"});

    // Window → Next i Previous chodzą po kolejności otwarcia, w obie strony i w kółko.
    std::ofstream{where / "trzeci.txt"} << "ghi";

    one.edit(where / "trzeci.txt");
    ought(edited(loop, one));

    same(one.many(), std::size_t{3});

    one.next();
    same(one.draft()->where(), where / "plik.txt");

    one.next();
    same(one.draft()->where(), where / "drugi.txt");

    one.previous();
    same(one.draft()->where(), where / "plik.txt");

    // Window → List: okno z nazwami plików, wybór podnosi to okno.
    one.list();

    ought(anywhere(one.render({{0, 0}, {80, 24}}), "drugi.txt"));
    ought(pressed(one, talcite::ui::Code::down));
    ought(pressed(one, talcite::ui::Code::enter));

    same(one.draft()->where(), where / "drugi.txt");

    same(heard.done, 0);
}

// `Window → Fullscreen` zdejmuje pełnię i zakłada: okno postawione dostaje ramkę z nazwą pliku,
// pełne nie ma ani krawędzi, ani tytułu. Ustawienia edytora dotyczą **wszystkich** okien, bo są
// ustawieniem edytora, a nie pliku.
TRIAL("Edytor: Fullscreen przełącza ramkę, a ustawienia idą do każdego okna") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::ofstream{where / "drugi.txt"} << "def";

    EditScreen one{settings};

    one.edit(where / "plik.txt");
    ought(edited(loop, one));
    one.edit(where / "drugi.txt");
    ought(edited(loop, one));

    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::Window* window = one.windows()->current();

    ought(window != nullptr && window->full());

    one.fullscreen();

    ought(!window->full());

    auto* framed = dynamic_cast<talcite::ui::Frame*>(window->children()[0].get());

    ought(framed != nullptr);
    (void)one.render({{0, 0}, {80, 24}});
    ought(framed->top() && framed->bottom() && framed->left() && framed->right());
    same(framed->title(), std::string{"drugi.txt"});
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "drugi.txt"));

    // I z powrotem.
    one.fullscreen();

    ought(window->full());
    (void)one.render({{0, 0}, {80, 24}});
    ought(!framed->top());
    same(framed->title(), std::string{});

    // Zawijanie z ustawień wchodzi do obu okien naraz.
    ought(!one.draft(0)->editor()->wrapped());
    ought(!one.draft(1)->editor()->wrapped());

    settings.set("editor", "wrap", true);

    one.tune(one.skin());

    ought(one.draft(0)->editor()->wrapped());
    ought(one.draft(1)->editor()->wrapped());
}

// Kliknięcie w tekst okna pod spodem podnosi je — okno samo tego kliknięcia nie widzi, bo bierze
// je kartka, więc podnosi ją uchwyt założony przez ekran.
TRIAL("Edytor: kliknięcie w tekst podnosi okno") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::ofstream{where / "drugi.txt"} << "def";

    EditScreen one{settings};

    one.edit(where / "plik.txt");
    ought(edited(loop, one));
    one.edit(where / "drugi.txt");
    ought(edited(loop, one));

    (void)one.render({{0, 0}, {80, 24}});

    // Drugie okno na wierzchu, ale małe — spod niego widać pierwsze.
    one.fullscreen();

    (void)one.render({{0, 0}, {80, 24}});

    same(one.draft()->where(), where / "drugi.txt");

    // Klik w dolny prawy róg ekranu, poza małym oknem: trafia w kartkę pierwszego okna.
    talcite::ui::ClickEvent what{{78, 21}, talcite::ui::Mouse::left};

    (void)one.dispatch(what);

    same(one.draft()->where(), where / "plik.txt");
}

// `Window → Close` zamyka bieżące okno z pytaniem o niezapisane zmiany; zamknięcie **ostatniego**
// jest odejściem ekranu, bo edytor bez pliku nie ma czego pokazać.
TRIAL("Edytor: Close zamyka okno, a ostatnie zamyka ekran") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::ofstream{where / "drugi.txt"} << "def";

    EditScreen one{settings};
    Heard heard{one};

    one.edit(where / "plik.txt");
    ought(edited(loop, one));
    one.edit(where / "drugi.txt");
    ought(edited(loop, one));

    typed(one, "Z");

    // Brudne pyta; Cancel zostawia okno.
    one.close();

    ought(anywhere(one.render({{0, 0}, {80, 24}}), "File was modified"));
    ought(pressed(one, U'C'));
    same(one.many(), std::size_t{2});

    // `No` zamyka okno i zostawia ekran z pierwszym plikiem.
    one.close();
    ought(pressed(one, U'N'));

    same(one.many(), std::size_t{1});
    same(one.draft()->where(), where / "plik.txt");
    same(heard.done, 0);
    same(inside(where / "drugi.txt"), std::string{"def"});

    // Ostatnie okno: ekran odchodzi.
    one.close();

    same(heard.done, 1);
}

// F10 zamyka **po kolei wszystkie okna**, a każde pyta o swoje niezapisane zmiany. „Cancel"
// przerywa wychodzenie i ekran to mówi (`StayEvent`); każde wychodzenie kończy się dokładnie jednym
// z dwóch zdarzeń — na tym stoi wyjście z programu.
TRIAL("Edytor: F10 zamyka okna po kolei, każde ze swoim pytaniem") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::ofstream{where / "drugi.txt"} << "def";

    EditScreen one{settings};
    Heard heard{one};

    one.edit(where / "plik.txt");
    ought(edited(loop, one));
    typed(one, "X");

    one.edit(where / "drugi.txt");
    ought(edited(loop, one));
    typed(one, "Y");

    same(one.many(), std::size_t{2});

    // Pierwsze pytanie dotyczy ostatniego okna; Cancel przerywa wszystko.
    ought(pressed(one, talcite::ui::Code::f10));
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "File was modified"));
    ought(pressed(one, U'C'));

    same(one.many(), std::size_t{2});
    same(heard.done, 0);
    same(heard.stay, 1);

    // Teraz dwa razy `No`: oba okna schodzą, ekran odchodzi raz.
    ought(pressed(one, talcite::ui::Code::f10));
    ought(pressed(one, U'N'));
    ought(pressed(one, U'N'));

    same(heard.done, 1);
    same(heard.stay, 1);
    same(inside(where / "plik.txt"), std::string{"abc"});
    same(inside(where / "drugi.txt"), std::string{"def"});

    // Ekran bez zmian odchodzi od razu: jedno `DoneEvent`, żadnego `StayEvent`.
    one.leave();

    same(heard.done, 2);
    same(heard.stay, 1);
}

#ifndef _WIN32

// Zapis edytora przez `Rewrite`: skrypt nie traci `+x`, dowiązanie symboliczne zostaje dowiązaniem,
// cudzy plik `nazwa.new` jest nietknięty, a twarde dowiązanie — zależnie od `editor.save`. Dawniej
// „obok i przemianuj" wprost na ścieżkę gubiło wszystkie cztery.
TRIAL("Edytor: zapis zachowuje prawa, dowiązania i cudzy plik obok, a sposób mówi editor.save") {
    twa::Settings settings;

    const auto saved = [&settings](talcite::Loop& loop, const stdfs::path& file, const std::string& added) {
        EditScreen one{settings};
        Heard heard{one};

        one.edit(file);

        if (!edited(loop, one)) return false;

        typed(one, added);

        (void)pressed(one, talcite::ui::Code::f2);

        return awaited(loop, [&heard] { return !heard.saved.empty(); });
    };

    talcite::Loop loop;

    const stdfs::path where = nook();

    // Prawa i cudzy `.new`.
    const stdfs::path script = where / "skrypt.sh";

    std::ofstream{script} << "echo";
    std::ofstream{where / "skrypt.sh.new"} << "cudzy";

    const stdfs::perms wanted = stdfs::perms::owner_all | stdfs::perms::group_read | stdfs::perms::group_exec;

    stdfs::permissions(script, wanted, stdfs::perm_options::replace);

    ought(saved(loop, script, "#"));

    same(inside(script), std::string{"#echo"});
    same(stdfs::status(script).permissions(), wanted);
    same(inside(where / "skrypt.sh.new"), std::string{"cudzy"});

    // Dowiązanie symboliczne.
    stdfs::create_symlink(where / "plik.txt", where / "skrót.txt");

    ought(saved(loop, where / "skrót.txt", "S"));

    ought(stdfs::is_symlink(where / "skrót.txt"));
    same(inside(where / "plik.txt"), std::string{"Sabc"});

    // Twarde dowiązanie: domyślnie (`auto`) obie nazwy widzą zapis, przy `safe` druga zostaje stara.
    stdfs::create_hard_link(where / "plik.txt", where / "druga.txt");

    ought(saved(loop, where / "plik.txt", "H"));

    same(inside(where / "druga.txt"), std::string{"HSabc"});

    settings.set("editor", "save", "safe");

    ought(saved(loop, where / "plik.txt", "Z"));

    same(inside(where / "plik.txt"), std::string{"ZHSabc"});
    same(inside(where / "druga.txt"), std::string{"HSabc"});

    settings.reset("editor", "save");
}

#endif

// „Yes" zapisuje okno, **o które pytano**, nie to, które jest bieżące w chwili odpowiedzi. Pytanie
// nie trzyma ekranu w miejscu: F4 w panelach na innym pliku podnosi jego okno, zanim padnie odpowiedź.
TRIAL("Edytor: Yes zapisuje okno, o które pytano, choć podniesiono inne") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::ofstream{where / "drugi.txt"} << "def";

    EditScreen one{settings};
    Heard heard{one};

    one.edit(where / "plik.txt");
    ought(edited(loop, one));
    typed(one, "X");

    one.edit(where / "drugi.txt");
    ought(edited(loop, one));
    typed(one, "Y");

    one.close();

    ought(anywhere(one.render({{0, 0}, {80, 24}}), "File was modified"));

    // Pytanie wisi nad drugim; pierwszy wraca na wierzch.
    one.edit(where / "plik.txt");

    same(one.draft()->where(), where / "plik.txt");

    ought(pressed(one, U'Y'));
    ought(awaited(loop, [&heard] { return !heard.saved.empty(); }));

    same(heard.saved.size(), std::size_t{1});
    same(heard.saved.front(), where / "drugi.txt");
    same(inside(where / "drugi.txt"), std::string{"Ydef"});
    same(inside(where / "plik.txt"), std::string{"abc"});

    // Zamknęło się pytane, a pierwsze zostało ze swoją zmianą.
    same(one.many(), std::size_t{1});
    same(one.draft()->where(), where / "plik.txt");
    ought(one.draft()->editor()->dirty());
}

// „No" też dotyczy okna, o które pytano: zamyka je bez zapisu, a podniesione w międzyczasie zostaje.
TRIAL("Edytor: No zamyka okno, o które pytano, choć podniesiono inne") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::ofstream{where / "drugi.txt"} << "def";

    EditScreen one{settings};
    Heard heard{one};

    one.edit(where / "plik.txt");
    ought(edited(loop, one));
    typed(one, "X");

    one.edit(where / "drugi.txt");
    ought(edited(loop, one));
    typed(one, "Y");

    one.close();

    one.edit(where / "plik.txt");

    ought(pressed(one, U'N'));

    same(one.many(), std::size_t{1});
    same(one.draft()->where(), where / "plik.txt");
    ought(one.draft()->editor()->dirty());
    ought(heard.saved.empty());
    same(inside(where / "drugi.txt"), std::string{"def"});
}

// Odejście w trakcie czytania urywa czytanie, jak w podglądzie: plik, który dojdzie po odejściu,
// nie ma prawa wrócić na pustą kartkę. Dawniej wracał — ciąg dalszy stawiał zapowiedź od nowa.
TRIAL("Edytor: F10 w trakcie czytania urywa czytanie") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    EditScreen one{settings};
    Heard heard{one};

    one.edit(where / "plik.txt");

    ought(one.draft()->awaiting());

    one.leave();

    same(heard.done, 1);

    settled(loop, 30);

    ought(talcite::fs::to_string(one.draft()->where()).empty());
    ought(!one.draft()->awaiting());

    // Przerwanie czytania to nie awaria: okna „Cannot open" nie ma.
    ought(one.modals()->current() == nullptr);
}

// Pliku nie da się otworzyć: kartka pusta, komunikat, a po jego zamknięciu ekran odchodzi — pusty
// edytor nie ma czego pokazać.
// Drugie okno z plikiem nie do otwarcia znika samo; ekran zostaje z pierwszym.
TRIAL("Edytor: plik nie do otwarcia w drugim oknie zdejmuje tylko to okno") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    EditScreen one{settings};
    Heard heard{one};

    one.edit(where / "plik.txt");
    ought(edited(loop, one));

    one.edit(where / "nie-ma.txt");

    same(one.many(), std::size_t{2});
    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));
    ought(pressed(one, talcite::ui::Code::escape));

    same(one.many(), std::size_t{1});
    same(one.draft()->where(), where / "plik.txt");
    same(heard.done, 0);
}

// Każde odejście kończy się `DoneEvent` albo `StayEvent`. Zostaje się, gdy zapis trwa bez żadnego
// zamiaru (F10 tuż po F2) albo gdy zapis po „Yes" się nie udał.
TRIAL("Edytor: F10 w trakcie zapisu i nieudany zapis po Yes mówią StayEvent") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    EditScreen one{settings};
    Heard heard{one};

    one.edit(where / "plik.txt");
    ought(edited(loop, one));
    typed(one, "X");

    ought(pressed(one, talcite::ui::Code::f2));
    ought(one.draft()->editor()->busy());
    ought(pressed(one, talcite::ui::Code::f10));

    same(heard.stay, 1);
    same(heard.done, 0);

    ought(awaited(loop, [&heard] { return !heard.saved.empty(); }));

    // Katalogu już nie ma: zapis po „Yes" pada, ekran zostaje z oknem i zmianami.
    typed(one, "Y");

    std::error_code why;

    stdfs::remove_all(where, why);

    ought(pressed(one, talcite::ui::Code::f10));
    ought(pressed(one, U'Y'));
    ought(awaited(loop, [&heard] { return heard.stay == 2; }));

    same(heard.done, 0);
    same(one.many(), std::size_t{1});
    ought(one.draft()->editor()->dirty());
}

TRIAL("Edytor: plik nie do otwarcia — komunikat, po nim DoneEvent") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    EditScreen one{settings};
    Heard heard{one};

    one.edit(where / "nie-ma.txt");

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));
    ought(talcite::fs::to_string(one.draft()->where()).empty());
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "nie-ma.txt"));
    same(heard.done, 0);

    ought(pressed(one, talcite::ui::Code::escape));

    same(heard.done, 1);

    // Ostatnie szukanie zostaje w pamięci ekranu, ale na pustej kartce się nie powtarza.
    one.edit(where / "plik.txt");
    ought(edited(loop, one));
    ought(pressed(one, talcite::ui::Code::f7));
    typed(one, "zzz");
    ought(pressed(one, talcite::ui::Code::enter));
    ought(dynamic_cast<talcite::ui::Message*>(one.modals()->current()) != nullptr);
    ought(pressed(one, talcite::ui::Code::escape));
    ought(pressed(one, talcite::ui::Code::f10));
    same(heard.done, 2);

    one.repeat();
    ought(one.modals()->current() == nullptr);

    // Czynności na pustej kartce nic nie robią — nie ma na czym.
    ought(pressed(one, talcite::ui::Code::f7));
    ought(one.modals()->current() == nullptr);
    (void)pressed(one, U'l', talcite::ui::Mods{.alt = true});
    ought(one.modals()->current() == nullptr);

    one.save();
    ought(!one.draft()->editor()->busy());
}

// Ramka z długością stoi między skokiem po rozmiar a skokiem z treścią.
TRIAL("Edytor: długość w ramce, zanim dojdzie plik") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    EditScreen one{settings};

    one.edit(where / "plik.txt");
    ought(one.draft()->awaiting());

    View shown = one.render({{0, 0}, {80, 24}});

    ought(!anywhere(shown, "3 B"));

    bool sized = false;
    bool landed = false;

    for (int tries = 0; tries < 500 && !landed; ++tries) {
        if (loop.turn() == 0) {
            (void)loop.bell().wait(std::chrono::milliseconds{5});

            continue;
        }

        shown = one.render({{0, 0}, {80, 24}});

        if (one.draft()->awaiting()) {
            if (anywhere(shown, "3 B")) sized = true;

            continue;
        }

        landed = true;
    }

    ought(sized);
    ought(landed);
    ought(!anywhere(shown, "3 B"));
    ought(anywhere(shown, "abc"));
}

// --- Blok, szukanie, skok ------------------------------------------------------------------------

// Blok mcedit z paska klawiszy: F3 zaczyna i kończy, F5 wstawia przy kursorze, F6 przenosi,
// F8 usuwa; Esc przy bloku zdejmuje go, a wiersz stanu mówi `Mark`, póki blok się rozciąga.
// Mechanizm jest w talcite (`Editor::block`, próby tam) — tu sprawdzamy, że klawisze do
// niego trafiają, przez `dispatch`, jak naciska je człowiek.
TRIAL("Edytor: F3, F5, F6, F8 to blok mcedit, Esc go zdejmuje") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::ofstream{where / "blok.txt"} << "abcdef";

    EditScreen one{settings};

    one.edit(where / "blok.txt");
    ought(edited(loop, one));

    const std::shared_ptr<talcite::ui::Editor>& page = one.draft()->editor();
    talcite::ui::Editor::Block& block = page->block();

    page->cursor(2);

    ought(pressed(one, talcite::ui::Code::f3));
    ought(block.pending());

    // W wierszu stanu (wiersz 1, pod paskiem menu), nie w pasku klawiszy, gdzie `Mark` stoi zawsze.
    ought(read(one.render({{0, 0}, {80, 24}}), 1).find("blok.txt   Mark") != std::string::npos);

    ought(pressed(one, talcite::ui::Code::right));
    ought(pressed(one, talcite::ui::Code::right));
    ought(pressed(one, talcite::ui::Code::right));
    ought(pressed(one, talcite::ui::Code::f3));

    ought(!block.pending());
    same(block.text(), std::string{"cde"});
    ought(read(one.render({{0, 0}, {80, 24}}), 1).find("Mark") == std::string::npos);

    page->cursor(0);

    ought(pressed(one, talcite::ui::Code::f5));
    same(page->text(), std::string{"cdeabcdef"});

    page->undo();
    page->cursor(6);

    ought(pressed(one, talcite::ui::Code::f6));
    same(page->text(), std::string{"abfcde"});

    page->undo();
    page->cursor(6);

    ought(pressed(one, talcite::ui::Code::f8));
    same(page->text(), std::string{"abf"});
    ought(block.empty());

    page->undo();

    ought(!block.empty());

    // Esc przy bloku: blok schodzi, kartka zostaje.
    ought(pressed(one, talcite::ui::Code::escape));
    ought(block.empty());
    ought(page->focused());
}

// Szukanie i zamiana z paska klawiszy: F7 otwiera okno, Enter szuka od kursora i zaznacza
// trafienie, Shift+F7 powtarza bez okna, koniec dokumentu mówi „nie znaleziono" oknem
// komunikatu; F4 zamienia — bez „wszystkie" pierwsze od kursora (albo to, co świeci) i pokazuje
// następne, ze „wszystkie" każde i mówi, ile. Okno pamięta ostatni wzorzec.
TRIAL("Edytor: F7 szuka, Shift+F7 powtarza, F4 zamienia jedno i wszystkie") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::ofstream{where / "igla.txt"} << "siano igla siano igla siano";

    EditScreen one{settings};

    one.edit(where / "igla.txt");
    ought(edited(loop, one));

    const std::shared_ptr<talcite::ui::Editor>& page = one.draft()->editor();

    // Shift+F7 bez ostatniego wzorca: okno, jak F7 — szukania, nie zamiany.
    ought(pressed(one, talcite::ui::Code::f7, {.shift = true}));

    auto* first = dynamic_cast<twa::ui::SearchDialog*>(one.modals()->current());

    ought(first != nullptr);
    ought(first->mode() == twa::ui::SearchDialog::Mode::find);
    ought(pressed(one, talcite::ui::Code::escape));

    // F7: okno, wzorzec, Enter — pierwsze trafienie zaznaczone.
    ought(pressed(one, talcite::ui::Code::f7));

    auto* window = dynamic_cast<twa::ui::SearchDialog*>(one.modals()->current());

    ought(window != nullptr);
    ought(window->mode() == twa::ui::SearchDialog::Mode::find);

    typed(one, "igla");

    ought(pressed(one, talcite::ui::Code::enter));
    ought(one.modals()->current() == nullptr);
    same(page->selection().text(), std::string{"igla"});
    same(page->selection().anchor(), std::size_t{6});

    // Shift+F7: następne, bez okna.
    ought(pressed(one, talcite::ui::Code::f7, {.shift = true}));
    ought(one.modals()->current() == nullptr);
    same(page->selection().anchor(), std::size_t{17});

    // Trzeci raz: koniec dokumentu — komunikat, zaznaczenie zostaje.
    ought(pressed(one, talcite::ui::Code::f7, {.shift = true}));

    ought(dynamic_cast<talcite::ui::Message*>(one.modals()->current()) != nullptr);
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Search string not found"));
    ought(pressed(one, talcite::ui::Code::escape));
    ought(one.modals()->current() == nullptr);

    // F7 raz jeszcze: okno stoi na ostatnim wzorcu.
    ought(pressed(one, talcite::ui::Code::f7));
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "igla"));
    ought(pressed(one, talcite::ui::Code::escape));

    // F4 bez „wszystkie" i bez zaznaczenia: najpierw szuka od kursora, potem zamienia to, co
    // znalazło, i pokazuje następne.
    page->cursor(0);

    ought(page->selection().empty());
    ought(pressed(one, talcite::ui::Code::f4));

    window = dynamic_cast<twa::ui::SearchDialog*>(one.modals()->current());

    ought(window != nullptr);
    ought(window->mode() == twa::ui::SearchDialog::Mode::replace);

    // Pole wzorca ma „igla"; Tab do pola zamiany, wpisujemy.
    ought(pressed(one, talcite::ui::Code::tab));
    typed(one, "szpilka");
    ought(pressed(one, talcite::ui::Code::enter));

    // Zaznaczenie przed `text()`, bo `text()` je zdejmuje.
    same(page->selection().text(), std::string{"igla"});
    same(page->text(), std::string{"siano szpilka siano igla siano"});

    // F4 ze „wszystkie": od początku, każde, i liczba w komunikacie.
    page->cursor(0);

    ought(pressed(one, talcite::ui::Code::f4));

    window = dynamic_cast<twa::ui::SearchDialog*>(one.modals()->current());

    ought(window != nullptr);

    for (talcite::ui::Tick* tick : all<talcite::ui::Tick>(*window))
        if (tick->text() == "Replace all") tick->ticked(true);

    ought(pressed(one, talcite::ui::Code::enter));

    ought(dynamic_cast<talcite::ui::Message*>(one.modals()->current()) != nullptr);
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "1 replacements made"));
    ought(pressed(one, talcite::ui::Code::escape));

    same(page->text(), std::string{"siano szpilka siano szpilka siano"});
}

// Alt+L: okno z numerem bieżącego wiersza (od jedynki, jak w wierszu stanu), Enter skacze;
// za końcem na ostatni, nie-liczba nic. Ctrl+U cofa, Alt+R ponawia — klawisze mcedit.
TRIAL("Edytor: Alt+L skacze do wiersza, Ctrl+U cofa, Alt+R ponawia") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    {
        std::ofstream out{where / "wiersze.txt"};

        for (int line = 1; line <= 50; ++line) out << "w" << line << "\n";
    }

    EditScreen one{settings};

    one.edit(where / "wiersze.txt");
    ought(edited(loop, one));

    const std::shared_ptr<talcite::ui::Editor>& page = one.draft()->editor();

    // Okno stoi na bieżącym wierszu: pierwszym.
    ought(pressed(one, U'l', talcite::ui::Mods{.alt = true}));
    ought(one.modals()->current() != nullptr);
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Go to line"));

    ought(pressed(one, talcite::ui::Code::backspace));
    typed(one, "30");
    ought(pressed(one, talcite::ui::Code::enter));

    ought(one.modals()->current() == nullptr);
    same(page->line(), std::size_t{29});
    ought(read(one.render({{0, 0}, {80, 24}}), 1).find("30:1") != std::string::npos);

    // Za końcem: ostatni wiersz z treścią (plik kończy się enterem, więc to `w50`).
    ought(pressed(one, U'l', talcite::ui::Mods{.alt = true}));
    ought(pressed(one, talcite::ui::Code::backspace));
    ought(pressed(one, talcite::ui::Code::backspace));
    typed(one, "9999");
    ought(pressed(one, talcite::ui::Code::enter));

    same(page->line(), std::size_t{49});

    // Nie-liczba i zero: nic. Ze środka dokumentu — z końca „x" przeliczone na liczbę też
    // wylądowałoby na ostatnim wierszu i próba by tego nie odróżniła.
    page->line(9);

    for (const char* wrong : {"x", "0"}) {
        ought(pressed(one, U'l', talcite::ui::Mods{.alt = true}));
        ought(pressed(one, talcite::ui::Code::backspace));
        ought(pressed(one, talcite::ui::Code::backspace));
        typed(one, wrong);
        ought(pressed(one, talcite::ui::Code::enter));

        same(page->line(), std::size_t{9});
    }

    // Ctrl+U i Alt+R.
    page->line(0);
    typed(one, "Z");

    ought(page->dirty());
    ought(pressed(one, U'u', talcite::ui::Mods{.ctrl = true}));
    ought(!page->dirty());
    ought(pressed(one, U'r', talcite::ui::Mods{.alt = true}));
    ought(page->dirty());
    ought(pressed(one, U'u', talcite::ui::Mods{.ctrl = true}));
    ought(!page->dirty());

    // Klawisze z tabeli czynności: przy literze Shift się nie liczy (wielka litera to ta sama
    // czynność), a Ctrl i Alt — dokładnie: ani Alt+U, ani Ctrl+Alt+U nie cofa.
    typed(one, "Z");

    const std::string before = page->text();

    (void)pressed(one, U'u', talcite::ui::Mods{.alt = true});
    same(page->text(), before);
    (void)pressed(one, U'u', talcite::ui::Mods{.ctrl = true, .alt = true});
    same(page->text(), before);

    ought(pressed(one, U'U', talcite::ui::Mods{.ctrl = true, .shift = true}));
    ought(!page->dirty());
}

// --- Ustawienia i menu ---------------------------------------------------------------------------

// Zawijanie i pasek przewijania idą na stronę talcite z urodzenia, przy każdym czytaniu pliku
// i przy `tune` — to woła `Program`, gdy panele zgłoszą zatwierdzone opcje. Rozwijanie menu
// od F9 tak samo. Domyślnie wszystko wyłączone.
TRIAL("Edytor: ustawienia przy urodzeniu, przy czytaniu pliku i przy tune") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    EditScreen one{settings};

    const std::shared_ptr<talcite::ui::Editor>& page = one.draft()->editor();

    ought(!page->wrapped());
    ought(!page->scrollbar());
    ought(!one.menubar()->dropdown());

    // Przy czytaniu pliku — z magazynu.
    settings.set("editor", "wrap", true);

    one.edit(where / "plik.txt");
    ought(edited(loop, one));
    ought(page->wrapped());
    ought(!page->scrollbar());

    // Przy `tune` — od razu, bez ponownego czytania.
    settings.set("editor", "scrollbar", true);
    settings.set("editor", "wrap", false);
    settings.set("appearance", "dropdown", true);

    std::error_code why;

    std::filesystem::create_directories(twa::skins::where(), why);
    std::ofstream{twa::skins::where() / "proba-edytor.json", std::ios::binary}
        << R"({"styles":{"twa.normal":{"foreground":"brightred"}}})";

    ought(one.skin().style("talcite.normal").foreground.transparent);

    // Skórkę daje program — ta sama, którą noszą panele; edytor jej nie czyta.
    one.tune(twa::skins::read("proba-edytor").await());

    ought(page->scrollbar());
    ought(!page->wrapped());
    ought(one.menubar()->dropdown());

    const talcite::Style got = one.skin().style("talcite.normal");

    ought(!got.foreground.transparent);
    same(static_cast<int>(got.foreground.red), 255);

    std::filesystem::remove(twa::skins::where() / "proba-edytor.json", why);

    // Rozwijanie działa: F9 otwiera od razu pierwsze menu.
    ought(pressed(one, talcite::ui::Code::f9));
    ought(unfolded(*one.menubar()) == one.menubar()->menus()[0].get());
    ought(pressed(one, talcite::ui::Code::escape));

    settings.reset();

    // Urodzenie z ustawieniami, które już są.
    settings.set("editor", "scrollbar", true);
    settings.set("appearance", "dropdown", true);

    EditScreen other{settings};

    ought(other.draft()->editor()->scrollbar());
    ought(other.menubar()->dropdown());
}

// Menu edytora: własny pasek nad kartką (`File Edit Search`). F9 bierze pasek, litera tytułu
// rozwija menu, pozycja robi to samo, co jej klawisz — tu cofanie, skok do wiersza i wyjście.
// F1 to pomoc, jak w mcedit.
TRIAL("Edytor: menu — F9, litery tytułów, pozycje wołają te same czynności co klawisze; F1 pomoc") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    EditScreen one{settings};
    Heard heard{one};

    one.edit(where / "plik.txt");
    ought(edited(loop, one));

    const std::shared_ptr<talcite::ui::Editor>& page = one.draft()->editor();

    ought(read(one.render({{0, 0}, {80, 24}}), 0).find("File  Edit  Search") != std::string::npos);
    same(one.menubar()->menus().size(), std::size_t{4});

    // Pozycja `Undo` cofa to, co wpisano: F9, `E`, `U`.
    page->insert("Z");

    ought(page->dirty());
    ought(pressed(one, talcite::ui::Code::f9));
    ought(one.menubar()->current() != nullptr);
    ought(unfolded(*one.menubar()) == nullptr);
    ought(pressed(one, U'E'));
    ought(unfolded(*one.menubar()) == one.menubar()->menus()[1].get());
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Copy to clipboard"));
    ought(pressed(one, U'U'));
    ought(!page->dirty());
    ought(one.menubar()->current() == nullptr);
    ought(page->focused());

    // `Search` → `Go to line...`: to samo okno, co Alt+L.
    ought(pressed(one, talcite::ui::Code::f9));
    ought(pressed(one, U'S'));
    ought(pressed(one, U'G'));
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Go to line"));
    ought(pressed(one, talcite::ui::Code::escape));
    ought(one.modals()->current() == nullptr);

    // Pola F1 i F9 w pasku klawiszy działają.
    const auto& items = one.legend()->items();

    ought(items.size() > 8 && items[0]->enabled() && items[8]->enabled());

    items[8]->pick();
    ought(one.menubar()->current() != nullptr);
    items[8]->pick();
    ought(one.menubar()->current() == nullptr);

    ought(pressed(one, talcite::ui::Code::f1));
    ought(dynamic_cast<twa::ui::Help*>(one.modals()->current()) != nullptr);
    ought(pressed(one, talcite::ui::Code::escape));
    ought(one.modals()->current() == nullptr);

    // `File` → `Quit`: to samo, co F10.
    ought(pressed(one, talcite::ui::Code::f9));
    ought(pressed(one, U'F'));
    ought(pressed(one, U'Q'));
    same(heard.done, 1);
}

// Kartka edytora mieszka w oknie, a okno w pojemniku okien — dziś jedno i pełne, więc na ekranie
// nie widać różnicy. Miejsce na drugie okno jest już zrobione.
TRIAL("Edytor: kartka siedzi w pełnym oknie") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    EditScreen one{settings};

    same(one.windows()->many(), std::size_t{1});

    talcite::ui::Window* window = one.windows()->current();

    ought(window != nullptr);
    ought(window->full());

    // Okno → ramka → kartka. Pełne okno ramki nie rysuje: krawędzie są wyłączone, więc widać sam
    // tekst i wiersz stanu, jak przy jednym pliku.
    ought(window->children().many() == 1);

    auto* framed = dynamic_cast<talcite::ui::Frame*>(window->children()[0].get());

    ought(framed != nullptr);
    (void)one.render({{0, 0}, {80, 24}});
    ought(!framed->top() && !framed->bottom() && !framed->left() && !framed->right());
    ought(framed->children().many() == 1 && framed->children()[0].get() == one.draft().get());

    one.edit(where / "plik.txt");
    ought(edited(loop, one));

    // Kartka dostaje cały pokój pod paskiem menu i nad paskiem klawiszy, tak jak przedtem.
    same(read(one.render({{0, 0}, {80, 24}}), 2), std::string{"abc"});
    ought(one.draft()->editor()->focused());
}

// Tytuł ramki staje **razem z zapowiedzią**, a nie dopiero wtedy, gdy plik dojdzie: okno ma
// mówić, na co czeka. Widać to w oknie postawionym, bo pełne tytułu nie rysuje. Wygląd ramki
// liczy klatka, więc sprawdzamy go po narysowaniu.
TRIAL("Edytor: postawione okno nazywa plik, zanim ten dojdzie") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    EditScreen one{settings};

    // Okno siada w pokoju, który już zna swój rozmiar — inaczej dostałoby rozmiar najmniejszy
    // z możliwych i tytuł nie miałby się gdzie zmieścić.
    (void)one.render({{0, 0}, {80, 24}});

    // Pusta kartka w postawionym oknie przyjmuje pierwszy plik u siebie.
    one.fullscreen();

    talcite::ui::Window* window = one.windows()->current();

    ought(window != nullptr && !window->full());

    one.edit(where / "plik.txt");

    ought(one.draft()->awaiting());

    auto* framed = dynamic_cast<talcite::ui::Frame*>(window->children()[0].get());

    ought(framed != nullptr);
    (void)one.render({{0, 0}, {80, 24}});
    same(framed->title(), std::string{"plik.txt"});
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "plik.txt"));

    ought(edited(loop, one));
    same(framed->title(), std::string{"plik.txt"});
}

// --- Tryb strzałek: Window → Move i Window → Resize ----------------------------------------------

namespace {

// Postawione okno z plikiem, na ekranie 80×24: pokój okien to 80×22 (pasek menu i pasek klawiszy),
// okno staje w lewym górnym rogu na trzech czwartych pokoju.
talcite::ui::Frame* seated(talcite::Loop& loop, EditScreen& one) {
    one.edit(nook() / "plik.txt");
    ought(edited(loop, one));

    (void)one.render({{0, 0}, {80, 24}});

    one.fullscreen();

    return dynamic_cast<talcite::ui::Frame*>(one.windows()->current()->children()[0].get());
}

}

// Strzałka przesuwa okno o kratkę, Enter kończy, a póki tryb trwa, **nic innego nie dochodzi**:
// ani pisanie, ani strzałka z Shiftem, ani F9, ani F10. Ramka ma na ten czas barwę trybu.
TRIAL("Edytor: Move — strzałki przesuwają okno, reszta przepada, Enter kończy") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    talcite::ui::Frame* frame = seated(loop, one);
    talcite::ui::Window* window = one.windows()->current();

    ought(frame != nullptr);
    (void)one.render({{0, 0}, {80, 24}});
    same(frame->role(), std::string{"twa.editor.frame.active"});
    same(window->seat().at.x, 0);
    same(window->seat().size.wide, 60);

    one.move();

    ought(one.modals()->current() != nullptr);
    (void)one.render({{0, 0}, {80, 24}});
    same(frame->role(), std::string{"twa.editor.frame.drag"});

    ought(pressed(one, talcite::ui::Code::right));
    ought(pressed(one, talcite::ui::Code::down));
    ought(pressed(one, talcite::ui::Code::down));
    same(window->seat().at.x, 1);
    same(window->seat().at.y, 2);

    ought(pressed(one, talcite::ui::Code::up));
    ought(pressed(one, talcite::ui::Code::left));
    same(window->seat().at.x, 0);
    same(window->seat().at.y, 1);

    // Przesuwanie nie rusza rozmiaru.
    same(window->seat().size.wide, 60);

    // Strzałka z Shiftem, litera, F9 i F10 — wszystko połknięte.
    ought(pressed(one, talcite::ui::Code::right, {.shift = true}));
    same(window->seat().at.x, 0);

    typed(one, "x");
    ought(!one.draft()->editor()->dirty());

    ought(pressed(one, talcite::ui::Code::f9));
    ought(one.menubar()->current() == nullptr);
    ought(unfolded(*one.menubar()) == nullptr);

    ought(pressed(one, talcite::ui::Code::f10));
    same(one.modals()->many(), std::size_t{1});
    same(one.many(), std::size_t{1});

    // Enter kończy: ramka wraca do swojej barwy, ognisko do kartki, a strzałka idzie już do tekstu.
    ought(pressed(one, talcite::ui::Code::enter));

    ought(one.modals()->current() == nullptr);
    (void)one.render({{0, 0}, {80, 24}});
    same(frame->role(), std::string{"twa.editor.frame.active"});
    ought(one.draft()->editor()->focused());

    ought(pressed(one, talcite::ui::Code::right));
    same(window->seat().at.x, 0);
    same(one.draft()->editor()->cursor(), std::size_t{1});
}

// Zmiana rozmiaru trzyma lewy górny róg i nie schodzi poniżej 12×4 — tyle, co najmniejsze okno
// mcedita. Esc tylko kończy tryb; edytora nie zamyka.
TRIAL("Edytor: Resize — strzałki zmieniają rozmiar do 12×4, Esc kończy i nic więcej") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    talcite::ui::Frame* frame = seated(loop, one);
    talcite::ui::Window* window = one.windows()->current();

    one.resize();

    (void)one.render({{0, 0}, {80, 24}});
    same(frame->role(), std::string{"twa.editor.frame.drag"});

    for (int step = 0; step < 100; ++step) {
        (void)pressed(one, talcite::ui::Code::left);
        (void)pressed(one, talcite::ui::Code::up);
    }

    same(window->seat().size.wide, 12);
    same(window->seat().size.high, 4);

    ought(pressed(one, talcite::ui::Code::right));
    ought(pressed(one, talcite::ui::Code::down));
    same(window->seat().size.wide, 13);
    same(window->seat().size.high, 5);

    // Róg stoi.
    same(window->seat().at.x, 0);
    same(window->seat().at.y, 0);

    ought(pressed(one, talcite::ui::Code::escape));

    ought(one.modals()->current() == nullptr);
    (void)one.render({{0, 0}, {80, 24}});
    same(frame->role(), std::string{"twa.editor.frame.active"});
    same(one.many(), std::size_t{1});
    same(one.draft()->where().filename(), stdfs::path{"plik.txt"});
}

// Pełne okno w tryb nie wchodzi — jak w mcedicie. Postawione wchodzi, a kliknięcie gdziekolwiek
// tryb kończy.
TRIAL("Edytor: pełne okno nie wchodzi w tryb, a kliknięcie go kończy") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    EditScreen one{settings};

    one.edit(where / "plik.txt");
    ought(edited(loop, one));

    (void)one.render({{0, 0}, {80, 24}});

    one.move();
    one.resize();

    ought(one.modals()->current() == nullptr);

    one.fullscreen();

    auto* frame = dynamic_cast<talcite::ui::Frame*>(one.windows()->current()->children()[0].get());

    one.move();

    ought(one.modals()->current() != nullptr);

    // Mysz trafia w to, co stoi na ekranie, więc zasłona musi być raz narysowana.
    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::ClickEvent what{{70, 20}, talcite::ui::Mouse::left};

    (void)one.dispatch(what);

    ought(one.modals()->current() == nullptr);
    (void)one.render({{0, 0}, {80, 24}});
    same(frame->role(), std::string{"twa.editor.frame.active"});
}

// Obie pozycje stoją w menu `Window`, z literami z `Lang`.
TRIAL("Edytor: Window → Move i Resize z menu") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    talcite::ui::Frame* frame = seated(loop, one);
    talcite::ui::Window* window = one.windows()->current();

    ought(pressed(one, talcite::ui::Code::f9));
    ought(pressed(one, U'w'));
    ought(pressed(one, U'm'));

    (void)one.render({{0, 0}, {80, 24}});
    same(frame->role(), std::string{"twa.editor.frame.drag"});

    ought(pressed(one, talcite::ui::Code::right));
    same(window->seat().at.x, 1);
    same(window->seat().size.wide, 60);

    ought(pressed(one, talcite::ui::Code::enter));

    ought(pressed(one, talcite::ui::Code::f9));
    ought(pressed(one, U'w'));
    ought(pressed(one, U'r'));

    ought(pressed(one, talcite::ui::Code::right));
    same(window->seat().at.x, 1);
    same(window->seat().size.wide, 61);

    ought(pressed(one, talcite::ui::Code::enter));
    ought(one.modals()->current() == nullptr);
}

// Na ciasnym ekranie trzy czwarte pokoju to mniej niż najmniejsze okno — wtedy okno staje
// w najmniejszym rozmiarze, a nie mniejszym.
TRIAL("Edytor: postawione okno nie jest mniejsze niż 12×4") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    one.edit(nook() / "plik.txt");
    ought(edited(loop, one));

    (void)one.render({{0, 0}, {14, 8}});

    one.fullscreen();

    same(one.windows()->current()->seat().size.wide, 12);
    same(one.windows()->current()->seat().size.high, 4);
}

// --- Okno bieżące i pozostałe --------------------------------------------------------------------

namespace {

talcite::ui::Frame* frame(EditScreen& one, std::size_t which) {
    return dynamic_cast<talcite::ui::Frame*>(one.draft(which)->parent());
}

// Dwa pliki, każdy w oknie postawionym; drugi otwarty jest bieżący i stoi schodkiem niżej.
void pair(talcite::Loop& loop, EditScreen& one) {
    const stdfs::path where = nook();

    std::ofstream{where / "drugi.txt"} << "def";

    one.edit(where / "plik.txt");
    ought(edited(loop, one));

    (void)one.render({{0, 0}, {80, 24}});

    one.fullscreen();
    one.edit(where / "drugi.txt");
    ought(edited(loop, one));
    one.fullscreen();

    (void)one.render({{0, 0}, {80, 24}});
}

}

// Jak w mcedicie: ramka okna bieżącego ma podwójną linię i barwę `editframeactive`, pozostałe —
// pojedynczą i `editframe`. Zmiana bieżącego przestawia obie przy najbliższej klatce.
TRIAL("Edytor: bieżące okno ma podwójną linię i swoją barwę, pozostałe pojedynczą") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    pair(loop, one);

    same(frame(one, 0)->role(), std::string{"twa.editor.frame"});
    ought(frame(one, 0)->border() == talcite::ui::Border::thin);
    same(frame(one, 1)->role(), std::string{"twa.editor.frame.active"});
    ought(frame(one, 1)->border() == talcite::ui::Border::twin);

    one.next();

    (void)one.render({{0, 0}, {80, 24}});

    same(frame(one, 0)->role(), std::string{"twa.editor.frame.active"});
    ought(frame(one, 0)->border() == talcite::ui::Border::twin);
    same(frame(one, 1)->role(), std::string{"twa.editor.frame"});
    ought(frame(one, 1)->border() == talcite::ui::Border::thin);

    // W trybie strzałek okno jest bieżące, więc linia zostaje podwójna — zmienia się barwa.
    one.move();

    (void)one.render({{0, 0}, {80, 24}});

    same(frame(one, 0)->role(), std::string{"twa.editor.frame.drag"});
    ought(frame(one, 0)->border() == talcite::ui::Border::twin);

    ought(pressed(one, talcite::ui::Code::enter));

    (void)one.render({{0, 0}, {80, 24}});

    same(frame(one, 0)->role(), std::string{"twa.editor.frame.active"});
}

// Bieżące okno zmienia także talcite, bez wiedzy twa: kliknięcie w ramkę niższego okna podnosi
// je w `Window::handle`. Ramki i tak idą za tym, bo liczy je klatka.
TRIAL("Edytor: kliknięcie w ramkę niższego okna przestawia ramki bez udziału twa") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    pair(loop, one);

    // Lewa krawędź pierwszego okna: drugie stoi dwie kolumny dalej, więc jej nie zakrywa.
    talcite::ui::ClickEvent what{{0, 5}, talcite::ui::Mouse::left};

    (void)one.dispatch(what);

    (void)one.render({{0, 0}, {80, 24}});

    ought(one.draft() == one.draft(0));
    same(frame(one, 0)->role(), std::string{"twa.editor.frame.active"});
    ought(frame(one, 0)->border() == talcite::ui::Border::twin);
    same(frame(one, 1)->role(), std::string{"twa.editor.frame"});
    ought(frame(one, 1)->border() == talcite::ui::Border::thin);
}

// Zamknięte okno ginie razem ze swoją kartką. Uchwyt kliknięcia na kartce trzymał kiedyś okno
// mocno, a okno trzymało kartkę — i przez to koło zamknięte okno żyło do końca programu.
TRIAL("Edytor: zamknięte okno ginie razem z kartką") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    pair(loop, one);

    const std::weak_ptr<twa::ui::Draft> gone = one.draft(1);

    one.close();

    for (int turns = 0; turns < 20; ++turns) (void)loop.turn();

    (void)one.render({{0, 0}, {80, 24}});

    same(one.many(), std::size_t{1});
    ought(gone.expired());
}

// Ekran ginie razem ze swoimi oknami. Okno trzymało kiedyś zasłony mocno, a zasłony — przez
// legendę, stos i pojemnik okien — trzymają okno; przez to koło żaden ekran edytora nie ginął.
TRIAL("Edytor: ekran ginie razem ze swoimi oknami") {
    const twa::Settings settings;

    talcite::Loop loop;

    auto one = std::make_shared<EditScreen>(settings);

    pair(loop, *one);

    const std::weak_ptr<twa::ui::Draft> first = one->draft(0);
    const std::weak_ptr<twa::ui::Draft> second = one->draft(1);

    one.reset();

    for (int turns = 0; turns < 20; ++turns) (void)loop.turn();

    ought(first.expired());
    ought(second.expired());
}

// Komunikat o pliku nie do otwarcia żyje na zasłonach, nie w oknie, więc okno może zejść przed
// nim — tu ekran odchodzi i zamyka okna po kolei. Zamknięcie komunikatu zastaje wtedy pustkę
// i nic nie robi.
TRIAL("Edytor: komunikat o pliku przeżywa swoje okno") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    EditScreen one{settings};
    Heard heard{one};

    one.edit(where / "plik.txt");
    ought(edited(loop, one));

    one.edit(where / "nie-ma.txt");

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));
    same(one.many(), std::size_t{2});

    one.leave();

    same(one.many(), std::size_t{1});

    same(heard.done, 1);

    one.modals()->close();

    ought(one.modals()->current() == nullptr);
    same(one.many(), std::size_t{1});
    same(heard.done, 1);
}

// --- Schowek -------------------------------------------------------------------------------------

// Ctrl+Ins, Shift+Del i Shift+Ins robi sam edytor talcite; tabela klawiszy ma je tylko dla menu
// i podpowiedzi. Gdyby uchwyt ekranu brał je także, klawisz schowka wciśnięty w oknie szukania
// sięgałby do kartki pod spodem: kopiował jej zaznaczenie i wklejał w nią.
TRIAL("Edytor: klawisze schowka robi kartka, a w oknie szukania kartki nie ruszają") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    const auto pocket = std::make_shared<Pocket>();

    EditScreen one{settings, talcite::Seam<talcite::Clipboard>{pocket}};

    one.edit(where / "plik.txt");
    ought(edited(loop, one));

    const std::shared_ptr<talcite::ui::Editor>& page = one.draft()->editor();

    page->selection().set(0, 2);

    ought(pressed(one, talcite::ui::Code::insert, talcite::ui::Mods{.ctrl = true}));
    same(pocket->kept.value_or(""), std::string{"ab"});
    same(pocket->copies, 1);

    page->cursor(3);

    ought(pressed(one, talcite::ui::Code::insert, talcite::ui::Mods{.shift = true}));
    same(page->text(), std::string{"abcab"});

    page->selection().set(0, 1);

    ought(pressed(one, talcite::ui::Code::f7));
    ought(one.modals()->current() != nullptr);

    (void)pressed(one, talcite::ui::Code::insert, talcite::ui::Mods{.ctrl = true});
    (void)pressed(one, talcite::ui::Code::insert, talcite::ui::Mods{.shift = true});
    (void)pressed(one, talcite::ui::Code::remove, talcite::ui::Mods{.shift = true});

    same(pocket->copies, 1);
    same(page->text(), std::string{"abcab"});

    ought(pressed(one, talcite::ui::Code::escape));
    ought(one.modals()->current() == nullptr);
}

// --- Mysz na ramce: ikony, dwuklik, ciągnięcie ----------------------------------------------------
//
// Układ z `pair`: pokój okien zaczyna się w wierszu 1 (nad nim pasek menu). Pierwsze okno stoi
// w (0, 1), drugie — bieżące — schodkiem niżej, w (2, 2); oba mają 60×16. Ikony drugiego leżą
// w wierszu 2: `[` w kolumnie 54, pełnia w 55, `][` w 56–57, zamknięcie w 58, `]` w 59.

namespace {

void clicked(EditScreen& one, talcite::ui::Spot where) {
    talcite::ui::ClickEvent what{where, talcite::ui::Mouse::left};

    (void)one.dispatch(what);
}

void mouse(EditScreen& one, talcite::ui::Spot where, talcite::ui::Press press) {
    talcite::ui::MouseEvent what{where, press, talcite::ui::Mouse::left};

    (void)one.dispatch(what);
}

}

// Ikony stoją na górnej krawędzi okna postawionego, w barwie jego ramki; prawy dolny róg niesie
// znacznik — pojedynczy róg w barwie trybu. Pełne okno nie ma ani jednego, ani drugiego.
TRIAL("Edytor: ikony i znacznik rogu na oknie postawionym, pełne ich nie ma") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    pair(loop, one);

    const talcite::ui::Skin& look = one.skin();
    const View made = one.render({{0, 0}, {80, 24}});

    same(made.at({54, 2}).letter, U'[');
    same(made.at({55, 2}).letter, look.glyph("twa.editor.window.full"));
    same(made.at({56, 2}).letter, U']');
    same(made.at({57, 2}).letter, U'[');
    same(made.at({58, 2}).letter, look.glyph("twa.editor.window.close"));
    same(made.at({59, 2}).letter, U']');
    ought(made.at({58, 2}).style == look.style("twa.editor.frame.active"));

    same(made.at({61, 17}).letter, look.glyph("talcite.line.thin.lower.right"));
    ought(made.at({61, 17}).style == look.style("twa.editor.frame.drag"));

    one.fullscreen();

    const View whole = one.render({{0, 0}, {80, 24}});

    ought(whole.at({55, 2}).letter != look.glyph("twa.editor.window.full") ||
          whole.at({54, 2}).letter != U'[');
    ought(whole.at({79, 22}).letter != look.glyph("talcite.line.thin.lower.right"));
}

// Klik w `X` zamyka okno — z pytaniem, gdy plik jest brudny — a klik w `*` przełącza pełnię.
// Każda ikona łapie też kratkę obok z każdej strony, jak w mcedicie.
TRIAL("Edytor: klik w X zamyka okno, klik w gwiazdkę przełącza pełnię") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    pair(loop, one);

    // Klik w dolną krawędź pod ikoną to nie ikona.
    clicked(one, {58, 17});

    ought(one.modals()->current() == nullptr);
    same(one.many(), std::size_t{2});

    // Brudny plik: zamknięcie pyta i nic nie zamyka, póki nie padnie odpowiedź. Kratka przed
    // ikoną i kratka za nią łapią tak samo.
    typed(one, "Z");
    clicked(one, {57, 2});

    ought(one.modals()->current() != nullptr);
    same(one.many(), std::size_t{2});

    ought(pressed(one, talcite::ui::Code::escape));
    ought(one.modals()->current() == nullptr);

    clicked(one, {59, 2});

    ought(one.modals()->current() != nullptr);

    // „Nie" — wyjdź, tracąc zmiany.
    ought(pressed(one, U'n'));

    same(one.many(), std::size_t{1});

    // Zostało pierwsze okno, w (0, 1): jego gwiazdka leży w kolumnie 53, łapie od 52 do 54.
    (void)one.render({{0, 0}, {80, 24}});

    clicked(one, {54, 1});

    ought(one.windows()->current()->full());
}

// Wciśnięcie na ikonie nie zaczyna przesuwania: okno stoi, a puszczenie gdzie indziej nie jest
// kliknięciem, więc okno zostaje otwarte.
TRIAL("Edytor: wciśnięcie na ikonie nie ciągnie okna") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    pair(loop, one);

    talcite::ui::Window* window = one.windows()->current();

    mouse(one, {58, 2}, talcite::ui::Press::down);

    ought(!window->dragged());

    mouse(one, {40, 10}, talcite::ui::Press::move);
    mouse(one, {40, 10}, talcite::ui::Press::up);

    same(window->seat().at.x, 2);
    same(window->seat().at.y, 1);
    same(one.many(), std::size_t{2});
}

// Dwuklik w górny wiersz przełącza pełnię; dwuklik w tekst należy do edytora.
TRIAL("Edytor: dwuklik w górny wiersz przełącza pełnię") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    pair(loop, one);

    talcite::ui::Window* window = one.windows()->current();

    talcite::ui::DoubleClickEvent inside{{20, 5}, talcite::ui::Mouse::left};

    (void)one.dispatch(inside);

    ought(!window->full());

    // Lewa krawędź to też ramka, ale nie górna.
    talcite::ui::DoubleClickEvent edge{{2, 5}, talcite::ui::Mouse::left};

    (void)one.dispatch(edge);

    ought(!window->full());

    talcite::ui::DoubleClickEvent top{{20, 2}, talcite::ui::Mouse::left};

    (void)one.dispatch(top);

    ought(window->full());
}

// Ciągnięcie za górną krawędź przesuwa okno, a na jego czas ramka ma barwę trybu i znacznika rogu
// nie ma — cała ramka jest w tej barwie.
TRIAL("Edytor: ciągnięcie za krawędź przesuwa okno w barwie trybu") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    pair(loop, one);

    talcite::ui::Window* window = one.windows()->current();

    mouse(one, {20, 2}, talcite::ui::Press::down);

    ought(window->dragged());

    mouse(one, {30, 6}, talcite::ui::Press::move);

    same(window->seat().at.x, 12);
    same(window->seat().at.y, 5);

    (void)one.render({{0, 0}, {80, 24}});

    same(frame(one, 1)->role(), std::string{"twa.editor.frame.drag"});

    mouse(one, {30, 6}, talcite::ui::Press::up);

    (void)one.render({{0, 0}, {80, 24}});

    same(frame(one, 1)->role(), std::string{"twa.editor.frame.active"});
}

// Barwy ikon i znacznika na skórce, w której role ramki są różne: ikony mają barwę ramki swojego
// okna, znacznik — barwę trybu, a w trakcie ciągnięcia znacznika nie ma, bo cała ramka ma tę barwę
// i róg jest zwykłym rogiem.
TRIAL("Edytor: ikony w barwie ramki, znacznik w barwie trybu i nie w trakcie ciągnięcia") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    pair(loop, one);

    const auto tinted = [](std::uint8_t red) {
        talcite::Style made;

        made.foreground.transparent = false;
        made.foreground.red = red;

        return made;
    };

    one.skin(talcite::ui::Skin{{{"twa.editor.frame", tinted(10)},
                                {"twa.editor.frame.active", tinted(20)},
                                {"twa.editor.frame.drag", tinted(30)}}});

    View made = one.render({{0, 0}, {80, 24}});

    ought(made.at({58, 2}).style == tinted(20));
    ought(made.at({61, 17}).style == tinted(30));
    same(made.at({61, 17}).letter, one.skin().glyph("talcite.line.thin.lower.right"));

    // Po przejściu na pierwsze okno — w (0, 1), zamknięcie w kolumnie 56 — jego ikony mają barwę
    // okna bieżącego.
    one.previous();

    made = one.render({{0, 0}, {80, 24}});

    ought(made.at({56, 1}).style == tinted(20));

    // Ciągnięcie: znacznika nie ma, róg jest rogiem ramki bieżącego okna.
    mouse(one, {20, 1}, talcite::ui::Press::down);

    made = one.render({{0, 0}, {80, 24}});

    ought(one.windows()->current()->dragged());
    same(made.at({59, 16}).letter, one.skin().glyph("talcite.line.twin.lower.right"));
    ought(made.at({59, 16}).style == tinted(30));

    mouse(one, {20, 1}, talcite::ui::Press::up);
}

// --- Ikony pełnego okna w wierszu paska menu -----------------------------------------------------
//
// Ekran 80×24: ikony pełnego okna stoją w wierszu 0, w kolumnach 74–79 — `[` 74, pełnia 75,
// `][` 76–77, zamknięcie 78, `]` 79.

// Pełne okno ma ikony w pasku menu, w barwie paska stanu; postawione — na ramce, a pasek jest pusty.
TRIAL("Edytor: pełne okno ma ikony w wierszu paska menu") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    one.edit(nook() / "plik.txt");
    ought(edited(loop, one));

    talcite::Style tone;

    tone.foreground.transparent = false;
    tone.foreground.blue = 200;

    one.skin(talcite::ui::Skin{{{"twa.status", tone}}});

    const talcite::ui::Skin& look = one.skin();

    View made = one.render({{0, 0}, {80, 24}});

    same(made.at({74, 0}).letter, U'[');
    same(made.at({75, 0}).letter, look.glyph("twa.editor.window.full"));
    same(made.at({76, 0}).letter, U']');
    same(made.at({77, 0}).letter, U'[');
    same(made.at({78, 0}).letter, look.glyph("twa.editor.window.close"));
    same(made.at({79, 0}).letter, U']');
    ought(made.at({78, 0}).style == tone);

    one.fullscreen();

    made = one.render({{0, 0}, {80, 24}});

    ought(made.at({74, 0}).letter != U'[' || made.at({79, 0}).letter != U']');
}

// Klik w pierwsze trzy kratki przełącza pełnię, w ostatnie trzy zamyka — z pytaniem przy brudnym
// pliku. Klik w pasek poza ikonami nie robi nic nowego, a bez pełnego okna ikony nic nie łapią.
TRIAL("Edytor: ikony w pasku przełączają pełnię i zamykają") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    pair(loop, one);

    talcite::ui::Window* two = one.windows()->current();

    // Oba postawione: w pasku nic.
    clicked(one, {76, 0});

    ought(!two->full());
    same(one.many(), std::size_t{2});

    one.fullscreen();

    ought(two->full());

    (void)one.render({{0, 0}, {80, 24}});

    clicked(one, {60, 0});

    ought(two->full());
    same(one.many(), std::size_t{2});

    clicked(one, {74, 0});

    ought(!two->full());

    one.fullscreen();

    (void)one.render({{0, 0}, {80, 24}});

    typed(one, "Z");
    clicked(one, {77, 0});

    ought(one.modals()->current() != nullptr);
    same(one.many(), std::size_t{2});

    ought(pressed(one, U'n'));

    same(one.many(), std::size_t{1});
}

// Pełne okno pod postawionym dalej ma swoje ikony w pasku — jak w mcedicie — a klik w nie
// podnosi je, zanim coś zrobi.
TRIAL("Edytor: ikony w pasku należą do najwyższego pełnego okna, nawet pod postawionym") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    pair(loop, one);

    one.previous();
    one.fullscreen();

    talcite::ui::Window* under = one.windows()->current();

    ought(under->full());

    one.next();

    ought(!under->current());

    (void)one.render({{0, 0}, {80, 24}});

    clicked(one, {76, 0});

    ought(under->current());
    ought(!under->full());
}

// Dwa pełne okna: ikony należą do wierzchniego. Prawy przycisk nic nie robi; dwuklik to drugie
// kliknięcie, więc po pierwszym, które zdjęło pełnię z wierzchniego, drugie trafia w ikony tego,
// które zostało pełne — jak w mcedicie, gdzie działa każde wciśnięcie.
TRIAL("Edytor: ikony w pasku przy dwóch pełnych oknach, prawy przycisk i dwuklik") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    pair(loop, one);

    talcite::ui::Window* upper = one.windows()->current();

    one.fullscreen();
    one.previous();

    talcite::ui::Window* lower = one.windows()->current();

    one.fullscreen();
    one.next();

    ought(upper->current() && upper->full() && lower->full());

    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::ClickEvent right{{74, 0}, talcite::ui::Mouse::right};

    (void)one.dispatch(right);

    ought(upper->full() && lower->full());

    clicked(one, {74, 0});

    ought(!upper->full());
    ought(lower->full());

    talcite::ui::DoubleClickEvent twice{{74, 0}, talcite::ui::Mouse::left};

    (void)one.dispatch(twice);

    ought(lower->current());
    ought(!lower->full());
}

// Język na żywo: `tune` składa pasek menu i pasek klawiszy z bieżącego `Lang` — nie dokłada, tylko
// składa od nowa, więc menu i pól jest tyle, ile było.
TRIAL("Edytor: tune składa menu i pasek klawiszy z bieżącego języka") {
    twa::Settings settings;

    talcite::Loop loop;

    std::error_code why;

    std::filesystem::create_directories(twa::Lang::where(), why);
    std::ofstream{twa::Lang::where() / "xx-PL.json", std::ios::binary}
        << R"({"editmenu":{"file":{"text":"Plik"}},"edit":{"quit":"Wyjdź"}})";

    EditScreen one{settings};

    const std::size_t menus = one.menubar()->menus().size();
    const std::size_t fields = one.legend()->items().size();

    ought(!anywhere(one.render({{0, 0}, {80, 24}}), "Plik"));

    same(outcome(loop, twa::Lang::instance().read("xx-PL")), std::string{});

    one.tune(one.skin());

    const View shown = one.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Plik"));
    ought(anywhere(shown, "Wyjdź"));
    same(one.menubar()->menus().size(), menus);
    same(one.legend()->items().size(), fields);

    // Pozycje menu działają i po złożeniu: F10 z paska kończy ekran jak przedtem.
    int done = 0;

    (void)one.on<twa::ui::DoneEvent>([&done](twa::ui::DoneEvent&) {
        ++done;

        return true;
    });

    one.legend()->items().back()->pick();

    same(done, 1);

    std::filesystem::remove(twa::Lang::where() / "xx-PL.json", why);

    same(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}
