#include "twa/plan.hpp"

#include <utility>
#include <vector>

// **Soczewka** (L4): co Alt+U zrobiłby z każdą pozycją biblioteki, policzone przy samym wejściu do
// niej, bez ruszania czegokolwiek. To jest **plan bez sieci** — ta sama droga, którą idzie
// porządkowanie (`planned`, potem `matched`), tylko dopasowanie ma `offline`: odpowiada sama pamięć
// z `.twa/matches.json`, źródła nie słyszą pytania, a pamięć nie zmienia się na dysku. Dzięki temu
// soczewka i okno planu mówią to samo — jedna prawda, a nie dwie reguły, które mogą się rozjechać.
//
// Z planu na wiersze (`judged`) idzie osobno, czystą funkcją: stan pozycji, tożsamość, za którą idzie
// (kandydat wybrany albo rozstrzygający — w języku z ustawień), ilu jest kandydatów i dokąd pozycja by
// poszła. Pozycja z kilku miejsc (serial z paczką i odcinkami luzem) daje wiersz każdemu z nich.
namespace twa::shelf {

talcite::Promise<Plan> reckoned(Library on, codecs::Readers readers, Search search, codecs::Json json) {
    search.offline = true;

    return planned(std::move(on), std::move(readers))
        .then([search = std::move(search), json = std::move(json)](Plan made) mutable {
            return matched(std::move(made), std::move(search), std::move(json));
        });
}

std::vector<Judgment> judged(const Plan& plan) {
    std::vector<Judgment> made;

    for (const Placement& one : plan.placements) {
        Judgment each;

        each.from = one.from;
        each.standing = one.standing;
        each.candidates = one.candidates.size();
        each.to = one.to;

        if (one.chosen && *one.chosen < one.candidates.size()) each.identity = one.candidates[*one.chosen].candidate.card.identity;

        made.push_back(each);

        for (const std::filesystem::path& also : one.along) {
            Judgment piece = each;

            piece.from = also;

            made.push_back(std::move(piece));
        }

        for (const Part& part : one.parts) {
            if (part.from == one.from) continue;

            Judgment piece = each;

            piece.from = part.from;

            made.push_back(std::move(piece));
        }
    }

    return made;
}

}
