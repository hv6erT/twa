#include "twa/mailbox.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <exception>
#include <set>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>

#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "talcite/random.hpp"
#include "twa/rewrite.hpp"

#include "den.hpp"

// **Foldery zsynchronizowane — skrzynki** (S2). Skrzynka to katalog z drugim końcem i rodzajem:
// nadawcza niesie z siebie na drugi koniec, odbiorcza — z drugiego końca do siebie, dwustronna —
// w obie strony. Nic tu nie biegnie w tle: kto chce wiedzieć, co czeka, pyta (`surveyed`), a co
// przejdzie, rozstrzyga człowiek (albo tryb *sama* dla bezpiecznych zmian na jednym komputerze).
//
// **Co przeszło, wie księga** (`Ledger`), osobna dla każdej skrzynki, w katalogu stanu programu,
// a nie w katalogach człowieka: dla każdej ścieżki — rozmiar i czas zmiany po obu stronach w chwili
// ostatniej synchronizacji. Zmianą jest różnica wobec księgi, osobno po każdej stronie, więc nie
// trzeba ufać zegarom dwóch komputerów ani porównywać ich czasów ze sobą. Księga zgubiona albo
// zepsuta to porównanie od zera: bez księgi nic nie wygląda na usunięte, więc nic nie zostanie
// usunięte.
//
// **Wykonanie to zwykły plan z historią** (`carried` z L2 i L8): przyniesienie (`Brought`),
// wcześniej stara wersja i każde usunięcie do kosza wpisu (`Trashed`), katalogi przez `Made`.
// Każda wrzutka to więc wpis historii po stronie, do której płynie — z cofnięciem i koszem, jak
// porządkowanie biblioteki. Gdy ta strona leży w bibliotece, wpis idzie do jej historii; inaczej
// do `.twa` samego końca skrzynki. Do biblioteki skrzynka jednostronna niesie przez plan
// wrzucenia (L8): rozpoznanie, nazwy z układu, NFO — tę drogę prowadzi ekran, a tu zostaje
// tylko księga (`received`).
namespace twa::mail {

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Array;
using talcite::json::Member;
using talcite::json::Object;
using talcite::json::Value;

constexpr std::int64_t version = 1;

using Listed = std::vector<std::map<std::string, std::string>>;

constexpr std::array<std::pair<Kind, std::string_view>, 3> kinds{
    {{Kind::sending, "sending"}, {Kind::receiving, "receiving"}, {Kind::both, "both"}}};

constexpr std::array<std::pair<Mode, std::string_view>, 3> modes{
    {{Mode::own, "own"}, {Mode::asking, "ask"}, {Mode::manual, "manual"}}};

template <typename Enum, std::size_t Much>
std::optional<Enum> parsed(const std::array<std::pair<Enum, std::string_view>, Much>& table, std::string_view said) {
    for (const auto& [one, name] : table)
        if (name == said) return one;

    return std::nullopt;
}

template <typename Enum, std::size_t Much>
std::string_view named(const std::array<std::pair<Enum, std::string_view>, Much>& table, Enum which) {
    for (const auto& [one, name] : table)
        if (one == which) return name;

    return table.front().second;
}

Side other(Side one) { return one == Side::here ? Side::there : Side::here; }

const stdfs::path& root_of(const Mailbox& box, Side side) { return side == Side::here ? box.here : box.there; }

// Ścieżka względna do księgi: postać przechowana i zawsze z ukośnikiem, jak w historii.
std::string spelled(const stdfs::path& relative) {
    std::string made = talcite::fs::stored(relative);

#ifdef _WIN32
    std::replace(made.begin(), made.end(), '\\', '/');
#endif

    return made;
}

// Ten sam plik po obu stronach albo w obu chwilach: rozmiar co do bajtu, czas z tolerancją nośnika
// — FAT zapisuje co dwie sekundy, a FAT32 po zmianie czasu letniego przesuwa wszystko o godzinę
// (tak samo jak w spisie biblioteki).
bool alike(const Stamp& one, const Stamp& two) {
    if (one.size != two.size) return false;

    const auto apart = std::chrono::abs(one.changed - two.changed);

    return apart <= std::chrono::seconds{2} || std::chrono::abs(apart - std::chrono::hours{1}) <= std::chrono::seconds{2};
}

bool alike(const std::optional<Stamp>& one, const std::optional<Stamp>& two) {
    if (!one || !two) return one.has_value() == two.has_value();

    return alike(*one, *two);
}

std::optional<Stamp> stamp_of(const Listing& listing, const stdfs::path& at) {
    const auto found = listing.find(at);

    return found == listing.end() ? std::nullopt : std::optional<Stamp>{found->second.stamp};
}

bool runnable_in(const Listing& listing, const stdfs::path& at) {
    const auto found = listing.find(at);

    return found != listing.end() && found->second.runnable;
}

std::optional<Stamp>& side_of(Record& one, Side side) { return side == Side::here ? one.here : one.there; }

const std::optional<Stamp>& side_of(const Record& one, Side side) { return side == Side::here ? one.here : one.there; }

const Listing& listing_of(const Survey& survey, Side side) { return side == Side::here ? survey.here : survey.there; }

// Plik tymczasowy kopii talcite — `.nazwa.XXXXXX.part` obok celu. Jest w trakcie, nie jest plikiem
// skrzynki.
bool unfinished(const stdfs::path& name) {
    const std::string text = talcite::fs::to_string(name);

    return text.size() > 13 && text.front() == '.' && text.ends_with(".part") && text[text.size() - 12] == '.';
}

// Stan jednej strony skrzynki: z której strony płynie, w której jest biblioteka.
std::optional<Side> source_of(Kind kind) {
    if (kind == Kind::sending) return Side::here;

    if (kind == Kind::receiving) return Side::there;

    return std::nullopt;
}

Value stamp_value(const Stamp& one) {
    return Value{Array{Value{static_cast<std::int64_t>(one.size)},
                       Value{static_cast<std::int64_t>(one.changed.time_since_epoch().count())}}};
}

std::optional<Stamp> stamp_from(const Value* one) {
    if (one == nullptr || one->array() == nullptr || one->array()->size() != 2) return std::nullopt;

    const std::int64_t* size = (*one->array())[0].integer();
    const std::int64_t* changed = (*one->array())[1].integer();

    if (size == nullptr || changed == nullptr || *size < 0) return std::nullopt;

    return Stamp{static_cast<std::uintmax_t>(*size), std::chrono::sys_seconds{std::chrono::seconds{*changed}}};
}

stdfs::path ledger_file(const Post& post, const Mailbox& box) { return post.folder / (box.name + ".json"); }

talcite::Promise<void> done() {
    return talcite::Promise<void>{[](auto resolve, auto) { resolve(); }};
}

// Plany po kolei — każdy po swojej stronie, każdy ze swoją historią — i wpisy z nich.
talcite::Promise<std::vector<shelf::Entry>> one_by_one(std::shared_ptr<std::vector<shelf::Plan>> plans, std::size_t at,
                                                       Post post, std::shared_ptr<shelf::Tally> tally,
                                                       std::shared_ptr<std::vector<shelf::Entry>> made) {
    if (at >= plans->size())
        return talcite::Promise<std::vector<shelf::Entry>>{[made](auto resolve, auto) { resolve(*made); }};

    shelf::Plan plan = (*plans)[at];
    shelf::History history{plan.library.root, post.json};

    return shelf::carried(std::move(history), std::move(plan), tally)
        .then([plans, at, post, tally, made](const std::optional<shelf::Entry>& entry) {
            if (entry) made->push_back(*entry);

            return one_by_one(plans, at + 1, post, tally, made);
        });
}

// Po przeniesieniu z jednostronnej skrzynki zostają po plikach puste katalogi — schodzą, od
// najgłębszych, ale nigdy sam koniec skrzynki i nigdy katalog, w którym coś zostało.
talcite::Promise<void> emptied(std::shared_ptr<std::vector<stdfs::path>> folders, std::size_t at) {
    if (at >= folders->size()) return done();

    const stdfs::path where = (*folders)[at];

    // Katalog, którego nie ma albo którego nie da się zdjąć, zostaje — a następne idą dalej:
    // `all_settled`, bo `fail` tylko patrzy i dalszego ciągu by nie puścił.
    return talcite::Promise<void>::all_settled(talcite::fs::list(where).then(
                                                   [where](const std::vector<talcite::fs::Entry>& inside) {
                                                       return inside.empty() ? talcite::fs::erase(where) : done();
                                                   }))
        .then([folders, at] { return emptied(folders, at + 1); });
}

talcite::Promise<void> pruned(const stdfs::path& root, std::span<const Choice> choices) {
    std::set<stdfs::path, std::greater<>> folders;

    for (const Choice& one : choices)
        for (stdfs::path up = one.at.parent_path(); !up.empty(); up = up.parent_path()) folders.insert(root / up);

    return emptied(std::make_shared<std::vector<stdfs::path>>(folders.begin(), folders.end()), 0);
}

}

std::string_view word(Kind one) { return named(kinds, one); }

std::optional<Kind> kind_named(std::string_view said) { return parsed(kinds, said); }

std::string_view word(Mode one) { return named(modes, one); }

// Skrzynki z ustawień: lista map, jak biblioteki. Wpis bez nazwy, końca albo ze słowem, którego nie
// znamy, wypada — skrzynka z połową danych zrobiłaby coś, czego nikt nie chciał.
std::vector<Mailbox> mailboxes(const Settings& settings) {
    std::vector<Mailbox> made;

    for (const auto& one : settings.get<Listed>("mailboxes")) {
        const auto field = [&one](const char* key) -> std::optional<std::string> {
            const auto found = one.find(key);

            return found == one.end() ? std::nullopt : std::optional<std::string>{found->second};
        };

        const std::optional<std::string> name = field("name");
        const std::optional<std::string> here = field("here");
        const std::optional<std::string> there = field("there");
        const std::optional<Kind> kind = parsed(kinds, field("kind").value_or(""));
        const std::optional<Mode> mode = parsed(modes, field("mode").value_or(""));

        if (!name || name->empty() || !here || here->empty() || !there || there->empty() || !kind || !mode) continue;

        Mailbox box{*name, talcite::fs::restored(*here), talcite::fs::restored(*there), *kind, *mode, {}, false};

        const std::string media = field("media").value_or("");

        for (std::size_t at = 0; at < media.size();) {
            const std::size_t end = std::min(media.find(',', at), media.size());

            if (const std::optional<shelf::Media> each = shelf::media_named(std::string_view{media}.substr(at, end - at)))
                box.media.push_back(*each);

            at = end + 1;
        }

        box.moving = field("moving").value_or("") == "true" && box.kind != Kind::both;

        made.push_back(std::move(box));
    }

    return made;
}

void set_mailboxes(Settings& settings, const std::vector<Mailbox>& these) {
    Listed made;

    for (const Mailbox& one : these) {
        std::string media;

        for (const shelf::Media each : one.media) {
            if (!media.empty()) media += ',';

            media += shelf::media_word(each);
        }

        made.push_back({{"name", one.name},
                        {"here", talcite::fs::stored(one.here)},
                        {"there", talcite::fs::stored(one.there)},
                        {"kind", std::string{word(one.kind)}},
                        {"mode", std::string{word(one.mode)}},
                        {"media", media},
                        {"moving", one.moving && one.kind != Kind::both ? "true" : "false"}});
    }

    if (made == settings.plain<Listed>("mailboxes")) settings.reset("mailboxes");
    else if (made != settings.get<Listed>("mailboxes")) settings.set("mailboxes", made);
}

// Nowa skrzynka z nazwą losową — nazwa jest kluczem księgi, więc dwie skrzynki z tymi samymi
// końcami nie dzielą stanu. Tryb *pytaj*, wszystkie rodzaje plików, kopiowanie.
Mailbox fresh(stdfs::path here, stdfs::path there, Kind kind) {
    static constexpr char hex[] = "0123456789abcdef";

    std::string name;

    for (const std::byte one : talcite::random(8)) {
        name += hex[std::to_integer<unsigned>(one) >> 4];
        name += hex[std::to_integer<unsigned>(one) & 15];
    }

    return Mailbox{std::move(name), std::move(here), std::move(there), kind, Mode::asking, {}, false};
}

// Skrzynki, których któryś koniec jest tym miejscem albo leży nad nim.
std::vector<Mailbox> touching(std::span<const Mailbox> boxes, const stdfs::path& where) {
    std::vector<Mailbox> made;

    const stdfs::path wanted = where.lexically_normal();

    for (const Mailbox& one : boxes) {
        for (const stdfs::path& end : {one.here, one.there}) {
            const stdfs::path relative = wanted.lexically_relative(end.lexically_normal());

            if (!relative.empty() && *relative.begin() != "..") {
                made.push_back(one);

                break;
            }
        }
    }

    return made;
}

bool flows(Kind kind, Side from) {
    if (kind == Kind::both) return true;

    return source_of(kind) == from;
}

// **Plik, który się uruchamia.** Rozszerzenie liczymy po bajtach nazwy, nie po tym, co pokazuje
// ekran — znak odwracający kierunek pisma nie zmienia prawdziwego rozszerzenia, tylko jego obraz.
// Lista obejmuje oba systemy, bo plik z Linuksa może trafić na Windows i odwrotnie. Do tego bit
// wykonania z dysku.
bool risky(const stdfs::path& file, bool executable) {
    static constexpr std::array<std::string_view, 30> endings{
        ".exe", ".com", ".bat", ".cmd", ".ps1", ".psm1", ".psd1", ".vbs", ".vbe", ".js",
        ".jse", ".wsf", ".wsh", ".msi", ".msp", ".scr", ".pif", ".lnk", ".cpl", ".hta",
        ".jar", ".reg", ".sh",  ".bash", ".zsh", ".run", ".appimage", ".deb", ".rpm", ".dll"};

    if (executable) return true;

    std::string ending = talcite::fs::to_string(file.extension());

    std::transform(ending.begin(), ending.end(), ending.begin(),
                   [](char one) { return one >= 'A' && one <= 'Z' ? static_cast<char>(one - 'A' + 'a') : one; });

    return std::find(endings.begin(), endings.end(), ending) != endings.end();
}

// **Porównanie trzech stanów**: każda strona dziś wobec księgi. Zmieniła się jedna strona, z której
// wolno płynąć — nowe, zmienione albo usunięte; obie i różnie — konflikt; obie i tak samo — nic.
// Do biblioteki (plan wrzucenia) liczy się tylko strona źródłowa i nic nie jest usuwane.
Survey compared(const Mailbox& box, Ledger ledger, Listing here, Listing there) {
    Survey made;

    made.box = box;
    made.ledger = std::move(ledger);
    made.here = std::move(here);
    made.there = std::move(there);

    std::map<stdfs::path, Record> base;

    for (const Record& one : made.ledger.records) base[one.at] = one;

    std::set<stdfs::path> paths;

    for (const auto& [at, one] : made.here) paths.insert(at);
    for (const auto& [at, one] : made.there) paths.insert(at);
    for (const auto& [at, one] : base) paths.insert(at);

    for (const stdfs::path& at : paths) {
        const Record was = base.count(at) != 0 ? base.at(at) : Record{at, std::nullopt, std::nullopt};
        const std::optional<Stamp> now_here = stamp_of(made.here, at);
        const std::optional<Stamp> now_there = stamp_of(made.there, at);
        const bool risky_here = runnable_in(made.here, at);
        const bool risky_there = runnable_in(made.there, at);

        // Po obu stronach to samo — nie ma czego przenosić, choćby księga pamiętała co innego (plik
        // przyniesiony ze skrzynki znajomego ma czas zmiany taki jak u źródła).
        if (now_here && now_there && alike(*now_here, *now_there)) continue;

        const bool moved_here = !alike(now_here, was.here);
        const bool moved_there = !alike(now_there, was.there);

        if (!moved_here && !moved_there) continue;

        if (moved_here && moved_there) {
            if (!now_here && !now_there) continue;

            if (now_here && now_there && alike(*now_here, *now_there)) continue;

            made.differences.push_back(
                Difference{at, Change::clash, Side::here, now_here, now_there, risky_here || risky_there});

            continue;
        }

        const Side from = moved_here ? Side::here : Side::there;

        if (!flows(box.kind, from)) continue;

        const std::optional<Stamp>& now_from = from == Side::here ? now_here : now_there;
        const std::optional<Stamp>& now_to = from == Side::here ? now_there : now_here;

        Change change = Change::fresh;

        if (!now_from) {
            if (!now_to) continue;

            change = Change::removed;
        } else if (now_to) {
            change = Change::altered;
        }

        made.differences.push_back(
            Difference{at, change, from, now_here, now_there, from == Side::here ? risky_here : risky_there});
    }

    return made;
}

// Co przechodzi bez pytania (tryb *sama*): tylko nowe i zmienione, bez plików, które się uruchamiają.
// Usunięcie i konflikt zawsze czekają na człowieka.
std::vector<Choice> unasked(const Survey& survey) {
    std::vector<Choice> made;

    for (const Difference& one : survey.differences)
        if ((one.change == Change::fresh || one.change == Change::altered) && !one.risky)
            made.push_back(Choice{one.at, one.from});

    return made;
}

// Co okno zgody zaznacza na start: to samo, co przeszłoby samo. Usunięcia, konflikty i pliki, które
// się uruchamiają, człowiek zaznacza sam.
std::vector<Choice> offered(const Survey& survey) { return unasked(survey); }

// Pozycje do planu wrzucenia (L8): katalogi i pliki leżące wprost w skrzynce, w których coś czeka.
// Film wraz z napisami i plakatem to jedna pozycja — tak samo jak przy F5 z Pobranych.
std::vector<stdfs::path> items(const Survey& survey) {
    std::vector<stdfs::path> made;

    // Do biblioteki strona biblioteki nie jest czytana, a księga zna tylko źródło — usunięć
    // i konfliktów tu nie ma: każda różnica to coś, co czeka na wrzucenie.
    for (const Difference& one : survey.differences) {
        const stdfs::path item = root_of(survey.box, one.from) / *one.at.begin();

        if (std::find(made.begin(), made.end(), item) == made.end()) made.push_back(item);
    }

    return made;
}

// **Plany wrzutki** — po jednym na stronę, do której coś płynie. Kroki pozycji: katalogi po drodze,
// stara wersja do kosza (gdy cel stoi), potem przyniesienie; usunięcie to sam kosz. Gdy strona
// docelowa leży w bibliotece, plan i jego historia należą do biblioteki, a ścieżki są względem
// jej korzenia.
std::vector<shelf::Plan> planned(const Survey& survey, std::span<const Choice> choices,
                                 std::span<const shelf::Library> shelves) {
    std::map<stdfs::path, const Difference*> known;

    for (const Difference& one : survey.differences) known[one.at] = &one;

    // Jedna ścieżka — jeden wybór: przy konflikcie liczy się pierwszy, a strona, z której wolno
    // płynąć, wynika z rodzaju skrzynki także wtedy — nadawcza nie nadpisuje siebie wersją z drugiej
    // strony.
    std::vector<Choice> taken;
    std::set<stdfs::path> seen;

    for (const Choice& one : choices)
        if (flows(survey.box.kind, one.from) && seen.insert(one.at).second) taken.push_back(one);

    std::vector<shelf::Plan> made;

    for (const Side target : {Side::there, Side::here}) {
        const stdfs::path& end = root_of(survey.box, target);
        const std::optional<shelf::Library> library = shelf::library(end, shelves);

        shelf::Plan plan;

        plan.library = library ? *library : shelf::Library{end, shelf::Layout::neutral, shelf::Realm::film};
        plan.cause = shelf::Cause::sync;

        const stdfs::path root = plan.library.root;
        std::set<stdfs::path> built;

        for (const Choice& choice : taken) {
            const auto found = known.find(choice.at);

            if (found == known.end()) continue;

            const Difference& one = *found->second;

            if (other(choice.from) != target) continue;

            if (one.change != Change::clash && choice.from != one.from) continue;

            const stdfs::path at = (end / one.at).lexically_relative(root);
            const bool standing = (target == Side::here ? one.here : one.there).has_value();

            shelf::Placement placement;

            placement.from = root_of(survey.box, choice.from) / one.at;
            placement.to = at;
            placement.standing = shelf::Standing::certain;

            if (one.change != Change::removed) {
                std::vector<stdfs::path> ancestors;

                for (stdfs::path up = at.parent_path(); !up.empty(); up = up.parent_path()) ancestors.push_back(up);

                for (auto each = ancestors.rbegin(); each != ancestors.rend(); ++each)
                    if (built.insert(*each).second) placement.steps.push_back(shelf::Made{*each});
            }

            if (standing) placement.steps.push_back(shelf::Trashed{at});

            if (one.change != Change::removed)
                placement.steps.push_back(shelf::Brought{placement.from, at, survey.box.moving});

            plan.placements.push_back(std::move(placement));
        }

        if (!plan.placements.empty()) made.push_back(std::move(plan));
    }

    return made;
}

// **Księga po wrzutce**: ścieżka bez zmian — taka, jaka jest dziś; zmiana, której człowiek nie wybrał
// albo której wykonanie się nie udało — dawna, żeby czekała dalej; zmiana, która przeszła — dzisiejsza
// z obu stron. Czy przeszła, mówi dysk po wykonaniu: kopia jest po obu stronach z tym samym
// rozmiarem, usunięcia nie ma już po drugiej stronie, a przeniesienia — po stronie źródła.
Ledger advanced(const Survey& survey, std::span<const Choice> choices, const Listing& here, const Listing& there) {
    std::map<stdfs::path, Record> base;

    for (const Record& one : survey.ledger.records) base[one.at] = one;

    std::map<stdfs::path, const Difference*> differences;

    for (const Difference& one : survey.differences) differences[one.at] = &one;

    std::map<stdfs::path, Side> chosen;

    for (const Choice& one : choices)
        if (flows(survey.box.kind, one.from)) chosen.emplace(one.at, one.from);

    std::set<stdfs::path> paths;

    for (const auto& [at, one] : here) paths.insert(at);
    for (const auto& [at, one] : there) paths.insert(at);
    for (const auto& [at, one] : base) paths.insert(at);

    Ledger made{survey.box.here, survey.box.there, {}};

    for (const stdfs::path& at : paths) {
        const Record now{at, stamp_of(here, at), stamp_of(there, at)};
        const auto difference = differences.find(at);

        if (difference == differences.end()) {
            if (now.here || now.there) made.records.push_back(now);

            continue;
        }

        const auto choice = chosen.find(at);
        bool passed = false;

        if (choice != chosen.end()) {
            const Side from = choice->second;
            const Side to = other(from);
            const std::optional<Stamp>& now_from = side_of(now, from);
            const std::optional<Stamp>& now_to = side_of(now, to);

            if (difference->second->change == Change::removed) passed = !now_to;
            else if (survey.box.moving) passed = !now_from && now_to;
            else passed = now_from && now_to && now_from->size == now_to->size;
        }

        if (passed) {
            if (now.here || now.there) made.records.push_back(now);
        } else if (const auto was = base.find(at); was != base.end()) {
            made.records.push_back(was->second);
        }
    }

    return made;
}

// **Księga po wrzuceniu do biblioteki** (plan L8): przyniesione pliki znamy z kroków wpisu — ich
// źródło to plik skrzynki. Biblioteka nazywa po swojemu, więc drugiej strony w księdze nie ma:
// liczy się tylko, co ze źródła już poszło.
Ledger received(const Survey& survey, const shelf::Entry& entry) {
    const Side from = source_of(survey.box.kind).value_or(Side::here);
    const stdfs::path& root = root_of(survey.box, from);
    const Listing& listing = listing_of(survey, from);

    std::set<stdfs::path> brought;

    for (const shelf::Step& step : entry.steps)
        if (const auto* one = std::get_if<shelf::Brought>(&step))
            brought.insert(one->origin.lexically_normal().lexically_relative(root.lexically_normal()));

    std::map<stdfs::path, Record> base;

    for (const Record& one : survey.ledger.records) base[one.at] = one;

    std::set<stdfs::path> waiting;

    for (const Difference& one : survey.differences) waiting.insert(one.at);

    Ledger made{survey.box.here, survey.box.there, {}};

    std::set<stdfs::path> paths;

    for (const auto& [at, one] : listing) paths.insert(at);
    for (const auto& [at, one] : base) paths.insert(at);

    for (const stdfs::path& at : paths) {
        Record record{at, std::nullopt, std::nullopt};

        if (waiting.count(at) != 0 && brought.count(at) == 0) {
            if (const auto was = base.find(at); was != base.end()) made.records.push_back(was->second);

            continue;
        }

        side_of(record, from) = stamp_of(listing, at);

        if (side_of(record, from)) made.records.push_back(std::move(record));
    }

    return made;
}

// Pliki jednego końca: zwykłe pliki w głąb, bez `.twa` i bez kopii w toku, tylko rodzaje, które
// skrzynka niesie. Dowiązań nie przechodzimy (`walk` ich nie przechodzi) — dowiązanie do biblioteki
// obok wniosłoby do skrzynki cudzą treść.
talcite::Promise<Listing> listed(stdfs::path root, std::vector<shelf::Media> media) {
    return talcite::fs::walk(root).then([root, media](std::vector<talcite::fs::Entry> found) {
        Listing made;

        for (const talcite::fs::Entry& one : found) {
            if (one.kind != talcite::fs::Kind::file) continue;

            const stdfs::path at = one.where.lexically_normal().lexically_relative(root.lexically_normal());

            if (at.empty() || *at.begin() == ".." || shelf::inside_den(at) || unfinished(at.filename())) continue;

            if (!media.empty() && std::find(media.begin(), media.end(), shelf::media(at)) == media.end()) continue;

            made[at] = Found{Stamp{one.size, one.modified}, risky(at, one.attributes.executable)};
        }

        return made;
    });
}

// Księga z pliku. Brak (pusta treść), uszkodzenie, inna wersja albo inne końce (skrzynkę
// przestawiono) — księga pusta, czyli porównanie od zera.
talcite::Promise<Ledger> recalled(Post post, Mailbox box) {
    const stdfs::path where = ledger_file(post, box);

    return talcite::fs::exists(where)
        .then([where](bool there) {
            return there ? talcite::fs::read(where)
                         : talcite::Promise<talcite::Bytes>{[](auto resolve, auto) { resolve(talcite::Bytes{}); }};
        })
        .then([post = std::move(post), box = std::move(box)](const talcite::Bytes& text) {
            Ledger made{box.here, box.there, {}};

            Value all;

            try {
                all = post.json.decoded(text);
            } catch (const std::exception&) {
                return made;
            }

            const Value* number = talcite::json::member(all, "version");
            const Value* here = talcite::json::member(all, "here");
            const Value* there = talcite::json::member(all, "there");
            const Value* records = talcite::json::member(all, "records");

            if (number == nullptr || number->integer() == nullptr || *number->integer() != version ||
                here == nullptr || here->string() == nullptr || there == nullptr || there->string() == nullptr ||
                records == nullptr || records->array() == nullptr ||
                talcite::fs::restored(*here->string()) != box.here ||
                talcite::fs::restored(*there->string()) != box.there)
                return made;

            for (const Value& one : *records->array()) {
                const Value* at = talcite::json::member(one, "at");

                if (at == nullptr || at->string() == nullptr || at->string()->empty()) continue;

                Record record{talcite::fs::restored(*at->string()), stamp_from(talcite::json::member(one, "here")),
                              stamp_from(talcite::json::member(one, "there"))};

                if (record.here || record.there) made.records.push_back(std::move(record));
            }

            return made;
        });
}

// Księga na dysk, przez `Rewrite`: przerwany zapis nie zostawia połowy. Odmowa zapisu jest odmową
// obietnicy — nigdy wyjątkiem rzuconym, zanim obietnica powstała.
talcite::Promise<void> kept(Post post, Mailbox box, Ledger ledger) {
    Array records;

    for (const Record& one : ledger.records) {
        Object record{{"at", Value{spelled(one.at)}}};

        if (one.here) record.push_back(Member{"here", stamp_value(*one.here)});
        if (one.there) record.push_back(Member{"there", stamp_value(*one.there)});

        records.push_back(Value{std::move(record)});
    }

    talcite::Bytes made;

    try {
        made = post.json.encoded(Value{Object{{"version", Value{version}},
                                              {"here", Value{talcite::fs::stored(box.here)}},
                                              {"there", Value{talcite::fs::stored(box.there)}},
                                              {"records", Value{std::move(records)}}}});
    } catch (...) {
        return talcite::Promise<void>{[why = std::current_exception()](auto, auto reject) { reject(why); }};
    }

    made.push_back(std::byte{'\n'});

    const stdfs::path where = ledger_file(post, box);
    const Rewrite one{where, Rewrite::Way::automatic};

    return talcite::fs::make_folder(where.parent_path())
        .then([one] { return one.open(); })
        .then([one, made = std::move(made)] { return one.write(made); })
        .then([one] { return one.seal(); })
        .fail([one](const std::exception&) { one.drop(); });
}

// Skrzynka zamknięta — jej księga znika. Gdyby została, skrzynka założona kiedyś na tych samych
// końcach pod tą samą nazwą nie zaczynałaby od zera.
talcite::Promise<void> forgotten(Post post, Mailbox box) {
    const stdfs::path where = ledger_file(post, box);

    return talcite::fs::exists(where).then([where](bool there) { return there ? talcite::fs::erase(where) : done(); });
}

// **Co czeka.** Księga, potem oba końce. Do biblioteki skrzynka jednostronna niesie planem
// wrzucenia, więc strony biblioteki nie czytamy — tam liczy się tylko źródło.
talcite::Promise<Survey> surveyed(Post post, Mailbox box) {
    std::optional<shelf::Library> library;

    // Planem wrzucenia (L8) niesie się tylko do biblioteki filmów — inna biblioteka dostaje zwykłą
    // wrzutkę, z wpisem w swojej historii.
    if (const std::optional<Side> from = source_of(box.kind))
        if (const std::optional<shelf::Library> on = shelf::library(root_of(box, other(*from)), post.shelves);
            on && on->realm == shelf::Realm::film)
            library = on;

    const auto ledger = std::make_shared<Ledger>();
    const auto here = std::make_shared<Listing>();

    return recalled(post, box)
        .then([box, ledger](Ledger made) {
            *ledger = std::move(made);

            return listed(box.here, box.media);
        })
        .then([box, library, here](Listing made) -> talcite::Promise<Listing> {
            *here = std::move(made);

            if (library && box.kind == Kind::sending)
                return talcite::Promise<Listing>{[](auto resolve, auto) { resolve(Listing{}); }};

            return listed(box.there, box.media);
        })
        .then([box, library, ledger, here](Listing there) {
            Listing near = std::move(*here);

            // Biblioteka po stronie „tu" (odbiorcza do biblioteki): strony biblioteki nie liczymy.
            if (library && box.kind == Kind::receiving) near.clear();

            Survey made = compared(box, std::move(*ledger), std::move(near), std::move(there));

            made.library = library;

            return made;
        });
}

// **Wrzutka bez biblioteki**: plany po kolei, sprzątanie po przeniesieniu, nowe spisy obu końców
// i księga z nich. Kłopot w środku nie gubi tego, co przeszło — księga zapisuje się po tym, co
// widać na dysku, a wpis historii trzyma to, co da się cofnąć.
talcite::Promise<Delivery> delivered(Post post, Survey survey, std::vector<Choice> choices,
                                     std::shared_ptr<shelf::Tally> tally, std::optional<Listing> remote) {
    if (survey.library)
        return talcite::Promise<Delivery>{[](auto, auto reject) {
            reject(std::make_exception_ptr(std::logic_error{"A mailbox into a library delivers through the drop plan."}));
        }};

    if (!tally) tally = std::make_shared<shelf::Tally>();

    const auto plans = std::make_shared<std::vector<shelf::Plan>>(planned(survey, choices, post.shelves));
    const auto shared = std::make_shared<Survey>(std::move(survey));
    const auto picked = std::make_shared<std::vector<Choice>>(std::move(choices));
    const auto result = std::make_shared<Delivery>();

    // Kłopot w środku wykonania nie zatrzymuje reszty: to, co przeszło, ma wpisy w historii
    // (`made` rośnie plan po planie) i trafia do księgi z dysku, a kłopot wraca na końcu jako
    // odmowa — po zapisie księgi, nie zamiast niego.
    const auto made = std::make_shared<std::vector<shelf::Entry>>();
    const auto trouble = std::make_shared<std::string>();

    return talcite::Promise<void>::all_settled(
               one_by_one(plans, 0, post, tally, made).fail([trouble](const std::exception& why) { *trouble = why.what(); }))
        .then([shared, picked, result, made] {
            result->entries = *made;

            for (const shelf::Entry& one : result->entries) result->missed += one.missed.size();

            const std::optional<Side> from = source_of(shared->box.kind);

            // `pruned` nie odmawia: katalog, którego nie da się zdjąć, po prostu zostaje (`emptied`).
            return (shared->box.moving && from ? pruned(root_of(shared->box, *from), *picked) : done())
                .then([shared] { return listed(shared->box.here, shared->box.media); });
        })
        .then([shared, remote](Listing here) {
            const auto near = std::make_shared<Listing>(std::move(here));

            // Skrzynka znajomego: drugi koniec to jego katalog, nie poczekalnia — księga pamięta jego las.
            if (remote)
                return talcite::Promise<std::pair<Listing, Listing>>{[near, remote](auto resolve, auto) {
                    resolve(std::pair<Listing, Listing>{std::move(*near), *remote});
                }};

            return listed(shared->box.there, shared->box.media).then([near](Listing there) {
                return std::pair<Listing, Listing>{std::move(*near), std::move(there)};
            });
        })
        .then([post, shared, picked, result, remote](const std::pair<Listing, Listing>& now) {
            // Przeniesione z poczekalni liczy się jak skopiowane: plik jest u nas i wciąż u znajomego.
            Survey counted = *shared;

            if (remote) counted.box.moving = false;

            result->ledger = advanced(counted, *picked, now.first, now.second);

            return kept(post, shared->box, result->ledger);
        })
        .then([result, trouble] {
            if (!trouble->empty()) throw std::runtime_error{*trouble};

            return std::move(*result);
        });
}

}
