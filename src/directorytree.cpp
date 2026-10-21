#include "twa/directorytree.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/json.hpp"

#include "den.hpp"

// The folders the directory tree knows, as in Midnight Commander: not the whole disk, which would
// take long to read, but what twa has seen of it. A folder a panel lists teaches the tree its
// subfolders (`learnt`), the folders above a known one are known too (`known`), a rescan teaches a
// folder again, and Forget takes a folder out with everything below it (`forgot`). A folder whose
// subfolders were learnt is `scanned`: it has none when it has none, while an unscanned one only
// was not looked into yet. Each folder remembers whether it is hidden, as the listing that taught
// it said, so that the tree can leave it out when hidden files are not shown.
//
// The folders are kept in path order. A path compares element by element, so every folder below
// another comes right after it and before the next folder beside it: a subtree is one run of the
// map, and its children are found without walking anything else.
//
// The tree is kept between runs in a file of its own beside the settings (`kept`, `recalled`): a
// memory, not the truth, so a missing or broken file is an empty tree. Paths are written in their
// stored form (`fs::stored`), so a name outside UTF-8 survives.
namespace twa {

namespace {

namespace stdfs = std::filesystem;

// The version of the file's form.
constexpr std::int64_t edition = 1;

// The paths of a list in the file, in their stored form.
std::vector<stdfs::path> paths_in(const talcite::json::Value& all, const char* name) {
    std::vector<stdfs::path> made;

    const talcite::json::Value* listed = talcite::json::member(all, name);

    if (listed == nullptr || listed->array() == nullptr) return made;

    for (const talcite::json::Value& one : *listed->array())
        if (const std::string* text = one.string(); text != nullptr && !text->empty()) made.push_back(talcite::fs::restored(*text));

    return made;
}

// Whether `inner` lies below `folder` (not `folder` itself).
bool below(const stdfs::path& inner, const stdfs::path& folder) {
    if (inner == folder) return false;

    auto at = inner.begin();

    for (const stdfs::path& part : folder) {
        if (at == inner.end() || *at != part) return false;

        ++at;
    }

    return at != inner.end();
}

}

// Whether a folder is a root of the tree: the top of a drive, of a share or of the system.
bool rooted(const stdfs::path& folder) { return folder == folder.root_path() || folder.parent_path() == folder; }

// The tree kept in the file, read directly (on the pool); an empty one when there is none to read.
DirectoryTree DirectoryTree::recalled(const stdfs::path& file, const codecs::Json& codec) {
    DirectoryTree made;

    if (file.empty()) return made;

    const std::optional<talcite::json::Value> all = shelf::document(file, codec, edition);

    if (!all) return made;

    const std::vector<stdfs::path> scanned = paths_in(*all, "scanned");
    const std::vector<stdfs::path> hidden = paths_in(*all, "hidden");

    for (const stdfs::path& one : paths_in(*all, "folders")) made.known(one);

    for (const stdfs::path& one : scanned)
        if (made.folders_.contains(one)) made.folders_[one].scanned = true;

    for (const stdfs::path& one : hidden)
        if (made.folders_.contains(one)) made.folders_[one].hidden = true;

    made.version_ = 0;

    return made;
}

// Writes the tree to the file: every folder, the scanned ones and the hidden ones apart. Only the
// deepest folders would do, since `known` brings back those above, but the whole list keeps a
// folder that was scanned and found empty.
talcite::Promise<void> DirectoryTree::kept(const stdfs::path& file, const codecs::Json& codec) const {
    if (file.empty()) return talcite::ready();

    talcite::json::Array folders;
    talcite::json::Array scanned;
    talcite::json::Array hidden;

    for (const auto& [where, what] : folders_) {
        folders.emplace_back(talcite::fs::stored(where));

        if (what.scanned) scanned.emplace_back(talcite::fs::stored(where));
        if (what.hidden) hidden.emplace_back(talcite::fs::stored(where));
    }

    return shelf::written_document(file,
                                   talcite::json::Value{talcite::json::Object{{"version", talcite::json::Value{edition}},
                                                                              {"folders", talcite::json::Value{std::move(folders)}},
                                                                              {"scanned", talcite::json::Value{std::move(scanned)}},
                                                                              {"hidden", talcite::json::Value{std::move(hidden)}}}},
                                   codec);
}

// Puts a folder in, or changes what is known of it; a change makes a new version.
void DirectoryTree::put(const stdfs::path& folder, Folder what) {
    const auto found = folders_.find(folder);

    if (found != folders_.end() && found->second.scanned == what.scanned && found->second.hidden == what.hidden) return;

    folders_[folder] = what;

    ++version_;
}

// A folder seen somewhere, with every folder above it up to its root; what the tree knew of them
// stays.
void DirectoryTree::known(const stdfs::path& folder) {
    if (folder.empty() || !folder.is_absolute()) return;

    for (stdfs::path at = folder.lexically_normal();; at = at.parent_path()) {
        if (at.filename().empty() && !rooted(at)) at = at.parent_path();

        if (!folders_.contains(at)) put(at, Folder{});

        if (rooted(at)) break;
    }
}

// The subfolders of a folder as a listing of it gives them: the folder is scanned, those the
// listing no longer has go away with everything below them, and the new ones come in, not scanned
// yet. The ones that stay keep what the tree knows of them, their hiding as the listing says it
// now.
void DirectoryTree::learnt(const stdfs::path& folder, const std::vector<Child>& children) {
    if (folder.empty() || !folder.is_absolute()) return;

    known(folder);

    const stdfs::path here = folder.lexically_normal();

    put(here, Folder{true, folders_[here].hidden});

    std::set<stdfs::path> wanted;

    for (const Child& one : children) wanted.insert(here / one.where.filename());

    for (const stdfs::path& one : this->children(here))
        if (!wanted.contains(one)) forgot(one);

    for (const Child& one : children) {
        const stdfs::path at = here / one.where.filename();
        const auto found = folders_.find(at);

        put(at, Folder{found != folders_.end() && found->second.scanned, one.hidden});
    }
}

// Takes a folder out with everything below it.
void DirectoryTree::forgot(const stdfs::path& folder) {
    const stdfs::path here = folder.lexically_normal();

    auto at = folders_.find(here);

    if (at == folders_.end()) return;

    at = folders_.erase(at);

    while (at != folders_.end() && below(at->first, here)) at = folders_.erase(at);

    ++version_;
}

// What another tree knew that this one does not: the tree read from the file joins what was learnt
// while it was being read. What this one knows wins.
void DirectoryTree::merged(const DirectoryTree& older) {
    for (const auto& [where, what] : older.folders_)
        if (!folders_.contains(where)) put(where, what);
}

// Whether the tree knows the folder.
bool DirectoryTree::knows(const stdfs::path& folder) const { return folders_.contains(folder.lexically_normal()); }

// Whether the subfolders of the folder were learnt.
bool DirectoryTree::scanned(const stdfs::path& folder) const {
    const auto found = folders_.find(folder.lexically_normal());

    return found != folders_.end() && found->second.scanned;
}

// Whether the folder is hidden, as the listing of the folder above it said.
bool DirectoryTree::hidden(const stdfs::path& folder) const {
    const auto found = folders_.find(folder.lexically_normal());

    return found != folders_.end() && found->second.hidden;
}

// The subfolders the tree knows of a folder, in path order: the run of the map below the folder,
// skipping the deeper ones.
std::vector<stdfs::path> DirectoryTree::children(const stdfs::path& folder) const {
    std::vector<stdfs::path> made;

    const stdfs::path here = folder.lexically_normal();

    for (auto at = folders_.upper_bound(here); at != folders_.end() && below(at->first, here); ++at)
        if (at->first.parent_path() == here) made.push_back(at->first);

    return made;
}

// The roots of the folders the tree knows: drives, shares, the system's root.
std::vector<stdfs::path> DirectoryTree::roots() const {
    std::vector<stdfs::path> made;

    for (const auto& [where, what] : folders_)
        if (rooted(where)) made.push_back(where);

    return made;
}

}
