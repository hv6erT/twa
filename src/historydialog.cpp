#include "twa/historydialog.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/diff.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/table.hpp"
#include "talcite/time.hpp"
#include "twa/lang.hpp"
#include "twa/plan.hpp"

#include "cells.hpp"
#include "chronicle.hpp"
#include "den.hpp"
#include "dialogs.hpp"
#include "planrows.hpp"

// **Okno historii biblioteki**: u góry wpisy od najnowszego, pod nimi kroki wpisu pod kursorem w tym
// samym widoku różnic co okno planu — po pozycji na kawałek, film razem z napisami. Okno tylko
// wybiera: „Cofnij wpis" i „Wróć do tego stanu" oddają numer wpisu (`reverting`, `returning`),
// a cofa ekran, przez okno planu i wykonanie.
namespace twa::ui {

namespace {

// Ścieżka tak, jak pisze ją system — na Windows z ukośnikiem wstecznym, także wtedy, gdy przyszła
// zapisana ukośnikami (z pliku wpisu historii albo z przenośnej nazwy).
std::string spelled(const std::filesystem::path& one) {
    std::filesystem::path made = one;

    made.make_preferred();

    return talcite::fs::to_string(made);
}

talcite::ui::DiffSide side(const std::filesystem::path& one) { return talcite::ui::DiffSide{spelled(one), {}, {}}; }

// Granice pozycji wpisu; wpis sprzed nich to pozycja na krok. Granica równa liczbie kroków to
// pozycja, którą przerwany program zdążył otworzyć, ale nic w niej nie zrobił — odpada.
std::vector<std::size_t> bounds(const shelf::Entry& one) {
    std::vector<std::size_t> made = one.starts;

    if (made.empty())
        for (std::size_t at = 0; at < one.steps.size(); ++at) made.push_back(at);

    while (!made.empty() && made.back() >= one.steps.size()) made.pop_back();

    return made;
}

}

std::size_t counted(const shelf::Entry& one) { return bounds(one).size(); }

std::string told(const shelf::Entry& one) {
    const Lang& said = Lang::instance();

    std::string made;

    switch (one.cause) {
        case shelf::Cause::tidy:
            made = filled(said.get("history", one.starts.empty() ? "moves" : "tidy"), {std::to_string(counted(one))});
            break;
        case shelf::Cause::undo:
            made = filled(said.get("history", "undo"), {std::to_string(one.reverts.value_or(0))});
            break;
        case shelf::Cause::redo:
            made = filled(said.get("history", "redo"), {std::to_string(one.reverts.value_or(0))});
            break;
        case shelf::Cause::drop:
            made = filled(said.get("history", "drop"), {std::to_string(counted(one))});
            break;
        case shelf::Cause::outside:
            made = filled(said.get("history", "outside"), {std::to_string(one.steps.size())});
            break;
        case shelf::Cause::sync:
            made = filled(said.get("history", "sync"), {std::to_string(counted(one))});
            break;
    }

    if (!one.finished) made += said.get("history", "unfinished");

    return made;
}

// Zmiany spoza twa to po kawałku na rzecz: pojawiła się — sama prawa strona, zniknęła — sama lewa,
// zmieniła się — obie. Reszta idzie pozycjami, a pozycja wyświetla się jak w oknie planu: jej
// miejscem jest przeniesienie samej pozycji (we wpisie cofnięcia ostatnie z przeniesień, w innych
// pierwsze; kosz się nie liczy).
std::vector<talcite::ui::DiffHunk> hunked(const shelf::Entry& one) {
    std::vector<talcite::ui::DiffHunk> made;

    if (one.cause == shelf::Cause::outside) {
        for (const shelf::Step& step : one.steps) {
            const auto* seen = std::get_if<shelf::Seen>(&step);

            if (seen == nullptr) continue;

            talcite::ui::DiffRow row;

            if (seen->how != shelf::Noticed::appeared) row.left = side(seen->at);
            if (seen->how != shelf::Noticed::vanished) row.right = side(seen->at);

            made.push_back(talcite::ui::DiffHunk{{}, {std::move(row)}, false, {}});
        }

        return made;
    }

    const std::vector<std::size_t> starts = bounds(one);

    for (std::size_t group = 0; group < starts.size(); ++group) {
        const std::size_t from = starts[group];
        const std::size_t upto = group + 1 < starts.size() ? starts[group + 1] : one.steps.size();

        shelf::Placement placement;

        for (std::size_t at = from; at < upto; ++at) {
            placement.steps.push_back(one.steps[at]);

            if (const auto* moved = std::get_if<shelf::Moved>(&one.steps[at]);
                moved != nullptr && !shelf::inside_den(moved->from) && !shelf::inside_den(moved->to) &&
                (placement.from.empty() || one.cause == shelf::Cause::undo)) {
                placement.from = moved->from;
                placement.to = moved->to;
            }
        }

        // Wrzucenie (L8): przyniesione pliki wierszami, jak w oknie planu, ale bez katalogu, z którego
        // przyszły — tego historia nie zna, więc lewa strona to sama nazwa.
        // Wrzutka skrzynki (S2) tak samo — przyniesione pliki i to, co poszło do kosza.
        if (one.cause == shelf::Cause::drop || one.cause == shelf::Cause::sync) {
            if (const auto* built = std::get_if<shelf::Made>(&one.steps[from])) placement.to = built->at;

            made.push_back(talcite::ui::DiffHunk{{}, rowed(placement, shelf::Cause::drop), false, {}});

            continue;
        }

        // Pozycja bez przeniesień (samo założone katalogi albo kosz) — pierwszy krok mówi, gdzie.
        if (placement.from.empty()) {
            if (const auto* built = std::get_if<shelf::Made>(&one.steps[from])) {
                made.push_back(
                    talcite::ui::DiffHunk{{}, {talcite::ui::DiffRow{std::nullopt, side(built->at / "")}}, false, {}});

                continue;
            }
        }

        // Miejsce pozycji jest tu już przeniesieniem, więc wiersze liczą się jak w oknie cofnięcia:
        // katalog poznaje się po krokach pod nim, a nie po przyczynie wpisu.
        made.push_back(talcite::ui::DiffHunk{{}, rowed(placement, shelf::Cause::undo), false, {}});
    }

    return made;
}

struct HistoryDialog::Held {
    std::vector<shelf::Entry> entries;

    std::shared_ptr<talcite::ui::Table> table;
    std::shared_ptr<talcite::ui::DiffViewer> viewer;
    std::shared_ptr<talcite::ui::Button> revert;
    std::shared_ptr<talcite::ui::Button> back;

    std::optional<std::uint64_t> reverting;
    std::optional<std::uint64_t> returning;

    // Wpis pod kursorem; wiersze idą od najnowszego.
    [[nodiscard]] const shelf::Entry* current() const {
        const std::optional<std::size_t> at = table->which();

        if (!at.has_value() || *at >= entries.size()) return nullptr;

        return &entries[entries.size() - 1 - *at];
    }

    // Podgląd i przyciski za kursorem: wpisu spoza twa nie da się cofnąć (nie ma odwrotności), a do
    // stanu po najnowszym nie ma po co wracać.
    void followed() {
        const shelf::Entry* one = current();

        const auto hunks = std::make_shared<const std::vector<talcite::ui::DiffHunk>>(
            one != nullptr ? hunked(*one) : std::vector<talcite::ui::DiffHunk>{});

        viewer->source(
            [hunks](std::size_t from, std::size_t most) {
                std::vector<talcite::ui::DiffHunk> made;

                for (std::size_t at = from; at < hunks->size() && made.size() < most; ++at) made.push_back((*hunks)[at]);

                return std::optional{made};
            },
            hunks->size());

        revert->enabled(one != nullptr && one->cause != shelf::Cause::outside);
        back->enabled(one != nullptr && table->which().value_or(0) > 0);
    }
};

HistoryDialog::HistoryDialog(std::vector<shelf::Entry> entries, std::filesystem::path root)
    : talcite::ui::Form(filled(Lang::instance().get("history", "title"), {spelled(root.filename())})),
      kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.entries = std::move(entries);

    const auto rows = std::make_shared<std::vector<talcite::ui::TableRow>>();
    const std::chrono::sys_seconds now = talcite::Time::stamp();

    for (auto one = kept.entries.rbegin(); one != kept.entries.rend(); ++one)
        rows->push_back(talcite::ui::TableRow{talcite::ui::TableCell{std::to_string(one->number), {}},
                                              talcite::ui::TableCell{cells::stamped(one->when, now), {}},
                                              talcite::ui::TableCell{told(*one), {}}});

    kept.table = std::make_shared<talcite::ui::Table>(talcite::ui::TableShape{true, true});
    kept.table->columns({talcite::ui::TableColumn{"#", 6, talcite::ui::Justify::right},
                         talcite::ui::TableColumn{said.get("history", "when"), 12, talcite::ui::Justify::left},
                         talcite::ui::TableColumn{said.get("history", "what"), 0, talcite::ui::Justify::left}});

    const std::shared_ptr<const std::vector<talcite::ui::TableRow>> all = rows;

    kept.table->source(
        [all](std::size_t from, std::size_t most) {
            std::vector<talcite::ui::TableRow> made;

            for (std::size_t at = from; at < all->size() && made.size() < most; ++at) made.push_back((*all)[at]);

            return made;
        },
        all->size());

    kept.viewer = std::make_shared<talcite::ui::DiffViewer>();
    kept.viewer->role("twa.plan");
    kept.viewer->titles(said.get("history", "before"), said.get("history", "after"));

    // Wpisy u góry na trzecią część okna, kroki pod nimi na resztę. Oba życzenia liczą się z pokoju
    // całej kolumny, więc drugie pytanie przy malowaniu daje te same odpowiedzi.
    const auto upper = std::make_shared<talcite::ui::Box>([](talcite::ui::Size room) {
        return talcite::ui::Size{room.wide, std::max(room.high / 3, 3)};
    });

    upper->children().add(kept.table);

    const auto lower = std::make_shared<talcite::ui::Box>(
        [](talcite::ui::Size room) { return talcite::ui::Size{room.wide, room.high}; });

    lower->children().add(kept.viewer);

    const auto both = std::make_shared<talcite::ui::Box>(
        [](talcite::ui::Size room) { return talcite::ui::Size{room.wide, room.high}; });

    const auto column = std::make_shared<talcite::ui::Column>();

    column->children().add(upper);
    column->children().add(lower);

    both->children().add(column);

    body()->children().add(both);

    spare(*this);

    kept.revert = buttons().add(said.get("history", "revert", "text"));
    kept.back = buttons().add(said.get("history", "return", "text"));

    const auto close_button = buttons().add(said.get("history", "close", "text"));

    for (const auto& [button, key] : {std::pair{kept.revert, "revert"}, std::pair{kept.back, "return"},
                                      std::pair{close_button, "close"}}) {
        std::size_t at = 0;

        const std::string& letter = said.get("history", key, "key");

        if (!letter.empty()) button->keys().add(talcite::ui::Key{talcite::utf8::decode(letter, at)});
    }

    kept.revert->primary(true);

    kept.followed();

    (void)kept.table->on<talcite::ui::ScrollEvent>([this](talcite::ui::ScrollEvent&) {
        kept_->followed();

        return false;
    });

    (void)kept.revert->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        if (const shelf::Entry* one = kept_->current()) kept_->reverting = one->number;

        close();

        return true;
    });

    (void)kept.back->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        if (const shelf::Entry* one = kept_->current()) kept_->returning = one->number;

        close();

        return true;
    });

    (void)close_button->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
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

HistoryDialog::~HistoryDialog() = default;

std::optional<std::uint64_t> HistoryDialog::reverting() const { return kept_->reverting; }

std::optional<std::uint64_t> HistoryDialog::returning() const { return kept_->returning; }

}
