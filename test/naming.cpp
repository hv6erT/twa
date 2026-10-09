#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/json.hpp"
#include "talcite/seam.hpp"
#include "twa/codecs.hpp"

#include "talcite/fs.hpp"

#include "proving.hpp"

// Spójność CLAUDE.md z kodem: każda nazwa ujęta w opisie w odwrotne apostrofy ma naprawdę
// istnieć. Opis mówiący o rzeczach nieistniejących wygląda na prawdę i dlatego jest gorszy niż
// brak opisu.
//
// **Nazwa jest sprawdzana wobec dokumentu, który ją definiuje**, a nie wobec sklejki całego
// tekstu projektu. To jest cała różnica względem poprzedniej próby: tamta pytała „czy to słowo
// gdzieś pada", więc klucz `panel.sort` przechodził dlatego, że jakiś komentarz zapisał go
// z kropką, a równie prawdziwy `panel.exact` nie przechodził wcale — bo nazw z kropkami tamto
// wyrażenie regularne w ogóle nie widziało. W tej dziurze przeżyła martwa rola `twa.preview`,
// której nie było w żadnej skórce.
//
// Rodziny nazw i ich źródła prawdy:
//
//   nazwa C++          — źródła twa i talcite (o tym niżej)
//   rola skórki        — klucze `styles` i `glyphs` w `skins/*.json` i w skórce wbudowanej
//   klucz `Lang`       — ścieżki w `lang/en-US.json`
//   klucz ustawień     — ścieżki w dokumencie wbudowanym w `settings.cpp`
//   nazwa skórki       — nazwy plików w `skins/`
//   nazwa pliku        — wykaz plików projektu
//
// **Nazwy cudzej i odrzuconej nie ubieramy w odwrotne apostrofy.** Powód, dla którego czegoś
// u nas nie ma, należy do zdania, które o tym mówi, a nie do listy wyjątków w próbie — lista
// wyjątków jest kryjówką i tak właśnie przeżyło `Skin::get_def`, nazwane tam „z talcite", choć
// w talcite od przemianowania na `plain` go nie ma. Dlatego listy wyjątków tu nie ma wcale.
//
// Próba **nie sprawdza samej siebie**: własnego pliku nie wciąga do stogu. Inaczej każda nazwa
// wypisana w niej dowodziłaby swojego istnienia, a wpisu nie dałoby się uczciwie zdjąć, bo
// zdjęcie nigdy by nie zabolało.
//
// Jedno miejsce zostaje słabsze świadomie: **nazwa C++ bez kwalifikatora** szukana jest w tekście
// źródeł razem z komentarzami. Komentarze są tu jedynym zaczepieniem słownika Midnight Commandera
// (`display_mini_info`, `STATUSBAR_COLOR`), więc wycięcie ich kazałoby rozbroić w opisie każdą
// nazwę MC i stracić tę wiedzę. Nazwa z kwalifikatorem (`Panel::hold`) sprawdzana jest mocniej:
// musi stać w źródłach dosłownie albo w ciele swojej klasy — także odziedziczonym.

#ifndef TWA_TALCITE_DIR
#define TWA_TALCITE_DIR ""
#endif

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Value;

// Parsowanie tym samym szwem, którym czyta program; krzywy tekst to wartość pusta (null), a nie
// wyjątek — próba ma powiedzieć, **który** plik jest nie do odczytania, i sprawdzać dalej.
Value parsed(std::string_view text) {
    try {
        return twa::codecs::json().decoded(talcite::bytes(text));
    } catch (const talcite::Refused&) {
        return Value{};
    }
}

// Korzeń projektu liczony od tego pliku: `test/naming.cpp` leży o jeden katalog niżej.
stdfs::path root() { return stdfs::path{__FILE__}.parent_path().parent_path(); }

std::string slurped(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    std::ostringstream held;

    held << input.rdbuf();

    return held.str();
}

bool ends(std::string_view whole, std::string_view tail) {
    return whole.size() >= tail.size() && whole.compare(whole.size() - tail.size(),
                                                        tail.size(), tail) == 0;
}

bool coded(const stdfs::path& one) {
    const std::string ending = talcite::fs::to_string(one.extension());

    return ending == ".hpp" || ending == ".cpp";
}

// Tekst źródeł. Własny plik zostaje poza stogiem — patrz uwaga na górze.
std::string gathered(const stdfs::path& from, bool deep = true) {
    std::string whole;

    if (!stdfs::exists(from)) return whole;

    const auto take = [&whole](const stdfs::directory_entry& one) {
        if (one.is_regular_file() && coded(one.path()) && one.path().filename() != "naming.cpp")
            whole += slurped(one.path()) + '\n';
    };

    if (deep)
        for (const auto& one : stdfs::recursive_directory_iterator{from}) take(one);
    else
        for (const auto& one : stdfs::directory_iterator{from}) take(one);

    return whole;
}

bool wordy(char one) { return std::isalnum(static_cast<unsigned char>(one)) != 0 || one == '_'; }

// Wystąpienie całym słowem, a nie kawałkiem innego: `put` nie może zaliczyć się przez `output`.
bool present(std::string_view whole, std::string_view stem) {
    if (stem.empty()) return false;

    for (std::size_t at = whole.find(stem); at != std::string_view::npos;
         at = whole.find(stem, at + 1)) {
        const bool before = at == 0 || !wordy(whole[at - 1]);
        const bool after = at + stem.size() == whole.size() || !wordy(whole[at + stem.size()]);

        if (before && after) return true;
    }

    return false;
}

// Ciało klasy albo struktury o podanej nazwie i wykaz jej podstaw. Szukamy słowa `class` albo
// `struct` **przed** nazwą, żeby nie wziąć użycia za deklarację, i przeskakujemy zapowiedzi
// (`class Panel;`), bo one ciała nie mają.
struct Told {
    std::string body;
    std::vector<std::string> above;
};

std::vector<Told> told(std::string_view whole, std::string_view name) {
    std::vector<Told> every;

    for (std::size_t at = whole.find(name); at != std::string_view::npos;
         at = whole.find(name, at + 1)) {
        if (at + name.size() < whole.size() && wordy(whole[at + name.size()])) continue;

        std::size_t back = at;

        while (back > 0 && (whole[back - 1] == ' ' || whole[back - 1] == '\t')) --back;

        const bool klass = back >= 5 && whole.substr(back - 5, 5) == "class";
        const bool structure = back >= 6 && whole.substr(back - 6, 6) == "struct";

        if (!klass && !structure) continue;

        Told made;

        std::size_t here = at + name.size();
        std::string bases;

        while (here < whole.size() && whole[here] != '{' && whole[here] != ';') {
            bases += whole[here];
            ++here;
        }

        if (here == whole.size() || whole[here] == ';') continue;

        std::size_t deep = 0;
        const std::size_t from = here;

        for (; here < whole.size(); ++here) {
            if (whole[here] == '{') ++deep;
            else if (whole[here] == '}' && --deep == 0) break;
        }

        made.body = std::string{whole.substr(from, here - from)};

        std::string word;

        for (const char one : bases) {
            if (wordy(one)) {
                word += one;
            } else {
                if (word.size() > 2 && word != "public" && word != "private" &&
                    word != "protected" && word != "virtual")
                    made.above.push_back(word);

                word.clear();
            }
        }

        if (!word.empty() && word != "public" && word != "private" && word != "protected")
            made.above.push_back(word);

        every.push_back(std::move(made));
    }

    return every;
}

// Ścieżki kropkowane dokumentu JSON: `{"panel": {"sort": …}}` daje `panel` i `panel.sort`.
void flat(const Value& one, const std::string& at, std::set<std::string>& into) {
    if (one.object() == nullptr) return;

    for (const auto& [key, value] : *one.object()) {
        const std::string here = at.empty() ? key : at + '.' + key;

        into.insert(here);

        flat(value, here, into);
    }
}

// Napis surowy wyjęty z pliku źródłowego — jedyne miejsce, w którym stoi skórka wbudowana
// i dokument wartości domyślnych. Gdy znacznik się nie znajdzie, próba ma o tym powiedzieć,
// a nie po cichu sprawdzać mniej.
std::string raw(std::string_view whole, std::string_view tag, std::string_view label) {
    const std::string opener = std::string{"R\""} + std::string{label} + "(";
    const std::string closer = std::string{")"} + std::string{label} + "\"";

    const std::size_t from = whole.find(tag);

    if (from == std::string_view::npos) return {};

    const std::size_t here = whole.find(opener, from);

    if (here == std::string_view::npos) return {};

    const std::size_t upto = whole.find(closer, here + opener.size());

    if (upto == std::string_view::npos) return {};

    return std::string{whole.substr(here + opener.size(), upto - here - opener.size())};
}

struct Named {
    std::set<std::string> roles;
    std::set<std::string> said;
    std::set<std::string> kept;
    std::set<std::string> skins;
    std::set<std::string> files;
    std::string code;
    std::string lib;
    std::string build;
    std::vector<std::string> amiss;
};

void keyed(const Value& one, const char* part, std::set<std::string>& into) {
    const Value* found = talcite::json::member(one, part);

    if (found != nullptr && found->object() != nullptr)
        for (const auto& [key, value] : *found->object()) into.insert(key);
}

Named taken() {
    Named made;

    const stdfs::path here = root();

    for (const char* base : {"src", "sources", "app", "test"}) made.code += gathered(here / base);

    for (const char* one : {"CMakeLists.txt", "CMakePresets.json"})
        made.build += slurped(here / one) + '\n';

    made.build += slurped(here / "test" / "CMakeLists.txt");

    // Skrypty budujące wydania (scripts/) to też budowa: ich funkcje i zmienne są nazwami jak opcje CMake.
    for (const auto& one : stdfs::recursive_directory_iterator{here / "scripts"})
        if (one.is_regular_file() && one.path().extension() == ".cmake") made.build += slurped(one.path()) + '\n';

    const stdfs::path lib{TWA_TALCITE_DIR};

    if (lib.empty() || !stdfs::exists(lib / "talcite" / "include" / "talcite"))
        made.amiss.emplace_back("nie wiem, gdzie leży talcite — sprawdź TWA_TALCITE_DIR");
    else
        made.lib = gathered(lib / "talcite" / "include" / "talcite") +
                   gathered(lib / "talcite" / "src");

    for (const auto& one : stdfs::directory_iterator{here / "skins"}) {
        if (!one.is_regular_file() || one.path().extension() != ".json") continue;

        made.skins.insert(talcite::fs::to_string(one.path().stem()));

        const Value said = parsed(slurped(one.path()));

        if (said.object() == nullptr) {
            made.amiss.push_back("skórka nie do odczytania: " +
                                 talcite::fs::to_string(one.path().filename()));
            continue;
        }

        keyed(said, "styles", made.roles);
        keyed(said, "glyphs", made.roles);
    }

    made.skins.insert("mono");

    const std::string plain_skin =
        raw(slurped(here / "src" / "mono.hpp"), "mono", "json");

    if (plain_skin.empty()) {
        made.amiss.emplace_back("nie znajduję skórki wbudowanej w mono.hpp");
    } else {
        const Value said = parsed(plain_skin);

        if (said.object() == nullptr) made.amiss.emplace_back("skórka wbudowana nie do odczytania");
        else {
            keyed(said, "styles", made.roles);
            keyed(said, "glyphs", made.roles);
        }
    }

    const Value told = parsed(slurped(here / "lang" / "en-US.json"));

    if (told.object() == nullptr) made.amiss.emplace_back("nie znajduję kluczy w lang/en-US.json");
    else flat(told, {}, made.said);

    const std::string plain = raw(slurped(here / "src" / "settings.cpp"), "plain_text", "");

    if (plain.empty()) {
        made.amiss.emplace_back("nie znajduję wartości wbudowanych w settings.cpp");
    } else {
        const Value plainly = parsed(plain);

        if (plainly.object() == nullptr) made.amiss.emplace_back("wartości wbudowane nie do odczytania");
        else flat(plainly, {}, made.kept);
    }

    for (const auto& one : stdfs::directory_iterator{here})
        if (one.is_regular_file())
            made.files.insert(talcite::fs::to_string(one.path().filename()));

    for (const char* base : {"src", "sources", "app", "test", "skins", "lang", "scripts"})
        for (const auto& one : stdfs::recursive_directory_iterator{here / base})
            if (one.is_regular_file())
                made.files.insert(talcite::fs::to_string(one.path().filename()));

    return made;
}

// Nazwa z kwalifikatorem: albo stoi w źródłach dosłownie (`void Panel::hold(...)`), albo jej
// człon leży w ciele klasy — własnym lub odziedziczonym, bo `Select::options` przychodzi
// z `OptionsNode`.
bool inherited(const Named& all, const std::string& owner, const std::string& stem, int deep) {
    if (deep > 4) return false;

    for (const std::string* whole : {&all.code, &all.lib})
        for (const Told& one : told(*whole, owner)) {
            if (present(one.body, stem)) return true;

            for (const std::string& up : one.above)
                if (inherited(all, up, stem, deep + 1)) return true;
        }

    return false;
}

bool identifier(std::string_view one) {
    if (one.empty() || (!std::isalpha(static_cast<unsigned char>(one[0])) && one[0] != '_'))
        return false;

    return std::all_of(one.begin(), one.end(), wordy);
}

// `Panel` albo `Panel::hold`; `nazwa()` liczy się tak samo, jak `nazwa`.
bool cplusplus(std::string_view one, std::string& owner, std::string& stem) {
    const std::size_t colon = one.find("::");

    if (colon == std::string_view::npos) {
        if (!identifier(one)) return false;

        owner.clear();
        stem = std::string{one};

        return true;
    }

    if (one.find("::", colon + 2) != std::string_view::npos) return false;

    if (!identifier(one.substr(0, colon)) || !identifier(one.substr(colon + 2))) return false;

    owner = std::string{one.substr(0, colon)};
    stem = std::string{one.substr(colon + 2)};

    return true;
}

// `twa.panel.status`, `panel.updir`, `panels.cpp` — człony rozdzielone kropkami, bez znaków,
// które robią z zapisu wzorzec (`twa.panel.name.*`) albo kawałek kodu.
bool dotted(std::string_view one) {
    if (one.empty() || one.find('.') == std::string_view::npos) return false;

    bool fresh = true;

    for (const char letter : one) {
        if (letter == '.') {
            if (fresh) return false;

            fresh = true;

            continue;
        }

        if (!wordy(letter)) return false;

        fresh = false;
    }

    return !fresh;
}

bool filed(std::string_view one) {
    for (const char* tail : {".cpp", ".hpp", ".json", ".md", ".txt", ".ini", ".c", ".h", ".cmake", ".in", ".symbols"})
        if (ends(one, tail)) return true;

    return false;
}

}

TRIAL("Nazwy: każda nazwa z CLAUDE.md istnieje naprawdę") {
    const std::string doc = slurped(root() / "CLAUDE.md");

    ought(!doc.empty());

    const Named all = taken();

    std::vector<std::string> bad = all.amiss;

    std::size_t line = 1;

    for (std::size_t at = 0; at < doc.size(); ++at) {
        if (doc[at] == '\n') {
            ++line;

            continue;
        }

        if (doc[at] != '`') continue;

        const std::size_t upto = doc.find_first_of("`\n", at + 1);

        if (upto == std::string::npos || doc[upto] == '\n') continue;

        std::string one = doc.substr(at + 1, upto - at - 1);

        at = upto;

        if (one.size() > 2 && one.compare(one.size() - 2, 2, "()") == 0) one.resize(one.size() - 2);

        const std::string where = "  wiersz " + std::to_string(line) + ": " + one + " — ";

        std::string owner;
        std::string stem;

        if (dotted(one)) {
            if (filed(one)) {
                if (!all.files.contains(one)) bad.push_back(where + "nie ma takiego pliku");
            } else if (one.rfind("twa.", 0) == 0) {
                if (!all.roles.contains(one))
                    bad.push_back(where + "nie ma takiej roli w żadnej skórce ani we wbudowanej");
            } else if (!all.said.contains(one) && !all.kept.contains(one)) {
                bad.push_back(where + "nie ma takiego klucza ani w lang/en-US.json, "
                                      "ani w wartościach wbudowanych");
            }
        } else if (cplusplus(one, owner, stem)) {
            if (!owner.empty()) {
                if (present(all.code, one) || present(all.lib, one)) continue;

                if (inherited(all, owner, stem, 0)) continue;

                bad.push_back(where + "nie ma jej w źródłach ani w ciele " + owner);
            } else {
                if (stem.size() < 3) continue;

                if (present(all.code, stem) || present(all.lib, stem) ||
                    present(all.build, stem) || all.skins.contains(stem))
                    continue;

                bad.push_back(where + "nie ma jej w źródłach twa ani talcite");
            }
        }
    }

    if (!bad.empty()) {
        std::string said = "nazwy z CLAUDE.md, których nie ma:";

        for (const std::string& one : bad) said += '\n' + one;

        said += "\n\n  Nazwa cudza albo odrzucona nie idzie w odwrotnych apostrofach.";

        ::proving::fell(__FILE__, __LINE__, said);
    }
}

// **`path::string()` nie ma prawa pojawić się w twa.** Pod MSVC oddaje ono bieżącą stronę kodową
// ANSI, a nie UTF-8 — i właśnie stąd brały się nazwy plików rozsypane w panelach: bajty CP-1250
// szły do rysowania, a dekoder biblioteki odrzucał je po jednym, wstawiając znaki zastępcze.
// Od ścieżki do tekstu jest `talcite::fs::to_string`, w drugą stronę `talcite::fs::from_string`.
//
// Strażnik stoi **na źródłach, a nie na zachowaniu**, i to nie jest lenistwo: na POSIX-ie
// `string()` jest już UTF-8, więc żadna próba uruchomieniowa tej różnicy nie zobaczy. Zestaw
// chodzi na POSIX-ie, więc jedyne, co da się tu pilnować, to żeby to wywołanie nie wróciło.
//
// Strażnik jest tekstowy i nie zna typów, a `json::Value::string()` nazywa się tak samo — próba
// nie ma prawa dyktować nazw, więc to strażnik ustępuje, i to w sposób, który typów nie
// potrzebuje: dostęp do wartości oddaje **wskaźnik**, więc stoi pod gwiazdką (`*got->string()`)
// albo obok `nullptr` (`one.string() == nullptr`), albo zasila wskaźnik na napis
// (`const std::string* text = one.string()`), albo sięga przez strzałkę (`one.string()->size()`),
// a `path::string()` oddaje napis i w żadnej z tych postaci nie da się skompilować. Wywołanie
// w takiej postaci nie może być ścieżką.
bool pointed(const std::string& whole, std::size_t at) {
    std::size_t from = at;

    while (from > 0 && (std::isalnum(static_cast<unsigned char>(whole[from - 1])) != 0 ||
                        whole[from - 1] == '_' || whole[from - 1] == '.' || whole[from - 1] == '>' ||
                        whole[from - 1] == '-' || whole[from - 1] == '(' || whole[from - 1] == ')'))
        --from;

    if (from > 0 && whole[from - 1] == '*') return true;

    const std::size_t line = whole.rfind('\n', from) == std::string::npos ? 0 : whole.rfind('\n', from) + 1;
    const std::string before = whole.substr(line, from - line);

    if (before.find("std::string*") != std::string::npos && before.find_last_not_of(' ') != std::string::npos &&
        before[before.find_last_not_of(' ')] == '=')
        return true;

    std::size_t upto = at + 9;

    while (upto < whole.size() && whole[upto] == ' ') ++upto;

    return whole.compare(upto, 10, "== nullptr") == 0 || whole.compare(upto, 10, "!= nullptr") == 0 ||
           whole.compare(at + 9, 2, "->") == 0;
}

TRIAL("Nazwy: twa nie sięga po path::string, bo pod Windows to nie jest UTF-8") {
    const stdfs::path here = root();

    std::vector<std::string> bad;

    for (const char* base : {"src", "sources", "app", "test"})
        for (const auto& one : stdfs::recursive_directory_iterator{here / base}) {
            if (!one.is_regular_file() || !coded(one.path())) continue;

            if (one.path().filename() == "naming.cpp") continue;

            const std::string whole = slurped(one.path());

            std::size_t line = 1;

            for (std::size_t at = 0; at < whole.size(); ++at) {
                if (whole[at] == '\n') {
                    ++line;

                    continue;
                }

                // Kropka albo strzałka: `held->target->string()` przeszło przez strażnika, który
                // znał tylko kropkę — i cel dowiązania po polsku szedłby pod MSVC przez ANSI.
                if (whole.compare(at, 9, ".string()") != 0 && whole.compare(at, 9, ">string()") != 0)
                    continue;

                if (pointed(whole, at)) continue;

                bad.push_back(talcite::fs::to_string(one.path().filename()) + ":" +
                              std::to_string(line));
            }
        }

    if (!bad.empty()) {
        std::string said = "wywołania path::string() — pod MSVC to strona kodowa ANSI, nie UTF-8:";

        for (const std::string& one : bad) said += "\n  " + one;

        said +=
            "\n\n  Od ścieżki do tekstu jest talcite::fs::to_string, w drugą stronę from_string.";

        ::proving::fell(__FILE__, __LINE__, said);
    }
}

// Strażnik rozpoznaje dostęp do wartości JSON tylko po postaciach, w których wskaźnika nie da się
// pomylić z napisem — i tylko po nich: zwykłe wywołanie na ścieżce ma dalej padać.
TRIAL("Nazwy: strażnik path::string zna cztery postacie wskaźnika i żadnej ścieżki") {
    const auto spotted = [](const std::string& code) {
        const std::size_t at = code.find(".string()") != std::string::npos ? code.find(".string()")
                                                                           : code.find(">string()");

        return pointed(code, at);
    };

    ought(spotted("    x = *one.value.string();"));
    ought(spotted("    if (one.value.string() != nullptr) {"));
    ought(spotted("    const std::string* text = one.value.string();"));
    ought(spotted("    n = one.value.string()->size();"));
    ought(spotted("    n = got->string()->size();"));

    ought(!spotted("    const std::string said = where.string();"));
    ought(!spotted("    said += one.path().string() + \"x\";"));
    ought(!spotted("    n = held->target->string().size();"));
}

// **Wątek pętli nie czeka na dysk** — reguła „wartość albo obietnica". Tu pilnujemy jej w źródłach:
// żaden plik `src/` nie woła wprost `std::filesystem` ze skutkiem na dysku ani strumieni plikowych,
// poza tymi, które stoją na liście z powodem. Nowy plik jest więc pilnowany od urodzenia, a wyjątek
// trzeba dopisać jawnie. Na dysk idzie się przez `talcite::fs` — obietnice z puli.
TRIAL("Pętla: źródła nie dotykają dysku wprost poza plikami z listy") {
    struct Allowed {
        const char* file;
        const char* why;
    };

    constexpr Allowed allowed[] = {
        {"scan.cpp", "skan półki biegnie wyłącznie w puli"},
        {"inspection.cpp", "rozpoznanie katalogu przed oknem biblioteki biegnie wyłącznie w puli"},
        {"probes.cpp", "odczyt NFO dla skanu i rozpoznania — tylko w puli"},
        {"paths.cpp", "katalogi programu ustala start, zanim ruszy pętla"},
        {"history.cpp", "historia biblioteki — spis, wpisy, kosz i szukanie `.twa` — biegnie wyłącznie w puli"},
        {"plan.cpp", "plan porządkowania filmów biegnie wyłącznie w puli i niczego nie pisze"},
        {"serials.cpp", "seriale w planie — część planu, wyłącznie w puli i bez zapisu"},
        {"albums.cpp", "albumy w planie — część planu, wyłącznie w puli i bez zapisu"},
        {"aired.cpp", "pamięć odcinków seriali czyta i pisze wyłącznie w puli; zapis idzie przez Rewrite"},
        {"matches.cpp", "pamięć dopasowania i znaczniki plików czyta i pisze wyłącznie w puli; zapis idzie przez Rewrite"},
        {"carry.cpp", "powód odmowy i plan cofnięcia czytają dysk wyłącznie w puli; zapis idzie przez talcite::fs"},
    };

    constexpr std::string_view touching[] = {
        "exists(", "is_directory(", "is_regular_file(", "is_symlink(", "file_size(", "remove(",
        "remove_all(", "equivalent(", "last_write_time(", "directory_iterator", "create_directory",
        "permissions(", "rename(", "copy_file(", "status(", "temp_directory_path(", "canonical(", "space(",
    };

    std::vector<std::string> bad;

    for (const auto& one : stdfs::directory_iterator{root() / "src"}) {
        if (!one.is_regular_file() || !coded(one.path())) continue;

        const std::string name = talcite::fs::to_string(one.path().filename());

        bool excused = false;

        for (const Allowed& each : allowed)
            if (name == each.file) excused = true;

        if (excused) continue;

        const std::string whole = slurped(one.path());

        std::size_t line = 1;

        for (std::size_t at = 0; at < whole.size(); ++at) {
            if (whole[at] == '\n') {
                ++line;

                continue;
            }

            bool hit = whole.compare(at, 13, "std::ifstream") == 0 || whole.compare(at, 13, "std::ofstream") == 0;

            for (const std::string_view prefix : {std::string_view{"std::filesystem::"}, std::string_view{"stdfs::"}})
                if (whole.compare(at, prefix.size(), prefix) == 0)
                    for (const std::string_view call : touching)
                        if (whole.compare(at + prefix.size(), call.size(), call) == 0) hit = true;

            if (hit) bad.push_back(name + ":" + std::to_string(line));
        }
    }

    if (!bad.empty()) {
        std::string said = "dysk wprost poza listą — pętla stoi, dopóki dysk nie odpowie:";

        for (const std::string& one : bad) said += "\n  " + one;

        said += "\n\n  Przez talcite::fs, obietnicą z puli; wyjątek tylko z powodem na liście.";

        ::proving::fell(__FILE__, __LINE__, said);
    }
}

// **Twa nie przekazuje funkcji** — zasada z 4e: kto chce wiedzieć, że coś zaszło, rejestruje się
// na zdarzenie (`on<>`) i może w każdej chwili przestać słuchać (`off`); nikt nie podaje drugiemu
// funkcji do zawołania. Pilnujemy tego słowem: `std::function` nie stoi nigdzie w `src/` i `app/`
// poza komentarzami. Typy talcite oparte na funkcjach (`Box::Wish`, `Feed`, źródło tabeli, ciągi
// dalsze obietnic) to mechanizm biblioteki — twa pisze do nich lambdy i nie nazywa ich typu.
TRIAL("Zdarzenia: źródła twa nie przekazują funkcji") {
    std::vector<std::string> bad;

    for (const char* folder : {"src", "sources", "app"}) {
        for (const auto& one : stdfs::recursive_directory_iterator{root() / folder}) {
            if (!one.is_regular_file() || !coded(one.path())) continue;

            const std::string whole = slurped(one.path());
            const std::string name = talcite::fs::to_string(one.path().lexically_relative(root()));

            std::size_t line = 1;
            std::size_t start = 0;

            while (start <= whole.size()) {
                const std::size_t end = std::min(whole.find('\n', start), whole.size());
                const std::string_view text{whole.data() + start, end - start};

                const std::size_t said = text.find("std::function");
                const std::size_t note = text.find("//");

                if (said != std::string_view::npos && (note == std::string_view::npos || said < note))
                    bad.push_back(name + ":" + std::to_string(line));

                ++line;
                start = end + 1;
            }
        }
    }

    if (!bad.empty()) {
        std::string said = "std::function poza komentarzem — funkcja przekazywana zamiast zdarzenia:";

        for (const std::string& one : bad) said += "\n  " + one;

        said += "\n\n  Zdarzenie (on<>/off) albo okno z value() i CloseEvent, jak Search i Question.";

        ::proving::fell(__FILE__, __LINE__, said);
    }
}
