#include "twa/help.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/box.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/frame.hpp"
#include "talcite/shape.hpp"
#include "talcite/skin.hpp"
#include "talcite/view.hpp"
#include "twa/lang.hpp"

namespace twa::ui {

namespace {

// Wiersz wykazu: **zapis klawisza stoi w kodzie, opis w tłumaczeniu**. `F5`, `Alt+.` i `Ctrl+R`
// to nazwy klawiszy, a nie zdania — tłumaczyć w nich nie ma czego, a w pliku języka byłyby tylko
// jednym miejscem więcej, w którym da się je rozminąć z tym, co program naprawdę czyta. Tak samo
// robi już kolumna podpowiedzi w menu `File`. Wyjątkiem są skróty własne twa (`owned`): zależą od
// języka, więc stoją w nim — ale z tego samego wpisu czyta je obsługa klawisza, więc rozminąć się
// nie mają jak.
struct Said {
    const char* press;
    const char* key;
};

// Klawisze wpisane tu **muszą działać** — wykaz prowadzi do czynności, a nie ogłasza zamiary, tak
// samo jak menu. F2 wszedł tu razem z podręcznikiem, nie wcześniej.
constexpr std::array<Said, 10> board{{{"F1", "self"},
                                      {"F2", "menu"},
                                      {"F3", "view"},
                                      {"F4", "edit"},
                                      {"F5", "copy"},
                                      {"F6", "move"},
                                      {"F7", "mkdir"},
                                      {"F8", "delete"},
                                      {"F9", "pull"},
                                      {"F10", "quit"}}};

constexpr std::array<Said, 11> panel{{{"Tab", "other"},
                                      {"Enter", "enter"},
                                      {"Insert", "mark"},
                                      {"+  -  *", "group"},
                                      {"a-z 0-9", "seek"},
                                      {"Backspace", "back"},
                                      {"Esc", "stop"},
                                      {"Ctrl+R", "rescan"},
                                      {"Alt+.", "hidden"},
                                      {"Alt+↑ Alt+↓", "trail"},
                                      {"Alt+F1 Alt+F2", "computer"}}};

constexpr std::array<Said, 5> menus{{{"F9", "bar"},
                                     {"← →", "sides"},
                                     {"↓", "drop"},
                                     {"a-z", "letter"},
                                     {"Esc", "close"}}};

// **Rozdziały okien** (U2): F1 w oknie planu, kandydatów, karty i opcji otwiera pomoc od razu na
// rozdziale tego okna. Klawisze są te, które okno naprawdę bierze — tak samo jak wyżej.
constexpr std::array<Said, 6> planned{{{"↑ ↓", "walk"},
                                       {"PgUp PgDn", "leaf"},
                                       {"→ ←", "unfold"},
                                       {"Space", "tick"},
                                       {"Enter", "choose"},
                                       {"Esc", "shut"}}};

constexpr std::array<Said, 5> chosen{{{"↑ ↓", "walk"},
                                      {"Enter", "take"},
                                      {"Tab", "aside"},
                                      {"Shift+Tab", "back_aside"},
                                      {"Esc", "shut"}}};

constexpr std::array<Said, 3> carded{{{"Tab", "aside"}, {"Shift+Tab", "back_aside"}, {"Esc", "shut"}}};

constexpr std::array<Said, 5> optioned{{{"a-z", "sift"},
                                        {"↑ ↓", "flip"},
                                        {"Tab", "aside"},
                                        {"Ctrl+D", "restore"},
                                        {"Esc", "unsift"}}};

// Wiersz gotowy do wypisania. Zapis klawisza jest napisem, bo nie wszystkie stoją w kodzie: skrót
// własny twa przychodzi z `Lang` i zależy od języka.
struct Line {
    std::string press;
    const char* key;
};

template <std::size_t Many>
std::vector<Line> lined(const std::array<Said, Many>& from) {
    std::vector<Line> made;

    for (const Said one : from) made.push_back({one.press, one.key});

    return made;
}

// Skróty własne twa idą do wykazu z tego samego wpisu, z którego czyta obsługa klawisza, i tylko
// wtedy, gdy się czytają — wykaz prowadzi do czynności, a zapis krzywy żadnej nie uruchamia.
void owned(std::vector<Line>& into, const Lang& said) {
    const std::array<std::pair<const char*, const char*>, 5> entries{{{"command", "card"},
                                                                    {"command", "tidy"},
                                                                    {"command", "undo"},
                                                                    {"command", "redo"},
                                                                    {"panel", "destination"}}};

    for (const auto& [section, item] : entries)
        if (std::string shown = key_shown(said.get(section, item, "shortcut")); !shown.empty())
            into.push_back({std::move(shown), item});
}

// Kolumna klawiszy jest **liczona, a nie wpisana**: najszerszy zapis w całym wykazie wyznacza
// wcięcie opisów. Wpisana stała rozjechałaby się przy pierwszym dłuższym klawiszu, a policzyć ją
// trzeba i tak, bo `Alt+↑` to sześć bajtów i cztery miejsca na ekranie — `measured` zna różnicę,
// `size()` nie.
int widest(const std::vector<std::vector<Line>>& all) {
    int most = 0;

    for (const std::vector<Line>& some : all)
        for (const Line& one : some) most = std::max(most, talcite::measured(one.press).wide);

    return most;
}

// Znak zamykający po chińsku i japońsku — przecinek, kropka, nawias, cudzysłów — nie zaczyna
// wiersza (kinsoku): idzie do wiersza ze znakiem przed nim.
bool closing(char32_t one) {
    static constexpr std::u32string_view closers = U"、。，．：；？！）」』】〕〉》］｝";

    return closers.find(one) != std::u32string_view::npos;
}

// Kawałek wiersza, przed którym wolno złamać: słowo między spacjami albo pojedynczy znak pisma bez
// spacji (C3), ze znakami zamykającymi za nim. `spaced` — czy przed nim stała spacja.
struct Piece {
    std::string_view text;
    bool spaced = false;
    bool ideograph = false;
};

std::vector<Piece> pieces_of(std::string_view line, std::size_t at) {
    std::vector<Piece> made;
    bool spaced = false;

    while (at < line.size()) {
        if (line[at] == ' ') {
            spaced = true;
            ++at;

            continue;
        }

        const std::size_t start = at;
        std::size_t next = at;
        const char32_t first = talcite::utf8::decode(line, next);
        const bool ideograph = ideographic(first);

        at = next;

        while (at < line.size() && line[at] != ' ') {
            std::size_t ahead = at;
            const char32_t one = talcite::utf8::decode(line, ahead);

            // Znak zamykający przykleja się do tego, co przed nim; inny znak pisma zaczyna nowy kawałek,
            // a słowo łacińskie kończy się na pierwszym znaku pisma.
            if (!closing(one) && (ideograph || ideographic(one))) break;

            at = ahead;
        }

        made.push_back(Piece{line.substr(start, at - start), spaced, ideograph});
        spaced = false;
    }

    return made;
}

}

// **Pismo bez spacji między słowami** (C3): chińskie i japońskie znaki, kana, znaki CJK i pełnej
// szerokości. Wiersz łamie się między dowolnymi dwoma takimi znakami — tak, jak składa się te języki.
// Hangul nie: koreański pisze ze spacjami i łamie po słowach — sylaby i jamo leżą poza zakresami,
// a jamo zgodności (U+3130–U+318F) wśród nich, więc odpada osobno.
bool ideographic(char32_t one) {
    if (one >= 0x3130 && one <= 0x318F) return false;

    return (one >= 0x2E80 && one <= 0x9FFF) || (one >= 0xF900 && one <= 0xFAFF) || (one >= 0xFF00 && one <= 0xFFEF) ||
           (one >= 0x20000 && one <= 0x3FFFF);
}

// **Zawijanie po słowach, z wcięciem wiszącym.** Przeglądarka zawija po kolumnach — tak ma być
// w podglądzie pliku, jak w MC — więc opis dłuższy od okna łamał się w środku słowa („z pla/nem").
// Tekst pomocy składamy więc pod szerokość okna sami: słowa idą do wiersza, póki się mieszczą,
// a następny wiersz zaczyna się od `indent` spacji — pod początkiem opisu, nie pod klawiszem.
// Słowo dłuższe od całego miejsca stoi samo i dzieli je dopiero przeglądarka. Przy szerokości,
// w której na słowa nie ma już miejsca, wiersz idzie w całości. Po chińsku i japońsku (C3) łamać
// wolno też między znakami pisma — bez spacji, której tam nie było (`pieces_of`).
void wrapped(std::string& into, std::string_view line, int indent, int wide) {
    const int room = wide - indent;

    if (room < 12 || talcite::measured(line).wide <= wide) {
        into += line;
        into += '\n';

        return;
    }

    const std::string margin(static_cast<std::size_t>(indent), ' ');

    // Początek wiersza (klawisz albo wcięcie akapitu) stoi, jak jest; zawijamy to, co po nim.
    std::size_t at = 0;
    int used = 0;

    while (at < line.size() && used < indent) {
        const std::size_t was = at;

        used += talcite::width(talcite::utf8::decode(line, at));
        into += line.substr(was, at - was);
    }

    bool first = true;
    bool before = false;

    for (const Piece& piece : pieces_of(line, at)) {
        const int much = talcite::measured(piece.text).wide;
        const bool glued = !piece.spaced && !first;
        const bool breakable = piece.spaced || piece.ideograph || before;
        const int gap = glued ? 0 : 1;

        if (!first && breakable && used + gap + much > wide) {
            into += '\n';
            into += margin;
            used = indent;
            first = true;
        }

        if (!first && piece.spaced) {
            into += ' ';
            ++used;
        }

        into += piece.text;
        used += much;
        first = false;
        before = piece.ideograph;
    }

    into += '\n';
}

namespace {

void listed(std::string& into, const Lang& said, const std::string& head, const std::vector<Line>& from, int column,
            int wide) {
    into += head;
    into += "\n\n";

    for (const Line& one : from) {
        std::string line = "  ";

        line += one.press;

        for (int at = talcite::measured(one.press).wide; at < column; ++at) line += ' ';

        line += "  ";
        line += said.get("help", one.key);

        wrapped(into, line, column + 4, wide);
    }

    into += '\n';
}

// Akapit tłumaczenia: każdy wiersz zawija się pod własnym wcięciem.
void paragraphs(std::string& into, std::string_view text, int wide) {
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        const std::string_view line = text.substr(0, end);

        const int indent = static_cast<int>(line.find_first_not_of(' ') == std::string_view::npos ? 0 : line.find_first_not_of(' '));

        wrapped(into, line, indent, wide);

        if (end == std::string_view::npos) break;

        text.remove_prefix(end + 1);
    }
}

// Tekst pomocy i wiersze, od których zaczynają się rozdziały okien.
struct Text {
    talcite::Bytes bytes;
    std::vector<std::pair<std::string, std::size_t>> chapters;
};

std::size_t lines_in(const std::string& made) { return static_cast<std::size_t>(std::count(made.begin(), made.end(), '\n')); }

Text help_text(int wide) {
    const Lang& said = Lang::instance();

    std::vector<Line> panels = lined(panel);

    owned(panels, said);

    const std::vector<Line> keys = lined(board);
    const std::vector<Line> bar = lined(menus);
    const std::vector<Line> plan = lined(planned);
    const std::vector<Line> candidates = lined(chosen);
    const std::vector<Line> card = lined(carded);
    const std::vector<Line> options = lined(optioned);

    const int column = widest({keys, panels, bar, plan, candidates, card, options});

    std::string made;
    Text text;

    listed(made, said, said.get("help", "board"), keys, column, wide);
    listed(made, said, said.get("help", "panel"), panels, column, wide);
    listed(made, said, said.get("help", "menus"), bar, column, wide);

    for (const auto& [chapter, lines] : {std::pair{"plan", &plan}, std::pair{"candidates", &candidates},
                                        std::pair{"card", &card}, std::pair{"options", &options}}) {
        text.chapters.emplace_back(chapter, lines_in(made));

        listed(made, said, said.get("help", "chapter", chapter), *lines, column, wide);
    }

    // Rozdział „Skrzynki" (S2): czym jest skrzynka, rodzaje, tryby i okno zgody — w całości
    // z tłumaczenia, jak źródła poniżej.
    text.chapters.emplace_back("mail", lines_in(made));

    paragraphs(made, said.get("help", "mailbox"), wide);
    made += '\n';
    paragraphs(made, said.get("help", "mailed"), wide);
    made += '\n';

    // Rozdział „Udostępnianie" (S1): zaproszenie z kodem, adresy, wykazy obu stron — z tłumaczenia.
    text.chapters.emplace_back("sharing", lines_in(made));

    paragraphs(made, said.get("help", "sharing"), wide);
    made += '\n';
    paragraphs(made, said.get("help", "shared"), wide);
    made += '\n';

    // Rozdział „Stara konsola Windows": czcionka rastrowa, przełączenie na TrueType przez talcite
    // i to, co wybrać, gdy się nie uda — z tłumaczenia.
    text.chapters.emplace_back("console", lines_in(made));

    paragraphs(made, said.get("help", "console"), wide);
    made += '\n';
    paragraphs(made, said.get("help", "consoled"), wide);
    made += '\n';

    // Rozdział „Źródła metadanych": skąd porządkowanie bierze tytuły, jak zdobyć klucz i zdanie,
    // którego wymagają warunki TMDB. Tekst stoi w tłumaczeniu w całości, z wcięciem.
    text.chapters.emplace_back("sources", lines_in(made));

    paragraphs(made, said.get("help", "sources"), wide);
    made += '\n';
    paragraphs(made, said.get("help", "sourced"), wide);

    text.bytes = talcite::bytes(made);

    return text;
}

}

// Wykaz klawiszy pod F1 — **okno, nie tryb**. Pierwsza wersja była trzecią kartką rodziny `Slate`,
// obok podglądu i edytora: cały ekran, bez ramki, z wierszem stanu u góry. Spójne z podglądem
// i niezgodne z niczym innym — pomoc Midnight Commandera jest oknem wyśrodkowanym, spod którego
// widać panele, i to jest trafniejsze: człowiek zerka i wraca, a nie przechodzi w inny tryb pracy.
//
// Układ: `Box` → `Frame` → `Viewer`. `Box` jest tu **konieczny**, nie ozdobny — zasłona liczy
// pudełko z życzenia swojego dziecka, a `Page::wants` oddaje cały pokój, więc bez niego okno
// rozdęłoby się na cały ekran i ramka niczego by nie zmieniła.
//
// Rozmiar **liczony, nie wpisany**: najwyżej osiemdziesiąt kolumn, zawsze z odstępem od krawędzi.
// MC ma tu swój rachunek od `COLS`; nasz jest własny i prostszy, bo wysokość bierzemy całą, jaka
// jest — wykaz ma trzydzieści kilka wierszy, więc im więcej widać, tym mniej przewijania.
//
// **Pokój to nie ekran**: `Modal::placed` odejmuje miejsce na cień, zanim zapyta o życzenie, więc
// odstęp liczy się od tego, co dostaliśmy, i wychodzi o te dwie kolumny szerszy na ekranie.
//
// Wiersz stanu zniknął razem z kartką. Położenie pokazuje teraz pasek przewijania przy prawej
// krawędzi — jedna prawda o tym samym zamiast dwóch — a od U1 tylko wtedy, gdy wykaz się nie
// mieści (`needed`).
//
// Od U2 pomoc ma rozdziały okien i otwiera się na wskazanym (`section`): F1 w oknie planu stawia ją
// na „Okno planu" — wykaz jest jeden, zmienia się tylko jego pierwszy wiersz na ekranie.
namespace {

// **Ramka pomocy z `[✕]`** (U5) w prawym rogu górnej krawędzi — ten sam znak co w oknach edytora,
// w barwie krawędzi. Klik na nim ogłasza się `PickEvent`, a zamyka okno ten, kto ramkę trzyma —
// pomoc, jak przy Esc. Miejsce znaku liczymy od szerokości z ostatniego malowania.
class Closable : public talcite::ui::Frame {
public:
    using Frame::Frame;

protected:
    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override {
        talcite::View made = Frame::paint(given, seen);

        wide_ = given.wide;

        if (given.wide < 8) return made;

        const std::u32string icon{U'[', skin().glyph("twa.editor.window.close"), U']'};

        for (int at = 0; at < 3; ++at) {
            const talcite::ui::Spot spot{given.wide - 4 + at - seen.at.x, -seen.at.y};

            if (spot.x < 0 || spot.y < 0 || spot.x >= seen.size.wide || spot.y >= seen.size.high) continue;

            made.put(spot, icon[static_cast<std::size_t>(at)], made.at(spot).style);
        }

        return made;
    }

    bool handle(talcite::ui::ClickEvent& what) override {
        const talcite::ui::Spot at = local(what.where());

        if (what.button() != talcite::ui::Mouse::left || at.y != 0 || at.x < wide_ - 4 || at.x > wide_ - 2)
            return Frame::handle(what);

        talcite::ui::PickEvent closing;

        (void)trigger(closing);

        return true;
    }

private:
    int wide_ = 0;
};

}

Help::Help(std::string_view section) : viewer_(std::make_shared<talcite::ui::Viewer>(talcite::ui::ScrollShape{true, true})) {
    const Lang& said = Lang::instance();

    section_ = std::string{section};

    // Tekst składa się pod szerokość wnętrza okna (bez ramki i paska przewijania), więc przy
    // pierwszym rozmiarze i przy każdej zmianie szerokości składamy go od nowa — okno wie, jak
    // szerokie będzie, dopiero tu. Złożenie od nowa staje znów na początku rozdziału.
    const talcite::ui::Box::Wish wish = [this](talcite::ui::Size room) {
        const talcite::ui::Size made{std::min(80, room.wide - 8), room.high - 2};

        if (made.wide - 3 != wide_) composed(made.wide - 3);

        return made;
    };

    const auto box = std::make_shared<talcite::ui::Box>(wish);

    const auto frame = std::make_shared<Closable>(said.get("help", "title"), talcite::ui::FrameShape{talcite::ui::Border::twin});

    viewer_->role("twa.viewer");

    composed(77);

    frame->children().add(viewer_);
    box->children().add(frame);
    children().add(box);

    // Esc zamyka, jak każde okno w programie. Zasłona sama tego nie robi — `Modal::handle` klawisz
    // połyka, ale zamknięcie należy do wołającego, bo to on wie, czy jest co porzucać.
    (void)on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::escape) return false;

        close();

        return true;
    });

    // `[✕]` na ramce zamyka tak samo jak Esc.
    (void)on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        close();

        return true;
    });
}

// Okno otwarte z F1 w innym oknie staje na jego rozdziale; nieznany rozdział to początek.
void Help::composed(int wide) {
    wide_ = wide;

    Text text = help_text(wide);

    viewer_->hold(std::move(text.bytes));

    for (const auto& [chapter, line] : text.chapters)
        if (chapter == section_) viewer_->first(line);
}

}
