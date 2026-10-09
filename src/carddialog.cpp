#include "twa/carddialog.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/button.hpp"
#include "talcite/bytes.hpp"
#include "talcite/column.hpp"
#include "talcite/editor.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/fs.hpp"
#include "talcite/line.hpp"
#include "talcite/modals.hpp"
#include "talcite/promise.hpp"
#include "talcite/row.hpp"
#include "talcite/select.hpp"
#include "talcite/span.hpp"
#include "talcite/tick.hpp"
#include "talcite/shape.hpp"
#include "talcite/scroll.hpp"
#include "twa/candidatesdialog.hpp"
#include "twa/codecs.hpp"
#include "twa/lang.hpp"
#include "twa/rewrite.hpp"
#include "twa/nfo.hpp"
#include "sheets.hpp"
#include "dialogs.hpp"
#include "pictures.hpp"
#include "promises.hpp"
#include "text.hpp"

namespace twa::ui {

// **Okno karty: to, co o pozycji wiadomo, i jedyne miejsce, które pisze NFO.** Otwiera się bez
// wejścia-wyjścia — pola z `item.card`, którą panel już ma po skanie — i nic nie pisze samo:
// `Write` to jawne polecenie, Cancel i Esc wychodzą bez śladu. Formularz nie mieści się na
// dwudziestu czterech wierszach (film ma siedemnaście cech, a do tego fabułę i obsadę), więc
// **jedna kolumna w przewijaku**: tożsamość, potem cechy w porządku tabeli reguł; Tab idzie przez
// pola po kolei, a widok za nim — mechanizm w talcite. Sekcje, które tu były, były obejściem braku
// przewijania, nie treścią.
//
// Pole a cecha: **puste pole to cecha nieobecna**, której `describe` nie rusza; pole, które przy
// otwarciu miało wartość, a przy zapisie jest puste, to jawne „wyczyściłem" — `forget`. Wartości
// stoją w polach jako tekst: lista po przecinku, minuty liczbą, data `yyyy-mm-dd`, tak/nie
// wyborem, identyfikatory `rodzaj=wartość`, obsada wiersz na aktora `Nazwisko as Rola`
// (miniatura z istniejącego NFO zostaje, gdy nazwisko się zgadza). Zły tekst nie idzie na dysk:
// `value` rzuca, a wiersz stanu mówi, w którym polu.
//
// **Szkielet to `Form` talcite**, jak każde okno z przyciskami: tytuł, treść, przyciski pośrodku.
// Wiersz stanu stoi w treści, nad przyciskami. Dawniej okno składało ramkę, pudełko i rząd
// przycisków po swojemu, a wiersz stanu stał obok przycisków. Pole jednej cechy to węzeł `Slot`
// — jak `Setting<T>` w opcjach — a przekład wartość ⇄ tekst należy do modelu karty (`texted`,
// `valued`, `yeared`, `unyeared` w `card.hpp`).
//
// Zapis to obietnica trzymana przez okno: czy plik jest → gdy jest, odczyt → `Nfo::bytes` →
// `describe` i `forget` → zapis obok → zmiana nazwy → zamknięcie. W trakcie okno mówi `writing…`
// i nie daje się zamknąć; po błędzie zostaje otwarte z wpisanymi polami, a plik obok schodzi.

namespace {

using shelf::Actor;
using shelf::Kind;
using shelf::Rule;
using shelf::Trait;
using shelf::Value;

// Tekst pola dla cechy z opisu — pusty, gdy cechy nie ma.
std::string texted(const shelf::Description& what, Trait trait) {
    for (const auto& [held, value] : what.all())
        if (held == trait) return shelf::texted(value);

    return {};
}

// **Pole jednej cechy jako węzeł**, jak `Setting<T>` w opcjach: kontrolka jest jego dzieckiem —
// pole tekstowe, wybór tak/nie albo edytor w pudełku o stałej wysokości — i tylko jedna, więc
// w wariancie. Dawniej struktura z trzema wskaźnikami, z których dwa zawsze stały puste. Pole
// pamięta, czy przy otwarciu miało wartość — tylko wtedy pustka przy zapisie znaczy `forget` —
// i tekst z otwarcia, po którym poznaje, że nikt go nie dotknął.
class Slot : public talcite::ui::Node {
public:
    Slot(const Rule& rule, const shelf::Description& given, const Lang& said)
        : trait_(rule.trait), had_(given.has(rule.trait)) {
        const std::string text = texted(given, rule.trait);

        if (rule.holds<bool>()) {
            const auto pick = std::make_shared<talcite::ui::Select>(
                std::vector<std::string>{said.get("card", "unset"), said.get("card", "yes"), said.get("card", "no")});

            if (const bool* flag = given.get<bool>(rule.trait)) pick->value(said.get("card", *flag ? "yes" : "no"));

            children().add(pick);
            control_ = pick;
        } else if (rule.trait == Trait::plot || rule.holds<std::vector<Actor>>()) {
            // Edytor chce całego pokoju — w przewijaku dostałby nieskończony — więc siedzi
            // w pudełku o stałej wysokości: fabuła osiem wierszy, obsada sześć.
            const auto editor = std::make_shared<talcite::ui::Editor>();
            const auto box = std::make_shared<talcite::ui::Box>(
                talcite::ui::Size{talcite::ui::plenty, rule.trait == Trait::plot ? 8 : 6});

            editor->hold(talcite::bytes(text));
            box->children().add(editor);
            children().add(box);

            control_ = editor;
            shown_ = editor->text();
        } else {
            const auto field = std::make_shared<talcite::ui::Field>(48, text);

            if (rule.holds<std::chrono::minutes>())
                field->allows([](char32_t one) { return one >= U'0' && one <= U'9'; });

            children().add(field);

            control_ = field;
            shown_ = trimmed(field->text());
        }
    }

    [[nodiscard]] Trait trait() const { return trait_; }

    [[nodiscard]] bool had() const { return had_; }

    [[nodiscard]] bool tall() const { return std::holds_alternative<std::shared_ptr<talcite::ui::Editor>>(control_); }

    // Wartość z pola: pustka — cecha nieobecna; pole nietknięte — wartość z otwarcia, bo droga
    // przez tekst nie zawsze wraca równa (lista idzie przez przecinki, więc studio „Universal
    // Pictures, Inc." rozpadłoby się na dwa); zły tekst rzuca z nazwą cechy.
    [[nodiscard]] std::optional<Value> value(const shelf::Description& given, const std::vector<Actor>& known) const {
        const Lang& said = Lang::instance();

        if (const auto* pick = std::get_if<std::shared_ptr<talcite::ui::Select>>(&control_)) {
            const std::optional<std::string> which = (*pick)->value();

            if (which == said.get("card", "yes")) return Value{true};
            if (which == said.get("card", "no")) return Value{false};

            return std::nullopt;
        }

        const auto* editor = std::get_if<std::shared_ptr<talcite::ui::Editor>>(&control_);
        const std::string text =
            editor != nullptr ? (*editor)->text()
                              : trimmed(std::get<std::shared_ptr<talcite::ui::Field>>(control_)->text());

        if (trimmed(text).empty()) return std::nullopt;

        if (adopted_ && text == adopted_text_) return adopted_;

        if (had_ && text == shown_)
            for (const auto& [trait, value] : given.all())
                if (trait == trait_) return value;

        const std::optional<Value> made = shelf::valued(shelf::rule(trait_), text, known);

        if (!made)
            throw std::invalid_argument{filled(said.get("card", "invalid"), {said.get("card", "trait", shelf::rule(trait_).name)})};

        return made;
    }

    void focus() override {
        std::visit([](const auto& one) { one->focus(); }, control_);
    }

    // **Wartość z kandydata** do pola. Pole pamięta ją razem z tekstem, który z niej zrobiło: dopóki
    // nikt go nie ruszy, zapis bierze wartość, a nie tekst — lista po przecinku nie rozbije studia
    // z przecinkiem w nazwie, a obsada zostaje z miniaturami.
    void adopt(const Value& given) {
        const Lang& said = Lang::instance();

        if (const auto* pick = std::get_if<std::shared_ptr<talcite::ui::Select>>(&control_)) {
            if (const bool* flag = std::get_if<bool>(&given)) (*pick)->value(said.get("card", *flag ? "yes" : "no"));

            return;
        }

        adopted_ = given;

        if (const auto* editor = std::get_if<std::shared_ptr<talcite::ui::Editor>>(&control_)) {
            (*editor)->hold(talcite::bytes(shelf::texted(given)));
            adopted_text_ = (*editor)->text();

            return;
        }

        const auto& field = std::get<std::shared_ptr<talcite::ui::Field>>(control_);

        field->text(shelf::texted(given));
        adopted_text_ = trimmed(field->text());
    }

private:
    Trait trait_;
    bool had_;
    std::string shown_;
    std::optional<Value> adopted_;
    std::string adopted_text_;
    std::variant<std::shared_ptr<talcite::ui::Field>, std::shared_ptr<talcite::ui::Select>,
                 std::shared_ptr<talcite::ui::Editor>>
        control_;
};

}

namespace {

// Gdzie obraz stanie: na miejscu tego, który jest, gdy ma ten sam rodzaj; inaczej w katalogu filmu
// jako `poster`, w katalogu albumu jako `folder` (L12d), a przy filmie luzem obok wideo pod jego nazwą
// z przyrostkiem układu — tak, jak szuka ich skan półki.
std::filesystem::path postered(const shelf::Item& item, shelf::Layout layout, const std::string& ending) {
    if (!item.poster.empty() && lowered(talcite::fs::to_string(item.poster.extension())) == ending) return item.poster;

    if (shelf::media(item.path) != shelf::Media::video)
        return item.path / talcite::fs::from_string(std::string{shelf::pictured_as(item.card.identity.kind)} + ending);

    return item.path.parent_path() / talcite::fs::from_string(talcite::fs::to_string(item.path.stem()) +
                                                              std::string{shelf::convention(layout).poster} + ending);
}

// Słowa pola obrazu: plakat filmu albo okładka albumu (L12d) — pole, zapis i obraz, który nie doszedł.
struct Worded {
    const char* tick;
    const char* busy;
    const char* missed;
};

Worded worded(shelf::Kind kind) {
    if (kind == shelf::Kind::album) return {"cover", "covering", "uncovered"};

    return {"poster", "posting", "unpostered"};
}

}

struct CardDialog::Held {
    shelf::Item item;
    shelf::Library on;
    codecs::Xml codec;
    std::optional<shelf::Search> search;
    talcite::Seam<talcite::ImageProvider> images;

    std::shared_ptr<talcite::ui::Span> status;
    std::shared_ptr<talcite::ui::Span> whence;
    std::shared_ptr<talcite::ui::Button> write;

    // Plakat (L7): pole staje w oknie, gdy wybrany kandydat ma plakat, a okno ma dekoder, którym
    // plakat sprawdzi. `picked` to kandydat, którego opis stoi w polach; `body` — treść okna, do
    // której pole dochodzi przy pierwszym takim wyborze.
    std::shared_ptr<talcite::ui::Tick> poster;
    std::optional<shelf::Candidate> picked;
    std::shared_ptr<talcite::ui::Column> body;

    std::shared_ptr<talcite::ui::Field> named;
    std::shared_ptr<talcite::ui::Field> yeared;
    std::shared_ptr<talcite::ui::Field> by;

    std::vector<std::shared_ptr<Slot>> slots;

    std::optional<talcite::Promise<void>> writing;
    std::optional<talcite::Promise<void>> seeking;
    bool changed = false;

    // **Opis z kandydata do pól**: tytuł i rok do tożsamości, cechy, które rodzaj ma, do ich pól.
    // Cecha, której kandydat nie ma, zostaje, jaka była — źródło nie wie o niej wszystkiego. Pod wierszem
    // stanu stają źródła, z których opis złożono, z adresami wpisów.
    void adopted(const shelf::Candidate& from) {
        const Lang& said = Lang::instance();
        const shelf::Card& card = from.card;

        if (!card.identity.title.empty()) named->text(card.identity.title);

        if (card.identity.years.from) yeared->text(std::to_string(*card.identity.years.from));

        for (const std::shared_ptr<Slot>& slot : slots)
            for (const auto& [trait, value] : card.description.all())
                if (trait == slot->trait()) slot->adopt(value);

        status->text(said.get("card", "sourced"));

        if (search) whence->text(credited(shelf::origins(*search, from), said));

        picked = from;

        // Pole plakatu staje w oknie dopiero przy kandydacie z plakatem (U1) — wcześniej byłoby
        // wyłączonym paskiem bez znaczenia. Kandydat wybrany potem bez plakatu je gasi.
        const bool pictured = search && shelf::picturable(*search, from);

        if (poster && pictured && poster->parent() == nullptr) body->children().add(poster);

        if (poster) poster->enabled(pictured);
    }
};

namespace {

// **Działy karty** (U2): tożsamość, opis, ludzie, identyfikatory — każdy pod rozdzielnikiem, bez
// zakładek. Cecha należy do działu po swoim rodzaju; w dziale stoi w porządku tabeli reguł.
enum class Part : std::uint8_t { identity, description, people, ids };

constexpr std::array<std::pair<Part, const char*>, 4> parts{{{Part::identity, "identity"},
                                                             {Part::description, "description"},
                                                             {Part::people, "people"},
                                                             {Part::ids, "ids"}}};

Part part_of(Trait trait) {
    switch (trait) {
        case Trait::original: return Part::identity;
        case Trait::director:
        case Trait::writer:
        case Trait::cast: return Part::people;
        case Trait::ids: return Part::ids;
        default: return Part::description;
    }
}

// Strona składana raz: działy po kolei, w każdym jego wiersze; etykiety wyrównane spacjami do
// najszerszej na całej stronie, bo etykieta jest częścią wiersza, nie osobną kolumną — jak
// w opcjach. Edytor stoi pod swoją etykietą, bo chce całej szerokości. Dział bez żadnej cechy nie
// dostaje rozdzielnika.
using Lines = std::vector<std::pair<std::string, std::shared_ptr<talcite::ui::Node>>>;

std::shared_ptr<talcite::ui::Column> paged(const Lines& lines, const std::vector<std::shared_ptr<Slot>>& slots,
                                           const Lang& said) {
    std::vector<std::pair<std::string, Lines>> sections;

    for (const auto& [part, key] : parts) {
        Lines all = part == Part::identity ? lines : Lines{};

        for (const std::shared_ptr<Slot>& slot : slots) {
            if (part_of(slot->trait()) != part) continue;

            const std::string label = said.get("card", "trait", shelf::rule(slot->trait()).name);

            if (slot->tall()) {
                all.emplace_back(label, nullptr);
                all.emplace_back(std::string{}, slot);
            } else {
                all.emplace_back(label, slot);
            }
        }

        if (!all.empty()) sections.emplace_back(said.get("card", "section", key), std::move(all));
    }

    int widest = 0;

    for (const auto& [title, all] : sections)
        for (const auto& [label, node] : all)
            if (node && !label.empty()) widest = std::max(widest, talcite::measured(label).wide);

    const auto page = std::make_shared<talcite::ui::Column>();

    for (const auto& [title, all] : sections) {
        page->children().add(std::make_shared<talcite::ui::Line>(title));

        for (const auto& [label, node] : all) {
            if (!node) {
                page->children().add(std::make_shared<talcite::ui::Span>(label));

                continue;
            }

            if (label.empty()) {
                page->children().add(node);

                continue;
            }

            const auto row = std::make_shared<talcite::ui::Row>(1);

            std::string padded = label;

            padded.append(static_cast<std::size_t>(std::max(0, widest - talcite::measured(label).wide)), ' ');

            row->children().add(std::make_shared<talcite::ui::Span>(padded));
            row->children().add(node);

            page->children().add(row);
        }
    }

    return page;
}

}

CardDialog::CardDialog(shelf::Item item, shelf::Library library, codecs::Xml codec, std::optional<shelf::Search> search,
                       talcite::Seam<talcite::ImageProvider> images)
    : talcite::ui::Form(Lang::instance().get("card", "title")), kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();

    kept_->item = std::move(item);
    kept_->on = std::move(library);
    kept_->codec = std::move(codec);
    kept_->images = std::move(images);

    if (search && !search->sources.empty()) kept_->search = std::move(search);

    const shelf::Identity& who = kept_->item.card.identity;
    const shelf::Nature& nature = shelf::nature(who.kind);

    kept_->named = std::make_shared<talcite::ui::Field>(48, who.title);
    kept_->yeared = std::make_shared<talcite::ui::Field>(12, shelf::yeared(who.years, nature.ranged));
    kept_->yeared->allows([](char32_t one) { return (one >= U'0' && one <= U'9') || one == U'-'; });

    if (nature.by) kept_->by = std::make_shared<talcite::ui::Field>(48, who.by);

    // Pola cech w porządku tabeli reguł, tylko dla tych, które rodzaj ma.
    for (const Rule& rule : shelf::rules())
        if (shelf::has(rule.kinds, who.kind))
            kept_->slots.push_back(std::make_shared<Slot>(rule, kept_->item.card.description, said));

    Lines lines;

    lines.emplace_back(said.get("card", "name"), kept_->named);
    lines.emplace_back(said.get("card", nature.ranged ? "years" : "year"), kept_->yeared);

    if (kept_->by) lines.emplace_back(said.get("card", "by"), kept_->by);

    // Treść: nagłówek, strona w przewijaku, wiersz stanu. Przewijak chce tyle, ile dostanie, a kolumna
    // daje dzieciom po kolei — wysoka strona wypchnęłaby wiersz stanu za ramkę; stąd pudełko
    // z życzeniem „tyle, ile chce strona, ale zostaw dwa wiersze": odstęp i stan. Przyciski
    // formularz odkłada sam, zanim zapyta treść (`Form` w talcite liczy pokój od dołu).
    const auto heading = std::make_shared<talcite::ui::Span>(
        said.get("kind", nature.name) + " · " + talcite::fs::to_string(kept_->item.path.filename()));

    heading->role("twa.hint");

    const auto scrolled =
        std::make_shared<talcite::ui::Scroll>(talcite::ui::Axis::vertical, talcite::ui::ScrollShape{true, true});

    scrolled->children().add(paged(lines, kept_->slots, said));

    const std::weak_ptr<talcite::ui::Scroll> midst = scrolled;

    // Szerokość jak dawniej: do osiemdziesięciu kolumn z odstępem od krawędzi — przewijak chce całej,
    // więc bez granicy karta na szerokim terminalu rozciągałaby się na cały ekran.
    const bool postering =
        kept_->search && kept_->images.bound() && (who.kind == shelf::Kind::movie || who.kind == shelf::Kind::album);
    const std::string made_of = composition(kept_->item);
    // Pod stanem, przy karcie, która szuka w sieci, dwa wiersze na „Źródła:" z adresami.
    const int below = (postering ? 3 : 2) + (kept_->search ? 2 : 0);

    const auto bounded = std::make_shared<talcite::ui::Box>([midst, below](talcite::ui::Size room) {
        const auto kept = midst.lock();
        const int wide = std::min(76, std::max(room.wide - 6, 0));
        const int most = std::max(room.high - below, 0);

        if (!kept) return talcite::ui::Size{wide, most};

        return talcite::ui::Size{wide, std::min(kept->wants({wide, most}).high, most)};
    });

    bounded->children().add(scrolled);

    kept_->status = std::make_shared<talcite::ui::Span>(std::string{" "});
    kept_->status->role("twa.hint");

    kept_->whence = std::make_shared<talcite::ui::Span>(std::string{" "});
    kept_->whence->role("twa.hint");
    kept_->whence->wrapped(true);

    body()->children().add(heading);

    if (!made_of.empty()) {
        const auto composed = std::make_shared<talcite::ui::Span>(made_of);

        composed->role("twa.hint");
        body()->children().add(composed);
    }

    body()->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));
    body()->children().add(bounded);
    body()->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));
    body()->children().add(kept_->status);

    if (kept_->search) body()->children().add(kept_->whence);

    // Pole plakatu powstaje, gdy karta może szukać w sieci, rodzaj ma plakat, a okno ma dekoder;
    // do okna dochodzi przy wyborze kandydata z plakatem. Wiersz na nie pudełko strony trzyma od
    // początku (`below`), żeby wybór nie przestawiał okna.
    if (postering) {
        const char* tick = worded(who.kind).tick;

        kept_->poster = std::make_shared<talcite::ui::Tick>(said.get("card", tick, "text"), true);
        kept_->body = body();

        if (std::size_t at = 0; !said.get("card", tick, "key").empty())
            kept_->poster->keys().add(talcite::ui::Key{talcite::utf8::decode(said.get("card", tick, "key"), at)});
    }

    spare(*this);
    helpful(*this, "card");

    kept_->write = buttons().add(said.get("card", "write", "text"));

    std::shared_ptr<talcite::ui::Button> online;

    if (kept_->search) online = buttons().add(said.get("card", "online", "text"));

    const auto cancel = buttons().add(said.get("dialog", "cancel", "text"));

    for (const auto& [button, branch, key] :
         {std::tuple{kept_->write, "card", "write"}, std::tuple{online, "card", "online"}, std::tuple{cancel, "dialog", "cancel"}}) {
        if (!button) continue;

        std::size_t at = 0;

        const std::string& letter = said.get(branch, key, "key");

        if (!letter.empty()) button->keys().add(talcite::ui::Key{talcite::utf8::decode(letter, at)});
    }

    // **Szukaj w sieci** (L6c2b): kandydaci dla tytułu i roku z pól, w oknie kandydatów; wybór pobiera
    // opis ze źródła — chyba że okno kandydatów już go ma — i wpisuje go do pól. Na dysk nic nie idzie:
    // zapisuje dopiero „Zapisz", więc Anuluj zostawia plik, jaki był. Kłopot ze źródłem mówi się
    // w wierszu stanu.
    if (online)
        (void)online->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            Held& mine = *kept_;

            if (busy() || mine.seeking) return true;

            shelf::Identity wanted = mine.item.card.identity;

            wanted.title = trimmed(mine.named->text());

            if (const std::optional<shelf::Years> years = shelf::unyeared(mine.yeared->text())) wanted.years = *years;

            mine.status->text(Lang::instance().get("card", "seeking"));

            mine.seeking.emplace(
                shelf::sought(*mine.search, wanted)
                    .here()
                    .then([this, wanted](std::vector<shelf::Ranked> found) {
                        Held& self = *kept_;

                        self.status->text(" ");

                        talcite::ui::Modals* modals = layered(*this);

                        // Obietnicę zwalniamy w ostatnim ogniwie, jak w oknie planu: zwolniona na
                        // początku zabrałaby ze sobą `fail`, a kłopot z oknem kandydatów zostawiłby
                        // wiersz stanu na „szukam".
                        if (modals == nullptr) {
                            self.seeking.reset();

                            return;
                        }

                        const auto dialog =
                            std::make_shared<CandidatesDialog>(wanted, std::move(found), *self.search, self.images);
                        const std::weak_ptr<CandidatesDialog> held = dialog;

                        (void)dialog->on<talcite::ui::CloseEvent>([this, held](talcite::ui::CloseEvent&) {
                            const auto answered = held.lock();

                            if (!answered) return false;

                            const std::optional<CandidatesDialog::Answer> answer = answered->answer();

                            if (!answer || answer->kind != CandidatesDialog::Answer::Kind::picked) return false;

                            const shelf::Candidate one = answer->candidates[answer->chosen].candidate;

                            if (answer->detail) {
                                kept_->adopted(*answer->detail);

                                return false;
                            }

                            kept_->status->text(Lang::instance().get("card", "fetching"));

                            kept_->seeking.emplace(shelf::detailed(*kept_->search, one)
                                                       .here()
                                                       .then([this](shelf::Candidate got) {
                                                           kept_->seeking.reset();
                                                           kept_->adopted(got);
                                                       })
                                                       .fail([this](const std::exception& why) {
                                                           if (cancelled(why)) return;

                                                           kept_->seeking.reset();
                                                           kept_->status->text(troubled(why, Lang::instance()));
                                                       }));

                            kept_->seeking->start();

                            return false;
                        });

                        modals->open(dialog);

                        kept_->seeking.reset();
                    })
                    .fail([this](const std::exception& why) {
                        if (cancelled(why)) return;

                        kept_->seeking.reset();
                        kept_->status->text(troubled(why, Lang::instance()));
                    }));

            mine.seeking->start();

            return true;
        });

    kept_->write->primary(true);

    // Bez miejsca na NFO (rodzaj bez NFO) albo bez dostawcy XML zapisu nie ma — przycisk wyłączony,
    // a wiersz stanu mówi dlaczego, żeby człowiek nie zgadywał.
    if (kept_->item.nfo.empty()) {
        kept_->write->enabled(false);
        kept_->status->text(said.get("card", "nowhere"));
    } else if (!kept_->codec.bound()) {
        kept_->write->enabled(false);
        kept_->status->text(said.get("card", "unbound"));
    }

    (void)kept_->write->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        write();

        return true;
    });

    (void)cancel->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        if (!busy()) close();

        return true;
    });

    (void)on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::escape) return false;

        if (!busy()) close();

        return true;
    });
}

CardDialog::~CardDialog() = default;

// Karta z pól: tożsamość z pól tożsamości (rodzaj, numer i rodzic zostają — o nich mówi miejsce
// na półce, nie okno), opis z cech, których pole nie jest puste. Zły tekst rzuca
// `invalid_argument` z nazwą pola.
shelf::Card CardDialog::value() const {
    const Lang& said = Lang::instance();

    shelf::Card made = kept_->item.card;

    made.identity.title = trimmed(kept_->named->text());

    const std::optional<shelf::Years> years = shelf::unyeared(kept_->yeared->text());

    if (!years) throw std::invalid_argument{filled(said.get("card", "invalid"), {said.get("card", "year")})};

    made.identity.years = *years;

    if (kept_->by) made.identity.by = trimmed(kept_->by->text());

    const shelf::Description& given = kept_->item.card.description;
    const std::vector<Actor>* known = given.get<std::vector<Actor>>(Trait::cast);

    made.description = {};

    for (const std::shared_ptr<Slot>& slot : kept_->slots)
        if (const std::optional<Value> value = slot->value(given, known ? *known : std::vector<Actor>{}))
            made.description.set(slot->trait(), *value);

    // To samo sprawdzenie, co przy nazwie z dysku: tabela rodzajów obiecuje je przy każdym wejściu.
    if (!shelf::valid(made.identity)) throw std::invalid_argument{said.get("card", "unsound")};

    return made;
}

// Zapis: sprawdzenie karty od razu, na wątku głównym, żeby błąd w polu nie kosztował ani jednego
// odczytu; potem obietnica. Odczyt istniejącego pliku jest w niej, nie przy otwarciu okna —
// okno otwiera się bez dysku, a plik mógł się zmienić, odkąd skan go widział.
void CardDialog::write() {
    const Lang& said = Lang::instance();

    if (busy() || kept_->item.nfo.empty() || !kept_->codec.bound()) return;

    shelf::Card card;

    try {
        card = value();
    } catch (const std::exception& why) {
        kept_->status->text(why.what());

        return;
    }

    std::vector<Trait> forgotten;

    for (const std::shared_ptr<Slot>& slot : kept_->slots)
        if (slot->had() && !card.description.has(slot->trait())) forgotten.push_back(slot->trait());

    const std::filesystem::path where = kept_->item.nfo;

    // NFO leży w bibliotece człowieka, więc pisze się tak jak plik z edytora: przez `Rewrite`, drogą
    // `auto` — dowiązanie zostaje dowiązaniem, prawa idą za celem, a porzucony zapis sprząta pula.
    const Rewrite rewrite{where, Rewrite::Way::automatic};

    const codecs::Xml codec = kept_->codec;
    const shelf::Layout layout = kept_->on.layout;
    const std::weak_ptr<CardDialog> weak = std::static_pointer_cast<CardDialog>(shared_from_this());

    // Plakat idzie z zapisem, gdy pole stoi w oknie, jest zaznaczone i włączone — czyli wybrany
    // kandydat go ma.
    const std::optional<shelf::Candidate> wanted =
        kept_->poster && kept_->poster->parent() != nullptr && kept_->poster->enabled() && kept_->poster->ticked()
            ? kept_->picked
            : std::nullopt;
    const auto noted = std::make_shared<bool>(false);

    const Worded words = worded(kept_->item.card.identity.kind);

    kept_->status->text(said.get("card", wanted ? words.busy : "writing"));

    kept_->writing.emplace(
        talcite::fs::exists(where)
            .then([where](bool there) -> talcite::Promise<talcite::Bytes> {
                if (there) return talcite::fs::read(where);

                return talcite::Promise<talcite::Bytes>{
                    [](const auto& resolve, const auto&) { resolve(talcite::Bytes{}); }};
            })
            .then([codec, card, layout, forgotten](talcite::Bytes got) {
                shelf::Nfo one{codec};

                if (!got.empty()) one.bytes(got);

                one.describe(card, layout);

                for (const Trait trait : forgotten) one.drop(trait);

                return one.bytes();
            })
            .then([rewrite](talcite::Bytes made) {
                return rewrite.open().then([rewrite, made] { return rewrite.write(made); });
            })
            .then([rewrite] { return rewrite.seal(); })
            .then([noted, wanted, search = kept_->search, images = kept_->images, item = kept_->item,
                   layout]() -> talcite::Promise<void> {
                *noted = true;

                if (!wanted) return talcite::Promise<void>{[](auto resolve, auto) { resolve(); }};

                // Plakat po NFO: pobrany, sprawdzony (4.6) i zapisany tak jak NFO — przez `Rewrite`.
                const auto aside = std::make_shared<std::optional<Rewrite>>();

                return shelf::posted(*search, *wanted)
                    .then([images, item, layout, aside](talcite::Bytes got) {
                        const std::string ending = shelf::proven(got, images);

                        aside->emplace(postered(item, layout, ending), Rewrite::Way::automatic);

                        const Rewrite put = **aside;

                        return put.open().then([put, got] { return put.write(got); }).then([put] { return put.seal(); });
                    })
                    .fail([aside](const std::exception&) {
                        if (*aside) (*aside)->drop();
                    });
            })
            .here()
            .then([weak] {
                const auto self = weak.lock();

                if (!self) return;

                self->kept_->changed = true;
                self->kept_->writing.reset();
                self->close();
            })
            .fail([weak, rewrite, noted, words](const std::exception& why) {
                if (!*noted) rewrite.drop();

                const auto self = weak.lock();

                if (!self) return;

                // NFO stoi, a plakat nie doszedł: okno zostaje z powodem, a drugi zapis już go nie
                // ponawia — pole plakatu gaśnie.
                if (*noted) {
                    self->kept_->changed = true;

                    if (self->kept_->poster) self->kept_->poster->ticked(false);
                }

                const std::string told = explained(why, Lang::instance());

                self->kept_->status->text(*noted ? filled(Lang::instance().get("card", words.missed), {told}) : told);
                self->kept_->writing.reset();
            }));

    kept_->writing->start();
}

bool CardDialog::busy() const { return kept_->writing.has_value(); }

bool CardDialog::changed() const { return kept_->changed; }

const std::string& CardDialog::status() const { return kept_->status->text(); }

const std::string& CardDialog::whence() const { return kept_->whence->text(); }

}
