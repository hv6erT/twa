#include "twa/plan.hpp"

#include <cstddef>
#include <cstdint>
#include <exception>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "twa/nfo.hpp"
#include "twa/rewrite.hpp"

#include "den.hpp"
#include "serials.hpp"
#include "text.hpp"

// **Wykonanie planu i cofnięcie wpisu.** Wykonanie idzie przez obietnice `talcite::fs`, bo tam
// przeniesienie nie nadpisuje niepodzielnie; wprost na dysk zagląda tylko po odmowie, żeby nazwać jej
// powód, i przy cofaniu, które liczy plan względem dzisiejszego dysku. Wszystko biegnie w puli.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

talcite::Promise<void> done() {
    return talcite::Promise<void>{[](auto resolve, auto) { resolve(); }};
}

// **Stan jednego wykonania i jego pompa.** Kroków jest tyle, ile plan ma — przy tysiącu filmów kilka
// tysięcy — więc nie składamy z nich jednego łańcucha obietnic: łańcuch trzyma całą swoją historię
// do końca. Zamiast tego pompa: każdy krok to osobna obietnica, którą uruchamia ciąg dalszy
// poprzedniej. Trzymamy tylko bieżącą (`flight`; obserwatorzy w bilecie są słabi, upuszczona
// obietnica urwałaby wykonanie) — następna zastępuje ją w ciągu dalszym, a ogniwo, które właśnie
// biegnie, trzyma przy życiu samo budzenie. Obietnice wskazują stan słabo — inaczej stan i jego
// obietnica trzymałyby się nawzajem bez końca. Stan żyje, dopóki żyje obietnica oddana wołającemu;
// upuszczona zatrzymuje pompę po bieżącym kroku. Kroki biegną jeden po drugim, więc stan ma naraz
// jednego użytkownika.
struct Run {
    Run(History given, Plan wanted, std::shared_ptr<Tally> counted, codecs::Xml xml)
        : history(std::move(given)), plan(std::move(wanted)), tally(std::move(counted)), codec(std::move(xml)) {}

    History history;
    Plan plan;
    std::shared_ptr<Tally> tally;
    codecs::Xml codec;
    Entry entry;

    std::size_t placement = 0;
    std::size_t step = 0;
    bool begun = false;
    bool opened = false;
    bool broken = false;
    bool swept = false;

    std::optional<talcite::Promise<void>> flight;
    talcite::Promise<void>::Resolve resolve;
    std::optional<talcite::Reject> reject;

    [[nodiscard]] stdfs::path at(const stdfs::path& relative) const { return history.root() / relative; }

    void missed(const stdfs::path& where, Amiss why) {
        entry.missed.push_back(Missed{where, why});
        broken = true;
    }
};

using Ran = std::shared_ptr<Run>;
using Weak = std::weak_ptr<Run>;

// Powód odmowy, nazwany po fakcie: źródła nie ma — `gone`; cel stoi — `taken`; inaczej system
// odmówił z własnego powodu — `refused`.
Amiss why_not(const stdfs::path& from, const stdfs::path& to) {
    std::error_code why;

    if (!stdfs::exists(stdfs::symlink_status(from, why))) return Amiss::gone;

    if (stdfs::exists(stdfs::symlink_status(to, why))) return Amiss::taken;

    return Amiss::refused;
}

// Przeniesienie jako krok, który nie odrzuca nigdy: udane staje we wpisie jako `step`, nieudane —
// jako pominięte pod `noted`, a pozycja staje.
talcite::Promise<void> shifted(const Ran& run, const stdfs::path& from, const stdfs::path& to, const Step& step,
                               const stdfs::path& noted) {
    const Weak weak = run;
    const auto failed = std::make_shared<bool>(false);

    talcite::Promise<void> tried = talcite::fs::rename(run->at(from), to)
                                       .then([weak, step] {
                                           if (const Ran held = weak.lock()) held->entry.steps.push_back(step);
                                       })
                                       .fail([failed](const std::exception&) { *failed = true; });

    return talcite::Promise<void>::all_settled(std::move(tried)).then([weak, failed, from, to, noted] {
        return talcite::Promise<void>{[weak, failed, from, to, noted](auto resolve, auto) {
            if (const Ran held = weak.lock(); held && *failed) held->missed(noted, why_not(held->at(from), to));

            resolve();
        }};
    });
}

// Katalog, który już stoi, nie trafia do wpisu — cofnięcie wyrzuciłoby cudzy katalog. To, co stoi
// w tym miejscu, a katalogiem nie jest, zajmuje cel.
talcite::Promise<void> made(const Ran& run, const Made& step) {
    const Weak weak = run;
    const stdfs::path where = run->at(step.at);

    return talcite::Promise<int>{[where](auto resolve, auto) {
               std::error_code why;

               const stdfs::file_status told = stdfs::symlink_status(where, why);

               resolve(stdfs::exists(told) ? (stdfs::is_directory(told) ? 1 : 2) : 0);
           }}
        .then([weak, step, where](int stood) -> talcite::Promise<void> {
            const Ran held = weak.lock();

            if (!held || stood == 1) return done();

            if (stood == 2) {
                held->missed(step.at, Amiss::taken);

                return done();
            }

            const auto failed = std::make_shared<bool>(false);

            talcite::Promise<void> tried = talcite::fs::make_folder(where)
                                               .then([weak, step] {
                                                   if (const Ran again = weak.lock()) again->entry.steps.push_back(step);
                                               })
                                               .fail([failed](const std::exception&) { *failed = true; });

            return talcite::Promise<void>::all_settled(std::move(tried)).then([weak, failed, step] {
                if (const Ran again = weak.lock(); again && *failed) again->missed(step.at, Amiss::refused);
            });
        });
}

// Do kosza wpisu, pod tą samą ścieżką względną. Katalog idzie tylko pusty: `Trashed` katalogu
// w planie powstaje wyłącznie z cofnięcia `Made`, a katalog, w którym coś przybyło, nie jest już tym,
// który twa założyło. Plik (NFO, plakat — L7) idzie zawsze. Pusty katalog, którego miejsce w koszu
// już stoi — bo ten sam wpis włożył tam wcześniej coś z jego środka — po prostu znika: to, co było
// w nim, i tak leży w koszu pod jego nazwą, a wyjęcie katalogu wyjmie je razem z nim.
talcite::Promise<void> trashed(const Ran& run, const Trashed& step) {
    const Weak weak = run;
    const stdfs::path where = run->at(step.from);
    const stdfs::path to = run->history.trash(run->entry, step.from);

    enum class Found : std::uint8_t { crowded, merged, plain };

    return talcite::Promise<Found>{[where, to](auto resolve, auto) {
               std::error_code why;

               const bool folder = stdfs::is_directory(where, why);

               if (folder && !stdfs::is_empty(where, why)) resolve(Found::crowded);
               else if (folder && stdfs::is_directory(to, why)) resolve(Found::merged);
               else resolve(Found::plain);
           }}
        .then([weak, step, to, where](Found found) -> talcite::Promise<void> {
            const Ran held = weak.lock();

            if (!held) return done();

            if (found == Found::crowded) {
                held->missed(step.from, Amiss::taken);

                return done();
            }

            if (found == Found::merged) {
                const auto failed = std::make_shared<bool>(false);

                talcite::Promise<void> tried = talcite::fs::erase(where)
                                                   .then([weak, step] {
                                                       if (const Ran again = weak.lock()) again->entry.steps.push_back(step);
                                                   })
                                                   .fail([failed](const std::exception&) { *failed = true; });

                return talcite::Promise<void>::all_settled(std::move(tried)).then([weak, failed, step] {
                    if (const Ran again = weak.lock(); again && *failed) again->missed(step.from, Amiss::refused);
                });
            }

            return talcite::fs::make_folder(to.parent_path()).then([weak, step, to]() -> talcite::Promise<void> {
                const Ran again = weak.lock();

                if (!again) return done();

                return shifted(again, step.from, to, step, step.from);
            });
        });
}

// **Opis ze źródła, dopisany do NFO.** Karta z `readied` (szczegóły), a bez niej — karta kandydata
// z wyszukiwania. NFO, które już jest, **tylko się uzupełnia**: cechy, które w nim stoją, zostają,
// tytuł i rok też, a identyfikatory łączą się z naszymi. Nadpisuje wyłącznie okno karty, jawnie.
// Poprzednia wersja idzie przed zapisem do `kept/` wpisu — cofnięcie wraca do niej. Plik zapisuje się
// przez `Rewrite`, jak z karty, więc przerwany zapis nie zostawia połowy. NFO, którego nie da się
// przeczytać, zostaje nietknięte, a pozycja staje — NFO bez zmian to nie porażka, tylko brak kroku.
// Bez szwu XML dokumentu nie da się złożyć w bajty, więc krok pada tą samą drogą co zły plik.
// Co z karty dochodzi do NFO: pusto, gdy nic — wtedy pliku nie ruszamy.
std::optional<Card> filled(const Card& card, const Nfo& was) {
    using Ids = std::map<std::string, std::string>;

    Card made;

    made.identity.kind = card.identity.kind;

    bool adds = false;

    if (was.title().empty()) {
        made.identity = card.identity;
        adds = true;
    }

    const Description there = was.description();

    // Cecha, której ten rodzaj w NFO nie nosi (tytuł oryginalny odcinka), nie jest „brakująca" —
    // inaczej każde porządkowanie pisałoby plik od nowa, choć nic by w nim nie przybyło.
    for (const auto& [trait, value] : card.description.all()) {
        if (!has(rule(trait).kinds, card.identity.kind)) continue;

        if (trait == Trait::ids) {
            Ids merged = std::get<Ids>(value);
            const Ids* old = there.get<Ids>(Trait::ids);

            if (old != nullptr)
                for (const auto& [kind, id] : *old) merged[kind] = id;

            adds = adds || old == nullptr || merged != *old;

            made.description.set(trait, std::move(merged));
        } else if (!there.has(trait)) {
            made.description.set(trait, value);
            adds = true;
        }
    }

    if (!adds) return std::nullopt;

    return made;
}

talcite::Promise<void> wrote(const Ran& run, const Wrote& step) {
    const Placement& placement = run->plan.placements[run->placement];

    std::optional<Card> card = placement.described;

    if (!card && placement.chosen && *placement.chosen < placement.candidates.size())
        card = placement.candidates[*placement.chosen].candidate.card;

    if (!card) {
        run->missed(step.at, Amiss::refused);

        return done();
    }

    // Serial (L9b2) ma wiele plików NFO: serialu, sezonów i odcinków. Karty do pliku odnajduje ta
    // sama ścieżka, z której plan postawił krok — plik z kilkoma odcinkami dostaje kartę na każdy.
    std::vector<Card> cards{*card};

    if (episodic(placement) && placement.chosen && *placement.chosen < placement.candidates.size()) {
        const Identity show = adopted(placement.candidates[*placement.chosen].candidate);

        cards.clear();

        for (Caption& one : captions(run->plan.library, placement, show, *card))
            if (one.at == step.at) cards = std::move(one.cards);
    }

    const Weak weak = run;
    const stdfs::path where = run->at(step.at);
    const stdfs::path aside = run->history.kept(run->entry, step.at);
    const codecs::Xml codec = run->codec;
    const Layout layout = run->plan.library.layout;
    const Rewrite rewrite{where, Rewrite::Way::automatic};
    const auto fresh = std::make_shared<bool>(true);
    const auto failed = std::make_shared<bool>(false);

    talcite::Promise<void> tried =
        talcite::fs::exists(where)
            .then([where, fresh](bool there) -> talcite::Promise<talcite::Bytes> {
                *fresh = !there;

                if (there) return talcite::fs::read(where);

                return talcite::Promise<talcite::Bytes>{[](auto resolve, auto) { resolve(talcite::Bytes{}); }};
            })
            .then([codec, layout, cards](talcite::Bytes got) {
                Nfo one{codec};

                if (!got.empty()) one.bytes(got);

                bool added = false;

                for (const Card& each : cards) {
                    if (each.identity.kind == Kind::episode && each.identity.number) one.aim(*each.identity.number);

                    if (const std::optional<Card> adding = filled(each, one)) {
                        one.describe(*adding, layout);

                        added = true;
                    }
                }

                if (!added) return std::pair{got, talcite::Bytes{}};

                return std::pair{got, one.bytes()};
            })
            .then([aside, rewrite, fresh](std::pair<talcite::Bytes, talcite::Bytes> made) -> talcite::Promise<bool> {
                if (made.second.empty()) return talcite::Promise<bool>{[](auto resolve, auto) { resolve(false); }};

                talcite::Promise<void> kept = *fresh ? done()
                                                     : talcite::fs::make_folder(aside.parent_path()).then([aside, was = made.first] {
                                                           return talcite::fs::write(aside, was);
                                                       });

                return kept.then([rewrite] { return rewrite.open(); })
                    .then([rewrite, bytes = made.second] { return rewrite.write(bytes); })
                    .then([rewrite] { return rewrite.seal(); })
                    .then([] { return true; });
            })
            .then([weak, step, fresh](bool written) {
                if (const Ran held = weak.lock(); held && written) held->entry.steps.push_back(Wrote{step.at, *fresh});
            })
            .fail([failed, rewrite](const std::exception&) {
                rewrite.drop();

                *failed = true;
            });

    return talcite::Promise<void>::all_settled(std::move(tried)).then([weak, failed, step] {
        if (const Ran held = weak.lock(); held && *failed) held->missed(step.at, Amiss::refused);
    });
}

// **Przyniesione spoza biblioteki** (L8): kopia (F5) albo przeniesienie (F6) na miejsce z planu, bez
// nadpisywania. Przeniesienie między nośnikami to w talcite kopia i dopiero po niej usunięcie źródła,
// a kopia przerwana w połowie nie zostawia celu — więc porażka nie gubi niczego.
talcite::Promise<void> brought(const Ran& run, const Brought& step) {
    const Weak weak = run;
    const stdfs::path to = run->at(step.at);
    const auto failed = std::make_shared<bool>(false);

    talcite::Promise<void> tried = (step.moved ? talcite::fs::move(step.origin, to, talcite::fs::Conflict::fail)
                                               : talcite::fs::copy(step.origin, to, talcite::fs::Conflict::fail))
                                       .then([weak, step] {
                                           if (const Ran held = weak.lock()) held->entry.steps.push_back(step);
                                       })
                                       .fail([failed](const std::exception&) { *failed = true; });

    return talcite::Promise<void>::all_settled(std::move(tried)).then([weak, failed, step, to] {
        if (const Ran held = weak.lock(); held && *failed) held->missed(step.at, why_not(step.origin, to));
    });
}

talcite::Promise<void> performed(const Ran& run, const Step& step) {
    if (const auto* one = std::get_if<Made>(&step)) return made(run, *one);

    if (const auto* one = std::get_if<Moved>(&step)) return shifted(run, one->from, run->at(one->to), step, one->from);

    if (const auto* one = std::get_if<Trashed>(&step)) return trashed(run, *one);

    if (const auto* one = std::get_if<Wrote>(&step)) return wrote(run, *one);

    if (const auto* one = std::get_if<Brought>(&step)) return brought(run, *one);

    run->missed(std::get<Seen>(step).at, Amiss::refused);

    return done();
}

// Systemowe śmieci, które nie czynią katalogu niepustym: miniatury Windows, ustawienia widoku
// Eksploratora i Findera. Jadą do kosza razem z katalogiem.
bool litter(const std::string& low) { return low == "thumbs.db" || low == "desktop.ini" || low == ".ds_store"; }

// Jeden katalog po pozycji: do kosza, gdy nie zostało w nim nic poza śmieciami — najpierw one, potem on.
talcite::Promise<void> cleared(const Ran& run, const stdfs::path& folder) {
    const Weak weak = run;
    const stdfs::path where = run->at(folder);

    return talcite::Promise<std::optional<std::vector<stdfs::path>>>{[where, folder](auto resolve, auto) {
               // Katalogu, którego już nie ma (wyjechał albo poszedł do kosza z poprzednim), nie da się
               // przeczytać — to też nie jest katalog do kosza.
               std::error_code why;
               std::vector<stdfs::path> junk;

               for (const stdfs::directory_entry& one : stdfs::directory_iterator{where, why}) {
                   if (!litter(lowered(talcite::fs::to_string(one.path().filename())))) {
                       resolve(std::nullopt);

                       return;
                   }

                   junk.push_back(folder / one.path().filename());
               }

               resolve(why ? std::nullopt : std::optional{std::move(junk)});
           }}
        .then([weak, folder](const std::optional<std::vector<stdfs::path>>& junk) -> talcite::Promise<void> {
            if (!junk) return done();

            talcite::Promise<void> made = done();

            for (const stdfs::path& one : *junk)
                made = made.then([weak, one] {
                    const Ran held = weak.lock();

                    return held ? trashed(held, Trashed{one}) : done();
                });

            return made.then([weak, folder] {
                const Ran held = weak.lock();

                return held ? trashed(held, Trashed{folder}) : done();
            });
        });
}

// **Katalogi, które opustoszały** (L12d): po pozycji porządkowania każdy katalog, z którego coś
// wyjechało, idzie do kosza, gdy nie zostało w nim nic poza śmieciami (`litter`). Rozstrzyga wykonanie, nie plan: plan nie wie, które pozycje człowiek zaznaczy,
// więc katalog wykonawcy, z którego wyjechał ostatni zaznaczony album, widać dopiero na dysku. Kroki
// idą do wpisu tej pozycji, więc cofnięcie wyjmuje katalog z kosza, zanim wróci do niego to, co wyjechało.
talcite::Promise<void> emptied(const Ran& run) {
    std::set<stdfs::path> folders;

    const std::vector<Step>& steps = run->entry.steps;

    for (std::size_t at = run->entry.starts.back(); at < steps.size(); ++at)
        if (const auto* moved = std::get_if<Moved>(&steps[at]); moved != nullptr && !inside_den(moved->from))
            if (const stdfs::path up = moved->from.parent_path(); !up.empty()) folders.insert(up);

    const Weak weak = run;

    talcite::Promise<void> made = done();

    for (const stdfs::path& one : folders)
        made = made.then([weak, one] {
            const Ran held = weak.lock();

            return held ? cleared(held, one) : done();
        });

    return made;
}

void opening(Run& run) {
    run.opened = true;
    run.step = 0;
    run.broken = false;
    run.swept = false;
    run.entry.starts.push_back(run.entry.steps.size());
}

// **Wpis powstaje przy pierwszej pozycji, która rusza** — wciąż zanim cokolwiek stanie się na dysku,
// ale nie na zapas: Abort przed startem i plan bez pozycji pewnych nie zostawiają pustego wpisu.
// Ta sama jednostka pompy otwiera pierwszą pozycję, więc Abort w trakcie zakładania wpisu nie zostawi
// wpisu bez pozycji. Numer cofanego wpisu idzie na dysk od razu: wpis cofnięcia przerwany w pierwszej
// pozycji ma w historii mówić, który wpis cofał.
talcite::Promise<void> entered(const Ran& run) {
    const Weak weak = run;

    run->begun = true;

    return run->history.begun(run->plan.cause).then([weak](Entry made) -> talcite::Promise<void> {
        const Ran held = weak.lock();

        if (!held) return done();

        held->entry = std::move(made);
        held->entry.reverts = held->plan.reverts;

        opening(*held);

        return held->entry.reverts ? held->history.noted(held->entry) : done();
    });
}

// Następny krok pompy: założenie wpisu, krok pozycji, zapis wpisu po pozycji albo nic, gdy wszystko
// zrobione. Pozycja otwiera się sprawdzeniem `halted`; porażka w niej omija resztę jej kroków.
std::optional<talcite::Promise<void>> next(const Ran& run) {
    const std::vector<Placement>& places = run->plan.placements;

    while (run->placement < places.size() && places[run->placement].standing != Standing::certain) ++run->placement;

    if (run->placement == places.size()) return std::nullopt;

    if (!run->opened) {
        if (run->tally->halted.load()) return std::nullopt;

        if (!run->begun) return entered(run);

        opening(*run);
    }

    const Placement& one = places[run->placement];

    while (run->step < one.steps.size()) {
        const Step& step = one.steps[run->step++];

        if (!run->broken) return performed(run, step);
    }

    if (!run->swept) {
        run->swept = true;

        if (run->plan.cause == Cause::tidy) return emptied(run);
    }

    run->opened = false;
    ++run->placement;

    // Pozycja, z której nic się nie udało, nie jest pozycją wpisu — nie ma czego cofać ani liczyć.
    if (run->entry.starts.back() == run->entry.steps.size()) run->entry.starts.pop_back();

    const std::shared_ptr<Tally> tally = run->tally;

    return run->history.noted(run->entry).then([tally] { tally->done.fetch_add(1); });
}

void pumped(const Ran& run) {
    std::optional<talcite::Promise<void>> unit = next(run);

    if (!unit) {
        run->resolve();

        return;
    }

    const Weak weak = run;

    run->flight = unit->then([weak] {
                          if (const Ran held = weak.lock()) pumped(held);
                      })
                      .fail([weak](const std::exception& why) {
                          if (const Ran held = weak.lock()) (*held->reject)(why.what());
                      });

    run->flight->start();
}

talcite::Promise<void> pumping(const Ran& run) {
    return talcite::Promise<void>{[run](auto resolve, auto reject) {
        run->resolve = std::move(resolve);
        run->reject.emplace(std::move(reject));

        pumped(run);
    }};
}

bool alike(const stdfs::path& one, const stdfs::path& two) { return one.lexically_normal() == two.lexically_normal(); }

// **Po F6 katalog źródłowy znika, gdy jest pusty** (L8) — jak w MC. Pliki przeniosły się po jednym,
// więc zostały po nich puste katalogi; usuwamy tylko puste, od najgłębszych, a tylko katalogi —
// plik, który nie przeszedł, zostaje. Czego nie da się usunąć
// albo w czym coś zostało, to zostaje: to już nie jest sprawa wpisu.
void pruned(const stdfs::path& folder) {
    std::error_code why;

    if (!stdfs::is_directory(stdfs::symlink_status(folder, why))) return;

    std::vector<stdfs::path> inner;

    for (const stdfs::directory_entry& one : stdfs::directory_iterator{folder, why})
        if (one.is_directory(why) && !one.is_symlink(why)) inner.push_back(one.path());

    for (const stdfs::path& one : inner) pruned(one);

    // Usunięcie katalogu nie schodzi w głąb: niepusty zostaje sam z siebie.
    stdfs::remove(folder, why);
}

// Gdzie dziś leży to, co w chwili swojego kroku będzie pod `relative`. Przeniesienia zaplanowane
// wcześniej jeszcze się nie stały, więc ścieżkę spod celu każdego z nich cofa się na jego źródło, od
// ostatnio zaplanowanego. Bez tego ponowienie zmiany nazwy katalogu nie widziało plików w środku:
// ich kroki mówią o nowej nazwie, a na dysku stoi jeszcze stara.
stdfs::path located(stdfs::path relative, const std::vector<Moved>& planned) {
    for (auto one = planned.rbegin(); one != planned.rend(); ++one) {
        const stdfs::path inner = relative.lexically_normal().lexically_relative(one->to.lexically_normal());

        if (inner.empty() || *inner.begin() == "..") continue;

        relative = inner == "." ? one->from : one->from / inner;
    }

    return relative;
}

// Czy to, co dziś leży pod `relative`, zdąży przed krokiem wyjechać — przeniesienie zaplanowane
// wcześniej ma je za źródło. Idziemy od ostatniego jak `located`: przeniesienie, które coś pod tę
// ścieżkę przyniosło, przesuwa pytanie na swoje źródło; to, które stąd wynosi, rozstrzyga. Bez tego
// ponowienie cofniętego NFO widziało jego miejsce zajęte przez wersję, którą samo przedtem wynosi
// z powrotem do `kept/`.
bool vacated(stdfs::path relative, const std::vector<Moved>& planned) {
    const auto under = [](const stdfs::path& one, const stdfs::path& folder) {
        const stdfs::path inner = one.lexically_normal().lexically_relative(folder.lexically_normal());

        return !inner.empty() && *inner.begin() != "..";
    };

    for (auto one = planned.rbegin(); one != planned.rend(); ++one) {
        if (under(relative, one->to)) {
            relative = located(relative, {*one});

            continue;
        }

        if (under(relative, one->from)) return true;
    }

    return false;
}

// Cofnięcie jednego kroku względem dzisiejszego dysku i przeniesień zaplanowanych przed nim.
struct Undone {
    Placement placement;
    std::optional<Clash> clash;
};

std::optional<Undone> undone(const History& history, const Entry& entry, const Step& step,
                             const std::vector<Moved>& planned) {
    std::error_code why;

    const auto stands = [&history, &why, &planned](const stdfs::path& relative) {
        return !vacated(relative, planned) &&
               stdfs::exists(stdfs::symlink_status(history.root() / located(relative, planned), why));
    };

    // Rzecz wraca z `now` na `then`.
    const auto back = [&](const stdfs::path& now, const stdfs::path& then) {
        Undone made;
        made.placement.from = now;
        made.placement.to = then;

        if (!stands(now)) {
            made.placement.standing = stands(then) ? Standing::tidy : Standing::unknown;

            return made;
        }

        made.placement.steps.push_back(Moved{now, then});

        if (!stands(then) || stdfs::equivalent(history.root() / located(now, planned),
                                               history.root() / located(then, planned), why)) {
            made.placement.standing = Standing::certain;
        } else {
            made.placement.standing = Standing::clashing;
            made.clash = Clash{then, {now}};
        }

        return made;
    };

    // Plakat przyszedł z `incoming` — cofnięcie nie wkłada go tam z powrotem, tylko do kosza, jak
    // każdą rzecz, którą twa dołożyło.
    const auto dropped = [&](const stdfs::path& at) {
        Undone made;
        made.placement.from = at;
        made.placement.to = at;

        if (stands(at)) {
            made.placement.steps.push_back(Trashed{at});
            made.placement.standing = Standing::certain;
        } else {
            made.placement.standing = Standing::tidy;
        }

        return made;
    };

    if (const auto* one = std::get_if<Moved>(&step); one != nullptr && inside_incoming(one->from)) return dropped(one->to);

    if (const auto* one = std::get_if<Moved>(&step)) return back(one->to, one->from);

    // Przyniesione spoza biblioteki (L8) idzie do kosza, także po F6: historia jedzie z dyskiem, więc
    // miejsce, skąd rzecz przyszła, na innym komputerze nic nie znaczy. Kosz trzyma ją `library.trash` dni.
    if (const auto* one = std::get_if<Brought>(&step)) return dropped(one->at);

    // NFO założone przez twa idzie do kosza; uzupełnione — do kosza, a na jego miejsce wraca wersja
    // z `kept/` tamtego wpisu. Bez tej wersji nie ma do czego wracać.
    if (const auto* one = std::get_if<Wrote>(&step)) {
        if (one->fresh) return dropped(one->at);

        const stdfs::path was = history.kept(entry, one->at).lexically_relative(history.root());

        if (!stands(was)) {
            Undone made;
            made.placement.from = one->at;
            made.placement.to = one->at;
            made.placement.standing = Standing::unknown;

            return made;
        }

        Undone made = dropped(one->at);

        made.placement.steps.push_back(Moved{was, one->at});
        made.placement.standing = Standing::certain;

        return made;
    }

    if (const auto* one = std::get_if<Trashed>(&step))
        return back(history.trash(entry, one->from).lexically_relative(history.root()), one->from);

    if (const auto* one = std::get_if<Made>(&step)) {
        Undone made;
        made.placement.from = one->at;

        if (stands(one->at)) {
            made.placement.steps.push_back(Trashed{one->at});
            made.placement.standing = Standing::certain;
        } else {
            made.placement.standing = Standing::tidy;
        }

        return made;
    }

    return std::nullopt;
}

}

// **Wykonanie.** Najpierw zmiany spoza twa (`noticed`), żeby weszły do historii przed naszymi; potem
// pozycje pewne po kolei, pompą, a przy pierwszej z nich wpis niedokończony (`begun`). Pierwsza
// porażka zatrzymuje pozycję — kroki w katalogu mówią już o jego nowym miejscu — a to, co się udało,
// zostaje we wpisie i da się cofnąć. Wpis zapisuje się po każdej pozycji; `halted` zatrzymuje przed
// następną. Na koniec wpis zamknięty i nowy spis, żeby własne zmiany nie wróciły jako cudze. Gdy
// żadna pozycja nie ruszyła, wpisu nie ma — jak w `noticed` bez zmian.
talcite::Promise<std::optional<Entry>> carried(History history, Plan plan, std::shared_ptr<Tally> tally,
                                               codecs::Xml codec) {
    if (!alike(history.root(), plan.library.root))
        throw std::invalid_argument("The history and the plan belong to different libraries.");

    if (!tally) tally = std::make_shared<Tally>();

    std::size_t whole = 0;

    for (const Placement& one : plan.placements)
        if (one.standing == Standing::certain) ++whole;

    tally->done.store(0);
    tally->whole.store(whole);

    const auto run = std::make_shared<Run>(std::move(history), std::move(plan), std::move(tally), std::move(codec));

    return run->history.noticed()
        .then([run](const std::optional<Entry>&) { return pumping(run); })
        .then([run]() -> talcite::Promise<std::optional<Entry>> {
            if (run->plan.moving)
                for (const Placement& one : run->plan.placements) pruned(one.from);

            if (!run->begun)
                return talcite::Promise<std::optional<Entry>>{[](auto resolve, auto) { resolve(std::nullopt); }};

            run->entry.finished = true;

            return run->history.noted(run->entry)
                .then([run] { return run->history.inventoried(); })
                .then([run] { return std::optional<Entry>{run->entry}; });
        });
}

// **Cofnięcie to plan liczony względem dzisiejszego dysku**, od końca wpisu, **po jednej pozycji
// planu na pozycję wpisu** (`starts`) — film wraca w całości, razem z napisami i plakatem, więc pole
// wyboru w oknie cofa albo zostawia go całego. Kolejność pozycji i kroków w nich jest odwrotna do
// wykonania, a dysk ocenia się taki, jaki będzie w chwili kroku — po przeniesieniach zaplanowanych
// przed nim (`located`). `Moved` wraca, gdy rzecz dalej leży tam, dokąd poszła, a jej dawne miejsce
// jest wolne; inaczej to kolizja. Rzeczy, której nie ma, nie ma czego cofać: gdy leży już u siebie — porządek,
// gdy nigdzie — nieznane. `Made` idzie do kosza (wykonanie ruszy go tylko pustego, a idzie po
// wyniesieniu tego, co w nim), `Trashed` wraca z kosza tamtego wpisu. `Wrote` dostanie odwrotność
// z NFO (L7), `Seen` nie ma jej wcale. Wpis sprzed granic pozycji — i wpis spoza twa — to pozycja na
// krok, jak dawniej. Wpis niedokończony cofa się tak samo.
//
// Pozycja z kilku kroków: miejscem „skąd" i „dokąd" jest przeniesienie samej pozycji (katalog
// filmu albo samo wideo — we wpisie cofnięcia ostatnie z przeniesień, w każdym innym pierwsze),
// kroki to cofnięcia wszystkich jej kroków od końca, a stan — kolizja, gdy którykolwiek krok
// koliduje; pewna, gdy jest co cofać; nieznana, gdy czegoś nie ma nigdzie; porządek, gdy wszystko
// już wróciło.
talcite::Promise<Plan> reversed(History history, Entry entry) {
    return talcite::Promise<Plan>{[history = std::move(history), entry = std::move(entry)](auto resolve, auto) {
        Plan made;
        made.library.root = history.root();
        made.cause = Cause::undo;
        made.reverts = entry.number;

        std::vector<std::size_t> starts = entry.starts;

        if (starts.empty())
            for (std::size_t at = 0; at < entry.steps.size(); ++at) starts.push_back(at);

        std::vector<Moved> planned;

        for (std::size_t group = starts.size(); group > 0; --group) {
            const std::size_t from = starts[group - 1];
            const std::size_t upto = group < starts.size() ? starts[group] : entry.steps.size();

            Placement placement;
            std::optional<Placement> main;
            bool clashing = false;
            bool certain = false;
            bool unknown = false;
            bool any = false;

            for (std::size_t at = upto; at > from; --at) {
                std::optional<Undone> one = undone(history, entry, entry.steps[at - 1], planned);

                if (!one) continue;

                any = true;

                // Przeniesienie pozycji: we wpisie porządkowania i ponowienia to pierwsze z jej
                // przeniesień (katalog filmu, a bez niego wideo), we wpisie cofnięcia — ostatnie,
                // bo cofnięcie wynosi najpierw to, co w katalogu, a sam katalog na końcu. Wyjęcie
                // z kosza i włożenie do niego nie jest przeniesieniem pozycji, tylko jej katalogu.
                if (const auto* move = std::get_if<Moved>(&entry.steps[at - 1]);
                    move != nullptr && !inside_den(move->from) && !inside_den(move->to) &&
                    (entry.cause != Cause::undo || !main))
                    main = one->placement;

                // We wpisie wrzucenia (L8) pozycją jest jej pierwszy krok: katalog z układu albo jedyny plik.
                if ((entry.cause == Cause::drop || entry.cause == Cause::sync) && at - 1 == from) main = one->placement;

                clashing = clashing || one->placement.standing == Standing::clashing;
                certain = certain || one->placement.standing == Standing::certain;
                unknown = unknown || one->placement.standing == Standing::unknown;

                for (Step& step : one->placement.steps) {
                    if (const auto* move = std::get_if<Moved>(&step)) planned.push_back(*move);

                    // Kosz też opróżnia miejsce: wrzutka skrzynki (S2) kładzie nową wersję tam, skąd
                    // starą wyniosła do kosza, więc cofnięcie najpierw wynosi nową, a dopiero potem
                    // stara wraca na wolne już miejsce — bez tego to była kolizja.
                    if (const auto* thrown = std::get_if<Trashed>(&step))
                        planned.push_back(Moved{thrown->from, stdfs::path{".twa"} / "trash" / thrown->from});

                    placement.steps.push_back(std::move(step));
                }

                if (one->clash) made.clashes.push_back(std::move(*one->clash));

                if (placement.from.empty()) {
                    placement.from = one->placement.from;
                    placement.to = one->placement.to;
                }
            }

            if (!any) continue;

            if (main) {
                placement.from = main->from;
                placement.to = main->to;
            }

            placement.standing = clashing  ? Standing::clashing
                                 : certain ? Standing::certain
                                 : unknown ? Standing::unknown
                                           : Standing::tidy;

            made.placements.push_back(std::move(placement));
        }

        resolve(std::move(made));
    }};
}

}
