#include "arrangement.hpp"

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include "tal/layout.hpp"
#include "tal/trouble.hpp"

#include "folder.hpp"
#include "pane.hpp"

namespace twa {

namespace {

// Throws `Trouble` of kind `malformed` saying `what` is wrong with the layout.
[[noreturn]] void wrong(std::string what) { throw tal::Trouble{tal::Kind::malformed, "The layout: " + std::move(what) + "."}; }

// The member `name` of the object `one`, of the kind `kind`; none when it is missing, and a
// member of another kind throws as `wrong` does.
const tal::json::Value* member(const tal::json::Value& one, std::string_view name, tal::json::Kind kind) {
    const tal::json::Value* found = one.find(name);

    if (found != nullptr && found->kind() != kind) wrong("\"" + std::string{name} + "\" of the wrong kind");

    return found;
}

}

// A view out of its record in a layout, by its kind. A record that is not an object, or of a kind
// twa does not know, throws `Trouble` of kind `malformed`, as the view's own reading does.
std::shared_ptr<View> view_of(const tal::json::Value& record, tal::Port<tal::fs::Files> files) {
    if (record.kind() != tal::json::Kind::object) wrong("a tab that is not an object");

    const tal::json::Value* kind = member(record, "kind", tal::json::Kind::string);

    if (kind == nullptr) wrong("a tab without a kind");

    if (kind->string() == "folder") return FolderView::restored(std::move(files), record);

    wrong("a tab of the unknown kind \"" + kind->string() + "\"");
}

// A tree of panes and splits out of its record in a layout (what `Workspace::saved` gives under
// "root"): a pane with its tabs and the one shown (one past the last shows the last, as tabs do),
// or a split with its axis, the parts of its children (a part that is not a positive number counts
// as one; JSON has no infinities) and two children or more. Anything
// else, a pane without tabs among it, throws `Trouble` of kind `malformed`.
std::shared_ptr<tal::Node> arranged(const tal::json::Value& record, tal::Port<tal::fs::Files> files) {
    if (record.kind() != tal::json::Kind::object) wrong("a part that is not an object");

    if (const tal::json::Value* pane = member(record, "pane", tal::json::Kind::object)) {
        const tal::json::Value* tabs = member(*pane, "tabs", tal::json::Kind::array);

        if (tabs == nullptr || tabs->size() == 0) wrong("a pane without tabs");

        auto made = std::make_shared<Pane>();

        for (std::size_t at = 0; at < tabs->size(); ++at) (void)made->open(view_of(tabs->at(at), files));

        std::size_t shown = 0;

        if (const tal::json::Value* which = member(*pane, "shown", tal::json::Kind::integer); which != nullptr && which->integer() > 0)
            shown = static_cast<std::size_t>(which->integer());

        made->current = shown;

        return made;
    }

    const tal::json::Value* split = member(record, "split", tal::json::Kind::object);

    if (split == nullptr) wrong("a part that is neither a pane nor a split");

    const tal::json::Value* axis = member(*split, "axis", tal::json::Kind::string);
    const tal::json::Value* children = member(*split, "children", tal::json::Kind::array);
    const tal::json::Value* parts = member(*split, "parts", tal::json::Kind::array);

    if (axis == nullptr || (axis->string() != "across" && axis->string() != "down")) wrong("a split without its axis");

    if (children == nullptr || children->size() < 2) wrong("a split of fewer than two parts");

    auto made = std::make_shared<tal::Split>(axis->string() == "across" ? tal::Axis::horizontal : tal::Axis::vertical);

    made->share(tal::Share{1, 0});

    for (std::size_t at = 0; at < children->size(); ++at) {
        tal::Node& child = made->children().add(arranged(children->at(at), files));
        double part = 1;

        if (parts != nullptr && at < parts->size()) {
            const tal::json::Value& given = parts->at(at);

            if (given.kind() == tal::json::Kind::number || given.kind() == tal::json::Kind::integer) part = given.number();
        }

        made->part(child, part > 0 ? part : 1);
    }

    return made;
}

}
