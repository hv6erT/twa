#include "shareroom.hpp"

#include <algorithm>
#include <chrono>
#include <exception>
#include <utility>

#include "talcite/fs.hpp"
#include "talcite/trouble.hpp"
#include "twa/acceptdialog.hpp"
#include "twa/befrienddialog.hpp"
#include "postroom.hpp"
#include "sweep.hpp"
#include "twa/daemon.hpp"
#include "twa/fetch.hpp"
#include "twa/invitation.hpp"
#include "twa/invitedialog.hpp"
#include "twa/lang.hpp"
#include "twa/panel.hpp"
#include "twa/paths.hpp"
#include "libraries.hpp"
#include "messages.hpp"
#include "prompts.hpp"
#include "troubles.hpp"

// Sharing on screen: the sharing windows and the conversation with the twad daemon. Like
// `Mailroom`, this is a class nested in `Panels`, because it drives the screen's windows and the
// drop-in of what was fetched into a library.
//
// twa itself never touches the network: the twad daemon knows the invitations, addresses and
// fetches, and the screen asks it over a local socket (`Link`) and shows the answers. The first
// sharing window wakes the daemon (`summoned`); after that the conversation stays open, and the
// daemon's events (a new list of invitations, fetch progress) refresh the open windows.
//
// Each window only returns an answer, and the action happens here: a request to the daemon, then
// the list again, with the cursor on the same item. A refusal from the daemon becomes a message
// with the reason in plain words (`reason_of`). A finished fetch goes into a library by the
// drop-in route: plan, library layout, NFO, just like F5 from Downloads.
//
// Friends take the same route: a list from the daemon, a window, an action and the list again. An
// invitation to become friends is an ordinary invitation without a scope that allows the
// friendship; adding with a code is a daemon request made with a code from the friend.
namespace twa::ui {

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Object;
using talcite::json::Value;

constexpr std::chrono::milliseconds patience{10'000};

constexpr std::chrono::hours week{24 * 7};

// The current time, to the second, as the daemon's timestamps count it.
std::chrono::sys_seconds now() { return std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()); }

// The string inside a JSON value, or an empty string when it is missing or not a string.
std::string text_of(const Value* one) { return one != nullptr && one->string() != nullptr ? *one->string() : std::string{}; }

// The strings of a JSON array; other elements are skipped, and a missing array gives nothing.
std::vector<std::string> texts_of(const Value* list) {
    std::vector<std::string> made;

    if (list == nullptr || list->array() == nullptr) return made;

    for (const Value& one : *list->array())
        if (one.string() != nullptr) made.push_back(*one.string());

    return made;
}

// The strings joined with ", ".
std::string joined(const std::vector<std::string>& these) {
    std::string made;

    for (const std::string& one : these) made += (made.empty() ? "" : ", ") + one;

    return made;
}

// The code and the addresses to give to the recipient, with warnings when the outside world
// cannot get in here.
std::string invitation_text(const std::string& code, const Value* where) {
    const Lang& said = Lang::instance();

    std::string made = filled(said.get("sharing", "code_is"), {code});

    if (where == nullptr) return made + "\n\n" + said.get("sharing", "no_where");

    const std::vector<std::string> near = texts_of(talcite::json::member(*where, "near"));
    const std::vector<std::string> far = texts_of(talcite::json::member(*where, "far"));
    const Value* shared = talcite::json::member(*where, "shared");
    const Value* door = talcite::json::member(*where, "door");

    made += "\n\n" + filled(said.get("sharing", "near"), {near.empty() ? said.get("sharing", "none") : joined(near)});
    made += "\n" + filled(said.get("sharing", "far"), {far.empty() ? said.get("sharing", "none") : joined(far)});

    if (shared != nullptr && shared->boolean() != nullptr && *shared->boolean()) made += "\n\n" + said.get("sharing", "shared");
    else if (door == nullptr || door->type() == talcite::json::Type::null) made += "\n\n" + said.get("sharing", "no_door");

    return made + "\n\n" + said.get("sharing", "hint");
}

}

// The invitations from the daemon's JSON list; entries that cannot be understood are skipped.
std::vector<share::Invitation> invitations_of(const Value* list) {
    std::vector<share::Invitation> made;

    if (list == nullptr || list->array() == nullptr) return made;

    for (const Value& one : *list->array())
        if (std::optional<share::Invitation> each = share::understood(one)) made.push_back(std::move(*each));

    return made;
}

// The fetches from the daemon's JSON list for the received window, each with whether it is
// running now.
std::vector<Received> received_of(const Value* list) {
    std::vector<Received> made;

    if (list == nullptr || list->array() == nullptr) return made;

    for (const Value& one : *list->array()) {
        std::optional<share::Fetch> each = share::fetch_of(one);

        // Fetches from friends' mailboxes belong to the mailboxes window, not to the list of
        // accepted invitations.
        if (!each || !each->box.empty()) continue;

        const Value* running = talcite::json::member(one, "running");

        made.push_back(Received{std::move(*each), running != nullptr && running->boolean() != nullptr && *running->boolean()});
    }

    return made;
}

Panels::Shareroom::Shareroom(Panels& panels) : panels_(panels) {}

// Where the daemon listens and how to wake it. In the program these are the user's runtime folder
// and twad next to twa; a test gives its own (and no way to wake it, since the test's daemon is
// already running).
void Panels::Shareroom::at(stdfs::path runtime, std::optional<talcite::Command> daemon) {
    runtime_ = std::move(runtime);
    daemon_ = std::move(daemon);
    placed_ = true;
    link_.reset();
}

// The connection to the daemon: the one held, or a new one. Without `at` the daemon is woken from
// the user's runtime folder; when `at` gave no command, only a running daemon is reached, and its
// absence is an error. A new connection starts listening for events.
talcite::Promise<share::Link> Panels::Shareroom::linked() {
    if (link_ && link_->held()) return talcite::ready(share::Link(*link_));

    const bool placed = placed_;
    const std::optional<stdfs::path> runtime = runtime_;
    const std::optional<talcite::Command> daemon = placed ? daemon_ : std::optional{share::daemon_in(paths::shipped())};

    talcite::Promise<stdfs::path> where =
        placed ? talcite::ready(stdfs::path(*runtime))
               : talcite::fs::runtime().then([](const stdfs::path& one) { return one / "twa"; });

    return std::move(where)
        .then([daemon](const stdfs::path& one) -> talcite::Promise<share::Link> {
            if (daemon) return share::Link::summoned(one, codecs::json(), *daemon, patience);

            return share::Link::reached(one, codecs::json()).then([](std::optional<share::Link> got) {
                if (!got) throw talcite::Trouble{"The sharing service is not running."};

                return *got;
            });
        })
        .here()
        .then([this](share::Link got) {
            link_ = got;
            listened();

            return got;
        });
}

// Sends one request to the daemon, connecting first when needed; the answer must come within
// `patience`.
talcite::Promise<share::Answer> Panels::Shareroom::asked(std::string ask, Object with) {
    return linked().then([ask = std::move(ask), with = std::move(with)](const share::Link& link) {
        return link.asked(ask, with).timeout(patience);
    });
}

// The daemon's events, one after another, on the screen thread. When the conversation breaks, the
// next window connects again.
void Panels::Shareroom::listened() {
    if (!link_) return;

    listening_.emplace(link_->told()
                           .here()
                           .then([this](const Value& event) {
                               heard(event);
                               listened();
                           })
                           .recover([this](const std::exception&) { link_.reset(); }));
}

// Passes one daemon event on to the open window it concerns, and to the friends' mailboxes screen.
void Panels::Shareroom::heard(const Value& event) {
    const std::string kind = text_of(talcite::json::member(event, "event"));

    if (kind == "invitations")
        if (const auto open = invitations_.lock()) open->refreshed(invitations_of(talcite::json::member(event, "invitations")), now());

    if (kind == "fetches")
        if (const auto open = received_.lock()) open->refreshed(received_of(talcite::json::member(event, "fetches")));

    if (kind == "friends")
        if (const auto open = friends_.lock()) open->refreshed(acquainted_of(talcite::json::member(event, "friends")), now());

    panels_.postroom_->heard(event);
}

// Shows the daemon's refusal as a message with the reason in plain words.
void Panels::Shareroom::troubled(const std::string& why) {
    failed(*panels_.modals_, filled(Lang::instance().get("sharing", "refused"), {reason_of(why)}));
}

// "Share...": what is pointed at in the active panel (selected, or under the cursor). "This
// computer" has no entries, only places, so nothing can be pointed at there.
void Panels::Shareroom::open_share() {
    const std::vector<const talcite::fs::Entry*> targets = panels_.active_->targets();

    if (targets.empty()) {
        failed(*panels_.modals_, Lang::instance().get("invite", "nothing"));

        return;
    }

    std::vector<stdfs::path> scope;

    for (const talcite::fs::Entry* one : targets) scope.push_back(one->where);

    const auto dialog = std::make_shared<InviteDialog>(std::move(scope), now());
    const std::weak_ptr<InviteDialog> weak = dialog;

    dialog->keep(dialog->on<talcite::ui::CloseEvent>([this, weak](talcite::ui::CloseEvent&) {
        const auto kept = weak.lock();

        if (!kept || !kept->proposal()) return false;

        panels_.tend(asked("invite", Object{{"proposal", share::described(*kept->proposal())}})
                         .here()
                         .then([this](const share::Answer& got) {
                             if (!got.ok) return troubled(got.error);

                             shown_code(text_of(talcite::json::member(*got.ok, "code")));
                         })
                         .recover([this](const std::exception& why) {
                             troubled(why.what());
                         }),
                     {});

        return false;
    }));

    panels_.modals_->open(dialog);
}

// The code with addresses: right after an invitation is made, and from "Show code" in the list.
void Panels::Shareroom::shown_code(const std::string& code) {
    panels_.tend(asked("where")
                     .here()
                     .then([this, code](const share::Answer& got) {
                         const Value* where = got.ok ? talcite::json::member(*got.ok, "where") : nullptr;

                         noted(*panels_.modals_, Lang::instance().get("sharing", "title"), invitation_text(code, where), "twa.note");
                     })
                     .recover([this](const std::exception& why) {
                         troubled(why.what());
                     }),
                 {});
}

// The list of invitations from the daemon, with the cursor on `cursor` when given.
void Panels::Shareroom::open_invitations(std::optional<std::string> cursor) {
    panels_.tend(asked("list")
                     .here()
                     .then([this, cursor](const share::Answer& got) {
                         if (!got.ok) return troubled(got.error);

                         const auto dialog = std::make_shared<InvitationsDialog>(
                             invitations_of(talcite::json::member(*got.ok, "invitations")), now(), cursor);
                         const std::weak_ptr<InvitationsDialog> weak = dialog;

                         dialog->keep(dialog->on<talcite::ui::CloseEvent>([this, weak](talcite::ui::CloseEvent&) {
                             const auto kept = weak.lock();

                             if (kept && kept->answer()) invitations_done(*kept->answer());

                             return false;
                         }));

                         invitations_ = dialog;
                         panels_.modals_->open(dialog);
                     })
                     .recover([this](const std::exception& why) {
                         troubled(why.what());
                     }),
                 {});
}

// Carries out the action chosen in the invitations window: shows the code, or asks the daemon to
// pause, resume, revoke, forget or extend (by a week from now) and opens the list again.
void Panels::Shareroom::invitations_done(InvitationsDialog::Answer answer) {
    using Act = InvitationsDialog::Answer::Act;

    const std::string id = answer.id;

    if (answer.act == Act::code) {
        panels_.tend(asked("code", Object{{"invitation", Value{id}}})
                         .here()
                         .then([this](const share::Answer& got) {
                             if (!got.ok) return troubled(got.error);

                             shown_code(text_of(talcite::json::member(*got.ok, "code")));
                         })
                         .recover([this](const std::exception& why) {
                             troubled(why.what());
                         }),
                     {});

        return;
    }

    Object with{{"invitation", Value{id}}};

    std::string ask = "pause";

    if (answer.act == Act::resume) ask = "resume";
    if (answer.act == Act::revoke) ask = "revoke";
    if (answer.act == Act::forget) ask = "forget";

    if (answer.act == Act::extend) {
        ask = "extend";
        with.push_back(talcite::json::Member{"until", Value{static_cast<std::int64_t>((now() + week).time_since_epoch().count())}});
    }

    panels_.tend(asked(ask, std::move(with))
                     .here()
                     .then([this, id](const share::Answer& got) {
                         if (!got.ok) troubled(got.error);

                         open_invitations(id);
                     })
                     .recover([this](const std::exception& why) {
                         troubled(why.what());
                     }),
                 {});
}

// The list of fetches from accepted invitations, with the cursor on `cursor` when given.
void Panels::Shareroom::open_received(std::optional<std::string> cursor) {
    panels_.tend(asked("fetches")
                     .here()
                     .then([this, cursor](const share::Answer& got) {
                         if (!got.ok) return troubled(got.error);

                         const auto dialog =
                             std::make_shared<ReceivedDialog>(received_of(talcite::json::member(*got.ok, "fetches")), cursor);
                         const std::weak_ptr<ReceivedDialog> weak = dialog;

                         dialog->keep(dialog->on<talcite::ui::CloseEvent>([this, weak](talcite::ui::CloseEvent&) {
                             const auto kept = weak.lock();

                             if (kept && kept->answer()) received_done(*kept->answer());

                             return false;
                         }));

                         received_ = dialog;
                         panels_.modals_->open(dialog);
                     })
                     .recover([this](const std::exception& why) {
                         troubled(why.what());
                     }),
                 {});
}

// Carries out the action chosen in the received window: accept a new invitation, put a fetch
// into the library, or ask the daemon to pause, resume, cancel or forget it and open the list
// again.
void Panels::Shareroom::received_done(ReceivedDialog::Answer answer) {
    using Act = ReceivedDialog::Answer::Act;

    if (answer.act == Act::accept) return accept();

    if (answer.act == Act::place) return place(answer.id);

    std::string ask = "pause-fetch";

    if (answer.act == Act::resume) ask = "resume-fetch";
    if (answer.act == Act::cancel) ask = "cancel-fetch";
    if (answer.act == Act::forget) ask = "forget-fetch";

    const std::string id = answer.id;

    panels_.tend(asked(ask, Object{{"fetch", Value{id}}})
                     .here()
                     .then([this, id](const share::Answer& got) {
                         if (!got.ok) troubled(got.error);

                         open_received(id);
                     })
                     .recover([this](const std::exception& why) {
                         troubled(why.what());
                     }),
                 {});
}

// "Accept invitation...": the film libraries among those this computer knows, each asked on the
// pool what it is now (`shelf::surveyed`), since a library is its description and the list holds
// only roots; then the window (`accepting`).
void Panels::Shareroom::accept() {
    const codecs::Json json = codecs::json();

    talcite::Promise<std::vector<stdfs::path>> gathered = talcite::ready(std::vector<stdfs::path>{});

    for (const stdfs::path& root : panels_.libraries_)
        gathered = std::move(gathered).then([root, json](std::vector<stdfs::path> roots) {
            return shelf::surveyed(root, json).then([root, roots = std::move(roots)](const shelf::Den& den) mutable {
                if (den.state == shelf::Den::State::active && den.library && den.library->realm == shelf::Realm::film)
                    roots.push_back(root);

                return std::move(roots);
            });
        });

    panels_.tend(std::move(gathered).here().then([this](std::vector<stdfs::path> roots) { accepting(std::move(roots)); }), {});
}

// The window of "Accept invitation...", with the film libraries a fetch may go into, and the code
// and addresses from the user.
void Panels::Shareroom::accepting(std::vector<stdfs::path> roots) {
    const auto dialog = std::make_shared<AcceptDialog>(std::move(roots));
    const std::weak_ptr<AcceptDialog> weak = dialog;

    dialog->keep(dialog->on<talcite::ui::CloseEvent>([this, weak](talcite::ui::CloseEvent&) {
        const auto kept = weak.lock();

        if (!kept || !kept->accepted()) return false;

        const Accepted wanted = *kept->accepted();
        const bool befriending = wanted.befriend;

        // The friend's starting name is the code's label; the user can change it in the friends
        // window. The request goes through whatever happens to the fetch, so the screen holds it on
        // its own; its answer is reported only once the fetch has been taken.
        const talcite::SharedPromise<share::Answer> friend_asked =
            (befriending ? asked("befriend", Object{{"code", Value{share::spelled(wanted.code)}},
                                                    {"reaches", Value{wanted.reaches}},
                                                    {"name", Value{filled(Lang::instance().get("friends", "default_name"),
                                                                          {wanted.code.label})}}})
                         : talcite::ready(share::Answer{}))
                .share();

        panels_.tend(friend_asked.view().then([](const share::Answer&) {}).recover([](const std::exception&) {}), {});

        panels_.tend(asked("fetch", Object{{"code", Value{share::spelled(wanted.code)}},
                                           {"reaches", Value{wanted.reaches}},
                                           {"library", Value{talcite::fs::stored(wanted.library)}}})
                         .here()
                         .then([this, befriending, friend_asked](const share::Answer& got) {
                             if (!got.ok) return troubled(got.error);

                             const Value* fetch = talcite::json::member(*got.ok, "fetch");

                             if (befriending)
                                 panels_.tend(friend_asked.view()
                                                  .here()
                                                  .then([this](const share::Answer& said) {
                                                      if (!said.ok) troubled(said.error);
                                                  })
                                                  .recover([this](const std::exception& why) { troubled(why.what()); }),
                                              {});

                             open_received(fetch != nullptr ? text_of(talcite::json::member(*fetch, "id")) : std::string{});
                         })
                         .recover([this](const std::exception& why) {
                             troubled(why.what());
                         }),
                     {});

        return false;
    }));

    panels_.modals_->open(dialog);
}

// "Into the library": what arrived (the top level of `.twa/fetched/<id>`) goes into the library's
// root through a plan, moved rather than copied, because nothing of it should stay in the waiting
// area.
void Panels::Shareroom::place(const std::string& id) {
    panels_.tend(asked("fetches")
                     .then([id](const share::Answer& got) {
                         const std::vector<Received> all = received_of(got.ok ? talcite::json::member(*got.ok, "fetches") : nullptr);

                         const auto found = std::find_if(all.begin(), all.end(), [&id](const Received& one) { return one.fetch.id == id; });

                         if (found == all.end()) throw talcite::Trouble{"unknown"};

                         const share::Fetch fetch = found->fetch;

                         return talcite::fs::list(share::fetching_in(fetch)).then([fetch](const std::vector<talcite::fs::Entry>& inside) {
                             std::vector<stdfs::path> these;

                             for (const talcite::fs::Entry& one : inside) these.push_back(one.where);

                             return shelf::surveyed(fetch.library, codecs::json()).then([these](shelf::Den den) {
                                 return std::pair{std::move(den), these};
                             });
                         });
                     })
                     .here()
                     .then([this](const std::pair<shelf::Den, std::vector<stdfs::path>>& got) {
                         const auto& [den, these] = got;

                         // The library the fetch was made for has to be one still: erased or
                         // forgotten since, it takes nothing.
                         if (den.state != shelf::Den::State::active || !den.library) return troubled("no-library");

                         if (these.empty()) return troubled("empty");

                         guarded(*den.library, these);
                     })
                     .recover([this](const std::exception& why) {
                         troubled(why.what());
                     }),
                 {});
}

// The scan before the drop-in, by the setting: automatic, after a question, or not at all. A root
// under which the antivirus program found something stays in the waiting area; the plan takes the
// rest.
void Panels::Shareroom::guarded(shelf::Library library, std::vector<stdfs::path> these) {
    const Sweeping how = sweeping_of(panels_.settings_);

    if (how == Sweeping::off) {
        (void)panels_.open_drop(library, these, library.root, true);

        return;
    }

    if (how == Sweeping::automatic) return swept_drop(std::move(library), std::move(these));

    const Lang& said = Lang::instance();
    const auto question = std::make_shared<Question>(said.get("sweep", "title"),
                                                     filled(said.counted(these.size(), "sweep", "asked"), {std::to_string(these.size())}), false,
                                                     std::vector<const char*>{"yes", "no"});
    const std::weak_ptr<Question> weak = question;

    question->keep(question->on<talcite::ui::CloseEvent>([this, weak, library, these](talcite::ui::CloseEvent&) {
        const auto kept = weak.lock();

        if (!kept || !kept->changed()) return false;

        if (kept->value() == "yes") swept_drop(library, these);
        else (void)panels_.open_drop(library, these, library.root, true);

        return false;
    }));

    panels_.modals_->open(question);
}

// Scans what arrived, then opens the drop-in plan for the clean roots and reports the infected
// ones. When the scanner answered for no file, the hint line says so.
void Panels::Shareroom::swept_drop(shelf::Library library, std::vector<stdfs::path> these) {
    panels_.announce(Lang::instance().get("sweep", "scanning"));

    panels_.tend(swept(these, "twa")
                     .here()
                     .then([this, library, these](const Swept& got) {
                         std::vector<stdfs::path> kept;

                         for (const stdfs::path& one : these)
                             if (!holds(one, got.infected)) kept.push_back(one);

                         panels_.announce(got.files > 0 && got.unanswered == got.files ? Lang::instance().get("sweep", "unanswered")
                                                                                         : std::string{});

                         if (!kept.empty()) (void)panels_.open_drop(library, kept, library.root, true);

                         if (!got.infected.empty()) failed(*panels_.modals_, flagged(got.infected));
                     })
                     .recover([this](const std::exception& why) {
                         troubled(why.what());
                     }),
                 {});
}

// The "Start at login when sharing" setting, sent to a daemon that is already running. Without a
// daemon there is no one to tell, and twad reads the setting itself when it starts.
void Panels::Shareroom::autostart(bool on) {
    if (!link_ || !link_->held()) return;

    panels_.tend(link_->asked("autostart", Object{{"on", Value{on}}}).timeout(patience).then([](const share::Answer&) {}).recover([](const std::exception&) {}), {});
}

// The sieve from the settings, sent to a running daemon like the start setting; a new daemon
// reads it itself.
void Panels::Shareroom::sieved(share::Sieve sieve) {
    if (!link_ || !link_->held()) return;

    const Value told = share::described(sieve);
    const Object* fields = told.object();

    panels_.tend(link_->asked("sieve", fields != nullptr ? *fields : Object{}).timeout(patience).then([](const share::Answer&) {}).recover([](const std::exception&) {}), {});
}

// Friends: the list from the daemon and the window; the chosen action comes back here
// (`friends_done`).
void Panels::Shareroom::open_friends(std::optional<std::string> cursor) {
    panels_.tend(asked("friends")
                     .here()
                     .then([this, cursor](const share::Answer& got) {
                         if (!got.ok) return troubled(got.error);

                         known_ = acquainted_of(talcite::json::member(*got.ok, "friends"));

                         const auto dialog = std::make_shared<FriendsDialog>(known_, now(), cursor);
                         const std::weak_ptr<FriendsDialog> weak = dialog;

                         dialog->keep(dialog->on<talcite::ui::CloseEvent>([this, weak](talcite::ui::CloseEvent&) {
                             const auto kept = weak.lock();

                             if (kept && kept->answer()) friends_done(*kept->answer());

                             return false;
                         }));

                         friends_ = dialog;
                         panels_.modals_->open(dialog);
                     })
                     .recover([this](const std::exception& why) {
                         troubled(why.what());
                     }),
                 {});
}

// A request to the daemon, then the friends list again with the cursor on the same item.
void Panels::Shareroom::tended(talcite::Promise<share::Answer> asking, std::optional<std::string> reopen) {
    panels_.tend(std::move(asking)
                     .here()
                     .then([this, reopen](const share::Answer& got) {
                         if (!got.ok) troubled(got.error);

                         open_friends(reopen);
                     })
                     .recover([this](const std::exception& why) {
                         troubled(why.what());
                     }),
                 {});
}

// Carries out the action chosen in the friends window. The one left over, "My computer", toggles
// whether this friend is another computer of the same person.
void Panels::Shareroom::friends_done(FriendsDialog::Answer answer) {
    using Act = FriendsDialog::Answer::Act;

    if (answer.act == Act::invite) return invite_friend();

    if (answer.act == Act::boxes) return panels_.postroom_->open_list();

    if (answer.act == Act::add) return befriend();

    if (answer.act == Act::rename) return renamed(answer.id);

    if (answer.act == Act::remove) return removed(answer.id);

    if (answer.act == Act::call) return tended(asked("call", Object{{"friend", Value{answer.id}}}), answer.id);

    const auto found = std::find_if(known_.begin(), known_.end(), [&answer](const Acquainted& one) { return one.known.id == answer.id; });
    const bool mine = found != known_.end() && found->known.mine;

    tended(asked("friend", Object{{"friend", Value{answer.id}}, {"mine", Value{!mine}}}), answer.id);
}

// "Invite a friend...": an invitation without a scope that allows becoming friends, for a week and
// for one computer, and the window with the code, as when sharing.
void Panels::Shareroom::invite_friend() {
    share::Proposal wanted;

    wanted.name = Lang::instance().get("friends", "invitation_name");
    wanted.friendship = true;
    wanted.limits.until = now() + week;

    panels_.tend(asked("invite", Object{{"proposal", share::described(wanted)}})
                     .here()
                     .then([this](const share::Answer& got) {
                         if (!got.ok) return troubled(got.error);

                         shown_code(text_of(talcite::json::member(*got.ok, "code")));
                     })
                     .recover([this](const std::exception& why) {
                         troubled(why.what());
                     }),
                 {});
}

// "Add with a code...": the code from the friend, addresses and a name; the daemon carries the
// request. Cancelling goes back to the list.
void Panels::Shareroom::befriend() {
    const auto dialog = std::make_shared<BefriendDialog>();
    const std::weak_ptr<BefriendDialog> weak = dialog;

    dialog->keep(dialog->on<talcite::ui::CloseEvent>([this, weak](talcite::ui::CloseEvent&) {
        const auto kept = weak.lock();

        if (!kept) return false;

        if (!kept->asked()) {
            open_friends();

            return false;
        }

        const Asked wanted = *kept->asked();

        tended(asked("befriend", Object{{"code", Value{share::spelled(wanted.code)}},
                                        {"reaches", Value{wanted.reaches}},
                                        {"name", Value{wanted.name}}}),
               std::nullopt);

        return false;
    }));

    panels_.modals_->open(dialog);
}

// Asks for a new name for a friend and sends it to the daemon.
void Panels::Shareroom::renamed(const std::string& id) {
    const auto found = std::find_if(known_.begin(), known_.end(), [&id](const Acquainted& one) { return one.known.id == id; });
    const Lang& said = Lang::instance();
    const auto dialog = std::make_shared<Prompt>(said.get("friends", "rename_title"), said.get("befriend", "name"),
                                                 found != known_.end() ? found->known.name : std::string{});
    const std::weak_ptr<Prompt> weak = dialog;

    dialog->keep(dialog->on<talcite::ui::CloseEvent>([this, weak, id](talcite::ui::CloseEvent&) {
        const auto kept = weak.lock();

        if (!kept) return false;

        // Without a new name (an empty one counts as none), back to the list, on the same person.
        if (!kept->changed()) {
            open_friends(id);

            return false;
        }

        tended(asked("friend", Object{{"friend", Value{id}}, {"name", Value{kept->value()}}}), id);

        return false;
    }));

    panels_.modals_->open(dialog);
}

// Removing asks once: the key goes away and the other side gets a farewell; "No" goes back to the
// list.
void Panels::Shareroom::removed(const std::string& id) {
    const auto found = std::find_if(known_.begin(), known_.end(), [&id](const Acquainted& one) { return one.known.id == id; });
    const Lang& said = Lang::instance();
    const auto question =
        std::make_shared<Question>(said.get("friends", "remove_title"),
                                   filled(said.get("friends", "remove_asked"), {found != known_.end() ? found->known.name : id}), true,
                                   std::vector<const char*>{"yes", "no"});
    const std::weak_ptr<Question> weak = question;

    question->keep(question->on<talcite::ui::CloseEvent>([this, weak, id](talcite::ui::CloseEvent&) {
        const auto kept = weak.lock();

        if (!kept) return false;

        if (kept->value() != "yes") {
            open_friends(id);

            return false;
        }

        tended(asked("unfriend", Object{{"friend", Value{id}}}), std::nullopt);

        return false;
    }));

    panels_.modals_->open(question);
}

}
