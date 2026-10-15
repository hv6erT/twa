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
#include "tallies.hpp"

// Mailboxes on screen: when to survey a mailbox, whom to ask and what to show. Like `Batch`, this
// is a class nested in `Panels`, because it drives the screen's windows and its drop-in to the
// library.
//
// When a mailbox asks. Nothing runs in the background and nothing asks out of the blue: a mailbox
// is surveyed when the user enters it (`arrival`), when they put something into it or take
// something out of it through twa (`written`), and when they ask for it (`forced`, "Sync now").
// Refreshing a panel inside a mailbox, including a refresh caused by watching the folder while
// another program writes to it, only counts what waits and shows the count in the panel's title.
// It opens no window, because a file that is half copied is not yet worth asking about.
//
// One at a time. Surveys, consent windows and transfers run in order from a single queue: a
// mailbox queued a second time only strengthens its reason, and the next one starts when the
// previous one ends, with a window, a transfer or nothing. "Not now" remembers what it was about:
// the same waiting changes do not ask again in this session; a new change asks again, and a
// forced survey always does.
//
// Modes: "by itself" carries what is safe without asking (`mail::unasked`) and asks about the
// rest; "ask" opens the consent window; "manually" only counts. Into a library, a one-way mailbox
// carries through a drop-in plan: it asks with one sentence, and consent opens the usual plan
// window. The executed plan announces `CarriedEvent`, and the mailbox records from its entry what
// has already come across (`mail::received`).
namespace twa::ui {

namespace {

// Whether `where` is `root` itself or lies somewhere below it. Empty paths are never within.
bool within(const std::filesystem::path& where, const std::filesystem::path& root) {
    if (where.empty() || root.empty()) return false;

    const std::filesystem::path inner = where.lexically_normal().lexically_relative(root.lexically_normal());

    return !inner.empty() && *inner.begin() != "..";
}

}

// Subscribes to `CarriedEvent`, so that a drop-in plan started from a mailbox is recorded when it
// finishes.
Panels::Mailroom::Mailroom(Panels& panels) : panels_(panels) {
    heard_.push_back(panels_.on<CarriedEvent>([this](CarriedEvent& what) {
        carried(what);

        return false;
    }));
}

// The post office for the mailboxes: their state folder next to the settings file, the known
// libraries and the JSON codec.
mail::Post Panels::Mailroom::post() const {
    return mail::Post{panels_.settings_.where().parent_path() / "mailboxes", libraries(panels_.settings_), codecs::json(),
                      trash_period(panels_.settings_)};
}

// The post office for one mailbox, with the libraries its ends lie in: found on disk
// (`shelf::found`, as when entering a folder), on top of the list of known roots from the
// settings. A library brought on a disk from another computer is not on that list yet, and the
// mailbox still has to write to its history.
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

// The mailbox with this name from the settings, or nothing when it has since been closed.
std::optional<mail::Mailbox> Panels::Mailroom::named(const std::string& name) const {
    for (const mail::Mailbox& one : mail::mailboxes(panels_.settings_))
        if (one.name == name) return one;

    return std::nullopt;
}

// A folder was looked at: every mailbox whose end is this folder or lies above it is queued.
void Panels::Mailroom::looked(const std::filesystem::path& where, Why why) {
    if (where.empty()) return;

    for (const mail::Mailbox& one : mail::touching(mail::mailboxes(panels_.settings_), where)) queued(one.name, why);

    next();

    // Mailboxes shared with friends have their own screen; a plain panel refresh leaves them alone.
    if (why == Why::arrival || why == Why::written) panels_.postroom_->looked(where, why == Why::written);
}

// Puts a mailbox in the queue, at the front when `first` is set. A mailbox already queued keeps
// its place and takes the stronger of the two reasons. Reasons go from the weakest: `refresh`
// only counts what waits; `arrival` and `written` (a write through twa) ask according to the
// mode; `rest` asks, after "by itself" has carried what it may, about what the mode left behind;
// `forced` always asks, also in "manually" mode and after "Not now".
void Panels::Mailroom::queued(const std::string& name, Why why, bool first) {
    for (auto& [waiting, reason] : queue_) {
        if (waiting != name) continue;

        reason = std::max(reason, why);

        return;
    }

    if (first) queue_.emplace_front(name, why);
    else queue_.emplace_back(name, why);
}

// Starts the survey of the next queued mailbox unless one is in progress. A mailbox that no
// longer exists is skipped.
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
                     .recover([this, why](const std::exception& trouble) {
                         // An end that is not there (an unplugged disk, a share without network)
                         // asks nothing, unless the user asked for this survey.
                         if (why == Why::forced) failed(*panels_.modals_, trouble.what());

                         finished();
                     }),
                 {});
}

// Ends the current turn and lets the next queued mailbox start.
void Panels::Mailroom::finished() {
    busy_ = false;

    next();
}

// Acts on a finished survey: records the count in the panels' titles, and then stays quiet, asks
// about a drop-in to a library, carries the safe part by itself, or opens the consent window,
// depending on the reason, the mode and what the user has already declined.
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

// The title of a panel standing in the mailbox says how much waits.
void Panels::Mailroom::marked(const mail::Mailbox& box, std::size_t much) {
    for (const std::shared_ptr<Panel>& one : {panels_.left_, panels_.right_})
        if (!one->computer() && (within(one->where(), box.here) || within(one->where(), box.there))) one->waiting(much);
}

// Opens the consent window. Declining (or choosing nothing) remembers the differences, so the
// same state does not ask again; consent carries the chosen items.
void Panels::Mailroom::ask(mail::Post post, mail::Survey survey) {
    const auto dialog = std::make_shared<SyncDialog>(std::move(survey));
    const std::weak_ptr<SyncDialog> weak = dialog;

    dialog->keep(dialog->on<talcite::ui::CloseEvent>([this, weak, post](talcite::ui::CloseEvent&) {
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
    }));

    panels_.unbidden(dialog);
}

// Into a library: one sentence, and consent opens the drop-in plan window with the mailbox's items.
void Panels::Mailroom::ask_drop(mail::Survey survey) {
    const Lang& said = Lang::instance();

    const std::vector<std::filesystem::path> these = mail::items(survey);
    const std::string title = filled(said.get("mail", "title"), {addressed(survey.box)});
    const std::string text = filled(said.get("mail", "library"),
                                    {std::to_string(these.size()), talcite::fs::to_string(survey.library->root)});

    const auto asked = std::make_shared<Hooked<talcite::ui::Message>>(title, text, unboxed);
    const auto shared = std::make_shared<mail::Survey>(std::move(survey));
    const auto agreed = std::make_shared<bool>(false);
    const std::weak_ptr<talcite::ui::Message> weak = asked;

    const auto drop = buttoned_as(*asked, "mailsync", "drop");
    const auto later = buttoned_as(*asked, "mailsync", "later");

    drop->primary(true);

    asked->keep(drop->on<talcite::ui::PickEvent>([weak, agreed](talcite::ui::PickEvent&) {
        *agreed = true;

        if (const auto kept = weak.lock()) kept->close();

        return true;
    }));

    asked->keep(later->on<talcite::ui::PickEvent>([weak](talcite::ui::PickEvent&) {
        if (const auto kept = weak.lock()) kept->close();

        return true;
    }));

    asked->keep(escapable(*asked));

    asked->keep(asked->on<talcite::ui::CloseEvent>([this, shared, agreed, these](talcite::ui::CloseEvent&) {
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
    }));

    panels_.unbidden(asked);
}

// A transfer: a window with a progress bar, then a message with the result and refreshed ends.
// "By itself" mode carries without a window and reports only with a sentence in the hint line,
// and then asks about the rest right away.
void Panels::Mailroom::deliver(mail::Post post, mail::Survey survey, std::vector<mail::Choice> choices, bool quiet) {
    const Lang& said = Lang::instance();

    const std::string title = filled(said.get("mail", "title"), {addressed(survey.box)});
    const mail::Mailbox box = survey.box;
    const auto tally = std::make_shared<shelf::Tally>();

    std::weak_ptr<talcite::ui::Form> weak;

    if (!quiet) {
        const auto progress = std::make_shared<Hooked<talcite::ui::Form>>(title);

        progress->body()->children().add(std::make_shared<Counted>(tally, "carrying", nullptr, std::string{}, "mail"));
        progress->body()->children().add(std::make_shared<Tallied>(50, tally));

        progress->keep(buttoned_as(*progress, "dialog", "abort")->on<talcite::ui::PickEvent>([tally](talcite::ui::PickEvent&) {
            tally->halt();

            return true;
        }));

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
                             panels_.announce(filled(said.get("mail", "itself"), {addressed(box), done}));
                         } else {
                             std::string text = tally->halted.load() ? filled(said.counted(tally->whole.load(), "plan", "halted"), {done, whole})
                                                                     : filled(said.get("mail", "done"), {done, whole});

                             if (made.missed > 0)
                                 text += "\n" + filled(said.get("plan", "missed"), {std::to_string(made.missed)});

                             (void)noted(*panels_.modals_, title, text, nullptr);
                         }

                         ends();

                         // After "by itself" we ask about the rest at once; after the window we only
                         // count what is left.
                         queued(box.name, quiet ? Why::rest : Why::refresh, true);

                         finished();
                     })
                     .recover([this, weak, ends](const std::exception& why) {
                         if (const auto kept = weak.lock()) kept->close();

                         failed(*panels_.modals_, why.what());

                         ends();

                         finished();
                     }),
                 {});
}

// A plan finished: the history entry it produced and the library it lies in. A mailbox listens,
// because its drop-in to a library goes through a plan; from the entry it learns what has come
// across. Only the drop-in started from this mailbox counts, and its ledger records it.
void Panels::Mailroom::carried(const CarriedEvent& what) {
    if (!dropping_ || !dropping_->library) return;

    if (what.root().lexically_normal() != dropping_->library->root.lexically_normal()) return;

    // A plan that brought nothing from the mailbox (the mailbox window left alone, then an ordinary
    // F5 from another folder into the same library) is no answer to the mailbox; the survey waits
    // for its own.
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

    panels_.tend(mail::kept(post(), survey.box, ledger)
                     .here()
                     .then([this, name] {
                         queued(name, Why::refresh);
                         next();
                     })
                     .recover([this](const std::exception& why) { failed(*panels_.modals_, why.what()); }),
                 {});
}

// The list of mailboxes, with the cursor on the mailbox the active panel stands in.
void Panels::Mailroom::open_list() {
    const std::vector<mail::Mailbox> boxes = mail::mailboxes(panels_.settings_);

    std::optional<std::size_t> cursor;

    for (std::size_t at = 0; at < boxes.size() && !cursor; ++at)
        if (!mail::touching(std::vector<mail::Mailbox>{boxes[at]}, panels_.active_->where()).empty()) cursor = at;

    const auto dialog = std::make_shared<MailboxesDialog>(boxes, waiting_, cursor);
    const std::weak_ptr<MailboxesDialog> weak = dialog;

    dialog->keep(dialog->on<talcite::ui::CloseEvent>([this, weak, boxes](talcite::ui::CloseEvent&) {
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
    }));

    panels_.modals_->open(dialog);
}

// The window of a single mailbox. OK writes the list into the settings, and closing the mailbox
// also removes its ledger. After saving, the mailbox is surveyed as on arrival, so a new one says
// at once what waits.
void Panels::Mailroom::edit(mail::Mailbox box, bool known) {
    const auto dialog = std::make_shared<MailboxDialog>(std::move(box), known);
    const std::weak_ptr<MailboxDialog> weak = dialog;

    dialog->keep(dialog->on<talcite::ui::CloseEvent>([this, weak](talcite::ui::CloseEvent&) {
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

            panels_.tend(mail::forgotten(post(), made).here().recover([](const std::exception&) {}), {});

            return false;
        }

        queued(made.name, Why::arrival);
        next();

        return false;
    }));

    panels_.modals_->open(dialog);
}

}
