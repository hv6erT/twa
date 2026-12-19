#include "archivelocks.hpp"

#include <algorithm>
#include <utility>

#include "tal/crypto.hpp"
#include "tal/trouble.hpp"

#include "archiving.hpp"
#include "said.hpp"

// Archives locked by a password: twa asks for it in its own window (`PasswordForm`) when a folder
// card enters an archive whose names are locked, or when what is chosen in an archive holds members
// locked by it, before they are unpacked, copied out, opened or previewed. A password that fits
// gives a key to the archive (`tal::fs::Archives::unlock`), held by every folder card standing in
// the archive while it stays there, and by what asked for it while it lasts; the password itself is
// wiped once it is tried, and twa never writes it anywhere.

namespace twa {

// The locks of archives over `workspace`.
ArchiveLocks::ArchiveLocks(Workspace& workspace) : ScreenPart(workspace) {}

// Whether `chosen` (entries of one archive, through `files`) may be read: a reader that cannot take
// a password, an archive unlocked already, or nothing locked among what is chosen and below it,
// goes at once; else the password is asked for, and the way is clear only once it fits, with the
// key in what is returned (and given to the folder cards in the archive). Cancelling the window
// leaves it closed.
tal::Task<Clearance> ArchiveLocks::unlock_chosen(tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> chosen) {
    Clearance made;

    if (chosen.empty() || !within_archive(chosen.front().where)) co_return made;

    const auto overlay = std::dynamic_pointer_cast<tal::fs::Archives>(files.shared());

    if (overlay == nullptr) co_return made;

    std::optional<tal::archive::Archive> archive;

    try {
        archive = co_await overlay->archive_of(chosen.front().where);
    } catch (const tal::Trouble&) {
        archive.reset();
    }

    if (!archive || !decryptable(archive->where())) co_return made;

    made.key = overlay->key_of(archive->where());

    if (made.key.held()) co_return made;

    const std::vector<tal::archive::Member>& members = archive->members();
    const bool locked = std::any_of(members.begin(), members.end(), [&archive, &chosen](const tal::archive::Member& one) {
        if (one.refusal != tal::archive::Refusal::encrypted) return false;

        return std::any_of(chosen.begin(), chosen.end(), [&archive, &one](const tal::fs::Entry& picked) {
            const tal::Path inner = inner_of(*archive, picked.where);

            return inner.empty() || one.name.same(inner) || one.name.within(inner);
        });
    });

    if (!locked) co_return made;

    std::optional<tal::fs::Archives::Key> key = co_await ask_password(overlay, archive->where());

    if (!key) {
        made.cleared = false;

        co_return made;
    }

    hand_key(*key, archive->where());
    made.key = std::move(*key);

    co_return made;
}

// A folder card asked for the password of an archive (`PasswordAsked`): asked for in the window,
// and once it fits, the card takes the key and the step it was taking again.
void ArchiveLocks::unlock_for_card(const PasswordAsked& asked) { works_.run(unlock_card(asked.card, asked.archive, asked.to, asked.after)); }

// The password of `archive` asked for, the card `asking` given the key once it fits, to take `to`
// again as `after` says (`FolderCard::unlocked`), as are the other folder cards in the archive.
tal::Task<void> ArchiveLocks::unlock_card(std::weak_ptr<FolderCard> asking, tal::Path archive, tal::Path to, PasswordAsked::After after) {
    std::shared_ptr<tal::fs::Archives> overlay;

    if (const std::shared_ptr<FolderCard> card = asking.lock()) overlay = std::dynamic_pointer_cast<tal::fs::Archives>(card->files().shared());

    if (overlay == nullptr) co_return;

    std::optional<tal::fs::Archives::Key> key = co_await ask_password(overlay, archive);

    if (!key) co_return;

    hand_key(*key, archive);

    if (const std::shared_ptr<FolderCard> card = asking.lock()) card->unlocked(std::move(*key), archive, std::move(to), after);
}

// The password of `archive` asked for in twa's window: each one given is tried (`try_password`),
// one that does not fit said in the window, which stays open; the key once one fits, none when the
// window closes first.
tal::Task<std::optional<tal::fs::Archives::Key>> ArchiveLocks::ask_password(std::shared_ptr<tal::fs::Archives> overlay, tal::Path archive) {
    const tal::Pending<std::optional<tal::fs::Archives::Key>> pending;
    auto form = std::make_shared<PasswordForm>(shown_name(archive));
    const std::weak_ptr<PasswordForm> held = form;

    hooks_.add(form->on<PasswordGiven>([this, overlay, archive, held, pending](PasswordGiven& what) {
        works_.run(try_password(overlay, archive, what.password, held, pending));
        tal::crypto::wipe(what.password);
    }));
    hooks_.add(form->on<tal::Closed>([pending](tal::Closed&) {
        tal::Pending<std::optional<tal::fs::Archives::Key>> settling = pending;

        settling.settle(std::optional<tal::fs::Archives::Key>{});
    }));

    if (!open_window(form)) co_return std::nullopt;

    form->focus_first();

    tal::Task<std::optional<tal::fs::Archives::Key>> answered = pending.task();

    co_return co_await std::move(answered);
}

// `password` tried on `archive`: once it fits, the key settles `pending` and the window `form`
// closes; one that does not fit (or any other trouble) is said in the window. The password is
// wiped once tried.
tal::Task<void> ArchiveLocks::try_password(std::shared_ptr<tal::fs::Archives> overlay, tal::Path archive, std::string password, std::weak_ptr<PasswordForm> form,
                                           tal::Pending<std::optional<tal::fs::Archives::Key>> pending) {
    std::optional<tal::fs::Archives::Key> key;
    std::string refused;

    try {
        key = co_await overlay->unlock(archive, password);
    } catch (const tal::Trouble& why) {
        refused = why.kind() == tal::Kind::denied ? said::archive::wrong_password() : std::string{why.what()};
    }

    tal::crypto::wipe(password);

    const std::shared_ptr<PasswordForm> window = form.lock();

    if (window == nullptr) co_return;

    if (!key) {
        window->refuse(std::move(refused));

        co_return;
    }

    pending.settle(std::move(key));
    window->close();
}

// `key` to `archive` given to every folder card standing in the archive, which holds it while it
// stays there (`FolderCard::hold_key`).
void ArchiveLocks::hand_key(const tal::fs::Archives::Key& key, const tal::Path& archive) {
    for (Card* one : workspace_.cards())
        if (auto* card = dynamic_cast<FolderCard*>(one); card != nullptr && card->in_archive() && card->archive_place().same(archive)) card->hold_key(key, archive);
}

}
