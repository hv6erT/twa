#include "twa/nfo.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <ctime>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "text.hpp"
#include "twa/codecs.hpp"


namespace twa::shelf {

using talcite::xml::Document;
using talcite::xml::Node;

// Dokument to drzewo talcite (`xml::Document`), a bajty na dysku zamienia w nie szew podany
// w konstruktorze — pugixml ani żadna inna biblioteka nie występuje tu z nazwy. twa nie zna
// parsera: zna drzewo i uchwyt, którym je dostaje. Kto składa program, wybiera dostawcę.
struct Nfo::Held {
    codecs::Xml codec;
    Document document;
    bool refused = false;
    std::optional<int> aimed;
};

namespace {

// Znacznik cechy zależy od rodzaju w jednym miejscu: Kodi nazywa fabułę albumu `review`,
// a premierę albumu `releasedate`. Dwa wiersze wyjątków to tabela tutaj, nie kolumna w modelu.
std::string_view tagged(const Rule& rule, Kind kind) {
    if (kind == Kind::album && rule.trait == Trait::plot) return "review";
    if (kind == Kind::album && rule.trait == Trait::premiered) return "releasedate";

    return rule.tag;
}

// Stare pliki Jellyfina niosą identyfikatory jako osobne elementy, bez `uniqueid`.
constexpr std::array<std::pair<std::string_view, std::string_view>, 3> aged{{
    {"tmdbid", "tmdb"}, {"imdbid", "imdb"}, {"tvdbid", "tvdb"}}};

// Kodi chce jednego identyfikatora głównego; bierzemy pierwszy obecny w tej kolejności,
// a gdy żaden — pierwszy w mapie.
constexpr std::array<std::string_view, 6> preferred{"tmdb",           "imdb",
                                                    "tvdb",           "musicbrainzalbum",
                                                    "musicbrainzreleasegroup", "tvmaze"};

constexpr std::string_view signature = "Twilight Archivist";

std::optional<Kind> kinded(std::string_view root) {
    for (const Kind kind : {Kind::movie, Kind::series, Kind::season, Kind::episode, Kind::album,
                            Kind::track, Kind::book, Kind::cycle}) {
        const Nature& one = nature(kind);

        if (!one.root.empty() && one.root == root) return kind;
    }

    return std::nullopt;
}

// Tekst dziecka o nazwie, pusty gdy dziecka nie ma — `pugi` robił to jednym wołaniem na
// węźle pustym, drzewo talcite mówi to wskaźnikiem.
std::string texted(const Node& node, std::string_view name) {
    const Node* found = talcite::xml::child(node, name);

    return found == nullptr ? std::string{} : talcite::xml::text(*found);
}

Node element(std::string name, std::string text = {}) {
    Node made;

    made.name = std::move(name);

    if (!text.empty()) talcite::xml::text(made, std::move(text));

    return made;
}

// --- Czytanie ---------------------------------------------------------------------------------

// Jedna cecha z dokumentu, po formie z typu. Wartość, której nie da się przeczytać — zła liczba,
// zła data, aktor bez nazwiska — jest pomijana, nie zgłaszana: plik pisał ktoś inny, a odczyt
// ma oddać to, co się da, nie odmówić całości przez jeden wiersz.
std::optional<Value> gathered(Node& root, const Rule& rule, Kind kind) {
    const std::string_view tag = tagged(rule, kind);
    const std::vector<Node*> all = talcite::xml::children(root, tag);

    if (all.empty() && rule.trait == Trait::ids) {
        std::map<std::string, std::string> made;

        for (const auto& [old, type] : aged)
            if (const std::string said = texted(root, old); !said.empty())
                made.try_emplace(std::string{type}, said);

        if (made.empty()) return std::nullopt;

        return Value{std::move(made)};
    }

    if (all.empty()) return std::nullopt;

    const Node& first = *all.front();

    if (rule.holds<std::string>()) {
        const std::string said = rule.trait == Trait::collection && talcite::xml::child(first, "name") != nullptr
                                     ? texted(first, "name")
                                     : talcite::xml::text(first);

        if (said.empty()) return std::nullopt;

        return Value{said};
    }

    if (rule.holds<bool>()) {
        const std::string said = talcite::xml::text(first);

        return Value{said == "true" || said == "1" || said == "yes"};
    }

    if (rule.holds<std::chrono::minutes>()) {
        const std::optional<int> got = counted(talcite::xml::text(first));

        if (!got || *got < 0) return std::nullopt;

        return Value{std::chrono::minutes{*got}};
    }

    if (rule.holds<std::chrono::year_month_day>()) {
        const std::optional<std::chrono::year_month_day> got = undated(talcite::xml::text(first));

        if (!got) return std::nullopt;

        return Value{*got};
    }

    if (rule.holds<std::vector<std::string>>()) {
        std::vector<std::string> made;

        for (const Node* one : all)
            if (const std::string said = talcite::xml::text(*one); !said.empty()) made.push_back(said);

        if (made.empty()) return std::nullopt;

        return Value{std::move(made)};
    }

    if (rule.holds<std::vector<Actor>>()) {
        std::vector<Actor> made;

        for (const Node* one : all) {
            Actor actor{texted(*one, "name"), texted(*one, "role"), texted(*one, "thumb")};

            if (!actor.name.empty()) made.push_back(std::move(actor));
        }

        if (made.empty()) return std::nullopt;

        return Value{std::move(made)};
    }

    std::map<std::string, std::string> made;

    for (const Node* one : all) {
        const std::string said = talcite::xml::text(*one);
        const std::string* type = talcite::xml::attribute(*one, "type");

        if (!said.empty()) made.try_emplace(type == nullptr || type->empty() ? "default" : *type, said);
    }

    if (made.empty()) return std::nullopt;

    return Value{std::move(made)};
}

// --- Pisanie ----------------------------------------------------------------------------------

// Wszystkie elementy o tym znaczniku schodzą, a nowe stają **tam, gdzie stał pierwszy z nich** —
// cudze elementy wokół nie drgają. Gdy nie było żadnego, nowe idą na koniec. Na wektorze dzieci
// to jest indeks wstawiania, który rośnie z każdym dodaniem; `add` bierze gotowy węzeł, bo
// odwołanie do elementu wektora nie przeżyje następnego wstawienia.
class Slot {
public:
    Slot(Node& root, std::string_view tag) : root_(root) {
        std::vector<Node>& all = root.children;

        const auto first = std::find_if(all.begin(), all.end(), [tag](const Node& one) {
            return one.kind == talcite::xml::Kind::element && one.name == tag;
        });

        at_ = static_cast<std::size_t>(first - all.begin());

        std::erase_if(all, [tag](const Node& one) {
            return one.kind == talcite::xml::Kind::element && one.name == tag;
        });

    }

    void add(Node made) {
        root_.children.insert(root_.children.begin() + static_cast<std::ptrdiff_t>(at_), std::move(made));

        ++at_;
    }

private:
    Node& root_;
    std::size_t at_ = 0;
};

void spread(Node& root, const Rule& rule, Kind kind, const Value& value) {
    const std::string tag{tagged(rule, kind)};

    Slot slot{root, tag};

    if (const auto* text = std::get_if<std::string>(&value)) {
        if (rule.trait == Trait::collection) {
            Node made = element(tag);

            made.children.push_back(element("name", *text));

            slot.add(std::move(made));
        } else {
            slot.add(element(tag, *text));
        }

        return;
    }

    if (const auto* flag = std::get_if<bool>(&value)) {
        slot.add(element(tag, *flag ? "true" : "false"));

        return;
    }

    if (const auto* minutes = std::get_if<std::chrono::minutes>(&value)) {
        slot.add(element(tag, std::to_string(minutes->count())));

        return;
    }

    if (const auto* day = std::get_if<std::chrono::year_month_day>(&value)) {
        slot.add(element(tag, dated(*day)));

        return;
    }

    if (const auto* list = std::get_if<std::vector<std::string>>(&value)) {
        for (const std::string& one : *list) slot.add(element(tag, one));

        return;
    }

    if (const auto* cast = std::get_if<std::vector<Actor>>(&value)) {
        int order = 0;

        for (const Actor& one : *cast) {
            Node actor = element(tag);

            actor.children.push_back(element("name", one.name));

            if (!one.role.empty()) actor.children.push_back(element("role", one.role));

            actor.children.push_back(element("order", std::to_string(order++)));

            if (!one.thumb.empty()) actor.children.push_back(element("thumb", one.thumb));

            slot.add(std::move(actor));
        }

        return;
    }

    const auto& ids = std::get<std::map<std::string, std::string>>(value);

    std::string chief = ids.empty() ? std::string{} : ids.begin()->first;

    for (const std::string_view wanted : preferred)
        if (ids.contains(std::string{wanted})) {
            chief = std::string{wanted};

            break;
        }

    for (const auto& [type, id] : ids) {
        Node one = element(tag, id);

        talcite::xml::attribute(one, "type", type);

        if (type == chief) talcite::xml::attribute(one, "default", "true");

        slot.add(std::move(one));
    }
}

// Tożsamość dla Kodi: tytuł, rok, dla odcinka numery i serial, dla sezonu numer (Jellyfin
// i Emby — Kodi i Plex NFO sezonu nie mają, więc dla nich sezon w ogóle tu nie dochodzi),
// dla albumu wykonawca. Nasza tożsamość idzie z dysku; to jest to, co Kodi chce **przeczytać**.
void identified(Node& root, const Identity& one) {
    const auto put = [&root](std::string_view tag, const std::string& value) {
        Slot slot{root, tag};

        slot.add(element(std::string{tag}, value));
    };

    if (!one.title.empty()) put("title", one.title);

    if (one.kind == Kind::movie || one.kind == Kind::series || one.kind == Kind::album)
        if (one.years.from) put("year", std::to_string(*one.years.from));

    if (one.kind == Kind::season) put("seasonnumber", std::to_string(one.number.value_or(0)));

    if (one.kind == Kind::episode && one.parent != nullptr) {
        put("season", std::to_string(one.parent->number.value_or(0)));
        put("episode", std::to_string(one.number.value_or(0)));

        if (one.parent->parent != nullptr) put("showtitle", one.parent->parent->title);
    }

    if (one.kind == Kind::album && !one.by.empty()) {
        Slot slot{root, "albumArtistCredits"};

        Node credits = element("albumArtistCredits");

        credits.children.push_back(element("artist", one.by));

        slot.add(std::move(credits));
    }
}

// NFO sezonu mają te układy, które trzymają rzeczy sezonu w jego katalogu (Jellyfin, Emby,
// neutralny); Kodi i Plex opisują sezony w NFO serialu. Z tej samej tabeli czyta skan półki, więc
// miejsce na plik i zgoda na zapis nie mogą się rozjechać.
bool seasoned(Layout target) { return convention(target).seasons == Seasoned::inside; }

std::string stamped() {
    const std::time_t now = std::time(nullptr);

    std::tm told{};

#ifdef _WIN32
    gmtime_s(&told, &now);
#else
    gmtime_r(&now, &told);
#endif

    char made[20] = {};

    (void)std::strftime(made, sizeof made, "%Y-%m-%d %H:%M:%S", &told);

    return made;
}

// Podpis producenta, jak u tinyMediaManagera: `created on … - Twilight Archivist for jellyfin`.
// Nasz poprzedni schodzi, cudzy zostaje — plik „utworzony przez Jellyfin" scalony przez nas
// nadal mówi, skąd przyszedł. Cel w podpisie jest po to, żeby `layout()` odczytał go z powrotem.
// Podpis staje tuż przed korzeniem, po deklaracji i cudzych komentarzach.
void signed_by(Document& document, Layout target) {
    std::vector<Node>& all = document.nodes;

    std::erase_if(all, [](const Node& one) {
        return one.kind == talcite::xml::Kind::comment && one.value.find(signature) != std::string::npos;
    });

    const auto root = std::find_if(all.begin(), all.end(), [](const Node& one) {
        return one.kind == talcite::xml::Kind::element;
    });

    Node made;

    made.kind = talcite::xml::Kind::comment;
    made.value = "created on " + stamped() + " - " + std::string{signature} + " for " +
                 std::string{convention(target).name};

    all.insert(root, std::move(made));
}

Node* rooted(Document& document) { return talcite::xml::root(document); }

// **Korzeń, o którym mowa.** Bez celu — pierwszy, jak w każdym NFO. Z celem (`aim`) — odcinek o tym
// numerze, bo plik z kilkoma odcinkami (Kodi) to kilka korzeni `<episodedetails>` jeden po drugim.
// Jedyny korzeń bez numeru odcinka też jest tym odcinkiem: NFO pisane ręcznie numeru nie musi mieć.
// Brak dopasowania to pustka — `describe` dopisze wtedy korzeń na końcu.
Node* focused(Document& document, const std::optional<int>& aimed) {
    if (!aimed) return rooted(document);

    std::vector<Node*> elements;

    for (Node& one : document.nodes)
        if (one.kind == talcite::xml::Kind::element) elements.push_back(&one);

    for (Node* one : elements)
        if (texted(*one, "episode") == std::to_string(*aimed)) return one;

    if (elements.size() == 1 && texted(*elements.front(), "episode").empty()) return elements.front();

    return nullptr;
}

}

// **NFO jest wartością, nie plikiem.** Dokument z semantyką karty: bajty wchodzą i wychodzą przez
// szew, a kto je czyta z dysku i kiedy — skan na puli, okno karty obietnicą — mówi wołający.
// Dawniej `Nfo` znało ścieżkę i samo pisało `ofstream`em; w oknie karty pisałoby na wątku
// głównym, a zasada jest jedna: wszystko, co czeka, mówi to typem, a to, co nie czeka, jest
// wartością.
Nfo::Nfo(codecs::Xml codec) : kept_(std::make_unique<Held>()) {
    kept_->codec = std::move(codec);
}

Nfo::~Nfo() = default;

// Cały plik — także komentarze, deklarację i to, czego nie rozumiemy — bo wszystko to ma wrócić
// na dysk po scaleniu w tym miejscu, w którym stało. Bajty idą przez szew; odmowa dostawcy
// (`Refused`) i brak dostawcy (`Unbound`) wychodzą stąd, jak są — to wyjątki talcite, wołający
// umie je złapać.
//
// **Dokument, którego nie dało się przeczytać, nie da się też nadpisać.** Nie-XML albo obcy korzeń
// zostawiają dokument pusty i odmowę na `describe`: bez niej karta wpisana po nieudanym odczycie
// stworzyłaby nowy dokument i zapis zmiótłby cudzy plik. Odmowę zdejmuje dopiero udany odczyt.
void Nfo::bytes(const talcite::Bytes& given) {
    kept_->refused = true;
    kept_->document = Document{};

    Document made = kept_->codec.decoded(given);

    const Node* root = talcite::xml::root(made);

    if (root == nullptr || !kinded(root->name)) {
        const std::string name = root != nullptr ? root->name : "";

        throw std::runtime_error{"The NFO document has a root twa does not know: <" + name + ">."};
    }

    kept_->document = std::move(made);
    kept_->refused = false;
}

talcite::Bytes Nfo::bytes() const {
    if (rooted(kept_->document) == nullptr)
        throw std::runtime_error{"The NFO document is empty; there is nothing to write."};

    return kept_->codec.encoded(kept_->document);
}

std::optional<Kind> Nfo::kind() const {
    const Node* root = rooted(kept_->document);

    return root != nullptr ? kinded(root->name) : std::nullopt;
}

void Nfo::aim(int episode) { kept_->aimed = episode; }

std::string Nfo::title() const {
    const Node* root = focused(kept_->document, kept_->aimed);

    return root != nullptr ? texted(*root, "title") : std::string{};
}

// Opis czytany na nowo za każdym razem — dokument jest źródłem prawdy, nie jego kopia.
Description Nfo::description() const {
    Description made;

    Node* root = focused(kept_->document, kept_->aimed);
    const std::optional<Kind> kind = root != nullptr ? kinded(root->name) : std::nullopt;

    if (!kind) return made;

    for (const Rule& rule : rules())
        if (std::optional<Value> got = gathered(*root, rule, *kind)) made.set(rule.trait, std::move(*got));

    return made;
}

// Scalanie: pusty dokument dostaje deklarację i korzeń; korzeń innego rodzaju niż karta — błąd,
// bo to nie jest sytuacja do rozstrzygania po cichu. Potem tożsamość dla Kodi i każda cecha
// **obecna** w opisie, w masce rodzaju. Cechy nieobecnej nie rusza — od tego jest `forget`.
void Nfo::describe(const Card& card, Layout target) {
    const Kind kind = card.identity.kind;
    const Nature& own = nature(kind);

    if (own.root.empty() || (kind == Kind::season && !seasoned(target)))
        throw std::invalid_argument{"twa::shelf::Nfo::describe: this kind has no NFO for the target"};

    if (kept_->refused)
        throw std::runtime_error{"The NFO document could not be read, so it will not be overwritten."};

    Node* root = focused(kept_->document, kept_->aimed);

    if (root == nullptr && rooted(kept_->document) == nullptr) {
        Node declaration;

        declaration.kind = talcite::xml::Kind::declaration;
        declaration.name = "xml";
        declaration.attributes = {{"version", "1.0"}, {"encoding", "UTF-8"}, {"standalone", "yes"}};

        kept_->document.nodes.push_back(std::move(declaration));
        kept_->document.nodes.push_back(element(std::string{own.root}));

        root = rooted(kept_->document);
    } else if (root == nullptr) {
        // Odcinek, którego plik jeszcze nie opisuje: następny korzeń na końcu, z numerem od razu —
        // po nim `focused` go znajduje, także po wstawieniu podpisu. Plik innego rodzaju tu nie trafia:
        // jego jedyny korzeń bez numeru odcinka jest korzeniem, o który pytamy, i odmawia niżej.
        kept_->document.nodes.push_back(element(std::string{own.root}));

        root = &kept_->document.nodes.back();
    } else if (root->name != own.root) {
        throw std::runtime_error{"The NFO document holds <" + root->name + ">, not <" + std::string{own.root} +
                                 ">."};
    }

    identified(*root, card.identity);

    signed_by(kept_->document, target);

    root = focused(kept_->document, kept_->aimed);

    identified(*root, card.identity);

    for (const auto& [trait, value] : card.description.all()) {
        const Rule& rule = shelf::rule(trait);

        if (has(rule.kinds, kind)) spread(*root, rule, kind, value);
    }
}

// System z komentarzy: nasz podpis mówi wprost, dla kogo plik jest; Jellyfin i Emby podpisują
// się nazwą; Kodi nie podpisuje się wcale, więc jest nierozpoznawalny — nullopt.
std::optional<Layout> Nfo::layout() const {
    std::vector<std::string> comments;

    for (const Node& one : kept_->document.nodes)
        if (one.kind == talcite::xml::Kind::comment) comments.push_back(lowered(one.value));

    for (const std::string& said : comments) {
        if (said.find(lowered(std::string{signature})) == std::string::npos) continue;

        for (const Convention& how : conventions())
            if (said.find(" for " + std::string{how.name}) != std::string::npos) return how.layout;
    }

    for (const std::string& said : comments) {
        if (said.find("jellyfin") != std::string::npos) return Layout::jellyfin;
        if (said.find("emby") != std::string::npos) return Layout::emby;
    }

    return std::nullopt;
}

void Nfo::drop(Trait trait) {
    Node* root = focused(kept_->document, kept_->aimed);
    const std::optional<Kind> kind = root != nullptr ? kinded(root->name) : std::nullopt;

    if (!kind) return;

    const std::string_view tag = tagged(rule(trait), *kind);

    std::erase_if(root->children, [tag](const Node& one) {
        return one.kind == talcite::xml::Kind::element && one.name == tag;
    });
}

}
