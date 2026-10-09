#include "mailroom.hpp"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/event.hpp"
#include "talcite/form.hpp"
#include "talcite/fs.hpp"
#include "talcite/message.hpp"
#include "talcite/promise.hpp"
#include "twa/codecs.hpp"
#include "twa/lang.hpp"
#include "twa/shelf.hpp"
#include "twa/mailboxdialog.hpp"
#include "twa/mailboxesdialog.hpp"
#include "twa/syncdialog.hpp"

#include "dialogs.hpp"
#include "postroom.hpp"
#include "libraries.hpp"
#include "menus.hpp"
#include "promises.hpp"
#include "tallies.hpp"

// **Kiedy skrzynka pyta.** Nic nie biegnie w tle i nic nie pyta znienacka: skrzynkę przeglądamy,
// gdy człowiek do niej wchodzi (`arrival`), gdy coś do niej albo z niej wrzucił przez twa
// (`written`) i gdy o to poprosi (`forced`, „Synchronizuj teraz"). Odświeżenie panelu w skrzynce
// — także to z obserwacji katalogu, gdy coś pisze do niego inny program — tylko liczy, co czeka,
// i mówi to w tytule panelu; okna nie otwiera, bo plik w połowie kopiowania nie jest jeszcze czymś,
// o co warto pytać.
//
// **Jedno naraz.** Przeglądy, okna zgody i wrzutki idą po kolei z jednej kolejki: skrzynka
// w kolejce drugi raz tylko wzmacnia powód, a następna rusza, gdy poprzednia skończy — oknem,
// wrzutką albo niczym. „Nie teraz" pamięta, czego dotyczyło: to samo, co czeka, nie pyta drugi raz
// w tej sesji; nowa zmiana pyta znowu, a wymuszenie zawsze.
//
// **Tryby**: *sama* przenosi bez pytania to, co bezpieczne (`mail::unasked`), a o resztę pyta;
// *pytaj* otwiera okno zgody; *ręcznie* tylko liczy. Do biblioteki skrzynka jednostronna niesie
// planem wrzucenia (L8): pyta jednym zdaniem, a zgoda otwiera zwykłe okno planu. Wykonany plan
// ogłasza `CarriedEvent`, a skrzynka zapisuje z jego wpisu, co z niej już przeszło
// (`mail::received`).
namespace twa::ui {

namespace {

bool within(const std::filesystem::path& where, const std::filesystem::path& root) {
    if (where.empty() || root.empty()) return false;

    const std::filesystem::path inner = where.lexically_normal().lexically_relative(root.lexically_normal());

    return !inner.empty() && *inner.begin() != "..";
}

}

Panels::Mailroom::Mailroom(Panels& panels) : panels_(panels) {
    (void)panels_.on<CarriedEvent>([this](CarriedEvent& what) {
        carried(what);

        return false;
    });
}

mail::Post Panels::Mailroom::post() const {
    return mail::Post{panels_.settings_.where().parent_path() / "mailboxes", libraries(panels_.settings_), codecs::json()};
}

// Biblioteki, w których leżą końce skrzynki: z dysku (`shelf::found`, jak przy wejściu do
// katalogu), a do tego spis znanych korzeni z ustawień. Biblioteka przyniesiona na dysku z innego
// komputera w spisie jeszcze nie stoi, a skrzynka i tak ma pisać do jej historii.
talcite::Promise<mail::Post> Panels::Mailroom::posted(const mail::Mailbox& box) const {
    const codecs::Json json = codecs::json();

    return shelf::found(box.here, json).then([made = post(), there = box.there, json](std::optional<shelf::Library> near) {
        return shelf::found(there, json).then([made, near](std::optional<shelf::Library> far) {
            mail::Post more = made;

            for (const std::optional<shelf::Library>& one : {near, far})
                if (one && std::none_of(more.shelves.begin(), more.shelves.end(), [&one](const shelf::Library& known) {
                        return known.root.lexically_normal() == one->root.lexically_normal();
                    }))
                    more.shelves.push_back(*one);

            return more;
        });
    });
}

std::optional<mail::Mailbox> Panels::Mailroom::named(const std::string& name) const {
    for (const mail::Mailbox& one : mail::mailboxes(panels_.settings_))
        if (one.name == name) return one;

    return std::nullopt;
}

// Katalog obejrzany — skrzynki, których koniec to on albo leży nad nim, idą do kolejki.
void Panels::Mailroom::looked(const std::filesystem::path& where, Why why) {
    if (where.empty()) return;

    for (const mail::Mailbox& one : mail::touching(mail::mailboxes(panels_.settings_), where)) queued(one.name, why);

    next();

    // Skrzynki ze znajomymi mają swój ekran; samo odświeżenie panelu ich nie rusza.
    if (why == Why::arrival || why == Why::written) panels_.postroom_->looked(where, why == Why::written);
}

void Panels::Mailroom::queued(const std::string& name, Why why, bool first) {
    for (auto& [waiting, reason] : queue_) {
        if (waiting != name) continue;

        reason = std::max(reason, why);

        return;
    }

    if (first) queue_.emplace_front(name, why);
    else queue_.emplace_back(name, why);
}

void Panels::Mailroom::next() {
    if (busy_ || queue_.empty()) return;

    const auto [name, why] = queue_.front();

    queue_.pop_front();

    const std::optional<mail::Mailbox> box = named(name);

    if (!box) {
        next();

        return;
    }

    busy_ = true;

    panels_.tend(posted(*box)
                     .then([box = *box](mail::Post made) {
                         return mail::surveyed(made, box).then([made](mail::Survey survey) {
                             return std::pair<mail::Post, mail::Survey>{made, std::move(survey)};
                         });
                     })
                     .here()
                     .then([this, why](std::pair<mail::Post, mail::Survey> made) {
                         handled(std::move(made.first), std::move(made.second), why);
                     })
                     .fail([this, why](const std::exception& trouble) {
                         if (cancelled(trouble)) return;

                         // Koniec, którego nie ma (wyjęty dysk, udział bez sieci), nie pyta o nic —
                         // chyba że człowiek sam poprosił.
                         if (why == Why::forced) failed(*panels_.modals_, trouble.what());

                         finished();
                     }),
                 {});
}

void Panels::Mailroom::finished() {
    busy_ = false;

    next();
}

void Panels::Mailroom::handled(mail::Post post, mail::Survey survey, Why why) {
    const std::size_t much = survey.differences.size();

    waiting_[survey.box.name] = much;
    marked(survey.box, much);

    const bool forced = why == Why::forced;

    const auto declined = declined_.find(survey.box.name);

    const bool quiet = much == 0 || why == Why::refresh ||
                       (!forced && (survey.box.mode == mail::Mode::manual ||
                                    (declined != declined_.end() && declined->second == survey.differences)));

    if (quiet) {
        finished();

        return;
    }

    if (survey.library) {
        ask_drop(std::move(survey));

        return;
    }

    if (survey.box.mode == mail::Mode::own && (why == Why::arrival || why == Why::written)) {
        std::vector<mail::Choice> safe = mail::unasked(survey);

        if (!safe.empty()) {
            deliver(std::move(post), std::move(survey), std::move(safe), true);

            return;
        }
    }

    ask(std::move(post), std::move(survey));
}

// Tytuł panelu stojącego w skrzynce mówi, ile czeka.
void Panels::Mailroom::marked(const mail::Mailbox& box, std::size_t much) {
    for (const std::shared_ptr<Panel>& one : {panels_.left_, panels_.right_})
        if (!one->computer() && (within(one->where(), box.here) || within(one->where(), box.there))) one->waiting(much);
}

void Panels::Mailroom::ask(mail::Post post, mail::Survey survey) {
    const auto dialog = std::make_shared<SyncDialog>(std::move(survey));
    const std::weak_ptr<SyncDialog> weak = dialog;

    (void)dialog->on<talcite::ui::CloseEvent>([this, weak, post](talcite::ui::CloseEvent&) {
        const auto kept = weak.lock();

        if (!kept) return false;

        std::optional<std::vector<mail::Choice>> chosen = kept->chosen();

        if (!chosen || chosen->empty()) {
            declined_[kept->survey().box.name] = kept->survey().differences;

            finished();

            return false;
        }

        deliver(post, kept->survey(), std::move(*chosen), false);

        return false;
    });

    panels_.modals_->open(dialog);
}

// Do biblioteki: jedno zdanie, a zgoda otwiera okno planu wrzucenia z pozycjami skrzynki.
void Panels::Mailroom::ask_drop(mail::Survey survey) {
    const Lang& said = Lang::instance();

    const std::vector<std::filesystem::path> these = mail::items(survey);
    const std::string title = filled(said.get("mail", "title"), {addressed(survey.box)});
    const std::string text = filled(said.get("mail", "library"),
                                    {std::to_string(these.size()), talcite::fs::to_string(survey.library->root)});

    const auto asked = std::make_shared<talcite::ui::Message>(title, text, unboxed);
    const auto shared = std::make_shared<mail::Survey>(std::move(survey));
    const auto agreed = std::make_shared<bool>(false);
    const std::weak_ptr<talcite::ui::Message> weak = asked;

    const auto drop = buttoned_as(*asked, "mailsync", "drop");
    const auto later = buttoned_as(*asked, "mailsync", "later");

    drop->primary(true);

    (void)drop->on<talcite::ui::PickEvent>([weak, agreed](talcite::ui::PickEvent&) {
        *agreed = true;

        if (const auto kept = weak.lock()) kept->close();

        return true;
    });

    (void)later->on<talcite::ui::PickEvent>([weak](talcite::ui::PickEvent&) {
        if (const auto kept = weak.lock()) kept->close();

        return true;
    });

    escapable(*asked);

    (void)asked->on<talcite::ui::CloseEvent>([this, shared, agreed, these](talcite::ui::CloseEvent&) {
        const mail::Survey& one = *shared;

        if (!*agreed) {
            declined_[one.box.name] = one.differences;

            finished();

            return false;
        }

        const mail::Side to = one.box.kind == mail::Kind::sending ? mail::Side::there : mail::Side::here;
        const std::filesystem::path into = to == mail::Side::here ? one.box.here : one.box.there;

        dropping_ = one;

        panels_.open_drop(*one.library, these, into, one.box.moving);

        finished();

        return false;
    });

    panels_.modals_->open(asked);
}

// **Wrzutka**: okno z paskiem, potem komunikat z wynikiem i odświeżone końce. Tryb *sama* wrzuca bez
// okna i mówi tylko zdaniem w wierszu podpowiedzi, a o resztę pyta zaraz potem.
void Panels::Mailroom::deliver(mail::Post post, mail::Survey survey, std::vector<mail::Choice> choices, bool quiet) {
    const Lang& said = Lang::instance();

    const std::string title = filled(said.get("mail", "title"), {addressed(survey.box)});
    const mail::Mailbox box = survey.box;
    const auto tally = std::make_shared<shelf::Tally>();

    std::weak_ptr<talcite::ui::Form> weak;

    if (!quiet) {
        const auto progress = std::make_shared<talcite::ui::Form>(title);

        progress->body()->children().add(std::make_shared<Counted>(tally, "carrying", nullptr, std::string{}, "mail"));
        progress->body()->children().add(std::make_shared<Tallied>(50, tally));

        (void)buttoned_as(*progress, "dialog", "abort")->on<talcite::ui::PickEvent>([tally](talcite::ui::PickEvent&) {
            tally->halted.store(true);

            return true;
        });

        panels_.modals_->open(progress);

        weak = progress;
    }

    const auto ends = [this, box] {
        for (const std::shared_ptr<Panel>& one : {panels_.left_, panels_.right_})
            if (!one->computer() && (within(one->where(), box.here) || within(one->where(), box.there)))
                panels_.revisit(one->where());
    };

    panels_.tend(mail::delivered(std::move(post), std::move(survey), std::move(choices), tally)
                     .here()
                     .then([this, weak, tally, title, box, quiet, ends](const mail::Delivery& made) {
                         const Lang& said = Lang::instance();

                         if (const auto kept = weak.lock()) kept->close();

                         const std::string done = std::to_string(tally->done.load());
                         const std::string whole = std::to_string(tally->whole.load());

                         if (quiet) {
                             panels_.hint_->text(filled(said.get("mail", "itself"), {addressed(box), done}));
                         } else {
                             std::string text = tally->halted.load() ? filled(said.get("plan", "halted"), {done, whole})
                                                                     : filled(said.get("mail", "done"), {done, whole});

                             if (made.missed > 0)
                                 text += "\n" + filled(said.get("plan", "missed"), {std::to_string(made.missed)});

                             (void)noted(*panels_.modals_, title, text, nullptr);
                         }

                         ends();

                         // Po trybie *sama* pytamy od razu o resztę; po oknie liczymy tylko, co zostało.
                         queued(box.name, quiet ? Why::rest : Why::refresh, true);

                         finished();
                     })
                     .fail([this, weak, ends](const std::exception& why) {
                         if (cancelled(why)) return;

                         if (const auto kept = weak.lock()) kept->close();

                         failed(*panels_.modals_, why.what());

                         ends();

                         finished();
                     }),
                 {});
}

// Wykonany plan wrzucenia, który ruszył ze skrzynki: księga zapisuje, co z niej przeszło.
void Panels::Mailroom::carried(const CarriedEvent& what) {
    if (!dropping_ || !dropping_->library) return;

    if (what.root().lexically_normal() != dropping_->library->root.lexically_normal()) return;

    // Plan, który nic ze skrzynki nie przyniósł — porzucone okno skrzynki, a potem zwykłe F5 z innego
    // katalogu do tej samej biblioteki — nie jest odpowiedzią skrzynce; przegląd czeka na swój.
    const std::filesystem::path& source =
        dropping_->box.kind == mail::Kind::sending ? dropping_->box.here : dropping_->box.there;

    const bool ours = std::any_of(what.entry().steps.begin(), what.entry().steps.end(), [&source](const shelf::Step& one) {
        const auto* brought = std::get_if<shelf::Brought>(&one);

        return brought != nullptr && within(brought->origin, source);
    });

    if (!ours) return;

    const mail::Survey survey = std::move(*dropping_);

    dropping_.reset();

    const mail::Ledger ledger = mail::received(survey, what.entry());
    const std::string name = survey.box.name;

    panels_.tend(mail::kept(post(), survey.box, ledger).here().then([this, name] {
        queued(name, Why::refresh);
        next();
    }).fail([this](const std::exception& why) {
        if (cancelled(why)) return;

        failed(*panels_.modals_, why.what());
    }),
                 {});
}

// **Wykaz skrzynek**; kursor na skrzynce, w której stoi czynny panel.
void Panels::Mailroom::open_list() {
    const std::vector<mail::Mailbox> boxes = mail::mailboxes(panels_.settings_);

    std::optional<std::size_t> cursor;

    for (std::size_t at = 0; at < boxes.size() && !cursor; ++at)
        if (!mail::touching(std::vector<mail::Mailbox>{boxes[at]}, panels_.active_->where()).empty()) cursor = at;

    const auto dialog = std::make_shared<MailboxesDialog>(boxes, waiting_, cursor);
    const std::weak_ptr<MailboxesDialog> weak = dialog;

    (void)dialog->on<talcite::ui::CloseEvent>([this, weak, boxes](talcite::ui::CloseEvent&) {
        const auto kept = weak.lock();

        if (!kept || !kept->answer()) return false;

        const MailboxesDialog::Answer answer = *kept->answer();

        if (answer.act == MailboxesDialog::Answer::Act::fresh) {
            const std::shared_ptr<Panel>& other = panels_.active_ == panels_.left_ ? panels_.right_ : panels_.left_;

            if (panels_.active_->computer() || panels_.active_->where().empty()) {
                failed(*panels_.modals_, Lang::instance().get("mail", "nowhere"));

                return false;
            }

            edit(mail::fresh(panels_.active_->where(), other->computer() ? std::filesystem::path{} : other->where(),
                             mail::Kind::sending),
                 false);

            return false;
        }

        if (answer.at >= boxes.size()) return false;

        if (answer.act == MailboxesDialog::Answer::Act::edit) {
            edit(boxes[answer.at], true);

            return false;
        }

        queued(boxes[answer.at].name, Why::forced);
        next();

        return false;
    });

    panels_.modals_->open(dialog);
}

// Okno jednej skrzynki; OK zapisuje wykaz w ustawieniach, zamknięcie skrzynki zdejmuje też jej
// księgę. Po zapisie skrzynka przegląda się jak przy wejściu — nowa od razu mówi, co czeka.
void Panels::Mailroom::edit(mail::Mailbox box, bool known) {
    const auto dialog = std::make_shared<MailboxDialog>(std::move(box), known);
    const std::weak_ptr<MailboxDialog> weak = dialog;

    (void)dialog->on<talcite::ui::CloseEvent>([this, weak](talcite::ui::CloseEvent&) {
        const auto kept = weak.lock();

        if (!kept || !kept->changed()) return false;

        const mail::Mailbox made = kept->value();

        std::vector<mail::Mailbox> list = mail::mailboxes(panels_.settings_);

        std::erase_if(list, [&made](const mail::Mailbox& one) { return one.name == made.name; });

        if (!kept->closed()) list.push_back(made);

        mail::set_mailboxes(panels_.settings_, list);
        Menus::stored(panels_);

        waiting_.erase(made.name);
        declined_.erase(made.name);

        if (kept->closed()) {
            marked(made, 0);

            panels_.tend(mail::forgotten(post(), made).here().fail([](const std::exception&) {}), {});

            return false;
        }

        queued(made.name, Why::arrival);
        next();

        return false;
    });

    panels_.modals_->open(dialog);
}

}
