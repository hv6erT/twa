#include "twa/match.hpp"

#include <algorithm>
#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/encoding.hpp"

// **Ocena kandydatów — u nas, nie u źródła.** Źródła mają różne skale trafności albo żadnej, więc
// porównujemy każdego kandydata z tym, co rozpoznaliśmy lokalnie, jedną miarą:
//
//     wynik = 0,6 · tytuł + 0,3 · rok + 0,1 · rodzaj,   każdy składnik w [0, 1].
//
// Kandydat **rozstrzyga**, gdy ma co najmniej 0,85 i o co najmniej 0,10 wyprzedza drugiego (albo jest
// jedyny). Zgodny tytuł i rok to 1; sam zgodny tytuł bez roku po naszej stronie to 0,85 — rozstrzyga
// tylko wtedy, gdy nikt inny nie stoi blisko, więc przeróbka pod tym samym tytułem zostaje „do
// potwierdzenia". Wagi i progi to punkt wyjścia do strojenia na nagraniach, nie prawda objawiona.
namespace twa::shelf {

namespace {

constexpr double title_weight = 0.6;
constexpr double year_weight = 0.3;
constexpr double kind_weight = 0.1;

constexpr double enough = 0.85;
constexpr double ahead = 0.10;

// Porównania wyników niosą błąd zaokrąglenia: 0,6 + 0,15 + 0,1 w liczbach zmiennoprzecinkowych nie
// musi dać dokładnie 0,85, a próg ma być progiem.
constexpr double slack = 1e-9;

// Kandydat z innym numerem w tytule traci tyle: „Obcy" i „Obcy 3" to różne filmy, choć litery prawie
// te same.
constexpr double numbered = 0.4;

// Album (L12d): w zgodności tytułu waży też wykonawca, gdy znają go obie strony — „The Wall" Pink
// Floyd i „The Wall" kogoś innego to różne albumy pod tym samym tytułem.
constexpr double by_share = 0.25;

// Litery łacińskie z Latin-1 i Latin Extended-A sprowadzone do liter bez znaków. Znak w tablicy to
// litera; `A` znaczy „ae", `T` — „th", `S` — „ss", `J` — „ij", `Q` — „oe", a odstęp — rozdzielnik.
constexpr std::string_view latin1 = "aaaaaaAceeeeiiiidnooooo ouuuuyTSaaaaaaAceeeeiiiidnooooo ouuuuyTy";
constexpr std::string_view extended =
    "aaaaaaccccccccddddeeeeeeeeeegggggggghhhhiiiiiiiiiiJJjjkkkllllllllllnnnnnnnnnooooooQQrrrrrrssssssssttttttuuuuuuuuuuuu"
    "wwyyyzzzzzzs";

void spelled(char mark, std::u32string& into) {
    switch (mark) {
        case 'A': into += U"ae"; return;
        case 'T': into += U"th"; return;
        case 'S': into += U"ss"; return;
        case 'J': into += U"ij"; return;
        case 'Q': into += U"oe"; return;
        default: into += static_cast<char32_t>(mark); return;
    }
}

// Liczby rzymskie od II do IX jako cyfry, żeby „Rocky II" i „Rocky 2" były jednym tytułem.
// Pojedyncze I, V i X zostają słowami — to zbyt często zwykłe słowa („I", „X-Men").
std::u32string arabic(const std::u32string& word) {
    static const std::vector<std::pair<std::u32string, std::u32string>> roman{
        {U"ii", U"2"}, {U"iii", U"3"}, {U"iv", U"4"}, {U"vi", U"6"}, {U"vii", U"7"}, {U"viii", U"8"}, {U"ix", U"9"}};

    for (const auto& [written, digits] : roman)
        if (word == written) return digits;

    return word;
}

// **Tytuł w postaci do porównania**: małe litery, łacińskie bez znaków diakrytycznych, cyrylica
// małymi literami, liczby rzymskie cyframi, a interpunkcja i symbole jako odstęp; odstępy sklejone,
// bez brzegów. Pozostałe pisma zostają, jakie są — porównują się same ze sobą.
std::u32string plain(std::string_view title) {
    std::u32string made;

    const auto gap = [&made] {
        if (!made.empty() && made.back() != U' ') made += U' ';
    };

    std::size_t at = 0;

    while (at < title.size()) {
        const std::size_t began = at;
        const char32_t one = talcite::utf8::decode(title, at);

        if (at == began) break;

        if (one < 0x80) {
            if (one >= U'A' && one <= U'Z') made += one - U'A' + U'a';
            else if ((one >= U'a' && one <= U'z') || (one >= U'0' && one <= U'9')) made += one;
            else gap();
        } else if (one >= 0xC0 && one < 0x100) {
            const char mark = latin1[one - 0xC0];

            if (mark == ' ') gap();
            else spelled(mark, made);
        } else if (one >= 0x100 && one < 0x180) {
            spelled(extended[one - 0x100], made);
        } else if (one >= 0x410 && one <= 0x42F) {
            made += one + 0x20;
        } else if (one == 0x401) {
            made += 0x451;
        } else if (one < 0xC0 || (one >= 0x2000 && one <= 0x206F)) {
            gap();
        } else {
            made += one;
        }
    }

    // Słowa od nowa, z liczbami rzymskimi jako cyframi; odstęp na końcu nie daje słowa.
    std::u32string words;
    std::size_t from = 0;

    while (from < made.size()) {
        std::size_t end = made.find(U' ', from);

        if (end == std::u32string::npos) end = made.size();

        if (!words.empty()) words += U' ';

        words += arabic(made.substr(from, end - from));

        from = end + 1;
    }

    return words;
}

// Odległość edycyjna Levenshteina, w znakach, jednym wierszem tablicy.
std::size_t distance(const std::u32string& one, const std::u32string& two) {
    std::vector<std::size_t> row(two.size() + 1);

    for (std::size_t at = 0; at <= two.size(); ++at) row[at] = at;

    for (std::size_t i = 1; i <= one.size(); ++i) {
        std::size_t corner = row[0];

        row[0] = i;

        for (std::size_t j = 1; j <= two.size(); ++j) {
            const std::size_t above = row[j];
            const std::size_t swapped = corner + (one[i - 1] == two[j - 1] ? 0 : 1);

            row[j] = std::min({above + 1, row[j - 1] + 1, swapped});
            corner = above;
        }
    }

    return row[two.size()];
}

// Numery w tytule, w kolejności: słowa z samych cyfr (liczby rzymskie są nimi już po `plain`).
std::vector<std::u32string> numbers(const std::u32string& title) {
    std::vector<std::u32string> made;
    std::size_t at = 0;

    while (at < title.size()) {
        std::size_t end = title.find(U' ', at);

        if (end == std::u32string::npos) end = title.size();

        const std::u32string word = title.substr(at, end - at);

        at = end + 1;

        if (std::all_of(word.begin(), word.end(), [](char32_t one) { return one >= U'0' && one <= U'9'; }))
            made.push_back(word);
    }

    return made;
}

double likeness(const std::u32string& ours, const std::string& theirs) {
    const std::u32string other = plain(theirs);

    const std::size_t longer = std::max(ours.size(), other.size());

    if (longer == 0) return 0;

    double made = 1.0 - static_cast<double>(distance(ours, other)) / static_cast<double>(longer);

    if (numbers(ours) != numbers(other)) made *= numbered;

    return made;
}

double titled(const Recognition& ours, const Candidate& theirs) {
    const std::u32string mine = plain(ours.identity.title);

    double made = likeness(mine, theirs.card.identity.title);

    if (const std::string* original = theirs.card.description.get<std::string>(Trait::original); original != nullptr)
        made = std::max(made, likeness(mine, *original));

    if (nature(ours.identity.kind).by && !ours.identity.by.empty() && !theirs.card.identity.by.empty())
        made = (1.0 - by_share) * made + by_share * likeness(plain(ours.identity.by), theirs.card.identity.by);

    return made;
}

double dated(const Recognition& ours, const Candidate& theirs) {
    const std::optional<int> mine = ours.identity.years.from;
    const std::optional<int> other = theirs.card.identity.years.from;

    if (!mine || !other) return 0.5;

    const int apart = *mine > *other ? *mine - *other : *other - *mine;

    if (apart == 0) return 1.0;

    if (apart == 1) return 0.6;

    return 0.0;
}

}

std::vector<Ranked> ranked(const Recognition& ours, std::vector<Candidate> theirs) {
    std::vector<Ranked> made;

    made.reserve(theirs.size());

    for (Candidate& one : theirs) {
        const double kind = one.card.identity.kind == ours.identity.kind ? 1.0 : 0.0;
        const double score =
            title_weight * titled(ours, one) + year_weight * dated(ours, one) + kind_weight * kind;

        made.push_back(Ranked{std::move(one), score});
    }

    std::stable_sort(made.begin(), made.end(), [](const Ranked& one, const Ranked& two) { return one.score > two.score; });

    return made;
}

bool decisive(const std::vector<Ranked>& ranked) {
    if (ranked.empty() || ranked.front().score < enough - slack) return false;

    return ranked.size() == 1 || ranked.front().score - ranked[1].score >= ahead - slack;
}

// Tożsamość do nazwy na dysku z kandydata: tytuł oryginalny, a gdy go brak — tytuł; lata — rok
// premiery, a serialu zakończonego cały zakres; wykonawca albumu, bo on stoi w ścieżce nad tytułem.
// Tak samo jak rozpoznanie lokalne, które bierze oryginalny tytuł z NFO przed przetłumaczonym.
Identity adopted(const Candidate& one) {
    Identity made;

    made.kind = one.card.identity.kind;
    made.title = one.card.identity.title;
    made.years = one.card.identity.years;

    if (nature(made.kind).by) made.by = one.card.identity.by;

    if (const std::string* original = one.card.description.get<std::string>(Trait::original);
        original != nullptr && !original->empty())
        made.title = *original;

    return made;
}

// **Ten sam utwór z dwóch źródeł** (L4). Wspólny identyfikator rozstrzyga w obie strony: ta sama
// wartość pod tym samym kluczem to ten sam utwór, inna — na pewno inny. Identyfikatory porównujemy
// tylko przy tym samym rodzaju, bo TMDB numeruje filmy i seriale osobno. Bez wspólnego klucza zostaje
// tytuł po ujednoliceniu (`plain`, zwykły albo oryginalny z każdej strony) i ten sam pierwszy rok —
// po obu stronach znany. Różne lata to różne utwory, więc remake się nie zleje.
bool alike(const Candidate& one, const Candidate& two) {
    if (one.card.identity.kind != two.card.identity.kind) return false;

    using Ids = std::map<std::string, std::string>;

    const Ids* left = one.card.description.get<Ids>(Trait::ids);
    const Ids* right = two.card.description.get<Ids>(Trait::ids);

    if (left != nullptr && right != nullptr) {
        bool shared = false;

        for (const auto& [key, value] : *left) {
            const auto found = right->find(key);

            if (found == right->end() || value.empty() || found->second.empty()) continue;

            if (found->second != value) return false;

            shared = true;
        }

        if (shared) return true;
    }

    const std::optional<int> first = one.card.identity.years.from;

    if (!first || first != two.card.identity.years.from) return false;

    const auto spellings = [](const Candidate& each) {
        std::vector<std::u32string> made{plain(each.card.identity.title)};

        if (const std::string* original = each.card.description.get<std::string>(Trait::original);
            original != nullptr && !original->empty())
            made.push_back(plain(*original));

        return made;
    };

    for (const std::u32string& mine : spellings(one))
        for (const std::u32string& theirs : spellings(two))
            if (!mine.empty() && mine == theirs) return true;

    return false;
}

// **Rekombinacja**: karta późniejszego źródła dopełnia kartę wcześniejszego tym, czego jej brak — cechy
// opisu, identyfikatory klucz po kluczu, a w tożsamości wykonawcę i lata. Niczego, co wcześniejsze już
// powiedziało, nie nadpisuje; tytuł zostaje zawsze jego. Koniec lat bierze tylko przy tym samym początku,
// bo inny początek to inne liczenie, a nie brakujący kawałek.
void completed(Card& into, const Card& from) {
    using Ids = std::map<std::string, std::string>;

    Ids ids;

    if (const Ids* kept = into.description.get<Ids>(Trait::ids); kept != nullptr) ids = *kept;

    if (const Ids* more = from.description.get<Ids>(Trait::ids); more != nullptr)
        for (const auto& [key, value] : *more) ids.try_emplace(key, value);

    into.description += from.description;

    if (!ids.empty()) into.description.set(Trait::ids, std::move(ids));

    Identity& mine = into.identity;
    const Identity& theirs = from.identity;

    if (mine.by.empty()) mine.by = theirs.by;

    if (!mine.years.from) mine.years = theirs.years;
    else if (!mine.years.to && theirs.years.from == mine.years.from) mine.years.to = theirs.years.to;
}

// **Kandydaci z kilku źródeł zlewają się w jednego na utwór** (L4). Bez tego ten sam serial z TMDB
// i z TVmaze stał na liście dwa razy z równą oceną, przewagi nie było i nic nie rozstrzygało. Prowadzi
// źródło wcześniejsze w kolejności z ustawień (`order`), także dla odpowiedzi z pamięci zapisanych
// w innej kolejności; późniejsze dopełniają to, czego prowadzącemu brak (`completed`). Plakat zostaje
// przy prowadzącym, a gdy ten go nie ma — przechodzi od pierwszego, który ma, razem z nazwą swojego
// źródła (`pictured`), bo adres plakatu umie pobrać tylko ono.
// Klucze wchłoniętych (`also`) zostają przy prowadzącym — wybór człowieka zapisany pod którymkolwiek
// z nich dalej trafia. Dwa wpisy jednego źródła nie zlewają się nigdy: źródło samo mówi, że to dwie
// rzeczy (dwa seriale „Fargo" z jednego roku).
std::vector<Candidate> merged(std::vector<Candidate> theirs, std::span<const std::string> order) {
    const auto rank = [order](const Candidate& one) {
        return static_cast<std::size_t>(std::find(order.begin(), order.end(), one.source) - order.begin());
    };

    std::stable_sort(theirs.begin(), theirs.end(),
                     [&rank](const Candidate& one, const Candidate& two) { return rank(one) < rank(two); });

    std::vector<Candidate> made;

    for (Candidate& one : theirs) {
        // Dwa wpisy jednego źródła to dla tego źródła dwie różne rzeczy — zlewamy tylko między źródłami.
        const auto twin = std::find_if(made.begin(), made.end(), [&one](const Candidate& each) {
            const auto same_source = [&one](const std::string& key) { return key.starts_with(one.source + ":"); };

            return each.source != one.source && std::none_of(each.also.begin(), each.also.end(), same_source) &&
                   alike(each, one);
        });

        if (twin == made.end()) {
            made.push_back(std::move(one));

            continue;
        }

        completed(twin->card, one.card);

        if (twin->poster.empty() && !one.poster.empty()) {
            twin->poster = one.poster;
            twin->pictured = one.source;
        }

        twin->also.push_back(one.source + ":" + one.id);
    }

    return made;
}

}
