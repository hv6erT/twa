#include "twa/syncdialog.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/diff.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/span.hpp"
#include "talcite/time.hpp"
#include "twa/lang.hpp"
#include "cells.hpp"
#include "dialogs.hpp"

// **Okno zgody skrzynki** (S2b). Wszystko, co czeka, w jednym widoku różnic: po lewej koniec
// skrzynki „tu", po prawej „tam", po pozycji na plik, w sekcjach — nowe, zmienione, usunięte,
// konflikty i pliki, które się uruchamiają. Podświetlona strona to ta, z której płynie, a `×`
// stoi przed wersją, która pójdzie do kosza. Na start zaznaczone jest to, co przeszłoby samo
// (`mail::offered`); usunięcia, konflikty i pliki uruchamiane zaznacza człowiek.
//
// **Konflikt to dwie pozycje, z których wolno zaznaczyć jedną**: „wygrywa tu" i „wygrywa tam".
// Zaznaczenie drugiej zdejmuje pierwszą. Skrzynka jednostronna pokazuje tylko stronę swojego
// źródła — nadawcza nie nadpisuje siebie. Okno niczego nie wykonuje: oddaje wybór (`chosen`),
// a wrzutkę robi ekran. Zamknięcie bez wyboru — „Nie teraz" albo Esc — to pustka.
namespace twa::ui {

namespace {

constexpr int sync_least = 8;

constexpr std::size_t heading = static_cast<std::size_t>(-1);

enum class Group : std::uint8_t { fresh, altered, removed, clash, risky };

struct Section {
    Group group;
    const char* key;
    const char* role;
};

constexpr std::array<Section, 5> sections{{
    {Group::fresh, "fresh", ""},
    {Group::altered, "altered", ""},
    {Group::removed, "removed", "twa.plan.unknown"},
    {Group::clash, "clash", "twa.plan.clash"},
    {Group::risky, "risky", "twa.plan.clash"},
}};

Group group_of(const mail::Difference& one) {
    if (one.change == mail::Change::clash) return Group::clash;

    if (one.change == mail::Change::removed) return Group::removed;

    if (one.risky) return Group::risky;

    return one.change == mail::Change::fresh ? Group::fresh : Group::altered;
}

std::string spelled(const std::filesystem::path& one) {
    std::filesystem::path made = one;

    made.make_preferred();

    return talcite::fs::to_string(made);
}

std::string ended(const std::filesystem::path& one) {
    const std::filesystem::path name = one.filename();

    return name.empty() ? spelled(one) : talcite::fs::to_string(name);
}

// Strona wiersza: ścieżka, rozmiar i czas zmiany. Strona, z której płynie, jest podświetlona,
// a wersja, która ustąpi i pójdzie do kosza, ma przed sobą `×` — jak w raporcie planu. Dwie
// pozycje konfliktu różnią się więc tym, po której stronie stoi krzyżyk, a nie samym kolorem.
std::optional<talcite::ui::DiffSide> side(const std::filesystem::path& at, const std::optional<mail::Stamp>& stamp,
                                         bool source, std::chrono::sys_seconds now) {
    if (!stamp) return std::nullopt;

    talcite::ui::DiffSide made;

    made.text = std::string{source ? "" : "× "} + spelled(at) + "  " + cells::grouped(stamp->size) + "  " +
                cells::stamped(stamp->changed, now);

    if (source) made.marked.push_back(talcite::ui::DiffSpan{0, made.text.size()});

    return made;
}
}

// Nazwa skrzynki dla człowieka: oba końce i kierunek — „Pobrane → Filmy".
std::string addressed(const mail::Mailbox& box) {
    const char* arrow = box.kind == mail::Kind::sending ? "→" : box.kind == mail::Kind::receiving ? "←" : "⇄";

    // Skrzynka znajomego: drugi koniec to on, nie poczekalnia.
    return ended(box.here) + " " + arrow + " " + (box.far.empty() ? ended(box.there) : box.far);
}

struct SyncDialog::Held {
    mail::Survey survey;

    std::shared_ptr<talcite::ui::DiffViewer> viewer;
    std::shared_ptr<talcite::ui::Span> status;
    std::shared_ptr<talcite::ui::Button> carry;
    std::shared_ptr<std::vector<talcite::ui::DiffHunk>> hunks = std::make_shared<std::vector<talcite::ui::DiffHunk>>();

    // Dla każdego kawałka: wybór, który niesie, albo nagłówek.
    std::vector<std::optional<mail::Choice>> placed;
    std::vector<std::size_t> differences;

    // Pary konfliktu i zaznaczenia sprzed ostatniej zmiany — z nich wiadomo, które z pary zdjąć.
    std::vector<std::pair<std::size_t, std::size_t>> pairs;
    std::vector<bool> was;

    std::optional<std::vector<mail::Choice>> chosen;

    void drawn() {
        const Lang& said = Lang::instance();
        const std::chrono::sys_seconds now = talcite::Time::stamp();
        const std::vector<mail::Choice> offered = mail::offered(survey);

        std::vector<std::size_t> marks;

        for (const Section& section : sections) {
            std::vector<std::size_t> these;

            for (std::size_t at = 0; at < survey.differences.size(); ++at)
                if (group_of(survey.differences[at]) == section.group) these.push_back(at);

            if (these.empty()) continue;

            hunks->push_back(talcite::ui::DiffHunk{filled(said.get("mail", section.key), {std::to_string(these.size())}),
                                                   {},
                                                   false,
                                                   {}});
            placed.emplace_back();
            differences.push_back(heading);

            for (const std::size_t at : these) {
                const mail::Difference& one = survey.differences[at];

                std::vector<mail::Side> sides;

                if (one.change == mail::Change::clash) {
                    for (const mail::Side each : {mail::Side::here, mail::Side::there})
                        if (mail::flows(survey.box.kind, each)) sides.push_back(each);
                } else {
                    sides.push_back(one.from);
                }

                const std::size_t first = hunks->size();

                for (const mail::Side from : sides) {
                    const bool lit_here = from == mail::Side::here;

                    const mail::Choice choice{one.at, from};

                    if (std::find(offered.begin(), offered.end(), choice) != offered.end()) marks.push_back(hunks->size());

                    hunks->push_back(talcite::ui::DiffHunk{
                        {},
                        {talcite::ui::DiffRow{side(one.at, one.here, lit_here, now), side(one.at, one.there, !lit_here, now)}},
                        true,
                        section.role});
                    placed.emplace_back(choice);
                    differences.push_back(at);
                }

                if (sides.size() == 2) pairs.emplace_back(first, first + 1);
            }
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

        was.assign(hunks->size(), false);

        for (const std::size_t one : marks) was[one] = true;
    }

    // Z pary konfliktu zostaje świeżo zaznaczona: ta, która była zaznaczona wcześniej, schodzi.
    void paired() {
        for (const auto& [one, two] : pairs) {
            if (!viewer->chosen().contains(one) || !viewer->chosen().contains(two)) continue;

            viewer->chosen().remove(was[one] ? one : two);
        }

        for (std::size_t at = 0; at < was.size(); ++at) was[at] = viewer->chosen().contains(at);
    }

    void counted() {
        const std::size_t many = viewer->chosen().many();

        carry->text(filled(Lang::instance().get("mailsync", "carry", "text"), {std::to_string(many)}));
        carry->enabled(many > 0);
    }

    // Wiersz pod widokiem: cała ścieżka pozycji pod kursorem i ostrzeżenie, gdy plik się uruchamia.
    void told() {
        const std::optional<std::size_t> at = viewer->which();

        if (!at || *at >= differences.size() || differences[*at] == heading) {
            status->text(" ");

            return;
        }

        const mail::Difference& one = survey.differences[differences[*at]];

        std::string made = spelled(one.at);

        if (one.risky) made += " — " + Lang::instance().get("mail", "runnable");

        status->text(std::move(made));
    }
};

SyncDialog::SyncDialog(mail::Survey survey)
    : talcite::ui::Form(filled(Lang::instance().get("mail", "title"), {addressed(survey.box)})),
      kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.survey = std::move(survey);

    kept.viewer = std::make_shared<talcite::ui::DiffViewer>();
    kept.viewer->role("twa.plan");
    kept.viewer->titles(spelled(kept.survey.box.here), spelled(kept.survey.box.there));

    const Held* mine = &kept;

    // Okno tak wysokie jak to, co czeka, ale nie wyższe niż pokój — jak okno planu.
    const auto box = std::make_shared<talcite::ui::Box>([mine](talcite::ui::Size room) {
        int rows = 1;

        for (std::size_t at = 0; at < mine->hunks->size(); ++at) {
            const talcite::ui::DiffHunk& one = (*mine->hunks)[at];

            rows += one.rows.empty() || !mine->viewer->opened(at) ? 1 : static_cast<int>(one.rows.size());
        }

        return talcite::ui::Size{room.wide, std::min(std::max(rows, sync_least), std::max(room.high - 1, 0))};
    });

    box->children().add(kept.viewer);

    kept.status = std::make_shared<talcite::ui::Span>(std::string{" "});
    kept.status->role("twa.hint");

    body()->children().add(box);
    body()->children().add(kept.status);

    spare(*this);
    helpful(*this, "mail");

    kept.carry = buttoned_as(*this, "mailsync", "carry");

    const auto later = buttoned_as(*this, "mailsync", "later");

    kept.carry->primary(true);

    kept.drawn();
    kept.counted();
    kept.told();

    (void)kept.viewer->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        kept_->paired();
        kept_->counted();

        return true;
    });

    (void)kept.viewer->on<talcite::ui::ScrollEvent>([this](talcite::ui::ScrollEvent&) {
        kept_->told();

        return true;
    });

    (void)kept.carry->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();
        Held& mine = *kept_;

        std::vector<mail::Choice> made;

        for (const std::size_t hunk : mine.viewer->chosen().all())
            if (hunk < mine.placed.size() && mine.placed[hunk]) made.push_back(*mine.placed[hunk]);

        mine.chosen = std::move(made);

        close();

        return true;
    });

    (void)later->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        close();

        return true;
    });

    escapable(*this);
}

SyncDialog::~SyncDialog() = default;

const mail::Survey& SyncDialog::survey() const { return kept_->survey; }

std::optional<std::vector<mail::Choice>> SyncDialog::chosen() const { return kept_->chosen; }

}
