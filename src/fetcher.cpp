#include "fetcher.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <exception>
#include <map>
#include <utility>

#include "talcite/address.hpp"
#include "talcite/fs.hpp"
#include "talcite/promise.hpp"
#include "twa/friend.hpp"
#include "twa/sieve.hpp"
#include "twa/visit.hpp"
#include "twa/wire.hpp"

#include "keeping.hpp"

// **Pobieranie w tle** (S1b, strona biorącego). Jedno zlecenie naraz, po kolei — łącze jest jedno,
// a dwa pobrania naraz skończyłyby się oba później niż po kolei. Krok po kroku, każdy na wątku pętli
// demona (`on(loop)`):
//
// 1. **Gdzie**: adresy podane przez człowieka, każdy rozwiązany (nazwa może mieć kilka adresów);
//    bez adresów — majak w tej sieci (`nearby`).
// 2. **Rozmowa**: adresy po kolei, aż któryś przyjmie. Odmowa na stałe (zły kod, odwołane…) kończy
//    zlecenie tylko wtedy, gdy odmówiły wszystkie — inny komputer pod jednym z adresów mógł nie znać
//    etykiety, a udostępniający jest pod następnym.
// 3. **Las** z udostępniającego, zestawiony z tym, co już sprawdzone (`relisted`), i miejsce na dysku:
//    za mało — kłopot, nie odmowa; człowiek może zrobić miejsce.
// 4. **Pliki** po kolei, kawałkami po 8 MiB od pierwszego niesprawdzonego bajtu, do `.twa/fetched`.
//    Plik krótszy na dysku niż to, co zapisano jako sprawdzone (ktoś go ruszył), zaczyna od zera —
//    zapis za końcem zostawiłby dziurę zer w środku filmu. Zmieniony u źródła (`changed`) — nowa
//    rozmowa i nowy las, ten plik od zera; najwyżej trzy razy, potem kłopot i przerwa.
// 5. **Gotowe**: puste pliki z lasu na dysk, czas zmiany każdego pliku taki jak u źródła (porównanie
//    skrzynki widzi wtedy po obu stronach to samo), na Windows znak pochodzenia z sieci przy pliku
//    ze skrzynki znajomego, zlecenie gotowe, słowo wyzerowane.
//
// Pobranie ze skrzynki znajomego (S2d) idzie tą samą drogą, tylko rozmowa uzgadnia klucz przyjaźni,
// a las jest lasem skrzynki.
//
// Kłopot (sieć, odmowa na chwilę, brak miejsca) zapisuje się w zleceniu i wraca po `Pace::retry`.
// Wstrzymanie, odwołanie i zapomnienie zlecenia przerywają rozmowę od razu: każdy krok sprawdza swoje
// pokolenie (`generation`) i to, czy zlecenie wciąż czeka, zanim ruszy dalej.
namespace twa::share {

namespace {

namespace stdfs = std::filesystem;

using Clock = std::chrono::steady_clock;

constexpr int changes_allowed = 3;

// `host:port` albo `[IPv6]:port` — w postaci z `reaches_of`, więc rozbiór nie musi niczego sprawdzać.
std::pair<std::string, std::uint16_t> split(const std::string& reach) {
    const std::size_t colon = reach.rfind(':');

    std::string host = reach.substr(0, colon);

    if (host.size() >= 2 && host.front() == '[') host = host.substr(1, host.size() - 2);

    return {host, static_cast<std::uint16_t>(std::stoi(reach.substr(colon + 1)))};
}

}

struct Fetcher::Held : std::enable_shared_from_this<Held> {
    Held(Holder& holder_given, Taking how_given, codecs::Json json_given, Pace pace_given, talcite::Loop& loop_given)
        : holder(holder_given), how(std::move(how_given)), json(std::move(json_given)), pace(pace_given), loop(loop_given) {}

    // Zlecenie bieżące, jeśli to wciąż ten krok i zlecenie czeka; inaczej koniec rozmowy.
    [[nodiscard]] Fetch* alive(std::uint64_t which) {
        if (!current || generation != which) return nullptr;

        Fetch* one = holder.fetch(*current);

        if (one == nullptr || stage(*one) != Stage::waiting) {
            stopped();

            return nullptr;
        }

        return one;
    }

    void synced(const std::vector<Fetch>& all) {
        if (current) {
            static_cast<void>(alive(generation));

            return;
        }

        const Clock::time_point now = Clock::now();

        for (const Fetch& one : all) {
            if (stage(one) != Stage::waiting) continue;

            if (const auto later = next_try.find(one.id); later != next_try.end() && now < later->second) continue;

            changes = 0;
            started(one.id);

            return;
        }
    }

    void started(const std::string& id) {
        current = id;

        const std::uint64_t which = ++generation;

        Fetch* one = holder.fetch(id);

        if (one == nullptr) return stopped();

        if (one->reaches.empty()) {
            const std::weak_ptr<Held> weak = weak_from_this();
            const std::string label = one->kin.empty() ? one->code.label : friend_label(one->kin);

            step(nearby(label, how.beacon, json, how.seeking, how.beacon_to)
                     .on(loop)
                     .then([weak, which](std::vector<talcite::net::Address> found) {
                         if (const std::shared_ptr<Held> self = weak.lock()) self->connected(which, std::move(found), 0, {});
                     })
                     .fail([weak, which](const std::exception& why) {
                         if (const std::shared_ptr<Held> self = weak.lock()) self->troubled(which, why.what());
                     }));

            return;
        }

        resolved(which, 0, {});
    }

    void resolved(std::uint64_t which, std::size_t at, std::vector<talcite::net::Address> found) {
        Fetch* one = alive(which);

        if (one == nullptr) return;

        if (at == one->reaches.size()) return connected(which, std::move(found), 0, {});

        const auto [host, port] = split(one->reaches[at]);
        const auto gathered = std::make_shared<std::vector<talcite::net::Address>>(std::move(found));
        const std::weak_ptr<Held> weak = weak_from_this();

        step(talcite::net::resolve(host, port)
                 .on(loop)
                 .then([weak, which, at, gathered](const std::vector<talcite::net::Address>& more) {
                     for (const talcite::net::Address& each : more)
                         if (std::find(gathered->begin(), gathered->end(), each) == gathered->end()) gathered->push_back(each);

                     if (const std::shared_ptr<Held> self = weak.lock()) self->resolved(which, at + 1, *gathered);
                 })
                 .fail([weak, which, at, gathered](const std::exception&) {
                     if (const std::shared_ptr<Held> self = weak.lock()) self->resolved(which, at + 1, *gathered);
                 }));
    }

    void connected(std::uint64_t which, std::vector<talcite::net::Address> candidates, std::size_t at,
                   std::vector<std::string> refusals) {
        Fetch* one = alive(which);

        if (one == nullptr) return;

        if (at == candidates.size()) {
            if (candidates.empty()) return troubled(which, "nowhere");

            const bool all_lasting =
                std::all_of(refusals.begin(), refusals.end(), [](const std::string& each) { return lasting(each); });

            if (all_lasting) return refused(which, refusals.front());

            return troubled(which, refusals.empty() ? std::string{"unreachable"} : refusals.back());
        }

        const auto shared_candidates = std::make_shared<std::vector<talcite::net::Address>>(std::move(candidates));
        const auto shared_refusals = std::make_shared<std::vector<std::string>>(std::move(refusals));
        const std::weak_ptr<Held> weak = weak_from_this();

        // Ze skrzynki: klucz przyjaźni zamiast kodu; znajomego, którego już nie ma, nie ma jak zawołać.
        talcite::Promise<Visit> knocking = [&]() {
            if (one->kin.empty()) return Visit::made((*shared_candidates)[at], one->code, holder.person(), how.agreements, how.cipher, json);

            const Friend* known = holder.kin(one->kin);

            if (known == nullptr || bond(*known) != Bond::agreed)
                return talcite::Promise<Visit>{[](auto, auto reject) { reject(std::make_exception_ptr(Refused{"unknown-friend"})); }};

            return Visit::called((*shared_candidates)[at], Kin{known->id, known->key}, holder.person(), how.cipher, json);
        }();

        step(std::move(knocking)
                 .on(loop)
                 .then([weak, which](Visit made) {
                     const std::shared_ptr<Held> self = weak.lock();

                     if (!self) return;

                     if (self->alive(which) == nullptr) {
                         made.close();

                         return;
                     }

                     self->visit = std::move(made);
                     self->listed(which);
                 })
                 .fail([weak, which, at, shared_candidates, shared_refusals](const std::exception& why) {
                     const std::shared_ptr<Held> self = weak.lock();

                     if (!self) return;

                     const auto* refusal = dynamic_cast<const Refused*>(&why);

                     shared_refusals->push_back(refusal != nullptr ? refusal->reason() : std::string{why.what()});

                     self->connected(which, *shared_candidates, at + 1, *shared_refusals);
                 }));
    }

    void listed(std::uint64_t which) {
        if (alive(which) == nullptr) return;

        const std::weak_ptr<Held> weak = weak_from_this();

        step(visit->opened(one_box(which))
                 .on(loop)
                 .then([weak, which](const std::vector<Shared>& forest) {
                     const std::shared_ptr<Held> self = weak.lock();

                     if (!self) return;

                     Fetch* one = self->alive(which);

                     if (one == nullptr) return;

                     // Sito przed wszystkim: plik zatrzymany regułą człowieka nie trafia na dysk wcale.
                     relisted(*one, sifted(forest, self->how.sieve));
                     self->holder.touched(true);
                     self->spaced(which);
                 })
                 .fail([weak, which](const std::exception& why) {
                     if (const std::shared_ptr<Held> self = weak.lock()) self->missed(which, why);
                 }));
    }

    // Miejsce na dysku na resztę. System, który nie umie powiedzieć, ile ma miejsca, nie zatrzymuje.
    void spaced(std::uint64_t which) {
        Fetch* one = alive(which);

        if (one == nullptr) return;

        const std::uint64_t left = wanted_bytes(*one) - fetched_bytes(*one);
        const std::weak_ptr<Held> weak = weak_from_this();

        step(talcite::fs::make_folder(fetching_in(*one))
                 .then([where = fetching_in(*one)] { return talcite::fs::space(where); })
                 .on(loop)
                 .then([weak, which, left](const talcite::fs::Space& space) {
                     const std::shared_ptr<Held> self = weak.lock();

                     if (!self) return;

                     if (space.free < left) return self->troubled(which, "no-space");

                     self->next_file(which);
                 })
                 .fail([weak, which](const std::exception& why) {
                     if (const std::shared_ptr<Held> self = weak.lock()) self->troubled(which, why.what());
                 }));
    }

    void next_file(std::uint64_t which) {
        Fetch* one = alive(which);

        if (one == nullptr) return;

        const auto pending = std::find_if(one->files.begin(), one->files.end(),
                                          [](const Wanted& each) { return each.verified < each.shared.size; });

        if (pending == one->files.end()) return emptied(which, 0);

        const std::size_t at = static_cast<std::size_t>(pending - one->files.begin());
        const stdfs::path where = fetching_in(*one) / pending->shared.shown;
        const bool fresh = pending->verified == 0;
        const std::weak_ptr<Held> weak = weak_from_this();

        step(talcite::fs::make_folder(where.parent_path())
                 .then([where, fresh] { return talcite::fs::open(where, fresh ? talcite::fs::Mode::truncate : talcite::fs::Mode::write); })
                 .then([](const talcite::fs::File& opened) {
                     return opened.size().then([opened](std::uintmax_t size) { return std::pair{opened, size}; });
                 })
                 .on(loop)
                 .then([weak, which, at](const std::pair<talcite::fs::File, std::uintmax_t>& got) {
                     const std::shared_ptr<Held> self = weak.lock();

                     if (!self) return;

                     Fetch* one = self->alive(which);

                     if (one == nullptr || at >= one->files.size()) return;

                     self->file = got.first;

                     if (got.second < one->files[at].verified) one->files[at].verified = 0;

                     self->chunk(which, at);
                 })
                 .fail([weak, which](const std::exception& why) {
                     if (const std::shared_ptr<Held> self = weak.lock()) self->troubled(which, why.what());
                 }));
    }

    void chunk(std::uint64_t which, std::size_t at) {
        Fetch* one = alive(which);

        if (one == nullptr || at >= one->files.size()) return;

        const Wanted& wanted = one->files[at];

        if (wanted.verified == wanted.shared.size) {
            file->close();
            file.reset();

            return next_file(which);
        }

        const std::uint64_t from = wanted.verified;
        const std::uint64_t much = std::min<std::uint64_t>(widest_read, wanted.shared.size - from);
        const talcite::fs::File target = *file;
        const std::weak_ptr<Held> weak = weak_from_this();

        step(visit->read(wanted.shared.index, from, much)
                 .then([target, from](talcite::Bytes got) {
                     const std::uint64_t size = got.size();

                     return target.write(from, std::move(got)).then([size](std::size_t) { return size; });
                 })
                 .on(loop)
                 .then([weak, which, at, from](std::uint64_t written) {
                     const std::shared_ptr<Held> self = weak.lock();

                     if (!self) return;

                     Fetch* one = self->alive(which);

                     if (one == nullptr || at >= one->files.size()) return;

                     one->files[at].verified = from + written;
                     self->holder.touched(false);
                     self->chunk(which, at);
                 })
                 .fail([weak, which](const std::exception& why) {
                     const std::shared_ptr<Held> self = weak.lock();

                     if (!self) return;

                     const auto* refusal = dynamic_cast<const Refused*>(&why);

                     if (refusal == nullptr || refusal->reason() != "changed") return self->missed(which, why);

                     self->changed(which);
                 }));
    }

    // Plik zmieniony u źródła: od zera, w nowej rozmowie — las liczy się raz na rozmowę, więc tylko
    // nowa pokaże plik takim, jaki jest teraz.
    void changed(std::uint64_t which) {
        Fetch* one = alive(which);

        if (one == nullptr) return;

        if (++changes > changes_allowed) return troubled(which, "changed");

        // Sprawdzone bajty tego pliku przepadną same: nowy las ma inny rozmiar albo czas, a `relisted`
        // zachowuje tylko plik taki sam co do joty.
        one->listed = false;

        const std::string id = one->id;

        stopped();
        holder.touched(true);
        started(id);
    }

    // Puste pliki z lasu: kawałków nie mają, więc na dysk idą na końcu, każdy osobno.
    void emptied(std::uint64_t which, std::size_t at) {
        Fetch* one = alive(which);

        if (one == nullptr) return;

        while (at < one->files.size() && one->files[at].shared.size != 0) ++at;

        if (at == one->files.size()) return stamped(which, 0);

        const stdfs::path where = fetching_in(*one) / one->files[at].shared.shown;
        const std::weak_ptr<Held> weak = weak_from_this();

        step(talcite::fs::make_folder(where.parent_path())
                 .then([where] { return talcite::fs::write(where, talcite::Bytes{}); })
                 .on(loop)
                 .then([weak, which, at] {
                     if (const std::shared_ptr<Held> self = weak.lock()) self->emptied(which, at + 1);
                 })
                 .fail([weak, which](const std::exception& why) {
                     if (const std::shared_ptr<Held> self = weak.lock()) self->troubled(which, why.what());
                 }));
    }

    [[nodiscard]] std::optional<std::string> one_box(std::uint64_t which) {
        const Fetch* one = alive(which);

        return one == nullptr || one->box.empty() ? std::nullopt : std::optional<std::string>{one->box};
    }

    // Czas zmiany jak u źródła i znak pochodzenia z sieci, plik po pliku — z zaproszenia i ze skrzynki
    // znajomego tak samo: jedno i drugie przyszło z innego komputera.
    void stamped(std::uint64_t which, std::size_t at) {
        Fetch* one = alive(which);

        if (one == nullptr) return;

        if (at == one->files.size()) return completed(which);

        const stdfs::path where = fetching_in(*one) / one->files[at].shared.shown;
        const std::chrono::sys_seconds when = one->files[at].shared.changed;
        const std::weak_ptr<Held> weak = weak_from_this();

        step(talcite::fs::modified(where, when)
                 .then([where] { return zoned(where); })
                 .on(loop)
                 .then([weak, which, at] {
                     if (const std::shared_ptr<Held> self = weak.lock()) self->stamped(which, at + 1);
                 })
                 .fail([weak, which](const std::exception& why) {
                     if (const std::shared_ptr<Held> self = weak.lock()) self->troubled(which, why.what());
                 }));
    }

    void completed(std::uint64_t which) {
        Fetch* one = alive(which);

        if (one == nullptr) return;

        finished(*one);
        stopped();
        holder.touched(true);
    }

    // Odmowa w trakcie rozmowy: na stałe kończy zlecenie, na chwilę — kłopot.
    void missed(std::uint64_t which, const std::exception& why) {
        const auto* refusal = dynamic_cast<const Refused*>(&why);

        if (refusal != nullptr && lasting(refusal->reason())) return refused(which, refusal->reason());

        troubled(which, refusal != nullptr ? refusal->reason() : std::string{why.what()});
    }

    void troubled(std::uint64_t which, const std::string& what) {
        if (!current || generation != which) return;

        if (Fetch* one = holder.fetch(*current)) {
            one->trouble = what;
            next_try[one->id] = Clock::now() + pace.retry;
        }

        stopped();
        holder.touched(true);
    }

    void refused(std::uint64_t which, const std::string& reason) {
        if (!current || generation != which) return;

        if (Fetch* one = holder.fetch(*current)) {
            one->refusal = reason;
            one->trouble.clear();
        }

        stopped();
        holder.touched(true);
    }

    void stopped() {
        ++generation;
        current.reset();

        if (visit) {
            visit->close();
            visit.reset();
        }

        if (file) {
            file->close();
            file.reset();
        }
    }

    void step(talcite::Promise<void> next) {
        flight.emplace(std::move(next));
        flight->start();
    }

    Holder& holder;
    Taking how;
    codecs::Json json;
    Pace pace;
    talcite::Loop& loop;

    std::optional<std::string> current;
    std::uint64_t generation = 0;
    int changes = 0;
    std::optional<Visit> visit;
    std::optional<talcite::fs::File> file;
    std::optional<talcite::Promise<void>> flight;
    std::map<std::string, Clock::time_point> next_try;
};

Fetcher::Fetcher(Holder& holder, Taking how, codecs::Json json, Pace pace, talcite::Loop& loop)
    : held_(std::make_shared<Held>(holder, std::move(how), std::move(json), pace, loop)) {}

void Fetcher::synced(const std::vector<Fetch>& all) { held_->synced(all); }

std::optional<std::string> Fetcher::running() const { return held_->current; }

void Fetcher::hurried(const std::string& id) { held_->next_try.erase(id); }

void Fetcher::sieved(Sieve sieve) { held_->how.sieve = std::move(sieve); }

void Fetcher::close() { held_->stopped(); }

}
