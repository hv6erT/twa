#include "twa/preferences.hpp"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/frame.hpp"
#include "talcite/list.hpp"
#include "talcite/listitem.hpp"
#include "talcite/row.hpp"
#include "talcite/span.hpp"
#include "talcite/shape.hpp"
#include "talcite/scroll.hpp"
#include "talcite/fs.hpp"
#include "twa/event.hpp"
#include "twa/lang.hpp"
#include "twa/panel.hpp"
#include "twa/setting.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"
#include "dialogs.hpp"
#include "shelves.hpp"
#include "text.hpp"

namespace twa::ui {

// **Okno opcji: lista sekcji po lewej, strona po prawej, Find nad obiema.** Składa się z węzłów
// `Setting<T>` i o ustawieniach wie tylko to, co stoi w tabeli stron poniżej: która sekcja, jakie
// klucze, jakiego typu, z jakimi listami słów i zakresami, pod jakimi etykietami z `Lang`. To jest
// wiedza interfejsu — `Settings` jej nie ma i nie dostaje; magazyn zna wartości, okno zna ich
// pokazywanie. Dopisanie ustawienia do okna to jeden wiersz w tej tabeli.
//
// Wszystkie węzły powstają **raz, przy otwarciu**, dla wszystkich sekcji — bo brudnopis mieszka
// w węzłach, a człowiek chodzi między stronami i wraca; strona to tylko przepięcie węzłów sekcji
// pod kolumnę. `apply()` i `revert()` idą po wszystkich węzłach, a `Find` po wszystkich
// etykietach. Węzły nie dublują wartości — czytają je z kontrolek, a wbudowane z magazynu.
//
// Zmiana strony idzie za strzałką na liście od razu (`ScrollEvent` z listy), bez Entera —
// lista sekcji jest spisem treści, nie menu. Esc to `Cancel`: `revert()` i zamknięcie.
//
// Tytuł strony ma własną rolę `twa.options.section` (w `mono` pogrubiony) — tytuł sekcji ma
// wyglądać jak tytuł, nie jak jeszcze jedna etykieta. Kolumna `default: …` przy polach należy
// do węzła; okno dokłada tylko dolny wiersz z Ctrl+D, żeby było wiadomo, że jest.
//
// Strona `Libraries` jest wykazem, nie polami — węzeł `Shelves` (`shelves.cpp`), też `Knob`, więc
// w oknie to jeszcze jeden wiersz tabeli węzłów, bez etykiety. Jego `Edit` i `Add` mówią
// `ShelfEvent`: okno zapamiętuje wtedy korzeń (`shelved`, pusty to katalog czynnego panelu)
// i zamyka się jak po OK, bo dwa okna naraz nie mają sensu. Brudnopis nakłada ekran, a dopiero
// potem otwiera okno biblioteki — to okno czyta listę z ustawień, więc kolejność jest ważna.
//
// **Okno ustawień nie pisze.** Czyta z `const Settings&`, który dostało przy otwarciu (wartości
// bieżące, wbudowane, `revert`), a zatwierdza tylko tyle, że zamyka się przez OK (`changed`).
// Zmiany nakłada ekran, który trzyma `Settings&`: woła `apply(into)`, a okno przechodzi wtedy
// po węzłach i każdy wpisuje swoją wartość. Kiedy i do czego — rozstrzyga ekran.

namespace {

enum class Kind : std::uint8_t { flag, number, secret, choice, list };

// Jeden wiersz tabeli stron: klucz w sekcji, typ, i to, czego typ potrzebuje — zakres dla liczby,
// lista wartości z etykietami dla wyboru, słownik dla listy słów (bez słownika lista bierze
// dowolne napisy). Etykieta pola i tytuł sekcji przychodzą z `Lang` pod
// `settings.<sekcja>.<klucz>` i `settings.<sekcja>`, więc w tabeli ich nie ma.
// Skąd biorą się wartości wyboru i słowa listy. Nazwa źródła, nie funkcja: tabela zostaje danymi,
// a wykaz liczy `offered` dopiero przy budowie okna. Skórki i języki leżą na dysku, więc okno ich
// nie czyta — dostaje gotowe wykazy (`Offers`) od ekranu, który przeczytał je na puli.
enum class Offered : std::uint8_t {
    none, skins, languages, tongues, colors, glyphs, orders, columns, saves, drops, films, music, recognitions, tidies, pictures,
    sizes, units, prefixes, scans
};

struct Entry {
    const char* key;
    Kind kind;
    int least = 0;
    int most = 0;
    Offered offered = Offered::none;
};

struct Page {
    const char* section;
    std::vector<Entry> entries;
};

// Etykiety obok wartości dla list wpisanych w program: wartość idzie do magazynu, etykieta na ekran.
std::pair<std::vector<std::string>, std::vector<std::string>> labeled(
    const char* branch, std::initializer_list<std::pair<const char*, const char*>> these) {
    const Lang& said = Lang::instance();

    std::vector<std::string> values;
    std::vector<std::string> labels;

    for (const auto& [value, key] : these) {
        values.emplace_back(value);
        labels.push_back(said.get(branch, key));
    }

    return {std::move(values), std::move(labels)};
}

std::pair<std::vector<std::string>, std::vector<std::string>> plain(std::vector<std::string> these) {
    return {these, these};
}

// Wykaz języków z `auto` na czele — „Systemowy": język systemu, dopasowany przy starcie (`Lang::read`,
// `Lang::spoken`). Reszta pod własnymi nazwami.
std::pair<std::vector<std::string>, std::vector<std::string>> systemic(std::vector<std::string> these) {
    std::vector<std::string> labels = these;

    these.insert(these.begin(), "auto");
    labels.insert(labels.begin(), Lang::instance().get("options", "system"));

    return {std::move(these), std::move(labels)};
}

// Języki programu: kod w ustawieniach, a na liście nazwa we własnym języku z kodem w nawiasie —
// „Deutsch (de-DE)" — albo sam kod, gdy plik nazwy nie ma.
std::pair<std::vector<std::string>, std::vector<std::string>> voiced(const std::vector<Spoken>& these) {
    std::vector<std::string> codes;

    for (const Spoken& one : these) codes.push_back(one.code);

    auto [values, labels] = systemic(codes);

    for (std::size_t at = 0; at < these.size(); ++at)
        if (!these[at].name.empty()) labels[at + 1] = these[at].name + " (" + these[at].code + ")";

    return {std::move(values), std::move(labels)};
}

// Języki opisów ze źródeł, w zapisie, którego chcą źródła: język i kraj („pl-PL"), bo TMDB
// rozróżnia na przykład portugalski Portugalii i Brazylii. Wykaz to wybór na start, nie granica —
// wartość spoza niego, wpisana w pliku, dochodzi do listy tak jak każda inna.
std::vector<std::string> tongues() {
    return {"pl-PL", "en-US", "en-GB", "de-DE", "fr-FR", "es-ES", "it-IT", "pt-PT",
            "pt-BR", "cs-CZ", "sk-SK", "uk-UA", "ru-RU", "sv-SE", "nl-NL", "ja-JP", "zh-CN", "ko-KR"};
}

// Wartości i etykiety źródła; lista słów bierze same wartości, a źródło `none` nie ma słownika.
std::pair<std::vector<std::string>, std::vector<std::string>> offered(Offered one, const Offers& offers) {
    switch (one) {
        case Offered::none: return {};
        case Offered::skins: return plain(offers.skins);
        case Offered::languages: return voiced(offers.languages);
        case Offered::tongues: return systemic(tongues());
        case Offered::colors:
            return labeled("options",
                           {{"auto", "auto"}, {"mono", "mono"}, {"16", "ansi"}, {"256", "palette"}, {"rgb", "rgb"}});
        case Offered::glyphs: return labeled("options", {{"auto", "auto"}, {"ascii", "ascii"}, {"unicode", "unicode"}});
        case Offered::orders:
            return labeled("sort", {{"name", "name"},
                                    {"extension", "extension"},
                                    {"size", "size"},
                                    {"written", "written"},
                                    {"none", "none"}});
        case Offered::columns: return plain(Panel::columns());
        case Offered::saves: return labeled("save", {{"safe", "safe"}, {"auto", "auto"}, {"direct", "direct"}});
        case Offered::drops: return labeled("drop", {{"place", "place"}, {"copy", "copy"}});
        case Offered::films: return plain(offers.films);
        case Offered::music: return plain(offers.music);
        case Offered::recognitions: return labeled("recognize", {{"ask", "ask"}, {"auto", "auto"}, {"menu", "menu"}});
        case Offered::tidies: return labeled("tidy", {{"plan", "plan"}, {"certain", "certain"}});
        case Offered::pictures:
            return labeled("options", {{"pixels", "pixels"}, {"sextants", "sextants"}, {"blocks", "blocks"}});
        case Offered::sizes: return labeled("sizes", {{"long", "long"}, {"short", "short"}});
        case Offered::units: return labeled("units", {{"1024", "binary"}, {"1000", "decimal"}});
        case Offered::prefixes: return labeled("prefixes", {{"mc", "mc"}, {"norm", "norm"}});
        case Offered::scans: return labeled("scan", {{"auto", "auto"}, {"ask", "ask"}, {"off", "off"}});
    }

    return {};
}

// Tabela stron w porządku pliku. `libraries` jest sekcją-wykazem i nie ma wpisów: jej stroną jest
// węzeł `Shelves`. Listy słów (`panel.columns`, `shelf.columns`) to pole ze słowami po przecinku;
// kolumny mają słownik z panelu.
//
// **Strony tylko dla tego, co działa** (U2). Udostępnianie (`share`) ma na razie jeden wpis, który
// działa — start demona przy logowaniu; port, granica prędkości i serwery adresu czekają na swoje
// funkcje. Dziennik (`log`) nie ma jeszcze strony wcale.
std::vector<Page> tabled() {
    return {
        {"appearance",
         {{"skin", Kind::choice, 0, 0, Offered::skins},
          {"language", Kind::choice, 0, 0, Offered::languages},
          {"colors", Kind::choice, 0, 0, Offered::colors},
          {"glyphs", Kind::choice, 0, 0, Offered::glyphs},
          {"pictures", Kind::choice, 0, 0, Offered::pictures},
          {"dropdown", Kind::flag}}},
        {"panel",
         {{"hidden", Kind::flag},
          {"sort", Kind::choice, 0, 0, Offered::orders},
          {"reverse", Kind::flag},
          {"exact", Kind::flag},
          {"runnable", Kind::flag},
          {"columns", Kind::list, 0, 0, Offered::columns},
          {"sizes", Kind::choice, 0, 0, Offered::sizes},
          {"units", Kind::choice, 0, 0, Offered::units},
          {"prefixes", Kind::choice, 0, 0, Offered::prefixes}}},
        {"editor",
         {{"wrap", Kind::flag},
          {"scrollbar", Kind::flag},
          {"save", Kind::choice, 0, 0, Offered::saves}}},
        {"libraries", {}},
        {"shelf",
         {{"confirm_erase", Kind::flag},
          {"least_room", Kind::number, 0, 1000000},
          {"only", Kind::flag},
          {"columns", Kind::list, 0, 0, Offered::columns},
          {"drop", Kind::choice, 0, 0, Offered::drops},
          {"recognize", Kind::choice, 0, 0, Offered::recognitions},
          {"tidy", Kind::choice, 0, 0, Offered::tidies}}},
        {"metadata",
         {{"results", Kind::number, 1, 50},
          {"language", Kind::choice, 0, 0, Offered::tongues},
          {"fallback", Kind::choice, 0, 0, Offered::tongues},
          {"films", Kind::list, 0, 0, Offered::films},
          {"music", Kind::list, 0, 0, Offered::music}}},
        {"share",
         {{"autostart", Kind::flag},
          {"scan", Kind::choice, 0, 0, Offered::scans},
          {"blocked", Kind::list},
          {"largest", Kind::number, 0, 100000}}},
        {"keys", {{"tmdb", Kind::secret}}},
    };
}

[[nodiscard]] std::string aligned(std::string what, int wide) {
    for (int at = talcite::measured(what).wide; at < wide; ++at) what += ' ';

    return what;
}

// Węzeł bez typu: okno idzie po wszystkich jednakowo przez `Knob` — zatwierdza i cofa — a typ zna
// tylko ten, kto go zbudował. Dawniej trzy funkcje niosły to samo, co dziś dwie metody wirtualne.
struct Made {
    std::string section;
    std::string key;
    std::string label;
    std::shared_ptr<Knob> node;
};

}

struct Preferences::Held {
    const Settings& settings;

    std::vector<std::string> sections;
    std::vector<Made> all;

    std::shared_ptr<talcite::ui::Field> find;
    std::shared_ptr<talcite::ui::List> list;
    std::shared_ptr<talcite::ui::Span> title;
    std::shared_ptr<talcite::ui::Column> page;
    std::shared_ptr<talcite::ui::Span> hint;
    const Knob* aimed = nullptr;

    std::vector<std::shared_ptr<talcite::ui::Row>> rows;

    std::string shown;
    std::string found;
    bool changed = false;
    std::optional<std::filesystem::path> shelved;

    explicit Held(const Settings& given) : settings(given) {}
};

namespace {

template <typename T>
std::shared_ptr<Setting<T>> made(const Settings& from, const std::string& section, const Entry& one,
                                 const std::string& label) {
    return std::make_shared<Setting<T>>(from, label, std::vector<std::string>{section, one.key});
}

}

Preferences::Preferences(const Settings& settings, Offers offers) : kept_(std::make_unique<Held>(settings)) {
    const Lang& said = Lang::instance();

    // Węzły dla wszystkich stron, z etykietami wyrównanymi w obrębie sekcji — kontrolki stają
    // w jednej kolumnie, bo etykieta jest częścią wiersza węzła, a nie osobną kolumną układu.
    for (const Page& page : tabled()) {
        kept_->sections.emplace_back(page.section);

        int widest = 0;

        for (const Entry& one : page.entries)
            widest = std::max(widest, talcite::measured(said.get("settings", page.section, one.key)).wide);

        for (const Entry& one : page.entries) {
            const std::string label = aligned(said.get("settings", page.section, one.key), widest);

            std::shared_ptr<Knob> node;

            switch (one.kind) {
                case Kind::flag: node = made<bool>(settings, page.section, one, label); break;
                case Kind::number: {
                    const auto shaped = made<int>(settings, page.section, one, label);

                    shaped->range(one.least, one.most);
                    node = shaped;
                    break;
                }
                case Kind::secret: {
                    const auto shaped = made<std::string>(settings, page.section, one, label);

                    shaped->concealed(true);
                    node = shaped;
                    break;
                }
                case Kind::choice: {
                    const auto shaped = made<std::string>(settings, page.section, one, label);
                    auto [values, labels] = offered(one.offered, offers);

                    shaped->options(std::move(values), std::move(labels));
                    node = shaped;
                    break;
                }
                case Kind::list: {
                    const auto shaped = made<std::vector<std::string>>(settings, page.section, one, label);

                    shaped->options(offered(one.offered, offers).first);

                    node = shaped;
                    break;
                }
            }

            kept_->all.push_back(Made{page.section, one.key, label, node});
        }

        if (page.entries.empty()) kept_->all.push_back(Made{page.section, {}, {}, std::make_shared<Shelves>(settings)});
    }

    // Układ: Box → Frame → Column{ Find, Box{ Row{ lista, Column{ tytuł, Scroll{ strona } } } },
    // dół }. Zewnętrzny `Box` jest konieczny, jak w pomocy: zasłona liczy pudełko z życzenia
    // dziecka. Strona siedzi w przewijaku z paskiem, a ognisko z Tab i strzałek idzie za polem samo.
    const auto whole = std::make_shared<talcite::ui::Column>();
    const std::weak_ptr<talcite::ui::Column> inside = whole;

    // Szerokość jak w pomocy: do osiemdziesięciu kolumn z odstępem od krawędzi. Wysokość z treści
    // — tyle, ile chce kolumna, plus ramka — bo strony są krótkie i okno na cały ekran byłoby
    // w większości puste; górną granicą jest pokój.
    const talcite::ui::Box::Wish wish = [inside](talcite::ui::Size room) {
        const int wide = std::min(80, room.wide - 8);
        const int most = std::max(room.high - 2, 6);

        const auto kept = inside.lock();

        if (!kept) return talcite::ui::Size{wide, most};

        return talcite::ui::Size{wide, std::min(kept->wants({wide - 2, most}).high + 2, most)};
    };

    const auto box = std::make_shared<talcite::ui::Box>(wish);
    const auto frame = std::make_shared<talcite::ui::Frame>(
        said.get("settings", "title"), talcite::ui::FrameShape{talcite::ui::Border::twin});

    const auto finding = std::make_shared<talcite::ui::Row>(1);

    kept_->find = std::make_shared<talcite::ui::Field>(40);

    finding->children().add(std::make_shared<talcite::ui::Span>(said.get("settings", "find")));
    finding->children().add(kept_->find);

    const auto middle = std::make_shared<talcite::ui::Row>(2);

    // Lista sekcji ma stałą szerokość — najszerszy tytuł plus miejsce na wskaźnik — bo wiersz
    // układu daje dzieciom to, o co proszą, a lista bez szerokości prosi o wszystko.
    int widest = 0;

    for (const std::string& one : kept_->sections)
        widest = std::max(widest, talcite::measured(said.get("settings", one, "title")).wide);

    kept_->list = std::make_shared<talcite::ui::List>(widest + 2, static_cast<int>(kept_->sections.size()));

    for (const std::string& one : kept_->sections)
        kept_->list->children().add(std::make_shared<talcite::ui::ListItem>(said.get("settings", one, "title")));

    const auto right = std::make_shared<talcite::ui::Column>();

    kept_->title = std::make_shared<talcite::ui::Span>(std::string{});
    kept_->title->role("twa.hint");
    kept_->title->wrapped(true);
    kept_->page = std::make_shared<talcite::ui::Column>();

    // Pasek tylko wtedy, gdy strona się nie mieści — krótkie strony nie mają czego przewijać.
    const auto scrolled =
        std::make_shared<talcite::ui::Scroll>(talcite::ui::Axis::vertical, talcite::ui::ScrollShape{true, true});

    scrolled->children().add(kept_->page);

    // **Nad stroną zdanie, do czego służy** (U2), a nie jej nazwa — tę widać już zaznaczoną na
    // liście. Stoi tuż nad polami, przygaszone jak podpowiedź; pusty wiersz zabierałby na małym
    // ekranie miejsce pierwszemu polu.
    right->children().add(kept_->title);
    right->children().add(scrolled);

    // Prawa część bierze całą resztę szerokości: pasek, gdy stanie, stoi przy ramce okna, a nie
    // tuż za najszerszym polem strony — i nie skacze, gdy strona ma inne pola.
    const std::weak_ptr<talcite::ui::Column> righted = right;

    const auto stretched = std::make_shared<talcite::ui::Box>([righted](talcite::ui::Size room) {
        const auto kept = righted.lock();

        return talcite::ui::Size{room.wide, kept ? kept->wants(room).high : room.high};
    });

    stretched->children().add(right);

    middle->children().add(kept_->list);
    middle->children().add(stretched);

    // Przewijak chce tyle, ile dostanie, a kolumna daje dzieciom po kolei — wysoka strona
    // wypchnęłaby przyciski za ramkę. Środek siedzi więc w pudełku, które chce tyle, ile środek,
    // ale nie więcej niż zostało minus trzy wiersze: odstęp, podpowiedź i przyciski. `room`
    // w życzeniu to wolne miejsce od kolumny, więc pudełko wie, ile zostało, choć o rodzeństwie
    // niżej nic nie wie.
    const std::weak_ptr<talcite::ui::Row> midst = middle;

    const auto bounded = std::make_shared<talcite::ui::Box>([midst](talcite::ui::Size room) {
        const auto kept = midst.lock();
        const int most = std::max(room.high - 3, 0);

        if (!kept) return talcite::ui::Size{room.wide, most};

        return talcite::ui::Size{room.wide, std::min(kept->wants({room.wide, most}).high, most)};
    });

    bounded->children().add(middle);

    // Dół jak w każdym formularzu: podpowiedź w swoim wierszu, pod nią przyciski pośrodku.
    const auto bottom = std::make_shared<talcite::ui::Row>(1);

    kept_->hint = std::make_shared<talcite::ui::Span>(said.get("settings", "hint"));
    kept_->hint->role("twa.hint");

    const auto ok = std::make_shared<talcite::ui::Button>(said.get("dialog", "ok", "text"));
    const auto cancel = std::make_shared<talcite::ui::Button>(said.get("dialog", "cancel", "text"));

    for (const auto& [button, key] : {std::pair{ok, "ok"}, std::pair{cancel, "cancel"}}) {
        std::size_t at = 0;

        const std::string& letter = said.get("dialog", key, "key");

        if (!letter.empty()) button->keys().add(talcite::ui::Key{talcite::utf8::decode(letter, at)});
    }

    ok->primary(true);

    bottom->children().add(ok);
    bottom->children().add(cancel);

    const auto centered = std::make_shared<Centered>();

    centered->children().add(bottom);

    whole->children().add(finding);
    whole->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));
    whole->children().add(bounded);
    whole->children().add(kept_->hint);
    whole->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));
    whole->children().add(centered);

    frame->children().add(whole);
    box->children().add(frame);
    children().add(box);

    (void)ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        kept_->changed = true;
        close();

        return true;
    });

    (void)cancel->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        revert();
        close();

        return true;
    });

    helpful(*this, "options");

    (void)on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::escape) return false;

        // Esc w polu Find z tekstem najpierw czyści filtr; drugi Esc zamyka.
        if (!kept_->found.empty()) {
            kept_->find->text({});
            find({});

            return true;
        }

        revert();
        close();

        return true;
    });

    // `Add` i `Edit` na stronie bibliotek: okno zapamiętuje korzeń i zamyka się jak po OK — brudnopis
    // nakłada ekran, a potem otwiera okno biblioteki.
    (void)on<ShelfEvent>([this](ShelfEvent& what) {
        const auto kept = shared_from_this();

        kept_->shelved = what.root();
        kept_->changed = true;

        close();

        return true;
    });

    // Strzałka na liście przełącza stronę; wpisanie w Find przełącza w wykaz trafień.
    (void)kept_->list->on<talcite::ui::ScrollEvent>([this](talcite::ui::ScrollEvent&) {
        if (const std::optional<std::size_t> at = kept_->list->which(); at.has_value())
            if (kept_->sections[*at] != kept_->shown) show(kept_->sections[*at]);

        return false;
    });

    // **Wbudowaną mówi wiersz podpowiedzi**, dla ustawienia z ognisk: „Ctrl+D przywraca wbudowaną:
    // Unicode". Wiersz ustawienia ma na to tylko gwiazdkę — etykieta i pole zajmują okno. Ognisko
    // stoi w kontrolce, a wbudowaną zna ustawienie nad nią, więc idziemy w górę. Zmiana wartości
    // (także Ctrl+D) przestawia napis — zawsze według ustawienia z ogniskiem, kto by się nie zmienił.
    const auto hinted = [this] {
        const std::string fallback = kept_->aimed != nullptr ? kept_->aimed->fallback() : std::string{};
        const Lang& said = Lang::instance();

        kept_->hint->text(fallback.empty() ? said.get("settings", "hint") : filled(said.get("settings", "reverts"), {fallback}));
    };

    (void)on<talcite::ui::FocusEvent>([this, hinted](talcite::ui::FocusEvent& what) {
        const talcite::ui::Node* one = dynamic_cast<const talcite::ui::Node*>(what.target());

        while (one != nullptr && one != this && dynamic_cast<const Knob*>(one) == nullptr) one = one->parent();

        kept_->aimed = dynamic_cast<const Knob*>(one);
        hinted();

        return false;
    });

    (void)on<SettingEvent>([hinted](SettingEvent&) {
        hinted();

        return false;
    });

    // Ognisko przy otwarciu staje na Find — pierwszym chętnym — i to jest zamierzone: litery idą
    // od razu w szukanie, jak w każdym oknie ustawień z polem szukania. Żeby lista sekcji była
    // mimo to pod ręką, strzałki w górę i w dół z pola idą na listę, a Enter to OK (niżej).
    (void)kept_->find->on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        const talcite::ui::Code code = what.key().code();

        if (code == talcite::ui::Code::up || code == talcite::ui::Code::down) {
            const auto found = std::find(kept_->sections.begin(), kept_->sections.end(), kept_->shown);
            const int at = found == kept_->sections.end() ? 0 : static_cast<int>(found - kept_->sections.begin());
            const int many = static_cast<int>(kept_->sections.size());
            const int next = ((at + (code == talcite::ui::Code::down ? 1 : -1)) % many + many) % many;

            show(kept_->sections[static_cast<std::size_t>(next)]);

            return true;
        }

        if (kept_->find->text() != kept_->found) find(kept_->find->text());

        return false;
    });

    // Enter w Find talcite ogłasza jako `SubmitEvent`, a uchwyt naciska OK — czynność jest jedna,
    // w uchwycie przycisku. Dawniej uchwyt klawisza sam robił to, co OK (zapamiętanie i zamknięcie).
    // Tylko Find, jak dotąd — Enter w polach stron niczego nie zatwierdza.
    (void)kept_->find->on<talcite::ui::SubmitEvent>([&pressed = *ok](talcite::ui::SubmitEvent&) {
        pressed.pick();

        return true;
    });

    (void)kept_->find->on<talcite::ui::PasteEvent>([this](talcite::ui::PasteEvent&) {
        if (kept_->find->text() != kept_->found) find(kept_->find->text());

        return false;
    });

    show(kept_->sections.front());
}

Preferences::~Preferences() = default;

std::vector<std::string> Preferences::sections() const { return kept_->sections; }

const std::string& Preferences::shown() const { return kept_->shown; }

void Preferences::show(std::string_view section) {
    const auto found = std::find(kept_->sections.begin(), kept_->sections.end(), section);

    if (found == kept_->sections.end()) return;

    kept_->shown = *found;
    kept_->list->which(static_cast<std::size_t>(found - kept_->sections.begin()));

    paged();
}

const std::string& Preferences::found() const { return kept_->found; }

void Preferences::find(std::string text) {
    kept_->found = std::move(text);

    if (kept_->find->text() != kept_->found) kept_->find->text(kept_->found);

    paged();
}

// Prawa część od nowa: strona sekcji albo wykaz trafień. Węzły przepinamy, nie tworzymy —
// brudnopis zostaje w nich. W wykazie każde trafienie dostaje przedrostek sekcji w osobnym wierszu
// układu, bo sam węzeł swojej sekcji nie pokazuje.
void Preferences::paged() {
    const Lang& said = Lang::instance();

    // Wiersze wykazu trafień trzeba rozpiąć jawnie: węzeł zdjęty razem z wierszem pamiętałby
    // rodzica, którego już nie ma, i nie dałby się przypiąć nigdzie indziej.
    for (const auto& row : kept_->rows) row->children().clear();

    kept_->rows.clear();
    kept_->page->children().clear();

    if (!kept_->found.empty()) {
        const std::string wanted = lowered(kept_->found);

        kept_->title->text(said.get("settings", "matches"));

        for (const Made& one : kept_->all) {
            if (one.label.empty()) continue;

            const std::string label = lowered(one.label);
            const std::string key = lowered(one.section + "." + one.key);

            if (label.find(wanted) == std::string::npos && key.find(wanted) == std::string::npos) continue;

            const auto row = std::make_shared<talcite::ui::Row>(1);
            const auto prefix = std::make_shared<talcite::ui::Span>(said.get("settings", one.section, "title") + " ·");

            prefix->role("twa.options.match");

            row->children().add(prefix);
            row->children().add(one.node);

            kept_->rows.push_back(row);
            kept_->page->children().add(row);
        }

        return;
    }

    kept_->title->text(said.get("settings", kept_->shown, "about"));

    for (const Made& one : kept_->all)
        if (one.section == kept_->shown) kept_->page->children().add(one.node);
}

// Wartości z węzłów do magazynu — woła ekran po OK, bo to on trzyma `Settings&`.
void Preferences::apply(Settings& into) const {
    for (const Made& one : kept_->all) one.node->apply(into);
}

// Czy okno zamknięto przez OK — ekran pyta o to po `CloseEvent`, bo sam nie odróżnia OK od Cancel,
// a nakłada zmiany i zakłada skórkę tylko po OK.
bool Preferences::changed() const { return kept_->changed; }

// Korzeń, dla którego strona bibliotek prosi o okno biblioteki (pusty — katalog czynnego panelu);
// nic, gdy okno zamknięto inaczej.
const std::optional<std::filesystem::path>& Preferences::shelved() const { return kept_->shelved; }

void Preferences::revert() {
    for (const Made& one : kept_->all) one.node->revert(kept_->settings);
}

}
