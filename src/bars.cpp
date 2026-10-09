#include "bars.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <utility>

#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "twa/lang.hpp"

namespace twa::ui {

// Pola pasków: pozycja menu i pole paska klawiszy, z napisem i literą z `Lang`. Dawniej w talk.cpp
// razem z oknami rozmowy; paski menu i klawiszy to osobna rzecz, więc i osobny plik.

// Pozycja menu z napisem i literą aktywną — dwa osobne wpisy w `Lang` (`panel.rescan.text`,
// `panel.rescan.key`), bo litera jest częścią tłumaczenia: po polsku to inna litera niż po
// angielsku. Litera idzie do `keys()` pozycji, jak wszędzie w talcite; podkreślenie stawia
// talcite na pierwszej takiej literze w napisie.
std::shared_ptr<talcite::ui::MenuItem> itemed(const std::string& said, const std::string& key,
                                              std::string hint) {
    const auto made = std::make_shared<talcite::ui::MenuItem>(said, std::move(hint));

    std::size_t at = 0;

    if (!key.empty()) made->keys().add(talcite::ui::Key{talcite::utf8::decode(key, at)});

    return made;
}

// **Pole bez czynności jest wyłączone.** `tagged` stawia pole martwe, `lively` — włączone,
// a czynność wiesza na nim wołający (`on<PickEvent>`), osobno od budowy, jak na każdym innym
// węźle. Dawniej doing brało czynność jako funkcję i gwarantowało budową, że włączone pole ją
// ma; tę gwarancję trzyma dziś próba, która w każdym ekranie naciska każde włączone pole
// i sprawdza, że ktoś je wziął. Jedna para dla trzech pasków — paneli, podglądu, edytora —
// różnych tylko sekcją `Lang`.
//
// Wyłączone pole rysuje się przygasłe (`talcite.legend.disabled` w skórce wbudowanej biblioteki)
// i **nie odpowiada na swój klawisz** ani na klik. Przedtem pasek obiecywał dziesięć czynności,
// a miał ich sześć: naciśnięcie F2 wysyłało `PickEvent`, którego nikt nie łapał, i zdarzenie
// ginęło w korzeniu. Miejsce w pasku zostaje — jak w MC, gdzie pomoc ma pola 4–9 puste, a nie
// zsunięte — bo numer klawisza ma stać tam, gdzie człowiek go szuka.
std::shared_ptr<talcite::ui::LegendItem> tagged(talcite::ui::Legend& legend, const char* section,
                                                talcite::ui::Code key, const char* text) {
    const auto made = legend.add(talcite::ui::Key{key}, Lang::instance().get(section, text));

    made->enabled(false);

    return made;
}

std::shared_ptr<talcite::ui::LegendItem> lively(talcite::ui::Legend& legend, const char* section,
                                                talcite::ui::Code key, const char* text) {
    const auto made = tagged(legend, section, key, text);

    made->enabled(true);

    return made;
}

// Pole bez napisu i bez czynności: miejsce zostaje, żeby numery stały tam, gdzie człowiek ich
// szuka — jak F6 w podglądzie MC albo pola 4–9 w jego pomocy.
void blank(talcite::ui::Legend& legend, talcite::ui::Code key) {
    (void)legend.add(talcite::ui::Key{key}, "")->enabled(false);
}

}
