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

#include "proving.hpp"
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

    ought(tree.knows(base));
    ought(tree.knows(base / "a"));
    ought(tree.knows(base.root_path()));
    ought(!tree.scanned(base));
    same(tree.roots(), std::vector<stdfs::path>{base.root_path()});

    tree.learnt(base, children_of(base, {"a", "c"}, {"c"}));

    ought(tree.scanned(base));
    ought(!tree.scanned(base / "a"));
    ought(tree.hidden(base / "c"));
    ought(!tree.hidden(base / "a"));
    ought(tree.knows(base / "a" / "deep"));
    same(tree.children(base), (std::vector<stdfs::path>{base / "a", base / "c"}));

    const std::uint64_t was = tree.version();

    tree.learnt(base, children_of(base, {"a", "c"}, {"c"}));
    tree.known(base / "a");

    same(tree.version(), was);

    // c is no longer hidden, a is gone with what was below it.
    tree.learnt(base, children_of(base, {"c"}));

    ought(tree.version() != was);
    ought(!tree.knows(base / "a"));
    ought(!tree.knows(base / "a" / "deep"));
    ought(!tree.hidden(base / "c"));

    tree.learnt(base / "c", children_of(base / "c", {"d"}));
    tree.forgot(base);

    ought(!tree.knows(base));
    ought(!tree.knows(base / "c" / "d"));
    ought(tree.knows(base.parent_path()));

    // A relative path or an empty one teaches nothing.
    const std::size_t many = tree.size();

    tree.known(stdfs::path{"relative"});
    tree.learnt(stdfs::path{}, children_of(base, {"x"}));

    same(tree.size(), many);
}

// The children of a folder are its own: a folder whose name starts like another's does not get
// mixed into it, and Forget does not take it along.
TRIAL("Tree: the children of a folder are its own, not those of a folder whose name starts the same") {
    const stdfs::path base = nooked("twa-drzewo-dzieci");

    DirectoryTree tree;

    tree.learnt(base, children_of(base, {"a", "a b", "ab"}));
    tree.learnt(base / "a", children_of(base / "a", {"x"}));
    tree.learnt(base / "ab", children_of(base / "ab", {"y"}));

    same(tree.children(base / "a"), std::vector<stdfs::path>{base / "a" / "x"});
    same(tree.children(base / "ab"), std::vector<stdfs::path>{base / "ab" / "y"});

    tree.forgot(base / "a");

    ought(tree.knows(base / "a b"));
    ought(tree.knows(base / "ab" / "y"));
}

// A folder is the same folder however its path is written: with a separator at the end, with a
// doubled one, with `.` and `..` in it.
TRIAL("Tree: a folder is the same however its path is written") {
    const stdfs::path base = nooked("twa-drzewo-ksztalt");

    DirectoryTree tree;

    tree.learnt(base, children_of(base, {"a"}));

    const std::string text = talcite::fs::to_string(base / "a");
    const std::string separator = talcite::fs::to_string(stdfs::path{"x"} / "y").substr(1, 1);

    ought(tree.knows(talcite::fs::from_string(text + separator)));
    ought(tree.knows(talcite::fs::from_string(talcite::fs::to_string(base) + separator + separator + "a")));
    ought(tree.knows(base / "." / "a"));
    ought(tree.knows(base / "a" / "b" / ".."));
    ought(tree.scanned(talcite::fs::from_string(talcite::fs::to_string(base) + separator)));

    tree.learnt(talcite::fs::from_string(text + separator), children_of(base / "a", {"x"}));

    same(tree.children(base / "a"), std::vector<stdfs::path>{base / "a" / "x"});
    same(tree.children(base), std::vector<stdfs::path>{base / "a"});
}

// The tree goes into a file and comes back from it with what was scanned and what is hidden; a
// tree read later joins what was learnt meanwhile, which wins. A file that is missing or broken is
// an empty tree.
TRIAL("Tree: kept in a file and recalled, joined with what was learnt meanwhile") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-drzewo-plik");
    const stdfs::path file = base / "tree.json";

    const std::shared_ptr<DirectoryTree> tree = planted(base / "x");

    same(outcome(loop, tree->kept(file, twa::codecs::json())), std::string{});

    DirectoryTree back = DirectoryTree::recalled(file, twa::codecs::json());

    same(back.size(), tree->size());
    ought(back.scanned(base / "x" / "a"));
    ought(back.scanned(base / "x" / "b"));
    ought(!back.scanned(base / "x" / "a" / "y"));
    ought(back.hidden(base / "x" / "c"));
    same(back.children(base / "x" / "a"), (std::vector<stdfs::path>{base / "x" / "a" / "x", base / "x" / "a" / "y"}));

    DirectoryTree fresh;

    fresh.learnt(base / "x", children_of(base / "x", {"c", "d"}));
    fresh.merged(back);

    ought(!fresh.hidden(base / "x" / "c"));
    ought(fresh.knows(base / "x" / "d"));
    ought(fresh.knows(base / "x" / "a" / "y"));

    same(DirectoryTree::recalled(base / "none.json", twa::codecs::json()).size(), std::size_t{0});

    std::ofstream{base / "broken.json", std::ios::binary} << "{ not json";

    same(DirectoryTree::recalled(base / "broken.json", twa::codecs::json()).size(), std::size_t{0});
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

    same(view->shown(), (std::vector<stdfs::path>{base, base / "a", base / "a" / "x", base / "a" / "y", base / "b"}));

    const talcite::Snapshot drawn = top.render({{0, 0}, {60, 12}});

    ought(anywhere(drawn, talcite::fs::to_string(base)));
    ought(anywhere(drawn, "├─a"));
    ought(anywhere(drawn, "│ ├─x"));
    ought(anywhere(drawn, "│ └─y"));
    ought(anywhere(drawn, "└─b"));
    ought(anywhere(drawn, "Tree"));

    // Down skips the folders below the cursor's: they are not walked.
    ought(pressed(top, talcite::ui::Code::down));
    same(view->selected(), base / "b");
    same(view->shown(), (std::vector<stdfs::path>{base, base / "a", base / "b"}));

    ought(pressed(top, talcite::ui::Code::up));
    same(view->selected(), base / "a");

    ought(pressed(top, talcite::ui::Code::right));
    same(view->selected(), base / "a" / "x");
    same(view->shown(), (std::vector<stdfs::path>{base / "a", base / "a" / "x", base / "a" / "y"}));

    ought(pressed(top, talcite::ui::Code::left));
    ought(pressed(top, talcite::ui::Code::left));
    same(view->selected(), base);

    view->hidden(true);
    view->select(base / "b");

    same(view->shown(), (std::vector<stdfs::path>{base, base / "a", base / "b", base / "c"}));

    view->hidden(false);
    view->select(base / "c");

    same(view->shown(), (std::vector<stdfs::path>{base, base / "a", base / "b", base / "c"}));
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

    same(asked, (std::vector<stdfs::path>{base / "a", base}));
    ought(view->filing());
    ought(anywhere(top.render({{0, 0}, {60, 12}}), "Choose a program"));

    view->files(base, {{base / "b", false}, {base / "prog", false}, {base / "ukryty", true}});

    same(view->shown(), (std::vector<stdfs::path>{base, base / "a", base / "a" / "x", base / "a" / "y", base / "b", base / "prog"}));

    const talcite::Snapshot drawn = top.render({{0, 0}, {60, 12}});

    ought(anywhere(drawn, "├ b"));
    ought(anywhere(drawn, "└ prog"));
    ought(!anywhere(drawn, "─b"));

    // Down onto a program; Right goes nowhere from it and asks for nothing.
    ought(pressed(top, talcite::ui::Code::down));
    same(view->file(), std::optional<stdfs::path>{base / "b"});
    ought(pressed(top, talcite::ui::Code::down));
    same(view->file(), std::optional<stdfs::path>{base / "prog"});

    const std::size_t before = asked.size();

    ought(pressed(top, talcite::ui::Code::right));
    same(view->selected(), base / "prog");
    same(asked.size(), before);

    ought(pressed(top, talcite::ui::Code::enter));
    same(taken, (std::vector<stdfs::path>{base / "prog"}));

    // Rescan on a program reads its folder, and asks for its programs again.
    view->acted(twa::ui::Twig::rescan);

    same(acts, (std::vector<stdfs::path>{base}));
    same(asked.back(), base);
    ought(!view->file().has_value());

    view->files(base, {{base / "b", false}, {base / "prog", false}});

    // The search finds a program.
    view->select(base / "a");
    view->acted(twa::ui::Twig::search);
    typed(top, "pr");

    same(view->selected(), base / "prog");

    ought(pressed(top, talcite::ui::Code::escape));

    // Enter on a folder goes into it and announces nothing.
    view->select(base / "a");

    ought(pressed(top, talcite::ui::Code::enter));
    same(view->selected(), base / "a" / "x");
    ought(went.empty());

    // Right on a folder read long ago whose programs have not come yet waits for them, also while
    // the figure is drawn meanwhile, and then goes down onto the first.
    view->files(base, {{base / "prog", false}});
    view->select(base / "b");

    ought(pressed(top, talcite::ui::Code::right));
    same(view->selected(), base / "b");

    (void)view->shown();

    view->files(base / "b", {{base / "b" / "p", false}});

    same(view->selected(), base / "b" / "p");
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

    same(all.front(), base.root_path());
    same(below_of(all, base), (std::vector<stdfs::path>{base, base / "a", base / "a" / "x", base / "a" / "y", base / "b"}));

    ought(pressed(top, talcite::ui::Code::down));
    same(view->selected(), base / "a" / "x");

    ought(pressed(top, talcite::ui::Code::end));
    same(view->selected(), all.back());

    ought(pressed(top, talcite::ui::Code::home));
    same(view->selected(), base.root_path());

    ought(!pressed(top, talcite::ui::Code::right));
    same(view->selected(), base.root_path());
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

        same(shown, (std::vector<stdfs::path>{base, base / "a", base / "a" / "w", base / "a" / "x", base / "a" / "y", base / "b"}));

        ought(pressed(top, talcite::ui::Code::down));
        same(view->selected(), dynamic ? base / "b" : base / "a" / "w");

        tree->learnt(base, children_of(base, {"a", "b"}, {"a"}));

        shown = below_of(view->shown(), base);

        const std::vector<stdfs::path> expected =
            dynamic ? std::vector<stdfs::path>{base, base / "b"}
                    : std::vector<stdfs::path>{base, base / "a", base / "a" / "w", base / "a" / "x", base / "a" / "y", base / "b"};

        same(shown, expected);

        tree->forgot(base / "b");

        ought(!anywhere(top.render({{0, 0}, {60, 12}}), "\u2500b"));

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

    same(view->shown(), (std::vector<stdfs::path>{base, base / "a2", base / "a10", base / "B"}));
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

    ought(pressed(top, talcite::ui::Code::right));
    same(asked, std::vector<stdfs::path>{base / "a" / "y"});
    same(view->selected(), base / "a" / "y");

    tree->learnt(base / "a" / "y", children_of(base / "a" / "y", {"z"}));

    same(view->selected(), base / "a" / "y" / "z");

    // A folder read and empty is not rescanned by Right.
    view->select(base / "b");

    ought(pressed(top, talcite::ui::Code::right));
    same(asked.size(), std::size_t{1});

    view->select(base / "a" / "y" / "z");
    tree->forgot(base / "a");

    same(view->selected(), base);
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
        if (what.act() != Twig::navigate) same(what.folder(), base / "alfa");

        acts.push_back(what.act());

        return true;
    });

    view->select(base / "alfa");

    ought(pressed(top, talcite::ui::Code::enter));
    same(entered, std::optional<stdfs::path>{base / "alfa"});

    for (const talcite::ui::Code key : {talcite::ui::Code::f2, talcite::ui::Code::f3, talcite::ui::Code::f5, talcite::ui::Code::f6,
                                        talcite::ui::Code::f7, talcite::ui::Code::f8})
        ought(pressed(top, key));

    same(acts, (std::vector<Twig>{Twig::rescan, Twig::forget, Twig::copy, Twig::move, Twig::mkdir, Twig::erase}));

    ought(view->dynamic());
    ought(pressed(top, talcite::ui::Code::f4));
    ought(!view->dynamic());
    same(acts.back(), Twig::navigate);

    ought(pressed(top, U's', ctrl));
    ought(view->searching());

    ought(pressed(top, U'B'));
    same(view->selected(), base / "beta");
    ought(anywhere(top.render({{0, 0}, {60, 12}}), "Search: B"));

    ought(pressed(top, U'e'));
    ought(pressed(top, U'z'));
    same(view->selected(), base / "bez");

    ought(pressed(top, talcite::ui::Code::backspace));
    same(view->sought(), std::string{"Be"});

    ought(pressed(top, U's', ctrl));
    same(view->selected(), base / "beta");

    ought(pressed(top, talcite::ui::Code::escape));
    ought(!view->searching());
    ought(anywhere(top.render({{0, 0}, {60, 12}}), talcite::fs::to_string(base / "beta")));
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
    ought(read(drawn, 5).find('b') != std::string::npos);

    talcite::ui::ClickEvent click{{4, 5}, talcite::ui::Mouse::left};

    ought(top.dispatch(click));
    same(view->selected(), base / "b");

    (void)top.render({{0, 0}, {60, 12}});

    talcite::ui::DoubleClickEvent twice{{4, 2}, talcite::ui::Mouse::left};

    ought(top.dispatch(twice));
    same(entered, std::optional<stdfs::path>{base / "a"});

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

    same(view->shown(), figure);

    (void)top.render({{0, 0}, {60, 12}});

    talcite::ui::WheelEvent down{{4, 3}, -1};
    talcite::ui::WheelEvent up{{4, 3}, 1};

    ought(top.dispatch(down));
    same(view->selected(), base / "a" / "x");
    same(view->shown(), figure);

    ought(top.dispatch(down));
    ought(top.dispatch(down));
    same(view->selected(), base / "b");
    same(view->shown(), figure);

    // At the end the wheel stays the tree's and the cursor stays.
    ought(top.dispatch(down));
    same(view->selected(), base / "b");

    for (int step = 0; step < 4; ++step) ought(top.dispatch(up));

    same(view->selected(), base);
    same(view->shown(), figure);
    ought(anywhere(top.render({{0, 0}, {60, 12}}), talcite::fs::to_string(base)));

    // Two steps at once go two rows.
    talcite::ui::WheelEvent further{{4, 3}, -2};

    ought(top.dispatch(further));
    same(view->selected(), base / "a" / "x");

    // A key builds the figure around the cursor: x opens, and Down walks to y beside it.
    ought(pressed(top, talcite::ui::Code::down));
    same(view->selected(), base / "a" / "y");
    same(view->shown(), (std::vector<stdfs::path>{base / "a", base / "a" / "x", base / "a" / "y"}));

    // A click after the wheel builds the figure around the folder clicked.
    ought(top.dispatch(up));
    same(view->selected(), base / "a" / "x");

    const talcite::Snapshot drawn = top.render({{0, 0}, {60, 12}});

    int row = -1;

    for (int y = 0; y < drawn.size().high; ++y)
        if (read(drawn, y).find("\u2500y") != std::string::npos) row = y;

    ought(row > 0);

    talcite::ui::ClickEvent click{{6, row}, talcite::ui::Mouse::left};

    ought(top.dispatch(click));
    same(view->selected(), base / "a" / "y");
    same(view->shown(), (std::vector<stdfs::path>{base / "a", base / "a" / "x", base / "a" / "y"}));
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

    ought(stood(loop, *one.right(), base));
    same(one.directories().children(base), (std::vector<stdfs::path>{base / "inny", base / "kat"}));

    one.look(0, Look::tree);

    ought(one.look(0) == Look::tree);
    ought(one.tree()->entered());
    ought(one.active() == one.right());
    same(one.tree()->selected(), base);

    const talcite::Snapshot shown = one.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Rescan"));
    ought(anywhere(shown, "Forget"));
    ought(anywhere(shown, "Static"));

    // Right goes down to inny, Enter sends the panel there.
    ought(pressed(one, talcite::ui::Code::right));
    same(one.tree()->selected(), base / "inny");

    ought(pressed(one, talcite::ui::Code::enter));
    ought(stood(loop, *one.right(), base / "inny"));
    same(one.tree()->selected(), base / "inny");
    ought(one.tree()->entered());

    ought(pressed(one, talcite::ui::Code::tab));
    ought(!one.tree()->entered());
    ought(pressed(one, talcite::ui::Code::tab));
    ought(one.tree()->entered());

    // A folder made on the disk comes with F2.
    stdfs::create_directories(base / "inny" / "nowy");

    ought(pressed(one, talcite::ui::Code::f2));
    ought(awaited(loop, [&one, &base] { return one.directories().knows(base / "inny" / "nowy"); }));

    ought(pressed(one, talcite::ui::Code::f4));
    ought(!one.tree()->dynamic());
    same(settings.get<std::string>("panel", "tree"), std::string{"static"});
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Dynamc"));

    ought(pressed(one, talcite::ui::Code::f3));
    ought(!one.directories().knows(base / "inny"));
    ought(one.directories().knows(base / "kat"));

    // F1 in the tree opens the chapter on the tree.
    ought(pressed(one, talcite::ui::Code::f1));
    ought(dynamic_cast<twa::ui::Help*>(one.modals()->current()) != nullptr);
    ought(anywhere(one.render({{0, 0}, {120, 40}}), "Walk the folders"));
    ought(pressed(one, talcite::ui::Code::escape));
    ought(one.tree()->entered());

    one.look(0, Look::listing);

    ought(one.look(0) == Look::listing);
    ought(one.right()->table()->focused());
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

    ought(stood(loop, *one.left(), base));

    (void)one.render({{0, 0}, {80, 24}});

    const talcite::ui::Menu& right = *one.menubar()->menus()[4];
    auto* tree = dynamic_cast<talcite::ui::MenuItem*>(right.children()[5].get());

    ought(tree != nullptr);

    if (tree == nullptr) return;

    same(tree->text(), std::string{"Tree"});

    tree->pick();

    ought(one.look(1) == Look::tree);
    ought(one.tree()->entered());
    ought(one.active() == one.left());
    same(one.tree()->selected(), base);

    (void)one.render({{0, 0}, {80, 24}});

    const std::vector<stdfs::path> figure = one.tree()->shown();

    talcite::ui::WheelEvent down{{60, 6}, -1};

    ought(one.dispatch(down));
    same(one.tree()->selected(), base / "inny");
    same(one.tree()->shown(), figure);

    ought(pressed(one, talcite::ui::Code::enter));
    ought(stood(loop, *one.left(), base / "inny"));
    ought(one.tree()->entered());
}

// Right on a folder never read reads it on the pool, and the cursor goes down into it then.
TRIAL("Tree: Right beside a panel reads a folder never read and goes down into it") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path base = laid("twa-drzewo-prawo");

    twa::ui::Panels one{settings};

    one.visit(one.right(), base);

    ought(stood(loop, *one.right(), base));

    one.look(0, Look::tree);

    ought(pressed(one, talcite::ui::Code::right));
    same(one.tree()->selected(), base / "inny");
    ought(!one.directories().scanned(base / "inny"));

    ought(pressed(one, talcite::ui::Code::right));
    ought(awaited(loop, [&one, &base] { return one.tree()->selected() == base / "inny" / talcite::fs::from_string("głęboki"); }));
}

// Command > Directory tree: the tree in a window on the active panel's folder; Enter sends the
// active panel to the folder under the cursor and closes the window, F10 closes it.
TRIAL("Tree: Command > Directory tree opens a window, Enter sends the active panel, F10 closes") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path base = laid("twa-drzewo-okno");

    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    ought(stood(loop, *one.left(), base));

    talcite::ui::MenuItem* item = tree_item(one);

    ought(item != nullptr);

    if (item == nullptr) return;

    item->pick();

    ought(dynamic_cast<twa::ui::TreeDialog*>(one.modals()->current()) != nullptr);
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Rescan"));

    ought(pressed(one, talcite::ui::Code::right));
    ought(pressed(one, talcite::ui::Code::enter));

    ought(dynamic_cast<twa::ui::TreeDialog*>(one.modals()->current()) == nullptr);
    ought(stood(loop, *one.left(), base / "inny"));

    item->pick();

    ought(dynamic_cast<twa::ui::TreeDialog*>(one.modals()->current()) != nullptr);
    ought(pressed(one, talcite::ui::Code::f10));
    ought(dynamic_cast<twa::ui::TreeDialog*>(one.modals()->current()) == nullptr);
    same(one.left()->where(), base / "inny");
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

    ought(stood(loop, *one.left(), base));

    talcite::ui::MenuItem* item = tree_item(one);

    ought(item != nullptr);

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

    ought(renaming());

    // The button, clicked.
    item->pick();

    ought(dynamic_cast<twa::ui::TreeDialog*>(one.modals()->current()) != nullptr);
    ought(bar().find("10Close") != std::string::npos);

    const talcite::Snapshot seen = one.render({{0, 0}, {80, 24}});

    int row = -1;
    int column = -1;

    for (int y = 0; y < 24 && row < 0; ++y)
        if (const std::size_t at = read(seen, y).find("[ Close ]"); at != std::string::npos) {
            row = y;
            column = talcite::width(read(seen, y).substr(0, at)) + 2;
        }

    ought(row >= 0);

    talcite::ui::ClickEvent click{{column, row}, talcite::ui::Mouse::left};

    (void)one.dispatch(click);

    ought(one.modals()->current() == nullptr);
    same(bar(), before);
    ought(renaming());

    // Field 10 of the key bar.
    item->pick();

    ought(one.modals()->current() != nullptr);

    one.keybar()->items()[9]->pick();

    ought(one.modals()->current() == nullptr);
    same(bar(), before);
    ought(renaming());

    // F10, and Esc.
    for (const talcite::ui::Code key : {talcite::ui::Code::f10, talcite::ui::Code::escape}) {
        item->pick();

        ought(one.modals()->current() != nullptr);
        ought(pressed(one, key));
        ought(one.modals()->current() == nullptr);
        same(bar(), before);
        ought(renaming());
    }

    // Esc during a search ends the search first; the next one closes the window.
    item->pick();

    if (auto* window = dynamic_cast<twa::ui::TreeDialog*>(one.modals()->current())) window->view()->acted(twa::ui::Twig::search);

    ought(pressed(one, U'k'));
    ought(one.modals()->current() != nullptr);
    ought(pressed(one, talcite::ui::Code::escape));
    ought(one.modals()->current() != nullptr);
    ought(pressed(one, talcite::ui::Code::escape));
    ought(one.modals()->current() == nullptr);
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

        ought(stood(loop, *one.left(), base));
        ought(awaited(loop, [&file] { return stdfs::exists(file); }));

        same(outcome(loop, one.tree_kept()), std::string{});
    }

    twa::ui::Panels two{settings};

    two.tree_at(file);

    ought(awaited(loop, [&two, &base] { return two.directories().knows(base / "kat"); }));
    ought(two.directories().scanned(base));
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

    same(outcome(loop, last.kept(file, twa::codecs::json())), std::string{});

    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    ought(stood(loop, *one.left(), base));

    one.tree_at(file);

    ought(awaited(loop, [&one, &old] { return one.directories().knows(old / "zostaje"); }));
    ought(one.directories().knows(base / "kat"));
    ought(awaited(loop, [&file, &base] { return DirectoryTree::recalled(file, twa::codecs::json()).knows(base / "kat"); }));
    ought(DirectoryTree::recalled(file, twa::codecs::json()).knows(old / "zostaje"));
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

    ought(stood(loop, *one.left(), base));
    ought(stood(loop, *one.right(), base / "kat"));

    pointed(one, "plik.txt");

    ought(pressed(one, talcite::ui::Code::f6));
    ought(dynamic_cast<twa::ui::Prompt*>(one.modals()->current()) != nullptr);
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "[ Browse… ]"));

    ought(pressed(one, talcite::ui::Code::end));

    typed(one, "/nowy.txt");

    // Alt with the hot letter reaches the button from the field.
    ought(pressed(one, U'b', talcite::ui::Mods{.alt = true}));
    ought(awaited(loop, [&one] { return chooser(one) != nullptr; }));

    twa::ui::TreeDialog* tree = chooser(one);

    if (tree == nullptr) return;

    same(tree->view()->selected(), base / "kat");

    const talcite::Snapshot seen = one.render({{0, 0}, {80, 24}});

    ought(anywhere(seen, "Choose a place"));
    ought(anywhere(seen, "nowy.txt"));
    ought(read(seen, 23).find("10Close") != std::string::npos);
    ought(read(seen, 23).find("Copy") == std::string::npos);
    ought(read(seen, 23).find("Delete") == std::string::npos);

    for (const talcite::ui::Code key : {talcite::ui::Code::f5, talcite::ui::Code::f6, talcite::ui::Code::f8}) {
        (void)pressed(one, key);

        ought(chooser(one) == tree);
    }

    ought(pressed(one, talcite::ui::Code::left));
    ought(pressed(one, talcite::ui::Code::right));
    same(tree->view()->selected(), base / "inny");
    ought(pressed(one, talcite::ui::Code::enter));

    ought(awaited(loop, [&one, &base] {
        return dynamic_cast<twa::ui::Prompt*>(one.modals()->current()) != nullptr && returned(one) &&
               fielded(*one.modals()->current())->text() == talcite::fs::to_string(base / "inny" / "nowy.txt");
    }));
    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&base] { return stdfs::exists(base / "inny" / "nowy.txt"); }));
    ought(!stdfs::exists(base / "plik.txt"));
    ought(!stdfs::exists(base / "kat" / "nowy.txt"));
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

    ought(stood(loop, *one.left(), base));
    ought(stood(loop, *one.right(), base / "kat"));

    pointed(one, "plik.txt");

    ought(pressed(one, talcite::ui::Code::f5));
    ought(pressed(one, talcite::ui::Code::tab));
    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&one] { return chooser(one) != nullptr; }));
    ought(pressed(one, talcite::ui::Code::escape));
    ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::Prompt*>(one.modals()->current()) != nullptr && returned(one); }));
    same(fielded(*one.modals()->current())->text(), talcite::fs::to_string(base / "kat"));
    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&base] { return stdfs::exists(base / "kat" / "plik.txt"); }));

    ought(pressed(one, talcite::ui::Code::f5));
    ought(pressed(one, talcite::ui::Code::tab));
    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&one] { return chooser(one) != nullptr; }));

    twa::ui::TreeDialog* tree = chooser(one);

    if (tree == nullptr) return;

    ought(pressed(one, talcite::ui::Code::f7));
    ought(dynamic_cast<twa::ui::Prompt*>(one.modals()->current()) != nullptr);

    typed(one, "nowy");

    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&tree, &base] { return tree->view()->selected() == base / "kat" / "nowy"; }));
    ought(one.directories().knows(base / "kat" / "nowy"));
    same(one.modals()->current(), static_cast<talcite::ui::Modal*>(tree));

    // Choose, clicked.
    const talcite::Snapshot seen = one.render({{0, 0}, {80, 24}});

    int row = -1;
    int column = -1;

    for (int y = 0; y < 24 && row < 0; ++y)
        if (const std::size_t at = read(seen, y).find("Choose >]"); at != std::string::npos) {
            row = y;
            column = talcite::width(read(seen, y).substr(0, at)) + 1;
        }

    ought(row >= 0);

    talcite::ui::ClickEvent click{{column, row}, talcite::ui::Mouse::left};

    (void)one.dispatch(click);

    ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::Prompt*>(one.modals()->current()) != nullptr && returned(one); }));
    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&base] { return stdfs::exists(base / "kat" / "nowy" / "plik.txt"); }));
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

    ought(stood(loop, *one.left(), base));

    talcite::ui::MenuItem* item = going_item(one);

    ought(item != nullptr);

    if (item == nullptr) return;

    item->pick();

    ought(dynamic_cast<twa::ui::Destination*>(one.modals()->current()) != nullptr);
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "[ Browse… ]"));
    ought(pressed(one, talcite::ui::Code::end));

    typed(one, "/inny/głęboki/brak");
    ought(pressed(one, talcite::ui::Code::tab));
    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&one] { return chooser(one) != nullptr; }));

    twa::ui::TreeDialog* tree = chooser(one);

    if (tree == nullptr) return;

    same(tree->view()->selected(), base / "inny" / talcite::fs::from_string("głęboki"));
    ought(pressed(one, talcite::ui::Code::left));
    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::Destination*>(one.modals()->current()) != nullptr && returned(one); }));
    same(fielded(*one.modals()->current())->text(), talcite::fs::to_string(base / "inny"));
    ought(pressed(one, talcite::ui::Code::enter));
    ought(stood(loop, *one.left(), base / "inny"));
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

    ought(!one.tree()->hidden());
    ought(one.tree()->dynamic());

    if (auto* item = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[3]->children()[0].get())) item->pick();

    auto* options = dynamic_cast<twa::ui::Preferences*>(one.modals()->current());

    ought(options != nullptr);

    if (options == nullptr) return;

    settings.set("panel", "hidden", true);
    settings.set("panel", "tree", std::string{"static"});
    options->revert();

    const std::shared_ptr<talcite::ui::Node> window = options->shared_from_this();

    if (talcite::ui::Button* ok = button_named(*window, "OK"); ok != nullptr) ok->pick();

    ought(one.modals()->current() == nullptr);
    ought(one.left()->hidden());
    ought(one.tree()->hidden());
    ought(!one.tree()->dynamic());

    ought(pressed(one, U'.', talcite::ui::Mods{.alt = true}));
    ought(!one.left()->hidden());
    ought(!one.tree()->hidden());
}

