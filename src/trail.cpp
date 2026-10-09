#include "twa/trail.hpp"

#include <algorithm>
#include <cstddef>
#include <stdexcept>
#include <utility>

namespace twa::ui {

namespace stdfs = std::filesystem;

// Ślad wędrówki: zbiór o słowniku `Children` i `Options` z talcite, tyle że jego numer nie jest
// „wybraną pozycją", a kursorem wędrówki po przeszłości — i dlatego stoi obok tamtego szeregu,
// a nie w nim.
bool Trail::contains(const stdfs::path& one) const {
    return std::find(inside_.begin(), inside_.end(), one) != inside_.end();
}

const stdfs::path& Trail::operator[](std::size_t which) const {
    if (which >= inside_.size()) throw std::out_of_range{"twa::ui::Trail: no such place"};

    return inside_[which];
}

const stdfs::path& Trail::front() const {
    if (inside_.empty()) throw std::out_of_range{"twa::ui::Trail: no places"};

    return inside_.front();
}

const stdfs::path& Trail::back() const {
    if (inside_.empty()) throw std::out_of_range{"twa::ui::Trail: no places"};

    return inside_.back();
}

// Kursor jak w talcite: numer pozycji albo nic, gdy śladu nie ma — bez umownego zera, które przy
// pustym śladzie wskazywałoby miejsce, którego nie ma.
std::optional<std::size_t> Trail::which() const {
    if (inside_.empty()) return std::nullopt;

    return at_;
}

const stdfs::path* Trail::current() const { return inside_.empty() ? nullptr : &inside_[at_]; }

void Trail::clear() {
    inside_.clear();
    at_ = 0;
}

// Jedno słowo na kursor, jak w talcite: `step` znaczy „przesuń kursor po zbiorze, na którym
// stoisz" — tak samo w tabeli, w zasłonie i na stronie. Oddaje, czy było dokąd.
//
// Przestawia **zanim wiadomo, czy wejście się uda**, i to jest nośne, nie niechlujne: `went`
// rozpoznaje chodzenie po śladzie właśnie po tym, że kursor już tam stoi, i dzięki temu nie ucina
// gałęzi „naprzód". Katalog, którego już nie ma, zostawia kursor przestawiony — ślad jest zapisem
// wędrówki, a nie obietnicą, że wszystko dalej stoi.
bool Trail::step(int much) {
    if (inside_.empty()) return false;

    const auto last = static_cast<std::ptrdiff_t>(inside_.size()) - 1;
    const auto made =
        std::clamp(static_cast<std::ptrdiff_t>(at_) + much, std::ptrdiff_t{0}, last);

    if (made == static_cast<std::ptrdiff_t>(at_)) return false;

    at_ = static_cast<std::size_t>(made);

    return true;
}

// Dopisanie z ucięciem tego, co było „naprzód": wejście gdzie indziej po cofnięciu się zamyka
// tamtą gałąź, jak w przeglądarce. Wejście tam, gdzie już stoimy, nie jest wędrówką — a właśnie
// tak wygląda odświeżenie panelu i przejście po samym śladzie.
void Trail::went(stdfs::path where) {
    if (!inside_.empty() && inside_[at_] == where) return;

    if (!inside_.empty()) inside_.erase(inside_.begin() + static_cast<std::ptrdiff_t>(at_) + 1,
                                        inside_.end());

    inside_.push_back(std::move(where));

    at_ = inside_.size() - 1;
}

// Ślad wczytany z poprzedniego uruchomienia (`Session`): kursor na ostatnim miejscu, bo tam panel
// staje. Puste miejsca to „Ten komputer" — też miejsce wędrówki.
void Trail::laid(std::vector<stdfs::path> given) {
    inside_ = std::move(given);
    at_ = inside_.empty() ? 0 : inside_.size() - 1;
}

}
