#include "circle.hpp"

#include <algorithm>
#include <chrono>
#include <deque>
#include <exception>
#include <map>
#include <optional>
#include <utility>

#include "talcite/random.hpp"
#include "twa/fetch.hpp"
#include "twa/visit.hpp"

#include "reach.hpp"

// **Rozmowy ze znajomymi** (S2c, nasza strona). Trzy rodzaje rozmów, jedna naraz, po kolei:
//
// - **prośba** o znajomość: kod zaproszenia, które na nią pozwala, nasza połowa klucza i nasze
//   adresy; wraca połowa drugiej strony i jej adresy. Kłopot (sieć, wstrzymane) wraca po
//   `Pace::retry`, póki jest słowo; odmowa na stałe zostaje w znajomym z powodem, a słowo znika;
// - **zawołanie** (`ping`) na prośbę człowieka: pod zapamiętanymi adresami i majakiem w tej sieci;
//   wraca to, gdzie znajomy jest teraz. Odmowa `unknown` znaczy, że znajomy nas już nie zna;
// - **pożegnanie** przy usunięciu: na kopii, bo znajomy znika z zapisu od razu, a pożegnanie może
//   potrwać albo nie dojść wcale — wtedy druga strona dowie się przy następnym zawołaniu.
//
// Każdy krok kończy się na pętli demona i bierze znajomego od nowa po znaku — mógł zniknąć w trakcie.
namespace twa::share {

namespace {

using Clock = std::chrono::steady_clock;

enum class Kind : std::uint8_t { ask, call, farewell };

struct Job {
    Kind kind = Kind::ask;
    std::string id;
    std::optional<Friend> gone;
};

std::chrono::sys_seconds now() { return std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()); }

std::string reason_of(const std::exception& why) {
    if (const auto* refusal = dynamic_cast<const Refused*>(&why)) return refusal->reason();

    return why.what();
}

// Odmowa przy zawołaniu znajomego mówi co innego niż przy zaproszeniu: nieznany znak to znajomy,
// który nas już nie zna, a nieudane uzgodnienie — klucze, które się rozeszły.
std::string called_reason(const std::exception& why) {
    const std::string reason = reason_of(why);

    if (reason == "unknown") return "unknown-friend";

    if (reason == "denied") return "wrong-key";

    return reason;
}

}

struct Circle::Held : std::enable_shared_from_this<Held> {
    Held(Kith& kith_given, Taking how_given, codecs::Json json_given, Pace pace_given, talcite::Loop& loop_given)
        : kith(kith_given), how(std::move(how_given)), json(std::move(json_given)), pace(pace_given), loop(loop_given) {}

    void synced(const std::vector<Friend>& all) {
        const Clock::time_point at = Clock::now();

        for (const Friend& one : all) {
            if (bond(one) != Bond::asking || queued(Kind::ask, one.id)) continue;

            if (const auto later = next_try.find(one.id); later != next_try.end() && at < later->second) continue;

            jobs.push_back(Job{Kind::ask, one.id, std::nullopt});
        }

        next();
    }

    [[nodiscard]] bool queued(Kind kind, const std::string& id) const {
        if (current && current->kind == kind && current->id == id) return true;

        return std::any_of(jobs.begin(), jobs.end(), [kind, &id](const Job& one) { return one.kind == kind && one.id == id; });
    }

    void next() {
        if (current || jobs.empty() || closed) return;

        current = std::move(jobs.front());
        jobs.pop_front();

        if (current->kind == Kind::ask) return asked();

        if (current->kind == Kind::call) return called();

        farewelled();
    }

    void finished() {
        current.reset();
        working.reset();
        next();
    }

    void step(talcite::Promise<void> one) {
        working.emplace(one);
        one.start();
    }

    void asked() {
        Friend* one = kith.kin(current->id);

        if (one == nullptr || bond(*one) != Bond::asking) return finished();

        const std::string id = one->id;
        const Code code = one->code;
        const std::vector<std::string> before = one->reaches;
        const std::string person = kith.person();
        const Bearings ours = kith.bearings();
        const talcite::Bytes mine = talcite::random(friend_key_size);
        const Taking kept = how;
        const codecs::Json coder = json;
        const std::weak_ptr<Held> weak = weak_from_this();

        step(whereabouts(before, code.label, false, kept, coder)
                 .then([code, person, kept, coder](std::vector<talcite::net::Address> found) {
                     return visited(std::move(found), code, person, kept, coder);
                 })
                 .then([id, mine, ours](Reached reached) {
                     return reached.visit.befriend(id, mine, ours).then([reached](Befriended got) mutable {
                         reached.visit.close();

                         return std::pair{reached.where, std::move(got)};
                     });
                 })
                 .on(loop)
                 .then([weak, id, mine](const std::pair<talcite::net::Address, Befriended>& got) {
                     const std::shared_ptr<Held> self = weak.lock();

                     if (!self) return;

                     if (Friend* one = self->kith.kin(id); one != nullptr && bond(*one) == Bond::asking) {
                         std::vector<std::string> told{got.first.spelled()};

                         told.insert(told.end(), got.second.reaches.begin(), got.second.reaches.end());

                         one->key = friend_key(id, mine, got.second.half);
                         one->code.word.assign(one->code.word.size(), '\0');
                         one->code.word.clear();
                         one->reaches = remembered(one->reaches, told);
                         one->seen = now();
                         one->trouble.clear();
                         self->next_try.erase(id);
                         self->kith.friended();
                     }

                     self->finished();
                 })
                 .fail([weak, id](const std::exception& why) {
                     const std::shared_ptr<Held> self = weak.lock();

                     if (!self) return;

                     if (Friend* one = self->kith.kin(id); one != nullptr && bond(*one) == Bond::asking) {
                         const std::string reason = reason_of(why);

                         if (dynamic_cast<const Refused*>(&why) != nullptr && lasting(reason)) {
                             one->refusal = reason;
                             one->code.word.assign(one->code.word.size(), '\0');
                             one->code.word.clear();
                         } else {
                             one->trouble = reason;
                             self->next_try[id] = Clock::now() + self->pace.retry;
                         }

                         self->kith.friended();
                     }

                     self->finished();
                 }));
    }

    void called() {
        Friend* one = kith.kin(current->id);

        if (one == nullptr || bond(*one) != Bond::agreed) return finished();

        const std::string id = one->id;
        const Kin knock{id, one->key};
        const std::string person = kith.person();
        const Bearings ours = kith.bearings();
        const Taking kept = how;
        const codecs::Json coder = json;
        const std::weak_ptr<Held> weak = weak_from_this();

        step(whereabouts(one->reaches, friend_label(id), true, kept, coder)
                 .then([knock, person, kept, coder](std::vector<talcite::net::Address> found) {
                     return visited(std::move(found), knock, person, kept, coder);
                 })
                 .then([ours](Reached reached) {
                     return reached.visit.pinged(ours).then([reached](std::vector<std::string> theirs) mutable {
                         reached.visit.close();

                         std::vector<std::string> told{reached.where.spelled()};

                         told.insert(told.end(), theirs.begin(), theirs.end());

                         return told;
                     });
                 })
                 .on(loop)
                 .then([weak, id](const std::vector<std::string>& told) {
                     const std::shared_ptr<Held> self = weak.lock();

                     if (!self) return;

                     if (Friend* one = self->kith.kin(id); one != nullptr && bond(*one) == Bond::agreed) {
                         one->reaches = remembered(one->reaches, told);
                         one->seen = now();
                         one->trouble.clear();
                         self->kith.friended();
                     }

                     self->finished();
                 })
                 .fail([weak, id](const std::exception& why) {
                     const std::shared_ptr<Held> self = weak.lock();

                     if (!self) return;

                     if (Friend* one = self->kith.kin(id); one != nullptr && bond(*one) == Bond::agreed) {
                         one->trouble = called_reason(why);
                         self->kith.friended();
                     }

                     self->finished();
                 }));
    }

    void farewelled() {
        if (!current->gone || bond(*current->gone) != Bond::agreed) return finished();

        const Friend& gone = *current->gone;
        const Kin knock{gone.id, gone.key};
        const std::string person = kith.person();
        const Taking kept = how;
        const codecs::Json coder = json;
        const std::weak_ptr<Held> weak = weak_from_this();

        step(whereabouts(gone.reaches, friend_label(gone.id), true, kept, coder)
                 .then([knock, person, kept, coder](std::vector<talcite::net::Address> found) {
                     return visited(std::move(found), knock, person, kept, coder);
                 })
                 .then([](Reached reached) {
                     return reached.visit.unfriend().then([reached]() mutable { reached.visit.close(); });
                 })
                 .on(loop)
                 .then([weak] {
                     if (const std::shared_ptr<Held> self = weak.lock()) self->finished();
                 })
                 .fail([weak](const std::exception&) {
                     if (const std::shared_ptr<Held> self = weak.lock()) self->finished();
                 }));
    }

    Kith& kith;
    Taking how;
    codecs::Json json;
    Pace pace;
    talcite::Loop& loop;

    std::deque<Job> jobs;
    std::optional<Job> current;
    std::optional<talcite::Promise<void>> working;
    std::map<std::string, Clock::time_point> next_try;
    bool closed = false;
};

Circle::Circle(Kith& kith, Taking how, codecs::Json json, Pace pace, talcite::Loop& loop)
    : held_(std::make_shared<Held>(kith, std::move(how), std::move(json), pace, loop)) {}

void Circle::synced(const std::vector<Friend>& all) { held_->synced(all); }

void Circle::called(const std::string& id) {
    if (held_->queued(Kind::call, id)) return;

    held_->jobs.push_back(Job{Kind::call, id, std::nullopt});
    held_->next();
}

void Circle::farewell(Friend gone) {
    held_->jobs.push_back(Job{Kind::farewell, gone.id, std::move(gone)});
    held_->next();
}

talcite::Promise<std::vector<Shared>> Circle::surveyed(Friend known, std::string box) {
    const Kin knock{known.id, known.key};
    const std::string person = held_->kith.person();
    const Taking kept = held_->how;
    const codecs::Json coder = held_->json;

    return whereabouts(known.reaches, friend_label(known.id), true, kept, coder)
        .then([knock, person, kept, coder](std::vector<talcite::net::Address> found) {
            return visited(std::move(found), knock, person, kept, coder);
        })
        .then([box = std::move(box)](Reached reached) {
            return reached.visit.opened(box).then([reached](std::vector<Shared> forest) mutable {
                reached.visit.close();

                return forest;
            });
        });
}

talcite::Promise<void> Circle::told(Friend known, talcite::json::Object head) {
    const Kin knock{known.id, known.key};
    const std::string person = held_->kith.person();
    const Taking kept = held_->how;
    const codecs::Json coder = held_->json;

    return whereabouts(known.reaches, friend_label(known.id), true, kept, coder)
        .then([knock, person, kept, coder](std::vector<talcite::net::Address> found) {
            return visited(std::move(found), knock, person, kept, coder);
        })
        .then([head = std::move(head)](Reached reached) {
            return reached.visit.asked(head).then([reached](const talcite::json::Value&) mutable { reached.visit.close(); });
        });
}

bool Circle::working() const { return held_->current.has_value() || !held_->jobs.empty(); }

void Circle::close() {
    held_->closed = true;
    held_->jobs.clear();

    if (held_->working) held_->working->cancel();

    held_->working.reset();
    held_->current.reset();
}

}
