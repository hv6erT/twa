#include "twa/lang.hpp"

#include <algorithm>
#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/fs.hpp"
#include "talcite/host.hpp"
#include "talcite/json.hpp"
#include "talcite/trouble.hpp"
#include "twa/codecs.hpp"
#include "twa/paths.hpp"

namespace twa {

namespace {

namespace stdfs = std::filesystem;

// Kod podstawy: angielski, z pliku jak każdy inny język — w programie żadnego napisu nie ma.
// Kody jak w BCP 47 (`en-US`, `pl-PL`), bo tak nazywają je systemy i tak nazywa pliki człowiek.
constexpr const char* base = "en-US";

constexpr const char* ending = ".json";

// Plik języka względem katalogu programu — szuka go `paths::fetched`: najpierw u użytkownika,
// potem obok programu.
stdfs::path filed(std::string_view code) { return stdfs::path{"lang"} / (std::string{code} + ending); }

}

// `Lang` jest magazynem, ale **prywatnie**: dziedziczenie publiczne wypuściłoby na zewnątrz `set`
// i `reset`, a plik tłumaczenia jest do czytania. Wychodzą stąd dwa napisy — `get` i `plain` —
// i oba oddają **odwołanie**, nie kopię, bo etykiety programu bierze się przy każdym budowaniu
// ekranu. To jest jedyny powód, dla którego `Store` ma osobne `text()` obok `get<std::string>`.
//
// Warstwa dolna to angielski, górna to wybrany język — i tu dolna **przychodzi z pliku**, a nie
// z napisu wkompilowanego jak w `Settings`. Dlatego wchodzi przez `lay()` tekstem, który `Lang`
// sam wczytał: `Disk` zostaje jeden i celuje wyłącznie w plik wybranego języka.
//
// Rodzi się **bez słów** — pusty dokument, więc każdy `get` przed pierwszym `read` rzuca. Dawniej
// konstruktor czytał angielski sam, czekając na dysk na tym wątku, który akurat spytał pierwszy;
// dziś czyta go start programu obietnicą.
Lang::Lang() : Store({}, codecs::json()) { lay("{}"); }

Lang::~Lang() = default;

Lang& Lang::instance() {
    static Lang one;

    return one;
}

stdfs::path Lang::where() { return paths::user() / "lang"; }

const std::string& Lang::code() const { return code_; }

// Języki z katalogu użytkownika i z katalogu obok programu (`paths::listed`), `en-US` na czele,
// gdy jest — wykaz mówi tym, co leży na dysku, bo nic innego nie ma. Ta sama nazwa w obu miejscach
// to jeden język. Liczone przy każdym wołaniu, na puli.
talcite::Promise<std::vector<std::string>> Lang::all() {
    return paths::listed("lang", ending).then([](std::vector<std::string> made) {
        const auto found = std::find(made.begin(), made.end(), base);

        if (found != made.end()) std::rotate(made.begin(), found, found + 1);

        return made;
    });
}

// Wykaz z nazwą każdego języka we własnym języku (`meta.name`), dla opcji — „Deutsch (de-DE)"
// czyta się lepiej niż sam kod, gdy języków jest kilka. Nazwy nie ma w pliku spoza programu albo
// plik się nie czyta: zostaje pusta, a lista pokaże sam kod. Pliki czyta pula, wszystkie naraz.
talcite::Promise<std::vector<Spoken>> Lang::named() {
    return all().then([](std::vector<std::string> codes) {
        const auto made = std::make_shared<std::vector<Spoken>>();
        const codecs::Json codec = codecs::json();

        std::vector<talcite::Promise<void>> each;

        for (std::string& code : codes) made->push_back(Spoken{std::move(code), {}});

        for (std::size_t at = 0; at < made->size(); ++at)
            each.push_back(paths::fetched(filed((*made)[at].code)).then([made, at, codec](std::optional<talcite::Bytes> got) {
                if (!got) return;

                const talcite::json::Value whole = codec.decoded(*got);
                const talcite::json::Value* meta = talcite::json::member(whole, "meta");
                const talcite::json::Value* name = meta != nullptr ? talcite::json::member(*meta, "name") : nullptr;

                if (name != nullptr && name->string() != nullptr) (*made)[at].name = *name->string();
            }));

        return talcite::Promise<void>::all_settled(std::move(each)).then([made] { return std::move(*made); });
    });
}

namespace {

std::string folded(std::string_view said) {
    std::string made{said};

    for (char& one : made)
        if (one >= 'A' && one <= 'Z') one = static_cast<char>(one - 'A' + 'a');

    return made;
}

}

// Język z wykazu najbliższy wskazanemu: ten sam znacznik (bez wielkości liter), a gdy go nie ma —
// pierwszy w tym samym języku, w porządku wykazu. Brak dopasowania to pusty napis; wołający wie,
// co wtedy wybrać. `pl` i `pl-PL` trafiają w polski, `en-AU` w pierwszy angielski z wykazu.
std::string Lang::nearest(std::string_view wanted, const std::vector<std::string>& known) {
    for (const std::string& one : known)
        if (folded(one) == folded(wanted)) return one;

    const std::string tongue = folded(wanted.substr(0, wanted.find('-')));

    for (const std::string& one : known)
        if (folded(std::string_view{one}.substr(0, one.find('-'))) == tongue) return one;

    return {};
}

// Język opisów ze źródeł (`metadata.language`, `metadata.fallback`): `auto` to język systemu tak,
// jak go system podaje — źródła przyjmują sam język i język z krajem — a bez języka systemu
// angielski. Każda inna wartość idzie, jak stoi.
std::string Lang::spoken(std::string_view chosen) {
    if (chosen != "auto") return std::string{chosen};

    const std::string found = talcite::language();

    return found.empty() ? std::string{base} : found;
}

// Od nowa: angielski pod spód, język `code` na wierzch — kod podaje ten, kto zna ustawienia
// (`Program` na starcie, ekran paneli po OK w opcjach), bo `Lang` ustawień nie zna. Pliki czyta
// pula, a warstwy wchodzą na pętli (`here`), w jednym obrocie, bo `get` oddaje odwołania do środka
// magazynu: odwołanie żyje najwyżej do końca zdarzenia, w którym je wzięto. **Odrzucenie znaczy
// brak angielskiego** — bez niego nie ma czym mówić i to jest jedyna rzecz, o którą wołający musi
// zapytać. Język, którego nie ma albo się nie czyta, zostawia sam angielski i `code` mówi `en-US`;
// gdy ustawiony jest sam angielski, górnej warstwy nie ma po co zapełniać — ten sam plik dwa razy
// w pamięci niczemu by nie służył.
//
// **Odrzucenie niczego nie zmienia.** Angielski wchodzi pierwszy, a `lay()` przy zepsutym tekście
// rzuca, nie ruszając tego, co stoi; górna warstwa schodzi dopiero po nim. Na starcie „to, co stoi"
// to brak słów, więc program kończy się komunikatem; przy zmianie języka w działającym programie
// zostają dawne napisy, a ekran mówi, czego nie dało się wczytać. Dawniej obie warstwy schodziły
// przed wczytaniem, a wybrany język wchodził i bez angielskiego — pół słownika, który rzucał przy
// pierwszym brakującym kluczu.
talcite::Promise<void> Lang::read(std::string code) {
    // `auto` to język systemu, dopasowany do plików, które leżą na dysku (`nearest`) — a gdy żaden
    // nie pasuje, angielski. Wykaz plików czyta pula, więc to jeszcze jedno ogniwo przed odczytem.
    if (code == "auto")
        return all()
            .then([](std::vector<std::string> known) { return nearest(talcite::language(), known); })
            .here()
            .then([this](std::string found) { return read(found.empty() ? std::string{base} : found); });

    struct Found {
        std::optional<talcite::Bytes> base;
        std::optional<talcite::json::Value> chosen;
    };

    const auto found = std::make_shared<Found>();
    const codecs::Json codec = codecs::json();

    talcite::Promise<void> english =
        paths::fetched(filed(base)).then([found](std::optional<talcite::Bytes> got) { found->base = std::move(got); });

    // Wybrany język dekoduje pula; plik, którego nie ma, który się nie czyta albo nie jest obiektem,
    // zostawia sam angielski — po cichu, bo `code()` i tak to zdradza.
    talcite::Promise<void> chosen =
        code == base ? talcite::Promise<void>{[](auto resolve, auto) { resolve(); }}
                     : paths::fetched(filed(code)).then([found, codec](std::optional<talcite::Bytes> got) {
                           if (!got) return;

                           talcite::json::Value made = codec.decoded(*got);

                           if (made.object() != nullptr) found->chosen = std::move(made);
                       });

    return talcite::Promise<void>::all_settled(std::move(english), std::move(chosen))
        .here()
        .then([this, found, code] {
            std::string said =
                "Cannot load the language file:\n" + talcite::fs::to_string(where() / (std::string{base} + ending));

            if (!found->base) throw talcite::Trouble{said};

            try {
                lay(talcite::text(*found->base));
            } catch (const std::exception& why) {
                throw talcite::Trouble{said + "\n" + why.what()};
            }

            reset();

            code_ = base;

            if (found->chosen) {
                disk().take(*found->chosen);

                code_ = code;
            }
        });
}

// Wstawienie w napis z `Lang`: każde `{}` bierze po kolei jedną wartość, od lewej. Gdy wartości
// zabraknie, `{}` zostaje, jak stało; nadmiarowe przepadają — bez formatowania, bo więcej nikt tu
// nie potrzebuje. Szukanie idzie za wstawionym tekstem, żeby `{}` w wartości (ścieżka
// może mieć klamry) nie połknęło następnej.
std::string filled(std::string said, std::initializer_list<std::string_view> with) {
    std::size_t from = 0;

    for (const std::string_view one : with) {
        const std::size_t at = said.find("{}", from);

        if (at == std::string::npos) break;

        said.replace(at, 2, one);
        from = at + one.size();
    }

    return said;
}

// **Skrót z pliku języka to jeden klawisz albo kilka, po przecinku ze spacją**: „Alt+K, Alt+Л".
// Rosyjski i ukraiński potrzebują dwóch: człowiek z układem ЙЦУКЕН naciska ten sam klawisz
// fizyczny, a terminal przysyła mu cyrylicę, nie łacinę — więc skrót trzyma obie litery. Separator
// to przecinek ze spacją, nie sam przecinek, żeby „Ctrl+," dało się kiedyś zapisać.
//
// Część, której nie da się przeczytać, unieważnia cały wpis — jak w `Key::from_string`: pół skrótu
// byłoby innym skrótem, a wpis bez klawiszy zostawia czynność tylko w menu.
std::vector<talcite::ui::Key> keys_from(std::string_view written) {
    std::vector<talcite::ui::Key> made;

    while (!written.empty()) {
        const std::size_t cut = written.find(", ");

        const std::optional<talcite::ui::Key> one = talcite::ui::Key::from_string(written.substr(0, cut));

        if (!one.has_value()) return {};

        made.push_back(*one);

        if (cut == std::string_view::npos) break;

        written.remove_prefix(cut + 2);

        if (written.empty()) return {};
    }

    return made;
}

// Podpowiedź w menu, w pomocy i w komunikatach pokazuje **pierwszy** klawisz — ten łaciński, który
// stoi na klawiaturze. Drugi działa, ale miejsca na dwa zapisy nie ma ani w menu, ani w zdaniu.
std::string key_shown(std::string_view written) {
    const std::vector<talcite::ui::Key> keys = keys_from(written);

    return keys.empty() ? std::string{} : talcite::ui::to_string(keys.front());
}

// Czy naciśnięty klawisz to któryś z wpisu — regułą `alike`, jak każdy skrót na talcite.
bool struck(std::string_view written, talcite::ui::Key pressed) {
    const std::vector<talcite::ui::Key> keys = keys_from(written);

    return std::any_of(keys.begin(), keys.end(), [pressed](talcite::ui::Key one) { return talcite::ui::alike(one, pressed); });
}

}
