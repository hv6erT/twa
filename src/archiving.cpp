#include "archiving.hpp"

#include <memory>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/crypto.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#ifdef TWA_LIBARCHIVE
#include "libarchive.hpp"
#endif

#include "said.hpp"

// Archives as folders: twa's files go through tal's overlay of archives (`tal::fs::Archives`), in
// which a path through an archive's file is a folder of its members, read only; the readers are
// libarchive's adapter (when twa is built with it) before tal's own zip, tar and tar.gz, each
// format going to the first that reads it. A file of an archive opened by a program is unpacked
// first into twa's folder aside, in the system's temporary folder, which goes when twa ends.
namespace twa {

namespace {

// The folder aside of this run of twa, drawn once: twa-<12 hexadecimal digits> in the system's
// temporary folder, so that two twa at once keep apart.
[[nodiscard]] const std::string& aside_name() {
    static const std::string made = [] {
        std::string hex;

        for (const std::byte one : tal::crypto::random(6)) {
            hex += "0123456789abcdef"[std::to_integer<unsigned>(one) >> 4];
            hex += "0123456789abcdef"[std::to_integer<unsigned>(one) & 15];
        }

        return "twa-" + hex;
    }();

    return made;
}

}

// The readers of archives and the overlay bound for the whole program (`tal::defaults`): every
// port of files made after this sees archives as folders.
void bind_archives() {
    std::vector<std::shared_ptr<tal::archive::Archiving>> links;

#ifdef TWA_LIBARCHIVE
    links.push_back(tal::adapters::libarchive::archiving());
#endif

    links.push_back(tal::archive::Archiving::builtin());
    tal::defaults().set<tal::archive::Archiving>(std::make_shared<tal::archive::Chain>(std::move(links), "twa"));
    tal::defaults().set<tal::fs::Files>(std::make_shared<tal::fs::Archives>(tal::Port<tal::fs::Files>{tal::fs::Files::builtin()}));
}

// Whether `one` is named as an archive the readers bound read.
bool archive_named(const tal::Path& one) {
    const std::optional<tal::archive::Format> format = tal::archive::format_of(one);

    return format && tal::Port<tal::archive::Archiving>{}->reads(*format);
}

// Whether a folder on the way to `one` (not `one` itself) is named as an archive the readers read;
// by the names alone, so a folder named like an archive counts too.
bool within_archive(const tal::Path& one) {
    for (tal::Path at = one.parent(); !at.empty(); at = at.parent()) {
        if (archive_named(at)) return true;

        if (at.root() || at.parent().same(at)) break;
    }

    return false;
}

// The first path on the way to `one` (`one` itself last) named as an archive the readers read; by
// the names alone, as `within_archive`.
std::optional<tal::Path> archive_along(const tal::Path& one) {
    std::optional<tal::Path> made;

    for (tal::Path at = one; !at.empty(); at = at.parent()) {
        if (archive_named(at)) made = at;

        if (at.root() || at.parent().same(at)) break;
    }

    return made;
}

// Whether the archive `archive` is of a format the readers bound read locked by a password.
bool decryptable(const tal::Path& archive) {
    const std::optional<tal::archive::Format> format = tal::archive::format_of(archive);

    return format && tal::Port<tal::archive::Archiving>{}->decrypts(*format);
}

// The key to `archive` while one lives in `files`, the overlay of archives; an empty one otherwise.
tal::fs::Archives::Key archive_key(const tal::Port<tal::fs::Files>& files, const tal::Path& archive) {
    const auto overlay = std::dynamic_pointer_cast<tal::fs::Archives>(files.shared());

    return overlay != nullptr ? overlay->key_of(archive) : tal::fs::Archives::Key{};
}

// The files `beneath` as `files` shows its own: with their archives as folders, those unlocked in
// `files` open there too, when `files` is the overlay of archives, else as they are.
tal::Port<tal::fs::Files> overlaid(const tal::Port<tal::fs::Files>& files, tal::Port<tal::fs::Files> beneath) {
    const auto overlay = std::dynamic_pointer_cast<tal::fs::Archives>(files.shared());

    return overlay != nullptr ? tal::Port<tal::fs::Files>{overlay->over(std::move(beneath))} : beneath;
}

// The archive `one` lies in (or is), when `files` is the overlay of archives; none otherwise.
tal::Task<std::optional<tal::archive::Archive>> archive_of(tal::Port<tal::fs::Files> files, tal::Path one) {
    const auto overlay = std::dynamic_pointer_cast<tal::fs::Archives>(files.shared());

    if (overlay == nullptr) co_return std::nullopt;

    co_return co_await overlay->archive_of(one);
}

// The name of the archive `one` without the ending of its format (".tar.gz" whole): the name of the
// folder it unpacks into; the whole name when that would leave nothing.
std::string archive_stem(const tal::Path& one) {
    const std::string name{one.name()};
    const std::string lower = tal::text::lowered(name);

    for (const std::string_view ending : {".tar.gz", ".tar.xz", ".tar.bz2", ".tar.zst", ".tgz", ".txz", ".tbz2", ".tbz", ".tzst", ".tar", ".zip", ".7z", ".rar"}) {
        if (lower.size() > ending.size() && lower.ends_with(ending)) return name.substr(0, name.size() - ending.size());
    }

    return name;
}

// The ending of the name of an archive of `format`, with its dot.
std::string_view format_ending(tal::archive::Format format) {
    switch (format) {
    case tal::archive::Format::zip: return ".zip";
    case tal::archive::Format::tar: return ".tar";
    case tal::archive::Format::tar_gzip: return ".tar.gz";
    case tal::archive::Format::tar_xz: return ".tar.xz";
    case tal::archive::Format::tar_bzip2: return ".tar.bz2";
    case tal::archive::Format::tar_zstd: return ".tar.zst";
    case tal::archive::Format::sevenzip: return ".7z";
    case tal::archive::Format::rar: return ".rar";
    }

    return {};
}

// The format whose ending is `ending` (without its dot, as the settings keep it), or none.
std::optional<tal::archive::Format> format_ended(std::string_view ending) {
    for (const tal::archive::Format one : {tal::archive::Format::zip, tal::archive::Format::sevenzip, tal::archive::Format::tar, tal::archive::Format::tar_gzip, tal::archive::Format::tar_xz,
                                           tal::archive::Format::tar_bzip2, tal::archive::Format::tar_zstd, tal::archive::Format::rar})
        if (format_ending(one).substr(1) == ending) return one;

    return std::nullopt;
}

// The formats twa packs into, as the readers bound write them, in the order the window of packing
// offers them: zip, 7z, tar, tar.gz, tar.xz.
std::vector<tal::archive::Format> packable_formats() {
    std::vector<tal::archive::Format> made;
    const tal::Port<tal::archive::Archiving> archiving;

    for (const tal::archive::Format one : {tal::archive::Format::zip, tal::archive::Format::sevenzip, tal::archive::Format::tar, tal::archive::Format::tar_gzip, tal::archive::Format::tar_xz})
        if (archiving->writes(one)) made.push_back(one);

    return made;
}

// The name of `one` inside `archive`, which it lies in: empty for the archive itself.
tal::Path inner_of(const tal::archive::Archive& archive, const tal::Path& one) { return inner_of(archive.where(), one); }

// The name of `one` inside the archive whose file is `archive`, which it lies in: empty for the
// archive itself.
tal::Path inner_of(const tal::Path& archive, const tal::Path& one) {
    const std::string_view whole = one.stored();
    const std::string_view head = archive.stored();

    return whole.size() > head.size() + 1 ? tal::Path{whole.substr(head.size() + 1)} : tal::Path{};
}

// Why a member cannot be unpacked, as the card of an archive says it.
std::string refusal_said(tal::archive::Refusal why) {
    switch (why) {
    case tal::archive::Refusal::none: return {};
    case tal::archive::Refusal::unsafe: return said::archive::unsafe();
    case tal::archive::Refusal::encrypted: return said::archive::encrypted();
    case tal::archive::Refusal::method: return said::archive::method();
    case tal::archive::Refusal::link: return said::archive::link();
    }

    return {};
}

// The file `one` of an archive unpacked into a folder of its own in twa's folder aside, for a
// program to open: the copy's path. Throws `tal::Trouble` as unpacking does; unsupported for a path
// in no archive.
tal::Task<tal::Path> unpacked_aside(tal::Port<tal::fs::Files> files, tal::Path one) {
    const std::optional<tal::archive::Archive> archive = co_await archive_of(files, one);

    if (!archive) throw tal::Trouble{tal::Kind::unsupported, "Not in an archive.", one.text()};

    const std::optional<tal::Path> temporary = co_await files->known(tal::fs::Known::temp);

    if (!temporary) throw tal::Trouble{tal::Kind::missing, "The system has no temporary folder.", one.text()};

    std::string drawn;

    for (const std::byte part : tal::crypto::random(4)) {
        drawn += "0123456789abcdef"[std::to_integer<unsigned>(part) >> 4];
        drawn += "0123456789abcdef"[std::to_integer<unsigned>(part) & 15];
    }

    const tal::Path folder = *temporary / aside_name() / drawn;

    co_await files->make(folder);
    (void)co_await archive->extracted({tal::archive::Pick{inner_of(*archive, one), folder / std::string{one.name()}}});

    co_return folder / std::string{one.name()};
}

// twa's folder aside taken away with all it holds, when twa ends; what cannot go stays.
tal::Task<void> clear_aside(tal::Port<tal::fs::Files> files) {
    try {
        const std::optional<tal::Path> temporary = co_await files->known(tal::fs::Known::temp);

        if (!temporary) co_return;

        const tal::Path folder = *temporary / aside_name();

        if (co_await files->look(folder)) co_await files->remove(folder, tal::fs::Removing{false, true});
    } catch (const tal::Trouble&) {
    }
}

}
