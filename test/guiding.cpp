#include "twa/help.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "talcite/loop.hpp"
#include "talcite/modals.hpp"
#include "talcite/view.hpp"
#include "twa/codecs.hpp"
#include "twa/lang.hpp"
#include "twa/panels.hpp"
#include "twa/settings.hpp"

#include "proving.hpp"
#include "stage.hpp"

namespace {

using talcite::View;

std::vector<std::string> whole(const View& one) {
    std::vector<std::string> made;

    for (int y = 0; y < one.size().high; ++y) made.push_back(read(one, y));

    return made;
}

// Wykaz jest dłuższy od okna, więc próba patrząca na jedną klatkę widzi dwie sekcje z trzech.
// Zbieramy całość, przewijając go tak, jak zrobiłby to człowiek.
std::vector<std::string> gathered(twa::ui::Panels& one) {
    std::vector<std::string> made;

    for (int page = 0; page < 4; ++page) {
        for (const std::string& row : whole(one.render({{0, 0}, {80, 24}}))) made.push_back(row);

        talcite::ui::KeyEvent down{talcite::ui::Key{talcite::ui::Code::pagedown}};

        (void)one.dispatch(down);
    }

    return made;
}

bool anywhere(const std::vector<std::string>& these, const std::string& said) {
    for (const std::string& one : these)
        if (one.find(said) != std::string::npos) return true;

    return false;
}

twa::ui::Help* opened(twa::ui::Panels& one) {
    return dynamic_cast<twa::ui::Help*>(one.modals()->current());
}

}

// **Okno, nie tryb.** Panele zostają pod spodem i widać je dookoła — to jest cała różnica wobec
// podglądu, który je zastępuje. Pierwsza wersja tej pomocy była kartką na cały ekran; przeniesiona,
// bo człowiek w pomoc zerka i wraca, zamiast przechodzić w inny tryb pracy.
TRIAL("Pomoc: F1 otwiera okno, panele zostają pod spodem") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    one.left()->hold("/lewy", {});

    (void)one.render({{0, 0}, {80, 24}});

    ought(opened(one) == nullptr);

    talcite::ui::KeyEvent open{talcite::ui::Key{talcite::ui::Code::f1}};

    ought(one.dispatch(open));
    ought(opened(one) != nullptr);
    ought(opened(one)->viewer()->focused());

    const std::vector<std::string> said = whole(one.render({{0, 0}, {80, 24}}));

    // Pasek menu u góry i **pasek klawiszy paneli** u dołu stoją tam, gdzie stały. Drugi jest tu
    // rozstrzygający: `RenMov` należy do paneli i podgląd wymieniłby go na swój zestaw.
    ought(anywhere(said, "Options"));
    ought(anywhere(said, "RenMov"));
}

// Esc zamyka, jak każde okno w programie. Zasłona sama tego nie robi: `Modal::handle` klawisz połyka,
// a zamknięcie należy do wołającego.
TRIAL("Pomoc: Esc zamyka okno i oddaje ognisko panelowi") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::KeyEvent open{talcite::ui::Key{talcite::ui::Code::f1}};

    ought(one.dispatch(open));
    ought(opened(one) != nullptr);

    talcite::ui::KeyEvent shut{talcite::ui::Key{talcite::ui::Code::escape}};

    ought(one.dispatch(shut));
    ought(opened(one) == nullptr);
    ought(one.left()->table()->focused());
}

// **Wykaz mówi to, co program naprawdę robi.** Próba pyta o klawisze z trzech różnych stron
// programu — pasek, panel, menu — bo wykaz zbudowany z jednego źródła zestarzałby się razem z nim.
TRIAL("Pomoc: wykaz wymienia klawisze paska, panelu i menu") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::KeyEvent open{talcite::ui::Key{talcite::ui::Code::f1}};

    ought(one.dispatch(open));

    const std::vector<std::string> said = gathered(one);

    const twa::Lang& told = twa::Lang::instance();

    ought(anywhere(said, told.get("help", "board")));
    ought(anywhere(said, told.get("help", "panel")));
    ought(anywhere(said, told.get("help", "menus")));

    ought(anywhere(said, "F5"));
    ought(anywhere(said, told.get("help", "copy")));

    // F2 stoi w wykazie, odkąd ma co robić.
    ought(anywhere(said, "F2"));
    ought(anywhere(said, told.get("help", "menu")));

    ought(anywhere(said, "Ctrl+R"));
    ought(anywhere(said, told.get("help", "rescan")));

    ought(anywhere(said, "Alt+."));
    ought(anywhere(said, told.get("help", "hidden")));

    // „Ten komputer" pod klawiszami stron i „Przejdź do…" pod skrótem z `Lang` (U3).
    ought(anywhere(said, "Alt+F1 Alt+F2"));
    ought(anywhere(said, told.get("help", "computer")));
    ought(anywhere(said, "Ctrl+G"));
    ought(anywhere(said, told.get("help", "destination")));
}

// Wcięcie opisów. Kolumna klawiszy jest liczona z najszerszego zapisu — **`measured`, nie
// `size()`**: `← →` to siedem bajtów na trzy miejsca, a `↓` trzy na jedno. Pierwsza wersja tej
// próby pytała tylko o wiersze ASCII i przeszła podmianę `measured` na `size()`.
TRIAL("Pomoc: opisy stoją w jednej kolumnie, także przy klawiszach spoza ASCII") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::KeyEvent open{talcite::ui::Key{talcite::ui::Code::f1}};

    ought(one.dispatch(open));

    const std::vector<std::string> said = gathered(one);

    const twa::Lang& told = twa::Lang::instance();

    const auto column = [&said](const std::string& what) {
        for (const std::string& row : said) {
            const std::size_t at = row.find(what);

            if (at != std::string::npos) return talcite::measured(row.substr(0, at)).wide;
        }

        return -1;
    };

    const int first = column(told.get("help", "view"));

    ought(first > 0);
    same(column(told.get("help", "rescan")), first);
    same(column(told.get("help", "trail")), first);
    same(column(told.get("help", "sides")), first);
    same(column(told.get("help", "drop")), first);
}

// **Bez `Box`-a okno rozdęłoby się na cały ekran**, bo zasłona liczy pudełko z życzenia dziecka,
// a `Page::wants` oddaje cały pokój. Próba pyta o rozmiar ramki i o to, że zostaje odstęp od
// każdej krawędzi — czyli dokładnie o to, po co `Box` w tym drzewie stoi.
TRIAL("Pomoc: okno ma odstęp od krawędzi i nie zajmuje całego ekranu") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::KeyEvent open{talcite::ui::Key{talcite::ui::Code::f1}};

    ought(one.dispatch(open));

    // Obszar liczy się przy malowaniu, więc pytamy o niego po klatce, a nie zaraz po klawiszu.
    (void)one.render({{0, 0}, {80, 24}});

    const talcite::ui::Area where = opened(one)->children().front()->area();

    ought(where.at.x > 0 && where.at.y > 0);
    ought(where.at.x + where.size.wide < 80);

    // Pokój to nie ekran: zasłona odejmuje cień, zanim zapyta o życzenie, więc odstęp liczy się
    // od 78 kolumn, nie od 80.
    same(where.size.wide, 70);
}

namespace {

// Słowa z wiersza ekranu: po białych znakach, a ramki i paski (znaki od U+2500) też dzielą — tekst
// może dochodzić do samego paska, a panel pod oknem do jego ramki. Znak pisma bez spacji (C3) jest
// słowem sam dla siebie, bo między takimi znakami pomoc wolno łamać.
void worded(const std::string& row, std::set<std::string>& into) {
    std::string plain;

    for (std::size_t at = 0; at < row.size();) {
        const char32_t one = talcite::utf8::decode(row, at);

        if (twa::ui::ideographic(one)) {
            plain += ' ';
            talcite::utf8::encode(one, plain);
            plain += ' ';

            continue;
        }

        talcite::utf8::encode(one >= 0x2500 && one < 0x2E80 ? U' ' : one, plain);
    }

    std::istringstream words{plain};

    for (std::string one; words >> one;) into.insert(one);
}
}

// **Pomoc zawija opisy po słowach** (C2). Przeglądarka tnie po kolumnach, więc opis dłuższy od okna
// łamał się w środku słowa — po polsku „z pla/nem" przy F6. Każde słowo każdego napisu pomocy, w każdym
// dołączonym języku i przy kilku szerokościach ekranu, ma stać na ekranie w całości.
TRIAL("Pomoc: opisy zawijają się po słowach w każdym języku i przy każdej szerokości") {
    talcite::Loop loop;

    const std::filesystem::path lang = std::filesystem::path{__FILE__}.parent_path().parent_path() / "lang";

    std::error_code why;

    std::size_t files = 0;

    for (const auto& file : std::filesystem::directory_iterator{lang, why}) {
        if (file.path().extension() != ".json") continue;

        ++files;

        const std::string code = talcite::fs::to_string(file.path().stem());

        std::optional<Bundled> tongue;

        if (code != "en-US") tongue.emplace(code);

        same(outcome(loop, twa::Lang::instance().read(code)), std::string{});

        std::ifstream input{file.path(), std::ios::binary};

        const std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

        const talcite::json::Value whole = twa::codecs::json().decoded(talcite::bytes(text));

        std::set<std::string> wanted;

        const std::function<void(const talcite::json::Value&)> walked = [&](const talcite::json::Value& one) {
            if (const std::string* said = one.string(); said != nullptr) worded(*said, wanted);

            if (const talcite::json::Object* members = one.object(); members != nullptr)
                for (const talcite::json::Member& member : *members) walked(member.value);
        };

        if (whole.object() != nullptr)
            for (const talcite::json::Member& member : *whole.object())
                if (member.name == "help") walked(member.value);

        ought(!wanted.empty());

        for (const talcite::ui::Size screen : {talcite::ui::Size{80, 24}, talcite::ui::Size{64, 40}, talcite::ui::Size{132, 50}}) {
            twa::Settings settings;

            twa::ui::Panels one{settings};

            (void)one.render({{0, 0}, screen});

            talcite::ui::KeyEvent open{talcite::ui::Key{talcite::ui::Code::f1}};

            ought(one.dispatch(open));

            std::set<std::string> seen;
            std::string last;

            for (int page = 0; page < 40; ++page) {
                const View shown = one.render({{0, 0}, screen});

                std::string all;

                for (int y = 0; y < screen.high; ++y) {
                    const std::string line = read(shown, y);

                    worded(line, seen);
                    all += line;
                }

                if (all == last) break;

                last = all;

                talcite::ui::KeyEvent down{talcite::ui::Key{talcite::ui::Code::pagedown}};

                (void)one.dispatch(down);
            }

            for (const std::string& word : wanted)
                if (seen.count(word) == 0)
                    ::proving::fell(__FILE__, __LINE__,
                                    code + " " + std::to_string(screen.wide) + ": słowo nie stoi w całości: " + word);
        }
    }

    ought(files >= 14);

    same(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}

// Opis, który się nie mieści, ciągnie się w następnym wierszu **pod początkiem opisu**, nie pod
// klawiszem — wcięcie wiszące. Po angielsku na 64 kolumnach opis F6 jest za długi na jeden wiersz.
TRIAL("Pomoc: dalszy ciąg opisu stoi pod jego początkiem") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {64, 40}});

    talcite::ui::KeyEvent open{talcite::ui::Key{talcite::ui::Code::f1}};

    ought(one.dispatch(open));

    const View shown = one.render({{0, 0}, {64, 40}});

    const std::string& move = twa::Lang::instance().get("help", "move");
    const std::string first = move.substr(0, move.find(' '));

    int found = -1;

    for (int y = 0; y < 39 && found < 0; ++y)
        if (read(shown, y).find("F6 ") != std::string::npos) found = y;

    ought(found >= 0);

    if (found < 0) return;

    const auto column = [&shown](int y, const std::string& word) {
        for (int x = 0; x + 1 < 64; ++x) {
            std::string here;

            for (int at = x; at < 64 && static_cast<int>(here.size()) < static_cast<int>(word.size()); ++at)
                talcite::utf8::encode(shown.at({at, y}).letter, here);

            if (here == word) return x;
        }

        return -1;
    };

    const int start = column(found, first);

    ought(start > 0);

    // Wiersz pod F6 nie ma klawisza, a jego pierwszy znak stoi w kolumnie początku opisu. Liczymy
    // od lewej ramki okna — na lewo od niej widać panel.
    int edge = 0;

    while (edge < 63 && shown.at({edge, found + 1}).letter != U'║') ++edge;

    int next = -1;

    for (int x = edge + 1; x < 63 && next < 0; ++x) {
        const char32_t letter = shown.at({x, found + 1}).letter;

        if (letter != U' ' && letter != 0 && letter < 0x2500) next = x;
    }

    ought(read(shown, found + 1).find("F7") == std::string::npos);
    same(next, start);
}

// **Pismo bez spacji** (C3): po chińsku i japońsku pomoc łamie się między znakami, a znak zamykający
// — przecinek, kropka, nawias — nie zaczyna wiersza. Każdy wiersz w oknie mieści się w ramce, czyli
// przeglądarka niczego nie tnie po kolumnach.
TRIAL("Pomoc: chiński i japoński łamią się między znakami, bez zamykającego na początku") {
    talcite::Loop loop;

    ought(twa::ui::ideographic(U'文'));
    ought(twa::ui::ideographic(U'カ'));
    ought(twa::ui::ideographic(U'。'));
    ought(!twa::ui::ideographic(U'한'));
    ought(!twa::ui::ideographic(U'\u314A'));

    // Zawijanie wprost: między znakami pisma, na styku z łaciną i bez zamykającego na początku.
    std::string made;

    twa::ui::wrapped(made, "按F1键打开帮助窗口，再按一次关闭。然后继续工作吧", 0, 14);

    same(made, std::string{"按F1键打开帮助\n窗口，再按一次\n关闭。然后继续\n工作吧\n"});

    // Przecinek, który nie zmieściłby się w wierszu, ciągnie ze sobą znak przed nim.
    made.clear();

    twa::ui::wrapped(made, "一二三四五六，七八九", 0, 12);

    same(made, std::string{"一二三四五\n六，七八九\n"});

    made.clear();

    twa::ui::wrapped(made, "一二三四五六七八九十F12345678", 0, 20);

    same(made, std::string{"一二三四五六七八九十\nF12345678\n"});
    ought(!twa::ui::ideographic(U'a'));
    ought(!twa::ui::ideographic(U'ł'));

    for (const char* code : {"zh-CN", "ja-JP"}) {
        Bundled tongue{code};

        same(outcome(loop, twa::Lang::instance().read(code)), std::string{});

        twa::Settings settings;

        twa::ui::Panels one{settings};

        (void)one.render({{0, 0}, {64, 40}});

        talcite::ui::KeyEvent open{talcite::ui::Key{talcite::ui::Code::f1}};

        ought(one.dispatch(open));

        std::size_t lines = 0;

        for (int page = 0; page < 30; ++page) {
            const View shown = one.render({{0, 0}, {64, 40}});

            for (int y = 1; y < 39; ++y) {
                int edge = 0;

                while (edge < 63 && shown.at({edge, y}).letter != U'║') ++edge;

                if (edge >= 63) continue;

                int first = edge + 1;

                while (first < 63 && (shown.at({first, y}).letter == U' ' || shown.at({first, y}).letter == 0)) ++first;

                if (first >= 63 || shown.at({first, y}).letter == U'║') continue;

                ++lines;

                const char32_t letter = shown.at({first, y}).letter;

                if (std::u32string_view{U"、。，．：；？！）」』】"}.find(letter) != std::u32string_view::npos)
                    ::proving::fell(__FILE__, __LINE__, std::string{code} + ": wiersz zaczyna się znakiem zamykającym");
            }

            talcite::ui::KeyEvent down{talcite::ui::Key{talcite::ui::Code::pagedown}};

            (void)one.dispatch(down);
        }

        ought(lines > 20);
    }

    same(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}

// Rozdział o starej konsoli Windows: czcionka rastrowa, przełączenie na TrueType i to, co zrobić,
// gdy się nie uda. Stoi przed źródłami metadanych, które kończą pomoc zdaniem wymaganym przez TMDB.
TRIAL("Pomoc: rozdział o starej konsoli Windows mówi, co zrobić z czcionką rastrową") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::KeyEvent open{talcite::ui::Key{talcite::ui::Code::f1}};

    ought(one.dispatch(open));

    std::vector<std::string> said;

    for (int page = 0; page < 20; ++page) {
        const std::vector<std::string> rows = whole(one.render({{0, 0}, {80, 24}}));

        said.insert(said.end(), rows.begin(), rows.end());

        talcite::ui::KeyEvent down{talcite::ui::Key{talcite::ui::Code::pagedown}};

        (void)one.dispatch(down);
    }

    const auto at = [&said](const std::string& text) {
        for (std::size_t line = 0; line < said.size(); ++line)
            if (said[line].find(text) != std::string::npos) return static_cast<int>(line);

        return -1;
    };

    const twa::Lang& told = twa::Lang::instance();

    ought(at(told.get("help", "console")) >= 0);
    ought(at("window to Consolas or Lucida Console") >= 0);
    ought(at("question marks") >= 0);
    ought(at("TrueType font") >= 0);
    ought(at(told.get("help", "console")) < at(told.get("help", "sources")));
}
