#include <cstdlib>
#include <deque>
#include <fstream>
#include <string>
#include <utility>
#include <vector>
#include "tal/app.hpp"
#include "tal/controls.hpp"
#include "tal/document.hpp"
#include "tal/event.hpp"
#include "tal/key.hpp"
#include "tal/layout.hpp"

namespace {

// The keys of twa's scheme (and a few that could stand in for the clipboard ones), in groups, as
// tal writes them.
const std::vector<std::pair<std::string, std::vector<std::string>>> wanted = {
    {"Move", {"Up", "Down", "PgUp", "PgDn", "Home", "End", "Enter", "Backspace", "Alt+Left", "Alt+Right"}},
    {"Panes", {"Tab", "Shift+Tab", "Alt+1", "Alt+2", "Alt+9", "Alt+O", "Alt+D", "Alt+L"}},
    {"Tabs", {"Ctrl+T", "Ctrl+W", "Ctrl+PgUp", "Ctrl+PgDn"}},
    {"Select", {"Space", "Shift+Up", "Shift+Down", "Ctrl+A"}},
    {"Files", {"Ctrl+C", "Ctrl+X", "Ctrl+V", "Alt+C", "Alt+M", "F2", "Ctrl+N", "Del", "Shift+Del", "Ctrl+Z", "Ctrl+Y", "Ctrl+F"}},
    {"Other", {"Ctrl+P", "F1", "Esc", "Ctrl+Q"}},
    {"Instead", {"Ctrl+Ins", "Shift+Ins"}},
};

// One key of the scheme: how it is written and whether it came.
struct Awaited {
    std::string written;
    tal::Key key;
    bool came = false;
};

// The name of a mouse button as the record writes it.
std::string named(tal::MouseButton button) {
    switch (button) {
    case tal::MouseButton::left: return "left";
    case tal::MouseButton::middle: return "middle";
    case tal::MouseButton::right: return "right";
    case tal::MouseButton::back: return "back";
    case tal::MouseButton::forward: return "forward";
    case tal::MouseButton::none: break;
    }

    return "none";
}

// The modifiers held with a mouse event, written before it like a key's ("Ctrl+Shift+").
std::string held(tal::Mods mods) {
    std::string said;

    if (mods.ctrl) said += "Ctrl+";
    if (mods.alt) said += "Alt+";
    if (mods.shift) said += "Shift+";

    return said;
}

// A mouse event in the record: modifiers, button and press; moves are left out but for drags.
std::string mousing(const tal::MouseEvent& event) {
    switch (event.press) {
    case tal::Press::down: return held(event.mods) + named(event.button) + " down";
    case tal::Press::up: return held(event.mods) + named(event.button) + " up";
    case tal::Press::click: return held(event.mods) + named(event.button) + " click";
    case tal::Press::double_click: return held(event.mods) + named(event.button) + " double click";
    case tal::Press::wheel: return held(event.mods) + "wheel " + std::to_string(event.steps);
    case tal::Press::move: return event.button == tal::MouseButton::none ? std::string{} : held(event.mods) + named(event.button) + " drag";
    }

    return {};
}

// The variable `name` of the environment, or "-" without it.
std::string variable(const char* name) {
    const char* value = std::getenv(name);

    return value ? value : "-";
}

}

// twa-keys, a probe for the keys of twa's scheme: shows which of them the terminal lets through to
// the program, and what else came (a paste where the terminal took a key for itself, mouse
// buttons). F10 ends it and writes twa-keys.txt in the working directory: the terminal's
// variables, each key of the scheme with whether it came, and all that came in order.
int main() {
    std::vector<std::pair<std::string, std::vector<Awaited>>> groups;

    for (const auto& [title, keys] : wanted) {
        std::vector<Awaited> some;

        for (const std::string& written : keys)
            if (const auto key = tal::Key::from_string(written)) some.push_back(Awaited{written, *key});

        groups.emplace_back(title, std::move(some));
    }

    tal::App app;
    tal::Document document;
    tal::Column& column = document.children().add<tal::Column>(0);

    column.children().add<tal::Label>("twa-keys: press each key below, then the mouse buttons with and without Ctrl and Shift. F10 ends and writes twa-keys.txt.");
    column.children().add<tal::Label>("");

    std::vector<tal::Label*> lines;

    for (std::size_t one = 0; one < groups.size(); ++one) lines.push_back(&column.children().add<tal::Label>());

    column.children().add<tal::Label>("");

    tal::Label& last = column.children().add<tal::Label>();
    std::deque<std::string> recent;
    std::vector<std::string> record;

    const auto shown = [&] {
        for (std::size_t one = 0; one < groups.size(); ++one) {
            std::string said = groups[one].first + ":";

            for (const Awaited& key : groups[one].second) said += (key.came ? "  [x] " : "  [ ] ") + key.written;

            lines[one]->text = said;
        }

        std::string said = "Last:";

        for (const std::string& one : recent) said += "  " + one;

        last.text = said;
    };

    const auto came = [&](std::string what) {
        record.push_back(what);
        recent.push_back(std::move(what));

        if (recent.size() > 8) recent.pop_front();

        shown();
    };

    const tal::Hook keys = document.on<tal::KeyEvent>([&](tal::KeyEvent& event) {
        if (event.key == tal::Key{tal::Code::f10}) {
            app.stop();

            return;
        }

        for (auto& [title, some] : groups)
            for (Awaited& key : some)
                if (tal::alike(key.key, event.key)) key.came = true;

        came(tal::to_string(event.key));
        event.take();
    });

    const tal::Hook pastes = document.on<tal::PasteEvent>([&](tal::PasteEvent& event) {
        came("paste(" + std::to_string(event.text.size()) + " bytes)");
        event.take();
    });

    const tal::Hook mice = document.on<tal::MouseEvent>([&](tal::MouseEvent& event) {
        if (std::string said = mousing(event); !said.empty()) {
            if (record.empty() || record.back() != said) came(std::move(said));
        }
    });

    shown();
    app.show(document);

    const int ended = app.run();
    std::ofstream out("twa-keys.txt", std::ios::binary);

    out << "TERM=" << variable("TERM") << " TERM_PROGRAM=" << variable("TERM_PROGRAM") << " WT_SESSION=" << (variable("WT_SESSION") == "-" ? "-" : "set") << " COLORTERM=" << variable("COLORTERM") << "\n";
    out << "unicode=" << app.abilities().unicode << " mouse=" << static_cast<int>(app.abilities().mouse) << " bracketed_paste=" << app.abilities().bracketed_paste << "\n\n";

    for (const auto& [title, some] : groups) {
        out << title << ":\n";

        for (const Awaited& key : some) out << "  " << (key.came ? "came    " : "MISSING ") << key.written << "\n";
    }

    out << "\nAll that came:\n";

    for (const std::string& one : record) out << "  " << one << "\n";

    return ended;
}
