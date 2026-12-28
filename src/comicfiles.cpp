#include "comicfiles.hpp"

#include <algorithm>
#include <chrono>
#include <compare>
#include <exception>
#include <string_view>

#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "exchanging.hpp"
#include "leftover.hpp"
#include "library.hpp"
#include "said.hpp"
#include "trashledger.hpp"

// The files of comics: an archive opened by what it is, whatever its ending says, and one written
// as a CBZ, out of an archive of any kind or a folder of scans, with what its ComicInfo.xml is to
// say; what it was made from kept in the trash of the library, and taken back from there.

namespace twa {

namespace {

// The format of an archive that begins with `head`, and the ending of a comic in it; none for what
// is no archive a comic comes in. A tar has no mark at its beginning.
std::optional<std::pair<tal::archive::Format, std::string>> format_in(const tal::Bytes& head) {
    const std::string text = tal::text::of(head);

    if (text.starts_with("PK\x03\x04") || text.starts_with("PK\x05\x06")) return std::pair{tal::archive::Format::zip, std::string{"cbz"}};

    if (text.starts_with("Rar!\x1a\x07")) return std::pair{tal::archive::Format::rar, std::string{"cbr"}};

    if (text.starts_with("7z\xbc\xaf\x27\x1c")) return std::pair{tal::archive::Format::sevenzip, std::string{"cb7"}};

    if (text.size() > 262 && text.compare(257, 5, "ustar") == 0) return std::pair{tal::archive::Format::tar, std::string{"cbt"}};

    return std::nullopt;
}

// How long the comment of a zip may be, with the end of its table before it.
constexpr std::uint64_t end_size = 22;
constexpr std::uint64_t most_comment = 65535;

// The comment at the end of the zip open as `file`, in which some programs keep what they know of a
// comic; empty for none.
tal::Task<tal::Bytes> zip_comment(tal::fs::File file) {
    const std::uint64_t size = co_await file.size();
    const std::uint64_t from = size > end_size + most_comment ? size - end_size - most_comment : 0;
    tal::Bytes tail;

    while (from + tail.size() < size) {
        const tal::Bytes some = co_await file.read(from + tail.size(), static_cast<std::size_t>(size - from - tail.size()));

        if (some.empty()) break;

        tail.insert(tail.end(), some.begin(), some.end());
    }

    const auto byte = [&tail](std::size_t at) { return std::to_integer<unsigned>(tail[at]); };

    for (std::size_t at = tail.size() < end_size ? 0 : tail.size() - end_size + 1; at-- > 0;)
        if (byte(at) == 'P' && byte(at + 1) == 'K' && byte(at + 2) == 5 && byte(at + 3) == 6 && at + end_size + byte(at + 20) + (byte(at + 21) << 8U) == tail.size())
            co_return tal::Bytes(tail.begin() + static_cast<std::ptrdiff_t>(at + end_size), tail.end());

    co_return tal::Bytes{};
}

// Puts `comment` at the end of the zip open as `file`, one that has none.
tal::Task<void> put_comment(tal::fs::File file, tal::Bytes comment) {
    if (comment.empty() || comment.size() > most_comment) co_return;

    const std::uint64_t size = co_await file.size();
    const std::uint64_t length_at = size - 2;
    tal::Bytes length;

    length.push_back(static_cast<std::byte>(comment.size() & 0xFFU));
    length.push_back(static_cast<std::byte>(comment.size() >> 8U));
    co_await file.write(length_at, std::move(length));
    co_await file.write(size, std::move(comment));
}

// The files of a comic as they go into its CBZ: its ComicInfo.xml first (`told`, none when it stays
// as it is), then what the archive holds, as it is and in its order, or the scans of a folder.
class Leaves final : public tal::archive::Packing {
public:
    // The members of the archive `opened`, unpacked by `from`, but the one `replaced`.
    Leaves(std::optional<std::string> told, Unbound opened, std::unique_ptr<tal::archive::Unpacking> from, std::optional<std::size_t> replaced, std::shared_ptr<tal::Progress> progress)
        : told_(std::move(told)), opened_(std::move(opened)), from_(std::move(from)), replaced_(replaced), progress_(std::move(progress)) {}

    // The scans `scans` of the folder `folder` on `files`.
    Leaves(std::optional<std::string> told, tal::Port<tal::fs::Files> files, tal::Path folder, std::vector<tal::fs::Entry> scans, std::shared_ptr<tal::Progress> progress)
        : told_(std::move(told)), progress_(std::move(progress)), files_(std::move(files)), folder_(std::move(folder)), scans_(std::move(scans)) {}

    // The next file, or none after the last.
    [[nodiscard]] tal::Task<std::optional<tal::archive::Member>> next() override {
        given_ = false;
        telling_ = told_.has_value();

        if (telling_) {
            tal::archive::Member made;

            held_ = tal::bytes(*told_);
            told_.reset();
            made.name = tal::Path{std::string{"ComicInfo.xml"}};
            made.stored = "ComicInfo.xml";
            made.size = held_.size();
            made.modified = std::chrono::system_clock::now();

            co_return made;
        }

        if (from_ == nullptr) co_return co_await next_scan();

        while (const std::optional<std::size_t> at = co_await from_->next())
            if (at != replaced_) co_return opened_.listed->members[*at];

        co_return std::nullopt;
    }

    // The next bytes of the file under way.
    [[nodiscard]] tal::Task<std::optional<tal::Bytes>> more() override {
        if (telling_) {
            if (std::exchange(given_, true)) co_return std::nullopt;

            co_return std::move(held_);
        }

        std::optional<tal::Bytes> made;

        if (from_ != nullptr) {
            made = co_await from_->more();
        } else if (left_ > 0) {
            constexpr std::uint64_t piece = std::uint64_t{256} << 10;

            made = co_await scan_.read(at_, static_cast<std::size_t>(std::min(left_, piece)));

            if (made->empty()) throw tal::Trouble{tal::Kind::broken, said::comics::cut_page(std::string{scans_[scanned_ - 1].where.name()}), scans_[scanned_ - 1].where.text()};

            at_ += made->size();
            left_ -= made->size();
        }

        if (made && progress_ != nullptr) progress_->add(made->size());

        co_return made;
    }

private:
    // The next scan of the folder, opened.
    [[nodiscard]] tal::Task<std::optional<tal::archive::Member>> next_scan() {
        scan_.close();

        if (scanned_ >= scans_.size()) co_return std::nullopt;

        const tal::fs::Entry& one = scans_[scanned_++];
        const std::string inner = under(folder_, one.where);
        tal::archive::Member made;

        scan_ = co_await files_->open(one.where, tal::fs::Mode::read);
        at_ = 0;
        left_ = one.size;
        made.name = tal::Path{inner};
        made.stored = inner;
        made.size = one.size;
        made.modified = one.modified;

        co_return made;
    }

    std::optional<std::string> told_;
    Unbound opened_;
    std::unique_ptr<tal::archive::Unpacking> from_;
    std::optional<std::size_t> replaced_;
    std::shared_ptr<tal::Progress> progress_;
    tal::Port<tal::fs::Files> files_;
    tal::Path folder_;
    std::vector<tal::fs::Entry> scans_;
    tal::fs::File scan_;
    std::size_t scanned_ = 0;
    std::uint64_t at_ = 0;
    std::uint64_t left_ = 0;
    tal::Bytes held_;
    bool telling_ = false;
    bool given_ = false;
};

// Whether `where` is a folder.
tal::Task<bool> foldered(tal::Port<tal::fs::Files> files, tal::Path where) {
    const std::optional<tal::fs::Entry> found = co_await files->look(where);

    co_return found && found->type == tal::fs::Type::folder;
}

// Takes away the folders in `folder`, the deepest first, then itself, each while it is empty.
tal::Task<void> clear_emptied(tal::Port<tal::fs::Files> files, tal::Path folder) {
    std::vector<tal::Path> all;

    for (const tal::fs::Entry& one : co_await files->walk(folder))
        if (one.type == tal::fs::Type::folder) all.push_back(one.where);

    std::sort(all.begin(), all.end(), [](const tal::Path& one, const tal::Path& other) { return one.text().size() > other.text().size(); });
    all.push_back(folder);

    for (const tal::Path& one : all) {
        try {
            co_await files->remove(one, tal::fs::Removing{false, false});
        } catch (const tal::Trouble&) {
        }
    }
}

// Moves the scans of the folder `from` to the folder `to`: the folder whole when it holds nothing
// else and nothing is there, else page by page, what else lies in it staying. One moved already
// stays moved.
tal::Task<void> move_scans(tal::Port<tal::fs::Files> files, tal::Path from, tal::Path to) {
    const tal::fs::Moving anew{tal::fs::Conflict::fail};

    if (!(co_await stands(files, from))) co_return;

    const std::vector<tal::fs::Entry> scans = co_await scans_in(files, from);
    const std::vector<tal::fs::Entry> all = co_await files->walk(from);
    const auto others = std::count_if(all.begin(), all.end(), [](const tal::fs::Entry& one) { return one.type != tal::fs::Type::folder; }) - static_cast<std::ptrdiff_t>(scans.size());
    const bool there = co_await stands(files, to);

    if (others == 0 && !there) {
        co_await files->make(to.parent());
        co_await files->move(from, to, anew);

        co_return;
    }

    for (const tal::fs::Entry& one : scans) {
        const tal::Path place = to / under(from, one.where);

        co_await files->make(place.parent());
        co_await files->move(one.where, place, anew);
    }

    co_await clear_emptied(files, from);
}

}

// The archive at `where` opened as a comic; none for what is no archive or one nobody here reads.
// Throws the `Trouble` of a damaged one.
tal::Task<std::optional<Unbound>> comic_opened(tal::Port<tal::fs::Files> files, tal::Path where) {
    const tal::Port<tal::archive::Archiving> archiving;
    const tal::fs::File file = co_await files->open(where, tal::fs::Mode::read);
    const tal::Bytes head = co_await file.read(0, 512);
    const auto format = format_in(head);

    if (!format || !archiving->reads(format->first)) co_return std::nullopt;

    std::shared_ptr<const tal::archive::Listed> listed = co_await archiving->listed(file, where, format->first, std::nullopt);

    co_return Unbound{format->second, file, std::move(listed)};
}

// The first bytes, `most` at least where there are as many, of the members `wanted` of `one`, by
// their numbers in its table.
tal::Task<std::map<std::size_t, tal::Bytes>> members_read(Unbound one, std::vector<std::size_t> wanted, std::size_t most) {
    const tal::Port<tal::archive::Archiving> archiving;
    const std::unique_ptr<tal::archive::Unpacking> unpacking = co_await archiving->unpacked(one.listed, one.file, std::move(wanted));
    std::map<std::size_t, tal::Bytes> made;

    while (const std::optional<std::size_t> which = co_await unpacking->next()) {
        tal::Bytes& held = made[*which];

        while (held.size() < most) {
            const std::optional<tal::Bytes> some = co_await unpacking->more();

            if (!some) break;

            held.insert(held.end(), some->begin(), some->end());
        }
    }

    co_return made;
}

// Whether `one` is a page of its comic.
bool paged(const tal::archive::Member& one) { return one.type == tal::fs::Type::file && page(one.stored); }

// The pages of the comic `one` by their numbers in its table, in the order they are read.
std::vector<std::size_t> pages_in_order(const tal::archive::Listed& one) {
    const tal::text::Collation collation;
    std::vector<std::size_t> made;

    for (std::size_t at = 0; at < one.members.size(); ++at)
        if (paged(one.members[at])) made.push_back(at);

    std::sort(made.begin(), made.end(), [&](std::size_t first, std::size_t second) { return collation.compare(one.members[first].stored, one.members[second].stored) == std::strong_ordering::less; });

    return made;
}

// Whether `one` is the ComicInfo.xml of its comic.
bool describes(const tal::archive::Member& one) { return tal::text::lowered(one.stored) == "comicinfo.xml" && one.size <= most_told; }

// Whether all that the archive `one` holds can be written into another: nothing locked, nothing
// packed in a way not read here, no links.
bool rewritable(const tal::archive::Listed& one) {
    return std::all_of(one.members.begin(), one.members.end(), [](const tal::archive::Member& member) {
        return member.refusal == tal::archive::Refusal::none && (member.type == tal::fs::Type::file || member.type == tal::fs::Type::folder);
    });
}

// The pages lying in the folder `folder` and in those in it, in the order they are read.
tal::Task<std::vector<tal::fs::Entry>> scans_in(tal::Port<tal::fs::Files> files, tal::Path folder) {
    const tal::text::Collation collation;
    std::vector<tal::fs::Entry> made = co_await files->walk(folder);

    std::erase_if(made, [](const tal::fs::Entry& one) { return one.type != tal::fs::Type::file || !page(one.where.name()); });
    std::sort(made.begin(), made.end(), [&](const tal::fs::Entry& one, const tal::fs::Entry& other) { return collation.compare(under(folder, one.where), under(folder, other.where)) == std::strong_ordering::less; });

    co_return made;
}

// Writes the comic `from`, an archive of any kind or a folder of scans, as the CBZ `to`, its
// ComicInfo.xml saying `says` over what it says; every other file of an archive goes as it is, in
// its order, and the comment of a zip too. The bytes are counted in `progress`. Written beside `to`
// first and moved into place once it is whole. Throws `Trouble`: unsupported for what is no archive
// or holds what cannot be written, and what reading and writing meet (a page that is damaged);
// nothing is left at `to` or beside it then, nor when the work is cancelled.
tal::Task<void> write_cbz(tal::Port<tal::fs::Files> files, tal::Path from, tal::Path to, std::vector<ComicChange> says, std::shared_ptr<tal::Progress> progress) {
    const std::shared_ptr<tal::archive::Archiving> archiving = tal::Port<tal::archive::Archiving>{}.shared();
    const std::string name{from.name()};
    const bool scanned = co_await foldered(files, from);
    std::unique_ptr<Leaves> leaves;
    tal::Bytes comment;

    if (scanned) {
        std::vector<tal::fs::Entry> scans = co_await scans_in(files, from);

        if (scans.empty()) throw tal::Trouble{tal::Kind::unsupported, said::comics::unwritable(name), from.text()};

        std::optional<std::string> told;

        if (!says.empty()) told = comic_info_written({}, says);

        leaves = std::make_unique<Leaves>(std::move(told), files, from, std::move(scans), progress);
    } else {
        const std::optional<Unbound> opened = co_await comic_opened(files, from);

        if (!opened || !rewritable(*opened->listed)) throw tal::Trouble{tal::Kind::unsupported, said::comics::unwritable(name), from.text()};

        std::vector<std::size_t> whole;
        std::optional<std::size_t> replaced;
        std::optional<std::string> told;

        for (std::size_t at = 0; at < opened->listed->members.size(); ++at) {
            whole.push_back(at);

            if (!says.empty() && describes(opened->listed->members[at])) replaced = at;
        }

        if (!says.empty()) {
            std::string text;

            if (replaced) {
                std::vector<std::size_t> wanted;

                wanted.push_back(*replaced);

                const std::map<std::size_t, tal::Bytes> read = co_await members_read(*opened, std::move(wanted), most_told);

                if (!read.empty()) text = tal::text::of(read.begin()->second);
            }

            told = comic_info_written(text, says);
        }

        if (opened->listed->format == tal::archive::Format::zip) comment = co_await zip_comment(opened->file);

        std::unique_ptr<tal::archive::Unpacking> unpacking = co_await archiving->unpacked(opened->listed, opened->file, std::move(whole));

        leaves = std::make_unique<Leaves>(std::move(told), *opened, std::move(unpacking), replaced, progress);
    }

    const tal::Path beside = to.parent() / (std::string{to.name()} + ".part");
    Leftover leftover{files, beside};
    std::exception_ptr failed;

    try {
        tal::fs::File into = co_await files->open(beside, tal::fs::Mode::truncate);

        co_await archiving->packed(into, tal::archive::Format::zip, *leaves, std::nullopt);
        co_await put_comment(into, std::move(comment));
        co_await into.flush();
        into.close();

        const tal::fs::Moving anew{tal::fs::Conflict::fail};

        co_await files->move(beside, to, anew);
    } catch (const tal::Trouble&) {
        failed = std::current_exception();
    }

    if (!failed) {
        leftover.settle();

        co_return;
    }

    leaves.reset();

    try {
        co_await files->remove(beside);
    } catch (const tal::Trouble&) {
    }

    leftover.settle();
    std::rethrow_exception(failed);
}

// Makes the comic `from` the CBZ `to` (`write_cbz`) as `binding` says; then what it was made from
// goes into the trash of the library (`ComicBinding::kept`, noted in its ledger through `records`),
// of a folder its pages alone, and stays where it is when `binding` keeps none. A comic written
// anew in its own place gives it to the one written (`exchange`). What was cut short goes on
// from where it was.
tal::Task<void> bind_comic(tal::Port<tal::fs::Files> files, tal::Port<tal::fs::Files> records, tal::Path from, tal::Path to, ComicBinding binding, std::shared_ptr<tal::Progress> progress) {
    if (from.same(to)) {
        const Renewal renewal = co_await renewal_of(files, from, binding.kept, binding.fresh);

        if (renewal.exchanged) co_return;

        if (renewal.from) {
            co_await files->make(binding.fresh.parent());
            co_await write_cbz(files, *renewal.from, binding.fresh, binding.says, progress);
        }

        co_await exchange(files, records, from, binding.kept, binding.fresh);

        co_return;
    }

    const bool standing = co_await stands(files, from);
    const bool made = co_await stands(files, to);

    if (!made) {
        const bool original = !standing && !binding.kept.empty() && co_await stands(files, binding.kept);

        co_await files->make(to.parent());
        co_await write_cbz(files, original ? binding.kept : from, to, binding.says, progress);
    }

    if (binding.kept.empty() || !standing) co_return;

    co_await note_aside(records, from, binding.kept);

    const bool scanned = co_await foldered(files, from);

    if (scanned) {
        co_await move_scans(files, from, binding.kept);

        co_return;
    }

    const tal::fs::Moving anew{tal::fs::Conflict::fail};

    co_await files->make(binding.kept.parent());
    co_await files->move(from, binding.kept, anew);
}

// Takes back what `bind_comic` did: what the CBZ `to` was made from comes back to `from`, byte for
// byte, and the CBZ goes; one written in its own place goes into the trash. Throws `Trouble`, the
// CBZ still there, when what it was made from is nowhere any more.
tal::Task<void> unbind_comic(tal::Port<tal::fs::Files> files, tal::Port<tal::fs::Files> records, tal::Path from, tal::Path to, ComicBinding binding) {
    if (from.same(to)) {
        co_await exchange_back(files, records, from, binding.kept, binding.fresh);

        co_return;
    }

    const bool original = !binding.kept.empty() && co_await stands(files, binding.kept);
    const bool scanned = original && co_await foldered(files, binding.kept);
    const bool there = co_await stands(files, from);

    if (scanned) {
        co_await move_scans(files, binding.kept, from);
    } else if (original) {
        const tal::fs::Moving anew{tal::fs::Conflict::fail};

        co_await files->make(from.parent());
        co_await files->move(binding.kept, from, anew);
    } else if (!there) {
        throw tal::Trouble{tal::Kind::missing, said::chronicle::trash_gone(std::string{from.name()}), binding.kept.empty() ? from.text() : binding.kept.text()};
    }

    const bool made = co_await stands(files, to);

    if (made) co_await files->remove(to, tal::fs::Removing{false, true});
}

}
