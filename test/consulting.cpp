#include "twa/handbook.hpp"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/menu.hpp"
#include "talcite/menuitem.hpp"
#include "twa/codecs.hpp"
#include "twa/panels.hpp"
#include "twa/paths.hpp"
#include "twa/settings.hpp"

#include "proving.hpp"
#include "stage.hpp"

namespace {

namespace stdfs = std::filesystem;

using talcite::View;
using talcite::fs::Entry;
using talcite::fs::Kind;
using twa::Handbook;
using twa::Scene;

// Katalog z jednym plikiem i podkatalogiem, świeży przy każdym wołaniu.
stdfs::path nook() {
    const stdfs::path made = nooked("twa-podrecznik");

    stdfs::create_directories(made / "sub");

    std::ofstream{made / "plik.txt"} << "abc";

    return made;
}

bool turned(talcite::Loop& loop, const twa::ui::Panel& one, const stdfs::path& until) {
    return awaited(loop, [&one, &until] { return one.where() == until && !one.entries().empty(); });
}

// Podręcznik pod ścieżką, o którą pyta ekran — w podstawionym katalogu ustawień.
void booked(const std::string& json) {
    std::error_code why;

    stdfs::create_directories(twa::paths::user(), why);

    std::ofstream{Handbook::where(), std::ios::binary} << json;
}

void unbooked() {
    std::error_code why;

    stdfs::remove(Handbook::where(), why);
}

// Wyjście polecenia: panele nie pokazują go same — podgląd to osobny ekran — tylko mówią
// `OutputEvent` z tytułem i bajtami. Słuchamy tak, jak słucha `Program`.
struct Shown {
    std::string title;
    std::string text;
};

std::shared_ptr<std::vector<Shown>> listened(twa::ui::Panels& one) {
    auto made = std::make_shared<std::vector<Shown>>();

    (void)one.on<twa::ui::OutputEvent>([made](twa::ui::OutputEvent& what) {
        made->push_back(Shown{what.title(), talcite::text(what.what())});

        return true;
    });

    return made;
}

// Polecenie biegnie w tle, a wyjście wraca przez pętlę — obracamy, aż przyjdzie.
bool outputted(talcite::Loop& loop, const std::vector<Shown>& got) {
    return awaited(loop, [&got] { return !got.empty(); });
}

// F2 i czekanie, aż okno stanie.
bool menued(talcite::Loop& loop, twa::ui::Panels& one) {
    talcite::ui::KeyEvent menu{talcite::ui::Key{talcite::ui::Code::f2}};

    if (!one.dispatch(menu)) return false;

    return awaited(loop, [&one] { return one.modals()->current() != nullptr; });
}

// Ile skryptów poleceń leży w katalogu tymczasowym — liczymy, a nie pytamy „czy jakiś", bo
// cudzy niedokończony bieg mógł zostawić swój, a próba ma pytać tylko o własny.
std::size_t scripted() {
    std::error_code why;

    std::size_t many = 0;

    for (const stdfs::directory_entry& one : stdfs::directory_iterator{stdfs::temp_directory_path(), why}) {
        const std::string name = talcite::fs::to_string(one.path().filename());

        if (name.starts_with("twa-") && (name.ends_with(".sh") || name.ends_with(".cmd"))) ++many;
    }

    return many;
}

Entry made(const char* name, Kind kind = Kind::file, bool runnable = false) {
    Entry one;

    one.where = stdfs::path{name};
    one.kind = kind;
    one.rights = runnable ? stdfs::perms::owner_all : stdfs::perms::owner_read;

    return one;
}

// Cytowanie zależy od powłoki systemu, więc próby pytają o **treść** w cudzysłowie, nie o sam
// cudzysłów: na POSIX-ie apostrofy, w `cmd` cudzysłowy. Własne, nie `twa::quoted` — próba
// cytowania ma z czym porównać, a reszta prób nie zależy od tego, co ona sprawdza.
std::string quoted(const std::string& said) {
#ifdef _WIN32
    return "\"" + said + "\"";
#else
    return "'" + said + "'";
#endif
}

constexpr std::string_view sample = R"({
  "commands": [
    {"key": "c", "text": "Compile", "when": "file *.c & !marked", "chosen": "file *.c",
     "run": ["cc -o {name} {file}"]},
    {"key": "t", "text": "Pack", "when": "marked", "run": ["tar cf {ask:Archive} {marked}"]},
    {"text": "Always", "run": ["echo always"]}
  ]
})";

// Podręcznik z napisu — przez szew programu, jak robi to `Panels::handbook`. Krzywy tekst rzuca
// tu `Refused` przejściówki, zanim `Handbook` zobaczy cokolwiek; zły kształt rzuca w `Handbook`.
Handbook handbooked(std::string_view text) {
    return Handbook{twa::codecs::json().decoded(talcite::bytes(text))};
}

}

TRIAL("Podręcznik: plik czyta się na polecenia z klawiszem, warunkami i wierszami") {
    const Handbook one = handbooked(sample);

    same(one.commands().size(), std::size_t{3});
    same(one.commands()[0].key, std::string{"c"});
    same(one.commands()[0].text, std::string{"Compile"});
    same(one.commands()[0].when, std::string{"file *.c & !marked"});
    same(one.commands()[0].chosen, std::string{"file *.c"});
    same(one.commands()[0].run.size(), std::size_t{1});
    same(one.commands()[1].run[0], std::string{"tar cf {ask:Archive} {marked}"});
    ought(one.commands()[2].key.empty());
    ought(one.commands()[2].when.empty());

    // `view` domyślnie fałszywe — program dostaje terminal, jak w MC; prawda kieruje do podglądu.
    ought(!one.commands()[0].view);

    const Handbook viewing = handbooked(R"({"commands": [{"text": "x", "run": ["y"], "view": true}]})");

    ought(viewing.commands()[0].view);
}

// Zły kształt mówi o sobie przy czytaniu, nie przy użyciu — i po angielsku, jak każdy błąd.
TRIAL("Podręcznik: zły plik rzuca przy czytaniu") {
    threw((void)handbooked("not json"));
    threw((void)handbooked("[]"));
    threw((void)handbooked(R"({"commands": 5})"));
    threw((void)handbooked(R"({"commands": [{"run": ["x"]}]})"));
    threw((void)handbooked(R"({"commands": [{"text": "x"}]})"));
    threw((void)handbooked(R"({"commands": [{"text": "x", "run": []}]})"));
    threw((void)handbooked(R"({"commands": [{"text": "x", "run": "one line"}]})"));
    threw((void)handbooked(R"({"commands": [{"text": 7, "run": ["x"]}]})"));
    threw((void)handbooked(R"({"commands": [{"text": "x", "run": ["y"], "view": "yes"}]})"));

    const Handbook none = handbooked(R"({"commands": []})");

    ought(none.commands().empty());
}

TRIAL("Podręcznik: warunki — file, folder, kind, marked i pusty") {
    const Entry source = made("main.c");
    const Entry folder = made("src", Kind::folder);
    const Entry tool = made("run.sh", Kind::file, true);

    Scene scene;

    scene.entry = &source;
    scene.where = stdfs::path{"/home/one/project"};

    ought(twa::fits("", scene));
    ought(twa::fits("file *.c", scene));
    ought(!twa::fits("file *.h", scene));
    ought(twa::fits("file ma??.c", scene));
    ought(twa::fits("folder */project", scene));
    ought(!twa::fits("folder */other", scene));
    ought(twa::fits("kind file", scene));
    ought(!twa::fits("kind folder", scene));
    ought(!twa::fits("kind exec", scene));
    ought(!twa::fits("marked", scene));

    scene.entry = &folder;

    ought(twa::fits("kind folder", scene));
    ought(!twa::fits("kind file", scene));

    scene.entry = &tool;

    ought(twa::fits("kind exec", scene));
    ought(twa::fits("kind file", scene));

    scene.marked.push_back(&source);

    ought(twa::fits("marked", scene));

    scene.entry = nullptr;

    ought(!twa::fits("file *", scene));
    ought(!twa::fits("kind file", scene));
}

// Spójniki od lewej, bez pierwszeństwa; `!` osobno i przyklejone znaczą to samo.
TRIAL("Podręcznik: spójniki idą od lewej, a przeczenie działa osobno i przyklejone") {
    const Entry source = made("main.c");

    Scene scene;

    scene.entry = &source;

    ought(twa::fits("file *.c & !marked", scene));
    ought(twa::fits("file *.c & ! marked", scene));
    ought(!twa::fits("file *.c & marked", scene));
    ought(twa::fits("file *.h | file *.c", scene));
    ought(twa::fits("!!file *.c", scene));

    // `a | b & c` to `(a | b) & c`: prawda | prawda & fałsz = fałsz.
    ought(!twa::fits("file *.c | file *.c & marked", scene));

    // `a & b | c` to `(a & b) | c`: prawda & fałsz | prawda = prawda.
    ought(twa::fits("file *.c & marked | file *.c", scene));
}

TRIAL("Podręcznik: przedrostek other pyta o drugi panel") {
    const Entry mine = made("a.txt");
    const Entry theirs = made("b.log");

    Scene scene;

    scene.entry = &mine;
    scene.other = &theirs;
    scene.where = stdfs::path{"/left"};
    scene.other_where = stdfs::path{"/right"};
    scene.other_marked.push_back(&theirs);

    ought(twa::fits("file *.txt", scene));
    ought(twa::fits("other.file *.log", scene));
    ought(!twa::fits("other.file *.txt", scene));
    ought(twa::fits("other.folder /right", scene));
    ought(twa::fits("other.marked & !marked", scene));
    ought(twa::fits("other.kind file", scene));
}

TRIAL("Podręcznik: zły warunek rzuca, a nie milczy") {
    Scene scene;

    threw((void)twa::fits("nonsense", scene));
    threw((void)twa::fits("file", scene));
    threw((void)twa::fits("kind rock", scene));
    threw((void)twa::fits("marked &", scene));
    threw((void)twa::fits("marked marked", scene));
    threw((void)twa::fits("!", scene));
    threw((void)twa::fits("other.nonsense", scene));
}

// Jedno słowo dla powłoki: znak zamykający w środku nie może zamknąć. Na POSIX-ie apostrof wychodzi
// jako `'\''`, w `cmd` cudzysłów jako `""`.
TRIAL("Podręcznik: quoted robi z napisu jedno słowo powłoki") {
    same(twa::quoted("plain"), quoted("plain"));
    same(twa::quoted("with space"), quoted("with space"));
    same(twa::quoted(""), quoted(""));
    same(twa::quoted("a*b?"), quoted("a*b?"));

#ifdef _WIN32
    same(twa::quoted("say \"hi\""), std::string{"\"say \"\"hi\"\"\""});
    same(twa::quoted("it's"), std::string{"\"it's\""});
    same(twa::quoted("100% %PATH%"), std::string{"\"100%% %%PATH%%\""});
#else
    same(twa::quoted("it's"), std::string{"'it'\\''s'"});
    same(twa::quoted("say \"hi\""), std::string{"'say \"hi\"'"});
#endif
}

TRIAL("Podręcznik: makra podstawiają nazwy w cudzysłowie") {
    const Entry source = made("my file.c");
    const Entry second = made("two.c");

    Scene scene;

    scene.entry = &source;
    scene.where = stdfs::path{"/home/one"};

    const twa::Answers nobody;

    same(twa::expanded("cc {file}", scene, nobody), "cc " + quoted("my file.c"));
    same(twa::expanded("{name}|{ext}", scene, nobody), quoted("my file") + "|" + quoted(".c"));
    same(twa::expanded("cd {folder}", scene, nobody), "cd " + quoted("/home/one"));
    same(twa::expanded("{chosen}", scene, nobody), quoted("my file.c"));
    same(twa::expanded("[{marked}]", scene, nobody), std::string{"[]"});
    same(twa::expanded("{{literal}}", scene, nobody), std::string{"{literal}"});
    same(twa::expanded("plain text", scene, nobody), std::string{"plain text"});

    scene.marked.push_back(&source);
    scene.marked.push_back(&second);

    same(twa::expanded("{marked}", scene, nobody), quoted("my file.c") + " " + quoted("two.c"));
    same(twa::expanded("{chosen}", scene, nobody), quoted("my file.c") + " " + quoted("two.c"));

    scene.other = &second;

    same(twa::expanded("{other.file}", scene, nobody), quoted("two.c"));

    scene.entry = nullptr;

    same(twa::expanded("{file}", scene, nobody), quoted(""));
}

// `{ask:…}` bierze gotową odpowiedź — pytania zadaje wołający, zanim podstawi, a jakie, mówi
// `questions`: w kolejności, każde raz, bez nawiasów podwójnych. Makro bez odpowiedzi rzuca, jak
// niedomknięte makro przy zbieraniu pytań.
TRIAL("Podręcznik: questions zbiera pytania, ask bierze gotową odpowiedź, bez odpowiedzi rzuca") {
    Scene scene;

    const std::vector<std::string> asked =
        twa::questions("tar cf {ask:Archive name} {{ask:Not}} {ask:Where} {ask:Archive name} {{{ask:Inner}}}");

    same(asked.size(), std::size_t{3});
    same(asked[0], std::string{"Archive name"});
    same(asked[1], std::string{"Where"});
    same(asked[2], std::string{"Inner"});
    ought(twa::questions("plain {file}").empty());

    threw((void)twa::questions("{ask:What"));

    same(twa::expanded("tar cf {ask:Archive name} x", scene, twa::Answers{{"Archive name", "answer"}}),
         "tar cf " + quoted("answer") + " x");

    threw((void)twa::expanded("rm {ask:What}", scene, twa::Answers{}));
}

TRIAL("Podręcznik: nieznane makro i niedomknięty nawias rzucają") {
    Scene scene;

    threw((void)twa::expanded("{nonsense}", scene, twa::Answers{}));
    threw((void)twa::expanded("{file", scene, twa::Answers{}));
    threw((void)twa::expanded("{other.nonsense}", scene, twa::Answers{}));
}

// `shown` odsiewa po `when`, `preferred` wybiera pierwsze z pasującym `chosen` — a bez takiego
// pierwsze pokazane. Puste — nic.
TRIAL("Podręcznik: shown odsiewa po warunku, preferred wskazuje domyślne") {
    const Handbook one = handbooked(sample);
    const Entry source = made("main.c");
    const Entry text = made("notes.txt");

    Scene scene;

    scene.entry = &source;

    std::vector<const Handbook::Command*> these = one.shown(scene);

    same(these.size(), std::size_t{2});
    same(these[0]->text, std::string{"Compile"});
    same(these[1]->text, std::string{"Always"});
    same(one.preferred(scene)->text, std::string{"Compile"});

    scene.entry = &text;

    these = one.shown(scene);

    same(these.size(), std::size_t{1});
    same(these[0]->text, std::string{"Always"});
    same(one.preferred(scene)->text, std::string{"Always"});

    scene.marked.push_back(&text);

    these = one.shown(scene);

    same(these.size(), std::size_t{2});
    same(these[0]->text, std::string{"Pack"});
    same(one.preferred(scene)->text, std::string{"Pack"});

    const Handbook none = handbooked(R"({"commands": []})");

    ought(none.shown(scene).empty());
    ought(none.preferred(scene) == nullptr);

    // `chosen` wskazuje domyślne także wtedy, gdy nie stoi pierwsze — i tylko wtedy, gdy jego
    // warunek przechodzi.
    const Handbook later = handbooked(R"({"commands": [
        {"text": "First", "run": ["x"]},
        {"text": "Second", "chosen": "file *.c", "run": ["x"]},
        {"text": "Third", "chosen": "file *.txt", "run": ["x"]}
    ]})");

    scene.entry = &source;

    same(later.preferred(scene)->text, std::string{"Second"});

    scene.entry = &text;

    same(later.preferred(scene)->text, std::string{"Third"});

    scene.entry = nullptr;

    same(later.preferred(scene)->text, std::string{"First"});
}

TRIAL("Podręcznik: plik leży obok ustawień pod swoją nazwą") {
    same(Handbook::where().filename(), stdfs::path{"handbook.json"});
}

// Bez pliku F2 mówi, czego brakuje i gdzie — po angielsku w tej części, którą niesie ścieżka.
TRIAL("Ekran: F2 bez podręcznika pokazuje komunikat ze ścieżką") {
    twa::Settings settings;

    unbooked();

    talcite::Loop loop;

    twa::ui::Panels one{settings};
    const auto heard = listened(one);

    (void)one.render({{0, 0}, {80, 24}});

    ought(menued(loop, one));

    const View made = one.render({{0, 0}, {80, 24}});

    ought(anywhere(made, "Cannot read the user menu"));
    ought(anywhere(made, "handbook.json"));

    talcite::ui::KeyEvent escape{talcite::ui::Key{talcite::ui::Code::escape}};

    ought(one.dispatch(escape));
    ought(one.modals()->current() == nullptr);
}

TRIAL("Ekran: zepsuty podręcznik mówi, co w nim nie gra") {
    twa::Settings settings;

    booked(R"({"commands": [{"text": "x"}]})");

    talcite::Loop loop;

    twa::ui::Panels one{settings};
    const auto heard = listened(one);

    (void)one.render({{0, 0}, {80, 24}});

    ought(menued(loop, one));
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "has no 'run' list"));

    unbooked();
}

// Okno pokazuje tylko polecenia pasujące do sceny, z klawiszem przed napisem, i staje na domyślnym.
TRIAL("Ekran: F2 otwiera listę poleceń pasujących do sceny i staje na domyślnym") {
    twa::Settings settings;

    booked(R"({"commands": [
        {"key": "a", "text": "Always", "run": ["echo always"]},
        {"key": "p", "text": "Pack marked", "when": "marked", "run": ["echo pack"]},
        {"key": "s", "text": "Show text", "when": "file *.txt", "chosen": "file *.txt",
         "run": ["echo show"], "view": true},
        {"key": "o", "text": "Other in sub", "when": "other.folder */sub & !folder */sub",
         "run": ["echo other"]}
    ]})");

    talcite::Loop loop;

    twa::ui::Panels one{settings};
    const auto heard = listened(one);

    const stdfs::path where = nook();

    // Lewy panel w katalogu, prawy w jego podkatalogu — scena ma dwie strony i próba pyta o obie.
    one.visit(one.left(), where);
    one.visit(one.right(), where / "sub");

    ought(turned(loop, *one.left(), where));
    ought(turned(loop, *one.right(), where / "sub"));

    (void)one.render({{0, 0}, {80, 24}});

    // Wiersz 2 to `plik.txt` (po `..` i `sub`).
    one.left()->table()->which(2);

    ought(menued(loop, one));

    const View made = one.render({{0, 0}, {80, 24}});

    ought(anywhere(made, "User menu"));
    ought(anywhere(made, "a  Always"));
    ought(anywhere(made, "s  Show text"));
    ought(anywhere(made, "o  Other in sub"));
    ought(!anywhere(made, "Pack marked"));

    // Esc zamyka i oddaje ognisko tabeli.
    talcite::ui::KeyEvent escape{talcite::ui::Key{talcite::ui::Code::escape}};

    ought(one.dispatch(escape));
    ought(one.modals()->current() == nullptr);
    ought(one.left()->table()->focused());

    // Domyślne stoi **drugie** w oknie, a Enter wykonuje właśnie je — czyli okno naprawdę na nim
    // stanęło, a nie na pierwszym z brzegu.
    ought(menued(loop, one));

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    ought(one.dispatch(enter));
    ought(outputted(loop, *heard));
    ought(heard->front().text.find("show") != std::string::npos);
    ought(heard->front().text.find("always") == std::string::npos);

    unbooked();
}

TRIAL("Ekran: gdy nic nie pasuje, F2 mówi o tym oknem") {
    twa::Settings settings;

    booked(R"({"commands": [{"text": "Only marked", "when": "marked", "run": ["echo x"]}]})");

    talcite::Loop loop;

    twa::ui::Panels one{settings};
    const auto heard = listened(one);

    (void)one.render({{0, 0}, {80, 24}});

    ought(menued(loop, one));
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "No command fits here"));

    unbooked();
}

// Litera wybiera od razu; polecenie biegnie w tle, a jego wyjście — z nazwą pliku podstawioną
// przez `{file}` i kodem wyjścia, gdy nie był zerem — trafia do podglądu pod tytułem polecenia.
TRIAL("Ekran: litera wykonuje polecenie, a wyjście z kodem trafia do podglądu") {
    twa::Settings settings;

    booked(R"({"commands": [
        {"key": "e", "text": "Echo file", "view": true,
         "run": ["echo hello {file}", "echo oops 1>&2", "exit 3"]}
    ]})");

    talcite::Loop loop;

    twa::ui::Panels one{settings};
    const auto heard = listened(one);

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    one.left()->table()->which(2);

    const std::size_t before = scripted();

    ought(menued(loop, one));

    talcite::ui::KeyEvent letter = keyed(U'e');

    ought(one.dispatch(letter));
    ought(one.modals()->current() == nullptr);

    ought(outputted(loop, *heard));

    const std::string& made = heard->front().text;

    same(heard->front().title, std::string{"Echo file"});
    ought(made.find("hello") != std::string::npos);
    ought(made.find("plik.txt") != std::string::npos);

    // Strumień błędów idzie razem z wyjściem — jak na ekranie terminala.
    ought(made.find("oops") != std::string::npos);
    ought(made.find("Exit code: 3") != std::string::npos);

    // Skrypt tymczasowy znika po biegu.
    ought(awaited(loop, [before] { return scripted() == before; }));

    unbooked();
}

// Enter na pozycji robi to samo, co litera — a `{ask:…}` najpierw pyta oknem i dopiero
// odpowiedź wchodzi do skryptu.
TRIAL("Ekran: Enter wykonuje bieżące, a ask pyta oknem przed biegiem") {
    twa::Settings settings;

    booked(R"({"commands": [
        {"key": "g", "text": "Greet", "view": true,
         "run": ["echo got {ask:Whom}", "echo again {ask:Whom}"]}
    ]})");

    talcite::Loop loop;

    twa::ui::Panels one{settings};
    const auto heard = listened(one);

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    ought(menued(loop, one));

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    ought(one.dispatch(enter));

    // Okno pytania z tytułem `Parameter` i treścią z makra.
    ought(one.modals()->current() != nullptr);

    View made = one.render({{0, 0}, {80, 24}});

    ought(anywhere(made, "Parameter"));
    ought(anywhere(made, "Whom"));

    for (const char32_t sign : std::u32string{U"you"}) {
        talcite::ui::KeyEvent typed = keyed(sign);

        ought(one.dispatch(typed));
    }

    // To samo pytanie w dwóch wierszach pada **raz**: po Enterze nie ma drugiego okna.
    ought(one.dispatch(enter));
    ought(one.modals()->current() == nullptr);

    ought(outputted(loop, *heard));

    const std::string& got = heard->front().text;

    ought(got.find("got") != std::string::npos);
    ought(got.find("again") != std::string::npos);
    ought(got.find("you") != std::string::npos);
    ought(got.find("Exit code") == std::string::npos);

    unbooked();
}

// Odwołane pytanie odwołuje polecenie: nic nie biegnie, panele zostają.
TRIAL("Ekran: Esc w pytaniu odwołuje polecenie") {
    twa::Settings settings;

    booked(R"({"commands": [{"key": "g", "text": "Greet", "run": ["echo {ask:Whom}"]}]})");

    talcite::Loop loop;

    twa::ui::Panels one{settings};
    const auto heard = listened(one);

    (void)one.render({{0, 0}, {80, 24}});

    ought(menued(loop, one));

    talcite::ui::KeyEvent letter = keyed(U'g');

    ought(one.dispatch(letter));
    ought(one.modals()->current() != nullptr);

    talcite::ui::KeyEvent escape{talcite::ui::Key{talcite::ui::Code::escape}};

    ought(one.dispatch(escape));
    ought(one.modals()->current() == nullptr);

    settled(loop);

    ought(heard->empty());
    ought(one.left()->table()->focused());

    unbooked();
}

TRIAL("Ekran: User menu z menu Command otwiera to samo okno, co F2") {
    twa::Settings settings;

    booked(R"({"commands": [{"key": "a", "text": "Always", "run": ["echo x"]}]})");

    talcite::Loop loop;

    twa::ui::Panels one{settings};
    const auto heard = listened(one);

    (void)one.render({{0, 0}, {80, 24}});

    auto* user =
        dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[2]->children()[0].get());

    ought(user != nullptr);

    user->pick();

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "a  Always"));

    unbooked();
}

// Gdy nikt nie weźmie `HandEvent`, polecenie terminalowe kończy się oknem błędu — nie przechodzi
// po cichu na podgląd — a skrypt, napisany już przez pulę, znika.
TRIAL("Ekran: HandEvent bez słuchacza mówi oknem, że nie ma terminala, i sprząta skrypt") {
    twa::Settings settings;

    booked(R"({"commands": [{"key": "a", "text": "Always", "run": ["echo x"]}]})");

    talcite::Loop loop;

    twa::ui::Panels one{settings};
    const auto heard = listened(one);

    (void)one.render({{0, 0}, {80, 24}});

    const std::size_t before = scripted();

    ought(menued(loop, one));

    talcite::ui::KeyEvent letter = keyed(U'a');

    ought(one.dispatch(letter));
    ought(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {80, 24}}), "no terminal"); }));
    ought(awaited(loop, [before] { return scripted() == before; }));
    ought(heard->empty());

    unbooked();
}

// Polecenie bez `view` idzie do oddawania terminalu: ten sam skrypt, co w podglądzie, z pauzą na
// końcu, w katalogu czynnego panelu; wołanie trwa, a po nim skryptu nie ma.
TRIAL("Ekran: polecenie terminalowe oddaje skrypt z pauzą w katalogu panelu") {
    twa::Settings settings;

    booked(R"({"commands": [{"key": "e", "text": "Echo file", "run": ["echo hello {file}"]}]})");

    talcite::Loop loop;

    twa::ui::Panels one{settings};
    const auto heard = listened(one);

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    one.left()->table()->which(2);

    std::vector<talcite::Command> handed;
    std::string script;
    bool existed = false;
    bool owned = false;

    // Atrapa czyta skrypt, póki jeszcze jest, i zostawia w katalogu nowy plik — jak program,
    // który coś zrobił: panel ma go zobaczyć bez odświeżania ręką.
    (void)one.on<twa::ui::HandEvent>([&handed, &script, &existed, &owned, where](twa::ui::HandEvent& hand) {
        const talcite::Command& what = hand.command();

        handed.push_back(what);

        const stdfs::path file{what.arguments.back()};

        existed = stdfs::exists(file);

#ifndef _WIN32
        // Skrypt czyta tylko właściciel — prawa stoją przed pierwszym bajtem, `Rewrite` z `owner_all`.
        const stdfs::perms rights = stdfs::status(file).permissions();

        owned = (rights & (stdfs::perms::group_all | stdfs::perms::others_all)) == stdfs::perms::none;
#else
        owned = true;
#endif

        std::ifstream input{file, std::ios::binary};

        script.assign(std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{});

        std::ofstream{where / "nowy.txt"} << "made";

        return true;
    });

    const std::size_t before = scripted();

    ought(menued(loop, one));

    talcite::ui::KeyEvent letter = keyed(U'e');

    ought(one.dispatch(letter));

    // Skrypt pisze pula; terminal dostaje go po obrocie pętli, gotowy na dysku.
    ought(awaited(loop, [&handed] { return !handed.empty(); }));

    same(handed.size(), std::size_t{1});
    same(handed[0].where, where);
    // Na Windows `cmd.exe` z katalogu systemowego, z pełną ścieżką — nie gołe „cmd" szukane po PATH.
    ought(handed[0].program == stdfs::path{"sh"} || handed[0].program.stem() == stdfs::path{"cmd"});
    ought(existed);
    ought(owned);
    ought(script.find("echo hello " + quoted("plik.txt")) != std::string::npos);
    ought(script.find("Press Enter to return") != std::string::npos);

    // Podgląd nie ruszył, okna nie ma, skrypt po biegu zniknął.
    ought(heard->empty());
    ought(one.modals()->current() == nullptr);
    ought(awaited(loop, [before] { return scripted() == before; }));

    // Panel w katalogu polecenia przeczytał się na nowo i widzi plik zostawiony przez program.
    ought(awaited(loop, [&one] {
        for (const Entry& each : one.left()->entries())
            if (each.where.filename() == stdfs::path{"nowy.txt"}) return true;

        return false;
    }));

    unbooked();
}

// Wyjątek z oddawania — program nie istnieje, powłoka nie wstała — to okno błędu i sprzątnięty
// skrypt, nie koniec programu.
TRIAL("Ekran: nieudane oddanie terminalu mówi oknem i sprząta skrypt") {
    twa::Settings settings;

    booked(R"({"commands": [{"key": "e", "text": "Echo", "run": ["echo x"]}]})");

    talcite::Loop loop;

    twa::ui::Panels one{settings};
    const auto heard = listened(one);

    (void)one.render({{0, 0}, {80, 24}});

    (void)one.on<twa::ui::HandEvent>([](twa::ui::HandEvent&) -> bool { throw std::runtime_error{"No shell today."}; });

    const std::size_t before = scripted();

    ought(menued(loop, one));

    talcite::ui::KeyEvent letter = keyed(U'e');

    ought(one.dispatch(letter));
    ought(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {80, 24}}), "No shell today."); }));
    ought(awaited(loop, [before] { return scripted() == before; }));

    unbooked();
}

// `{ask}` działa i przed biegiem terminalowym — odpowiedź wchodzi do skryptu tak samo.
// **Pętla jest tu konieczna, choć próba nie czeka na nic.** Po biegu ekran czyta na nowo panele
// stojące w katalogu polecenia; bez `Loop` ciąg dalszy `visit` po `here()` biegnie na wątku puli —
// a tam, na pustej ścieżce panelu bez katalogu, otwierał okno błędu **równolegle** z pytaniem tej
// próby o `opened()`. Trzy przypadkowe porażki, zanim wyszło, że to wyścig, nie mechanizm.
TRIAL("Ekran: ask przed biegiem terminalowym") {
    twa::Settings settings;

    booked(R"({"commands": [{"key": "g", "text": "Greet", "run": ["echo {ask:Whom}"]}]})");

    talcite::Loop loop;

    twa::ui::Panels one{settings};
    const auto heard = listened(one);

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    std::string script;

    (void)one.on<twa::ui::HandEvent>([&script](twa::ui::HandEvent& hand) {
        std::ifstream input{stdfs::path{hand.command().arguments.back()}, std::ios::binary};

        script.assign(std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{});

        return true;
    });

    ought(menued(loop, one));

    talcite::ui::KeyEvent letter = keyed(U'g');

    ought(one.dispatch(letter));
    ought(one.modals()->current() != nullptr);
    ought(script.empty());

    for (const char32_t sign : std::u32string{U"me"}) {
        talcite::ui::KeyEvent typed = keyed(sign);

        ought(one.dispatch(typed));
    }

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    ought(one.dispatch(enter));
    ought(one.modals()->current() == nullptr);
    ought(awaited(loop, [&script] { return !script.empty(); }));
    ought(script.find("echo " + quoted("me")) != std::string::npos);

    unbooked();
}

// Pytania padają po kolei, jedno okno naraz, a następne dopiero po zamknięciu poprzedniego z
// odpowiedzią. Esc na drugim odwołuje całe polecenie: terminala nikt nie dostaje, skryptu nie ma,
// a pytanie wspólne dla dwóch wierszy pada raz.
TRIAL("Ekran: dwa pytania po kolei, Esc na drugim odwołuje polecenie") {
    twa::Settings settings;

    booked(R"({"commands": [{"key": "g", "text": "Greet", "run": ["echo {ask:Whom} {ask:How}", "echo {ask:Whom}"]}]})");

    talcite::Loop loop;

    twa::ui::Panels one{settings};
    const auto heard = listened(one);

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    std::size_t handed = 0;

    (void)one.on<twa::ui::HandEvent>([&handed](twa::ui::HandEvent&) {
        ++handed;

        return true;
    });

    const std::size_t before = scripted();

    ought(menued(loop, one));

    talcite::ui::KeyEvent letter = keyed(U'g');

    ought(one.dispatch(letter));
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Whom"));

    for (const char32_t sign : std::u32string{U"me"}) {
        talcite::ui::KeyEvent typed = keyed(sign);

        ought(one.dispatch(typed));
    }

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    ought(one.dispatch(enter));
    ought(one.modals()->current() != nullptr);
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "How"));

    talcite::ui::KeyEvent escape{talcite::ui::Key{talcite::ui::Code::escape}};

    ought(one.dispatch(escape));
    ought(one.modals()->current() == nullptr);

    settled(loop, 30);

    same(handed, std::size_t{0});
    same(scripted(), before);
    ought(one.modals()->current() == nullptr);

    // Pusty napis to nie odpowiedź: Enter bez tekstu na pierwszym pytaniu też odwołuje.
    ought(menued(loop, one));
    ought(one.dispatch(letter));
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Whom"));
    ought(one.dispatch(enter));
    ought(one.modals()->current() == nullptr);

    settled(loop, 30);

    same(handed, std::size_t{0});
    same(scripted(), before);

    unbooked();
}

// Zanim ktokolwiek zacznie odpowiadać, bieg próbny z pustymi odpowiedziami sprawdza resztę makr:
// polecenie z nieznanym makrem mówi o nim od razu, bez pytania.
TRIAL("Ekran: zepsute makro obok pytania mówi od razu, bez pytania") {
    twa::Settings settings;

    booked(R"({"commands": [{"key": "b", "text": "Broken", "run": ["echo {ask:Whom} {nonsense}"]}]})");

    talcite::Loop loop;

    twa::ui::Panels one{settings};
    const auto heard = listened(one);

    (void)one.render({{0, 0}, {80, 24}});

    ought(menued(loop, one));

    talcite::ui::KeyEvent letter = keyed(U'b');

    ought(one.dispatch(letter));
    ought(one.modals()->current() != nullptr);
    ought(!anywhere(one.render({{0, 0}, {80, 24}}), "Whom"));
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "nonsense"));

    unbooked();
}
