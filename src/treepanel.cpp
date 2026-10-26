#include "twa/panels.hpp"

#include <chrono>
#include <exception>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/promise.hpp"
#include "twa/treedialog.hpp"

#include "menus.hpp"

// The directory tree of the screen, as in Midnight Commander: one tree of known folders
// (`DirectoryTree`), which every listing of a panel teaches, shown in place of a panel (Left or
// Right > Tree, `Look::tree`) or in a window of its own (Command > Directory tree). Beside a panel
// the tree follows the folder that panel stands in, and Enter sends that panel to the folder under
// the tree's cursor; in the window Enter sends the active panel there and closes it. The tree's
// keys (`Twig`) come here as `TreeEvent`s: Rescan reads the folder again on the pool, Forget takes
// it out of the tree, the navigation goes into the settings, and copying, moving, a new folder and
// deleting go through the same windows and the same queue as F5 to F8 on a panel.
//
// The tree is kept between runs in tree.json beside the settings: read at birth on the pool, joined
// with what the panels taught meanwhile, and written a moment after a change, changes made in the
// meantime joining the same write.
namespace twa::ui {

namespace {

namespace stdfs = std::filesystem;

// The tree view an event came from: the nearest one up from where it was triggered.
TreeView* view_of(talcite::ui::Handler* from) {
    for (talcite::ui::Handler* at = from; at != nullptr; at = at->parent())
        if (auto* found = dynamic_cast<TreeView*>(at)) return found;

    return nullptr;
}

// A folder as the entry the windows of F5 to F8 speak about.
talcite::fs::Entry folder_entry(const stdfs::path& folder) {
    talcite::fs::Entry made;

    made.where = folder;
    made.kind = talcite::fs::Kind::folder;
    made.reach = talcite::fs::Kind::folder;

    return made;
}

}

// The folders of a listing teach the tree the subfolders of the folder listed: folders, and links
// that lead to folders, each hidden or not as the listing says. A tree beside a panel follows the
// panel that listed.
void Panels::learnt(const std::filesystem::path& where, const std::vector<talcite::fs::Entry>& entries) {
    std::vector<DirectoryTree::Child> made;

    for (const talcite::fs::Entry& one : entries)
        if (one.kind == talcite::fs::Kind::folder || (one.kind == talcite::fs::Kind::link && one.reach == talcite::fs::Kind::folder))
            made.push_back(DirectoryTree::Child{one.where, one.attributes.hidden});

    const std::uint64_t was = tree_->version();

    tree_->learnt(where, made);

    if (tree_->version() != was) tree_saved();
}

// Rescan of a folder of the tree, on the pool (`rescanning`), as a chore of the screen.
void Panels::rescanned(std::filesystem::path folder) { tend(rescanning(std::move(folder)), {}); }

// Reads the folder and teaches the tree what is in it; a folder that is gone leaves the tree with
// everything below it, while one that only cannot be read (no rights, a share asleep) stays as the
// tree knew it.
talcite::Promise<void> Panels::rescanning(std::filesystem::path folder) {
    try {
        const std::vector<talcite::fs::Entry> got = co_await talcite::fs::list(folder).here();

        learnt(folder, got);

        co_return;
    } catch (const talcite::Cancelled&) {
        throw;
    } catch (const std::exception&) {
    }

    const bool there = co_await talcite::fs::exists(folder).here();

    if (!there) forgotten(folder);
}

// Forget: the folder leaves the tree with everything below it; a rescan of the folder above brings
// it back.
void Panels::forgotten(const std::filesystem::path& folder) {
    const std::uint64_t was = tree_->version();

    tree_->forgot(folder);

    if (tree_->version() != was) tree_saved();
}

// The file the tree is kept in between runs: the tree of the last run is read on the pool and joins
// what the panels have taught meanwhile (`tree_arrived`).
void Panels::tree_at(std::filesystem::path file) {
    tree_file_ = std::move(file);
    tree_recalled_ = false;

    tree_recalling_.emplace(talcite::run(talcite::io(), [file = tree_file_, json = codecs::json()] { return DirectoryTree::recalled(file, json); })
                                .here()
                                .then([this](DirectoryTree got) {
                                    tree_->merged(got);
                                    tree_arrived();
                                })
                                .recover([this](const std::exception&) { tree_arrived(); }));
}

// The tree of the last run has arrived, or could not be read. With nothing changed meanwhile the
// file holds what the tree holds now; a change made before it arrived is written now, together
// with what came from the file.
void Panels::tree_arrived() {
    tree_recalled_ = true;

    if (!tree_owed_) {
        tree_written_ = tree_->version();

        return;
    }

    tree_owed_ = false;

    tree_saved();
}

// A change of the tree is written a second later, together with the changes that come meanwhile.
// Until the file has been read, nothing is written, so that the tree of the last run is not lost:
// the write waits for the reading (`tree_owed_`), also when the file is not even known yet.
void Panels::tree_saved() {
    if (!tree_recalled_) {
        tree_owed_ = true;

        return;
    }

    if (tree_due_) return;

    tree_due_ = true;

    tend(talcite::later(std::chrono::seconds{1})
             .here()
             .then([this] {
                 tree_due_ = false;

                 return tree_kept();
             })
             .recover([](const std::exception&) {}),
         {});
}

// Writes the tree when it changed since the last write; nothing before the file has been read.
talcite::Promise<void> Panels::tree_kept() {
    if (!tree_recalled_ || tree_file_.empty() || tree_->version() == tree_written_) return talcite::ready();

    tree_written_ = tree_->version();

    return tree_->kept(tree_file_, codecs::json());
}

// What a tree's key asked for, with the folder under its cursor.
void Panels::treed(const TreeEvent& what) {
    const stdfs::path& folder = what.folder();

    switch (what.act()) {
        case Twig::rescan: rescanned(folder); return;
        case Twig::forget: forgotten(folder); return;
        case Twig::navigate: {
            TreeView* from = view_of(what.target());
            const bool dynamic = from != nullptr ? from->dynamic() : !tree_view_->dynamic();

            tree_view_->dynamic(dynamic);

            if (const auto window = tree_window_.lock()) window->view()->dynamic(dynamic);

            settings_.set("panel", "tree", std::string{dynamic ? "dynamic" : "static"});
            Menus::stored(*this);
            Menus::labelled(*this);
            Menus::governed(*this);

            return;
        }
        case Twig::copy:
        case Twig::move: {
            const talcite::fs::Entry entry = folder_entry(folder);
            const Batch::Action action = what.act() == Twig::copy ? Batch::Action::copy : Batch::Action::move;

            Menus::carrying(*this, action, {&entry}, folder.parent_path(), active_->where());

            return;
        }
        case Twig::mkdir: Menus::making(*this, folder); return;
        case Twig::erase: {
            const talcite::fs::Entry entry = folder_entry(folder);

            Menus::erasing(*this, {&entry}, true);

            return;
        }
        case Twig::search: return;
    }
}

// Command > Directory tree: the tree in a window, on the active panel's folder. Enter sends the
// active panel to the folder under the cursor and closes the window.
void Panels::open_tree() {
    const auto view = std::make_shared<TreeView>(tree_);

    view->keys(twigs_);
    view->dynamic(settings_.get<std::string>("panel", "tree") != "static");
    view->hidden(settings_.get<bool>("panel", "hidden"));

    if (!active_->computer() && !active_->where().empty()) {
        tree_->known(active_->where());
        view->select(active_->where());
    }

    const auto window = std::make_shared<TreeDialog>(view);
    const std::weak_ptr<TreeDialog> weak = window;

    window->keep(view->on<FolderEvent>([this, weak](FolderEvent& what) {
        visit(active_, what.folder());

        if (const auto kept = weak.lock()) kept->close();

        return true;
    }));

    // The key bar speaks of the tree while it has the focus, and of the panels again after.
    window->keep(view->body()->on<talcite::ui::FocusEvent>([this](talcite::ui::FocusEvent&) {
        Menus::labelled(*this);
        Menus::governed(*this);

        return false;
    }));

    window->keep(view->body()->on<talcite::ui::UnfocusEvent>([this](talcite::ui::UnfocusEvent&) {
        Menus::labelled(*this);
        Menus::governed(*this);

        return false;
    }));

    tree_window_ = window;

    modals_->open(window);

    view->enter();
}

// The tree that has the focus: the one beside a panel or the one in the window; null when neither.
TreeView* Panels::tree_focused() const {
    if (tree_view_->entered()) return tree_view_.get();

    if (const auto window = tree_window_.lock(); window && window->view()->entered()) return window->view().get();

    return nullptr;
}

// The panel beside the tree, the one the tree follows and sends: the other side's.
const std::shared_ptr<Panel>& Panels::beside_tree() const { return looks_[0] == Look::tree ? right_ : left_; }

}
