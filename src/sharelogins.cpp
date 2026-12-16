#include "sharelogins.hpp"

#include <chrono>
#include <utility>

#include "tal/crypto.hpp"
#include "tal/share.hpp"

#include "forms.hpp"
#include "options.hpp"
#include "said.hpp"
#include "tree.hpp"

namespace twa {

// The places of the network for the screen: a place kept forgotten (noted in `journal`), a login
// asked for a folder card in twa's window or through gio in a console (run through `processes`,
// its text copied through `clipboard`), and every card that shows the places kept shown anew.
ShareLogins::ShareLogins(Workspace& workspace, std::shared_ptr<Journal> journal, tal::Port<tal::Processes> processes, tal::Port<tal::Clipboard> clipboard)
    : ScreenPart(workspace), journal_(std::move(journal)), processes_(std::move(processes)), clipboard_(std::move(clipboard)) {}

// The place `share` forgotten, after a short question, when it is kept: only the entry goes, the
// journal notes it (Ctrl+Z keeps it again).
void ShareLogins::forgetting(const tal::fs::Share& share) {
    if (!workspace_.places().holds(share)) return;

    const std::string address = tal::fs::written(share);
    auto forget = std::make_shared<tal::Action>(said::network::forget());
    auto cancel = std::make_shared<tal::Action>(said::forms::cancel());
    auto asking = std::make_shared<tal::Message>(said::network::forget_title(address), said::network::forget_said(), std::vector<std::shared_ptr<tal::Action>>{forget, cancel});
    make_primary(*asking, *forget);

    hooks_.add(forget->on<tal::Run>([this, share, address](tal::Run&) {
        if (!workspace_.places().remove(share)) return;

        journal_->note_forgotten(address);
        show_places();
    }));
    (void)open_window(asking);
}

// A login asked for by a part that reaches a share (`LoginAsked`: a folder card's or a tree's
// `FolderReach`): twa's window (`LoginForm`), whose login the part connects with
// (`FolderReach::log_in`), the window closing once it went or saying why it was refused
// (`LoginAnswered`), and giving up the share when it closes otherwise; a system with no window of
// its own (`system`) lets gio ask in a console card instead (`log_in_by_gio`).
void ShareLogins::ask_login(const LoginAsked& asked) {
    if (asked.system) {
        log_in_by_gio(asked);

        return;
    }

    const std::shared_ptr<FolderReach> reach = asked.reach.lock();

    if (reach == nullptr) return;

    const tal::fs::Share& share = asked.share;
    auto form = std::make_shared<LoginForm>(tal::fs::written(share), share.server, share.user, tal::fs::keeps_logins());
    const std::weak_ptr<LoginForm> held = form;
    const std::weak_ptr<FolderReach> asking = reach;

    hooks_.add(form->on<LoginGiven>([asking](LoginGiven& what) {
        if (const std::shared_ptr<FolderReach> one = asking.lock()) one->log_in(std::move(what.user), std::move(what.password), what.remember);

        tal::crypto::wiped(what.password);
    }));
    hooks_.add(form->on<tal::Closed>([asking](tal::Closed&) {
        if (const std::shared_ptr<FolderReach> one = asking.lock(); one != nullptr && one->reaching().stage == Reaching::Stage::asking) one->give_up();
    }));
    hooks_.add(reach->on<LoginAnswered>([held](LoginAnswered& what) {
        const std::shared_ptr<LoginForm> window = held.lock();

        if (window == nullptr) return;

        if (what.refused.empty()) window->close();
        else window->refuse(what.refused);
    }));

    if (open_window(form)) form->focus_first();
}

// Another login of the share of `asked` where the system has no window of its own (gio on Linux):
// `gio mount` in a console card beside the card that asked (none for a part of no card), where gio
// asks for the name and the password itself and twa sees neither; once gio ends, the part reaches
// the share again (which goes, or says why not) and a console that mounted it closes.
void ShareLogins::log_in_by_gio(const LoginAsked& asked) {
    const std::shared_ptr<Card> card = asked.card.lock();
    Pane* from = card != nullptr ? workspace_.pane_of(*card) : nullptr;

    if (from == nullptr) return;

    tal::Command command;

    command.program = tal::Path{"gio"};
    command.arguments = {"mount", "smb://" + asked.share.server + "/" + asked.share.name};

    auto made = std::make_shared<ConsoleCard>(command, said::network::gio(tal::fs::written(asked.share)), processes_, clipboard_);
    const std::weak_ptr<ConsoleCard> console = made;
    tal::fs::Share wanted = asked.share;

    wanted.rest.clear();
    hooks_.add(made->on<Restated>([this, console, reach = asked.reach, card = asked.card, wanted](Restated&) {
        const std::shared_ptr<ConsoleCard> one = console.lock();

        if (one != nullptr && one->exit()) works_.run(reach_after_gio(console, reach, card, wanted));
    }));
    (void)workspace_.add(made, *from);
    made->run();
}

// After gio ended in the console card `console`, once its card told it (not while it tells): the
// part `reach` reaches `share` again, its card `card` (when it has one) shown, and a console whose
// gio mounted it closes.
tal::Task<void> ShareLogins::reach_after_gio(std::weak_ptr<ConsoleCard> console, std::weak_ptr<FolderReach> reach, std::weak_ptr<Card> card, tal::fs::Share share) {
    co_await tal::after(std::chrono::milliseconds{0});

    const std::shared_ptr<ConsoleCard> one = console.lock();

    if (one == nullptr || !one->exit()) co_return;

    const bool mounted = one->exit()->ended == tal::Exit::Ended::normal && one->exit()->code == 0;

    if (const std::shared_ptr<FolderReach> again = reach.lock()) again->reach(share);

    if (const std::shared_ptr<Card> asking = card.lock())
        if (Pane* there = workspace_.pane_of(*asking)) there->show(*asking);

    if (mounted) (void)workspace_.close(*one);
}

// The places kept changed: every folder card of this computer, the network of every tree and every
// card of the options shows them anew.
void ShareLogins::show_places() {
    for (Card* one : workspace_.cards()) {
        if (auto* folder = dynamic_cast<FolderCard*>(one); folder != nullptr && folder->computer()) folder->refresh();

        if (auto* tree = dynamic_cast<TreeCard*>(one)) tree->refresh_network();

        if (auto* options = dynamic_cast<OptionsCard*>(one)) options->keep_places(workspace_.places().all());
    }
}

}
