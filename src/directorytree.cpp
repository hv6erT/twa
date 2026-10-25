#include "twa/directorytree.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "talcite/executor.hpp"

#include "den.hpp"

// The folders the directory tree knows, as in Midnight Commander: not the whole disk, which would
// take long to read, but what twa has seen of it. A folder a panel lists teaches the tree its
// subfolders (`learnt`), the folders above a known one are known too (`known`), a rescan teaches a
// folder again, and Forget takes a folder out with everything below it (`forgot`). A folder whose
// subfolders were learnt is `scanned`: it has none when it has none, while an unscanned one only
// was not looked into yet. Each folder remembers whether it is hidden, as the listing that taught
// it said, so that the tree can leave it out when hidden files are not shown.
//
// A tree may hold tens of thousands of folders, and comparing paths is slow: a path compares name
// by name, taking itself apart each time. So the folders are found by the text of their path, in a
// hash map, and each folder holds the names of its own subfolders (`Folder::inner`): the subfolders
// of a folder cost only their number, and Forget walks down the subtree it takes out. A path comes
// into the tree in one shape (`shaped`), which most paths already have, so that the same folder is
// always the same text.
//
// Every change makes a new version of the tree, and a folder remembers the version in which its
// subfolders, or their hiding, last changed (`edition`): a view of the tree that keeps something
// worked out from the subfolders of a folder, their order for instance, keeps it until then.
//
// The tree is kept between runs in a file of its own beside the settings (`kept`, `recalled`): a
// memory, not the truth, so a missing or broken file is an empty tree. Paths are written in their
// stored form (`fs::stored`), so a name outside UTF-8 survives. The file is put together on the
// pool from a copy of the folders, so a large tree does not stop the screen while it is written.
namespace twa {

namespace {

namespace stdfs = std::filesystem;

using Text = stdfs::path::string_type;
using Letter = stdfs::path::value_type;

// The version of the file's form.
constexpr std::int64_t form = 1;

// One folder as it goes into the file.
struct Line {
    stdfs::path where;
    bool scanned = false;
    bool hidden = false;
};

// The paths of a list in the file, in their stored form.
std::vector<stdfs::path> paths_in(const talcite::json::Value& all, const char* name) {
    std::vector<stdfs::path> made;

    const talcite::json::Value* listed = talcite::json::member(all, name);

    if (listed == nullptr || listed->array() == nullptr) return made;

    for (const talcite::json::Value& one : *listed->array())
        if (const std::string* text = one.string(); text != nullptr && !text->empty()) made.push_back(talcite::fs::restored(*text));

    return made;
}

// The file's document of the folders: every folder, the scanned ones and the hidden ones apart.
talcite::json::Value document_of(const std::vector<Line>& lines) {
    talcite::json::Array folders;
    talcite::json::Array scanned;
    talcite::json::Array hidden;

    for (const Line& one : lines) {
        folders.emplace_back(talcite::fs::stored(one.where));

        if (one.scanned) scanned.emplace_back(talcite::fs::stored(one.where));
        if (one.hidden) hidden.emplace_back(talcite::fs::stored(one.where));
    }

    return talcite::json::Value{talcite::json::Object{{"version", talcite::json::Value{form}},
                                                      {"folders", talcite::json::Value{std::move(folders)}},
                                                      {"scanned", talcite::json::Value{std::move(scanned)}},
                                                      {"hidden", talcite::json::Value{std::move(hidden)}}}};
}

// Whether a letter of a path separates its names: the preferred separator, and the slash, which
// the system accepts too.
bool separating(Letter one) { return one == stdfs::path::preferred_separator || one == Letter{'/'}; }

// Whether the text of an absolute path is already in the tree's shape, so that shaping it would
// change nothing: only preferred separators, no two of them together after the start, no `.` or
// `..` names, and no separator at the end but the root's. Any other path is shaped
// (`lexically_normal`), which is slow; the paths the tree gives out and the ones the system lists
// are all in shape already.
bool tidy(const Text& text) {
    std::size_t start = 0;

    // A share (`\\server\share`, `//server/share`) starts with two separators of its own.
    while (start < text.size() && start < 2 && separating(text[start])) ++start;

    std::size_t name = start;

    for (std::size_t at = start; at <= text.size(); ++at) {
        if (at < text.size() && !separating(text[at])) continue;

        if (at < text.size() && text[at] != stdfs::path::preferred_separator) return false;

        const std::size_t length = at - name;

        if (length == 1 && text[name] == Letter{'.'}) return false;
        if (length == 2 && text[name] == Letter{'.'} && text[name + 1] == Letter{'.'}) return false;

        // An empty name between two separators, or after the last one where it does not end the
        // root (`/`, `C:\`).
        if (length == 0 && at > start && at < text.size()) return false;
        if (length == 0 && at == text.size() && at > start && !rooted(stdfs::path{text})) return false;

        name = at + 1;
    }

    return true;
}

}

// Whether a folder is a root of the tree: the top of a drive, of a share or of the system.
bool rooted(const stdfs::path& folder) { return folder == folder.root_path() || folder.parent_path() == folder; }

// A folder as the tree keeps it: absolute, without dots and without a separator at the end, except
// for a root, whose separator is part of it; an empty path when the folder is not absolute.
stdfs::path shaped(const stdfs::path& folder) {
    if (folder.empty() || !folder.is_absolute()) return {};

    if (tidy(folder.native())) return folder;

    stdfs::path made = folder.lexically_normal();

    if (made.filename().empty() && !rooted(made)) made = made.parent_path();

    return made;
}

// The tree kept in the file, read directly (on the pool); an empty one when there is none to read.
DirectoryTree DirectoryTree::recalled(const stdfs::path& file, const codecs::Json& codec) {
    DirectoryTree made;

    if (file.empty()) return made;

    const std::optional<talcite::json::Value> all = shelf::document(file, codec, form);

    if (!all) return made;

    for (const stdfs::path& one : paths_in(*all, "folders")) made.known(one);

    for (const stdfs::path& one : paths_in(*all, "scanned"))
        if (const stdfs::path at = shaped(one); made.knows(at)) made.put(at, true, made.hidden(at));

    for (const stdfs::path& one : paths_in(*all, "hidden"))
        if (const stdfs::path at = shaped(one); made.knows(at)) made.put(at, made.scanned(at), true);

    return made;
}

// Writes the tree to the file. Only the deepest folders would do, since `known` brings back those
// above, but the whole list keeps a folder that was scanned and found empty. The folders are copied
// here, on the caller's thread; the document is made and written on the pool.
talcite::Promise<void> DirectoryTree::kept(const stdfs::path& file, const codecs::Json& codec) const {
    if (file.empty()) return talcite::ready();

    std::vector<Line> lines;

    lines.reserve(folders_.size());

    for (const auto& [where, what] : folders_) lines.push_back(Line{stdfs::path{where}, what.scanned, what.hidden});

    return talcite::run(talcite::io(), [lines = std::move(lines), file, codec] { return shelf::written_document(file, document_of(lines), codec); });
}

// A folder took a change in its subfolders: its edition is the new version.
void DirectoryTree::touched(const stdfs::path& folder) {
    if (const auto found = folders_.find(folder.native()); found != folders_.end()) found->second.edition = version_;
}

// Puts a shaped folder in, or changes what is known of it; a change makes a new version. A new
// folder brings the folders above it first and joins the subfolders of its parent; a change of its
// hiding is a change in its parent's subfolders too.
void DirectoryTree::put(const stdfs::path& folder, bool scanned, bool hidden) {
    if (const auto found = folders_.find(folder.native()); found != folders_.end()) {
        if (found->second.scanned == scanned && found->second.hidden == hidden) return;

        const bool hiding = found->second.hidden != hidden;

        found->second.scanned = scanned;
        found->second.hidden = hidden;

        ++version_;

        if (hiding && !rooted(folder)) touched(folder.parent_path());

        return;
    }

    const bool top = rooted(folder);
    const stdfs::path above = folder.parent_path();

    if (!top && !folders_.contains(above.native())) put(above, false, false);

    ++version_;

    folders_.emplace(folder.native(), Folder{scanned, hidden, version_, {}});

    if (top) {
        roots_.insert(folder);

        return;
    }

    if (const auto parent = folders_.find(above.native()); parent != folders_.end()) {
        parent->second.inner.insert(folder.filename().native());
        parent->second.edition = version_;
    }
}

// A folder seen somewhere, with every folder above it up to its root; what the tree knew of them
// stays.
void DirectoryTree::known(const stdfs::path& folder) {
    const stdfs::path at = shaped(folder);

    if (!at.empty() && !folders_.contains(at.native())) put(at, false, false);
}

// The subfolders of a folder as a listing of it gives them: the folder is scanned, those the
// listing no longer has go away with everything below them, and the new ones come in, not scanned
// yet. The ones that stay keep what the tree knows of them, their hiding as the listing says now.
void DirectoryTree::learnt(const stdfs::path& folder, const std::vector<Child>& children) {
    const stdfs::path here = shaped(folder);

    if (here.empty()) return;

    known(here);

    put(here, true, folders_[here.native()].hidden);

    std::set<Name> wanted;

    for (const Child& one : children) wanted.insert(one.where.filename().native());

    for (const Name& one : std::set<Name>{folders_[here.native()].inner})
        if (!wanted.contains(one)) forgot(here / stdfs::path{one});

    for (const Child& one : children) {
        const stdfs::path at = here / one.where.filename();
        const auto found = folders_.find(at.native());

        put(at, found != folders_.end() && found->second.scanned, one.hidden);
    }
}

// Takes a folder out with everything below it.
void DirectoryTree::erased(const stdfs::path& folder) {
    const auto found = folders_.find(folder.native());

    if (found == folders_.end()) return;

    const std::set<Name> inner = std::move(found->second.inner);

    folders_.erase(found);

    for (const Name& one : inner) erased(folder / stdfs::path{one});
}

// Takes a folder out with everything below it, and out of its parent's subfolders.
void DirectoryTree::forgot(const stdfs::path& folder) {
    const stdfs::path here = shaped(folder);

    if (here.empty() || !folders_.contains(here.native())) return;

    erased(here);

    ++version_;

    if (rooted(here)) {
        roots_.erase(here);

        return;
    }

    if (const auto parent = folders_.find(here.parent_path().native()); parent != folders_.end()) {
        parent->second.inner.erase(here.filename().native());
        parent->second.edition = version_;
    }
}

// What another tree knew that this one does not: the tree read from the file joins what was learnt
// while it was being read. What this one knows wins: the folders it lacked are picked first, and
// only then put in, since putting a folder brings the folders above it.
void DirectoryTree::merged(const DirectoryTree& older) {
    std::vector<Line> lacked;

    for (const auto& [where, what] : older.folders_)
        if (!folders_.contains(where)) lacked.push_back(Line{stdfs::path{where}, what.scanned, what.hidden});

    for (const Line& one : lacked) put(one.where, one.scanned, one.hidden);
}

// Whether the tree knows the folder.
bool DirectoryTree::knows(const stdfs::path& folder) const { return folders_.contains(shaped(folder).native()); }

// Whether the subfolders of the folder were learnt.
bool DirectoryTree::scanned(const stdfs::path& folder) const {
    const auto found = folders_.find(shaped(folder).native());

    return found != folders_.end() && found->second.scanned;
}

// Whether the folder is hidden, as the listing of the folder above it said.
bool DirectoryTree::hidden(const stdfs::path& folder) const {
    const auto found = folders_.find(shaped(folder).native());

    return found != folders_.end() && found->second.hidden;
}

// The version in which the subfolders of the folder, or their hiding, last changed; zero for a
// folder the tree does not know.
std::uint64_t DirectoryTree::edition(const stdfs::path& folder) const {
    const auto found = folders_.find(shaped(folder).native());

    return found != folders_.end() ? found->second.edition : 0;
}

// The subfolders the tree knows of a folder, in the order of their names' text.
std::vector<stdfs::path> DirectoryTree::children(const stdfs::path& folder) const {
    const stdfs::path here = shaped(folder);
    const auto found = folders_.find(here.native());

    if (found == folders_.end()) return {};

    std::vector<stdfs::path> made;

    made.reserve(found->second.inner.size());

    for (const Name& one : found->second.inner) made.push_back(here / stdfs::path{one});

    return made;
}

// The roots of the folders the tree knows: drives, shares, the system's root.
std::vector<stdfs::path> DirectoryTree::roots() const { return {roots_.begin(), roots_.end()}; }

}
