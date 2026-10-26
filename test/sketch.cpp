#include "sketch.hpp"

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <typeinfo>
#include <vector>

#if defined(__GNUC__) || defined(__clang__)
#include <cxxabi.h>

#include <cstdlib>
#include <memory>
#endif

#include "talcite/button.hpp"
#include "talcite/choice.hpp"
#include "talcite/field.hpp"
#include "talcite/frame.hpp"
#include "talcite/line.hpp"
#include "talcite/listitem.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/select.hpp"
#include "talcite/span.hpp"
#include "talcite/tab.hpp"
#include "talcite/tick.hpp"

// The sketch of an interface: its tree of nodes written as elements named after their classes,
// with the text a node shows as the element's content and the title of a frame as its
// attribute — `<Row><Span>Matches 4 of 4</Span><Button>OK</Button></Row>`. The files in docs/ui
// (`*.ui.xml`) hold the sketch of each interface, and the sketching trials compare them with the
// tree the code builds, so the file cannot drift away from the code. Nothing of it goes to the
// user's computer: the files lie beside the sources and only the trials read them.

namespace {

// The name of a class as its type info gives it, demangled where the compiler mangles it.
std::string demangled(const std::type_info& type) {
#if defined(__GNUC__) || defined(__clang__)
    int status = 0;

    const std::unique_ptr<char, void (*)(void*)> made{abi::__cxa_demangle(type.name(), nullptr, nullptr, &status), std::free};

    return status == 0 && made != nullptr ? std::string{made.get()} : std::string{type.name()};
#else
    return std::string{type.name()};
#endif
}

// The class of a node without its namespaces and template arguments: what the sketch names it.
// MSVC writes "class " or "struct " in front, GCC an anonymous namespace as "(anonymous
// namespace)", MSVC as "`anonymous namespace'"; the part after the last "::" outside the template
// arguments is the name either way.
std::string named(const talcite::ui::Node& one) {
    std::string made = demangled(typeid(one));

    for (const std::string_view front : {"class ", "struct "})
        if (made.starts_with(front)) made.erase(0, front.size());

    if (const std::size_t angle = made.find('<'); angle != std::string::npos) made.erase(angle);

    if (const std::size_t colons = made.rfind("::"); colons != std::string::npos) made.erase(0, colons + 2);

    return made;
}

// Text as XML content or as an attribute value: the five signs of markup as entities.
std::string escaped(std::string_view text) {
    std::string made;

    for (const char sign : text) {
        switch (sign) {
            case '&': made += "&amp;"; break;
            case '<': made += "&lt;"; break;
            case '>': made += "&gt;"; break;
            case '"': made += "&quot;"; break;
            default: made += sign;
        }
    }

    return made;
}

// What a node shows as its text, for the nodes that show one; nothing for the others. A list of
// options (a select, a choice) shows the option chosen.
std::optional<std::string> texted(const talcite::ui::Node& one) {
    if (const auto* span = dynamic_cast<const talcite::ui::Span*>(&one)) return span->text();
    if (const auto* button = dynamic_cast<const talcite::ui::Button*>(&one)) return button->text();
    if (const auto* tick = dynamic_cast<const talcite::ui::Tick*>(&one)) return tick->text();
    if (const auto* field = dynamic_cast<const talcite::ui::Field*>(&one)) return field->text();
    if (const auto* line = dynamic_cast<const talcite::ui::Line*>(&one)) return line->text();
    if (const auto* tab = dynamic_cast<const talcite::ui::Tab*>(&one)) return tab->text();
    if (const auto* item = dynamic_cast<const talcite::ui::MenuItem*>(&one)) return item->text();
    if (const auto* listed = dynamic_cast<const talcite::ui::ListItem*>(&one)) return listed->text();
    if (const auto* select = dynamic_cast<const talcite::ui::Select*>(&one)) return select->value();
    if (const auto* choice = dynamic_cast<const talcite::ui::Choice*>(&one)) return choice->value();

    return std::nullopt;
}

// The title a node carries as an attribute: a frame's. A form's title is the title of its frame,
// which stands one line lower; written twice it would read as two titles.
std::optional<std::string> titled(const talcite::ui::Node& one) {
    if (const auto* frame = dynamic_cast<const talcite::ui::Frame*>(&one)) return frame->title();

    return std::nullopt;
}

// Writes the node and its children, two spaces deeper on every level; a node without children
// takes one line, with its text inside or closed at once without one.
void drawn(const talcite::ui::Node& one, int depth, std::string& into) {
    const std::string indent(static_cast<std::size_t>(depth) * 2, ' ');
    const std::string name = named(one);

    std::string open = "<" + name;

    if (const std::optional<std::string> title = titled(one)) open += " title=\"" + escaped(*title) + "\"";

    const std::optional<std::string> text = texted(one);

    if (one.children().empty()) {
        into += indent + (text && !text->empty() ? open + ">" + escaped(*text) + "</" + name + ">" : open + "/>") + "\n";

        return;
    }

    into += indent + open + ">" + (text && !text->empty() ? escaped(*text) : std::string{}) + "\n";

    for (const std::shared_ptr<talcite::ui::Node>& child : one.children()) drawn(*child, depth + 1, into);

    into += indent + "</" + name + ">\n";
}

// The lines of a text without the blanks at their ends, and without empty lines.
std::vector<std::string> lined(std::string_view text) {
    std::vector<std::string> made;

    std::size_t from = 0;

    while (from <= text.size()) {
        const std::size_t end = text.find('\n', from);
        std::string_view one = text.substr(from, end == std::string_view::npos ? std::string_view::npos : end - from);

        while (!one.empty() && (one.back() == ' ' || one.back() == '\r' || one.back() == '\t')) one.remove_suffix(1);

        if (!one.empty()) made.emplace_back(one);

        if (end == std::string_view::npos) break;

        from = end + 1;
    }

    return made;
}

}

// The sketch of the tree under the node, the node itself included.
std::string sketched(const talcite::ui::Node& one) {
    std::string made;

    drawn(one, 0, made);

    return made;
}

// A sketch file without its comments (`<!-- … -->`), which a person writes for people and the
// comparison does not see.
std::string uncommented(std::string_view text) {
    std::string made;

    std::size_t from = 0;

    while (from < text.size()) {
        const std::size_t open = text.find("<!--", from);

        if (open == std::string_view::npos) {
            made += text.substr(from);

            break;
        }

        made += text.substr(from, open - from);

        const std::size_t close = text.find("-->", open + 4);

        if (close == std::string_view::npos) break;

        from = close + 3;
    }

    return made;
}

// Where a sketch file and a sketch differ, line by line after the comments, the blanks at the ends
// of lines and the empty lines are set aside: the first line that differs with its number and both
// versions; nothing when they are the same.
std::optional<std::string> unlike(std::string_view expected, std::string_view actual) {
    const std::vector<std::string> wanted = lined(uncommented(expected));
    const std::vector<std::string> got = lined(actual);

    for (std::size_t at = 0; at < std::max(wanted.size(), got.size()); ++at) {
        const std::string one = at < wanted.size() ? wanted[at] : std::string{"(nothing)"};
        const std::string two = at < got.size() ? got[at] : std::string{"(nothing)"};

        if (one != two) return "line " + std::to_string(at + 1) + ": the file has \"" + one + "\", the code builds \"" + two + "\"";
    }

    return std::nullopt;
}

// The folder of the sketch files in the sources of twa.
std::filesystem::path sketches() { return std::filesystem::path{TWA_SOURCE_DIR} / "docs" / "ui"; }
