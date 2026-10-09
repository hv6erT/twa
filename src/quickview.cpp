#include "twa/quickview.hpp"

#include <exception>
#include <utility>

#include "talcite/bytes.hpp"
#include "talcite/fs.hpp"
#include "twa/lang.hpp"
#include "loading.hpp"
#include "promises.hpp"
#include "sheets.hpp"

namespace twa::ui {

// **Szybki podgląd (U6), jak `Quick view` w MC** — stoi w miejscu drugiego panelu i pokazuje, co
// jest pod wskazaniem czynnego. Panelu nie zna: dostaje `Pointed`, kopię tego, co pod wskazaniem,
// za każdym razem, gdy panel powie, że wskazanie mogło się zmienić (`PointedEvent`).
//
// Trzy treści w jednym pudełku: kartka podglądu (ta sama `Preview`, co pod F3, i ta sama droga
// czytania — `headed`, `loaded`), arkusz pozycji półki (plakat nad kartą, decyzja Huberta: film
// z półki to nie bajty wideo) i pustka z napisem (katalog, `..`, miejsce z „Ten komputer", plik,
// którego nie da się otworzyć). Ramka nosi nazwę tego, na co patrzymy.
//
// **Ostatnie wskazanie wygrywa**: każde nowe `look` anuluje czytanie poprzedniego (`dropped`), więc
// szybkie przewijanie listy nie zostawia na puli kolejki plików, których nikt już nie ogląda.
QuickView::QuickView(talcite::Seam<talcite::ImageProvider> images)
    : images_(std::move(images)), holder_(std::make_shared<talcite::ui::Box>()),
      preview_(std::make_shared<Preview>()), sheet_(std::make_shared<talcite::ui::Column>()),
      poster_(std::make_shared<talcite::ui::Image>()), card_(std::make_shared<talcite::ui::Viewer>()),
      empty_(std::make_shared<talcite::ui::Span>("")) {
    role("twa.panel");
    card_->role("twa.viewer");
    card_->wrapped(true);
    poster_->role("twa.image");
    empty_->justify(talcite::ui::Justify::center);

    // Plakat bierze górną połowę, gdy jest — inaczej karta ma cały pokój.
    const auto above = std::make_shared<talcite::ui::Box>([this](talcite::ui::Size room) {
        return postered_ ? talcite::ui::Size{room.wide, room.high / 2} : talcite::ui::Size{room.wide, 0};
    });

    above->children().add(poster_);
    sheet_->children().add(above);
    sheet_->children().add(card_);

    children().add(holder_);

    hold(empty_);
}

QuickView::~QuickView() { dropped(loading_); }

void QuickView::hold(const std::shared_ptr<talcite::ui::Node>& inside) {
    if (holder_->children().many() > 0 && holder_->children()[0] == inside) return;

    holder_->children().clear();
    holder_->children().add(inside);
}

bool QuickView::carded() const { return holder_->children().many() > 0 && holder_->children()[0] == sheet_; }

bool QuickView::blank() const { return holder_->children().many() > 0 && holder_->children()[0] == empty_; }

// Pozycja półki — arkusz; zwykły plik — kartka podglądu; cała reszta — pustka z nazwą. Ten sam
// plik co przed chwilą nie czyta się drugi raz (panel mówi `PointedEvent` także przy wyniku
// soczewki i ważeniu, a wskazanie stoi), arkusz zaś porównujemy po treści: karta mogła się zmienić.
void QuickView::look(const Pointed& what) {
    if (what.item.has_value()) {
        shelved(*what.item);

        return;
    }

    if (!what.entry.has_value() || what.upward) {
        emptied({});

        return;
    }

    const talcite::fs::Entry& one = *what.entry;

    if (one.reach == talcite::fs::Kind::file) {
        filed(one.where);

        return;
    }

    emptied(talcite::fs::to_string(one.where.filename()));
}

void QuickView::emptied(std::string title, std::string said) {
    dropped(loading_);

    where_.clear();
    sheet_text_.clear();
    preview_->clear();

    this->title(std::move(title));
    empty_->text(std::move(said));

    hold(empty_);
}

// Zwykły plik drogą F3: zapowiedź (nazwa i rozmiar w ramce kartki), nagłówek, decyzja obraz czy
// tekst, treść. Pliku nie do otwarcia nie ogłaszamy oknem, jak F3 — podgląd idzie za wskazaniem,
// więc okno wyskakiwałoby przy samym przewijaniu; mówi o tym napis w środku.
void QuickView::filed(const std::filesystem::path& where) {
    if (where == where_ && !carded()) return;

    dropped(loading_);

    where_ = where;
    sheet_text_.clear();

    title(talcite::fs::to_string(where.filename()));
    preview_->await(where);
    hold(preview_);

    loading_.emplace(headed(where)
                         .here()
                         .then([this, where](Headed got) {
                             preview_->await(where, got.head);

                             return loaded(got, images_);
                         })
                         .here()
                         .then([this, where](Loaded made) {
                             if (made.figure.has_value()) preview_->show(where, std::move(*made.figure));
                             else preview_->show(where, std::move(made.feed), std::move(made.head));
                         })
                         .fail([this, where](const std::exception& why) {
                             if (cancelled(why)) return;

                             emptied(talcite::fs::to_string(where.filename()),
                                     filled(Lang::instance().get("error", "open"), {talcite::fs::to_string(where)}));

                             where_ = where;
                         }));

    loading_->start();
}

// Pozycja półki: plakat i karta. Plakat czyta się na puli (cały plik, granica jak w F3); bez szwu
// obrazów albo bez plakatu karta bierze cały pokój.
void QuickView::shelved(const shelf::Item& item) {
    std::string text = sheet(item);

    if (item.path == where_ && carded() && text == sheet_text_) return;

    const bool same = item.path == where_ && carded();

    where_ = item.path;
    sheet_text_ = std::move(text);

    title(talcite::fs::to_string(item.path.filename()));
    card_->hold(talcite::bytes(sheet_text_));
    hold(sheet_);

    if (same) return;

    dropped(loading_);
    preview_->clear();
    poster_->clear();

    postered_ = !item.poster.empty() && images_.bound();

    if (!postered_) return;

    loading_.emplace(drawn(item.poster, images_)
                         .here()
                         .then([this](talcite::Figure figure) {
                             poster_->hold(std::move(figure));
                             poster_->play(true);
                         })
                         .fail([this](const std::exception& why) {
                             if (cancelled(why)) return;

                             postered_ = false;
                         }));

    loading_->start();
}

// Tab z czynnego panelu przenosi ognisko tutaj — do tego, co da się przewijać.
void QuickView::enter() {
    if (root() == nullptr) return;

    if (carded()) card_->focus();
    else if (!blank()) preview_->focus();
}

}
