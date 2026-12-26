#include "epubs.hpp"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <utility>
#include <vector>

#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "leftover.hpp"
#include "said.hpp"
#include "trashledger.hpp"

// The EPUB files of a library of books: what is read out of one, and one written anew with another
// title, author or series in its package, the file it was kept in the library's trash.

namespace twa {

namespace {

// How long the container and the package of an EPUB may be.
constexpr std::uint64_t most_package = std::uint64_t{1} << 20;

// The folder of an EPUB that says what lies in it, and the files there that a change of its package
// would break: the rights to it, and the signatures of what it holds.
constexpr std::string_view container_named = "META-INF/container.xml";
constexpr std::string_view rights_named = "META-INF/rights.xml";
constexpr std::string_view signatures_named = "META-INF/signatures.xml";

// Whether `one` is the member called `name`.
bool called(const tal::archive::Member& one, std::string_view name) { return one.name.text() == name || one.stored == name; }

// The members of an EPUB as they go into a new one, in their order: each unpacked as it is, but its
// package, which goes as `fresh`.
class Rebinding final : public tal::archive::Packing {
public:
    Rebinding(std::shared_ptr<const tal::archive::Listed> listed, std::unique_ptr<tal::archive::Unpacking> from, std::string package, tal::Bytes fresh)
        : listed_(std::move(listed)), from_(std::move(from)), package_(std::move(package)), fresh_(std::move(fresh)) {}

    // The next member, the package with its new size.
    [[nodiscard]] tal::Task<std::optional<tal::archive::Member>> next() override {
        const std::optional<std::size_t> at = co_await from_->next();

        if (!at) co_return std::nullopt;

        tal::archive::Member made = listed_->members[*at];

        replacing_ = called(made, package_);
        given_ = false;

        if (replacing_) made.size = fresh_.size();

        co_return made;
    }

    // The next bytes of the member under way.
    [[nodiscard]] tal::Task<std::optional<tal::Bytes>> more() override {
        if (!replacing_) co_return co_await from_->more();

        if (std::exchange(given_, true)) co_return std::nullopt;

        co_return fresh_;
    }

private:
    std::shared_ptr<const tal::archive::Listed> listed_;
    std::unique_ptr<tal::archive::Unpacking> from_;
    std::string package_;
    tal::Bytes fresh_;
    bool replacing_ = false;
    bool given_ = false;
};

// Whether something is at `where`; what keeps it from being told is thrown.
tal::Task<bool> stands(tal::Port<tal::fs::Files> files, tal::Path where) {
    const std::optional<tal::fs::Entry> found = co_await files->look(where);

    co_return found.has_value();
}

// Moves `out` to `kept` in the trash of its library (noted in its ledger through `records`, unless
// it is there already) and `in` to where it was: both or neither.
tal::Task<void> exchange(tal::Port<tal::fs::Files> files, tal::Port<tal::fs::Files> records, tal::Path where, tal::Path kept, tal::Path in) {
    const tal::fs::Moving anew{tal::fs::Conflict::fail};
    const bool standing = co_await stands(files, where);

    if (standing) {
        co_await note_aside(records, where, kept);
        co_await files->move(where, kept, anew);
    }

    std::exception_ptr failed;

    try {
        co_await files->move(in, where, anew);
    } catch (const tal::Trouble&) {
        failed = std::current_exception();
    }

    if (!failed) co_return;

    if (standing) {
        try {
            co_await files->move(kept, where, anew);
        } catch (const tal::Trouble&) {
        }
    }

    std::rethrow_exception(failed);
}

}

// The member of the zip `listed`, open as `file`, whose name is `name`; empty when there is none or
// it is longer than `most`.
tal::Task<tal::Bytes> member_read(std::shared_ptr<const tal::archive::Listed> listed, tal::fs::File file, std::string name, std::uint64_t most) {
    const auto found = std::find_if(listed->members.begin(), listed->members.end(), [&name](const tal::archive::Member& one) { return called(one, name); });
    tal::Bytes made;

    if (found == listed->members.end() || found->size > most) co_return made;

    std::vector<std::size_t> wanted;

    wanted.push_back(static_cast<std::size_t>(found - listed->members.begin()));

    const std::shared_ptr<tal::archive::Archiving> archiving = tal::archive::Archiving::builtin();
    const std::unique_ptr<tal::archive::Unpacking> unpacking = co_await archiving->unpacked(listed, file, std::move(wanted));

    if (!(co_await unpacking->next())) co_return made;

    while (std::optional<tal::Bytes> more = co_await unpacking->more()) {
        made.insert(made.end(), more->begin(), more->end());

        if (made.size() > most) co_return tal::Bytes{};
    }

    co_return made;
}

// The EPUB at `where` by the package its container names (`opf_read`), sealed when a change of that
// would break its rights or its signatures, or when not all of it can be unpacked; none for what is
// no EPUB.
tal::Task<std::optional<Epub>> epub_opened(tal::Port<tal::fs::Files> files, tal::Path where, int now) {
    try {
        const tal::fs::File file = co_await files->open(where, tal::fs::Mode::read);
        const std::shared_ptr<tal::archive::Archiving> archiving = tal::archive::Archiving::builtin();
        const std::shared_ptr<const tal::archive::Listed> listed = co_await archiving->listed(file, where, tal::archive::Format::zip, std::nullopt);
        const std::string container_name{container_named};
        const tal::Bytes container = co_await member_read(listed, file, container_name, most_package);
        const std::string package = package_named(tal::text::of(container));
        const tal::Bytes told = co_await member_read(listed, file, package, most_package);
        const std::string text = tal::text::of(told);
        const bool sealed = std::any_of(listed->members.begin(), listed->members.end(), [](const tal::archive::Member& one) {
            return one.refusal != tal::archive::Refusal::none || called(one, rights_named) || called(one, signatures_named);
        });

        if (std::optional<BookDescription> described = opf_read(text, now)) co_return Epub{file, listed, package, text, std::move(*described), sealed};
    } catch (const tal::Trouble&) {
    }

    co_return std::nullopt;
}

// `reference` of the package at `package` in an EPUB as the name of a member: relative to the
// folder of the package, "%20" and the like in it decoded.
std::string member_named(const std::string& package, const std::string& reference) {
    std::string made = package.substr(0, package.rfind('/') + 1);
    const auto digit = [](char one) { return one >= '0' && one <= '9' ? one - '0' : one >= 'a' && one <= 'f' ? one - 'a' + 10 : one >= 'A' && one <= 'F' ? one - 'A' + 10 : -1; };

    if (package.find('/') == std::string::npos) made.clear();

    for (std::size_t at = 0; at < reference.size(); ++at) {
        if (reference[at] == '%' && at + 2 < reference.size() && digit(reference[at + 1]) >= 0 && digit(reference[at + 2]) >= 0) {
            made += static_cast<char>(digit(reference[at + 1]) * 16 + digit(reference[at + 2]));
            at += 2;
        } else {
            made += reference[at];
        }
    }

    for (std::size_t up = made.find("/../"); up != std::string::npos; up = made.find("/../")) {
        const std::size_t before = up == 0 ? std::string::npos : made.rfind('/', up - 1);

        made.erase(before == std::string::npos ? 0 : before + 1, up + 4 - (before == std::string::npos ? 0 : before + 1));
    }

    return made;
}

// What the package of the EPUB `one` says that twa may write otherwise, its authors as it writes
// them ("Sienkiewicz, Henryk"): a server takes them for others than the same written the other way.
BookPackage package_of(const Epub& one) {
    const Book& book = one.described.book;

    return BookPackage{book.title, one.described.creators, book.series, book.volume, {}};
}

// Writes the EPUB `from` anew into `to` with its package saying `as` (`opf_rewritten`), the rest of
// it as it was, in its order; written beside `to` first and moved into place once it is whole.
// Throws `Trouble`: unsupported for what is no EPUB or is sealed, and what reading and writing
// meet; nothing is left at `to` or beside it then, nor when the work is cancelled.
tal::Task<void> write_epub(tal::Port<tal::fs::Files> files, tal::Path from, tal::Path to, BookPackage as) {
    std::optional<Epub> opened = co_await epub_opened(files, from, 9999);
    const std::optional<std::string> fresh = opened && !opened->sealed ? opf_rewritten(opened->text, as) : std::nullopt;

    if (!fresh) throw tal::Trouble{tal::Kind::unsupported, said::books::epub_sealed(std::string{from.name()}), from.text()};

    const tal::Path beside = to.parent() / (std::string{to.name()} + ".part");
    std::vector<std::size_t> whole;

    for (std::size_t at = 0; at < opened->listed->members.size(); ++at) whole.push_back(at);

    Leftover leftover{files, beside};
    std::exception_ptr failed;

    try {
        const std::shared_ptr<tal::archive::Archiving> archiving = tal::archive::Archiving::builtin();
        tal::fs::File into = co_await files->open(beside, tal::fs::Mode::truncate);
        std::unique_ptr<tal::archive::Unpacking> unpacking = co_await archiving->unpacked(opened->listed, opened->file, std::move(whole));
        Rebinding members{opened->listed, std::move(unpacking), opened->package, tal::bytes(*fresh)};

        co_await archiving->packed(into, tal::archive::Format::zip, members, std::nullopt);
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

    try {
        co_await files->remove(beside);
    } catch (const tal::Trouble&) {
    }

    leftover.settle();
    std::rethrow_exception(failed);
}

// The EPUB at `where`, which says `was`, takes `as`: written anew into the trash of its library
// (`as.kept`), unless it is there already, then the file it was goes there (`was.kept`, noted in
// the ledger through `records`) and the new one into its place. What was cut short goes on from
// where it was, and one done already stays done.
tal::Task<void> exchange_epub(tal::Port<tal::fs::Files> files, tal::Port<tal::fs::Files> records, tal::Path where, BookPackage was, BookPackage as) {
    const bool standing = co_await stands(files, where);
    const bool original = co_await stands(files, was.kept);
    const bool fresh = co_await stands(files, as.kept);

    if (standing && original && !fresh) co_return;

    if (!standing && !original) throw tal::Trouble{tal::Kind::missing, said::chronicle::gone(where.text()), where.text()};

    if (!fresh) {
        co_await files->make(as.kept.parent());
        co_await write_epub(files, standing ? where : was.kept, as.kept, as);
    }

    co_await exchange(files, records, where, was.kept, as.kept);
}

// The EPUB at `where` as it was, byte for byte: the file it was comes back from the trash
// (`was.kept`) and the one written anew goes there (`as.kept`).
tal::Task<void> restore_epub(tal::Port<tal::fs::Files> files, tal::Port<tal::fs::Files> records, tal::Path where, BookPackage was, BookPackage as) {
    const bool original = co_await stands(files, was.kept);

    // Cut short before the file it was went away, it is there still.
    if (!original && co_await stands(files, as.kept)) co_return;

    if (!original) throw tal::Trouble{tal::Kind::missing, said::chronicle::trash_gone(std::string{where.name()}), was.kept.text()};

    co_await exchange(files, records, where, as.kept, was.kept);
}

}
