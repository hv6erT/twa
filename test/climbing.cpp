#include "twa/directorytree.hpp"

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/keybar.hpp"
#include "talcite/keybaritem.hpp"
#include "talcite/loop.hpp"
#include "talcite/menu.hpp"
#include "talcite/menubar.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/modal.hpp"
#include "talcite/root.hpp"
#include "talcite/snapshot.hpp"
#include "twa/codecs.hpp"
#include "twa/help.hpp"
#include "twa/panel.hpp"
#include "twa/panels.hpp"
#include "twa/preferences.hpp"
#include "twa/settings.hpp"
#include "twa/treedialog.hpp"
#include "twa/treeview.hpp"

#include "prompts.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// The directory tree as in Midnight Commander: what the tree knows (folders seen, the folders above
// them, subfolders taught by listings, Forget), how it is kept between runs, the figure in its two
// navigations with its keys, its search and its mouse, and the tree on the screen: in place of a
// panel, following the panel beside it and sending it, and in a window of its own from the Command
// menu.
namespace {

namespace stdfs = std::filesystem;

using twa::DirectoryTree;
using twa::ui::Look;
using twa::ui::Twig;

constexpr talcite::ui::Mods ctrl{.ctrl = true};

// The subfolders of a listing, none of them hidden unless named in `hidden`.
std::vector<DirectoryTree::Child> children_of(const stdfs::path& folder, const std::vector<std::string>& names,
                                              const std::vector<std::string>& hidden = {}) {
    std::vector<DirectoryTree::Child> made;

    for (const std::string& name : names) {
        bool unseen = false;

        for (const std::string& one : hidden)
            if (one == name) unseen = true;

        made.push_back(DirectoryTree::Child{folder / talcite::fs::from_string(name), unseen});
    }

    return made;
}

// A tree of the folder: a, b and c below it (c hidden), x and y below a; b was read and is empty.
std::shared_ptr<DirectoryTree> planted(const stdfs::path& base) {
    const auto made = std::make_shared<DirectoryTree>();

    made->learnt(base, children_of(base, {"a", "b", "c"}, {"c"}));
    made->learnt(base / "a", children_of(base / "a", {"x", "y"}));
    made->learnt(base / "b", {});

    return made;
}

// A tree view on its own screen, with the focus in it.
std::shared_ptr<twa::ui::TreeView> viewed(talcite::ui::Root& top, const std::shared_ptr<DirectoryTree>& tree) {
    const auto made = std::make_shared<twa::ui::TreeView>(tree);

    top.children().add(made);
    made->enter();

    return made;
}

// The folders from `base` on: the tail of what the figure shows, so that a trial does not depend on
// the folders above the temporary folder.
std::vector<stdfs::path> below_of(const std::vector<stdfs::path>& shown, const stdfs::path& base) {
    std::vector<stdfs::path> made;
    bool on = false;

    for (const stdfs::path& one : shown) {
        if (one == base) on = true;

        if (on) made.push_back(one);
    }

    return made;
}

// A folder with two subfolders, `inny` holding one more; and a file, which the tree does not take.
stdfs::path laid(std::string_view name) {
    const stdfs::path base = nooked(name);

    stdfs::create_directories(base / "kat");
    stdfs::create_directories(base / "inny" / talcite::fs::from_string("głęboki"));
    std::ofstream{base / "plik.txt", std::ios::binary} << "treść\n";

    return base;
}

// Waits until the panel stands in this folder and has listed its entries.
bool stood(talcite::Loop& loop, const twa::ui::Panel& one, const stdfs::path& where) {
    return awaited(loop, [&one, &where] { return !one.computer() && one.where() == where && !one.entries().empty() && !one.shelving(); });
}

// The Directory tree item of the Command menu.
talcite::ui::MenuItem* tree_item(twa::ui::Panels& one) {
    const talcite::ui::Menu& commands = *one.menubar()->menus()[2];

    return dynamic_cast<talcite::ui::MenuItem*>(commands.children()[1].get());
}

}

// --- What the tree knows -------------------------------------------------------------------------

// A folder seen brings every folder above it, none of them read; a listing teaches the subfolders,
// with their hiding, and keeps what was known below those that stay; a listing without a subfolder
// takes it out with everything below it; Forget takes a folder out with its subtree, the folders
// above staying. What changes nothing makes no new version.
TRIAL("Tree: a folder seen brings those above it, a listing teaches the subfolders, Forget takes a subtree") {
    const stdfs::path base = nooked("twa-drzewo-wie");

    DirectoryTree tree;

    tree.known(base / "a" / "deep");

    OUGHT(tree.knows(base));
    OUGHT(tree.knows(base / "a"));
    OUGHT(tree.knows(base.root_path()));
    OUGHT(!tree.scanned(base));
    SAME(tree.roots(), std::vector<stdfs::path>{base.root_path()});

    tree.learnt(base, children_of(base, {"a", "c"}, {"c"}));

    OUGHT(tree.scanned(base));
    OUGHT(!tree.scanned(base / "a"));
    OUGHT(tree.hidden(base / "c"));
    OUGHT(!tree.hidden(base / "a"));
    OUGHT(tree.knows(base / "a" / "deep"));
    SAME(tree.children(base), (std::vector<stdfs::path>{base / "a", base / "c"}));

    const std::uint64_t was = tree.version();

    tree.learnt(base, children_of(base, {"a", "c"}, {"c"}));
    tree.known(base / "a");

    SAME(tree.version(), was);

    // c is no longer hidden, a is gone with what was below it.
    tree.learnt(base, children_of(base, {"c"}));

    OUGHT(tree.version() != was);
    OUGHT(!tree.knows(base / "a"));
    OUGHT(!tree.knows(base / "a" / "deep"));
    OUGHT(!tree.hidden(base / "c"));

    tree.learnt(base / "c", children_of(base / "c", {"d"}));
    tree.forgot(base);

    OUGHT(!tree.knows(base));
    OUGHT(!tree.knows(base / "c" / "d"));
    OUGHT(tree.knows(base.parent_path()));

    // A relative path or an empty one teaches nothing.
    const std::size_t many = tree.size();

    tree.known(stdfs::path{"relative"});
    tree.learnt(stdfs::path{}, children_of(base, {"x"}));

    SAME(tree.size(), many);
}

// The children of a folder are its own: a folder whose name starts like another's does not get
// mixed into it, and Forget does not take it along.
TRIAL("Tree: the children of a folder are its own, not those of a folder whose name starts the same") {
    const stdfs::path base = nooked("twa-drzewo-dzieci");

    DirectoryTree tree;

    tree.learnt(base, children_of(base, {"a", "a b", "ab"}));
    tree.learnt(base / "a", children_of(base / "a", {"x"}));
    tree.learnt(base / "ab", children_of(base / "ab", {"y"}));

    SAME(tree.children(base / "a"), std::vector<stdfs::path>{base / "a" / "x"});
    SAME(tree.children(base / "ab"), std::vector<stdfs::path>{base / "ab" / "y"});

    tree.forgot(base / "a");

    OUGHT(tree.knows(base / "a b"));
    OUGHT(tree.knows(base / "ab" / "y"));
}

// A folder is the same folder however its path is written: with a separator at the end, with a
// doubled one, with `.` and `..` in it.
TRIAL("Tree: a folder is the same however its path is written") {
    const stdfs::path base = nooked("twa-drzewo-ksztalt");

    DirectoryTree tree;

    tree.learnt(base, children_of(base, {"a"}));

    const std::string text = talcite::fs::to_string(base / "a");
    const std::string separator = talcite::fs::to_string(stdfs::path{"x"} / "y").substr(1, 1);

    OUGHT(tree.knows(talcite::fs::from_string(text + separator)));
    OUGHT(tree.knows(talcite::fs::from_string(talcite::fs::to_string(base) + separator + separator + "a")));
    OUGHT(tree.knows(base / "." / "a"));
    OUGHT(tree.knows(base / "a" / "b" / ".."));
    OUGHT(tree.scanned(talcite::fs::from_string(talcite::fs::to_string(base) + separator)));

    tree.learnt(talcite::fs::from_string(text + separator), children_of(base / "a", {"x"}));

    SAME(tree.children(base / "a"), std::vector<stdfs::path>{base / "a" / "x"});
    SAME(tree.children(base), std::vector<stdfs::path>{base / "a"});
}

// The tree goes into a file and comes back from it with what was scanned and what is hidden; a
// tree read later joins what was learnt meanwhile, which wins. A file that is missing or broken is
// an empty tree.
TRIAL("Tree: kept in a file and recalled, joined with what was learnt meanwhile") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-drzewo-plik");
    const stdfs::path file = base / "tree.json";

    const std::shared_ptr<DirectoryTree> tree = planted(base / "x");

    SAME(outcome(loop, tree->kept(file, twa::codecs::json())), std::string{});

    DirectoryTree back = DirectoryTree::recalled(file, twa::codecs::json());

    SAME(back.size(), tree->size());
    OUGHT(back.scanned(base / "x" / "a"));
    OUGHT(back.scanned(base / "x" / "b"));
    OUGHT(!back.scanned(base / "x" / "a" / "y"));
    OUGHT(back.hidden(base / "x" / "c"));
    SAME(back.children(base / "x" / "a"), (std::vector<stdfs::path>{base / "x" / "a" / "x", base / "x" / "a" / "y"}));

    DirectoryTree fresh;

    fresh.learnt(base / "x", children_of(base / "x", {"c", "d"}));
    fresh.merged(back);

    OUGHT(!fresh.hidden(base / "x" / "c"));
    OUGHT(fresh.knows(base / "x" / "d"));
    OUGHT(fresh.knows(base / "x" / "a" / "y"));

    SAME(DirectoryTree::recalled(base / "none.json", twa::codecs::json()).size(), std::size_t{0});

    std::ofstream{base / "broken.json", std::ios::binary} << "{ not json";

    SAME(DirectoryTree::recalled(base / "broken.json", twa::codecs::json()).size(), std::size_t{0});
}

// --- The figure ----------------------------------------------------------------------------------

// The dynamic navigation: the folder above the cursor's, those beside it, and below the cursor's
// its own. Up and Down walk among the folders beside, Left goes up, Right down. Hidden folders do
// not stand unless shown, the cursor's own always.
TRIAL("Tree: the dynamic figure, Up and Down beside, Left up, Right down, hidden ones left out") {
    talcite::ui::Root top;

    const stdfs::path base = nooked("twa-drzewo-dynamiczne");
    const std::shared_ptr<DirectoryTree> tree = planted(base);
    const std::shared_ptr<twa::ui::TreeView> view = viewed(top, tree);

    view->select(base / "a");

    SAME(view->shown(), (std::vector<stdfs::path>{base, base / "a", base / "a" / "x", base / "a" / "y", base / "b"}));

    const talcite::Snapshot drawn = top.render({{0, 0}, {60, 12}});

    OUGHT(anywhere(drawn, talcite::fs::to_string(base)));
    OUGHT(anywhere(drawn, "├─a"));
    OUGHT(anywhere(drawn, "│ ├─x"));
    OUGHT(anywhere(drawn, "│ └─y"));
    OUGHT(anywhere(drawn, "└─b"));
    OUGHT(anywhere(drawn, "Tree"));

    // Down skips the folders below the cursor's: they are not walked.
    OUGHT(pressed(top, talcite::ui::Code::down));
    SAME(view->selected(), base / "b");
    SAME(view->shown(), (std::vector<stdfs::path>{base, base / "a", base / "b"}));

    OUGHT(pressed(top, talcite::ui::Code::up));
    SAME(view->selected(), base / "a");

    OUGHT(pressed(top, talcite::ui::Code::right));
    SAME(view->selected(), base / "a" / "x");
    SAME(view->shown(), (std::vector<stdfs::path>{base / "a", base / "a" / "x", base / "a" / "y"}));

    OUGHT(pressed(top, talcite::ui::Code::left));
    OUGHT(pressed(top, talcite::ui::Code::left));
    SAME(view->selected(), base);

    view->hidden(true);
    view->select(base / "b");

    SAME(view->shown(), (std::vector<stdfs::path>{base, base / "a", base / "b", base / "c"}));

    view->hidden(false);
    view->select(base / "c");

    SAME(view->shown(), (std::vector<stdfs::path>{base, base / "a", base / "b", base / "c"}));
}

// A tree choosing a program asks for the programs of the cursor's folder and of the one above it,
// once each, and shows those it is given after the subfolders, without the stroke of a folder; a
// subfolder given as a program (an .app bundle) stands as a program only. Down walks onto a
// program, Right on it goes nowhere, Enter announces it, and Enter on a folder goes into it. Rescan
// on a program reads its folder again, and the search finds programs too.
TRIAL("Tree: choosing a program, the programs of a folder stand as leaves after its subfolders") {
    talcite::ui::Root top;

    const stdfs::path base = nooked("twa-drzewo-programy");
    const std::shared_ptr<DirectoryTree> tree = planted(base);
    const std::shared_ptr<twa::ui::TreeView> view = viewed(top, tree);

    std::vector<stdfs::path> asked;
    std::vector<stdfs::path> taken;
    std::vector<stdfs::path> went;
    std::vector<stdfs::path> acts;

    const talcite::ui::Hook listing = view->on<twa::ui::ListingEvent>([&asked](twa::ui::ListingEvent& what) {
        asked.push_back(what.folder());

        return true;
    });
    const talcite::ui::Hook filed = view->on<twa::ui::FileEvent>([&taken](twa::ui::FileEvent& what) {
        taken.push_back(what.file());

        return true;
    });
    const talcite::ui::Hook foldered = view->on<twa::ui::FolderEvent>([&went](twa::ui::FolderEvent& what) {
        went.push_back(what.folder());

        return true;
    });
    const talcite::ui::Hook acted = view->on<twa::ui::TreeEvent>([&acts](twa::ui::TreeEvent& what) {
        if (what.act() == twa::ui::Twig::rescan) acts.push_back(what.folder());

        return true;
    });

    view->programs();
    view->select(base / "a");
    view->select(base / "a");

    SAME(asked, (std::vector<stdfs::path>{base / "a", base}));
    OUGHT(view->filing());
    OUGHT(anywhere(top.render({{0, 0}, {60, 12}}), "Choose a program"));

    view->files(base, {{base / "b", false}, {base / "prog", false}, {base / "ukryty", true}});

    SAME(view->shown(), (std::vector<stdfs::path>{base, base / "a", base / "a" / "x", base / "a" / "y", base / "b", base / "prog"}));

    const talcite::Snapshot drawn = top.render({{0, 0}, {60, 12}});

    OUGHT(anywhere(drawn, "├ b"));
    OUGHT(anywhere(drawn, "└ prog"));
    OUGHT(!anywhere(drawn, "─b"));

    // Down onto a program; Right goes nowhere from it and asks for nothing.
    OUGHT(pressed(top, talcite::ui::Code::down));
    SAME(view->file(), std::optional<stdfs::path>{base / "b"});
    OUGHT(pressed(top, talcite::ui::Code::down));
    SAME(view->file(), std::optional<stdfs::path>{base / "prog"});

    const std::size_t before = asked.size();

    OUGHT(pressed(top, talcite::ui::Code::right));
    SAME(view->selected(), base / "prog");
    SAME(asked.size(), before);

    OUGHT(pressed(top, talcite::ui::Code::enter));
    SAME(taken, (std::vector<stdfs::path>{base / "prog"}));

    // Rescan on a program reads its folder, and asks for its programs again.
    view->acted(twa::ui::Twig::rescan);

    SAME(acts, (std::vector<stdfs::path>{base}));
    SAME(asked.back(), base);
    OUGHT(!view->file().has_value());

    view->files(base, {{base / "b", false}, {base / "prog", false}});

    // The search finds a program.
    view->select(base / "a");
    view->acted(twa::ui::Twig::search);
    typed(top, "pr");

    SAME(view->selected(), base / "prog");

    OUGHT(pressed(top, talcite::ui::Code::escape));

    // Enter on a folder goes into it and announces nothing.
    view->select(base / "a");

    OUGHT(pressed(top, talcite::ui::Code::enter));
    SAME(view->selected(), base / "a" / "x");
    OUGHT(went.empty());

    // Right on a folder read long ago whose programs have not come yet waits for them, also while
    // the figure is drawn meanwhile, and then goes down onto the first.
    view->files(base, {{base / "prog", false}});
    view->select(base / "b");

    OUGHT(pressed(top, talcite::ui::Code::right));
    SAME(view->selected(), base / "b");

    (void)view->shown();

    view->files(base / "b", {{base / "b" / "p", false}});

    SAME(view->selected(), base / "b" / "p");
}

// The static navigation: every known folder, Up and Down through them all, Home and End at the
// ends; Left and Right are not the tree's then.
TRIAL("Tree: the static figure shows every known folder and walks through them all") {
    talcite::ui::Root top;

    const stdfs::path base = nooked("twa-drzewo-statyczne");
    const std::shared_ptr<DirectoryTree> tree = planted(base);
    const std::shared_ptr<twa::ui::TreeView> view = viewed(top, tree);

    view->dynamic(false);
    view->select(base / "a");

    const std::vector<stdfs::path> all = view->shown();

    SAME(all.front(), base.root_path());
    SAME(below_of(all, base), (std::vector<stdfs::path>{base, base / "a", base / "a" / "x", base / "a" / "y", base / "b"}));

    OUGHT(pressed(top, talcite::ui::Code::down));
    SAME(view->selected(), base / "a" / "x");

    OUGHT(pressed(top, talcite::ui::Code::end));
    SAME(view->selected(), all.back());

    OUGHT(pressed(top, talcite::ui::Code::home));
    SAME(view->selected(), base.root_path());

    OUGHT(!pressed(top, talcite::ui::Code::right));
    SAME(view->selected(), base.root_path());
}

// The figure follows the tree: a folder that comes stands in it, one forgotten leaves it, one that
// becomes hidden leaves it, in both navigations, and the cursor stays where it was.
TRIAL("Tree: the figure follows the changes of the tree in both navigations") {
    talcite::ui::Root top;

    const stdfs::path base = nooked("twa-drzewo-zmiany");
    const std::shared_ptr<DirectoryTree> tree = planted(base);
    const std::shared_ptr<twa::ui::TreeView> view = viewed(top, tree);

    for (const bool dynamic : {true, false}) {
        view->dynamic(dynamic);
        view->select(base / "a");

        (void)top.render({{0, 0}, {60, 12}});

        tree->learnt(base / "a", children_of(base / "a", {"w", "x", "y"}));

        std::vector<stdfs::path> shown = below_of(view->shown(), base);

        SAME(shown, (std::vector<stdfs::path>{base, base / "a", base / "a" / "w", base / "a" / "x", base / "a" / "y", base / "b"}));

        OUGHT(pressed(top, talcite::ui::Code::down));
        SAME(view->selected(), dynamic ? base / "b" : base / "a" / "w");

        tree->learnt(base, children_of(base, {"a", "b"}, {"a"}));

        shown = below_of(view->shown(), base);

        const std::vector<stdfs::path> expected =
            dynamic ? std::vector<stdfs::path>{base, base / "b"}
                    : std::vector<stdfs::path>{base, base / "a", base / "a" / "w", base / "a" / "x", base / "a" / "y", base / "b"};

        SAME(shown, expected);

        tree->forgot(base / "b");

        OUGHT(!anywhere(top.render({{0, 0}, {60, 12}}), "\u2500b"));

        // Back as it was for the other navigation.
        tree->learnt(base, children_of(base, {"a", "b", "c"}, {"c"}));
        tree->learnt(base / "a", children_of(base / "a", {"x", "y"}));
    }
}

// Names in the order of the language, numbers by their value: a2 before a10.
TRIAL("Tree: the folders stand in the order of their names, numbers by value") {
    talcite::ui::Root top;

    const stdfs::path base = nooked("twa-drzewo-porzadek");
    const auto tree = std::make_shared<DirectoryTree>();

    tree->learnt(base, children_of(base, {"a10", "B", "a2"}));

    const std::shared_ptr<twa::ui::TreeView> view = viewed(top, tree);

    view->select(base / "a2");

    SAME(view->shown(), (std::vector<stdfs::path>{base, base / "a2", base / "a10", base / "B"}));
}

// Right on a folder never read asks for its rescan and goes down into it once its subfolders came;
// a folder that leaves the tree under the cursor gives it to the nearest folder above.
TRIAL("Tree: Right on a folder never read rescans it and goes down, a folder gone gives the cursor up") {
    talcite::ui::Root top;

    const stdfs::path base = nooked("twa-drzewo-zejscie");
    const std::shared_ptr<DirectoryTree> tree = planted(base);
    const std::shared_ptr<twa::ui::TreeView> view = viewed(top, tree);

    std::vector<stdfs::path> asked;

    const talcite::ui::Hook heard = view->on<twa::ui::TreeEvent>([&asked](twa::ui::TreeEvent& what) {
        if (what.act() == Twig::rescan) asked.push_back(what.folder());

        return true;
    });

    view->select(base / "a" / "y");

    OUGHT(pressed(top, talcite::ui::Code::right));
    SAME(asked, std::vector<stdfs::path>{base / "a" / "y"});
    SAME(view->selected(), base / "a" / "y");

    tree->learnt(base / "a" / "y", children_of(base / "a" / "y", {"z"}));

    SAME(view->selected(), base / "a" / "y" / "z");

    // A folder read and empty is not rescanned by Right.
    view->select(base / "b");

    OUGHT(pressed(top, talcite::ui::Code::right));
    SAME(asked.size(), std::size_t{1});

    view->select(base / "a" / "y" / "z");
    tree->forgot(base / "a");

    SAME(view->selected(), base);
}

// The keys of the tree as in MC: Enter announces the folder, F2 Rescan, F3 Forget, F4 switches the
// navigation, F5 to F8 copy, move, make a folder and delete, each announced with the folder under
// the cursor. Ctrl+S searches: the letters jump to the next folder whose name begins with them,
// Ctrl+S again to the one after, Backspace takes a letter back, Esc ends the search.
TRIAL("Tree: Enter and the keys of MC announce the folder, Ctrl+S searches by name") {
    talcite::ui::Root top;

    const stdfs::path base = nooked("twa-drzewo-klawisze");
    const auto tree = std::make_shared<DirectoryTree>();

    tree->learnt(base, children_of(base, {"alfa", "beta", "bez"}));

    const std::shared_ptr<twa::ui::TreeView> view = viewed(top, tree);

    std::optional<stdfs::path> entered;
    std::vector<Twig> acts;

    const talcite::ui::Hook went = view->on<twa::ui::FolderEvent>([&entered](twa::ui::FolderEvent& what) {
        entered = what.folder();

        return true;
    });

    const talcite::ui::Hook did = view->on<twa::ui::TreeEvent>([&acts, &base](twa::ui::TreeEvent& what) {
        if (what.act() != Twig::navigate) SAME(what.folder(), base / "alfa");

        acts.push_back(what.act());

        return true;
    });

    view->select(base / "alfa");

    OUGHT(pressed(top, talcite::ui::Code::enter));
    SAME(entered, std::optional<stdfs::path>{base / "alfa"});

    for (const talcite::ui::Code key : {talcite::ui::Code::f2, talcite::ui::Code::f3, talcite::ui::Code::f5, talcite::ui::Code::f6,
                                        talcite::ui::Code::f7, talcite::ui::Code::f8})
        OUGHT(pressed(top, key));

    SAME(acts, (std::vector<Twig>{Twig::rescan, Twig::forget, Twig::copy, Twig::move, Twig::mkdir, Twig::erase}));

    OUGHT(view->dynamic());
    OUGHT(pressed(top, talcite::ui::Code::f4));
    OUGHT(!view->dynamic());
    SAME(acts.back(), Twig::navigate);

    OUGHT(pressed(top, U's', ctrl));
    OUGHT(view->searching());

    OUGHT(pressed(top, U'B'));
    SAME(view->selected(), base / "beta");
    OUGHT(anywhere(top.render({{0, 0}, {60, 12}}), "Search: B"));

    OUGHT(pressed(top, U'e'));
    OUGHT(pressed(top, U'z'));
    SAME(view->selected(), base / "bez");

    OUGHT(pressed(top, talcite::ui::Code::backspace));
    SAME(view->sought(), std::string{"Be"});

    OUGHT(pressed(top, U's', ctrl));
    SAME(view->selected(), base / "beta");

    OUGHT(pressed(top, talcite::ui::Code::escape));
    OUGHT(!view->searching());
    OUGHT(anywhere(top.render({{0, 0}, {60, 12}}), talcite::fs::to_string(base / "beta")));
}

// A click puts the cursor on the folder, a double click is Enter there.
TRIAL("Tree: a click chooses the folder, a double click enters it") {
    talcite::ui::Root top;

    const stdfs::path base = nooked("twa-drzewo-mysz");
    const std::shared_ptr<DirectoryTree> tree = planted(base);
    const std::shared_ptr<twa::ui::TreeView> view = viewed(top, tree);

    std::optional<stdfs::path> entered;

    const talcite::ui::Hook went = view->on<twa::ui::FolderEvent>([&entered](twa::ui::FolderEvent& what) {
        entered = what.folder();

        return true;
    });

    view->select(base / "a");

    const talcite::Snapshot drawn = top.render({{0, 0}, {60, 12}});

    // The frame's top line, then the folder above, a, x, y and b.
    OUGHT(read(drawn, 5).find('b') != std::string::npos);

    talcite::ui::ClickEvent click{{4, 5}, talcite::ui::Mouse::left};

    OUGHT(top.dispatch(click));
    SAME(view->selected(), base / "b");

    (void)top.render({{0, 0}, {60, 12}});

    talcite::ui::DoubleClickEvent twice{{4, 2}, talcite::ui::Mouse::left};

    OUGHT(top.dispatch(twice));
    SAME(entered, std::optional<stdfs::path>{base / "a"});

}

// The wheel moves the cursor a row a step through the figure as it stands: into the subfolders
// under the cursor, past them to the next folder, up to the folder above, without the figure
// opening the folder it stops on. The next key builds the figure around the cursor again, and the
// arrows walk from there; so does a click.
TRIAL("Tree: the wheel moves the cursor through the rows without opening a folder") {
    talcite::ui::Root top;

    const stdfs::path base = nooked("twa-drzewo-kolko");
    const std::shared_ptr<DirectoryTree> tree = planted(base);
    const std::shared_ptr<twa::ui::TreeView> view = viewed(top, tree);

    tree->learnt(base / "a" / "x", children_of(base / "a" / "x", {"deep"}));

    view->select(base / "a");

    const std::vector<stdfs::path> figure{base, base / "a", base / "a" / "x", base / "a" / "y", base / "b"};

    SAME(view->shown(), figure);

    (void)top.render({{0, 0}, {60, 12}});

    talcite::ui::WheelEvent down{{4, 3}, -1};
    talcite::ui::WheelEvent up{{4, 3}, 1};

    OUGHT(top.dispatch(down));
    SAME(view->selected(), base / "a" / "x");
    SAME(view->shown(), figure);

    OUGHT(top.dispatch(down));
    OUGHT(top.dispatch(down));
    SAME(view->selected(), base / "b");
    SAME(view->shown(), figure);

    // At the end the wheel stays the tree's and the cursor stays.
    OUGHT(top.dispatch(down));
    SAME(view->selected(), base / "b");

    for (int step = 0; step < 4; ++step) OUGHT(top.dispatch(up));

    SAME(view->selected(), base);
    SAME(view->shown(), figure);
    OUGHT(anywhere(top.render({{0, 0}, {60, 12}}), talcite::fs::to_string(base)));

    // Two steps at once go two rows.
    talcite::ui::WheelEvent further{{4, 3}, -2};

    OUGHT(top.dispatch(further));
    SAME(view->selected(), base / "a" / "x");

    // A key builds the figure around the cursor: x opens, and Down walks to y beside it.
    OUGHT(pressed(top, talcite::ui::Code::down));
    SAME(view->selected(), base / "a" / "y");
    SAME(view->shown(), (std::vector<stdfs::path>{base / "a", base / "a" / "x", base / "a" / "y"}));

    // A click after the wheel builds the figure around the folder clicked.
    OUGHT(top.dispatch(up));
    SAME(view->selected(), base / "a" / "x");

    const talcite::Snapshot drawn = top.render({{0, 0}, {60, 12}});

    int row = -1;

    for (int y = 0; y < drawn.size().high; ++y)
        if (read(drawn, y).find("\u2500y") != std::string::npos) row = y;

    OUGHT(row > 0);

    talcite::ui::ClickEvent click{{6, row}, talcite::ui::Mouse::left};

    OUGHT(top.dispatch(click));
    SAME(view->selected(), base / "a" / "y");
    SAME(view->shown(), (std::vector<stdfs::path>{base / "a", base / "a" / "x", base / "a" / "y"}));
}

// --- The tree on the screen ----------------------------------------------------------------------

// Left > Tree: the tree stands on the left and takes the focus, the right panel staying the active
// one; it follows the folder that panel stands in, which taught it its subfolders, and Enter sends
// the panel to the folder under the cursor. The key bar speaks of the tree; Tab goes to the panel
// and back. F2 reads a folder again, F4 switches the navigation into the settings, F3 forgets,
// F1 opens the chapter on the tree.
TRIAL("Tree: Left > Tree follows the right panel, Enter sends it, the keys of the tree work") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path base = laid("twa-drzewo-panel");

    twa::ui::Panels one{settings};

    one.visit(one.right(), base);

    OUGHT(stood(loop, *one.right(), base));
    SAME(one.directories().children(base), (std::vector<stdfs::path>{base / "inny", base / "kat"}));

    one.look(0, Look::tree);

    OUGHT(one.look(0) == Look::tree);
    OUGHT(one.tree()->entered());
    OUGHT(one.active() == one.right());
    SAME(one.tree()->selected(), base);

    const talcite::Snapshot shown = one.render({{0, 0}, {80, 24}});

    OUGHT(anywhere(shown, "Rescan"));
    OUGHT(anywhere(shown, "Forget"));
    OUGHT(anywhere(shown, "Static"));

    // Right goes down to inny, Enter sends the panel there.
    OUGHT(pressed(one, talcite::ui::Code::right));
    SAME(one.tree()->selected(), base / "inny");

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(stood(loop, *one.right(), base / "inny"));
    SAME(one.tree()->selected(), base / "inny");
    OUGHT(one.tree()->entered());

    OUGHT(pressed(one, talcite::ui::Code::tab));
    OUGHT(!one.tree()->entered());
    OUGHT(pressed(one, talcite::ui::Code::tab));
    OUGHT(one.tree()->entered());

    // A folder made on the disk comes with F2.
    stdfs::create_directories(base / "inny" / "nowy");

    OUGHT(pressed(one, talcite::ui::Code::f2));
    OUGHT(awaited(loop, [&one, &base] { return one.directories().knows(base / "inny" / "nowy"); }));

    OUGHT(pressed(one, talcite::ui::Code::f4));
    OUGHT(!one.tree()->dynamic());
    SAME(settings.get<std::string>("panel", "tree"), std::string{"static"});
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "Dynamc"));

    OUGHT(pressed(one, talcite::ui::Code::f3));
    OUGHT(!one.directories().knows(base / "inny"));
    OUGHT(one.directories().knows(base / "kat"));

    // F1 in the tree opens the chapter on the tree.
    OUGHT(pressed(one, talcite::ui::Code::f1));
    OUGHT(dynamic_cast<twa::ui::Help*>(one.modals()->current()) != nullptr);
    OUGHT(anywhere(one.render({{0, 0}, {120, 40}}), "Walk the folders"));
    OUGHT(pressed(one, talcite::ui::Code::escape));
    OUGHT(one.tree()->entered());

    one.look(0, Look::listing);

    OUGHT(one.look(0) == Look::listing);
    OUGHT(one.right()->table()->focused());
}

// Right > Tree while the left panel is active: the tree takes the focus, the left panel stays the
// active one and the one the tree follows and sends. The wheel goes at once into the subfolders of
// the panel's folder, without a click, and Enter sends the panel there.
TRIAL("Tree: Right > Tree beside the active panel takes the focus, the wheel goes into the subfolders") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path base = laid("twa-drzewo-obok");

    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    OUGHT(stood(loop, *one.left(), base));

    (void)one.render({{0, 0}, {80, 24}});

    const talcite::ui::Menu& right = *one.menubar()->menus()[4];
    auto* tree = dynamic_cast<talcite::ui::MenuItem*>(right.children()[5].get());

    OUGHT(tree != nullptr);

    if (tree == nullptr) return;

    SAME(tree->text(), std::string{"Tree"});

    tree->pick();

    OUGHT(one.look(1) == Look::tree);
    OUGHT(one.tree()->entered());
    OUGHT(one.active() == one.left());
    SAME(one.tree()->selected(), base);

    (void)one.render({{0, 0}, {80, 24}});

    const std::vector<stdfs::path> figure = one.tree()->shown();

    talcite::ui::WheelEvent down{{60, 6}, -1};

    OUGHT(one.dispatch(down));
    SAME(one.tree()->selected(), base / "inny");
    SAME(one.tree()->shown(), figure);

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(stood(loop, *one.left(), base / "inny"));
    OUGHT(one.tree()->entered());
}

// Right on a folder never read reads it on the pool, and the cursor goes down into it then.
TRIAL("Tree: Right beside a panel reads a folder never read and goes down into it") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path base = laid("twa-drzewo-prawo");

    twa::ui::Panels one{settings};

    one.visit(one.right(), base);

    OUGHT(stood(loop, *one.right(), base));

    one.look(0, Look::tree);

    OUGHT(pressed(one, talcite::ui::Code::right));
    SAME(one.tree()->selected(), base / "inny");
    OUGHT(!one.directories().scanned(base / "inny"));

    OUGHT(pressed(one, talcite::ui::Code::right));
    OUGHT(awaited(loop, [&one, &base] { return one.tree()->selected() == base / "inny" / talcite::fs::from_string("głęboki"); }));
}

// Command > Directory tree: the tree in a window on the active panel's folder; Enter sends the
// active panel to the folder under the cursor and closes the window, F10 closes it.
TRIAL("Tree: Command > Directory tree opens a window, Enter sends the active panel, F10 closes") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path base = laid("twa-drzewo-okno");

    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    OUGHT(stood(loop, *one.left(), base));

    talcite::ui::MenuItem* item = tree_item(one);

    OUGHT(item != nullptr);

    if (item == nullptr) return;

    item->pick();

    OUGHT(dynamic_cast<twa::ui::TreeDialog*>(one.modals()->current()) != nullptr);
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "Rescan"));

    OUGHT(pressed(one, talcite::ui::Code::right));
    OUGHT(pressed(one, talcite::ui::Code::enter));

    OUGHT(dynamic_cast<twa::ui::TreeDialog*>(one.modals()->current()) == nullptr);
    OUGHT(stood(loop, *one.left(), base / "inny"));

    item->pick();

    OUGHT(dynamic_cast<twa::ui::TreeDialog*>(one.modals()->current()) != nullptr);
    OUGHT(pressed(one, talcite::ui::Code::f10));
    OUGHT(dynamic_cast<twa::ui::TreeDialog*>(one.modals()->current()) == nullptr);
    SAME(one.left()->where(), base / "inny");
}

// The window says how to leave it: a Close button at the right end of its status line and field 10
// of the key bar, both closing it as F10 and Esc do. Once it is gone the key bar speaks of the
// panels again, however the window was closed: F6 renames the file under the cursor, as before the
// tree, and does not stay the tree's own move of folders.
TRIAL("Tree: the window closes with its button and field 10, and the key bar is the panels' again") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path base = laid("twa-drzewo-zamknij");

    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    OUGHT(stood(loop, *one.left(), base));

    talcite::ui::MenuItem* item = tree_item(one);

    OUGHT(item != nullptr);

    if (item == nullptr) return;

    const auto bar = [&one] { return read(one.render({{0, 0}, {80, 24}}), 23); };
    const auto pointed = [&one](const char* name) {
        for (std::size_t at = 0; at < one.left()->entries().size(); ++at)
            if (one.left()->entries()[at].where.filename() == name) one.left()->table()->which(at);
    };
    const auto renaming = [&one, &pointed] {
        pointed("plik.txt");

        const bool asked = pressed(one, talcite::ui::Code::f6) && one.modals()->current() != nullptr;

        if (one.modals()->current() != nullptr) one.modals()->close();

        return asked;
    };

    const std::string before = bar();

    OUGHT(renaming());

    // The button, clicked.
    item->pick();

    OUGHT(dynamic_cast<twa::ui::TreeDialog*>(one.modals()->current()) != nullptr);
    OUGHT(bar().find("10Close") != std::string::npos);

    const talcite::Snapshot seen = one.render({{0, 0}, {80, 24}});

    int row = -1;
    int column = -1;

    for (int y = 0; y < 24 && row < 0; ++y)
        if (const std::size_t at = read(seen, y).find("[ Close ]"); at != std::string::npos) {
            row = y;
            column = talcite::width(read(seen, y).substr(0, at)) + 2;
        }

    OUGHT(row >= 0);

    talcite::ui::ClickEvent click{{column, row}, talcite::ui::Mouse::left};

    (void)one.dispatch(click);

    OUGHT(one.modals()->current() == nullptr);
    SAME(bar(), before);
    OUGHT(renaming());

    // Field 10 of the key bar.
    item->pick();

    OUGHT(one.modals()->current() != nullptr);

    one.keybar()->items()[9]->pick();

    OUGHT(one.modals()->current() == nullptr);
    SAME(bar(), before);
    OUGHT(renaming());

    // F10, and Esc.
    for (const talcite::ui::Code key : {talcite::ui::Code::f10, talcite::ui::Code::escape}) {
        item->pick();

        OUGHT(one.modals()->current() != nullptr);
        OUGHT(pressed(one, key));
        OUGHT(one.modals()->current() == nullptr);
        SAME(bar(), before);
        OUGHT(renaming());
    }

    // Esc during a search ends the search first; the next one closes the window.
    item->pick();

    if (auto* window = dynamic_cast<twa::ui::TreeDialog*>(one.modals()->current())) window->view()->acted(twa::ui::Twig::search);

    OUGHT(pressed(one, U'k'));
    OUGHT(one.modals()->current() != nullptr);
    OUGHT(pressed(one, talcite::ui::Code::escape));
    OUGHT(one.modals()->current() != nullptr);
    OUGHT(pressed(one, talcite::ui::Code::escape));
    OUGHT(one.modals()->current() == nullptr);
}

// The tree is kept in its file a moment after a change, and the next screen finds it there.
TRIAL("Tree: kept in its file between screens") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path base = laid("twa-drzewo-pamiec");
    const stdfs::path file = nooked("twa-drzewo-pamiec-plik") / "tree.json";

    {
        twa::ui::Panels one{settings};

        one.tree_at(file);
        one.visit(one.left(), base);

        OUGHT(stood(loop, *one.left(), base));
        OUGHT(awaited(loop, [&file] { return stdfs::exists(file); }));

        SAME(outcome(loop, one.tree_kept()), std::string{});
    }

    twa::ui::Panels two{settings};

    two.tree_at(file);

    OUGHT(awaited(loop, [&two, &base] { return two.directories().knows(base / "kat"); }));
    OUGHT(two.directories().scanned(base));
}

// What the panels taught before the tree of the last run arrived is not lost: the tree joins both,
// and writes them together.
TRIAL("Tree: what was learnt before the file was read joins it and is written") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path base = laid("twa-drzewo-przed");
    const stdfs::path old = nooked("twa-drzewo-przed-dawne");
    const stdfs::path file = nooked("twa-drzewo-przed-plik") / "tree.json";

    DirectoryTree last;

    last.learnt(old, children_of(old, {"zostaje"}));

    SAME(outcome(loop, last.kept(file, twa::codecs::json())), std::string{});

    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    OUGHT(stood(loop, *one.left(), base));

    one.tree_at(file);

    OUGHT(awaited(loop, [&one, &old] { return one.directories().knows(old / "zostaje"); }));
    OUGHT(one.directories().knows(base / "kat"));
    OUGHT(awaited(loop, [&file, &base] { return DirectoryTree::recalled(file, twa::codecs::json()).knows(base / "kat"); }));
    OUGHT(DirectoryTree::recalled(file, twa::codecs::json()).knows(old / "zostaje"));
}

// --- Choosing a place ----------------------------------------------------------------------------

namespace {

// The tree window over the panels when it chooses a place; null otherwise.
twa::ui::TreeDialog* chooser(twa::ui::Panels& one) {
    auto* made = dynamic_cast<twa::ui::TreeDialog*>(one.modals()->current());

    return made != nullptr && made->choosing() ? made : nullptr;
}

// Puts the cursor of the left panel on the entry of that name.
void pointed(twa::ui::Panels& one, const char* name) {
    for (std::size_t at = 0; at < one.left()->entries().size(); ++at)
        if (one.left()->entries()[at].where.filename() == name) one.left()->table()->which(at);
}

// The first field under the node: the place in F5, F6 and Go to.
talcite::ui::Field* fielded(talcite::ui::Node& under) {
    if (auto* one = dynamic_cast<talcite::ui::Field*>(&under)) return one;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Field* found = fielded(*under.children()[at])) return found;

    return nullptr;
}

// Whether the window on top is back from the tree: its field has the focus again.
bool returned(twa::ui::Panels& one) {
    talcite::ui::Field* field = one.modals()->current() != nullptr ? fielded(*one.modals()->current()) : nullptr;

    return field != nullptr && field->focused();
}

// The Go to... item of the Left menu.
talcite::ui::MenuItem* going_item(twa::ui::Panels& one) {
    const talcite::ui::Menu& left = *one.menubar()->menus()[0];

    for (std::size_t at = 0; at < left.children().many(); ++at)
        if (auto* item = dynamic_cast<talcite::ui::MenuItem*>(left.children()[at].get()); item != nullptr && item->text() == "Go to…")
            return item;

    return nullptr;
}

}

// F6 with Browse... beside its field, reached from the field with Alt and its letter: the tree
// chooses the place, starting at the folder the field holds, and a new name typed after it stays
// after the folder chosen; the tree there only chooses, so its copying, moving and deleting do
// nothing and their fields of the key bar are empty. OK moves the file under the new name into the
// folder chosen.
TRIAL("Tree: Browse… in F6 chooses the folder in a tree, and a new name stays after it") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path base = laid("twa-drzewo-przegladaj");

    twa::ui::Panels one{settings};

    one.visit(one.left(), base);
    one.visit(one.right(), base / "kat");

    OUGHT(stood(loop, *one.left(), base));
    OUGHT(stood(loop, *one.right(), base / "kat"));

    pointed(one, "plik.txt");

    OUGHT(pressed(one, talcite::ui::Code::f6));
    OUGHT(dynamic_cast<twa::ui::Prompt*>(one.modals()->current()) != nullptr);
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "[ Browse… ]"));

    OUGHT(pressed(one, talcite::ui::Code::end));

    typed(one, "/nowy.txt");

    // Alt with the hot letter reaches the button from the field.
    OUGHT(pressed(one, U'b', talcite::ui::Mods{.alt = true}));
    OUGHT(awaited(loop, [&one] { return chooser(one) != nullptr; }));

    twa::ui::TreeDialog* tree = chooser(one);

    if (tree == nullptr) return;

    SAME(tree->view()->selected(), base / "kat");

    const talcite::Snapshot seen = one.render({{0, 0}, {80, 24}});

    OUGHT(anywhere(seen, "Choose a place"));
    OUGHT(anywhere(seen, "nowy.txt"));
    OUGHT(read(seen, 23).find("10Close") != std::string::npos);
    OUGHT(read(seen, 23).find("Copy") == std::string::npos);
    OUGHT(read(seen, 23).find("Delete") == std::string::npos);

    for (const talcite::ui::Code key : {talcite::ui::Code::f5, talcite::ui::Code::f6, talcite::ui::Code::f8}) {
        (void)pressed(one, key);

        OUGHT(chooser(one) == tree);
    }

    OUGHT(pressed(one, talcite::ui::Code::left));
    OUGHT(pressed(one, talcite::ui::Code::right));
    SAME(tree->view()->selected(), base / "inny");
    OUGHT(pressed(one, talcite::ui::Code::enter));

    OUGHT(awaited(loop, [&one, &base] {
        return dynamic_cast<twa::ui::Prompt*>(one.modals()->current()) != nullptr && returned(one) &&
               fielded(*one.modals()->current())->text() == talcite::fs::to_string(base / "inny" / "nowy.txt");
    }));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&base] { return stdfs::exists(base / "inny" / "nowy.txt"); }));
    OUGHT(!stdfs::exists(base / "plik.txt"));
    OUGHT(!stdfs::exists(base / "kat" / "nowy.txt"));
}

// Esc in the tree goes back to the window with its field as it was, and F5 copies where the field
// said. A new folder made in the tree with F7 is learnt at once and takes the cursor, and Choose
// takes it: the copy goes there.
TRIAL("Tree: Esc leaves the field as it was, F7 makes a folder the tree chooses") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path base = laid("twa-drzewo-przegladaj-f7");

    twa::ui::Panels one{settings};

    one.visit(one.left(), base);
    one.visit(one.right(), base / "kat");

    OUGHT(stood(loop, *one.left(), base));
    OUGHT(stood(loop, *one.right(), base / "kat"));

    pointed(one, "plik.txt");

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::tab));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one] { return chooser(one) != nullptr; }));
    OUGHT(pressed(one, talcite::ui::Code::escape));
    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::Prompt*>(one.modals()->current()) != nullptr && returned(one); }));
    SAME(fielded(*one.modals()->current())->text(), talcite::fs::to_string(base / "kat"));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&base] { return stdfs::exists(base / "kat" / "plik.txt"); }));

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::tab));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one] { return chooser(one) != nullptr; }));

    twa::ui::TreeDialog* tree = chooser(one);

    if (tree == nullptr) return;

    OUGHT(pressed(one, talcite::ui::Code::f7));
    OUGHT(dynamic_cast<twa::ui::Prompt*>(one.modals()->current()) != nullptr);

    typed(one, "nowy");

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&tree, &base] { return tree->view()->selected() == base / "kat" / "nowy"; }));
    OUGHT(one.directories().knows(base / "kat" / "nowy"));
    SAME(one.modals()->current(), static_cast<talcite::ui::Modal*>(tree));

    // Choose, clicked.
    const talcite::Snapshot seen = one.render({{0, 0}, {80, 24}});

    int row = -1;
    int column = -1;

    for (int y = 0; y < 24 && row < 0; ++y)
        if (const std::size_t at = read(seen, y).find("Choose >]"); at != std::string::npos) {
            row = y;
            column = talcite::width(read(seen, y).substr(0, at)) + 1;
        }

    OUGHT(row >= 0);

    talcite::ui::ClickEvent click{{column, row}, talcite::ui::Mouse::left};

    (void)one.dispatch(click);

    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::Prompt*>(one.modals()->current()) != nullptr && returned(one); }));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&base] { return stdfs::exists(base / "kat" / "nowy" / "plik.txt"); }));
}

// Go to... has Browse... too: the tree starts at the deepest folder of the field that exists, even
// one no panel has listed yet, and the folder chosen goes into the field alone, without what did
// not exist after it; OK goes there.
TRIAL("Tree: Browse… in Go to chooses the folder the panel goes to") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path base = laid("twa-drzewo-idz");

    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    OUGHT(stood(loop, *one.left(), base));

    talcite::ui::MenuItem* item = going_item(one);

    OUGHT(item != nullptr);

    if (item == nullptr) return;

    item->pick();

    OUGHT(dynamic_cast<twa::ui::Destination*>(one.modals()->current()) != nullptr);
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "[ Browse… ]"));
    OUGHT(pressed(one, talcite::ui::Code::end));

    typed(one, "/inny/głęboki/brak");
    OUGHT(pressed(one, talcite::ui::Code::tab));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one] { return chooser(one) != nullptr; }));

    twa::ui::TreeDialog* tree = chooser(one);

    if (tree == nullptr) return;

    SAME(tree->view()->selected(), base / "inny" / talcite::fs::from_string("głęboki"));
    OUGHT(pressed(one, talcite::ui::Code::left));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::Destination*>(one.modals()->current()) != nullptr && returned(one); }));
    SAME(fielded(*one.modals()->current())->text(), talcite::fs::to_string(base / "inny"));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(stood(loop, *one.left(), base / "inny"));
}

namespace {

// The first button with this text under the node, or null.
talcite::ui::Button* button_named(talcite::ui::Node& under, const std::string& text) {
    if (auto* mine = dynamic_cast<talcite::ui::Button*>(&under); mine != nullptr && mine->text() == text) return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Button* found = button_named(*under.children()[at], text); found != nullptr) return found;

    return nullptr;
}

}

// The tree settings reach every tree on the screen, whichever way they change: OK in the Options
// window as much as Alt+.; before, Options changed the panels and left the tree beside them as it
// was until the next start.
TRIAL("Tree: Options and Alt+. change the hidden folders and the figure of the tree too") {
    twa::Settings settings{nooked("twa-drzewo-opcje") / "settings.json"};

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {100, 30}});

    OUGHT(!one.tree()->hidden());
    OUGHT(one.tree()->dynamic());

    if (auto* item = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[3]->children()[0].get())) item->pick();

    auto* options = dynamic_cast<twa::ui::Preferences*>(one.modals()->current());

    OUGHT(options != nullptr);

    if (options == nullptr) return;

    settings.set("panel", "hidden", true);
    settings.set("panel", "tree", std::string{"static"});
    options->revert();

    const std::shared_ptr<talcite::ui::Node> window = options->shared_from_this();

    if (talcite::ui::Button* ok = button_named(*window, "OK"); ok != nullptr) ok->pick();

    OUGHT(one.modals()->current() == nullptr);
    OUGHT(one.left()->hidden());
    OUGHT(one.tree()->hidden());
    OUGHT(!one.tree()->dynamic());

    OUGHT(pressed(one, U'.', talcite::ui::Mods{.alt = true}));
    OUGHT(!one.left()->hidden());
    OUGHT(!one.tree()->hidden());
}

