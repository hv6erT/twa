#pragma once

#include <atomic>
#include <chrono>
#include <memory>
#include <optional>
#include <string>

#include "talcite/gauge.hpp"
#include "talcite/span.hpp"
#include "twa/plan.hpp"

namespace twa::ui {

// Pasek postępu, który sam odświeża się co dziesiąte sekundy, czytając `Tally` pisany przez pulę.
// Pętla nie ma zegara, więc prosi o klatkę przez `due()` — jak animacja w podglądzie.
class Tallied : public talcite::ui::Gauge {
public:
    Tallied(int wide, std::shared_ptr<shelf::Tally> tally);

    [[nodiscard]] std::optional<std::chrono::milliseconds> due() const override;

protected:
    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override;

private:
    std::shared_ptr<shelf::Tally> tally_;
};

// Napis nad paskiem: „Dopasowuję 12 z 40", „Pobieram opisy 3 z 8", liczony przy każdej klatce
// z `Tally`, jak sam pasek — pula pisze, pętla czyta. Klatki co dziesiątą sekundy zamawia pasek pod
// nim. Z `over` napis przechodzi w `after`, gdy wołający przestawi etap — tak okno wykonania mówi
// najpierw o opisach i plakatach, a potem o przenosinach, na jednym pasku. Napis z gałęzi `plan`,
// chyba że wołający poda inną (`section`).
class Counted : public talcite::ui::Span {
public:
    Counted(std::shared_ptr<shelf::Tally> tally, const char* key, std::shared_ptr<const std::atomic<bool>> over = {},
            std::string after = {}, const char* section = "plan");

protected:
    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override;

private:
    [[nodiscard]] std::string said() const;

    std::shared_ptr<shelf::Tally> tally_;
    const char* key_;
    const char* section_;
    std::shared_ptr<const std::atomic<bool>> over_;
    std::string after_;
};

}
