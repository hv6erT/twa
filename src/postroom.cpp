#include "postroom.hpp"

#include <algorithm>
#include <exception>
#include <utility>

#include "talcite/fs.hpp"
#include "talcite/message.hpp"
#include "twa/codecs.hpp"
#include "twa/fetch.hpp"
#include "twa/friendsdialog.hpp"
#include "twa/receiveddialog.hpp"
#include "twa/sieve.hpp"
#include "twa/lang.hpp"
#include "twa/offerdialog.hpp"
#include "twa/syncdialog.hpp"
#include "twa/wire.hpp"
#include "dialogs.hpp"
#include "libraries.hpp"
#include "promises.hpp"
#include "shareroom.hpp"
#include "sweep.hpp"
#include "tallies.hpp"

// **Skrzynki ze znajomymi na ekranie** (S2d). Wszystko, co wie o nich demon, wraca tu wykazem
// i zdarzeniem `boxes`; ekran prowadzi okna i wrzutkę.
//
// **Przegląd** skrzynki, która płynie do nas: las skrzynki u znajomego (przez demona), nasz koniec
// i księga — to samo porównanie co w skrzynce lokalnej (`mail::compared`), tylko z lasem znajomego
// jako drugim końcem. Okno zgody pokazuje to, co możemy zrobić sami: nowe i zmienione u znajomego,
// usunięte u niego i konflikty. Nasze zmiany w skrzynce w obie strony weźmie znajomy, gdy przejrzy
// swoją stronę — **zapis robi zawsze strona, do której płynie**.
//
// **Pobranie i wrzutka**: wybrane pliki demon ściąga do poczekalni w naszym końcu (zlecenie
// `pull-box`), a gdy przyjdą — zwykła wrzutka skrzynki przenosi je z poczekalni na miejsce, z historią
// i cofaniem; księga pamięta las znajomego. Usunięte u znajomego idzie u nas do kosza tą samą wrzutką.
//
// **Kiedy**: przy wejściu do skrzynki, gdy znajomy dał znać, że ma coś nowego, i na „Synchronizuj
// teraz". Zapis do skrzynki, która płynie od nas, daje znać znajomemu. Skrzynka do biblioteki przez
// sieć nie idzie — biblioteka po naszej stronie dostaje pliki zwykłą skrzynką lokalną albo F5.
namespace twa::ui {

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Array;
using talcite::json::Object;
using talcite::json::Value;

bool within(const stdfs::path& where, const stdfs::path& root) {
    if (where.empty() || root.empty()) return false;

    const stdfs::path inner = where.lexically_normal().lexically_relative(root.lexically_normal());

    return !inner.empty() && *inner.begin() != "..";
}

// Las znajomego jako drugi koniec porównania.
mail::Listing listing_of(const std::vector<share::Shared>& forest) {
    mail::Listing made;

    for (const share::Shared& one : forest) made[one.shown] = mail::Found{mail::Stamp{one.size, one.changed}, one.runnable};

    return made;
}

}

Panels::Postroom::Postroom(Panels& panels) : panels_(panels) {}

talcite::Promise<share::Answer> Panels::Postroom::asked(std::string ask, Object with) {
    return panels_.shareroom_->asked(std::move(ask), std::move(with));
}

mail::Post Panels::Postroom::post() const {
    return mail::Post{panels_.settings_.where().parent_path() / "mailboxes", libraries(panels_.settings_), codecs::json()};
}

// Skrzynka tak, jak ją zna wrzutka, z drugim końcem nazwanym po znajomym.
mail::Mailbox Panels::Postroom::mailbox(const share::Box& one) const {
    mail::Mailbox made = share::mailbox_of(one);

    const auto name = names_.find(one.kin);

    made.far = name != names_.end() ? name->second : std::string{};

    return made;
}

std::vector<FriendBox> Panels::Postroom::shown() const {
    std::vector<FriendBox> made;

    for (const share::Box& one : boxes_) {
        const auto name = names_.find(one.kin);

        made.push_back(FriendBox{one, name != names_.end() ? name->second : std::string{"?"}});
    }

    return made;
}

void Panels::Postroom::troubled(const std::string& why) {
    failed(*panels_.modals_, filled(Lang::instance().get("sharing", "refused"), {reason_of(why)}));
}

// Nowy wykaz od demona: okno się odświeża, a skrzynka z wiadomością o nowym przegląda się sama.
void Panels::Postroom::known(std::vector<share::Box> boxes) {
    boxes_ = std::move(boxes);
    listed_ = true;

    const bool any = !boxes_.empty();

    if (panels_.settings_.get<bool>("share", "boxes") != any) {
        panels_.settings_.set("share", "boxes", any);
        panels_.tend(panels_.settings_.write().fail([](const std::exception&) {}), {});
    }

    if (const auto open = open_.lock()) open->refreshed(shown());

    for (const share::Box& one : boxes_)
        if (one.news && one.course == share::Course::agreed && mail::flows(one.kind, mail::Side::there)) return sync(one.id, false);
}

void Panels::Postroom::heard(const Value& event) {
    const Value* kind = talcite::json::member(event, "event");
    const std::string what = kind != nullptr && kind->string() != nullptr ? *kind->string() : std::string{};

    if (what == "boxes") return known(boxes_of(talcite::json::member(event, "boxes")));

    if (what != "fetches" || !pending_) return;

    const Value* list = talcite::json::member(event, "fetches");

    if (list == nullptr || list->array() == nullptr) return;

    for (const Value& each : *list->array()) {
        const std::optional<share::Fetch> one = share::fetch_of(each);

        if (!one || one->id != pending_->fetch) continue;

        const share::Stage stage = share::stage(*one);

        if (stage == share::Stage::done) {
            Pending ready = std::move(*pending_);

            pending_.reset();

            return deliver(std::move(ready));
        }

        if (stage == share::Stage::failed || stage == share::Stage::cancelled) {
            const std::string why = one->refusal.empty() ? std::string{"cancelled"} : one->refusal;

            pending_.reset();
            troubled(why);
            finished();
        }

        return;
    }
}

void Panels::Postroom::open_list(std::optional<std::string> cursor) {
    panels_.tend(asked("friends")
                     .then([this](const share::Answer& got) {
                         if (got.ok)
                             for (const Acquainted& one : acquainted_of(talcite::json::member(*got.ok, "friends")))
                                 names_[one.known.id] = one.known.name;

                         return asked("boxes");
                     })
                     .here()
                     .then([this, cursor](const share::Answer& got) {
                         if (!got.ok) return troubled(got.error);

                         boxes_ = boxes_of(talcite::json::member(*got.ok, "boxes"));
                         listed_ = true;

                         const auto dialog = std::make_shared<BoxesDialog>(shown(), cursor);
                         const std::weak_ptr<BoxesDialog> weak = dialog;

                         (void)dialog->on<talcite::ui::CloseEvent>([this, weak](talcite::ui::CloseEvent&) {
                             const auto kept = weak.lock();

                             if (kept && kept->answer()) done(*kept->answer());

                             return false;
                         });

                         open_ = dialog;
                         panels_.modals_->open(dialog);
                     })
                     .fail([this](const std::exception& why) {
                         if (!cancelled(why)) troubled(why.what());
                     }),
                 {});
}

void Panels::Postroom::done(BoxesDialog::Answer answer) {
    using Act = BoxesDialog::Answer::Act;

    if (answer.act == Act::offer) return offer();

    if (answer.act == Act::accept) return accept(answer.id);

    if (answer.act == Act::close) return close(answer.id);

    sync(answer.id, true);
}

// **Nowa skrzynka**: nasz koniec to katalog w czynnym panelu; znajomego, kierunek i rodzaje daje okno.
void Panels::Postroom::offer() {
    const stdfs::path here = panels_.active_->where();

    if (panels_.active_->computer() || here.empty()) {
        failed(*panels_.modals_, Lang::instance().get("boxes", "pick_folder"));

        return;
    }

    panels_.tend(asked("friends")
                     .here()
                     .then([this, here](const share::Answer& got) {
                         std::vector<std::pair<std::string, std::string>> agreed;

                         if (got.ok)
                             for (const Acquainted& one : acquainted_of(talcite::json::member(*got.ok, "friends")))
                                 if (one.bond == share::Bond::agreed) agreed.emplace_back(one.known.id, one.known.name);

                         const auto dialog = std::make_shared<OfferDialog>(here, std::move(agreed));
                         const std::weak_ptr<OfferDialog> weak = dialog;

                         (void)dialog->on<talcite::ui::CloseEvent>([this, weak, here](talcite::ui::CloseEvent&) {
                             const auto kept = weak.lock();

                             if (!kept || !kept->offered()) return false;

                             const Offered wanted = *kept->offered();

                             panels_.tend(asked("offer-box", Object{{"friend", Value{wanted.kin}},
                                                                    {"name", Value{wanted.name}},
                                                                    {"here", Value{talcite::fs::stored(here)}},
                                                                    {"kind", Value{std::string{mail::word(wanted.kind)}}},
                                                                    {"media", Value{share::media_of(wanted.media)}}})
                                              .here()
                                              .then([this](const share::Answer& said) {
                                                  if (!said.ok) return troubled(said.error);

                                                  const Value* made = talcite::json::member(*said.ok, "box");
                                                  const Value* id = made != nullptr ? talcite::json::member(*made, "id") : nullptr;

                                                  open_list(id != nullptr && id->string() != nullptr ? std::optional{*id->string()}
                                                                                                     : std::nullopt);
                                              })
                                              .fail([this](const std::exception& why) {
                                                  if (!cancelled(why)) troubled(why.what());
                                              }),
                                          {});

                             return false;
                         });

                         panels_.modals_->open(dialog);
                     })
                     .fail([this](const std::exception& why) {
                         if (!cancelled(why)) troubled(why.what());
                     }),
                 {});
}

// **Przyjmij tutaj**: nasz koniec propozycji to katalog w czynnym panelu.
void Panels::Postroom::accept(const std::string& id) {
    const stdfs::path here = panels_.active_->where();

    if (panels_.active_->computer() || here.empty()) {
        failed(*panels_.modals_, Lang::instance().get("boxes", "pick_folder"));

        return;
    }

    panels_.tend(asked("accept-box", Object{{"box", Value{id}}, {"here", Value{talcite::fs::stored(here)}}})
                     .here()
                     .then([this, id](const share::Answer& got) {
                         if (!got.ok) troubled(got.error);

                         open_list(id);
                     })
                     .fail([this](const std::exception& why) {
                         if (!cancelled(why)) troubled(why.what());
                     }),
                 {});
}

void Panels::Postroom::close(const std::string& id) {
    const auto found = std::find_if(boxes_.begin(), boxes_.end(), [&id](const share::Box& one) { return one.id == id; });
    const Lang& said = Lang::instance();
    const auto question = std::make_shared<Question>(said.get("boxes", "close_title"),
                                                     filled(said.get("boxes", "close_asked"), {found != boxes_.end() ? found->name : id}),
                                                     true, std::vector<const char*>{"yes", "no"});
    const std::weak_ptr<Question> weak = question;

    (void)question->on<talcite::ui::CloseEvent>([this, weak, id](talcite::ui::CloseEvent&) {
        const auto kept = weak.lock();

        if (!kept || kept->value() != "yes") return false;

        panels_.tend(asked("close-box", Object{{"box", Value{id}}})
                         .here()
                         .then([this](const share::Answer& got) {
                             if (!got.ok) troubled(got.error);

                             open_list();
                         })
                         .fail([this](const std::exception& why) {
                             if (!cancelled(why)) troubled(why.what());
                         }),
                     {});

        return false;
    });

    panels_.modals_->open(question);
}

// Wejście do skrzynki albo zapis przez twa. Wykaz skrzynek znamy od demona; dopóki go nie ma —
// a był kiedyś niepusty — pytamy o niego najpierw.
void Panels::Postroom::looked(const stdfs::path& where, bool written) {
    if (!listed_) {
        if (!panels_.settings_.get<bool>("share", "boxes")) return;

        listed_ = true;

        panels_.tend(asked("boxes")
                         .here()
                         .then([this, where, written](const share::Answer& got) {
                             if (got.ok) known(boxes_of(talcite::json::member(*got.ok, "boxes")));

                             looked(where, written);
                         })
                         .fail([](const std::exception&) {}),
                     {});

        return;
    }

    for (const share::Box& one : boxes_) {
        if (one.course != share::Course::agreed || !within(where, one.here)) continue;

        if (written && mail::flows(one.kind, mail::Side::here))
            panels_.tend(asked("news-box", Object{{"box", Value{one.id}}}).then([](const share::Answer&) {}).fail([](const std::exception&) {}), {});

        if (!written && mail::flows(one.kind, mail::Side::there)) return sync(one.id, false);
    }
}

void Panels::Postroom::finished() { busy_ = false; }

// **Przegląd**: las znajomego, potem porównanie i okno zgody. Bez prośby człowieka kłopot milczy, a
// brak różnic nic nie otwiera.
void Panels::Postroom::sync(const std::string& id, bool forced) {
    if (busy_) return;

    const auto found = std::find_if(boxes_.begin(), boxes_.end(), [&id](const share::Box& one) { return one.id == id; });

    if (found == boxes_.end()) return;

    busy_ = true;

    const share::Box box = *found;

    panels_.tend(asked("survey-box", Object{{"box", Value{id}}})
                     .here()
                     .then([this, box, forced](const share::Answer& got) {
                         if (!got.ok) {
                             if (forced) troubled(got.error);

                             return finished();
                         }

                         const Value* forest = talcite::json::member(*got.ok, "forest");

                         compared(box, forest != nullptr ? *forest : Value{Array{}}, forced);
                     })
                     .fail([this, forced](const std::exception& why) {
                         if (forced && !cancelled(why)) troubled(why.what());

                         finished();
                     }),
                 {});
}

void Panels::Postroom::compared(share::Box box, const Value& forest, bool forced) {
    mail::Listing there;

    // Sito z ustawień (S2e): plik zatrzymany regułą nie pojawia się w oknie zgody — demon i tak by go nie wziął.
    try {
        there = listing_of(share::sifted(share::checked(forest), share::sieve_of(panels_.settings_)));
    } catch (const std::exception& why) {
        if (forced) troubled(why.what());

        return finished();
    }

    const mail::Mailbox mine = mailbox(box);
    const mail::Post sent = post();

    panels_.tend(mail::recalled(sent, mine)
                     .then([mine](mail::Ledger ledger) {
                         return mail::listed(mine.here, mine.media).then([ledger = std::move(ledger)](mail::Listing here) mutable {
                             return std::pair<mail::Ledger, mail::Listing>{std::move(ledger), std::move(here)};
                         });
                     })
                     .here()
                     .then([this, mine, sent, there, forced](std::pair<mail::Ledger, mail::Listing> got) {
                         mail::Survey survey = mail::compared(mine, std::move(got.first), std::move(got.second), there);

                         // To, co zrobi znajomy u siebie, nie należy do tego okna.
                         std::erase_if(survey.differences, [](const mail::Difference& one) {
                             return one.from == mail::Side::here && one.change != mail::Change::clash;
                         });

                         if (survey.differences.empty()) {
                             if (forced) panels_.hint_->text(filled(Lang::instance().get("boxes", "nothing"), {mine.name}));

                             return finished();
                         }

                         const auto dialog = std::make_shared<SyncDialog>(std::move(survey));
                         const std::weak_ptr<SyncDialog> weak = dialog;

                         (void)dialog->on<talcite::ui::CloseEvent>([this, weak, sent](talcite::ui::CloseEvent&) {
                             const auto kept = weak.lock();
                             std::optional<std::vector<mail::Choice>> picked = kept ? kept->chosen() : std::nullopt;

                             if (!kept || !picked || picked->empty()) {
                                 finished();

                                 return false;
                             }

                             chosen(sent, kept->survey(), std::move(*picked));

                             return false;
                         });

                         panels_.modals_->open(dialog);
                     })
                     .fail([this, forced](const std::exception& why) {
                         if (forced && !cancelled(why)) troubled(why.what());

                         finished();
                     }),
                 {});
}

// Wybrane: to, co płynie od znajomego i nie jest usunięciem, ściąga demon; usunięcia i resztę robi
// od razu wrzutka.
void Panels::Postroom::chosen(mail::Post sent, mail::Survey survey, std::vector<mail::Choice> choices) {
    std::erase_if(choices, [](const mail::Choice& one) { return one.from != mail::Side::there; });

    Array files;

    for (const mail::Choice& one : choices) {
        const auto difference = std::find_if(survey.differences.begin(), survey.differences.end(),
                                             [&one](const mail::Difference& each) { return each.at == one.at; });

        if (difference != survey.differences.end() && difference->change != mail::Change::removed)
            files.push_back(Value{talcite::fs::stored(one.at)});
    }

    if (choices.empty()) return finished();

    if (files.empty()) return deliver(Pending{{}, std::move(sent), std::move(survey), std::move(choices)});

    const std::string box = [&survey, this] {
        for (const share::Box& one : boxes_)
            if (share::staging_of(one) == survey.box.there) return one.id;

        return std::string{};
    }();

    const std::size_t much = files.size();

    panels_.tend(asked("pull-box", Object{{"box", Value{box}}, {"files", Value{std::move(files)}}})
                     .here()
                     .then([this, sent, survey, choices, much](const share::Answer& got) mutable {
                         const Value* fetch = got.ok ? talcite::json::member(*got.ok, "fetch") : nullptr;
                         const Value* id = fetch != nullptr ? talcite::json::member(*fetch, "id") : nullptr;

                         if (id == nullptr || id->string() == nullptr) {
                             troubled(got.ok ? std::string{"bad"} : got.error);

                             return finished();
                         }

                         panels_.hint_->text(filled(Lang::instance().get("boxes", "pulling"), {std::to_string(much), survey.box.far}));

                         pending_ = Pending{*id->string(), std::move(sent), std::move(survey), std::move(choices)};
                     })
                     .fail([this](const std::exception& why) {
                         if (!cancelled(why)) troubled(why.what());

                         finished();
                     }),
                 {});
}

// Przed wrzutką skan tego, co przyszło (S2e): według ustawienia sam, po pytaniu albo wcale. Plik,
// który program antywirusowy uznał za groźny, zostaje w poczekalni — nie idzie na miejsce.
void Panels::Postroom::deliver(Pending pending) {
    std::vector<stdfs::path> files;

    for (const mail::Choice& one : pending.choices) {
        const auto difference = std::find_if(pending.survey.differences.begin(), pending.survey.differences.end(),
                                             [&one](const mail::Difference& each) { return each.at == one.at; });

        if (one.from == mail::Side::there && difference != pending.survey.differences.end() && difference->change != mail::Change::removed)
            files.push_back(pending.survey.box.there / one.at);
    }

    const Sweeping how = sweeping_of(panels_.settings_);

    if (files.empty() || how == Sweeping::off) return delivering(std::move(pending));

    if (how == Sweeping::automatic) return swept_deliver(std::move(pending), std::move(files));

    const Lang& said = Lang::instance();
    const auto question = std::make_shared<Question>(said.get("sweep", "title"),
                                                     filled(said.get("sweep", "asked"), {std::to_string(files.size())}), false,
                                                     std::vector<const char*>{"yes", "no"});
    const std::weak_ptr<Question> weak = question;

    (void)question->on<talcite::ui::CloseEvent>([this, weak, pending, files](talcite::ui::CloseEvent&) {
        const auto kept = weak.lock();

        if (kept && kept->changed() && kept->value() == "yes") swept_deliver(pending, files);
        else delivering(pending);

        return false;
    });

    panels_.modals_->open(question);
}

void Panels::Postroom::swept_deliver(Pending pending, std::vector<stdfs::path> files) {
    panels_.hint_->text(Lang::instance().get("sweep", "scanning"));

    panels_.tend(swept(std::move(files), "twa")
                     .here()
                     .then([this, pending](const Swept& got) mutable {
                         const stdfs::path staging = pending.survey.box.there;

                         std::erase_if(pending.choices, [&got, &staging](const mail::Choice& one) {
                             return one.from == mail::Side::there && holds(staging / one.at, got.infected);
                         });

                         panels_.hint_->text(got.files > 0 && got.unanswered == got.files ? Lang::instance().get("sweep", "unanswered")
                                                                                         : std::string{});

                         if (!got.infected.empty()) failed(*panels_.modals_, flagged(got.infected));

                         delivering(std::move(pending));
                     })
                     .fail([this](const std::exception& why) {
                         if (!cancelled(why)) troubled(why.what());

                         finished();
                     }),
                 {});
}

// **Wrzutka z poczekalni**: przeniesienie na miejsce z historią, księga z lasem znajomego, a zlecenie
// pobrania znika razem z resztą poczekalni.
void Panels::Postroom::delivering(Pending pending) {
    const std::string fetch = pending.fetch;
    const std::string title = filled(Lang::instance().get("mail", "title"), {addressed(pending.survey.box)});
    const mail::Listing there = pending.survey.there;
    const stdfs::path here = pending.survey.box.here;

    const auto tally = std::make_shared<shelf::Tally>();

    panels_.tend(mail::delivered(std::move(pending.post), std::move(pending.survey), std::move(pending.choices), tally, there)
                     .here()
                     .then([this, fetch, title, here, tally](const mail::Delivery&) {
                         panels_.hint_->text(std::string{});

                         (void)noted(*panels_.modals_, title,
                                     filled(Lang::instance().get("boxes", "brought"), {std::to_string(tally->done.load())}), nullptr);

                         for (const std::shared_ptr<Panel>& one : {panels_.left_, panels_.right_})
                             if (!one->computer() && within(one->where(), here)) panels_.revisit(one->where());

                         if (!fetch.empty())
                             panels_.tend(asked("forget-fetch", Object{{"fetch", Value{fetch}}}).then([](const share::Answer&) {}).fail([](const std::exception&) {}), {});

                         finished();
                     })
                     .fail([this](const std::exception& why) {
                         if (!cancelled(why)) troubled(why.what());

                         finished();
                     }),
                 {});
}

}
