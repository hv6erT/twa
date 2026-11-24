#include "screen.hpp"

#include <cstddef>
#include <exception>
#include <string>
#include <utility>

#include "tal/json.hpp"
#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/style.hpp"

#include "arrangement.hpp"
#include "said.hpp"

namespace twa {

namespace {

// The sheet of twa over tal's: panes framed thin, the active one twin.
constexpr std::string_view sheet = R"({
  "rules": [
    {"select": "pane", "style": {"border": "thin"}},
    {"select": "pane:current", "style": {"border": "twin"}}
  ],
  "glyphs": {}
})";

// A key out of its written form; the forms here are all well made.
tal::Key keyed(std::string_view written) { return *tal::Key::from_string(written); }

}

// The screen of twa, in the class "screen", filling the terminal: the workspace over a row of
// buttons for the commonest commands and a hint. The panes come from `layout`, the text of a saved
// layout, when it reads; else, or when it does not (`broken` then says why), one pane shows `home`.
// Keys run the commands bound to them once nothing inside takes them; after the command that
// splits a pane, an arrow splits it to that side and any other key gives up.
Screen::Screen(tal::Port<tal::fs::Files> files, tal::Path home, std::optional<std::string> layout)
    : files_(std::move(files)), home_(std::move(home)) {
    add_class("screen");
    full = true;

    tal::Column& column = children().add<tal::Column>();

    workspace_ = &column.children().add<Workspace>();

    tal::Row& bar = column.children().add<tal::Row>(1);

    commanded();

    for (const char* id : {"palette", "pane.split", "tab.new", "tab.close"}) (void)bar.children().add<tal::Button>(commands_.find(id));

    hint_ = &bar.children().add<tal::Label>();
    hint_->share(tal::Share{1, 0});
    hint_->justify = tal::Edge::end;

    if (layout) {
        try {
            const tal::json::Value record = tal::json::parsed(*layout);
            const tal::json::Value* root = record.kind() == tal::json::Kind::object ? record.find("root") : nullptr;

            if (root == nullptr) throw tal::Trouble{tal::Kind::malformed, "The layout has no root."};

            workspace_->hold(arranged(*root, files_));

            if (const tal::json::Value* active = record.find("active"); active != nullptr && active->kind() == tal::json::Kind::integer && active->integer() > 0)
                starting_ = static_cast<std::size_t>(active->integer());
        } catch (const std::exception& one) {
            broken_ = one.what();
        }
    }

    if (!layout || !broken_.empty()) {
        auto pane = std::make_shared<Pane>();

        (void)pane->open(fresh());
        workspace_->hold(pane);
    }

    first_ = tal::json::written(workspace_->saved(), true);

    hooks_.add(on<tal::KeyEvent>(
        [this](tal::KeyEvent& what) {
            if (!splitting_) return;

            what.take();
            splitting_ = false;
            hint_->text = std::string{};

            switch (what.key.code()) {
                case tal::Code::left: split(Side::left); break;
                case tal::Code::right: split(Side::right); break;
                case tal::Code::up: split(Side::up); break;
                case tal::Code::down: split(Side::down); break;
                default: break;
            }
        },
        tal::Phase::capture));

    hooks_.add(otherwise<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (commands_.run(what.key)) what.take();
    }));
}

// The text of the layout to keep: the workspace as it stands. None when the saved layout was
// broken and nothing has changed since, so that the broken file stays for whoever wants to look at
// it.
std::optional<std::string> Screen::layout() const {
    std::string made = tal::json::written(workspace_->saved(), true);

    if (!broken_.empty() && made == first_) return std::nullopt;

    return made;
}

// Once shown: the sheet of twa, the focus in the pane that was active when the layout was kept (the
// first, for a number no pane has), and a message when the saved layout was broken.
void Screen::begun() {
    if (tal::Document* in = document()) in->sheet(tal::StyleSheet::parsed(sheet));

    if (!workspace_->focus(starting_)) workspace_->activate(*workspace_->panes().front());

    if (broken_.empty()) return;

    if (auto* layers = dynamic_cast<tal::Layers*>(parent()))
        (void)layers->open(std::make_shared<tal::Message>(said::title(), said::layout::broken(broken_), std::vector<std::shared_ptr<tal::Action>>{std::make_shared<tal::Action>("OK")}));
}

// The commands of T1 with their keys, each hooked to what it does.
void Screen::commanded() {
    const auto added = [this](std::string id, std::string text, std::optional<std::string_view> key, auto what) {
        const std::shared_ptr<tal::Action> made = commands_.add(std::move(id), std::move(text), key ? std::optional<tal::Key>{keyed(*key)} : std::nullopt);

        hooks_.add(made->on<tal::Run>([what](tal::Run&) { what(); }));
    };

    const auto with_folder = [this](auto what) {
        return [this, what] {
            if (FolderView* view = folder_view()) what(*view);
        };
    };

    added("palette", said::commands::palette(), "Ctrl+P", [this] {
        if (auto* layers = dynamic_cast<tal::Layers*>(parent())) (void)layers->open(std::make_shared<tal::Palette>(commands_.all(), said::palette()));
    });

    added("quit", said::commands::quit(), "Ctrl+Q", [this] {
        Quit told;

        notified(told);
    });

    added("pane.next", said::commands::pane_next(), "Tab", [this] { workspace_->next(false); });
    added("pane.previous", said::commands::pane_previous(), "Shift+Tab", [this] { workspace_->next(true); });

    for (std::size_t number = 1; number <= 9; ++number)
        added("pane." + std::to_string(number), said::commands::pane_number(std::to_string(number)), "Alt+" + std::to_string(number), [this, number] { (void)workspace_->focus(number); });

    added("pane.split", said::commands::pane_split(), "Alt+D", [this] {
        splitting_ = true;
        hint_->text = said::split_hint();
    });

    added("split.left", said::commands::split_left(), std::nullopt, [this] { split(Side::left); });
    added("split.right", said::commands::split_right(), std::nullopt, [this] { split(Side::right); });
    added("split.up", said::commands::split_up(), std::nullopt, [this] { split(Side::up); });
    added("split.down", said::commands::split_down(), std::nullopt, [this] { split(Side::down); });

    added("pane.close", said::commands::pane_close(), std::nullopt, [this] {
        if (Pane* pane = workspace_->active()) (void)workspace_->close(*pane);
    });

    added("pane.left", said::commands::pane_left(), std::nullopt, [this] { (void)workspace_->focus(Side::left); });
    added("pane.right", said::commands::pane_right(), std::nullopt, [this] { (void)workspace_->focus(Side::right); });
    added("pane.up", said::commands::pane_up(), std::nullopt, [this] { (void)workspace_->focus(Side::up); });
    added("pane.down", said::commands::pane_down(), std::nullopt, [this] { (void)workspace_->focus(Side::down); });

    added("tab.new", said::commands::tab_new(), "Ctrl+T", [this] {
        if (Pane* pane = workspace_->active()) {
            (void)pane->open(fresh());
            workspace_->activate(*pane);
        }
    });

    added("tab.close", said::commands::tab_close(), "Ctrl+W", [this] {
        Pane* pane = workspace_->active();

        if (pane == nullptr || pane->count() == 0) return;

        pane->close(std::min(*pane->current, pane->count() - 1));

        if (Pane* now = workspace_->active()) workspace_->activate(*now);
    });

    added("tab.next", said::commands::tab_next(), "Ctrl+PgDn", [this] {
        if (Pane* pane = workspace_->active(); pane != nullptr && pane->count() != 0) {
            pane->current = (std::min(*pane->current, pane->count() - 1) + 1) % pane->count();
            workspace_->activate(*pane);
        }
    });

    added("tab.previous", said::commands::tab_previous(), "Ctrl+PgUp", [this] {
        if (Pane* pane = workspace_->active(); pane != nullptr && pane->count() != 0) {
            pane->current = (std::min(*pane->current, pane->count() - 1) + pane->count() - 1) % pane->count();
            workspace_->activate(*pane);
        }
    });

    added("folder.up", said::commands::folder_up(), "Backspace", with_folder([](FolderView& view) { view.up(); }));
    added("folder.back", said::commands::folder_back(), "Alt+Left", with_folder([](FolderView& view) { view.back(); }));
    added("folder.forward", said::commands::folder_forward(), "Alt+Right", with_folder([](FolderView& view) { view.forward(); }));
    added("folder.refresh", said::commands::folder_refresh(), "Ctrl+R", with_folder([](FolderView& view) { view.refresh(); }));
    added("select.toggle", said::commands::select_toggle(), "Space", with_folder([](FolderView& view) { view.toggle(); }));
    added("select.up", said::commands::select_up(), "Shift+Up", with_folder([](FolderView& view) { view.stepped(true); }));
    added("select.down", said::commands::select_down(), "Shift+Down", with_folder([](FolderView& view) { view.stepped(false); }));
    added("select.all", said::commands::select_all(), "Ctrl+A", with_folder([](FolderView& view) { view.select_all(true); }));
    added("select.none", said::commands::select_none(), std::nullopt, with_folder([](FolderView& view) { view.select_all(false); }));

    for (const auto& [id, text, by] : {std::tuple{"sort.name", said::commands::sort_name(), Order::name}, std::tuple{"sort.size", said::commands::sort_size(), Order::size},
                                       std::tuple{"sort.modified", said::commands::sort_modified(), Order::modified}})
        added(id, text, std::nullopt, with_folder([by](FolderView& view) { view.sort(Sorting{by, view.sorting().by == by && !view.sorting().down}); }));
}

// Splits the active pane to `side` with a view like the one it shows (of the home folder, for
// none).
void Screen::split(Side side) {
    if (Pane* pane = workspace_->active()) (void)workspace_->split(*pane, side, fresh());
}

// The folder view shown in the active pane, or none.
FolderView* Screen::folder_view() const {
    Pane* pane = workspace_->active();

    return pane == nullptr ? nullptr : dynamic_cast<FolderView*>(pane->shown_view());
}

// A view for a new tab or pane: a twin of the view shown in the active pane, or the home folder.
std::shared_ptr<View> Screen::fresh() const {
    if (Pane* pane = workspace_->active())
        if (View* shown = pane->shown_view()) return shown->twin();

    return std::make_shared<FolderView>(files_, home_);
}

}
