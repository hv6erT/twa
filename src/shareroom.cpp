#include "shareroom.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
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
#include "twa/keydialog.hpp"
#include "twa/lang.hpp"
#include "twa/panel.hpp"
#include "twa/paths.hpp"
#include "libraries.hpp"
#include "messages.hpp"
#include "prompts.hpp"
#include "troubles.hpp"
#include "fields.hpp"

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
// friendship; adding with a key is a daemon request made with a key from the friend.
namespace twa::ui {

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Object;
using talcite::json::Value;

constexpr std::chrono::milliseconds patience{10'000};

constexpr std::chrono::hours week{24 * 7};

// The current time, to the second, as the daemon's timestamps count it.
std::chrono::sys_seconds now() { return std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()); }

// What the daemon knows of the ways in (`where`): the addresses in this network and from the world,
// whether the router's address is itself public, whether the router opened a port, and the port
// asked for in the options, when another program holds it or when the server holds it. Without an
// answer nothing is known.
Reach reach_from(const Value* where) {
    Reach made;

    if (where == nullptr || where->object() == nullptr) return made;

    const Value* shared = talcite::json::member(*where, "shared");
    const Value* door = talcite::json::member(*where, "door");
    const Value* taken = talcite::json::member(*where, "taken");
    const Value* fixed = talcite::json::member(*where, "fixed");

    made.known = true;
    made.near = texts_of(talcite::json::member(*where, "near"));
    made.far = texts_of(talcite::json::member(*where, "far"));
    made.shared = shared != nullptr && shared->boolean() != nullptr && *shared->boolean();
    made.door = door != nullptr && door->type() != talcite::json::Type::null;

    if (taken != nullptr && taken->integer() != nullptr && *taken->integer() > 0 && *taken->integer() <= 65535)
        made.taken = static_cast<std::uint16_t>(*taken->integer());

    if (fixed != nullptr && fixed->integer() != nullptr && *fixed->integer() > 0 && *fixed->integer() <= 65535)
        made.fixed = static_cast<std::uint16_t>(*fixed->integer());

    return made;
}

// A whole non-negative number from an event, or zero.
std::uint64_t counted(const Value* one) {
    return one != nullptr && one->integer() != nullptr && *one->integer() > 0 ? static_cast<std::uint64_t>(*one->integer()) : 0;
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

// The fetches from the daemon's JSON list (glances, `share::glance_of`) for the received window.
std::vector<share::Glance> received_of(const Value* list) {
    std::vector<share::Glance> made;

    if (list == nullptr || list->array() == nullptr) return made;

    for (const Value& one : *list->array()) {
        std::optional<share::Glance> each = share::glance_of(one);

        // Fetches from friends' mailboxes belong to the mailboxes window, not to the list of
        // accepted invitations.
        if (!each || !each->fetch.box.empty()) continue;

        made.push_back(std::move(*each));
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
    linking_.reset();
}

// The connection to the daemon: the one held, or a new one. Without `at` the daemon is woken from
// the user's runtime folder; when `at` gave no command, only a running daemon is reached, and its
// absence is an error. A new connection starts listening for events. Requests made while the
// connection is being made wait for that one (`linking_`): two would wake or reach the daemon
// twice, and the first link would be dropped with a request under way on it.
talcite::Promise<share::Link> Panels::Shareroom::linked() {
    if (link_ && link_->held()) return talcite::ready(share::Link(*link_));

    if (linking_ && !linking_->ready()) return linking_->view();

    const bool placed = placed_;
    const std::optional<stdfs::path> runtime = runtime_;
    const std::optional<talcite::Command> daemon = placed ? daemon_ : std::optional{share::daemon_in(paths::shipped())};

    talcite::Promise<stdfs::path> where =
        placed ? talcite::ready(stdfs::path(*runtime))
               : talcite::fs::runtime().then([](const stdfs::path& one) { return one / "twa"; });

    linking_ = std::move(where)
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
                   })
                   .share();

    return linking_->view();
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

// Passes one daemon event on: the part of the picture it brings changes, the sharing window shows
// it, and the friends' mailboxes hear it too. Progress alone changes the bytes and whole files of
// one fetch.
void Panels::Shareroom::heard(const Value& event) {
    const std::string kind = text_of(talcite::json::member(event, "event"));

    if (kind == "invitations") seen_.invitations = invitations_of(talcite::json::member(event, "invitations"));
    if (kind == "fetches") seen_.received = received_of(talcite::json::member(event, "fetches"));
    if (kind == "friends") seen_.friends = acquainted_of(talcite::json::member(event, "friends"));

    if (kind == "progress") {
        const std::string id = text_of(talcite::json::member(event, "fetch"));
        const auto found = std::find_if(seen_.received.begin(), seen_.received.end(), [&id](const share::Glance& one) { return one.fetch.id == id; });

        if (found == seen_.received.end()) return;

        found->fetched = counted(talcite::json::member(event, "fetched"));
        found->got = static_cast<std::size_t>(counted(talcite::json::member(event, "got")));
    }

    if (kind == "invitations" || kind == "fetches" || kind == "friends" || kind == "progress") {
        seen_.now = now();

        if (const auto open = sharing_.lock()) open->refreshed(seen_);
    }

    panels_.postroom_->heard(event);
}

// The whole picture from the daemon: invitations, fetches and friends, asked one after another. A
// daemon that does not do a part (one that only shares has no fetches) gives an empty one; only a
// daemon that cannot be reached fails the whole.
talcite::Promise<Seen> Panels::Shareroom::gathered() {
    const auto made = std::make_shared<Seen>();

    return asked("list")
        .then([this, made](const share::Answer& got) {
            if (got.ok) made->invitations = invitations_of(talcite::json::member(*got.ok, "invitations"));

            return asked("fetches");
        })
        .then([this, made](const share::Answer& got) {
            if (got.ok) made->received = received_of(talcite::json::member(*got.ok, "fetches"));

            return asked("friends");
        })
        .then([made](const share::Answer& got) {
            if (got.ok) made->friends = acquainted_of(talcite::json::member(*got.ok, "friends"));

            made->now = now();

            return *made;
        });
}

// The sharing window on the page `page`: the picture from the daemon first. When the window is
// open already, only the page changes; while it is being opened (the picture is on its way), it
// opens on the page asked last, and only once.
void Panels::Shareroom::open_sharing(SharingDialog::Page page) {
    // A window closed a moment ago may still be held by the delivery that closed it; only one in
    // the tree counts as open.
    if (const auto open = sharing_.lock(); open && open->root() != nullptr) return open->shown(page);

    const bool under_way = opening_.has_value();

    opening_ = page;

    if (under_way) return;

    panels_.tend(gathered()
                     .here()
                     .then([this](const Seen& got) {
                         const SharingDialog::Page page = opening_.value_or(SharingDialog::Page::invitations);

                         opening_.reset();
                         seen_ = got;

                         const std::vector<const talcite::fs::Entry*> targets = panels_.active_->targets();
                         const std::string pointed = targets.size() == 1 ? talcite::fs::to_string(targets.front()->where.filename())
                                                     : targets.empty()   ? std::string{}
                                                                         : filled(Lang::instance().counted(targets.size(), "hub", "items"),
                                                                                  {std::to_string(targets.size())});

                         const auto dialog = std::make_shared<SharingDialog>(seen_, page, pointed);

                         dialog->keep(dialog->on<InvitationEvent>([this](InvitationEvent& what) {
                             invitation_done(what.answer());

                             return true;
                         }));

                         dialog->keep(dialog->on<FetchEvent>([this](FetchEvent& what) {
                             fetch_done(what.answer());

                             return true;
                         }));

                         dialog->keep(dialog->on<FriendEvent>([this](FriendEvent& what) {
                             friend_done(what.answer());

                             return true;
                         }));

                         sharing_ = dialog;
                         panels_.modals_->open(dialog);
                     })
                     .recover([this](const std::exception& why) {
                         opening_.reset();
                         troubled(why.what());
                     }),
                 {});
}

// The picture again, into the open sharing window.
void Panels::Shareroom::refreshed() {
    panels_.tend(gathered()
                     .here()
                     .then([this](const Seen& got) {
                         seen_ = got;

                         if (const auto open = sharing_.lock()) open->refreshed(seen_);
                     })
                     .recover([this](const std::exception& why) {
                         troubled(why.what());
                     }),
                 {});
}

// A deed asked of the daemon from the sharing window: on success the window says `told`, on a
// refusal the reason comes as a message; either way the window is refreshed.
void Panels::Shareroom::settled(talcite::Promise<share::Answer> asking, std::string told) {
    panels_.tend(std::move(asking)
                     .here()
                     .then([this, told](const share::Answer& got) {
                         if (!got.ok) troubled(got.error);
                         else if (const auto open = sharing_.lock()) open->told(told);

                         refreshed();
                     })
                     .recover([this](const std::exception& why) {
                         troubled(why.what());
                     }),
                 {});
}

// A deed on an invitation: Share opens the Share window; Show key the key window; the others go
// to the daemon (extending by the period chosen, counted from now, or to no end).
void Panels::Shareroom::invitation_done(InvitationsPage::Answer answer) {
    using Act = InvitationsPage::Answer::Act;

    const Lang& said = Lang::instance();

    if (answer.act == Act::share) return open_share();

    if (answer.act == Act::key) {
        panels_.tend(asked("key", Object{{"invitation", Value{answer.id}}})
                         .here()
                         .then([this](const share::Answer& got) {
                             if (!got.ok) return troubled(got.error);

                             shown_key(*got.ok);
                         })
                         .recover([this](const std::exception& why) {
                             troubled(why.what());
                         }),
                     {});

        return;
    }

    Object with{{"invitation", Value{answer.id}}};

    std::string ask = "pause";
    std::string told = "paused";

    // The daemon's request and the word for what it did, by the deed.
    const auto deed = [&ask, &told](const char* asking, const char* telling) {
        ask = asking;
        told = telling;
    };

    if (answer.act == Act::resume) deed("resume", "resumed");
    if (answer.act == Act::revoke) deed("revoke", "revoked");
    if (answer.act == Act::forget) deed("forget", "forgotten");

    if (answer.act == Act::extend) {
        deed("extend", "extended");
        const std::optional<std::chrono::sys_seconds> until = answer.lasting ? std::optional{now() + *answer.lasting} : std::nullopt;

        with.push_back(talcite::json::Member{"until", until ? Value{static_cast<std::int64_t>(until->time_since_epoch().count())} : Value{}});
    }

    settled(asked(ask, std::move(with)), filled(said.get("invitations", "told", told), {answer.name}));
}

// A deed on a download: Accept invitation opens its window, Into the library drops what came in
// through the plan, the others go to the daemon.
void Panels::Shareroom::fetch_done(ReceivedPage::Answer answer) {
    using Act = ReceivedPage::Answer::Act;

    if (answer.act == Act::accept) return accept();

    if (answer.act == Act::place) return place(answer.id);

    std::string ask = "pause-fetch";
    std::string told = "paused";

    // The daemon's request and the word for what it did, by the deed.
    const auto deed = [&ask, &told](const char* asking, const char* telling) {
        ask = asking;
        told = telling;
    };

    if (answer.act == Act::resume) deed("resume-fetch", "resumed");
    if (answer.act == Act::cancel) deed("cancel-fetch", "cancelled");
    if (answer.act == Act::forget) deed("forget-fetch", "forgotten");

    settled(asked(ask, Object{{"fetch", Value{answer.id}}}), Lang::instance().get("received", "told", told));
}

// A deed on a friend: inviting and adding open their windows, Mailboxes the friends' mailboxes;
// calling, marking as one's own computer (as the switch now shows), renaming and removing go to the
// daemon.
void Panels::Shareroom::friend_done(FriendsPage::Answer answer) {
    using Act = FriendsPage::Answer::Act;

    const Lang& said = Lang::instance();

    if (answer.act == Act::invite) return invite_friend();

    if (answer.act == Act::add) return befriend();

    if (answer.act == Act::boxes) return panels_.postroom_->open_list();

    if (answer.act == Act::call)
        return settled(asked("call", Object{{"friend", Value{answer.id}}}), filled(said.get("friends", "told", "called"), {answer.name}));

    if (answer.act == Act::mine)
        return settled(asked("friend", Object{{"friend", Value{answer.id}}, {"mine", Value{answer.mine}}}),
                       filled(said.get("friends", "told", answer.mine ? "mine" : "not_mine"), {answer.name}));

    if (answer.act == Act::rename)
        return settled(asked("friend", Object{{"friend", Value{answer.id}}, {"name", Value{answer.name}}}),
                       filled(said.get("friends", "told", "renamed"), {answer.name}));

    settled(asked("unfriend", Object{{"friend", Value{answer.id}}}), filled(said.get("friends", "told", "removed"), {answer.name}));
}

// Shows the daemon's refusal as a message with the reason in plain words.
void Panels::Shareroom::troubled(const std::string& why) {
    failed(*panels_.modals_, filled(Lang::instance().get("sharing", "refused"), {reason_of(why)}));
}

// "Share...": what is pointed at in the active panel (selected, or under the cursor). "This
// computer" has no entries, only places, so nothing can be pointed at there. What the queue still
// has is not shared: it may be gone from here a moment later.
void Panels::Shareroom::open_share() {
    if (panels_.held_back()) return;

    const std::vector<const talcite::fs::Entry*> targets = panels_.targets();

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

                             shown_key(*got.ok);
                             refreshed();
                         })
                         .recover([this](const std::exception& why) {
                             troubled(why.what());
                         }),
                     {});

        return false;
    }));

    panels_.modals_->open(dialog);
}

// The key window for the daemon's answer to "invite" or "key", which carries the key and its
// invitation: right after an invitation is made, and from Show key in the list. The addresses come
// from the daemon first.
void Panels::Shareroom::shown_key(const Value& reply) {
    Invited invited;

    invited.key = text_of(talcite::json::member(reply, "key"));

    if (const Value* one = talcite::json::member(reply, "invitation"))
        if (const std::optional<share::Invitation> made = share::understood(*one)) {
            invited.scope = made->scope;
            invited.limits = made->limits;
        }

    panels_.tend(asked("where")
                     .here()
                     .then([this, invited](const share::Answer& got) {
                         const Value* where = got.ok ? talcite::json::member(*got.ok, "where") : nullptr;

                         panels_.modals_->open(std::make_shared<KeyDialog>(invited, reach_from(where), panels_.clipboard_));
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

// The window of "Accept invitation...", with the film libraries a fetch may go into, and the key
// and addresses from the user.
void Panels::Shareroom::accepting(std::vector<stdfs::path> roots) {
    const auto dialog = std::make_shared<AcceptDialog>(std::move(roots));
    const std::weak_ptr<AcceptDialog> weak = dialog;

    dialog->keep(dialog->on<talcite::ui::CloseEvent>([this, weak](talcite::ui::CloseEvent&) {
        const auto kept = weak.lock();

        if (!kept || !kept->accepted()) return false;

        const Accepted wanted = *kept->accepted();
        const bool befriending = wanted.befriend;

        // The friend's starting name is the key's label; the user can change it in the friends
        // window. The request goes through whatever happens to the fetch, so the screen holds it on
        // its own; its answer is reported only once the fetch has been taken.
        const talcite::SharedPromise<share::Answer> friend_asked =
            (befriending ? asked("befriend", Object{{"key", Value{share::spelled(wanted.key)}},
                                                    {"reaches", Value{wanted.reaches}},
                                                    {"name", Value{filled(Lang::instance().get("friends", "default_name"),
                                                                          {wanted.key.label})}}})
                         : talcite::ready(share::Answer{}))
                .share();

        panels_.tend(friend_asked.view().then([](const share::Answer&) {}).recover([](const std::exception&) {}), {});

        panels_.tend(asked("fetch", Object{{"key", Value{share::spelled(wanted.key)}},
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

                             // The new download in the sharing window, which opens on Received
                             // when it was not open.
                             const std::string id = fetch != nullptr ? text_of(talcite::json::member(*fetch, "id")) : std::string{};

                             if (const auto open = sharing_.lock(); open && open->root() != nullptr) {
                                 open->sought(SharingDialog::Page::received, id);
                                 refreshed();
                             } else {
                                 open_sharing(SharingDialog::Page::received);
                             }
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
                         const std::vector<share::Glance> all = received_of(got.ok ? talcite::json::member(*got.ok, "fetches") : nullptr);

                         const auto found = std::find_if(all.begin(), all.end(), [&id](const share::Glance& one) { return one.fetch.id == id; });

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

    const std::shared_ptr<Question> question = sweep_asked(these.size());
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

                         panels_.announce(unanswered(got));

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

// The speed limit of all sending from the settings, sent to a running daemon like the sieve; a new
// daemon reads it itself.
void Panels::Shareroom::limited(std::uint64_t bytes) {
    if (!link_ || !link_->held()) return;

    panels_.tend(link_->asked("limit", Object{{"bytes", Value{static_cast<std::int64_t>(bytes)}}})
                     .timeout(patience)
                     .then([](const share::Answer&) {})
                     .recover([](const std::exception&) {}),
                 {});
}

// "Invite a friend...": an invitation without a scope that allows becoming friends, for a week and
// for one computer, and the window with the key, as when sharing.
void Panels::Shareroom::invite_friend() {
    share::Proposal wanted;

    wanted.name = Lang::instance().get("friends", "invitation_name");
    wanted.friendship = true;
    wanted.limits.until = now() + week;

    panels_.tend(asked("invite", Object{{"proposal", share::described(wanted)}})
                     .here()
                     .then([this](const share::Answer& got) {
                         if (!got.ok) return troubled(got.error);

                         shown_key(*got.ok);
                         refreshed();
                     })
                     .recover([this](const std::exception& why) {
                         troubled(why.what());
                     }),
                 {});
}

// "Add with a key...": the key from the friend, addresses and a name; the daemon carries the
// request.
void Panels::Shareroom::befriend() {
    const auto dialog = std::make_shared<BefriendDialog>();
    const std::weak_ptr<BefriendDialog> weak = dialog;

    dialog->keep(dialog->on<talcite::ui::CloseEvent>([this, weak](talcite::ui::CloseEvent&) {
        const auto kept = weak.lock();

        if (!kept || !kept->asked()) return false;

        const Asked wanted = *kept->asked();

        settled(asked("befriend", Object{{"key", Value{share::spelled(wanted.key)}},
                                         {"reaches", Value{wanted.reaches}},
                                         {"name", Value{wanted.name}}}),
                filled(Lang::instance().get("friends", "told", "added"), {wanted.name}));

        return false;
    }));

    panels_.modals_->open(dialog);
}

}
