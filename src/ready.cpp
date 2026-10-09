#include "twa/plan.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <exception>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/random.hpp"

#include "den.hpp"
#include "pictures.hpp"
#include "serials.hpp"
#include "text.hpp"

// **Przed wykonaniem: opisy i plakaty** (L7). Okno planu pokazało człowiekowi, co się stanie; po
// „Wykonaj" pozycje z krokiem NFO dostają szczegóły kandydata (`detailed`), a zaznaczone do plakatu
// — plakat, sprawdzony i położony w `.twa/incoming`, skąd krok `Moved` przeniesie go do biblioteki.
// Szczegóły, które nie przyszły, nie zatrzymują niczego: NFO powstanie z karty kandydata
// z wyszukiwania. Plakat, który nie przyszedł albo nie przeszedł sprawdzenia, po prostu nie dochodzi;
// pozycja zostaje z `pictured`, żeby wołający mógł to powiedzieć. Pozycja, która plakat już ma, traci
// `pictured` — nie ma czego dokładać. Do biblioteki nie idzie tu nic: `incoming` leży w `.twa`.
//
// Pompa jak w dopasowaniu: najwyżej `lanes` pozycji naraz, postęp i przerwanie przez `Tally`.
// Przerwanie kończy po pozycjach w locie; reszta idzie do wykonania bez szczegółów i plakatów.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

constexpr std::size_t lanes = 4;

// Resztki w `incoming` starsze niż doba — plakaty z wykonania, które nie doszło do końca.
constexpr std::chrono::hours stale{24};

talcite::Promise<void> done() {
    return talcite::Promise<void>{[](auto resolve, auto) { resolve(); }};
}

std::string hex(const talcite::Bytes& got) {
    static constexpr std::string_view digits = "0123456789abcdef";

    std::string made;

    for (const std::byte one : got) {
        const auto value = static_cast<unsigned>(one);

        made += digits[value >> 4U];
        made += digits[value & 0x0FU];
    }

    return made;
}

struct Readying {
    Plan plan;
    Search search;
    talcite::Seam<talcite::ImageProvider> images;
    std::shared_ptr<Tally> tally;

    std::vector<std::size_t> wanted;
    std::atomic<std::size_t> next{0};
    std::atomic<std::size_t> running{0};

    std::vector<std::optional<talcite::Promise<void>>> flights;

    talcite::Promise<Plan>::Resolve resolve;
    std::optional<talcite::Reject> reject;
};

using Held = std::shared_ptr<Readying>;
using Weak = std::weak_ptr<Readying>;

const Candidate* candidate_of(const Placement& one) {
    if (!one.chosen || *one.chosen >= one.candidates.size()) return nullptr;

    return &one.candidates[*one.chosen].candidate;
}

// Krok NFO w planie — jedyny `Wrote`, jaki plan dziś stawia.
bool noting(const Placement& one) {
    return std::any_of(one.steps.begin(), one.steps.end(), [](const Step& step) { return std::holds_alternative<Wrote>(step); });
}

bool needs(const Placement& one, const Search& search) {
    const Candidate* candidate = candidate_of(one);

    if (candidate == nullptr || one.standing != Standing::certain) return false;

    return (noting(one) && !one.described) || (one.pictured && picturable(search, *candidate));
}

// Czy pozycja ma już obraz — w katalogu (`poster.*`, okładka albumu `cover.*` albo `folder.*`, jak je
// czyta skan półki) albo jako plik towarzyszący, który jedzie z wideo (`…-poster.*`).
bool postered(const std::vector<talcite::fs::Entry>& inside, const Placement& one) {
    const Candidate* candidate = candidate_of(one);
    const bool album = candidate != nullptr && candidate->card.identity.kind == Kind::album;

    const auto called = [album](const stdfs::path& name) {
        const std::string stem = lowered(talcite::fs::to_string(name.stem()));

        if (media(name) != Media::image) return false;

        return album ? stem == "cover" || stem == "folder" : stem == "poster" || stem.ends_with("-poster");
    };

    for (const talcite::fs::Entry& each : inside)
        if (each.kind == talcite::fs::Kind::file && called(each.where.filename())) return true;

    for (const Step& step : one.steps)
        if (const auto* moved = std::get_if<Moved>(&step); moved != nullptr && called(moved->to.filename())) return true;

    return false;
}

// Źródło kandydata w tym przygotowaniu albo nic — kandydat mógł przyjść z pamięci dopasowania. Szew
// idzie kopią, bo pytania biegną w puli i nie mogą wisieć na przygotowaniu, które już się skończyło.
std::optional<talcite::Seam<Source>> source_of(const Search& search, const Candidate& one) {
    for (const talcite::Seam<Source>& each : search.sources)
        if (each.provider().id() == one.source) return each;

    return std::nullopt;
}

// Szczegóły odcinków serialu (L9b2), sezon po sezonie: jedno pytanie o sezon daje karty wszystkich
// jego odcinków, a każdy odcinek pozycji bierze swoje — plik z kilkoma odcinkami kartę na każdy.
// Kandydat idzie do źródła z kartą serialu ze szczegółów, bo ona zna język oryginału, z którego idą
// tytuły. Sezon, który nie przyszedł, zostawia swoje odcinki bez szczegółów; ich NFO powstanie
// z samej tożsamości.
talcite::Promise<void> chaptered(const Held& ready, std::size_t at) {
    const Placement& one = ready->plan.placements[at];
    const Candidate* candidate = candidate_of(one);
    const std::optional<talcite::Seam<Source>> source =
        candidate != nullptr && episodic(one) ? source_of(ready->search, *candidate) : std::nullopt;

    if (!source) return done();

    Candidate told = *candidate;

    if (one.described) told.card = *one.described;

    std::set<int> seasons;

    for (const Part& part : one.parts) seasons.insert(*part.identity.parent->number);

    const Weak weak = ready;
    const Tongue tongue = ready->search.tongue;

    talcite::Promise<void> made = done();

    for (const int season : seasons)
        made = made.then([weak, at, source = *source, told, season, tongue] {
            talcite::Promise<void> tried = source.provider().episodes(told, season, tongue).then([weak, at, season](std::vector<Card> got) {
                const Held held = weak.lock();

                if (!held) return;

                for (Part& part : held->plan.placements[at].parts) {
                    if (*part.identity.parent->number != season) continue;

                    const int first = *part.identity.number;
                    const int last = part.identity.through.value_or(first);

                    for (int number = first; number <= last; ++number)
                        for (const Card& card : got)
                            if (card.identity.number == number) part.described.push_back(card);
                }
            });

            return talcite::Promise<void>::all_settled(std::move(tried));
        });

    return made;
}

// Szczegóły dla NFO — porażka zostawia pozycję bez nich. Serial dostaje po nich szczegóły odcinków;
// film nie ma części, więc pytań o sezony nie ma.
talcite::Promise<void> detailing(const Held& ready, std::size_t at) {
    Placement& one = ready->plan.placements[at];

    if (!noting(one)) return done();

    const Weak weak = ready;

    talcite::Promise<void> show = done();

    if (!one.described)
        show = talcite::Promise<void>::all_settled(detailed(ready->search, *candidate_of(one)).then([weak, at](Candidate got) {
            if (const Held held = weak.lock()) held->plan.placements[at].described = std::move(got.card);
        }));

    return show.then([weak, at] {
        const Held held = weak.lock();

        return held ? chaptered(held, at) : done();
    });
}

// Plakat: czy pozycja już go ma, pobranie, sprawdzenie, zapis w `incoming` i krok do biblioteki.
talcite::Promise<void> picturing(const Held& ready, std::size_t at) {
    const Placement& one = ready->plan.placements[at];
    const Candidate* candidate = candidate_of(one);

    if (!one.pictured || !picturable(ready->search, *candidate)) return done();

    const Weak weak = ready;
    const stdfs::path root = ready->plan.library.root;

    // Pozycja luzem nie jest katalogiem — wtedy spisu nie ma i liczą się same pliki towarzyszące.
    // Serial (L9b2) zaczyna się katalogiem serialu, gdy ten stoi w bibliotece, więc jego plakat jest
    // tu, w spisie pozycji.
    const auto inside = std::make_shared<std::vector<talcite::fs::Entry>>();

    talcite::Promise<void> listing = talcite::Promise<void>::all_settled(
        talcite::fs::list(root / one.from).then([inside](std::vector<talcite::fs::Entry> got) { *inside = std::move(got); }));

    talcite::Promise<void> tried =
        std::move(listing)
            .then([weak, at, inside]() -> talcite::Promise<talcite::Bytes> {
                const std::vector<talcite::fs::Entry>& got = *inside;

                const Held held = weak.lock();

                if (!held) return talcite::Promise<talcite::Bytes>{[](auto resolve, auto) { resolve(talcite::Bytes{}); }};

                Placement& mine = held->plan.placements[at];

                if (postered(got, mine)) {
                    mine.pictured = false;

                    return talcite::Promise<talcite::Bytes>{[](auto resolve, auto) { resolve(talcite::Bytes{}); }};
                }

                return posted(held->search, *candidate_of(mine));
            })
            .then([weak, at, root](talcite::Bytes got) -> talcite::Promise<void> {
                const Held held = weak.lock();

                if (!held || got.empty()) return done();

                const std::string ending = proven(got, held->images);
                const stdfs::path name = incoming() / talcite::fs::from_string(hex(talcite::random(6)) + ending);

                return talcite::fs::make_folder(root / incoming())
                    .then([root, name, got] { return talcite::fs::write(root / name, got, talcite::fs::Conflict::fail); })
                    .then([weak, at, name, ending] {
                        if (const Held again = weak.lock()) {
                            Placement& mine = again->plan.placements[at];
                            const Kind kind = candidate_of(mine)->card.identity.kind;

                            mine.steps.push_back(Moved{name, mine.to / talcite::fs::from_string(std::string{pictured_as(kind)} + ending)});
                        }
                    });
            });

    return talcite::Promise<void>::all_settled(std::move(tried));
}

void finished(const Held& ready) { ready->resolve(std::move(ready->plan)); }

std::optional<talcite::Promise<void>> next(const Held& ready) {
    if (ready->tally->halted.load()) return std::nullopt;

    const std::size_t slot = ready->next.fetch_add(1);

    if (slot >= ready->wanted.size()) return std::nullopt;

    const std::size_t at = ready->wanted[slot];
    const Weak weak = ready;
    const std::shared_ptr<Tally> tally = ready->tally;

    return detailing(ready, at)
        .then([weak, at] {
            const Held held = weak.lock();

            return held ? picturing(held, at) : done();
        })
        .then([tally] { tally->done.fetch_add(1); });
}

void pumped(const Held& ready, std::size_t lane) {
    std::optional<talcite::Promise<void>> unit = next(ready);

    if (!unit) {
        if (ready->running.fetch_sub(1) == 1) finished(ready);

        return;
    }

    const Weak weak = ready;

    ready->flights[lane] = unit->then([weak, lane] {
                                   if (const Held held = weak.lock()) pumped(held, lane);
                               })
                               .fail([weak](const std::exception& why) {
                                   if (const Held held = weak.lock()) (*held->reject)(why.what());
                               });

    ready->flights[lane]->start();
}

// Resztki po wykonaniu, które nie doszło do końca. Czego nie da się zdjąć, zostaje do następnego razu.
talcite::Promise<void> swept(const stdfs::path& root) {
    const stdfs::path where = root / incoming();

    return talcite::fs::list(where)
        .then([](std::vector<talcite::fs::Entry> got) {
            const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());

            talcite::Promise<void> made = done();

            for (const talcite::fs::Entry& one : got)
                if (one.kind == talcite::fs::Kind::file && now - one.modified > stale)
                    made = made.then([gone = one.where] {
                        return talcite::Promise<void>::all_settled(talcite::fs::erase(gone));
                    });

            return made;
        });
}

}

talcite::Promise<Plan> readied(Plan plan, Search search, talcite::Seam<talcite::ImageProvider> images,
                               std::shared_ptr<Tally> tally) {
    auto ready = std::make_shared<Readying>();

    ready->plan = std::move(plan);
    ready->search = std::move(search);
    ready->images = std::move(images);
    ready->tally = tally ? std::move(tally) : std::make_shared<Tally>();

    for (std::size_t at = 0; at < ready->plan.placements.size(); ++at)
        if (needs(ready->plan.placements[at], ready->search)) ready->wanted.push_back(at);

    ready->flights.resize(lanes);
    ready->tally->done.store(0);
    ready->tally->whole.store(ready->wanted.size());

    const stdfs::path root = ready->plan.library.root;

    return talcite::Promise<void>::all_settled(swept(root)).then([ready] {
        return talcite::Promise<Plan>{[ready](auto resolve, auto reject) {
            ready->resolve = std::move(resolve);
            ready->reject.emplace(std::move(reject));
            ready->running.store(lanes);

            for (std::size_t lane = 0; lane < lanes; ++lane) pumped(ready, lane);
        }};
    });
}

}
