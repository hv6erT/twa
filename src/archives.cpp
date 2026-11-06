#include "archives.hpp"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "talcite/ascii.hpp"
#include "talcite/fs.hpp"
#include "twa/lang.hpp"
#include "twa/places.hpp"

// Archives as twa shows them: the name of a format, why a member cannot be extracted, the status
// line of a panel standing in an archive, and the way to a place inside one, which is a path
// through the archive's file (C:\Films\extras.zip\menu).
namespace twa::archives {

using talcite::archive::Format;
using talcite::archive::Refusal;

// The format as people know it from the file's ending; the same in every language.
std::string named(Format format) {
    switch (format) {
        case Format::zip: return "ZIP";
        case Format::tar: return "TAR";
        case Format::tar_gzip: return "TAR.GZ";
    }

    return {};
}

// Why a member is left out of every extraction, in the user's language; nothing for a member that
// is not.
std::string refused(Refusal why) {
    const Lang& said = Lang::instance();

    switch (why) {
        case Refusal::none: return {};
        case Refusal::unsafe: return said.get("archive", "refused", "unsafe");
        case Refusal::encrypted: return said.get("archive", "refused", "encrypted");
        case Refusal::method: return said.get("archive", "refused", "method");
        case Refusal::link: return said.get("archive", "refused", "link");
    }

    return {};
}

// How many files the archive holds, folders not counted.
std::size_t files(const talcite::archive::Archive& archive) {
    const auto& all = archive.members();

    return static_cast<std::size_t>(
        std::count_if(all.begin(), all.end(), [](const talcite::archive::Member& one) { return one.kind == talcite::fs::Kind::file; }));
}

// The status line on `..` in an archive: what the archive is, that it is read only, and how many
// files it holds ("ZIP archive · read only · 12 files").
std::string stated(const talcite::archive::Archive& archive) {
    const Lang& said = Lang::instance();
    const std::size_t many = files(archive);

    return filled(said.get("archive", "state"),
                  {named(archive.format()), filled(said.counted(static_cast<std::uint64_t>(many), "archive", "files"), {std::to_string(many)})});
}

namespace {

// Asks the disk about the candidates from `at` on, the longest first: the first that is a file is
// the archive the path goes through; a folder means the path is a folder path; a candidate that is
// not there hands the question to the next one.
talcite::Promise<std::optional<Way>> walked(std::shared_ptr<const std::vector<std::filesystem::path>> candidates, std::size_t at,
                                            std::filesystem::path where) {
    if (at >= candidates->size()) return talcite::ready(std::optional<Way>{});

    const std::filesystem::path file = (*candidates)[at];

    return talcite::fs::kind(file).then([candidates, at, where, file](talcite::fs::Kind told) -> talcite::Promise<std::optional<Way>> {
        if (told == talcite::fs::Kind::file) return talcite::ready(std::optional<Way>{Way{file, inner_of(file, where)}});

        if (told != talcite::fs::Kind::none) return talcite::ready(std::optional<Way>{});

        return walked(candidates, at + 1, where);
    });
}

}

// The name of the folder of its own an archive is extracted into: the file's name without the
// archive's ending (Films.zip, Films.tar.gz and Films.tgz give Films). A name that is all ending
// keeps it, rather than giving no name.
std::filesystem::path apart(const std::filesystem::path& file) {
    const std::string name = talcite::fs::to_string(file.filename());
    const std::string lowered = talcite::ascii::lowered(name);

    for (const std::string_view ending : {".tar.gz", ".tgz", ".tar", ".zip"})
        if (lowered.size() > ending.size() && lowered.ends_with(ending)) return talcite::fs::from_string(name.substr(0, name.size() - ending.size()));

    return file.filename();
}

// The parts of the path, the path itself included, that have an archive's name, the longest first:
// those of them the path may go through as through an archive. Nothing for a path in which no part
// is named so, without asking the disk.
std::vector<std::filesystem::path> through(const std::filesystem::path& where) {
    std::vector<std::filesystem::path> made;

    for (std::filesystem::path at = where; !at.empty(); at = above(at))
        if (talcite::archive::format_of(at)) made.push_back(at);

    return made;
}

// The archive file the path goes through and the folder within it, from the disk: the nearest part
// with an archive's name that is a file. Nothing when the path goes through no archive (every such
// part is a folder, or none is there).
talcite::Promise<std::optional<Way>> way_to(std::filesystem::path where) {
    auto candidates = std::make_shared<const std::vector<std::filesystem::path>>(through(where));

    return walked(std::move(candidates), 0, std::move(where));
}

// The folder within the archive `file` that the path through it names: the empty path for the
// archive's root (and for a path that does not go through `file`).
std::filesystem::path inner_of(const std::filesystem::path& file, const std::filesystem::path& where) {
    const std::optional<std::filesystem::path> made = inside(where, file);

    return !made || *made == "." ? std::filesystem::path{} : *made;
}

// The member of the archive that `inner` goes through as through an archive of its own: the first
// part of the path, from the root down, that is a file of the archive with an archive's name.
// Nothing when the path keeps to the archive's folders (or leaves them for what it does not hold).
std::optional<std::filesystem::path> packed_in(const talcite::archive::Archive& archive, const std::filesystem::path& inner) {
    std::filesystem::path made;

    for (const std::filesystem::path& part : inner) {
        made /= part;

        const std::optional<std::size_t> at = archive.found(made);

        if (!at) return std::nullopt;

        if (archive.members()[*at].kind == talcite::fs::Kind::file) {
            if (talcite::archive::format_of(made)) return made;

            return std::nullopt;
        }
    }

    return std::nullopt;
}

// The deepest folder of the archive that `inner` is or lies in: the folder itself when the archive
// holds it, otherwise the nearest one above it, up to the root. A path into a folder the archive
// does not hold (any more) lands where it can.
std::filesystem::path nearest(const talcite::archive::Archive& archive, std::filesystem::path inner) {
    while (!inner.empty()) {
        if (const std::optional<std::size_t> at = archive.found(inner); at && archive.members()[*at].kind == talcite::fs::Kind::folder) return inner;

        inner = inner.parent_path();
    }

    return inner;
}

}
