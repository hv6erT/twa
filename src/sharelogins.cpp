#include "sharelogins.hpp"

#include <chrono>
#include <utility>

#include "tal/crypto.hpp"
#include "tal/share.hpp"

#include "forms.hpp"
#include "options.hpp"
#include "said.hpp"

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

    hooks_.add(forget->on<tal::Run>([this, share, address](tal::Run&) {
        if (!workspace_.places().remove(share)) return;

        journal_->forgot(address);
        placed_anew();
    }));
    (void)shown(asking);
}

// A login asked for by `card` for `share`: twa's window (`LoginForm`), whose login the card
// connects with (`FolderCard::log_in`), the window closing once it went or saying why it was
// refused, and giving up the share when it closes otherwise; a system with no window of its own
// (`system`) lets gio ask in a console card instead (`gio_login`).
void ShareLogins::logging_in(FolderCard& card, const tal::fs::Share& share, bool system) {
    if (system) {
        gio_login(card, share);

        return;
    }

    auto form = std::make_shared<LoginForm>(tal::fs::written(share), share.server, share.user, tal::fs::keeps_logins());
    const std::weak_ptr<LoginForm> held = form;
    const std::weak_ptr<FolderCard> asking = std::static_pointer_cast<FolderCard>(card.shared_from_this());

    hooks_.add(form->on<LoginGiven>([asking](LoginGiven& what) {
        if (const std::shared_ptr<FolderCard> one = asking.lock()) one->log_in(std::move(what.user), std::move(what.password), what.remember);

        tal::crypto::wiped(what.password);
    }));
    hooks_.add(form->on<tal::Closed>([asking](tal::Closed&) {
        if (const std::shared_ptr<FolderCard> one = asking.lock(); one != nullptr && one->reaching().stage == Reaching::Stage::asking) one->unreached();
    }));
    hooks_.add(card.on<LoginAnswered>([held](LoginAnswered& what) {
        const std::shared_ptr<LoginForm> window = held.lock();

        if (window == nullptr) return;

        if (what.refused.empty()) window->close();
        else window->refused(what.refused);
    }));

    if (shown(form)) form->focused();
}

// Another login of `share` for `card` where the system has no window of its own (gio on Linux):
// `gio mount` in a console card beside it, where gio asks for the name and the password itself and
// twa sees neither; once gio ends, the card reaches the share again (which goes, or says why not)
// and a console that mounted it closes.
void ShareLogins::gio_login(FolderCard& card, const tal::fs::Share& share) {
    Pane* from = workspace_.pane_of(card);

    if (from == nullptr) return;

    tal::Command command;

    command.program = tal::Path{"gio"};
    command.arguments = {"mount", "smb://" + share.server + "/" + share.name};

    auto made = std::make_shared<ConsoleCard>(command, said::network::gio(tal::fs::written(share)), processes_, clipboard_);
    const std::weak_ptr<ConsoleCard> console = made;
    const std::weak_ptr<FolderCard> asking = std::static_pointer_cast<FolderCard>(card.shared_from_this());
    tal::fs::Share wanted = share;

    wanted.rest.clear();
    hooks_.add(made->on<Restated>([this, console, asking, wanted](Restated&) {
        const std::shared_ptr<ConsoleCard> one = console.lock();

        if (one != nullptr && one->exit()) works_.run(gio_ended(console, asking, wanted));
    }));
    (void)workspace_.add(made, *from);
    made->run();
}

// After gio ended in the console card `console`, once its card told it (not while it tells): the
// folder card `asking` reaches `share` again and is shown, and a console whose gio mounted it
// closes.
tal::Task<void> ShareLogins::gio_ended(std::weak_ptr<ConsoleCard> console, std::weak_ptr<FolderCard> asking, tal::fs::Share share) {
    co_await tal::after(std::chrono::milliseconds{0});

    const std::shared_ptr<ConsoleCard> one = console.lock();
    const std::shared_ptr<FolderCard> folder = asking.lock();

    if (one == nullptr || !one->exit()) co_return;

    const bool mounted = one->exit()->ended == tal::Exit::Ended::normal && one->exit()->code == 0;

    if (folder != nullptr) {
        folder->reach(share);

        if (Pane* there = workspace_.pane_of(*folder)) there->show(*folder);
    }

    if (mounted) (void)workspace_.close(*one);
}

// The places kept changed: every folder card of this computer and every card of the options shows
// them anew.
void ShareLogins::placed_anew() {
    for (Card* one : workspace_.cards()) {
        if (auto* folder = dynamic_cast<FolderCard*>(one); folder != nullptr && folder->computer()) folder->refresh();

        if (auto* options = dynamic_cast<OptionsCard*>(one)) options->kept(workspace_.places().all());
    }
}

}
