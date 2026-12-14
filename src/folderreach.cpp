#include "folderreach.hpp"

#include <algorithm>

#include "tal/crypto.hpp"

#include "card.hpp"
#include "said.hpp"

namespace twa {

// The shares of the network a folder card or a tree goes into, through `files`: the login the
// system holds or one asked for, the stage of the share being reached (`Reaching`) and the places
// kept. It tells `ReachBegun` when it begins to reach one, `Restated` when the stage changes,
// `LoginWanted` when a login is to be asked for, `LoginAnswered` when one typed went or was refused
// and `Reached` with the folder of a share gone into.
FolderReach::FolderReach(tal::Port<tal::fs::Files> files) : files_(std::move(files)) {}

// The card reads another folder: a share being reached is given up, and so is the stage, unless
// the folder is said to be unavailable (`Reaching::Stage::offline`) until a read of it goes.
void FolderReach::leave() {
    ++generation_;

    if (reaching_.stage != Reaching::Stage::offline) reaching_ = Reaching{};
}

// Goes into the share `one`, reached with the login the system holds or, when the server refuses
// it, through the system's window asking for one (`Reaching::Stage::connecting` meanwhile); a
// share that does not go shows why (`failed`), the card staying where it was. The place is kept
// among those of this computer once it went. Those that show what is reached hear first that it
// begins (`ReachBegun`).
void FolderReach::reach(tal::fs::Share one) {
    ReachBegun begun;

    bell_.ring(begun);
    ++generation_;
    reaches_.cancel();
    reaching_ = Reaching{Reaching::Stage::none, tal::fs::written(one), one};
    reaches_.run(join(std::move(one), false, generation_));
}

// Connects to the share that failed with another login: asked in twa's window, or the system's,
// as the options say (`login`).
void FolderReach::relogin() {
    if (reaching_.stage != Reaching::Stage::failed) return;

    ++generation_;
    ask_login(true);
}

// Asks for a login of the share being reached (`again`: another one than the system holds): twa's
// window is asked for (`LoginWanted`), or the system's, as the options say (`login`).
void FolderReach::ask_login(bool again) {
    if (login_ == Login::twa) {
        reaching_.stage = Reaching::Stage::asking;
        tell_restated();

        LoginWanted asked{reaching_.share, false};

        bell_.ring(asked);

        return;
    }

    reaching_.stage = Reaching::Stage::connecting;
    tell_restated();
    reaches_.run(join(reaching_.share, again, generation_));
}

// The login typed in twa's window for the share asked about: `user` (with its domain, as
// "DOMAIN\user") and `password`, remembered by the system when `remember`; twa connects with it
// and forgets the password at once, then goes into the share, or tells why it was refused
// (`LoginAnswered`), asking still.
void FolderReach::log_in(std::string user, std::string password, bool remember) {
    if (reaching_.stage != Reaching::Stage::asking) {
        tal::crypto::wiped(password);

        return;
    }

    ++generation_;
    reaching_.stage = Reaching::Stage::connecting;
    tell_restated();
    reaches_.run(logging_in(reaching_.share, std::move(user), std::move(password), remember, generation_));
}

// Gives up a share being connected to, asked a login for, or one that failed: the card shows what
// it showed.
void FolderReach::give_up() {
    if (reaching_.stage != Reaching::Stage::connecting && reaching_.stage != Reaching::Stage::asking && reaching_.stage != Reaching::Stage::failed) return;

    ++generation_;
    reaches_.cancel();
    reaching_ = Reaching{};
    tell_restated();
}

// Reaches `one` with the login held, unless `again`; where that is refused, or with `again`, asks
// for a login in twa's window (`ask_login`) or connects through the system's; a system with no
// window for another login (gio on Linux) lets the screen ask in a console (`LoginWanted`, of the
// system). Then the card goes into it (`Reached`), the place kept, or it shows why not; nothing
// once the card read elsewhere or another reach began (`generation`).
tal::Task<void> FolderReach::join(tal::fs::Share one, bool again, std::uint64_t generation) {
    std::optional<tal::Path> path;
    tal::Kind kind = tal::Kind::other;
    std::string why;

    if (!again) {
        try {
            path = co_await files_->reach(one);
        } catch (const tal::Trouble& trouble) {
            kind = trouble.kind();
            why = trouble.what();
        }
    }

    if (generation != generation_) co_return;

    if (!path && !again && kind == tal::Kind::denied && login_ == Login::twa) {
        ask_login(false);

        co_return;
    }

    if (!path && (again || kind == tal::Kind::denied)) {
        reaching_.stage = Reaching::Stage::connecting;
        tell_restated();

        try {
            path = co_await files_->connect(one, again);
        } catch (const tal::Trouble& trouble) {
            kind = trouble.kind();
            why = trouble.what();
        }

        if (generation != generation_) co_return;

        if (!path && again && kind == tal::Kind::unsupported) {
            reaching_.stage = Reaching::Stage::asking;
            tell_restated();

            LoginWanted asked{one, true};

            bell_.ring(asked);

            co_return;
        }
    }

    if (!path) {
        reaching_ = Reaching{Reaching::Stage::failed, tal::fs::written(one), one, kind, why};
        tell_restated();

        co_return;
    }

    if (kept_ != nullptr) (void)kept_->add(one);

    reaching_ = Reaching{};

    Reached into{*path};

    bell_.ring(into);
}

// Connects to `one` as `user` with `password` (remembered by the system when `remember`), which is
// wiped once given; then the card goes into it (`Reached`), the place kept, or asks still, telling
// why the server refused (`LoginAnswered`). Nothing once the card read elsewhere or another reach
// began (`generation`).
tal::Task<void> FolderReach::logging_in(tal::fs::Share one, std::string user, std::string password, bool remember, std::uint64_t generation) {
    std::optional<tal::Path> path;
    std::string why;

    try {
        path = co_await files_->connect(one, std::move(user), std::move(password), remember);
    } catch (const tal::Trouble& trouble) {
        why = trouble.kind() == tal::Kind::denied ? said::network::denied() : std::string{trouble.what()};
    }

    tal::crypto::wiped(password);

    if (generation != generation_) co_return;

    if (!path) {
        reaching_.stage = Reaching::Stage::asking;
        tell_restated();

        LoginAnswered refused{why.empty() ? said::network::denied() : why};

        bell_.ring(refused);

        co_return;
    }

    if (kept_ != nullptr) (void)kept_->add(one);

    reaching_ = Reaching{};

    LoginAnswered went;

    bell_.ring(went);

    Reached into{*path};

    bell_.ring(into);
}

// Why the share of `failed` did not go, as a sentence: by the kind of its trouble, or as the
// system said it.
std::string trouble_of(const Reaching& failed) {
    switch (failed.kind) {
        case tal::Kind::denied: return said::network::denied();
        case tal::Kind::missing: return said::network::missing();
        case tal::Kind::broken: return said::network::broken();
        case tal::Kind::refused: return said::network::refused();
        case tal::Kind::unsupported: return said::network::unsupported();
        default: return failed.why;
    }
}

// Tells `Restated`.
void FolderReach::tell_restated() const {
    Restated made;

    bell_.ring(made);
}

}
