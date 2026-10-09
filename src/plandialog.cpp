#include "twa/plandialog.hpp"

#include <algorithm>
#include <chrono>
#include <format>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
#include <version>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/diff.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/modals.hpp"
#include "talcite/promise.hpp"
#include "talcite/span.hpp"
#include "talcite/tick.hpp"
#include "twa/candidatesdialog.hpp"
#include "twa/lang.hpp"
#include "cells.hpp"

#include "den.hpp"
#include "drafts.hpp"
#include "dialogs.hpp"
#include "pictures.hpp"
#include "planrows.hpp"
#include "promises.hpp"
#include "serials.hpp"
#include "text.hpp"

// **Okno planu to widok różnic**: po lewej, co jest teraz, po prawej, co będzie po wykonaniu — jak
// przegląd zmian w GitHubie. Pozycja to kawałek widoku (`DiffHunk`): pierwszy wiersz to przenosiny
// samej pozycji (katalogu filmu albo pliku wideo), następne — plików towarzyszących, schowane za
// „+N" do rozwinięcia. Pozycje stoją w sekcjach: pewne, do potwierdzenia, kolizje, nieznane; te,
// które są w porządku, mają sam nagłówek z liczbą. Pewne startują zaznaczone, do potwierdzenia nie,
// kolizje i nieznane nie mają pola — nie ma czego wykonać. Wiersz pod widokiem mówi, skąd wzięło
// się rozpoznanie pozycji pod kursorem.
//
// Okno plan tylko **wybiera**: `chosen()` oddaje kopię planu z samymi zaznaczonymi pozycjami jako
// pewnymi, bo `carried` wykonuje wyłącznie pewne, a `plan()` — cały plan z wyborami człowieka, do
// pamięci dopasowania. Wykonuje wołający. Enter na pozycji otwiera kandydatów (`CandidatesDialog`),
// gdy okno dostało szukanie; wybór liczy plan od nowa (`chosen`) i widok staje na nowo.
namespace twa::ui {

// Gałąź napisów: porządkowanie mówi swoimi (`plan`), cofnięcie i ponowienie — swoimi tam, gdzie
// mówią co innego (sekcja pewnych, prawa strona, przycisk, wynik); reszta jest wspólna.
const char* branch(shelf::Cause cause) {
    switch (cause) {
        case shelf::Cause::undo: return "undo";
        case shelf::Cause::redo: return "redo";
        case shelf::Cause::drop: return "drop";
        default: return "plan";
    }
}

namespace {

// Nagłówek sekcji nie jest pozycją planu.
constexpr std::size_t heading = SIZE_MAX;

// Najmniej wierszy widoku planu — krótki plan nie zmienia okna w pasek.
constexpr int plan_least = 8;

// Ścieżka tak, jak pisze ją system — na Windows z ukośnikiem wstecznym, także wtedy, gdy przyszła
// zapisana ukośnikami (z pliku wpisu historii albo z przenośnej nazwy).
std::string spelled(const std::filesystem::path& one) {
    std::filesystem::path made = one;

    made.make_preferred();

    return talcite::fs::to_string(made);
}

talcite::ui::DiffRow paired(const std::string& left, const std::string& right) {
    auto [one, two] = talcite::ui::diffed(left, right);

    return talcite::ui::DiffRow{std::move(one), std::move(two)};
}

// Ścieżka spod katalogu `was` przeniesiona pod `now`; spoza niego — bez zmian.
std::filesystem::path moved_under(const std::filesystem::path& one, const std::filesystem::path& was,
                                  const std::filesystem::path& now) {
    const std::filesystem::path relative = one.lexically_relative(was);

    if (relative.empty() || relative == "." || *relative.begin() == "..") return one;

    return now / relative;
}

// Plik (NFO, plakat) od katalogu odróżnia rodzaj z rozszerzenia — katalog pozycji go nie ma.
std::string named_as(const std::filesystem::path& one) {
    return shelf::media(one) == shelf::Media::other ? spelled(one / "") : spelled(one);
}

// Wiersz tego, co znika z drzewa — do kosza.
talcite::ui::DiffRow gone(const std::filesystem::path& one) {
    return talcite::ui::DiffRow{talcite::ui::diffed(named_as(one), "").first, std::nullopt};
}

// Wiersz tego, co przybywa — z kosza, z `incoming`, nowe NFO.
talcite::ui::DiffRow arrived(const std::filesystem::path& one) {
    return talcite::ui::DiffRow{std::nullopt, talcite::ui::diffed("", named_as(one)).second};
}

// Czy krok leży pod ścieżką (w katalogu, który ona nazywa).
bool beneath(const std::filesystem::path& one, const std::filesystem::path& folder) {
    const std::filesystem::path relative = one.lexically_relative(folder);

    return !relative.empty() && relative != "." && *relative.begin() != "..";
}


struct Section {
    shelf::Standing standing;
    const char* key;
    const char* role;
    bool tickable;
};

constexpr std::array<Section, 4> sections{{
    {shelf::Standing::certain, "certain", "", true},
    {shelf::Standing::doubtful, "doubtful", "twa.plan.doubtful", true},
    {shelf::Standing::clashing, "clashing", "twa.plan.clash", false},
    {shelf::Standing::unknown, "unknown", "twa.plan.unknown", false},
}};

// Nagłówek sekcji z liczbą pozycji — jeden dla okna i raportu. Wrzucenie (L8), pewne i nieznane
// mówią gałęzią przyczyny; do potwierdzenia i kolizje — wspólnymi napisami planu.
std::string headed(const shelf::Plan& plan, const Section& section, std::size_t many) {
    const bool own = plan.cause == shelf::Cause::drop || section.standing == shelf::Standing::certain ||
                     section.standing == shelf::Standing::unknown;

    return filled(Lang::instance().get(own ? branch(plan.cause) : "plan", section.key), {std::to_string(many)});
}

const char* certainty_key(shelf::Certainty one) {
    switch (one) {
        case shelf::Certainty::high: return "high";
        case shelf::Certainty::fair: return "fair";
        case shelf::Certainty::low: return "low";
    }

    return "low";
}

const char* doubt_key(shelf::Doubt one) {
    switch (one) {
        case shelf::Doubt::parts_many: return "many";
        case shelf::Doubt::parts_mixed: return "mixed";
        case shelf::Doubt::tags_mixed: return "discord";
        case shelf::Doubt::tags_unlike: return "unlike";
    }

    return "many";
}

const char* evidence_key(shelf::Evidence one) {
    switch (one) {
        case shelf::Evidence::name: return "name";
        case shelf::Evidence::folder: return "folder";
        case shelf::Evidence::nfo: return "nfo";
        case shelf::Evidence::ids: return "ids";
        case shelf::Evidence::tags: return "tags";
    }

    return "name";
}

// Kandydat w wierszu pochodzenia: tytuł, a w nawiasie oryginalny, gdy inny, i rok —
// „Gorączka (Heat, 1995)", a album z wykonawcą przed tytułem — „Pink Floyd — The Wall (1979)". Pusty
// oryginalny nie dokłada do nawiasu nic, więc nie trzeba go osobno odsiewać.
std::string named(const shelf::Candidate& one) {
    std::string inside;

    if (const std::string* original = one.card.description.get<std::string>(shelf::Trait::original);
        original != nullptr && *original != one.card.identity.title)
        inside = *original;

    if (one.card.identity.years.from.has_value()) {
        if (!inside.empty()) inside += ", ";

        inside += std::to_string(*one.card.identity.years.from);
    }

    const std::string title =
        one.card.identity.by.empty() ? one.card.identity.title : one.card.identity.by + " — " + one.card.identity.title;

    return inside.empty() ? title : title + " (" + inside + ")";
}

// Źródła kandydatów pozycji nazwami z `Lang`, każde raz, w kolejności pierwszego wystąpienia.
std::string sourced(const std::vector<shelf::Ranked>& all, const Lang& said) {
    std::vector<std::string> seen;
    std::string made;

    for (const shelf::Ranked& one : all) {
        if (std::find(seen.begin(), seen.end(), one.candidate.source) != seen.end()) continue;

        seen.push_back(one.candidate.source);

        if (!made.empty()) made += ", ";

        made += said.get("sources", one.candidate.source);
    }

    return made;
}

// Skąd kandydat: źródło prowadzące i te, które zlały się w niego, nazwami z `Lang`, każde raz.
std::string whence_of(const shelf::Candidate& one, const Lang& said) {
    std::vector<std::string> seen{one.source};

    for (const std::string& key : one.also)
        if (const std::string source = key.substr(0, key.find(':')); std::find(seen.begin(), seen.end(), source) == seen.end())
            seen.push_back(source);

    std::string made;

    for (const std::string& source : seen) made += (made.empty() ? "" : ", ") + said.get("sources", source);

    return made;
}

// Wiersz pod widokiem dla pozycji pod kursorem: czym jest i skąd to wiadomo, dokąd nie da się jej
// przenieść albo że nie wiadomo, czym jest. Pozycja idąca za kandydatem ze źródła mówi, za którym,
// skąd i czy wybrał go program (ze zgodnością), czy człowiek; pozycja z kandydatami, z których
// żaden nie rozstrzyga, mówi o nich po rozpoznaniu z dysku.
std::string described(const shelf::Placement& one, const shelf::Plan& plan, const Lang& said) {
    const shelf::Cause cause = plan.cause;

    // Kolizja jest zawsze w miejscu docelowym pozycji: plan zbiera je po `to`. Serial ma kolizje
    // odcinków — mówi o nich niżej, liczbą.
    if (one.standing == shelf::Standing::clashing && !shelf::episodic(one))
        return filled(said.get("plan", "clash"), {spelled(one.to)});

    // Cofnięcie i ponowienie nie rozpoznają niczego — mówią, dokąd rzecz wraca, albo że jej już nie ma.
    if (cause != shelf::Cause::tidy && cause != shelf::Cause::drop) {
        if (one.standing == shelf::Standing::unknown) return said.get("plan", "vanished");

        return filled(said.get(branch(cause), "went"), {spelled(one.to)});
    }

    if (one.chosen.has_value() && *one.chosen < one.candidates.size()) {
        const shelf::Ranked& picked = one.candidates[*one.chosen];
        const std::string whence = whence_of(picked.candidate, said);

        if (one.confirmed) return filled(said.get("plan", "picked"), {named(picked.candidate), whence});

        return filled(said.get("plan", "matched"),
                      {named(picked.candidate), whence, std::to_string(std::lround(picked.score * 100.0))});
    }

    if (!one.recognition.has_value()) return said.get("plan", "stranger");

    const shelf::Recognition& known = *one.recognition;

    // Album mówi też wykonawcą — „Pink Floyd — The Wall (1979)", bo sam tytuł nie odróżnia albumów.
    std::string title = known.identity.by.empty() ? known.identity.title : known.identity.by + " — " + known.identity.title;

    if (known.identity.years.from.has_value()) title += " (" + std::to_string(*known.identity.years.from) + ")";

    std::string whence;

    for (const shelf::Evidence evidence : known.evidence) {
        if (!whence.empty()) whence += ", ";

        whence += said.get("plan", "evidence", evidence_key(evidence));
    }

    // Zdanie dla człowieka (U2): najpierw skąd to wiadomo, potem jak pewnie — „rozpoznane z nazwy
    // pliku, pewność średnia", a nie słowa programu.
    std::string made = filled(said.get("plan", "described"),
                              {title, whence, said.get("plan", "certainty", certainty_key(known.certainty))});

    // Album (L12d): ile utworów niesie.
    if (!one.parts.empty() && !shelf::episodic(one)) made += filled(said.get("plan", "tracks"), {std::to_string(one.parts.size())});

    // Serial (L9a): ile odcinków niesie i ile z nich zostaje, bo ich miejsce jest zajęte.
    if (shelf::episodic(one)) {
        made += filled(said.get("plan", "episodes"), {std::to_string(one.parts.size())});

        const auto collided = std::count_if(plan.clashes.begin(), plan.clashes.end(), [&one](const shelf::Clash& clash) {
            return std::any_of(one.parts.begin(), one.parts.end(), [&clash](const shelf::Part& part) {
                return std::find(clash.from.begin(), clash.from.end(), part.from) != clash.from.end();
            });
        });

        if (collided > 0) made += filled(said.get("plan", "collided"), {std::to_string(collided)});
    }

    // Zatory Pleksa (L11c): za dużo części albo części w różnych formatach; przy albumie (L12d) —
    // znaczniki niezgodne między utworami albo inne niż nazwa katalogu.
    for (const shelf::Doubt doubt : one.doubts) made += said.get("plan", "doubt", doubt_key(doubt));

    if (one.confirmed && !one.candidates.empty())
        return filled(said.get("plan", "rejected"), {made, sourced(one.candidates, said)});

    if (!one.candidates.empty())
        made = filled(said.get("plan", "undecided"),
                      {made, sourced(one.candidates, said), std::to_string(one.candidates.size())});

    return made;
}

// Kłopoty ze źródłami jednym zdaniem każdy, w kolejności, w jakiej przyszły.
std::string hitched(const std::vector<shelf::Hitch>& all, const Lang& said) {
    std::string made;

    for (const shelf::Hitch& one : all) {
        if (!made.empty()) made += '\n';

        // Uścisk TLS z powodem: źródło, zdanie o serwerze i to, co zostało z planem.
        if (one.secure != talcite::net::TlsTrouble::Why::other) {
            made += filled(said.get("plan", "hitch", "secured"), {one.source, handshaken(one.secure, one.host, said)});

            continue;
        }

        const char* key = one.why == shelf::SourceTrouble::Why::keyless   ? "keyless"
                          : one.why == shelf::SourceTrouble::Why::refused ? "refused"
                                                                           : "broken";

        made += filled(said.get("plan", "hitch", key), {one.source});
    }

    return made;
}

}

// **Wiersze wrzucenia** (L8): pozycja to jej przyniesione pliki, każdy wierszem „skąd → dokąd".
// Lewa strona mówi ścieżką od katalogu, w którym rzecz leżała (`Heat.1995/heat.mkv`), a gdy pozycji
// nie znamy — jak w historii — samą nazwą. Katalog przyniesiony w całości stoi pierwszym wierszem
// „katalog → katalog"; podkatalogi wynikają z plików. Plakat z `incoming` i nowe NFO przybywają.
std::vector<talcite::ui::DiffRow> brought_rows(const shelf::Placement& one) {
    const std::filesystem::path base = one.from.parent_path();

    const auto side = [&base](const std::filesystem::path& origin) {
        return base.empty() ? spelled(origin.filename()) : spelled(origin.lexically_relative(base));
    };

    // Katalog poznaje się po krokach, nie po dysku — okno dysku nie czyta: pliki pod źródłem pozycji.
    const bool folder = std::any_of(one.steps.begin(), one.steps.end(), [&one](const shelf::Step& step) {
        const auto* file = std::get_if<shelf::Brought>(&step);

        return file != nullptr && beneath(file->origin, one.from);
    });

    std::vector<talcite::ui::DiffRow> made;

    for (const shelf::Step& step : one.steps) {
        if (const auto* built = std::get_if<shelf::Made>(&step); built != nullptr && built->at == one.to) {
            // Film luzem zaczyna się swoim wideo — katalog z układu widać w jego ścieżce po prawej.
            // W historii, gdzie źródła nie ma, katalog stoi wierszem, bo pliki mówią samymi nazwami.
            if (folder) made.push_back(paired(spelled(std::filesystem::path{talcite::fs::from_string(side(one.from))} / ""),
                                              spelled(one.to / "")));
            else if (one.from.empty()) made.push_back(arrived(one.to / ""));
        } else if (const auto* file = std::get_if<shelf::Brought>(&step)) {
            made.push_back(paired(side(file->origin), spelled(file->at)));
        } else if (const auto* thrown = std::get_if<shelf::Trashed>(&step)) {
            // Wrzutka skrzynki (S2): stara wersja albo usunięty plik idzie do kosza wpisu.
            made.push_back(gone(thrown->from));
        } else if (const auto* moved = std::get_if<shelf::Moved>(&step)) {
            made.push_back(arrived(moved->to));
        } else if (const auto* wrote = std::get_if<shelf::Wrote>(&step); wrote != nullptr && wrote->fresh) {
            made.push_back(arrived(wrote->at));
        }
    }

    return made;
}

// Wiersze pozycji z jej kroków. Pierwszy wiersz to przenosiny samej pozycji — tego przeniesienia,
// które mówi „skąd" i „dokąd" pozycji; dalej pliki towarzyszące, w kolejności kroków. Gdy pozycją
// jest katalog, kroki w nim mówią o jednym z jego dwóch miejsc, zależnie od tego, czy idą przed
// przeniesieniem katalogu, czy po nim: przy porządkowaniu po (`plan.cpp`, `boxed`), przy cofaniu
// przed. Lewa strona ma pokazywać to, co jest teraz, a prawa — to, co będzie na końcu, więc
// ścieżki wracają pod właściwą nazwę katalogu po każdej stronie. Katalog, który zniknie (cofnięte
// założenie, powrót do kosza), to wiersz z samą lewą stroną, a wyjęty z kosza — z samą prawą.
// Pozycja bez przenosin (nieznana) to jeden wiersz „zostaje".
std::vector<talcite::ui::DiffRow> rowed(const shelf::Placement& one, shelf::Cause cause) {
    if (cause == shelf::Cause::drop) return brought_rows(one);

    std::optional<std::size_t> main;

    for (std::size_t at = 0; at < one.steps.size() && !main; ++at)
        if (const auto* moved = std::get_if<shelf::Moved>(&one.steps[at]);
            moved != nullptr && moved->from == one.from && moved->to == one.to)
            main = at;

    // Katalogiem jest pozycja, która przy porządkowaniu idzie pod swoją nazwę katalogu, albo taka,
    // pod którą leżą inne jej kroki.
    bool folder = false;

    if (main) {
        folder = cause == shelf::Cause::tidy;

        for (const shelf::Step& step : one.steps)
            if (const auto* moved = std::get_if<shelf::Moved>(&step))
                folder = folder || beneath(moved->from, one.from) || beneath(moved->to, one.from) ||
                         beneath(moved->from, one.to) || beneath(moved->to, one.to);
    }

    std::vector<talcite::ui::DiffRow> made;

    if (main)
        made.push_back(folder ? paired(spelled(one.from / ""), spelled(one.to / ""))
                              : paired(spelled(one.from), spelled(one.to)));

    // Serial, którego katalog już stoi na swoim miejscu (L9a), zaczyna się nim — inaczej pierwszym
    // wierszem byłaby paczka albo odcinek, który do niego jedzie.
    if (!main && !one.parts.empty() && one.from == one.to) made.push_back(paired(spelled(one.from / ""), spelled(one.to / "")));

    for (std::size_t at = 0; at < one.steps.size(); ++at) {
        if (main && at == *main) continue;

        const auto* moved = std::get_if<shelf::Moved>(&one.steps[at]);

        if (moved != nullptr && shelf::inside_den(moved->to)) {
            made.push_back(gone(moved->from));
        } else if (moved != nullptr && shelf::inside_den(moved->from)) {
            made.push_back(arrived(moved->to));
        } else if (moved != nullptr) {
            std::filesystem::path from = moved->from;
            std::filesystem::path to = moved->to;

            if (main && folder && at > *main) from = moved_under(from, one.to, one.from);
            if (main && folder && at < *main) to = moved_under(to, one.from, one.to);

            made.push_back(paired(spelled(from), spelled(to)));
        } else if (const auto* trashed = std::get_if<shelf::Trashed>(&one.steps[at])) {
            made.push_back(gone(trashed->from));
        } else if (const auto* wrote = std::get_if<shelf::Wrote>(&one.steps[at]); wrote != nullptr && wrote->fresh) {
            // Uzupełniane NFO już stoi w wierszach — jedzie z wideo albo leży w katalogu; nowe przybywa.
            made.push_back(arrived(wrote->at));
        }
    }

    // Pozycja, której jedynym krokiem jest nowe NFO, stoi pierwszym wierszem, jak każda — „zostaje".
    if (made.empty() || (!main && made.size() == 1 && !one.steps.empty() && std::holds_alternative<shelf::Wrote>(one.steps.back()) &&
                         one.steps.size() == 1))
        made.insert(made.begin(), paired(spelled(one.from), spelled(one.from)));

    return made;
}

struct PlanDialog::Held {
    shelf::Plan plan;
    std::optional<shelf::Search> search;
    talcite::Seam<talcite::ImageProvider> images;

    std::shared_ptr<std::vector<talcite::ui::DiffHunk>> hunks = std::make_shared<std::vector<talcite::ui::DiffHunk>>();

    // Numer pozycji planu dla każdego kawałka; `heading` dla nagłówka sekcji.
    std::vector<std::size_t> placed;

    std::shared_ptr<talcite::ui::DiffViewer> viewer;
    std::shared_ptr<talcite::ui::Span> status;
    std::shared_ptr<talcite::ui::Button> carry;
    std::shared_ptr<talcite::ui::Tick> posters;

    std::optional<shelf::Plan> chosen;

    // Wybór kandydata liczy plan od nowa na puli; do tego czasu okno nie przyjmuje następnego.
    std::optional<talcite::Promise<void>> choosing;

    // Zapis raportu na puli; drugi przycisk w tym czasie nic nie robi.
    std::optional<talcite::Promise<void>> reporting;

    void told() {
        const Lang& said = Lang::instance();

        const std::optional<std::size_t> at = viewer->which();

        // Kursor staje tylko na pozycjach — nagłówki sekcji przeskakuje sam widok — więc pustka
        // znaczy tu tylko „nie ma czego pokazać".
        if (!at.has_value()) {
            status->text(" ");

            return;
        }

        const shelf::Placement& one = plan.placements[placed[*at]];

        std::string made = described(one, plan, said);

        // NFO z opisu źródła (L7): nowe albo uzupełniane — tego widok różnic nie mówi sam. Serial
        // (L9b2) ma ich tyle, ile odcinków, więc mówi liczbami.
        if (plan.cause == shelf::Cause::tidy || plan.cause == shelf::Cause::drop) {
            std::size_t fresh = 0;
            std::size_t refilled = 0;

            for (const shelf::Step& step : one.steps)
                if (const auto* wrote = std::get_if<shelf::Wrote>(&step)) {
                    if (wrote->fresh) ++fresh;
                    else ++refilled;

                    if (!shelf::episodic(one))
                        made += filled(said.get("plan", "nfo", wrote->fresh ? "fresh" : "filled"), {spelled(wrote->at.filename())});
                }

            if (shelf::episodic(one) && fresh + refilled > 0)
                made += filled(said.get("plan", "nfo", "counted"), {std::to_string(fresh), std::to_string(refilled)});
        }

        status->text(made);
    }

    void counted() {
        const std::size_t many = viewer->chosen().many();

        carry->text(filled(Lang::instance().get(branch(plan.cause), "carry", "text"), {std::to_string(many)}));
        carry->enabled(many > 0);
    }

    // Pozycja pod kursorem, gdy jest.
    [[nodiscard]] std::optional<std::size_t> current() const {
        const std::optional<std::size_t> at = viewer->which();

        if (!at || *at >= placed.size() || placed[*at] == heading) return std::nullopt;

        return placed[*at];
    }

    // **Widok z planu**: sekcje, kawałki i zaznaczenia. Przy otwarciu zaznaczone są pozycje pewne; po
    // wyborze kandydata — te same pozycje co przed nim (`ticked`, numery pozycji planu), a kursor
    // staje na pozycji, której dotyczył wybór.
    void drawn(const std::vector<std::size_t>& ticked, std::optional<std::size_t> cursor) {
        const Lang& said = Lang::instance();

        hunks->clear();
        placed.clear();

        std::vector<std::size_t> marks;
        std::optional<std::size_t> landing;

        for (const Section& section : sections) {
            std::vector<std::size_t> these;

            for (std::size_t at = 0; at < plan.placements.size(); ++at)
                if (plan.placements[at].standing == section.standing) these.push_back(at);

            if (these.empty()) continue;

            // Wrzucenie (L8) zaznacza wszystko poza kolizjami: nieznane i do potwierdzenia też
            // lądują — tak, jak są — bo po to człowiek je wrzucał.
            const bool dropping = plan.cause == shelf::Cause::drop;
            const bool tickable = section.tickable || (dropping && section.standing != shelf::Standing::clashing);

            hunks->push_back(talcite::ui::DiffHunk{headed(plan, section, these.size()), {}, false, {}});
            placed.push_back(heading);

            for (const std::size_t at : these) {
                if (tickable && std::find(ticked.begin(), ticked.end(), at) != ticked.end())
                    marks.push_back(hunks->size());

                if (cursor == at) landing = hunks->size();

                hunks->push_back(
                    talcite::ui::DiffHunk{{}, rowed(plan.placements[at], plan.cause), tickable, section.role});
                placed.push_back(at);
            }
        }

        const auto tidy = static_cast<std::size_t>(
            std::count_if(plan.placements.begin(), plan.placements.end(),
                          [](const shelf::Placement& one) { return one.standing == shelf::Standing::tidy; }));

        if (tidy > 0) {
            hunks->push_back(
                talcite::ui::DiffHunk{filled(said.get(branch(plan.cause), "tidy"), {std::to_string(tidy)}), {}, false, {}});
            placed.push_back(heading);
        }

        const std::shared_ptr<const std::vector<talcite::ui::DiffHunk>> all = hunks;

        viewer->source(
            [all](std::size_t from, std::size_t most) {
                std::vector<talcite::ui::DiffHunk> made;

                for (std::size_t one = from; one < all->size() && made.size() < most; ++one) made.push_back((*all)[one]);

                return std::optional{made};
            },
            all->size());

        viewer->chosen().clear();

        for (const std::size_t one : marks) viewer->chosen().add(one);

        if (landing) viewer->which(*landing);
    }

    // Pozycje zaznaczone teraz, numerami pozycji planu.
    [[nodiscard]] std::vector<std::size_t> marked() const {
        std::vector<std::size_t> made;

        for (const std::size_t hunk : viewer->chosen().all())
            if (hunk < placed.size() && placed[hunk] != heading) made.push_back(placed[hunk]);

        return made;
    }
};

namespace {

// Czego szukać dla pozycji: rozpoznanie, a bez niego — nazwa z dysku bez rozszerzenia.
shelf::Identity wanted_for(const shelf::Placement& one) {
    if (one.recognition) return one.recognition->identity;

    shelf::Identity made;

    made.title = talcite::fs::to_string(one.from.stem());

    return made;
}

// Chwila w nazwie raportu: `20261009-153000`. `std::format` z C++20; libc++ Apple daje go dopiero od
// macOS 13.3 (twa celuje w 11) i wtedy nie ogłasza `__cpp_lib_format` — tam składamy ręcznie.
std::string compacted(std::chrono::sys_seconds when) {
#if defined(__cpp_lib_format)
    return std::format("{:%Y%m%d-%H%M%S}", when);
#else
    const std::chrono::sys_days day = std::chrono::floor<std::chrono::days>(when);
    const std::chrono::year_month_day date{day};
    const std::chrono::hh_mm_ss<std::chrono::seconds> time{when - day};

    return std::to_string(static_cast<int>(date.year())) + padded(static_cast<int>(static_cast<unsigned>(date.month()))) +
           padded(static_cast<int>(static_cast<unsigned>(date.day()))) + "-" + padded(static_cast<int>(time.hours().count())) +
           padded(static_cast<int>(time.minutes().count())) + padded(static_cast<int>(time.seconds().count()));
#endif
}

}

// **Raport planu do pliku** (przed próbą na NAS-ie): przy tysiącu pozycji okno planu to za mało, żeby
// spokojnie przejrzeć, co się stanie. Raport mówi to samo co okno, w tej samej kolejności sekcji
// i tymi samymi zdaniami z `Lang`, ale cały naraz: pozycja, skąd i dokąd, zdanie o rozpoznaniu
// i każdy krok. Kroki znakami, nie słowami — `+` katalog, `→` przeniesienie, `×` do kosza,
// `✎` NFO — żeby raport był ten sam w każdym języku i dawał się przeszukiwać. Pozycje w porządku
// tylko liczymy, jak okno.
std::string reported(const shelf::Plan& plan) {
    const Lang& said = Lang::instance();

    std::string made = filled(said.get("plan", "title"), {spelled(plan.library.root.filename())}) + "\n" +
                       talcite::fs::to_string(plan.library.root) + "\n";

    const auto stepped = [](const shelf::Step& one) -> std::string {
        if (const auto* step = std::get_if<shelf::Made>(&one)) return "+ " + spelled(step->at);
        if (const auto* step = std::get_if<shelf::Moved>(&one)) return spelled(step->from) + " → " + spelled(step->to);
        if (const auto* step = std::get_if<shelf::Brought>(&one)) return spelled(step->origin) + " → " + spelled(step->at);
        if (const auto* step = std::get_if<shelf::Trashed>(&one)) return "× " + spelled(step->from);
        if (const auto* step = std::get_if<shelf::Wrote>(&one)) return "✎ " + spelled(step->at);

        return {};
    };

    for (const Section& section : sections) {
        std::vector<const shelf::Placement*> these;

        for (const shelf::Placement& one : plan.placements)
            if (one.standing == section.standing) these.push_back(&one);

        if (these.empty()) continue;

        made += "\n" + headed(plan, section, these.size()) + "\n";

        for (const shelf::Placement* one : these) {
            made += "\n  " + spelled(one->from);

            if (!one->to.empty() && one->to != one->from) made += " → " + spelled(one->to);

            made += "\n    " + described(*one, plan, said) + "\n";

            for (const shelf::Step& step : one->steps)
                if (const std::string line = stepped(step); !line.empty()) made += "      " + line + "\n";
        }
    }

    const auto tidy = std::count_if(plan.placements.begin(), plan.placements.end(),
                                    [](const shelf::Placement& one) { return one.standing == shelf::Standing::tidy; });

    if (tidy > 0) made += "\n" + filled(said.get(branch(plan.cause), "tidy"), {std::to_string(tidy)}) + "\n";

    return made;
}

PlanDialog::PlanDialog(shelf::Plan plan, std::optional<shelf::Search> search,
                       talcite::Seam<talcite::ImageProvider> images)
    : talcite::ui::Form(filled(Lang::instance().get("plan", "title"), {spelled(plan.library.root.filename())})),
      kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.plan = std::move(plan);
    kept.search = std::move(search);
    kept.images = std::move(images);

    kept.viewer = std::make_shared<talcite::ui::DiffViewer>();
    kept.viewer->role("twa.plan");
    kept.viewer->titles(said.get("plan", "before"), said.get(branch(kept.plan.cause), "after"));

    std::vector<std::size_t> certain;

    for (std::size_t at = 0; at < kept.plan.placements.size(); ++at) {
        const shelf::Standing standing = kept.plan.placements[at].standing;

        if (standing == shelf::Standing::certain || kept.plan.cause == shelf::Cause::drop) certain.push_back(at);
    }

    kept.drawn(certain, std::nullopt);

    // Plakaty (L7) i okładki albumów (L12d) — na życzenie, dla zaznaczonych pozycji, które idą za
    // kandydatem z obrazem. Pole stoi przy porządkowaniu i wrzucaniu ze źródłami, gdy któryś kandydat
    // w planie obraz ma — także niewybrany, bo człowiek może go jeszcze wybrać Enterem.
    const bool postered =
        kept.search && !kept.search->sources.empty() &&
        (kept.plan.cause == shelf::Cause::tidy || kept.plan.cause == shelf::Cause::drop) &&
        std::any_of(kept.plan.placements.begin(), kept.plan.placements.end(), [&kept](const shelf::Placement& one) {
            return std::any_of(one.candidates.begin(), one.candidates.end(),
                               [&kept](const shelf::Ranked& each) { return shelf::picturable(*kept.search, each.candidate); });
        });

    const int below = postered ? 2 : 1;

    // **Okno tak wysokie jak plan** (U1), ale nie wyższe niż pokój (`spare` odjął od niego wiersz
    // menu i klawiszy):
    // wiersz tytułów stron i po wierszu na nagłówek i zwinięty kawałek, a rozwinięty — tyle, ile ma
    // wierszy; rozwinięcie okno podnosi. Życzenie musi dawać tę samą odpowiedź przy pytaniu
    // o rozmiar i przy malowaniu (`Footed` w talcite), więc odejmuje tylko to, co stoi pod widokiem
    // w tej samej kolumnie — inaczej każde pytanie odejmowałoby od mniejszego pokoju, a nadmiar
    // szedłby w puste wiersze przy przyciskach.
    const Held* mine = &kept;

    const auto box = std::make_shared<talcite::ui::Box>([below, mine](talcite::ui::Size room) {
        int rows = 1;

        for (std::size_t at = 0; at < mine->hunks->size(); ++at) {
            const talcite::ui::DiffHunk& one = (*mine->hunks)[at];

            rows += one.rows.empty() || !mine->viewer->opened(at) ? 1 : static_cast<int>(one.rows.size());
        }

        const int most = std::max(room.high - below, 0);

        return talcite::ui::Size{room.wide, std::min(std::max(rows, plan_least), most)};
    });

    box->children().add(kept.viewer);

    kept.status = std::make_shared<talcite::ui::Span>(std::string{" "});
    kept.status->role("twa.hint");

    // Kłopot ze źródłem stoi nad widokiem, zawinięty: kolumna daje widokowi to, co zostało.
    if (!kept.plan.hitches.empty()) {
        const auto hitch = std::make_shared<talcite::ui::Span>(hitched(kept.plan.hitches, said));

        hitch->role("twa.hint");
        hitch->wrapped(true);

        body()->children().add(hitch);
    }

    body()->children().add(box);
    body()->children().add(kept.status);

    if (postered) {
        const char* words = kept.plan.library.realm == shelf::Realm::music ? "covers" : "posters";

        kept.posters = std::make_shared<talcite::ui::Tick>(said.get("plan", words, "text"));

        if (std::size_t at = 0; !said.get("plan", words, "key").empty())
            kept.posters->keys().add(talcite::ui::Key{talcite::utf8::decode(said.get("plan", words, "key"), at)});

        body()->children().add(kept.posters);
    }

    spare(*this);
    helpful(*this, "plan");

    kept.carry = buttons().add(std::string{});

    const auto report = buttons().add(said.get("plan", "report", "text"));
    const auto cancel = buttons().add(said.get("dialog", "cancel", "text"));

    for (const auto& [button, part, key] :
         {std::tuple{kept.carry, branch(kept.plan.cause), "carry"}, std::tuple{report, "plan", "report"},
          std::tuple{cancel, "dialog", "cancel"}}) {
        std::size_t at = 0;

        const std::string& letter = said.get(part, key, "key");

        if (!letter.empty()) button->keys().add(talcite::ui::Key{talcite::utf8::decode(letter, at)});
    }

    kept.carry->primary(true);

    // Raport idzie do `.twa/reports` w korzeniu biblioteki, pod datą i godziną — obok historii, którą
    // twa i tak tam trzyma, i bez pytania o miejsce. Piszemy na puli; wiersz stanu mówi, gdzie leży.
    // Obietnicę zwalniamy w ostatnim ogniwie, jak przy wyborze kandydata — nie w `finally`, bo to
    // ogniwo samo należy do zwalnianej obietnicy.
    (void)report->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        Held& mine = *kept_;

        if (mine.reporting) return true;

        const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
        const std::string stamp = compacted(cells::localized(now));
        const std::filesystem::path folder = mine.plan.library.root / ".twa" / "reports";
        const std::filesystem::path where = folder / talcite::fs::from_string("plan-" + stamp + ".txt");
        const std::string text = reported(mine.plan);
        const std::weak_ptr<PlanDialog> weak = std::static_pointer_cast<PlanDialog>(shared_from_this());

        mine.reporting.emplace(talcite::fs::make_folder(folder)
                                   .then([where, text] { return talcite::fs::write(where, talcite::bytes(text)); })
                                   .here()
                                   .then([weak, where] {
                                       const auto one = weak.lock();

                                       if (!one) return;

                                       one->kept_->status->text(
                                           filled(Lang::instance().get("plan", "report", "saved"), {spelled(where)}));
                                       one->kept_->reporting.reset();
                                   })
                                   .fail([weak](const std::exception& why) {
                                       const auto one = weak.lock();

                                       if (!one || cancelled(why)) return;

                                       one->kept_->status->text(
                                           filled(Lang::instance().get("plan", "report", "failed"), {why.what()}));
                                       one->kept_->reporting.reset();
                                   }));

        mine.reporting->start();

        return true;
    });

    kept.counted();
    kept.told();

    (void)kept.viewer->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        kept_->counted();

        return true;
    });

    (void)kept.viewer->on<talcite::ui::ScrollEvent>([this](talcite::ui::ScrollEvent&) {
        kept_->told();

        return true;
    });

    // **Enter: kandydaci pozycji pod kursorem** (L6c2a) — przy porządkowaniu i wrzucaniu (L8), gdy okno
    // dostało szukanie. Wybór liczy plan od nowa na puli; potem widok staje z tymi samymi
    // zaznaczeniami, a pozycja, za której kandydatem poszedł człowiek, dochodzi do zaznaczonych.
    (void)kept.viewer->on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        Held& mine = *kept_;

        if (what.key().code() != talcite::ui::Code::enter) return false;

        if (!mine.search || (mine.plan.cause != shelf::Cause::tidy && mine.plan.cause != shelf::Cause::drop) ||
            mine.choosing)
            return true;

        const std::optional<std::size_t> at = mine.current();
        talcite::ui::Modals* modals = layered(*this);

        if (!at || modals == nullptr) return true;

        const std::size_t which = *at;
        const shelf::Placement& one = mine.plan.placements[which];

        const auto dialog = std::make_shared<CandidatesDialog>(wanted_for(one), one.candidates, *mine.search, mine.images);
        const std::weak_ptr<CandidatesDialog> held = dialog;

        (void)dialog->on<talcite::ui::CloseEvent>([this, held, which](talcite::ui::CloseEvent&) {
            const auto answered = held.lock();

            if (!answered) return false;

            const std::optional<CandidatesDialog::Answer> answer = answered->answer();

            if (!answer) return false;

            Held& self = *kept_;

            std::vector<std::size_t> ticked = self.marked();

            if (answer->kind == CandidatesDialog::Answer::Kind::picked) ticked.push_back(which);

            shelf::Plan given = self.plan;

            given.placements[which].candidates = answer->candidates;

            const std::optional<std::size_t> candidate =
                answer->kind == CandidatesDialog::Answer::Kind::picked ? std::optional{answer->chosen} : std::nullopt;

            // Serial za wybranym kandydatem bierze jeszcze ze źródła lata i tytuły odcinków (L9b).
            const std::optional<shelf::Search> search = self.search;

            self.choosing.emplace(shelf::chosen(std::move(given), which, candidate)
                                      .then([search](shelf::Plan made) {
                                          return shelf::aired(std::move(made), *search, codecs::json());
                                      })
                                      .here()
                                      .then([this, ticked, which](shelf::Plan made) {
                                          Held& mine = *kept_;

                                          mine.plan = std::move(made);
                                          mine.drawn(ticked, which);
                                          mine.counted();
                                          mine.told();
                                          mine.choosing.reset();
                                      })
                                      .fail([this](const std::exception& why) {
                                          if (cancelled(why)) return;

                                          kept_->status->text(why.what());
                                          kept_->choosing.reset();
                                      }));

            self.choosing->start();

            return false;
        });

        modals->open(dialog);

        return true;
    });

    (void)kept.carry->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();
        Held& mine = *kept_;

        shelf::Plan made = mine.plan;

        made.placements.clear();
        made.clashes.clear();

        for (const std::size_t hunk : mine.viewer->chosen().all()) {
            shelf::Placement one = mine.plan.placements[mine.placed[hunk]];

            one.standing = shelf::Standing::certain;
            one.pictured = mine.posters && mine.posters->ticked() && mine.search && one.chosen && *one.chosen < one.candidates.size() &&
                           shelf::picturable(*mine.search, one.candidates[*one.chosen].candidate);

            made.placements.push_back(std::move(one));
        }

        mine.chosen = std::move(made);

        close();

        return true;
    });

    (void)cancel->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        close();

        return true;
    });

    (void)on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::escape) return false;

        const auto held = shared_from_this();

        close();

        return true;
    });
}

PlanDialog::~PlanDialog() = default;

std::optional<shelf::Plan> PlanDialog::chosen() const { return kept_->chosen; }

const shelf::Plan& PlanDialog::plan() const { return kept_->plan; }

}
