#include "twa/codecs.hpp"
#include "twa/settings.hpp"
#include "twa/paths.hpp"
#include "twa/rewrite.hpp"

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <exception>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "talcite/trouble.hpp"

namespace twa {

namespace {

namespace stdfs = std::filesystem;

constexpr const char* named = "settings.json";

// **Wartości wbudowane, wkompilowane w program.** Plik użytkownika trzyma tylko to, co od nich
// odbiega, więc ten tekst jest jedynym miejscem, gdzie wartość domyślna w ogóle stoi — i jedynym,
// które trzeba ruszyć, żeby ją zmienić dla wszystkich, także dla tych, którzy już mają swój plik.
//
// **Każda wartość leży w sekcji** — klucz najwyższego poziomu to sekcja, nigdy wartość. Okno
// opcji pokaże sekcje jako strony, a węzeł ustawienia adresuje wartość drogą o co najmniej
// dwóch członach. `libraries` to sekcja-wykaz: jej wartością jest lista bibliotek, bo biblioteka
// nie ma klucza, ma korzeń. Dawne luźne `skin` i `language` oraz sekcja `display` zeszły się
// w `appearance`; stary plik z tamtymi kluczami zostaje nieruszony i nieczytany — cudze klucze
// zostają, a programu w tamtym układzie nikt nie miał.
constexpr const char* plain_text = R"({
  "appearance": {
    "skin": "twilight-dark",
    "language": "auto",
    "colors": "auto",
    "glyphs": "auto",
    "pictures": "pixels",
    "dropdown": false
  },
  "panel": {
    "columns": ["name", "size", "written"],
    "hidden": false,
    "sort": "name",
    "reverse": false,
    "exact": false,
    "runnable": false,
    "start": "last",
    "sizes": "long",
    "units": "1024",
    "prefixes": "mc"
  },
  "editor": {
    "wrap": false,
    "scrollbar": false,
    "save": "auto"
  },
  "libraries": [],
  "mailboxes": [],
  "shelf": {
    "confirm_erase": true,
    "least_room": 512,
    "only": false,
    "columns": ["state", "name", "title", "year"],
    "drop": "place",
    "recognize": "ask",
    "tidy": "plan"
  },
  "metadata": {
    "results": 8,
    "language": "auto",
    "fallback": "en-US",
    "films": ["tmdb", "wikidata", "tvmaze", "wikipedia"],
    "music": ["musicbrainz", "coverart", "wikidata", "wikipedia", "listenbrainz"]
  },
  "keys": {
    "tmdb": ""
  },
  "share": {
    "autostart": true,
    "boxes": false,
    "scan": "auto",
    "blocked": [
      "*.exe", "*.com", "*.scr", "*.pif", "*.bat", "*.cmd", "*.ps1", "*.vbs", "*.vbe", "*.js", "*.jse",
      "*.wsf", "*.hta", "*.msi", "*.lnk", "*.jar", "*.sh", "*.app", "*.dmg"
    ],
    "largest": 0,
    "port": 9418,
    "discovery": [
      "stun.l.google.com:19302",
      "stun.cloudflare.com:3478",
      "stun.nextcloud.com:443"
    ],
    "limit": 0
  },
  "log": {
    "level": "warned",
    "keep": 1
  }
})";

// Tekst ustawień po ręcznej robocie człowieka, poprawiony tam, gdzie da się to zrobić bez
// zgadywania, co miał na myśli:
//
// - komentarze `//` i `/* */` poza napisami znikają;
// - przecinek przed `}` albo `]` znika;
// - ucięty koniec się domyka: napis, a potem nawiasy w odwrotnej kolejności. Para ucięta przed
//   wartością albo w środku słowa `true`/`false`/`null` wypada cała — wartości nie dopisujemy.
//
// Czego tak nie da się naprawić, tego nie przeczyta dekoder, i naprawa kończy się odmową. Znaku BOM
// nie ruszamy: dekoder przeskakuje go sam, więc plik z samym BOM-em nie jest uszkodzony.
//
// Stan to stos ramek, a w każdej — czego ramka teraz czeka: klucza, wartości albo następnego.
// Dwukropek nie ma osobnego stanu: po kluczu ramka czeka na wartość, z dwukropkiem czy bez.
std::string mended(std::string_view given) {
    enum class Want : std::uint8_t { key, value, next };

    struct Frame {
        char open;
        Want want;
        std::size_t mark;
    };

    std::string made;
    std::vector<Frame> frames;

    bool quoted = false;
    bool escaped = false;
    std::size_t word = std::string::npos;

    // Początek wartości: w obiekcie para zaczyna się od klucza (tam jest znacznik), w tablicy od
    // samej wartości.
    const auto valued = [&frames, &made] {
        if (frames.empty()) return;

        Frame& top = frames.back();

        if (top.open == '[' && top.want == Want::value) top.mark = made.size();

        top.want = Want::next;
    };

    const auto dropped_comma = [&made] {
        while (!made.empty() && std::isspace(static_cast<unsigned char>(made.back())) != 0) made.pop_back();

        if (!made.empty() && made.back() == ',') made.pop_back();
    };

    for (std::size_t at = 0; at < given.size(); ++at) {
        const char one = given[at];

        if (quoted) {
            made += one;

            if (escaped) escaped = false;
            else if (one == '\\') escaped = true;
            else if (one == '"') quoted = false;

            continue;
        }

        if (one == '/' && at + 1 < given.size() && given[at + 1] == '/') {
            while (at < given.size() && given[at] != '\n') ++at;

            continue;
        }

        if (one == '/' && at + 1 < given.size() && given[at + 1] == '*') {
            const std::size_t end = given.find("*/", at + 2);

            if (end == std::string_view::npos) break;

            at = end + 1;

            continue;
        }

        const bool letter = std::isalnum(static_cast<unsigned char>(one)) != 0 || one == '-' || one == '+' || one == '.';

        if (!letter) word = std::string::npos;

        switch (one) {
            case '{':
            case '[': {
                const std::size_t mark = made.size();

                valued();

                frames.push_back(Frame{one, one == '{' ? Want::key : Want::value, mark});

                break;
            }
            case '}':
            case ']':
                dropped_comma();

                if (!frames.empty()) frames.pop_back();

                break;
            case ',':
                if (!frames.empty()) frames.back().want = frames.back().open == '{' ? Want::key : Want::value;

                break;
            case '"':
                quoted = true;

                if (!frames.empty() && frames.back().open == '{' && frames.back().want == Want::key) {
                    frames.back().mark = made.size();
                    frames.back().want = Want::value;
                } else {
                    valued();
                }

                break;
            default:
                if (letter && word == std::string::npos) {
                    word = made.size();

                    valued();
                }
        }

        made += one;
    }

    if (quoted) {
        if (escaped) made.pop_back();

        made += '"';
    }

    // Słowo urwane w środku — `tru`, `fals`, `nul` — nie jest wartością.
    bool torn = false;

    if (word != std::string::npos)
        for (const std::string_view whole : {"true", "false", "null"}) {
            const std::string_view tail = std::string_view{made}.substr(word);

            if (tail.size() < whole.size() && whole.starts_with(tail)) torn = true;
        }

    while (!frames.empty()) {
        const Frame top = frames.back();

        // Para bez wartości — klucz bez dwukropka albo bez wartości — i urwane słowo wypadają.
        if (torn || (top.open == '{' && top.want == Want::value)) made.resize(top.mark);

        torn = false;

        dropped_comma();

        made += top.open == '{' ? '}' : ']';

        frames.pop_back();

        if (!frames.empty()) frames.back().want = Want::next;
    }

    return made;
}

// Kopia oryginału przed nadpisaniem: to, czego naprawa nie odczytała, człowiek odzyska z niej ręką.
stdfs::path broken(const stdfs::path& where) {
    stdfs::path made = where;

    made += ".broken";

    return made;
}

// Kopia pisana tak jak sam plik ustawień, z prawami zawężonymi do właściciela **przed pierwszym
// bajtem**: w oryginale leżą klucze do usług, więc kopia nie może być czytelna szerzej niż on.
// Zwykłe kopiowanie brało prawa od oryginału, a oryginał z ręki człowieka bywa czytelny dla
// wszystkich.
talcite::Promise<void> sheltered(const stdfs::path& where, talcite::Bytes given) {
    const Rewrite one{broken(where), Rewrite::Way::automatic, stdfs::perms::owner_read | stdfs::perms::owner_write};

    return one.open()
        .then([one, given = std::move(given)] { return one.write(given); })
        .then([one] { return one.seal(); })
        .fail([one](const std::exception&) { one.drop(); });
}

}

// `Settings` **jest** magazynem, więc po nim dziedziczy, a nie trzyma go w środku. Cały dostęp —
// `get`, `plain`, `set`, `reset`, `has`, `changed`, `keys` — przychodzi z `Store` i nie ma tu ani
// jednej przykrywki. Zostaje to, czego `Store` wiedzieć nie może: **gdzie** leży plik, **co** stoi
// pod spodem i **jak głośno** wolno zawieść.
//
// **Zwykły obiekt, nie singleton.** Tworzy go `main`, tak jak `Term`, a rozdaje `Program` — w dół
// drzewa, o jeden krok: pisze ten, kto trzyma `Settings&` (program, ekran paneli, ekran naprawy),
// okna dostają `const Settings&` i oddają wartości. Konstruktor dysku nie dotyka: kładzie same
// wartości wbudowane, a plik czyta `read()` — próba z własnym plikiem nie musi po sobie sprzątać.
Settings::Settings() : Settings(paths::user() / named) {}

Settings::Settings(stdfs::path where) : Store(std::move(where), codecs::json()) { lay(plain_text); }

Settings::~Settings() = default;

const stdfs::path& Settings::where() const { return disk().where(); }

// Od nowa: zdejmujemy wszystkie odstępstwa i wczytujemy plik. **Obietnica**: czy plik jest i co
// w nim stoi, sprawdza pula, a warstwa wchodzi na pętli (`here`) — tam, gdzie magazyn się czyta;
// podmiana w puli byłaby wyścigiem z malowaniem. Dawniej odczyt czekał na pulę wprost, bo był tylko
// na starcie; dziś start jest łańcuchem obietnic w `Program`, a wątek główny na dysk nie czeka
// nigdy. Brak pliku to zwykły pierwszy raz,
// a plik zepsuty to kłopot, o którym trzeba wiedzieć — ale nie taki, żeby program stanął.
// Ustawienia chodzą wtedy na wbudowanych. **To rozstrzygnięcie należy tutaj, nie do `Store`**:
// ten sam `Disk::read` rzuca, a `Lang` kończy przy braku angielskiego i skórki odmawiają
// przełączenia. Gdyby `Store` zwracał bool, każdy z trzech dostawałby fałsz, który wolno zignorować
// — i był ignorowany.
//
// Plik, którego nie da się przeczytać, **zostaje uszkodzony** (`damaged()`), dopóki człowiek nie
// rozstrzygnie, co z nim zrobić. Do tego czasu zapis odmawia: jedna literówka w pliku i zwykła
// zmiana sortowania nadpisywały dawniej cały plik człowieka — razem z kluczami do usług.
//
// Obietnica spełnia się zawsze — także przy pliku zepsutym, bo to nie jest porażka odczytu, tylko
// jego wynik: `damaged()` mówi o nim po spełnieniu. Katalog w miejscu pliku liczy się jak brak.
talcite::Promise<void> Settings::read() {
    const auto present = std::make_shared<bool>(false);
    const auto layer = std::make_shared<std::optional<talcite::json::Value>>();

    talcite::Promise<talcite::json::Value> content = disk().read();

    talcite::Promise<void> looked =
        talcite::fs::kind(where()).then([present, layer, content](talcite::fs::Kind kind) mutable {
            *present = kind == talcite::fs::Kind::file || kind == talcite::fs::Kind::link;

            if (!*present) return talcite::Promise<void>{[](auto resolve, auto) { resolve(); }};

            return content.then([layer](talcite::json::Value made) { *layer = std::move(made); });
        });

    return talcite::Promise<void>::all_settled(std::move(looked)).here().then([this, present, layer] {
        reset();

        damaged_ = *present && !layer->has_value();

        if (layer->has_value()) disk().take(**layer);
    });
}

bool Settings::damaged() const { return damaged_; }

// Zapis to obietnica: treść koduje się od razu, dysk robi pula, a błąd przychodzi odrzuceniem.
// Przy uszkodzonym pliku — odrzucenie od razu, bez dotykania dysku.
talcite::Promise<void> Settings::write() const {
    if (damaged_)
        return talcite::Promise<void>{[](auto, auto reject) {
            reject(std::make_exception_ptr(talcite::Trouble{"The settings file is damaged and stays untouched."}));
        }};

    return disk().write();
}

// **Naprawa**: tekst pliku przez `mended`, potem dekoder — w puli. Czego dekoder i tak nie przeczyta,
// tego nie zgadujemy: odrzucenie `talcite::Trouble`, plik nietknięty. Gdy się udało, oryginał idzie
// obok jako `settings.json.broken`, warstwa wchodzi **na wątku pętli** (tam czyta się magazyn),
// a plik zapisuje się już zwykłą drogą. Zapis koduje warstwę na nowo, więc układ pliku jest odtąd
// nasz — komentarzy i tak nie było w czym przechować.
talcite::Promise<void> Settings::repair() {
    const stdfs::path where = disk().where();
    const codecs::Json codec = codecs::json();

    return talcite::fs::read(where)
        .then([codec, where](talcite::Bytes given) {
            std::string text(given.size(), '\0');

            for (std::size_t at = 0; at < given.size(); ++at) text[at] = static_cast<char>(given[at]);

            talcite::json::Value made;

            try {
                made = codec.decoded(talcite::bytes(mended(text)));
            } catch (const std::exception& why) {
                throw talcite::Trouble{std::string{"The settings file cannot be repaired: "} + why.what()};
            }

            if (made.object() == nullptr) throw talcite::Trouble{"The settings file cannot be repaired: not an object."};

            return sheltered(where, std::move(given)).then([made] { return made; });
        })
        .here()
        .then([this](talcite::json::Value made) {
            reset();
            disk().take(made);

            damaged_ = false;

            return disk().write();
        });
}

// **Przywrócenie wbudowanych**: oryginał obok jako `settings.json.broken`, warstwa użytkownika pusta,
// a pusty plik na miejsce starego. Klucze do usług też znikają — dlatego kopia.
talcite::Promise<void> Settings::restore() {
    const stdfs::path where = disk().where();

    return talcite::fs::read(where)
        .then([where](talcite::Bytes given) { return sheltered(where, std::move(given)); })
        .here()
        .then([this] {
            reset();

            damaged_ = false;

            return disk().write();
        });
}

}
