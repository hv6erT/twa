#include "twa/sizes.hpp"

#include <array>
#include <cmath>
#include <string>
#include <utility>

#include "twa/lang.hpp"

// **Zapis rozmiarów** (U5) — jeden dla kolumny rozmiaru, „Ten komputer" i ramki podglądu i edytora.
// Trzy ustawienia: postać (`panel.sizes`: cała liczba albo krótka), dzielnik (`panel.units`: 1024
// albo 1000) i przedrostki (`panel.prefixes`: jak w MC albo według normy). Wybór żyje w programie
// raz, jak język (`Lang`): ustawia go ekran paneli z ustawień, a czyta każde miejsce, które rozmiar
// pokazuje — także ramka podglądu, która ustawień nie zna. Separator dziesiętny mówi język
// (`meta.decimal`).
namespace twa::ui {

namespace {

Sizes chosen;

// Przedrostek kroku `step` (1 — kilo, 4 — tera, 6 — eksa: dalej `uintmax_t` nie sięga). Przy 1024
// w MC wielkie litery, przy 1000 małe (opcja jednostek SI w MC); według normy przedrostki dwójkowe
// IEC (Ki, Mi, Gi, Ti) i dziesiętne SI (k, M, G, T) — wtedy z samego zapisu widać, przez co dzielono.
std::string_view prefix(int step, const Sizes& how) {
    static constexpr std::array<std::string_view, 7> mc_binary{"", "K", "M", "G", "T", "P", "E"};
    static constexpr std::array<std::string_view, 7> mc_decimal{"", "k", "m", "g", "t", "p", "e"};
    static constexpr std::array<std::string_view, 7> norm_binary{"", "Ki", "Mi", "Gi", "Ti", "Pi", "Ei"};
    static constexpr std::array<std::string_view, 7> norm_decimal{"", "k", "M", "G", "T", "P", "E"};

    const auto& which = how.norm ? (how.thousand ? norm_decimal : norm_binary) : (how.thousand ? mc_decimal : mc_binary);

    return which[static_cast<std::size_t>(step)];
}

// Postać krótka: liczba z co najwyżej trzema cyframi przed przecinkiem, poniżej 100 z jednym
// miejscem po nim, w najmniejszej jednostce, w której mieści się poniżej tysiąca. Zaokrąglenie,
// które dałoby tysiąc (999,6 → 1000), idzie do następnej jednostki.
std::pair<std::string, int> briefly(std::uintmax_t much, const Sizes& how, std::string_view point) {
    if (much < 1000) return {std::to_string(much), 0};

    const double base = how.thousand ? 1000.0 : 1024.0;

    double value = static_cast<double>(much);
    int step = 0;

    while (value >= 1000.0 && step < 6) {
        value /= base;
        ++step;
    }

    for (;;) {
        if (const long long tenths = std::llround(value * 10.0); tenths < 1000)
            return {std::to_string(tenths / 10) + std::string{point} + std::to_string(tenths % 10), step};

        if (const long long whole = std::llround(value); whole < 1000 || step == 6) return {std::to_string(whole), step};

        value /= base;
        ++step;
    }
}

}

void sizes(Sizes given) { chosen = given; }

const Sizes& sizes() { return chosen; }

// **Rozmiar w kolumnie** na `room` kratek. Postać długa jak `size_trunc_len` w MC: cała liczba,
// dopóki mieści się w polu, potem następna jednostka (dzielenie bez zaokrąglenia, jak dotąd).
// Postać krótka — `briefly`. Separator dziesiętny z języka.
std::string sized(std::uintmax_t much, int room, const Sizes& how, std::string_view point) {
    if (how.brief) {
        const auto [number, step] = briefly(much, how, point);

        return number + std::string{prefix(step, how)};
    }

    const std::uintmax_t base = how.thousand ? 1000 : 1024;

    std::string made = std::to_string(much);

    for (int step = 1; step <= 6; ++step) {
        if (static_cast<int>(made.size()) <= room) return made;

        much /= base;
        made = std::to_string(much) + std::string{prefix(step, how)};
    }

    return made;
}

std::string sized(std::uintmax_t much, int room) { return sized(much, room, chosen, Lang::instance().get("meta", "decimal")); }

// **Rozmiar w ramce** podglądu i edytora: miejsca jest dość, więc zawsze postać krótka, z jednostką
// „B" i odstępem — „12,3 MiB", „12,9 MB", „512 B". Przedrostki i dzielnik z ustawień.
std::string spoken(std::uintmax_t much, const Sizes& how, std::string_view point) {
    const auto [number, step] = briefly(much, how, point);

    return number + " " + std::string{prefix(step, how)} + "B";
}

std::string spoken(std::uintmax_t much) { return spoken(much, chosen, Lang::instance().get("meta", "decimal")); }

}
