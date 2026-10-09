#include "pictures.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <exception>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "guarded.hpp"

// **Plakat, zanim trafi do biblioteki** (4.6): to, co przyszło z sieci, musi być JPEG-iem albo
// PNG-iem po pierwszych bajtach, zmieścić się w granicy rozmiaru i zdekodować — tą samą drogą
// i z tą samą granicą pikseli co podgląd F3. Sprawdzenie nie ufa ani nagłówkom HTTP, ani
// rozszerzeniu z adresu: rozszerzenie pliku bierze się z tego, czym bajty są. Nic pobranego nie jest
// uruchamiane ani otwierane cudzym programem.
namespace twa::shelf {

namespace {

constexpr std::array<unsigned char, 3> jpeg{0xFF, 0xD8, 0xFF};
constexpr std::array<unsigned char, 8> png{0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};

// Przedrostek: porównanie staje na krótszym z dwóch, więc bajtów za mało to po prostu „nie ten".
template <std::size_t Many>
bool starts(const talcite::Bytes& got, const std::array<unsigned char, Many>& with) {
    return std::mismatch(with.begin(), with.end(), got.begin(), got.end(), [](unsigned char one, std::byte other) {
               return one == static_cast<unsigned char>(other);
           }).first == with.end();
}

}

namespace {

// Kolejne źródło po odmowie poprzedniego; po ostatnim — odmowa „nie ma plakatu".
talcite::Promise<talcite::Bytes> asked_for(std::vector<talcite::Seam<Source>> these, std::size_t at, Candidate one) {
    if (at >= these.size())
        return talcite::Promise<talcite::Bytes>{[](auto, auto reject) {
            reject(std::make_exception_ptr(std::runtime_error{"No source has a poster for the candidate."}));
        }};

    const talcite::Seam<Source> each = these[at];
    const auto got = std::make_shared<std::optional<talcite::Bytes>>();

    talcite::Promise<void> tried =
        guarded<talcite::Bytes>([&each, &one] { return each.provider().poster(one); }).then([got](talcite::Bytes made) {
            *got = std::move(made);
        });

    return talcite::Promise<void>::all_settled(std::move(tried))
        .then([got, these = std::move(these), at, one]() -> talcite::Promise<talcite::Bytes> {
            if (*got) return talcite::Promise<talcite::Bytes>{[made = std::move(**got)](auto resolve, auto) mutable { resolve(std::move(made)); }};

            return asked_for(these, at + 1, one);
        });
}

}

std::string ending_of(const talcite::Bytes& got) {
    if (starts(got, jpeg)) return ".jpg";

    if (starts(got, png)) return ".png";

    return {};
}

std::string proven(const talcite::Bytes& got, const talcite::Seam<talcite::ImageProvider>& images) {
    if (got.size() > poster_most) throw std::runtime_error{"The poster is too large."};

    const std::string ending = ending_of(got);

    if (ending.empty()) throw std::runtime_error{"The poster is neither JPEG nor PNG."};

    // Bez dekodera `decoded` rzuca — plakat, którego nie ma czym sprawdzić, nie przechodzi.
    bool held = false;

    try {
        held = images.decoded(got, 1).held();
    } catch (const std::exception&) {
        held = false;
    }

    if (!held) throw std::runtime_error{"The poster does not decode."};

    return ending;
}

// **Plakat od tego, kto go ma.** Adres plakatu umie pobrać tylko źródło, które go dało — prowadzące
// albo to, od którego plakat przeszedł przy zlewaniu (`pictured`). Bez adresu pytamy po kolei źródła,
// które po identyfikatorach karty mają dla niej obraz (`pictures`), i bierzemy pierwszy, który przyjdzie.
talcite::Promise<talcite::Bytes> posted(const Search& search, const Candidate& one) {
    const std::string owner = one.pictured.empty() ? one.source : one.pictured;

    if (!one.poster.empty())
        for (const talcite::Seam<Source>& each : search.sources)
            if (each.provider().id() == owner)
                return guarded<talcite::Bytes>([&each, &one] { return each.provider().poster(one); });

    std::vector<talcite::Seam<Source>> picturing;

    for (const talcite::Seam<Source>& each : search.sources)
        if (each.provider().pictures(one.card)) picturing.push_back(each);

    return asked_for(std::move(picturing), 0, one);
}

bool picturable(const Search& search, const Candidate& one) {
    return !one.poster.empty() ||
           std::any_of(search.sources.begin(), search.sources.end(),
                       [&one](const talcite::Seam<Source>& each) { return each.provider().pictures(one.card); });
}

std::string_view pictured_as(Kind kind) { return kind == Kind::album ? "folder" : "poster"; }

}
