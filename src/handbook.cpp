#include "twa/handbook.hpp"

#include "talcite/json.hpp"

#include <algorithm>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"
#include "twa/order.hpp"
#include "twa/paths.hpp"

namespace twa {

namespace {

namespace stdfs = std::filesystem;

using talcite::fs::Entry;
using talcite::fs::Kind;

constexpr const char* named = "handbook.json";

// **Warunek to jedna scena: bieżący panel albo drugi.** Przedrostek `other.` przełącza całą
// trójkę — wpis, zaznaczone, katalog — więc reszta języka nie wie, o który panel pyta.
struct Side {
    const Entry* entry;
    const std::vector<const Entry*>& marked;
    const stdfs::path& where;
};

Side sided(const Scene& scene, bool other) {
    if (other) return {scene.other, scene.other_marked, scene.other_where};

    return {scene.entry, scene.marked, scene.where};
}

std::string called(const Entry& one) { return talcite::fs::to_string(one.where.filename()); }

bool runnable(const Entry& one) {
    using stdfs::perms;

    return (one.rights & (perms::owner_exec | perms::group_exec | perms::others_exec)) != perms::none;
}

// Słowa warunku rozdzielone odstępami. `!` przyklejone do słowa to to samo, co osobne — ludzie
// piszą i tak, i tak.
std::vector<std::string> words_of(std::string_view said) {
    std::vector<std::string> made;

    std::size_t at = 0;

    while (at < said.size()) {
        while (at < said.size() && (said[at] == ' ' || said[at] == '\t')) ++at;

        if (at >= said.size()) break;

        std::size_t to = at;

        while (to < said.size() && said[to] != ' ' && said[to] != '\t') ++to;

        std::string_view word = said.substr(at, to - at);

        while (!word.empty() && word.front() == '!') {
            made.emplace_back("!");

            word.remove_prefix(1);
        }

        if (!word.empty()) made.emplace_back(word);

        at = to;
    }

    return made;
}

// Jeden atom: `marked`, `file WZÓR`, `folder WZÓR`, `kind RODZAJ` — z przedrostkiem `other.`
// albo bez. Zjada tyle słów, ile bierze, i mówi, ile zjadł.
bool atomed(const std::vector<std::string>& words, std::size_t& at, const Scene& scene) {
    std::string_view word = words[at];

    const bool other = word.starts_with("other.");

    if (other) word.remove_prefix(6);

    const Side side = sided(scene, other);

    const auto argued = [&words, &at](std::string_view what) -> const std::string& {
        if (at + 1 >= words.size())
            throw std::runtime_error{"The condition '" + std::string{what} + "' needs a pattern."};

        return words[++at];
    };

    if (word == "marked") {
        ++at;

        return !side.marked.empty();
    }

    if (word == "file") {
        const std::string& pattern = argued(word);

        ++at;

        return side.entry != nullptr && ui::matched(called(*side.entry), pattern);
    }

    if (word == "folder") {
        const std::string& pattern = argued(word);

        ++at;

        // Wzorzec katalogu pisze się ukośnikami (`*/sub`), jak w MC, i taki działa wszędzie; na
        // Windows pasuje też zapis z ukośnikiem wstecznym, bo tak ścieżkę widzi człowiek.
        const std::string native = talcite::fs::to_string(side.where);

        std::string forward = native;

        std::replace(forward.begin(), forward.end(), '\\', '/');

        return ui::matched(forward, pattern) || ui::matched(native, pattern);
    }

    if (word == "kind") {
        const std::string& which = argued(word);

        ++at;

        // Nazwę rodzaju sprawdzamy **przed** pytaniem o wpis: literówka ma rzucić także
        // w pustym katalogu, a nie dopiero wtedy, gdy będzie na czym ją sprawdzić.
        if (which != "file" && which != "folder" && which != "link" && which != "exec")
            throw std::runtime_error{"Unknown kind in a condition: '" + which + "'."};

        if (side.entry == nullptr) return false;

        if (which == "file") return side.entry->kind == Kind::file;
        if (which == "folder") return side.entry->kind == Kind::folder;
        if (which == "link") return side.entry->kind == Kind::link;

        return side.entry->kind == Kind::file && runnable(*side.entry);
    }

    throw std::runtime_error{"Unknown word in a condition: '" + std::string{words[at]} + "'."};
}

// Człon: dowolnie wiele `!` przed atomem.
bool termed(const std::vector<std::string>& words, std::size_t& at, const Scene& scene) {
    bool negated = false;

    while (at < words.size() && words[at] == "!") {
        negated = !negated;

        ++at;
    }

    if (at >= words.size()) throw std::runtime_error{"The condition ends after '!'."};

    return atomed(words, at, scene) != negated;
}

std::string listed(const std::vector<const Entry*>& these) {
    std::string made;

    for (const Entry* one : these) {
        if (!made.empty()) made += ' ';

        made += twa::quoted(called(*one));
    }

    return made;
}

// Jedno makro po nazwie. Pustka w scenie daje pusty napis, nie błąd: skrypt ma się wykonać
// z tym, co jest, a warunek `when` jest od tego, żeby nie pokazać polecenia bez sensu.
std::string macroed(std::string_view name, const Scene& scene) {
    const bool other = name.starts_with("other.");

    if (other) name.remove_prefix(6);

    const Side side = sided(scene, other);

    // Część ścieżki bieżącego wpisu, a bez wpisu — pusty napis.
    const auto piece = [&side](std::filesystem::path (std::filesystem::path::*part)() const) {
        return side.entry != nullptr ? twa::quoted(talcite::fs::to_string((side.entry->where.*part)()))
                                     : twa::quoted("");
    };

    if (name == "file") return piece(&std::filesystem::path::filename);
    if (name == "name") return piece(&std::filesystem::path::stem);
    if (name == "ext") return piece(&std::filesystem::path::extension);

    if (name == "folder") return twa::quoted(talcite::fs::to_string(side.where));

    if (name == "marked") return listed(side.marked);

    if (name == "chosen") {
        if (!side.marked.empty()) return listed(side.marked);

        return side.entry != nullptr ? twa::quoted(called(*side.entry)) : twa::quoted("");
    }

    throw std::runtime_error{"Unknown macro: '{" + std::string{name} + "}'."};
}

}

// **Jedno słowo dla powłoki.** Nazwa z odstępem, apostrofem czy gwiazdką ma wejść do skryptu jako
// jeden argument — nie rozsypać się na kilka ani nie zadziałać jak wzorzec. Na POSIX-ie apostrofy,
// w których `sh` nie tłumaczy niczego; apostrof w środku zamyka, wstawia się z ukośnikiem i otwiera
// na nowo (`it's` → `'it'\''s'`). W `cmd` cudzysłowy, a cudzysłów i procent w środku podwojone.
//
// Wołania stoją z `twa::` — dawniej z konieczności, bo nlohmann ciągnął `<iomanip>` i `std::quoted`
// przez ADL na `std::string` wygrywało z naszym `string_view`, a skrypt dostawał cytowanie
// strumieniowe C++, nie powłoki. nlohmanna już tu nie ma, kwalifikator zostaje: każdy inny
// nagłówek może `<iomanip>` przynieść z powrotem, a ta pomyłka nie miałaby prawa wrócić po cichu.
std::string quoted(std::string_view said) {
#ifdef _WIN32
    std::string made = "\"";

    // Skrypt to plik `.cmd`, a tam `%NAZWA%` rozwija się także w cudzysłowie — nazwa pliku z `%`
    // weszłaby zmieniona. `%%` to w pliku wsadowym sam znak procentu.
    for (const char one : said) {
        if (one == '"' || one == '%') made += one;

        made += one;
    }

    made += '"';

    return made;
#else
    std::string made = "'";

    for (const char one : said) {
        if (one == '\'') made += "'\\''";
        else made += one;
    }

    made += '\'';

    return made;
#endif
}

// **Spójniki idą od lewej, bez pierwszeństwa** — `a | b & c` to `(a | b) & c`. Nawiasów nie ma,
// bo warunek ma być jednym wierszem w JSON-ie; kto potrzebuje więcej, dzieli polecenie na dwa.
bool fits(std::string_view when, const Scene& scene) {
    const std::vector<std::string> words = words_of(when);

    if (words.empty()) return true;

    std::size_t at = 0;

    bool made = termed(words, at, scene);

    while (at < words.size()) {
        const std::string& glue = words[at];

        if (glue != "&" && glue != "|")
            throw std::runtime_error{"Expected '&' or '|' in a condition, got '" + glue + "'."};

        ++at;

        if (at >= words.size()) throw std::runtime_error{"The condition ends after '" + glue + "'."};

        const bool next = termed(words, at, scene);

        made = glue == "&" ? (made && next) : (made || next);
    }

    return made;
}

// Pytania `{ask:…}` wiersza, w kolejności i każde raz — tyle trzeba wiedzieć, zanim ktokolwiek
// zapyta człowieka. Tylko kształt: niezamknięte makro rzuca, jak w `expanded`, ale nazw makr nie
// sprawdzamy, bo to robi `expanded` przy podstawieniu.
std::vector<std::string> questions(std::string_view line) {
    std::vector<std::string> made;

    std::size_t at = 0;

    while (at < line.size()) {
        if (line[at] != '{') {
            ++at;

            continue;
        }

        if (at + 1 < line.size() && line[at + 1] == '{') {
            at += 2;

            continue;
        }

        const std::size_t close = line.find('}', at + 1);

        if (close == std::string_view::npos)
            throw std::runtime_error{"A macro is not closed: '" + std::string{line.substr(at)} + "'."};

        const std::string_view inside = line.substr(at + 1, close - at - 1);

        if (inside.starts_with("ask:")) {
            const std::string prompt{inside.substr(4)};

            if (std::find(made.begin(), made.end(), prompt) == made.end()) made.push_back(prompt);
        }

        at = close + 1;
    }

    return made;
}

// Makra w nawiasach klamrowych, jak miejsca w `Lang`; `{{` i `}}` to nawiasy same w sobie.
// `{ask:Pytanie}` bierze odpowiedź z `answers` — pytania zadaje wołający, zanim podstawi (`questions`),
// bo okno nie zatrzymuje programu. Makro bez odpowiedzi rzuca. Dawniej `expanded` brało funkcję,
// która pytała, a pustka z niej odwoływała cały wiersz; dziś odwołanie jest sprawą okna pytania.
std::string expanded(std::string_view line, const Scene& scene, const Answers& answers) {
    std::string made;

    std::size_t at = 0;

    while (at < line.size()) {
        const char one = line[at];

        if (one == '{') {
            if (at + 1 < line.size() && line[at + 1] == '{') {
                made += '{';
                at += 2;

                continue;
            }

            const std::size_t close = line.find('}', at + 1);

            if (close == std::string_view::npos)
                throw std::runtime_error{"A macro is not closed: '" + std::string{line.substr(at)} + "'."};

            const std::string_view inside = line.substr(at + 1, close - at - 1);

            if (inside.starts_with("ask:")) {
                const auto told = answers.find(std::string{inside.substr(4)});

                if (told == answers.end())
                    throw std::runtime_error{"The macro '{" + std::string{inside} + "}' has no answer."};

                made += twa::quoted(told->second);
            } else {
                made += macroed(inside, scene);
            }

            at = close + 1;

            continue;
        }

        if (one == '}' && at + 1 < line.size() && line[at + 1] == '}') {
            made += '}';
            at += 2;

            continue;
        }

        made += one;
        ++at;
    }

    return made;
}

// Kształt pliku sprawdzamy przy czytaniu, a nie przy użyciu: człowiek edytuje ten plik ręcznie
// i ma usłyszeć o literówce od razu, a nie przy trzecim poleceniu od góry. Wartość, nie napis:
// parsuje wołający przez szew programu, a krzywy tekst zatrzymuje się tam jako `Refused` ze
// zdaniem przejściówki — tu przychodzi już drzewo i tu sprawdza się tylko jego kształt.
Handbook::Handbook(const talcite::json::Value& given) {
    if (given.object() == nullptr) throw std::runtime_error{"The handbook is not a JSON object."};

    const talcite::json::Value* found = talcite::json::member(given, "commands");

    if (found == nullptr || found->array() == nullptr)
        throw std::runtime_error{"The handbook has no 'commands' list."};

    std::size_t which = 0;

    for (const talcite::json::Value& one : *found->array()) {
        ++which;

        const std::string label = "The command #" + std::to_string(which);

        if (one.object() == nullptr) throw std::runtime_error{label + " is not a JSON object."};

        const auto string_at = [&one, &label](const char* key, bool needed) {
            const talcite::json::Value* got = talcite::json::member(one, key);

            if (got == nullptr) {
                if (needed) throw std::runtime_error{label + " has no '" + key + "'."};

                return std::string{};
            }

            if (got->string() == nullptr) throw std::runtime_error{label + ": '" + key + "' is not a string."};

            return *got->string();
        };

        Command made;

        made.text = string_at("text", true);
        made.key = string_at("key", false);
        made.when = string_at("when", false);
        made.chosen = string_at("chosen", false);

        const talcite::json::Value* run = talcite::json::member(one, "run");

        if (run == nullptr || run->array() == nullptr || run->array()->empty())
            throw std::runtime_error{label + " has no 'run' list."};

        for (const talcite::json::Value& line : *run->array()) {
            if (line.string() == nullptr)
                throw std::runtime_error{label + ": a line of 'run' is not a string."};

            made.run.push_back(*line.string());
        }

        if (const talcite::json::Value* view = talcite::json::member(one, "view"); view != nullptr) {
            if (view->boolean() == nullptr) throw std::runtime_error{label + ": 'view' is not a boolean."};

            made.view = *view->boolean();
        }

        commands_.push_back(std::move(made));
    }
}

// Miejsce podręcznika użytkownika — tam go kładzie człowiek i tam go nazywa komunikat. Czytanie
// zagląda jeszcze obok programu (`paths::fetched`), ale to robi pula, nie to pytanie.
stdfs::path Handbook::where() { return paths::user() / named; }

std::vector<const Handbook::Command*> Handbook::shown(const Scene& scene) const {
    std::vector<const Command*> made;

    for (const Command& one : commands_)
        if (fits(one.when, scene)) made.push_back(&one);

    return made;
}

// Domyślne: pierwsze pokazane, którego `chosen` przechodzi; gdy żadne — pierwsze pokazane.
const Handbook::Command* Handbook::preferred(const Scene& scene) const {
    const std::vector<const Command*> these = shown(scene);

    for (const Command* one : these)
        if (!one->chosen.empty() && fits(one->chosen, scene)) return one;

    return these.empty() ? nullptr : these.front();
}

}
