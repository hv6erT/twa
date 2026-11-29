#include "folderreach.hpp"

#include <algorithm>

#include "tal/crypto.hpp"

#include "card.hpp"
#include "said.hpp"

namespace twa {

namespace {

// Whether `one` and `other` are the same share of the same server, in any case of letters.
bool same_share(const tal::fs::Share& one, const tal::fs::Share& other) {
    const auto lowered = [](std::string text) {
        for (char& letter : text)
            if (letter >= 'A' && letter <= 'Z') letter = static_cast<char>(letter - 'A' + 'a');

        return text;
    };

    return lowered(one.server) == lowered(other.server) && lowered(one.name) == lowered(other.name);
}

}

// Keeps the place of the network `one` (a share, or a server alone), without the rest of its
// path, unless the same server and share are kept already, in any case of letters; whether it was
// kept.
bool Places::add(tal::fs::Share one) {
    one.rest.clear();

    if (std::any_of(kept_.begin(), kept_.end(), [&one](const tal::fs::Share& kept) { return same_share(kept, one); })) return false;

    kept_.push_back(std::move(one));

    return true;
}

// Forgets the place `one`; whether it was kept.
bool Places::remove(const tal::fs::Share& one) {
    const auto found = std::find_if(kept_.begin(), kept_.end(), [&one](const tal::fs::Share& kept) { return same_share(kept, one); });

    if (found == kept_.end()) return false;

    kept_.erase(found);

    return true;
}

// Whether the place `one` is kept.
bool Places::holds(const tal::fs::Share& one) const {
    return std::any_of(kept_.begin(), kept_.end(), [&one](const tal::fs::Share& kept) { return same_share(kept, one); });
}

// The places as they are kept with the state: their addresses, as the system writes them.
tal::json::Value Places::saved() const {
    tal::json::Value made = tal::json::Value::array();

    for (const tal::fs::Share& one : kept_) made.push(tal::fs::written(one));

    return made;
}

// Takes the places kept from `record` (`saved`), in place of those there were; what is not the
// address of a share or a server is passed over.
void Places::read(const tal::json::Value& record) {
    kept_.clear();

    if (record.kind() != tal::json::Kind::array) return;

    for (std::size_t at = 0; at < record.size(); ++at)
        if (record.at(at).kind() == tal::json::Kind::string)
            if (std::optional<tal::fs::Share> one = tal::fs::addressed(record.at(at).string())) (void)add(std::move(*one));
}

// The shares of the network a folder card goes into, through `files`: the login the system holds
// or one asked for, the stage of the share being reached (`Reaching`) and the places kept. It tells
// `Restated` when the stage changes, `LoginWanted` when a login is to be asked for,
// `LoginAnswered` when one typed went or was refused and `Reached` with the folder of a share
// gone into.
FolderReach::FolderReach(tal::Port<tal::fs::Files> files) : files_(std::move(files)) {}

// The card reads another folder: a share being reached is given up, and so is the stage, unless
// the folder is said to be unavailable (`Reaching::Stage::offline`) until a read of it goes.
void FolderReach::left() {
    ++generation_;

    if (reaching_.stage != Reaching::Stage::offline) reaching_ = Reaching{};
}

// Goes into the share `one`, reached with the login the system holds or, when the server refuses
// it, through the system's window asking for one (`Reaching::Stage::connecting` meanwhile); a
// share that does not go shows why (`failed`), the card staying where it was. The place is kept
// among those of this computer once it went.
void FolderReach::reach(tal::fs::Share one) {
    ++generation_;
    reaches_.cancel();
    reaching_ = Reaching{Reaching::Stage::none, tal::fs::written(one), one};
    reaches_.run(joined(std::move(one), false, generation_));
}

// Connects to the share that failed with another login: asked in twa's window, or the system's,
// as the options say (`login`).
void FolderReach::relogin() {
    if (reaching_.stage != Reaching::Stage::failed) return;

    ++generation_;
    asked_login(true);
}

// Asks for a login of the share being reached (`again`: another one than the system holds): twa's
// window is asked for (`LoginWanted`), or the system's, as the options say (`login`).
void FolderReach::asked_login(bool again) {
    if (login_ == Login::twa) {
        reaching_.stage = Reaching::Stage::asking;
        restated();

        LoginWanted asked{reaching_.share, false};

        bell_.ring(asked);

        return;
    }

    reaching_.stage = Reaching::Stage::connecting;
    restated();
    reaches_.run(joined(reaching_.share, again, generation_));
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
    restated();
    reaches_.run(logging_in(reaching_.share, std::move(user), std::move(password), remember, generation_));
}

// Gives up a share being connected to, asked a login for, or one that failed: the card shows what
// it showed.
void FolderReach::unreached() {
    if (reaching_.stage != Reaching::Stage::connecting && reaching_.stage != Reaching::Stage::asking && reaching_.stage != Reaching::Stage::failed) return;

    ++generation_;
    reaches_.cancel();
    reaching_ = Reaching{};
    restated();
}

// Reaches `one` with the login held, unless `again`; where that is refused, or with `again`, asks
// for a login in twa's window (`asked_login`) or connects through the system's; a system with no
// window for another login (gio on Linux) lets the screen ask in a console (`LoginWanted`, of the
// system). Then the card goes into it (`Reached`), the place kept, or it shows why not; nothing
// once the card read elsewhere or another reach began (`generation`).
tal::Task<void> FolderReach::joined(tal::fs::Share one, bool again, std::uint64_t generation) {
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
        asked_login(false);

        co_return;
    }

    if (!path && (again || kind == tal::Kind::denied)) {
        reaching_.stage = Reaching::Stage::connecting;
        restated();

        try {
            path = co_await files_->connect(one, again);
        } catch (const tal::Trouble& trouble) {
            kind = trouble.kind();
            why = trouble.what();
        }

        if (generation != generation_) co_return;

        if (!path && again && kind == tal::Kind::unsupported) {
            reaching_.stage = Reaching::Stage::asking;
            restated();

            LoginWanted asked{one, true};

            bell_.ring(asked);

            co_return;
        }
    }

    if (!path) {
        reaching_ = Reaching{Reaching::Stage::failed, tal::fs::written(one), one, kind, why};
        restated();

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
        restated();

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

// The places of the network of this computer under the heading "Network": the shares the system is
// connected to or remembers (`connections`), then those kept and the servers kept, not among them,
// then the row that adds a place.
std::vector<Place> FolderReach::networked(const std::vector<tal::fs::Connection>& connections) const {
    std::vector<Place> made{Place{Place::Kind::heading, said::folder::network()}};
    std::vector<tal::fs::Share> listed;

    for (const tal::fs::Connection& one : connections) {
        made.push_back(Place{Place::Kind::share, tal::fs::written(one.share), one.share, one.connected});
        listed.push_back(one.share);
    }

    if (kept_ != nullptr)
        for (const tal::fs::Share& one : kept_->all()) {
            if (std::any_of(listed.begin(), listed.end(), [&one](const tal::fs::Share& there) { return same_share(there, one); })) continue;

            const bool server = one.name.empty();

            made.push_back(Place{server ? Place::Kind::server : Place::Kind::share, server ? one.server : tal::fs::written(one), one, false});
        }

    made.push_back(Place{Place::Kind::adding, said::folder::place_add()});

    return made;
}

// Tells `Restated`.
void FolderReach::restated() const {
    Restated made;

    bell_.ring(made);
}

}
