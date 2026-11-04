#include "twa/panels.hpp"

#include <chrono>
#include <exception>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/promise.hpp"
#include "twa/programs.hpp"
#include "twa/treedialog.hpp"

#include "menus.hpp"
#include "shells.hpp"

// The directory tree of the screen, as in Midnight Commander: one tree of known folders
// (`DirectoryTree`), which every listing of a panel teaches, shown in place of a panel (Left or
// Right > Tree, `Look::tree`) or in a window of its own (Command > Directory tree). Beside a panel
// the tree follows the folder that panel stands in, and Enter sends that panel to the folder under
// the tree's cursor; in the window Enter sends the active panel there and closes it. The tree's
// keys (`Twig`) come here as `TreeEvent`s: Rescan reads the folder again on the pool, Forget takes
// it out of the tree, the navigation goes into the settings, and copying, moving, a new folder and
// deleting go through the same windows and the same queue as F5 to F8 on a panel. A new folder made
// from a tree is learnt by it at once, and its cursor goes there. The windows asking for a place
// (F5, F6, Go to) choose it in a tree of their own (`browsing`), and the windows asking for a
// program choose it in a tree that shows programs too (`browsing_program`).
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

// Where a typed place stands on the disk: the deepest folder of it that exists, and the part of it
// after that folder which does not exist yet (a new name).
struct Footing {
    stdfs::path folder;
    stdfs::path rest;
};

// Whether a folder stands at the path, or a link to one; a path that is not there, or cannot be
// looked at, is no folder.
talcite::Promise<bool> foldered(stdfs::path at) {
    return talcite::fs::entry(at)
        .then([](const talcite::fs::Entry& one) {
            return one.kind == talcite::fs::Kind::folder || (one.kind == talcite::fs::Kind::link && one.reach == talcite::fs::Kind::folder);
        })
        .recover([](const std::exception&) { return false; });
}

// The footing of a typed place, looked up folder by folder from its end. A place with a separator
// at its end means the folder before it. Nothing when not even its root is a folder (a drive that
// is not there).
talcite::Promise<Footing> footing(stdfs::path wanted) {
    if (!wanted.has_filename() && wanted.has_relative_path()) wanted = wanted.parent_path();

    stdfs::path rest;

    for (stdfs::path at = wanted; !at.empty();) {
        if (co_await foldered(at).here()) co_return Footing{at, rest};

        if (!at.has_relative_path()) break;

        rest = rest.empty() ? at.filename() : at.filename() / rest;

        stdfs::path up = at.parent_path();

        if (up == at) break;

        at = std::move(up);
    }

    co_return Footing{};
}

// Whether an entry of a listing is a program the tree offers: on Windows a file (or a link to one)
// that twa runs, .exe, .com, .bat, .cmd and .ps1; on macOS an .app bundle, or a file with an
// execute bit; elsewhere a file with an execute bit.
bool program_entry(const talcite::fs::Entry& one) {
    const bool file = one.kind == talcite::fs::Kind::file || (one.kind == talcite::fs::Kind::link && one.reach == talcite::fs::Kind::file);

#ifdef _WIN32
    const std::string extension = extension_of(one.where);

    return file && (extension == ".exe" || extension == ".com" || extension == ".bat" || extension == ".cmd" || extension == ".ps1");
#else
    constexpr auto runs = stdfs::perms::owner_exec | stdfs::perms::group_exec | stdfs::perms::others_exec;

#ifdef __APPLE__
    const bool folder = one.kind == talcite::fs::Kind::folder || (one.kind == talcite::fs::Kind::link && one.reach == talcite::fs::Kind::folder);

    if (folder && extension_of(one.where) == ".app") return true;
#endif

    return file && one.rights != stdfs::perms::unknown && (one.rights & runs) != stdfs::perms::none;
#endif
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
        case Twig::mkdir: {
            TreeView* from = view_of(what.target());

            Menus::making(*this, folder, from != nullptr ? std::static_pointer_cast<TreeView>(from->shared_from_this()) : std::shared_ptr<TreeView>{});

            return;
        }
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
    const auto view = fresh_tree();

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

// Browse... in a window asking for a place (F5, F6, Go to): the tree in a window choosing a place
// (`chosen_place`), its cursor on the deepest folder of the typed place that exists, the typed
// place counted from `base` as the window counts it. The answer is the chosen folder, and after it,
// when `keeping`, what of the typed place does not exist yet: a new name typed under F6 survives
// the choice. Nothing when the window closed without a choice. A typed place with no folder of it
// on the disk starts the tree at `base`.
talcite::Promise<std::optional<std::string>> Panels::browsing(std::string typed, std::filesystem::path base, bool keeping) {
    stdfs::path wanted = talcite::fs::from_string(typed);

    wanted.make_preferred();

    if (wanted.is_relative()) wanted = base / wanted;

    wanted = wanted.lexically_normal();

    Footing found = co_await footing(wanted).here();

    if (found.folder.empty()) found = Footing{std::move(base), {}};

    if (!keeping) found.rest.clear();

    const std::optional<stdfs::path> chosen = co_await chosen_place(found.folder, found.rest).here();

    if (!chosen) co_return std::nullopt;

    co_return talcite::fs::to_string(found.rest.empty() ? *chosen : *chosen / found.rest);
}

// The tree in a window choosing a place for what keeps `rest` after it (`choosing`), its cursor on
// `folder`. The tree has the keys, the navigation and the hidden folders of the screen's trees.
talcite::Promise<std::optional<std::filesystem::path>> Panels::chosen_place(std::filesystem::path folder, std::filesystem::path rest) {
    const auto view = fresh_tree();

    if (!folder.empty()) {
        tree_->known(folder);
        view->select(folder);
    }

    return choosing(view, std::move(rest));
}

// Browse... beside the field of a program: the tree choosing a program (`chosen_program`) starts on
// the program typed, a full path or a name found in PATH, or on the folder of it that exists; with
// nothing of it on the disk, in the folder programs are installed in (`programs_folder`). The
// answer is the program's full path, or nothing when the tree closed without a choice.
talcite::Promise<std::optional<std::string>> Panels::browsing_program(std::string typed) {
    while (!typed.empty() && typed.front() == ' ') typed.erase(typed.begin());
    while (!typed.empty() && typed.back() == ' ') typed.pop_back();

    stdfs::path start = programs_folder();
    stdfs::path given = talcite::fs::from_string(typed);

    if (!typed.empty() && !given.has_parent_path())
        given = co_await talcite::run(talcite::io(), [typed] { return searched(typed); }).here();

    given.make_preferred();

    if (given.is_absolute()) {
        const talcite::fs::Kind kind = co_await talcite::fs::kind(given).here();

        if (kind == talcite::fs::Kind::file || kind == talcite::fs::Kind::link) start = given;
        else if (const Footing found = co_await footing(given).here(); !found.folder.empty()) start = found.folder;
    }

    const std::optional<stdfs::path> chosen = co_await chosen_program(start).here();

    if (!chosen) co_return std::nullopt;

    co_return talcite::fs::to_string(*chosen);
}

// The tree in a window choosing a program (`TreeView::programs`), its cursor on `start`, a program
// or a folder. The programs of every folder the tree shows are read on the pool when it asks
// (`listed_programs`).
talcite::Promise<std::optional<std::filesystem::path>> Panels::chosen_program(std::filesystem::path start) {
    const auto view = fresh_tree();
    const std::weak_ptr<TreeView> weak = view;

    view->keep(view->on<ListingEvent>([this, weak](ListingEvent& what) {
        if (const auto kept = weak.lock()) listed_programs(kept, what.folder());

        return true;
    }));

    view->programs();

    if (!start.empty()) {
        const bool folder = co_await foldered(start).here();

        tree_->known(folder ? start : start.parent_path());
        view->select(start);
    }

    co_return co_await choosing(view, {}).here();
}

// Reads the folder on the pool for a tree choosing a program: its subfolders teach the tree, as any
// listing does, and its programs go to the tree that asked. A folder that cannot be read has none.
void Panels::listed_programs(const std::shared_ptr<TreeView>& view, std::filesystem::path folder) {
    const std::weak_ptr<TreeView> weak = view;

    tend(talcite::fs::list(folder)
             .here()
             .then([this, weak, folder](std::vector<talcite::fs::Entry> got) {
                 learnt(folder, got);

                 std::vector<DirectoryTree::Child> made;

                 for (const talcite::fs::Entry& one : got)
                     if (program_entry(one)) made.push_back(DirectoryTree::Child{one.where, one.attributes.hidden});

                 if (const auto kept = weak.lock()) kept->files(folder, made);
             })
             .recover([weak, folder](const std::exception&) {
                 if (const auto kept = weak.lock()) kept->files(folder, {});
             }),
         {});
}

// The tree in a window choosing for what keeps `rest` after it (`TreeDialog`). The promise brings
// what was chosen, or nothing when the window closed without a choice. The key bar speaks of the
// tree while it has the focus.
talcite::Promise<std::optional<std::filesystem::path>> Panels::choosing(std::shared_ptr<TreeView> view, std::filesystem::path rest) {
    const auto window = std::make_shared<TreeDialog>(view, std::move(rest));
    const std::weak_ptr<TreeDialog> weak = window;

    auto [answer, settle] = talcite::promised<std::optional<stdfs::path>>();
    const auto settling = std::make_shared<talcite::Settle<std::optional<stdfs::path>>>(std::move(settle));

    window->keep(window->on<talcite::ui::CloseEvent>([weak, settling](talcite::ui::CloseEvent&) {
        const auto one = weak.lock();

        (void)settling->value(one ? one->chosen() : std::nullopt);

        return false;
    }));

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

    place_window_ = window;

    modals_->open(window);

    view->enter();

    return std::move(answer);
}

// The tree that has the focus: the one beside a panel, the one in the window, or the one choosing a
// place; null when none.
TreeView* Panels::tree_focused() const {
    if (tree_view_->entered()) return tree_view_.get();

    for (const std::weak_ptr<TreeDialog>& each : {tree_window_, place_window_})
        if (const auto window = each.lock(); window && window->view()->entered()) return window->view().get();

    return nullptr;
}

// The window the tree stands in, the tree's own or the one choosing a place; null for the tree
// beside a panel.
TreeDialog* Panels::tree_dialog(const TreeView* view) const {
    for (const std::weak_ptr<TreeDialog>& each : {tree_window_, place_window_})
        if (const auto window = each.lock(); window && view != nullptr && window->view().get() == view) return window.get();

    return nullptr;
}

// A new tree for a window over the screen's tree of folders, with the screen's keys and its tree
// settings (`treed` keeps them in step afterwards).
std::shared_ptr<TreeView> Panels::fresh_tree() const {
    const auto made = std::make_shared<TreeView>(tree_);

    made->keys(twigs_);
    made->dynamic(settings_.get<std::string>("panel", "tree") != "static");
    made->hidden(settings_.get<bool>("panel", "hidden"));

    return made;
}

// The tree settings in every tree on the screen: the one in a panel and both tree windows, when
// open. The start, the Options window and Alt+. all go through here, so that no tree keeps an old
// setting until the next start.
void Panels::treed(const Settings& from) {
    const bool dynamic = from.get<std::string>("panel", "tree") != "static";
    const bool hidden = from.get<bool>("panel", "hidden");

    tree_view_->dynamic(dynamic);
    tree_view_->hidden(hidden);

    for (const std::weak_ptr<TreeDialog>& each : {tree_window_, place_window_}) {
        if (const auto window = each.lock()) {
            window->view()->dynamic(dynamic);
            window->view()->hidden(hidden);
        }
    }
}

// The panel beside the tree, the one the tree follows and sends: the other side's.
const std::shared_ptr<Panel>& Panels::beside_tree() const { return looks_[0] == Look::tree ? right_ : left_; }

}
