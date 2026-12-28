#include "mainmenu.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "tal/text.hpp"

#include "said.hpp"

namespace twa {

// A position of the plan of the menu: the command `id`, a line (`line`), a submenu shown as `text`
// holding `below`, or, for an id no command has, a position shown as `text` that stays disabled
// until twa has what it names.
struct MainMenu::Planned {
    std::string id;
    std::string text;
    std::vector<Planned> below;
    bool line = false;
};

// The letters of `texts`, one menu's positions in order: for each the first letter (or digit) of
// its text that no position above took, in either case. A position whose letters are all taken
// takes one from a position above that can give it up for another of its own, and so on down the
// chain (the positions lowest in the menu giving theirs up first), so that as many positions as can
// have a letter; none only when no such chain is there. The menus under the right button choose
// theirs so too.
std::vector<std::optional<char32_t>> lettered(const std::vector<std::string>& texts) {
    struct Letter {
        char32_t shown = 0;
        char32_t key = 0;
    };

    std::vector<std::vector<Letter>> offered(texts.size());

    for (std::size_t one = 0; one < texts.size(); ++one)
        for (std::size_t at = 0; at < texts[one].size();) {
            const std::optional<char32_t> found = tal::text::decoded(texts[one], at);

            if (!found || !tal::text::in_word(*found)) continue;

            const char32_t key = tal::text::lowered(*found);

            if (std::none_of(offered[one].begin(), offered[one].end(), [key](const Letter& had) { return had.key == key; })) offered[one].push_back(Letter{*found, key});
        }

    std::map<char32_t, std::size_t> owner;
    std::vector<std::optional<Letter>> chosen(texts.size());

    // Gives `one` a letter: a free one first, else one whose owner finds another (`seen` the
    // letters asked for on the way), the owners lowest in the menu asked first, so that the
    // positions above keep theirs; whether it got one.
    const auto give = [&](auto& self, std::size_t one, std::set<char32_t>& seen) -> bool {
        std::vector<Letter> asked = offered[one];

        std::stable_sort(asked.begin(), asked.end(), [&owner](const Letter& left, const Letter& right) {
            const auto first = owner.find(left.key);
            const auto second = owner.find(right.key);

            if ((first == owner.end()) != (second == owner.end())) return first == owner.end();

            return first != owner.end() && first->second > second->second;
        });

        for (const Letter& letter : asked) {
            if (!seen.insert(letter.key).second) continue;

            const auto held = owner.find(letter.key);

            if (held != owner.end() && !self(self, held->second, seen)) continue;

            owner[letter.key] = one;
            chosen[one] = letter;

            return true;
        }

        return false;
    };

    for (std::size_t one = 0; one < texts.size(); ++one) {
        const auto free = std::find_if(offered[one].begin(), offered[one].end(), [&owner](const Letter& letter) { return !owner.contains(letter.key); });

        if (free != offered[one].end()) {
            owner[free->key] = one;
            chosen[one] = *free;

            continue;
        }

        std::set<char32_t> seen;

        (void)give(give, one, seen);
    }

    std::vector<std::optional<char32_t>> made;

    for (const std::optional<Letter>& one : chosen) made.push_back(one ? std::optional<char32_t>{one->shown} : std::nullopt);

    return made;
}

namespace {

using Plan = std::vector<MainMenu::Planned>;

// The command `id`.
MainMenu::Planned command(std::string id) { return MainMenu::Planned{std::move(id), {}, {}, false}; }

// A line between positions.
MainMenu::Planned line() { return MainMenu::Planned{{}, {}, {}, true}; }

// A submenu shown as `text` with `below` in it.
MainMenu::Planned sub(std::string text, Plan below) { return MainMenu::Planned{{}, std::move(text), std::move(below), false}; }

// A position for what twa does not have yet, shown as `text` and disabled.
MainMenu::Planned coming(std::string id, std::string text) { return MainMenu::Planned{std::move(id), std::move(text), {}, false}; }

}

// The menus of the bar `bar`, each position a command of `commands` with its text and key: File,
// Edit, View (with Go and Window as its submenus, so that the bar keeps six titles), Library, Tools
// and Help, as twa's texts name them. A position is an action of its own that runs the command, so
// that its letter (the first free one of its menu) and whether it is checked are the menu's; it is
// enabled while its command is.
MainMenu::MainMenu(tal::MenuBar& bar, const Commands& commands) : bar_(bar), commands_(commands) {
    Plan panes{command("pane-left"), command("pane-right"), command("pane-up"), command("pane-down"), line()};

    for (int number = 1; number <= 9; ++number) panes.push_back(command("pane-" + std::to_string(number)));

    const std::vector<std::pair<std::string, Plan>> menus{
        {said::mainmenu::file(),
         {command("open"), command("open-in"), command("open-with"), command("edit"), command("preview"), command("properties"), line(), command("folder-new"), command("file-new"),
          command("rename"), line(),
          command("copy-to"), command("move-to"), command("unpack-to"), command("pack"), command("compare-with"), line(), command("trash"), command("erase"), command("eject"), line(), command("quit")}},
        {said::mainmenu::edit(),
         {command("undo"), command("redo"), line(), command("cut"), command("copy"), command("copy-path"), command("copy-name"), command("paste"), command("paste-link"), line(), command("select-toggle"), command("select-all"),
          command("select-none"), command("select-invert"), line(), command("carry"), line(), command("journal")}},
        {said::mainmenu::view(),
         {command("filter"), command("hidden"), command("tree"), line(), sub(said::mainmenu::sort(), {command("sort-name"), command("sort-size"), command("sort-modified"), command("sort-created"), command("sort-title"), command("sort-year"),
                                       command("sort-extent"), command("sort-format"), command("sort-series"), command("sort-narrator"), line(), command("sort-next"), command("sort-reverse")}), command("folder-refresh"), command("folder-sizes"), line(),
          sub(said::mainmenu::go(), {command("folder-back"), command("folder-forward"), command("folder-up"), command("folder-go"), command("trash-go"), line(), command("history")}),
          sub(said::mainmenu::window(),
              {command("card-new"), command("console-new"), command("card-close"), command("card-next"), command("card-previous"), line(), command("pane-next"), command("pane-previous"),
               sub(said::mainmenu::pane(), std::move(panes)), sub(said::mainmenu::card_beside(), {command("card-beside-left"), command("card-beside-right"), command("card-beside-up"), command("card-beside-down")}), line(),
               command("unfollow")}),
          line(), command("layouts")}},
        {said::mainmenu::library(), {command("library-new"), command("library-tidy"), command("library-history"), command("library-trash"), command("library-options")}},
        {said::mainmenu::tools(), {command("palette"), command("queue"), line(), command("options")}},
        {said::mainmenu::help(), {coming("help", said::mainmenu::guide()), command("keys"), line(), command("about")}},
    };

    for (const auto& [title, plan] : menus) fill(bar_.add(title), plan);
}

// Fills `menu` after `plan`, the letters given out among its positions and submenus.
void MainMenu::fill(tal::Menu& menu, const std::vector<Planned>& plan) {
    std::vector<std::string> texts;

    for (const Planned& one : plan) {
        const std::shared_ptr<tal::Action> action = one.line || !one.below.empty() || one.id.empty() ? nullptr : commands_.find(one.id);

        texts.push_back(action != nullptr ? action->text() : one.text);
    }

    const std::vector<std::optional<char32_t>> letters = lettered(texts);

    for (std::size_t at = 0; at < plan.size(); ++at) {
        const Planned& one = plan[at];

        if (one.line) {
            menu.add_separator();

            continue;
        }

        if (!one.below.empty()) {
            fill(menu.add_submenu(one.text, letters[at]), one.below);

            continue;
        }

        auto made = std::make_unique<Position>();

        made->id = one.id;
        made->command = commands_.find(one.id);
        made->shown = std::make_shared<tal::Action>(texts[at], letters[at]);

        if (made->command == nullptr) {
            made->shown->enable(false);
        } else {
            made->shown->set_key(made->command->key());
            made->shown->set_icon(made->command->icon());
            made->shown->set_destructive(made->command->destructive());
            made->shown->enable(made->command->enabled());

            const std::weak_ptr<tal::Action> runs = made->command;

            hooks_.add(made->shown->on<tal::Run>([runs](tal::Run&) {
                if (const std::shared_ptr<tal::Action> command = runs.lock()) command->run();
            }));

            Position& kept = *made;

            hooks_.add(made->command->on<tal::Altered>([this, &kept](tal::Altered&) { follow(kept); }));
        }

        menu.add(made->shown);
        positions_.push_back(std::move(made));
    }
}

// The position `one` follows its command: its text (with the mark of its check), its key and
// whether it is enabled.
void MainMenu::follow(Position& one) {
    one.shown->set_text(one.mark.empty() ? one.command->text() : one.command->text() + " " + one.mark);
    one.shown->set_key(one.command->key());
    one.shown->enable(one.command->enabled());
}

// Checks the position of the command `id` (true), unchecks it (false) or makes it an ordinary one
// (none), with `mark` after its text, such as the arrow of the order of sorting.
void MainMenu::check(std::string_view id, std::optional<bool> on, std::string_view mark) {
    for (const std::unique_ptr<Position>& one : positions_)
        if (one->id == id && one->command != nullptr) {
            one->shown->set_checked(on);
            one->mark = std::string{mark};
            follow(*one);
        }
}

// The ids of the commands the menu holds, in the order of its menus.
std::vector<std::string> MainMenu::ids() const {
    std::vector<std::string> made;

    for (const std::unique_ptr<Position>& one : positions_)
        if (one->command != nullptr) made.push_back(one->id);

    return made;
}

// The action of the position of the command (or the coming position) `id`, or none.
std::shared_ptr<tal::Action> MainMenu::position(std::string_view id) const {
    for (const std::unique_ptr<Position>& one : positions_)
        if (one->id == id) return one->shown;

    return nullptr;
}

}
