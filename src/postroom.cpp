#include "postroom.hpp"

#include <algorithm>
#include <exception>
#include <utility>

#include "talcite/fs.hpp"
#include "talcite/message.hpp"
#include "twa/codecs.hpp"
#include "twa/fetch.hpp"
#include "twa/sharing.hpp"
#include "twa/sieve.hpp"
#include "twa/lang.hpp"
#include "twa/offerdialog.hpp"
#include "twa/syncdialog.hpp"
#include "twa/wire.hpp"
#include "twa/places.hpp"
#include "delivery.hpp"
#include "libraries.hpp"
#include "messages.hpp"
#include "shareroom.hpp"
#include "sweep.hpp"
#include "troubles.hpp"

// Mailboxes with friends on screen. Everything the daemon knows about them comes back here as
// the list of boxes and as the "boxes" event; the screen runs the dialogs and the delivery.
//
// Survey of a box that flows to us: the box's forest at the friend's end (through the daemon), our
// end and the ledger. This is the same comparison as for a local mailbox (`mail::compared`), only
// with the friend's forest as the other end. The approval dialog shows what we can do ourselves:
// what is new or changed at the friend's, what was removed there, and conflicts. Our own changes in
// a two-way box are taken by the friend when the friend surveys their side: the writing is always
// done by the side the files flow to.
//
// Fetch and delivery: the daemon downloads the chosen files into a staging folder in our end (the
// "pull-box" request), and when they arrive, the ordinary mailbox delivery moves them from staging
// to their place, with history and undo; the ledger remembers the friend's forest. What was removed
// at the friend's goes to our trash by the same delivery.
//
// When: on entering the box, when the friend reports something new, and on "Sync now". Writing into
// a box that flows from us tells the friend. A box into a library does not go over the network: the
// library on our side gets files through an ordinary local mailbox or F5.
namespace twa::ui {

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Array;
using talcite::json::Object;
using talcite::json::Value;

// What a survey of a box gathers before the comparison: the post with the libraries of our end,
// the ledger and our end as it lies.
struct Gathered {
    mail::Post sent;
    mail::Ledger ledger;
    mail::Listing here;
};

// The friend's forest as the other end of the comparison.
mail::Listing listing_of(const std::vector<share::Shared>& forest) {
    mail::Listing made;

    for (const share::Shared& one : forest) made[one.shown] = mail::Found{mail::Stamp{one.size, one.changed}, one.runnable};

    return made;
}

}

// The screen part of mailboxes with friends: the list and offers, the survey of a box that flows to
// us, the daemon's fetch of the chosen files and the delivery from staging. A screen class like
// `Mailroom`; it talks to the daemon through `Shareroom`.
Panels::Postroom::Postroom(Panels& panels) : panels_(panels) {}

// Sends a request to the daemon through the share room and promises its answer.
talcite::Promise<share::Answer> Panels::Postroom::asked(std::string ask, Object with) {
    return panels_.shareroom_->asked(std::move(ask), std::move(with));
}

// The mail setup: the mailboxes folder next to the settings file, the JSON codec and the trash
// period of histories outside libraries. The libraries come from the disk, for each box
// (`mail::shelved`).
mail::Post Panels::Postroom::post() const {
    return mail::Post{panels_.settings_.where().parent_path() / "mailboxes", {}, codecs::json(), trash_period(panels_.settings_)};
}

// The box as the delivery knows it, with the far end named after the friend.
mail::Mailbox Panels::Postroom::mailbox(const share::Box& one) const {
    mail::Mailbox made = share::mailbox_of(one);

    const auto name = names_.find(one.kin);

    made.far = name != names_.end() ? name->second : std::string{};

    return made;
}

// The boxes as the dialog lists them, each with its friend's name, or "?" for a friend we do not
// know by name.
std::vector<FriendBox> Panels::Postroom::shown() const {
    std::vector<FriendBox> made;

    for (const share::Box& one : boxes_) {
        const auto name = names_.find(one.kin);

        made.push_back(FriendBox{one, name != names_.end() ? name->second : std::string{"?"}});
    }

    return made;
}

// Tells the user that the daemon refused, with the reason in words.
void Panels::Postroom::troubled(const std::string& why) {
    failed(*panels_.modals_, filled(Lang::instance().get("sharing", "refused"), {reason_of(why)}));
}

// A new list from the daemon: the dialog refreshes, and a box with news of something new surveys
// itself. The `share.boxes` setting remembers whether any box exists, so that a later start knows
// whether to ask the daemon at all.
void Panels::Postroom::known(std::vector<share::Box> boxes) {
    boxes_ = std::move(boxes);
    listed_ = true;

    const bool any = !boxes_.empty();

    if (panels_.settings_.get<bool>("share", "boxes") != any) {
        panels_.settings_.set("share", "boxes", any);
        panels_.tend(panels_.settings_.write().recover([](const std::exception&) {}), {});
    }

    if (const auto open = open_.lock()) open->refreshed(shown());

    for (const share::Box& one : boxes_)
        if (one.news && one.course == share::Course::agreed && mail::flows(one.kind, mail::Side::there)) queued(one.id, Why::news);

    next();
}

// An event from the daemon: "boxes" brings a new list; "fetches" reports the pending fetch, which
// on success goes on to the delivery and on failure or cancellation ends with a message.
void Panels::Postroom::heard(const Value& event) {
    const Value* kind = talcite::json::member(event, "event");
    const std::string what = kind != nullptr && kind->string() != nullptr ? *kind->string() : std::string{};

    if (what == "boxes") return known(boxes_of(talcite::json::member(event, "boxes")));

    if (what != "fetches" || !pending_) return;

    const Value* list = talcite::json::member(event, "fetches");

    if (list == nullptr || list->array() == nullptr) return;

    for (const Value& each : *list->array()) {
        const std::optional<share::Glance> glanced = share::glance_of(each);
        const share::Fetch* one = glanced ? &glanced->fetch : nullptr;

        if (one == nullptr || one->id != pending_->fetch) continue;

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

// Opens the list of boxes, with the cursor on the given box, after learning the friends' names and
// the boxes from the daemon.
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

                         dialog->keep(dialog->on<talcite::ui::CloseEvent>([this, weak](talcite::ui::CloseEvent&) {
                             const auto kept = weak.lock();

                             if (kept && kept->answer()) done(*kept->answer());

                             return false;
                         }));

                         open_ = dialog;
                         panels_.modals_->open(dialog);
                     })
                     .recover([this](const std::exception& why) {
                         troubled(why.what());
                     }),
                 {});
}

// Carries out what the list dialog was closed with: offer, accept, close, or a requested sync.
void Panels::Postroom::done(BoxesDialog::Answer answer) {
    using Act = BoxesDialog::Answer::Act;

    if (answer.act == Act::offer) return offer();

    if (answer.act == Act::accept) return accept(answer.id);

    if (answer.act == Act::close) return close(answer.id);

    queued(answer.id, Why::forced);
    next();
}

// A new box: our end is the folder in the active panel; the friend, the direction and the kinds of
// media come from the dialog.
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

                         dialog->keep(dialog->on<talcite::ui::CloseEvent>([this, weak, here](talcite::ui::CloseEvent&) {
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
                                              .recover([this](const std::exception& why) {
                                                  troubled(why.what());
                                              }),
                                          {});

                             return false;
                         }));

                         panels_.modals_->open(dialog);
                     })
                     .recover([this](const std::exception& why) {
                         troubled(why.what());
                     }),
                 {});
}

// Accept here: our end of an offered box is the folder in the active panel.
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
                     .recover([this](const std::exception& why) {
                         troubled(why.what());
                     }),
                 {});
}

// Asks whether to close the box and, when the user chooses to, asks the daemon to close it and
// reopens the list. Closing is told to the friend and cannot be undone, so it is a `Confirm` like
// unfriending and revoking: Cancel is the primary button, and Enter and Esc leave the box open.
void Panels::Postroom::close(const std::string& id) {
    const auto found = std::find_if(boxes_.begin(), boxes_.end(), [&id](const share::Box& one) { return one.id == id; });
    const Lang& said = Lang::instance();
    const auto asking = confirmed(*panels_.modals_, said.get("boxes", "close_title"),
                                  filled(said.get("boxes", "close_asked"), {found != boxes_.end() ? found->name : id}), "boxes", "close");
    const std::weak_ptr<Confirm> weak = asking;

    asking->keep(asking->on<talcite::ui::CloseEvent>([this, weak, id](talcite::ui::CloseEvent&) {
        const auto kept = weak.lock();

        if (!kept || !kept->agreed()) return false;

        panels_.tend(asked("close-box", Object{{"box", Value{id}}})
                         .here()
                         .then([this](const share::Answer& got) {
                             if (!got.ok) troubled(got.error);

                             open_list();
                         })
                         .recover([this](const std::exception& why) {
                             troubled(why.what());
                         }),
                     {});

        return false;
    }));
}

// A panel entered a folder, or twa wrote something into it. A box that flows to us surveys
// itself; a box that flows from us tells the friend. The list of boxes comes from the daemon; while
// we do not have it, and it was once non-empty, we ask for it first, once at a time. Only a list
// we got counts as having it (`known`): a refusal or a silent daemon leaves the next look to ask
// again. A look that comes while the question is out is dropped; when the list comes, the boxes
// with news survey themselves anyway.
void Panels::Postroom::looked(const stdfs::path& where, bool written) {
    if (!listed_) {
        if (listing_ || !panels_.settings_.get<bool>("share", "boxes")) return;

        listing_ = true;

        panels_.tend(asked("boxes")
                         .here()
                         .then([this, where, written](const share::Answer& got) {
                             listing_ = false;

                             if (!got.ok) return;

                             known(boxes_of(talcite::json::member(*got.ok, "boxes")));

                             looked(where, written);
                         })
                         .recover([this](const std::exception&) { listing_ = false; }),
                     {});

        return;
    }

    for (const share::Box& one : boxes_) {
        if (one.course != share::Course::agreed || !twa::within(where, one.here)) continue;

        if (written && mail::flows(one.kind, mail::Side::here))
            panels_.tend(asked("news-box", Object{{"box", Value{one.id}}}).then([](const share::Answer&) {}).recover([](const std::exception&) {}), {});

        if (!written && mail::flows(one.kind, mail::Side::there)) queued(one.id, Why::news);
    }

    next();
}

// Ends the current survey or delivery, and lets the next queued box start.
void Panels::Postroom::finished() {
    turns_.finished();

    next();
}

// Puts a box in the queue of surveys, the same one as the local mailboxes' (`Turns`): `news` when
// the box itself has something new or was looked at, `forced` when the person asked for it.
void Panels::Postroom::queued(const std::string& id, Why why) { turns_.queued(id, why); }

// Survey of the next queued box, unless one is in progress: the friend's forest, then the
// comparison and the approval dialog. Unless the person asked for it, a problem stays silent, and
// no differences open nothing. A box that is gone meanwhile is skipped.
void Panels::Postroom::next() {
    const std::optional<std::pair<std::string, Why>> turn = turns_.next();

    if (!turn) return;

    const std::string id = turn->first;
    const bool forced = turn->second == Why::forced;

    const auto found = std::find_if(boxes_.begin(), boxes_.end(), [&id](const share::Box& one) { return one.id == id; });

    if (found == boxes_.end()) return finished();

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
                     .recover([this, forced](const std::exception& why) {
                         if (forced) troubled(why.what());

                         finished();
                     }),
                 {});
}

// Compares the friend's forest with our end and the ledger and opens the approval dialog for the
// differences that are ours to act on.
void Panels::Postroom::compared(share::Box box, const Value& forest, bool forced) {
    mail::Listing there;

    // The sieve from the settings: a file stopped by a rule does not appear in the approval dialog,
    // since the daemon would not take it anyway.
    try {
        there = listing_of(share::sifted(share::checked(forest), share::sieve_of(panels_.settings_)));
    } catch (const std::exception& why) {
        if (forced) troubled(why.what());

        return finished();
    }

    const mail::Mailbox mine = mailbox(box);

    panels_.tend(mail::shelved(post(), mine)
                     .then([mine](mail::Post sent) {
                         return mail::recalled(sent, mine).then([mine, sent](mail::Ledger ledger) {
                             return mail::listed(mine.here, mine.media).then([sent, ledger = std::move(ledger)](mail::Listing here) mutable {
                                 return Gathered{std::move(sent), std::move(ledger), std::move(here)};
                             });
                         });
                     })
                     .here()
                     .then([this, mine, there, forced](Gathered got) {
                         const mail::Post sent = std::move(got.sent);

                         mail::Survey survey = mail::compared(mine, std::move(got.ledger), std::move(got.here), there);

                         // What the friend does on their side does not belong in this dialog.
                         std::erase_if(survey.differences, [](const mail::Difference& one) {
                             return one.from == mail::Side::here && one.change != mail::Change::clash;
                         });

                         if (survey.differences.empty()) {
                             if (forced) panels_.announce(filled(Lang::instance().get("boxes", "nothing"), {mine.name}));

                             return finished();
                         }

                         const auto dialog = std::make_shared<SyncDialog>(std::move(survey));
                         const std::weak_ptr<SyncDialog> weak = dialog;

                         dialog->keep(dialog->on<talcite::ui::CloseEvent>([this, weak, sent](talcite::ui::CloseEvent&) {
                             const auto kept = weak.lock();
                             std::optional<std::vector<mail::Choice>> picked = kept ? kept->chosen() : std::nullopt;

                             if (!kept || !picked || picked->empty()) {
                                 finished();

                                 return false;
                             }

                             chosen(sent, kept->survey(), std::move(*picked));

                             return false;
                         }));

                         panels_.unbidden(dialog);
                     })
                     .recover([this, forced](const std::exception& why) {
                         if (forced) troubled(why.what());

                         finished();
                     }),
                 {});
}

// The chosen changes: what flows from the friend and is not a removal is downloaded by the daemon;
// removals and the rest are done at once by the delivery.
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

                         panels_.announce(filled(Lang::instance().counted(much, "boxes", "pulling"), {std::to_string(much), survey.box.far}));

                         pending_ = Pending{*id->string(), std::move(sent), std::move(survey), std::move(choices)};
                     })
                     .recover([this](const std::exception& why) {
                         troubled(why.what());

                         finished();
                     }),
                 {});
}

// Before the delivery, what arrived is scanned: automatically, after asking, or not at all,
// according to the setting. A file the antivirus found dangerous stays in staging and does not go
// to its place. Esc on the question decides nothing, as with a drop-in from a share
// (`Shareroom::guarded`): nothing moves, the files wait in staging, and the next sync asks again.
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
                                                     filled(said.counted(files.size(), "sweep", "asked"), {std::to_string(files.size())}), false,
                                                     std::vector<const char*>{"yes", "no"});
    const std::weak_ptr<Question> weak = question;

    question->keep(question->on<talcite::ui::CloseEvent>([this, weak, pending, files](talcite::ui::CloseEvent&) {
        const auto kept = weak.lock();

        if (!kept || !kept->changed()) {
            finished();

            return false;
        }

        if (kept->value() == "yes") swept_deliver(pending, files);
        else delivering(pending);

        return false;
    }));

    panels_.unbidden(question);
}

// Scans the arrived files with the antivirus, drops the infected ones from the choices, reports
// them, and delivers the rest.
void Panels::Postroom::swept_deliver(Pending pending, std::vector<stdfs::path> files) {
    panels_.announce(Lang::instance().get("sweep", "scanning"));

    panels_.tend(swept(std::move(files), "twa")
                     .here()
                     .then([this, pending](const Swept& got) mutable {
                         const stdfs::path staging = pending.survey.box.there;

                         std::erase_if(pending.choices, [&got, &staging](const mail::Choice& one) {
                             return one.from == mail::Side::there && holds(staging / one.at, got.infected);
                         });

                         panels_.announce(got.files > 0 && got.unanswered == got.files ? Lang::instance().get("sweep", "unanswered")
                                                                                         : std::string{});

                         if (!got.infected.empty()) failed(*panels_.modals_, flagged(got.infected));

                         delivering(std::move(pending));
                     })
                     .recover([this](const std::exception& why) {
                         troubled(why.what());

                         finished();
                     }),
                 {});
}

// A delivery from a friend's mailbox as a job of the queue (`Delivery`), with what its end needs:
// the fetch request to forget, the title and the folder on this side.
class Panels::Postroom::Handover : public Panels::Delivery {
public:
    Handover(Postroom& room, Pending pending)
        : Delivery(room.panels_, std::move(pending.post), pending.survey, std::move(pending.choices), pending.survey.there),
          room_(room), fetch_(std::move(pending.fetch)),
          title_(filled(Lang::instance().get("mail", "title"), {addressed(pending.survey.box)})), here_(pending.survey.box.here) {}

protected:
    void arrived(const mail::Delivery& made) override;

    void broken(const std::string& why) override;

private:
    Postroom& room_;
    std::string fetch_;
    std::string title_;
    stdfs::path here_;
};

// Delivery from staging: the move to the place with history, the ledger with the friend's forest,
// and the fetch request is forgotten together with the rest of the staging area. It waits its turn
// in the queue with the file operations and the plans, with its count and Cancel in the hint line.
void Panels::Postroom::delivering(Pending pending) {
    panels_.queue_->add(std::make_shared<Handover>(*this, std::move(pending)));
}

// The end of a delivery: a message by itself with how many items came, the panels on this side read
// again, the fetch request forgotten, and the next turn.
void Panels::Postroom::Handover::arrived(const mail::Delivery&) {
    const std::size_t done = tally().done.load();

    panels_.announce(std::string{});
    panels_.unbidden(note(title_, filled(Lang::instance().counted(done, "boxes", "brought"), {std::to_string(done)}), nullptr));

    for (const std::shared_ptr<Panel>& one : {panels_.left_, panels_.right_})
        if (!one->computer() && twa::within(one->where(), here_)) panels_.revisit(one->where());

    if (!fetch_.empty())
        panels_.tend(room_.asked("forget-fetch", Object{{"fetch", Value{fetch_}}}).then([](const share::Answer&) {}).recover([](const std::exception&) {}),
                     {});

    room_.finished();
}

// A delivery that broke: the trouble is told as any of the postroom's, and the next turn.
void Panels::Postroom::Handover::broken(const std::string& why) {
    room_.troubled(why);
    room_.finished();
}

}
