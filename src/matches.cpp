#include "twa/plan.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "clocks.hpp"
#include "drafts.hpp"
#include "probes.hpp"
#include "twa/rewrite.hpp"
#include "guarded.hpp"

// **Dopasowanie planu do źródeł i jego pamięć.** Plan liczy się lokalnie (`planned`); tutaj pozycje
// „do potwierdzenia" pytają źródła, kandydaci dostają ocenę u nas (`ranked`), a pozycja z kandydatem,
// który rozstrzyga, idzie za nim: nowy cel, nowe kroki, stan pewny. Rozpoznanie lokalne zostaje, jakie
// było — cofnięcie wyboru wraca do niego.
//
// **Pamięć** leży w `.twa/matches.json`: wpis na pozycję, pod ścieżką względną, z rozmiarem i czasem
// zmiany wideo. Zgodny wpis zastępuje sieć — drugie wejście do biblioteki, także na innym komputerze,
// nie pyta nikogo. Oceny w pamięci nie ma: liczy się przy każdym odczycie, więc poprawiona ocena działa
// i na starych wynikach. Wybór człowieka (`confirmed`) pamięć też trzyma, dopóki L7 nie zapisze
// identyfikatora w NFO.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Array;
using talcite::json::Object;
using talcite::json::Value;

// Ile pozycji pyta źródła naraz. Kolejka źródła i tak pilnuje własnych granic; tu chodzi o to, żeby
// tysiąc pozycji nie stało naraz w kolejce z tysiącem obietnic.
constexpr std::size_t lanes = 4;

constexpr std::int64_t version = 1;

constexpr std::string_view den = ".twa";
constexpr std::string_view file = "matches.json";

// Klucz pamięci dopasowań jest tą samą postacią co ścieżki historii — `fs::stored`, więc nazwa
// spoza UTF-8 nie wywraca zapisu `matches.json`.
std::string spelled(const stdfs::path& relative) {
    std::string made = talcite::fs::stored(relative);

#ifdef _WIN32
    std::replace(made.begin(), made.end(), '\\', '/');
#endif

    return made;
}

std::int64_t seconds(std::chrono::system_clock::time_point when) {
    return std::chrono::duration_cast<std::chrono::seconds>(when.time_since_epoch()).count();
}

// Znak rozpoznawczy pliku: rozmiar i czas zmiany wideo. Katalog w całości mówi filmem w środku —
// jedynym, bo katalog z kilkoma filmami nie jest pozycją — a katalog bez filmu samym sobą.
struct Stamp {
    std::int64_t size = 0;
    std::int64_t written = 0;

    friend bool operator==(const Stamp&, const Stamp&) = default;
};

std::optional<Stamp> stamped(const stdfs::path& root, const stdfs::path& from) {
    std::error_code why;

    stdfs::path at = root / from;

    if (stdfs::is_directory(at, why)) {
        for (const stdfs::directory_entry& one : stdfs::directory_iterator{at, why}) {
            if (one.is_regular_file(why) && media(one.path()) == Media::video && !extra(one.path())) {
                at = one.path();

                break;
            }
        }
    }

    const stdfs::file_time_type changed = stdfs::last_write_time(at, why);

    if (why) return std::nullopt;

    Stamp made;

    made.written = seconds(clocked(changed));

    if (stdfs::is_regular_file(at, why)) made.size = static_cast<std::int64_t>(stdfs::file_size(at, why));

    return made;
}

// `answered` — źródła, które o tę pozycję już odpowiedziały (L4). Pamięć jest skrótem **na źródło**:
// włączone później albo dotąd pomijane, bo wcześniejsze rozstrzygnęło, dopytuje się samo, a odpowiedzi
// pozostałych zostają. Wpis sprzed L4 tego pola nie ma i liczy się tak jak dotąd — jakby odpowiedziały
// wszystkie.
struct Remembered {
    Stamp stamp;
    std::int64_t asked = 0;
    std::vector<Candidate> candidates;
    std::optional<std::string> chosen;
    std::optional<std::vector<std::string>> answered;
};

using Memory = std::map<std::string, Remembered>;

std::string keyed(const Candidate& one) { return one.source + ":" + one.id; }

const std::string* text_of(const Value& one, std::string_view name) {
    const Value* got = talcite::json::member(one, name);

    if (got == nullptr) return nullptr;

    const std::string* made = got->string();

    return made;
}

std::optional<std::int64_t> number_of(const Value& one, std::string_view name) {
    const Value* got = talcite::json::member(one, name);

    if (got == nullptr || got->integer() == nullptr) return std::nullopt;

    return *got->integer();
}

Value written(const Candidate& one) {
    Object made{{"source", Value{one.source}}, {"id", Value{one.id}},
                {"kind", Value{std::string{nature(one.card.identity.kind).name}}},
                {"title", Value{one.card.identity.title}}};

    if (const std::string* original = one.card.description.get<std::string>(Trait::original); original != nullptr)
        made.push_back({"original", Value{*original}});

    if (one.card.identity.years.from) made.push_back({"year", Value{*one.card.identity.years.from}});

    if (!one.poster.empty()) made.push_back({"poster", Value{one.poster}});

    // Identyfikatory baz — po nich zlewają się kandydaci z różnych źródeł (L4), także z pamięci.
    if (const auto* ids = one.card.description.get<std::map<std::string, std::string>>(Trait::ids);
        ids != nullptr && !ids->empty()) {
        Object listed;

        for (const auto& [key, value] : *ids) listed.push_back({key, Value{value}});

        made.push_back({"ids", Value{std::move(listed)}});
    }

    return Value{std::move(made)};
}

std::optional<Kind> kind_of(std::string_view named) {
    for (int at = 0; at <= static_cast<int>(Kind::cycle); ++at) {
        const auto one = static_cast<Kind>(at);

        if (nature(one).name == named) return one;
    }

    return std::nullopt;
}

std::optional<Candidate> read(const Value& one) {
    const std::string* source = text_of(one, "source");
    const std::string* id = text_of(one, "id");
    const std::string* title = text_of(one, "title");
    const std::string* kind = text_of(one, "kind");

    if (source == nullptr || id == nullptr || title == nullptr || kind == nullptr) return std::nullopt;

    const std::optional<Kind> known = kind_of(*kind);

    if (!known) return std::nullopt;

    Candidate made;

    made.source = *source;
    made.id = *id;
    made.card.identity.kind = *known;
    made.card.identity.title = *title;

    if (const std::optional<std::int64_t> year = number_of(one, "year")) made.card.identity.years.from = static_cast<int>(*year);

    if (const std::string* original = text_of(one, "original")) made.card.description.set(Trait::original, *original);

    if (const std::string* poster = text_of(one, "poster")) made.poster = *poster;

    if (const Value* ids = talcite::json::member(one, "ids"); ids != nullptr && ids->object() != nullptr) {
        std::map<std::string, std::string> listed;

        for (const talcite::json::Member& each : *ids->object())
            if (const std::string* value = each.value.string()) listed.emplace(each.name, *value);

        if (!listed.empty()) made.card.description.set(Trait::ids, std::move(listed));
    }

    return made;
}

// Pamięć z dysku. Brak pliku, plik zepsuty albo z innej wersji to pamięć pusta: to tylko skrót przed
// siecią, a pytanie od nowa niczego nie psuje. Wpis, którego nie da się przeczytać, wypada sam.
Memory recalled(const stdfs::path& root, const codecs::Json& codec) {
    Memory made;

    const stdfs::path where = root / den / file;

    std::error_code why;

    if (!stdfs::is_regular_file(where, why)) return made;

    Value all;

    try {
        all = codec.decoded(slurped(where));
    } catch (const std::exception&) {
        return made;
    }

    if (number_of(all, "version") != version) return made;

    const Value* entries = talcite::json::member(all, "entries");

    if (entries == nullptr || entries->object() == nullptr) return made;

    for (const talcite::json::Member& one : *entries->object()) {
        const std::optional<std::int64_t> size = number_of(one.value, "size");
        const std::optional<std::int64_t> changed = number_of(one.value, "written");
        const Value* listed = talcite::json::member(one.value, "candidates");

        if (!size || !changed || listed == nullptr || listed->array() == nullptr) continue;

        Remembered kept;

        kept.stamp = Stamp{*size, *changed};
        kept.asked = number_of(one.value, "asked").value_or(0);

        for (const Value& each : *listed->array())
            if (std::optional<Candidate> candidate = read(each)) kept.candidates.push_back(std::move(*candidate));

        if (const std::string* chosen = text_of(one.value, "chosen")) kept.chosen = *chosen;

        if (const Value* answered = talcite::json::member(one.value, "answered");
            answered != nullptr && answered->array() != nullptr) {
            std::vector<std::string> named;

            for (const Value& each : *answered->array())
                if (const std::string* source = each.string()) named.push_back(*source);

            kept.answered = std::move(named);
        }

        made.emplace(one.name, std::move(kept));
    }

    return made;
}

talcite::Promise<void> kept(const stdfs::path& root, const Memory& memory, const codecs::Json& codec) {
    Object entries;

    for (const auto& [name, one] : memory) {
        Array candidates;

        for (const Candidate& each : one.candidates) candidates.push_back(written(each));

        Object entry{{"size", Value{one.stamp.size}},
                     {"written", Value{one.stamp.written}},
                     {"asked", Value{one.asked}},
                     {"candidates", Value{std::move(candidates)}}};

        if (one.chosen) entry.push_back({"chosen", Value{*one.chosen}});

        if (one.answered) {
            Array named;

            for (const std::string& each : *one.answered) named.emplace_back(each);

            entry.push_back({"answered", Value{std::move(named)}});
        }

        entries.push_back({name, Value{std::move(entry)}});
    }

    // Odmowa zapisu (np. napis, którego JSON nie przyjmie) jest odmową obietnicy, a nie wyjątkiem
    // rzuconym, zanim obietnica powstała — wołający zbierają ją przez `all_settled` i plan idzie dalej.
    talcite::Bytes made;

    try {
        made = codec.encoded(Value{Object{{"version", Value{version}}, {"entries", Value{std::move(entries)}}}});
    } catch (...) {
        return talcite::Promise<void>{[why = std::current_exception()](auto, auto reject) { reject(why); }};
    }

    made.push_back(std::byte{'\n'});

    const Rewrite one{root / den / file, Rewrite::Way::automatic};

    return one.open()
        .then([one, made = std::move(made)] { return one.write(made); })
        .then([one] { return one.seal(); })
        .fail([one](const std::exception&) { one.drop(); });
}

// Kandydat z pamięci, za którym człowiek już raz poszedł — o ile źródło nadal go oddaje.
std::optional<std::size_t> confirmed_in(const std::vector<Ranked>& ranked, const std::optional<std::string>& chosen) {
    if (!chosen) return std::nullopt;

    for (std::size_t at = 0; at < ranked.size(); ++at) {
        const Candidate& one = ranked[at].candidate;

        if (keyed(one) == *chosen || std::find(one.also.begin(), one.also.end(), *chosen) != one.also.end()) return at;
    }

    return std::nullopt;
}

// Źródła z bieżącego szukania, w kolejności z ustawień — ta kolejność prowadzi przy zlewaniu.
std::vector<std::string> ordered(const Search& search) {
    std::vector<std::string> made;

    for (const talcite::Seam<Source>& one : search.sources) made.emplace_back(one.provider().id());

    return made;
}

// Odpowiedź z pamięci **tylko od źródeł, które dziś wolno pytać** (L4): kto wyłączył źródło w opcjach,
// nie dostaje jego kandydatów, choćby leżeli w `.twa/matches.json`. Kandydat wybrany przez człowieka
// zostaje — to jego decyzja, nie odpowiedź źródła. Wpis w pliku zostaje cały, więc włączone z powrotem
// źródło wraca bez pytania sieci.
std::vector<Candidate> allowed(const std::vector<Candidate>& remembered, const std::vector<std::string>& order,
                               const std::optional<std::string>& chosen) {
    std::vector<Candidate> made;

    for (const Candidate& one : remembered)
        if (std::find(order.begin(), order.end(), one.source) != order.end() || (chosen && keyed(one) == *chosen))
            made.push_back(one);

    return made;
}

// **Stan jednego dopasowania.** Pozycje do zapytania ustawiają się w kolejce (`wanted`), a kilka
// pomp (`lanes`) bierze z niej po jednej; każda trzyma tylko swoją bieżącą obietnicę, jak pompa
// wykonania. Wynik pozycji ląduje w jej własnym miejscu (`found`), więc pompy nie dzielą danych poza
// kłopotami ze źródłami i licznikiem — te stoją pod zamkiem albo są atomowe.
struct Hunt {
    Plan plan;
    Search search;
    codecs::Json codec;
    std::shared_ptr<Tally> tally;

    Memory memory;
    std::int64_t now = 0;
    std::vector<std::string> order;

    std::vector<std::size_t> wanted;
    std::vector<std::optional<Stamp>> stamps;
    std::vector<std::vector<Candidate>> found;
    // Na pozycję: źródła, które odpowiedziały wcześniej (z pamięci, nie pytamy ich), i te, które
    // odpowiedziały w tym przebiegu. Każdą pozycję prowadzi jedna pompa naraz, więc bez zamka.
    std::vector<std::vector<std::string>> skipped;
    std::vector<std::vector<std::string>> answered;
    // Bajt, nie bit: `std::vector<bool>` pakuje znaczniki po kilka w jedno słowo, a pompy piszą je
    // naraz — każda swój, ale w tym samym słowie. TSan to złapał.
    std::vector<std::uint8_t> asked;

    std::atomic<std::size_t> next{0};
    std::atomic<std::size_t> running{0};

    std::mutex guard;
    std::vector<bool> closed;

    std::vector<std::optional<talcite::Promise<void>>> flights;
    std::optional<talcite::Promise<void>> ending;

    talcite::Promise<Plan>::Resolve resolve;
    std::optional<talcite::Reject> reject;
};

using Held = std::shared_ptr<Hunt>;
using Weak = std::weak_ptr<Hunt>;

talcite::Promise<void> done() {
    return talcite::Promise<void>{[](auto resolve, auto) { resolve(); }};
}

// Kłopot ze źródłem: raz na parę źródło–powód. Brak klucza i klucz odrzucony zamykają źródło do końca
// przebiegu — każde następne pytanie skończyłoby się tak samo.
void troubled(Hunt& hunt, std::size_t source, const std::exception& why) {
    const auto* trouble = dynamic_cast<const SourceTrouble*>(&why);

    const SourceTrouble::Why cause = trouble != nullptr ? trouble->why() : SourceTrouble::Why::broken;

    const std::lock_guard<std::mutex> held{hunt.guard};

    if (cause != SourceTrouble::Why::broken) hunt.closed[source] = true;

    hindered(hunt.plan, std::string{hunt.search.sources[source].provider().name()}, why);
}

// Źródła po kolei dla jednej pozycji; kandydaci z wszystkich idą do jednej listy.
talcite::Promise<void> asked_from(const Held& hunt, std::size_t slot, std::size_t source) {
    if (source >= hunt->search.sources.size()) return done();

    const Placement& one = hunt->plan.placements[hunt->wanted[slot]];
    const Identity& identity = one.recognition->identity;

    bool open = false;

    {
        const std::lock_guard<std::mutex> held{hunt->guard};

        open = !hunt->closed[source];
    }

    Source& from = hunt->search.sources[source].provider();

    const std::vector<std::string>& before = hunt->skipped[slot];
    const bool known = std::find(before.begin(), before.end(), from.id()) != before.end();

    if (!open || known || !from.suits(identity.kind)) return asked_from(hunt, slot, source + 1);

    const Weak weak = hunt;

    talcite::Promise<void> tried = from.seek(identity, hunt->search.tongue)
                                       .then([weak, slot, named = std::string{from.id()}](std::vector<Candidate> got) {
                                           if (const Held held = weak.lock()) {
                                               for (Candidate& each : got) held->found[slot].push_back(std::move(each));

                                               held->answered[slot].push_back(named);
                                           }
                                       })
                                       .fail([weak, source](const std::exception& why) {
                                           if (const Held held = weak.lock()) troubled(*held, source, why);
                                       });

    // **Kolejność to pierwszeństwo** (L4): gdy zebrani dotąd kandydaci, zlani w utwory, już
    // rozstrzygają, dalszych źródeł nie pytamy. Każde źródło dopisuje do `found` tylko tej pozycji, a tę
    // pozycję prowadzi jedna pompa naraz, więc czytamy bez zamka.
    return talcite::Promise<void>::all_settled(std::move(tried)).then([weak, slot, source] {
        const Held held = weak.lock();

        if (!held) return done();

        const Placement& at = held->plan.placements[held->wanted[slot]];

        if (decisive(ranked(*at.recognition, merged(held->found[slot], held->order)))) return done();

        return asked_from(held, slot, source + 1);
    });
}

void finished(const Held& hunt);

// Wpis pamięci po przebiegu, który pytał źródła: kandydaci tego przebiegu (z tym, co pamięć już
// dała), a do tego kandydaci źródeł dziś wyłączonych ze zgodnego wpisu — wrócą, gdy człowiek źródło
// włączy. Odpowiedziały te, które odpowiedziały dawniej (`skipped`, wzięte z tego samego wpisu), i te,
// które odpowiedziały teraz.
Remembered renewed(const Hunt& hunt, std::size_t slot, const std::optional<std::string>& chosen) {
    Remembered made{*hunt.stamps[slot], hunt.now, hunt.found[slot], chosen, std::nullopt};

    std::vector<std::string> answered = hunt.skipped[slot];

    const auto was = hunt.memory.find(spelled(hunt.plan.placements[hunt.wanted[slot]].from));

    if (was != hunt.memory.end() && was->second.stamp == *hunt.stamps[slot]) {
        for (const Candidate& one : was->second.candidates) {
            const bool off = std::find(hunt.order.begin(), hunt.order.end(), one.source) == hunt.order.end();
            const bool there = std::any_of(made.candidates.begin(), made.candidates.end(),
                                           [&one](const Candidate& each) { return keyed(each) == keyed(one); });

            if (off && !there) made.candidates.push_back(one);
        }
    }

    for (const std::string& each : hunt.answered[slot])
        if (std::find(answered.begin(), answered.end(), each) == answered.end()) answered.push_back(each);

    made.answered = std::move(answered);

    return made;
}

// Następna pozycja pompy. Pozycja z pamięci nie idzie do sieci, więc pompa bierze kolejne od razu,
// bez obietnicy; do sieci — oddaje obietnicę pytań. Dysku pompa nie dotyka: znaczniki plików są
// policzone na starcie, w puli, bo dalszy ciąg odpowiedzi źródła potrafi przyjść na wątku pętli.
std::optional<talcite::Promise<void>> next(const Held& hunt) {
    for (;;) {
        if (hunt->tally->halted.load()) return std::nullopt;

        const std::size_t slot = hunt->next.fetch_add(1);

        if (slot >= hunt->wanted.size()) return std::nullopt;

        const Placement& one = hunt->plan.placements[hunt->wanted[slot]];

        // Pamięć najpierw: to, co zapamiętane, staje w `found` także wtedy, gdy sieci pytać nie wolno
        // (`offline`, soczewka L4) albo żadne z włączonych źródeł danego rodzaju nie zna — takie pozycje
        // kończy dopiero warunek niżej. Odpowiedź, z której po odsianiu wyłączonych źródeł nic nie
        // zostało, nie jest odpowiedzią — pytamy tych, które wolno.
        const auto remembered = hunt->memory.find(spelled(one.from));

        const Kind kind = one.recognition->identity.kind;

        if (remembered != hunt->memory.end() && hunt->stamps[slot] && remembered->second.stamp == *hunt->stamps[slot]) {
            const Remembered& was = remembered->second;

            hunt->found[slot] = allowed(was.candidates, hunt->order, was.chosen);
            hunt->skipped[slot] = was.answered ? *was.answered : hunt->order;

            // Pamięć wystarcza, gdy już rozstrzyga albo gdy odpowiedziały wszystkie włączone źródła,
            // które ten rodzaj znają — inaczej dopytujemy tylko te, których w niej brak.
            const bool whole = std::all_of(hunt->search.sources.begin(), hunt->search.sources.end(),
                                           [&](const talcite::Seam<Source>& each) {
                                               return !each.provider().suits(kind) ||
                                                      std::find(hunt->skipped[slot].begin(), hunt->skipped[slot].end(),
                                                                each.provider().id()) != hunt->skipped[slot].end();
                                           });

            const bool decided = decisive(ranked(*one.recognition, merged(hunt->found[slot], hunt->order)));

            if (whole || decided) {
                hunt->tally->done.fetch_add(1);

                continue;
            }
        }

        // Rodzaj, którego żadne źródło nie zna (serial przed L9b), nie pyta nikogo — i nie zostawia
        // w pamięci pustej odpowiedzi, która przesłoniłaby źródło dodane później. Bez sieci nie pyta nikt.

        if (hunt->search.offline ||
            std::none_of(hunt->search.sources.begin(), hunt->search.sources.end(),
                         [kind](const talcite::Seam<Source>& each) { return each.provider().suits(kind); })) {
            hunt->tally->done.fetch_add(1);

            continue;
        }

        hunt->asked[slot] = 1;

        const std::shared_ptr<Tally> tally = hunt->tally;

        return asked_from(hunt, slot, 0).then([tally] { tally->done.fetch_add(1); });
    }
}

void pumped(const Held& hunt, std::size_t lane) {
    std::optional<talcite::Promise<void>> unit = next(hunt);

    if (!unit) {
        if (hunt->running.fetch_sub(1) == 1) finished(hunt);

        return;
    }

    const Weak weak = hunt;

    hunt->flights[lane] = unit->then([weak, lane] {
                                  if (const Held held = weak.lock()) pumped(held, lane);
                              })
                              .fail([weak](const std::exception& why) {
                                  if (const Held held = weak.lock()) (*held->reject)(why.what());
                              });

    hunt->flights[lane]->start();
}

// Koniec przebiegu, na puli: ocena, wybór, nowe miejsca, kolizje całego planu i pamięć. Pozycje,
// do których przerwanie nie dopuściło, zostają, jakie były.
void finished(const Held& hunt) {
    const Weak weak = hunt;

    hunt->ending = talcite::Promise<bool>{[weak](auto resolve, auto) {
                       const Held held = weak.lock();

                       if (!held) return;

                       Hunt& one = *held;
                       const stdfs::path root = one.plan.library.root;
                       const bool remembering = one.plan.cause != Cause::drop;

                       bool changed = false;

                       for (std::size_t slot = 0; slot < one.wanted.size(); ++slot) {
                           if (slot >= one.next.load()) break;

                           Placement& placement = one.plan.placements[one.wanted[slot]];
                           const std::string name = spelled(placement.from);

                           std::optional<std::string> remembered;

                           if (const auto was = one.memory.find(name); was != one.memory.end())
                               remembered = was->second.chosen;

                           // Przebieg z kłopotem ze źródłem nie zapisuje odpowiedzi: pusta lista po
                           // braku klucza zostałaby w pamięci i po wpisaniu klucza nikt by nie zapytał.
                           if (remembering && one.plan.hitches.empty() && one.asked[slot] != 0 && one.stamps[slot]) {
                               one.memory[name] = renewed(one, slot, remembered);
                               changed = true;
                           }

                           std::vector<Ranked> sorted =
                               ranked(*placement.recognition, merged(one.found[slot], one.order));

                           if (sorted.size() > one.search.most) sorted.resize(one.search.most);

                           placement.candidates = std::move(sorted);
                           placement.chosen.reset();
                           placement.confirmed = false;

                           if (const std::optional<std::size_t> kept = confirmed_in(placement.candidates, remembered)) {
                               placement.chosen = kept;
                               placement.confirmed = true;
                           } else if (remembered && remembered->empty()) {
                               // „Żaden z nich" — człowiek już raz odrzucił kandydatów, więc program
                               // nie wybiera za niego, choćby któryś rozstrzygał.
                               placement.confirmed = true;
                           } else if (decisive(placement.candidates)) {
                               placement.chosen = 0;
                           }

                           if (placement.chosen) placement = redrawn(one.plan.library, std::move(placement));
                       }

                       // Wpisy dla ścieżek, których w planie już nie ma, schodzą — ale nie bez sieci:
                       // soczewka (L4) tylko patrzy i dysku nie rusza.
                       std::map<std::string, bool> present;

                       for (const Placement& each : one.plan.placements) present[spelled(each.from)] = true;

                       for (auto at = one.memory.begin(); !one.search.offline && at != one.memory.end();) {
                           if (present.contains(at->first)) {
                               ++at;
                           } else {
                               at = one.memory.erase(at);
                               changed = true;
                           }
                       }

                       settle(one.plan.library, one.plan);

                       resolve(changed);
                   }}
                       .then([weak](bool changed) {
                           const Held held = weak.lock();

                           if (!held || !changed) return done();

                           const stdfs::path root = held->plan.library.root;

                           std::error_code why;

                           stdfs::create_directories(root / den, why);

                           // Pamięć, której nie da się zapisać, nie psuje planu — następny przebieg
                           // zapyta sieci.
                           return talcite::Promise<void>::all_settled(kept(root, held->memory, held->codec));
                       })
                       .then([weak]() -> talcite::Promise<void> {
                           const Held held = weak.lock();

                           if (!held) return done();

                           // Serial za kandydatem bierze jeszcze ze źródła lata i tytuły odcinków (L9b).
                           return aired(std::move(held->plan), held->search, held->codec, held->tally).then([weak](Plan made) {
                               if (const Held again = weak.lock()) again->resolve(std::move(made));
                           });
                       })
                       // Kłopot gdziekolwiek na końcu przebiegu to odmowa dopasowania, a nie obietnica,
                       // która nigdy się nie rozstrzyga — wcześniej zapis pamięci, który rzucił, zostawiał
                       // okno planu w nieskończonym czekaniu.
                       .fail([weak](const std::exception& why) {
                           if (const Held held = weak.lock()) (*held->reject)(why.what());
                       });

    hunt->ending->start();
}

}

// **Dopasowanie** pozycji „do potwierdzenia": pamięć, a bez niej źródła, najwyżej `lanes` pozycji naraz.
// Postęp i przerwanie idą przez `Tally`, jak przy wykonaniu. Kłopot ze źródłem nie przerywa planu —
// staje w `hitches`, a pozycje zostają na rozpoznaniu lokalnym.
talcite::Promise<Plan> matched(Plan plan, Search search, codecs::Json codec, std::shared_ptr<Tally> tally) {
    auto hunt = std::make_shared<Hunt>();

    hunt->plan = std::move(plan);
    hunt->search = std::move(search);
    hunt->codec = std::move(codec);
    hunt->tally = tally ? std::move(tally) : std::make_shared<Tally>();
    hunt->now = seconds(std::chrono::system_clock::now());
    hunt->order = ordered(hunt->search);

    for (std::size_t at = 0; at < hunt->plan.placements.size(); ++at) {
        const Placement& one = hunt->plan.placements[at];

        if (one.standing == Standing::doubtful && one.recognition) hunt->wanted.push_back(at);
    }

    hunt->stamps.resize(hunt->wanted.size());
    hunt->found.resize(hunt->wanted.size());
    hunt->skipped.resize(hunt->wanted.size());
    hunt->answered.resize(hunt->wanted.size());
    hunt->asked.resize(hunt->wanted.size(), 0);
    hunt->closed.resize(hunt->search.sources.size(), false);
    hunt->flights.resize(lanes);
    hunt->tally->whole.store(hunt->wanted.size());

    return talcite::Promise<Plan>{[hunt](auto resolve, auto reject) {
        hunt->resolve = std::move(resolve);
        hunt->reject.emplace(std::move(reject));
        // Wrzucenie (L8) nie ma pamięci: jego pozycje leżą poza biblioteką, a pamięć zna pozycje po
        // ich ścieżkach w bibliotece — i zdjęłaby wpisy wszystkich, których w planie wrzucenia nie ma.
        if (hunt->plan.cause != Cause::drop) hunt->memory = recalled(hunt->plan.library.root, hunt->codec);

        for (std::size_t slot = 0; slot < hunt->wanted.size(); ++slot)
            hunt->stamps[slot] = stamped(hunt->plan.library.root, hunt->plan.placements[hunt->wanted[slot]].from);

        hunt->running.store(lanes);

        for (std::size_t lane = 0; lane < lanes; ++lane) pumped(hunt, lane);
    }};
}

// **Wybór człowieka**: kandydat, za którym pozycja idzie, albo „żaden z nich" — pozycja wraca do
// rozpoznania lokalnego, a znacznik mówi, że to też decyzja człowieka, i następne dopasowanie jej nie
// zmieni. Miejsce, kroki i kolizje całego planu liczą się od nowa — kolizje pytają dysk, więc na puli.
talcite::Promise<Plan> chosen(Plan plan, std::size_t placement, std::optional<std::size_t> candidate) {
    return talcite::Promise<Plan>{[plan = std::move(plan), placement, candidate](auto resolve, auto) mutable {
        if (placement >= plan.placements.size()) throw std::out_of_range{"There is no such placement in the plan."};

        Placement& one = plan.placements[placement];

        if (candidate && *candidate >= one.candidates.size())
            throw std::out_of_range{"There is no such candidate for the placement."};

        one.chosen = candidate;
        one.confirmed = true;
        one = redrawn(plan.library, std::move(one));

        settle(plan.library, plan);

        resolve(std::move(plan));
    }};
}

// **Wybory człowieka do pamięci.** Pozycja, za której kandydatem poszedł człowiek, zapisuje go przy
// swoim wpisie jako „źródło:numer", a „żaden z nich" — jako pusty wybór; wpis bierze przy tym
// kandydatów pozycji, bo po szukaniu ręcznym to już inna lista niż ta z sieci (a gdy wpisu nie było —
// zakłada go). Pozycja bez decyzji człowieka wybór zdejmuje. Reszta pamięci zostaje.
talcite::Promise<void> memorized(const Plan& plan, codecs::Json codec) {
    const stdfs::path root = plan.library.root;

    return talcite::Promise<std::optional<Memory>>{[plan, codec, root](auto resolve, auto) {
               Memory memory = recalled(root, codec);

               bool changed = false;

               for (const Placement& one : plan.placements) {
                   const std::string name = spelled(one.from);

                   std::optional<std::string> wanted;

                   if (one.confirmed)
                       wanted = one.chosen && *one.chosen < one.candidates.size()
                                    ? keyed(one.candidates[*one.chosen].candidate)
                                    : std::string{};

                   auto at = memory.find(name);

                   if (at == memory.end()) {
                       if (!wanted) continue;

                       const std::optional<Stamp> stamp = stamped(root, one.from);

                       if (!stamp) continue;

                       Remembered fresh;

                       fresh.stamp = *stamp;
                       fresh.asked = seconds(std::chrono::system_clock::now());

                       for (const Ranked& each : one.candidates) fresh.candidates.push_back(each.candidate);

                       at = memory.emplace(name, std::move(fresh)).first;
                   }

                   if (at->second.chosen != wanted) {
                       at->second.chosen = wanted;
                       changed = true;
                   }

                   if (!wanted) continue;

                   std::vector<Candidate> listed;

                   for (const Ranked& each : one.candidates) listed.push_back(each.candidate);

                   if (at->second.candidates != listed) {
                       at->second.candidates = std::move(listed);
                       changed = true;
                   }
               }

               resolve(changed ? std::optional<Memory>{std::move(memory)} : std::nullopt);
           }}
        .then([root, codec](const std::optional<Memory>& memory) {
            if (!memory) return done();

            std::error_code why;

            stdfs::create_directories(root / den, why);

            return kept(root, *memory, codec);
        });
}

// **Szukanie ręczne**: wszystkie źródła, które znają rodzaj, naraz; kandydaci do jednej listy, oceniani
// względem tego, czego szuka człowiek, i przycięci do `most`. Źródło, które odmówi, nie psuje wyniku
// innych; gdy nie odpowie żadne, a któreś odmówiło — obietnica niesie odmowę, żeby okno powiedziało,
// czemu nic nie ma: odmowę klucza przed zepsutą rozmową.
talcite::Promise<std::vector<Ranked>> sought(Search search, Identity wanted) {
    struct Gathered {
        std::mutex guard;
        std::vector<std::vector<Candidate>> found;
        std::exception_ptr trouble;
        bool keyed = false;
        bool answered = false;
    };

    const auto gathered = std::make_shared<Gathered>();

    std::vector<talcite::Promise<void>> asked;

    for (const talcite::Seam<Source>& one : search.sources) {
        if (!one.provider().suits(wanted.kind)) continue;

        const std::size_t slot = asked.size();

        gathered->found.emplace_back();

        asked.push_back(guarded<std::vector<Candidate>>([&one, &wanted, &search] {
                            return one.provider().seek(wanted, search.tongue);
                        })
                            .then([gathered, slot](std::vector<Candidate> got) {
                                const std::lock_guard<std::mutex> held{gathered->guard};

                                gathered->found[slot] = std::move(got);
                                gathered->answered = true;
                            })
                            .fail([gathered](const std::exception& why) {
                                const std::lock_guard<std::mutex> held{gathered->guard};

                                const auto* trouble = dynamic_cast<const SourceTrouble*>(&why);
                                const SourceTrouble::Why cause = trouble != nullptr ? trouble->why() : SourceTrouble::Why::broken;

                                // Klucz (brak albo odrzucony) mówi człowiekowi więcej niż zepsuta
                                // rozmowa, bo ma co z nim zrobić — gdy już jest, zostaje; inaczej
                                // wchodzi ostatnia odmowa.
                                if (gathered->keyed) return;

                                gathered->keyed = cause != SourceTrouble::Why::broken;
                                // Uścisk TLS z powodem zostaje sobą — okno powie, czemu serwer nie odpowiedział.
                                const talcite::net::TlsTrouble* tls = insecure(why);

                                gathered->trouble = trouble != nullptr ? std::make_exception_ptr(*trouble)
                                                    : tls != nullptr   ? std::make_exception_ptr(*tls)
                                                                       : std::make_exception_ptr(SourceTrouble{cause, why.what()});
                            }));
    }

    return talcite::Promise<void>::all_settled(std::move(asked))
        .then([gathered, wanted, most = search.most, order = ordered(search)]() -> std::vector<Ranked> {
            const std::lock_guard<std::mutex> held{gathered->guard};

            if (!gathered->answered && gathered->trouble) std::rethrow_exception(gathered->trouble);

            std::vector<Candidate> all;

            for (std::vector<Candidate>& some : gathered->found)
                for (Candidate& one : some) all.push_back(std::move(one));

            Recognition ours;

            ours.identity = wanted;

            std::vector<Ranked> made = ranked(ours, merged(std::move(all), order));

            if (made.size() > most) made.resize(most);

            return made;
        });
}

// **Szczegóły kandydata, złożone z kilku źródeł.** Najpierw źródło prowadzące — jego odmowa to odmowa
// szczegółów. Potem, naraz, każde inne włączone źródło, które kandydata zna: wchłonięte przy zlewaniu
// (`also`) podaje swoje szczegóły, a takie, które kartę rozpoznaje po identyfikatorach (`knows`),
// dokłada, co wie (`added`). Składamy w kolejności z ustawień (`completed`), więc wynik nie zależy od
// tego, kto odpowie pierwszy, a wcześniejsze źródło wygrywa z późniejszym. Odmowa źródła dopełniającego
// niczego nie psuje: karta zostaje z tym, co przyszło. Kto po identyfikatorze dołożył coś, czego karta
// jeszcze nie miała, staje w `filled` — do „Źródła:" przy podpowiedzi.
talcite::Promise<Candidate> detailed(Search search, Candidate one) {
    const auto leader = std::find_if(search.sources.begin(), search.sources.end(),
                                     [&one](const talcite::Seam<Source>& each) { return each.provider().id() == one.source; });

    if (leader == search.sources.end())
        return talcite::Promise<Candidate>{[](auto, auto reject) {
            reject(std::make_exception_ptr(std::runtime_error{"There is no source for the candidate."}));
        }};

    const talcite::Seam<Source> first = *leader;

    return guarded<Card>([&first, &one, &search] { return first.provider().detail(one, search.tongue); })
        .then([search, one](Card card) -> talcite::Promise<Candidate> {
            struct Heard {
                std::mutex guard;
                std::vector<std::optional<Card>> got;
                std::vector<bool> adding;
            };

            const auto heard = std::make_shared<Heard>();

            heard->got.resize(search.sources.size());
            heard->adding.resize(search.sources.size());

            std::vector<talcite::Promise<void>> asked;

            for (std::size_t at = 0; at < search.sources.size(); ++at) {
                const talcite::Seam<Source>& each = search.sources[at];
                const std::string id{each.provider().id()};

                if (id == one.source) continue;

                const auto absorbed = std::find_if(one.also.begin(), one.also.end(),
                                                   [&id](const std::string& key) { return key.starts_with(id + ":"); });

                const auto kept = [heard, at](Card got) {
                    const std::lock_guard<std::mutex> held{heard->guard};

                    heard->got[at] = std::move(got);
                };

                if (absorbed != one.also.end()) {
                    Candidate theirs{one.card, id, absorbed->substr(id.size() + 1), {}, {}, {}, {}};

                    asked.push_back(guarded<Card>([&each, &theirs, &search] { return each.provider().detail(theirs, search.tongue); })
                                        .then(kept));
                } else if (each.provider().knows(card)) {
                    heard->adding[at] = true;

                    asked.push_back(guarded<Description>([&each, &card, &search] { return each.provider().added(card, search.tongue); })
                                        .then([kept](Description told) {
                                            Card made;

                                            made.description = std::move(told);

                                            kept(std::move(made));
                                        }));
                }
            }

            return talcite::Promise<void>::all_settled(std::move(asked)).then([heard, search, one, card = std::move(card)]() mutable {
                const std::lock_guard<std::mutex> held{heard->guard};

                Candidate made = one;

                made.card = std::move(card);

                for (std::size_t at = 0; at < heard->got.size(); ++at) {
                    if (!heard->got[at]) continue;

                    const Card before = made.card;

                    completed(made.card, *heard->got[at]);

                    if (heard->adding[at] && made.card != before) made.filled.emplace_back(search.sources[at].provider().id());
                }

                return made;
            });
        });
}

// **Skąd podpowiedź**: źródło prowadzące, wchłonięte przy zlewaniu i te, które dopełniły kartę, każde
// raz, w tej kolejności, z adresem wpisu, jeśli źródło go zna. Źródło spoza bieżącej listy wypada —
// nie ma kogo zapytać o adres.
std::vector<Origin> origins(const Search& search, const Candidate& one) {
    std::vector<std::string> named{one.source};

    for (const std::string& key : one.also) named.push_back(key.substr(0, key.find(':')));

    for (const std::string& id : one.filled) named.push_back(id);

    std::vector<Origin> made;

    for (const std::string& id : named) {
        if (std::any_of(made.begin(), made.end(), [&id](const Origin& each) { return each.source == id; })) continue;

        for (const talcite::Seam<Source>& each : search.sources)
            if (each.provider().id() == id) made.push_back(Origin{id, each.provider().address(one.card)});
    }

    return made;
}

}
