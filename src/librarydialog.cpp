#include "twa/librarydialog.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/row.hpp"
#include "talcite/select.hpp"
#include "talcite/span.hpp"
#include "talcite/tick.hpp"
#include "twa/lang.hpp"
#include "dialogs.hpp"

namespace twa::ui {

// **Okno `Library settings`: moment, w którym katalog przestaje być katalogiem, a staje się
// biblioteką.** Korzeń pokazany, nie do zmiany — korzeń jest tam, gdzie człowiek stoi. Dziedzina
// i układ do wyboru, wstępnie z rozpoznania (`shelf::inspected`), które robi wołający na puli
// i podaje gotowe: okno nie ma prawa czytać dysku przy otwarciu. Obok każdego wyboru słowo, skąd
// się wziął — „guessed from content", „found in 12 NFO files", „no NFO files found" — bo człowiek
// ma widzieć zgadnięcie i móc je poprawić, a nie odgadywać, czy program coś wie.
//
// OK to biblioteka z pól (`value`), Forget — zdjęcie wpisu (`forgotten`; przycisk jest tylko
// wtedy, gdy korzeń już jest biblioteką), Cancel nic. **Okno nie pisze**: jak każde okno oddaje
// wartość, a listę w ustawieniach przestawia ekran, który trzyma `Settings&` — dopisuje albo
// zastępuje wpis tego korzenia, albo go zdejmuje. Wpis, który już jest, podaje ekran przy
// otwarciu (`known`). **Plików nie rusza nigdy** — deklaracja to wpis w ustawieniach, dlatego Forget jest bezpieczny. NFO nie pisze się
// tu wcale: to osobne, jawne polecenie, które dojdzie z oknem karty. Katalog leżący w głębi cudzej
// biblioteki dostaje własną — zagnieżdżone korzenie są dozwolone, `around` bierze głębszy.

namespace {

// Wybór z listy nazw w `Lang` pod jedną gałęzią (`layout.jellyfin`, `realm.film`) ze wskazaniem
// na bieżącą; wartość wraca po etykiecie, bo `Select` zna tylko napisy.
std::shared_ptr<talcite::ui::Select> picked(const Lang& said, const char* branch,
                                            const std::vector<std::string>& names, const std::string& now) {
    std::vector<std::string> options;

    for (const std::string& one : names) options.push_back(said.get(branch, one));

    const auto made = std::make_shared<talcite::ui::Select>(std::move(options));

    for (const std::string& one : names)
        if (one == now) made->value(said.get(branch, one));

    return made;
}

std::string unpicked(const Lang& said, const char* branch, const std::vector<std::string>& names,
                     const talcite::ui::Select& one) {
    for (const std::string& name : names)
        if (one.value() == said.get(branch, name)) return name;

    return names.front();
}

}

struct LibraryDialog::Held {
    std::filesystem::path root;
    bool known = false;
    bool changed = false;
    bool forgotten = false;

    std::vector<std::string> layouts;
    std::vector<std::string> realms;
    std::vector<std::string> tidies{"settings", "plan", "certain"};

    std::shared_ptr<talcite::ui::Select> realm;
    std::shared_ptr<talcite::ui::Select> layout;
    std::shared_ptr<talcite::ui::Select> tidy;
    std::shared_ptr<talcite::ui::Tick> described;
    std::shared_ptr<talcite::ui::Tick> ask;
};

LibraryDialog::LibraryDialog(std::filesystem::path root, shelf::Inspection guess, std::optional<shelf::Library> known)
    : talcite::ui::Form(std::string{}), kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();

    kept_->root = std::move(root);

    for (const shelf::Convention& one : shelf::conventions()) kept_->layouts.emplace_back(one.name);
    for (const shelf::Realm one : shelf::realms()) kept_->realms.emplace_back(shelf::name_of(one));

    // Wpis, który już jest, wygrywa z rozpoznaniem: okno na bibliotece pokazuje to, co człowiek
    // wybrał, a nie to, co program by zgadł drugi raz. Bez wpisu: rozpoznanie, a bez rozpoznania
    // — filmy i `neutral`, bo układu nie ma z czego zgadnąć.
    kept_->known = known.has_value();

    const shelf::Realm realm = known ? known->realm : guess.realm.value_or(shelf::Realm::film);
    const shelf::Layout layout = known ? known->layout : guess.layout.value_or(shelf::Layout::neutral);

    kept_->realm = picked(said, "realm", kept_->realms, std::string{shelf::name_of(realm)});
    kept_->layout = picked(said, "layout", kept_->layouts, std::string{shelf::convention(layout).name});
    // Porządkowanie (L10): wyjątek od `shelf.tidy` albo „jak w opcjach" — brak wyjątku.
    kept_->tidy = picked(said, "tidy", kept_->tidies,
                         known && known->tidy ? std::string{shelf::name_of(*known->tidy)} : std::string{"settings"});

    body()->children().add(std::make_shared<talcite::ui::Span>(talcite::fs::to_string(kept_->root)));
    body()->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));

    const auto rows = std::make_shared<talcite::ui::Row>(2);
    const auto labels = std::make_shared<talcite::ui::Column>();
    const auto picks = std::make_shared<talcite::ui::Column>();
    const auto notes = std::make_shared<talcite::ui::Column>();

    labels->children().add(std::make_shared<talcite::ui::Span>(said.get("library", "realm")));
    labels->children().add(std::make_shared<talcite::ui::Span>(said.get("library", "layout")));
    labels->children().add(std::make_shared<talcite::ui::Span>(said.get("library", "tidy")));
    picks->children().add(kept_->realm);
    picks->children().add(kept_->layout);
    picks->children().add(kept_->tidy);

    const auto realmed = std::make_shared<talcite::ui::Span>(
        kept_->known ? std::string{" "} : guess.realm ? said.get("library", "guessed") : std::string{" "});
    const auto layouted = std::make_shared<talcite::ui::Span>(
        kept_->known ? std::string{" "}
        : guess.layout ? filled(said.get("library", "found"), {std::to_string(guess.described)})
                       : said.get("library", "none"));

    realmed->role("twa.hint");
    layouted->role("twa.hint");

    notes->children().add(realmed);
    notes->children().add(layouted);
    notes->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));

    rows->children().add(labels);
    rows->children().add(picks);
    rows->children().add(notes);

    body()->children().add(rows);

    // NFO z dopasowania (L7): biblioteka pod Plex może go nie chcieć — Plex NFO nie czyta.
    kept_->described = std::make_shared<talcite::ui::Tick>(said.get("library", "described"), !known || known->described);

    // Odwrotność `trusted`: tu wraca pytanie, które „Nie pytaj więcej" wyłączyło.
    kept_->ask = std::make_shared<talcite::ui::Tick>(said.get("library", "ask"), !known || !known->trusted);

    body()->children().add(kept_->described);
    body()->children().add(kept_->ask);
    body()->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));
    body()->children().add(std::make_shared<talcite::ui::Span>(filled(
        said.get("library", "stats"), {std::to_string(guess.folders), std::to_string(guess.described)})));

    // Szkielet to `Form`: ramka z tytułem, przyciski pośrodku. OK, [Forget], Cancel — w tej kolejności,
    // więc przyciski dokładamy sami, a nie przez `okayed`, które stawia dwa. Esc jak Cancel.
    title(said.get("library", kept_->known ? "existing" : "title"));

    const auto ok = buttons().add(said.get("dialog", "ok", "text"));

    std::vector<std::pair<std::shared_ptr<talcite::ui::Button>, std::string>> keyed{
        {ok, said.get("dialog", "ok", "key")}};

    if (kept_->known) {
        const auto forgetting = buttons().add(said.get("library", "forget", "text"));

        keyed.emplace_back(forgetting, said.get("library", "forget", "key"));

        (void)forgetting->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            const auto kept = shared_from_this();

            kept_->forgotten = true;
            kept_->changed = true;
            close();

            return true;
        });
    }

    const auto cancel = buttons().add(said.get("dialog", "cancel", "text"));

    keyed.emplace_back(cancel, said.get("dialog", "cancel", "key"));

    ok->primary(true);

    for (const auto& [button, letter] : keyed) {
        std::size_t at = 0;

        if (!letter.empty()) button->keys().add(talcite::ui::Key{talcite::utf8::decode(letter, at)});
    }

    escapable(*this);

    (void)ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto kept = shared_from_this();

        kept_->changed = true;
        close();

        return true;
    });

    (void)cancel->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto kept = shared_from_this();

        close();

        return true;
    });
}

LibraryDialog::~LibraryDialog() = default;

shelf::Library LibraryDialog::value() const {
    const Lang& said = Lang::instance();

    return shelf::Library{kept_->root,
                          *shelf::layout(unpicked(said, "layout", kept_->layouts, *kept_->layout)),
                          *shelf::realm(unpicked(said, "realm", kept_->realms, *kept_->realm)),
                          kept_->described->ticked(),
                          shelf::tidy(unpicked(said, "tidy", kept_->tidies, *kept_->tidy)),
                          !kept_->ask->ticked()};
}

// Forget zamiast OK: ekran zdejmuje wpis tego korzenia i niczego w jego miejsce nie stawia.
bool LibraryDialog::forgotten() const { return kept_->forgotten; }

// Zamknięte przez OK albo Forget — tylko wtedy ekran ma co przestawiać.
bool LibraryDialog::changed() const { return kept_->changed; }

}
