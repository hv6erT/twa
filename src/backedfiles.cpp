#include "backedfiles.hpp"

#include <utility>

// The files of the person that may be lent those of the helper with the rights of an administrator
// (`LentFiles`): a change is made with the person's own rights, and only when they are refused once
// more by the helper, if it is lent then (`lent`). `BackedFiles` lends it while it runs, the person
// having agreed to it, and never asks: for what goes along with a change they were asked about (the
// log of a coming in, the ledger of a library's trash, its history and its prints), which nobody
// wants a question of its own for. `AskingFiles` asks, once, whoever listens to it.

namespace twa {

// What `doing` does with the files it is given: with the person's own, and refused there for want
// of rights with those lent then, if any are.
template <typename T, typename Doing>
tal::Task<T> LentFiles::done(Doing doing) {
    std::optional<tal::Trouble> met;

    try {
        tal::Task<T> trying = doing(*own_);

        co_return co_await std::move(trying);
    } catch (const tal::Trouble& why) {
        if (why.kind() != tal::Kind::denied) throw;

        met = why;
    }

    tal::Task<std::optional<tal::Port<tal::fs::Files>>> lending = lent(*met);
    const std::optional<tal::Port<tal::fs::Files>> files = co_await std::move(lending);

    if (!files) throw *met;

    tal::Task<T> trying = doing(**files);

    co_return co_await std::move(trying);
}

// Writes `what` to `file` as `how` says, by the helper where the person is refused.
tal::Task<void> LentFiles::write(const tal::Path& file, tal::Bytes what, tal::fs::Writing how) {
    return done<void>([file, what = std::move(what), how](tal::fs::Files& files) { return files.write(file, what, how); });
}

// Opens `file` as `how` says, by the helper where the person is refused; to be read, always as the
// person.
tal::Task<tal::fs::File> LentFiles::open(const tal::Path& file, tal::fs::Mode how) {
    if (how == tal::fs::Mode::read) return own_->open(file, how);

    return done<tal::fs::File>([file, how](tal::fs::Files& files) { return files.open(file, how); });
}

// Makes `folder`, by the helper where the person is refused.
tal::Task<void> LentFiles::make(const tal::Path& folder) {
    return done<void>([folder](tal::fs::Files& files) { return files.make(folder); });
}

// Moves `from` to `to` as `how` says, by the helper where the person is refused.
tal::Task<void> LentFiles::move(const tal::Path& from, const tal::Path& to, tal::fs::Moving how) {
    return done<void>([from, to, how](tal::fs::Files& files) { return files.move(from, to, how); });
}

// Copies `from` to `to` as `how` says, by the helper where the person is refused.
tal::Task<void> LentFiles::copy(const tal::Path& from, const tal::Path& to, tal::fs::Copying how) {
    return done<void>([from, to, how](tal::fs::Files& files) { return files.copy(from, to, how); });
}

// Removes `what` as `how` says, by the helper where the person is refused.
tal::Task<void> LentFiles::remove(const tal::Path& what, tal::fs::Removing how) {
    return done<void>([what, how](tal::fs::Files& files) { return files.remove(what, how); });
}

// Throws `what` into the trash of the person, by the helper where they are refused.
tal::Task<tal::fs::Trashed> LentFiles::trash(const tal::Path& what) {
    return done<tal::fs::Trashed>([what](tal::fs::Files& files) { return files.trash(what); });
}

// Gives `one` back from the trash by the rule `how`, by the helper where the person is refused.
tal::Task<void> LentFiles::restore(const tal::fs::Trashed& one, tal::fs::Conflict how) {
    return done<void>([one, how](tal::fs::Files& files) { return files.restore(one, how); });
}

// Changes the properties of `what` as `how` says, by the helper where the person is refused.
tal::Task<void> LentFiles::change(const tal::Path& what, tal::fs::Changing how) {
    return done<void>([what, how](tal::fs::Files& files) { return files.change(what, how); });
}

// Makes the link `where` that leads to `onto`, by the helper where the person is refused.
tal::Task<void> LentFiles::link(const tal::Path& where, const tal::Path& onto) {
    return done<void>([where, onto](tal::fs::Files& files) { return files.link(where, onto); });
}

// The files `own` of the person, backed by the helper of `elevation`.
BackedFiles::BackedFiles(tal::Port<tal::fs::Files> own, tal::Port<tal::fs::Elevation> elevation) : LentFiles(std::move(own)), elevation_(std::move(elevation)) {}

// The files of the helper while it runs; none otherwise, whatever was `met`.
tal::Task<std::optional<tal::Port<tal::fs::Files>>> BackedFiles::lent(tal::Trouble met) {
    (void)met;

    if (!elevation_->running()) co_return std::nullopt;

    tal::Task<tal::Port<tal::fs::Files>> lending = elevation_->files();

    co_return co_await std::move(lending);
}

// The files `own` of the person, the rights of an administrator asked for at their first refusal in
// a window titled `title`.
AskingFiles::AskingFiles(tal::Port<tal::fs::Files> own, std::string title) : LentFiles(std::move(own)), title_(std::move(title)) {}

// The files of the helper once the person agreed to them (`RightsAsked`), asked the first time
// only; refused, or with nobody listening, the trouble `met` stands, said as the person can act on
// it.
tal::Task<std::optional<tal::Port<tal::fs::Files>>> AskingFiles::lent(tal::Trouble met) {
    if (!answer_) {
        RightsAsked asking{title_, own(), met, tal::Path{met.where()}};

        bell_.ring(asking);

        if (!asking.taken()) co_return std::nullopt;

        tal::Task<Lending> answered = asking.lending.task();

        answer_ = co_await std::move(answered);
    }

    if (!answer_->files) throw tal::Trouble{tal::Kind::denied, answer_->refusal, met.where()};

    co_return answer_->files;
}

}
