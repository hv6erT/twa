#include "twa/records.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "talcite/table.hpp"

#include "proving.hpp"
#include "stage.hpp"

namespace {

// Records with the given ids, each row showing its id.
std::vector<twa::ui::Record> records(const std::vector<std::string>& ids) {
    std::vector<twa::ui::Record> made;

    for (const std::string& one : ids) made.push_back({one, talcite::ui::TableRow{talcite::ui::TableCell{one, {}}}});

    return made;
}

// A list of one column and two lines under it.
twa::ui::Records list() { return twa::ui::Records{{talcite::ui::TableColumn{"Name", 0, talcite::ui::Justify::left}}, 2}; }

}

// The daemon sends a new list when anything changes; a record that came or went above the cursor
// must not move it to another record.
TRIAL("Records: after a new list the cursor stays on the record with the same id") {
    twa::ui::Records one = list();

    one.listed(records({"a", "b", "c"}));
    same(one.which(), (std::optional<std::size_t>{0}));

    one.which(1);
    one.listed(records({"x", "a", "b"}));
    same(one.which(), (std::optional<std::size_t>{2}));

    one.listed(records({"b"}));
    same(one.which(), (std::optional<std::size_t>{0}));

    // When the record is gone, the cursor goes to the first one.
    one.listed(records({"a", "b", "c"}));
    one.which(2);
    one.listed(records({"x", "y", "z"}));
    same(one.which(), (std::optional<std::size_t>{0}));
}

// A window opens with the cursor on the record it was asked about, by id or by place; one that is
// not listed changes nothing.
TRIAL("Records: seek and which put the cursor on a record; an unknown one changes nothing") {
    twa::ui::Records one = list();

    one.listed(records({"a", "b", "c"}));

    one.seek("c");
    same(one.which(), (std::optional<std::size_t>{2}));

    one.seek("z");
    same(one.which(), (std::optional<std::size_t>{2}));

    one.which(1);
    same(one.which(), (std::optional<std::size_t>{1}));

    one.which(7);
    same(one.which(), (std::optional<std::size_t>{1}));
}

// An empty list has no record under the cursor, so the window enables only what needs none.
TRIAL("Records: an empty list has no record under the cursor") {
    twa::ui::Records one = list();

    same(one.which(), (std::optional<std::size_t>{}));

    one.listed(records({"a"}));
    one.listed({});

    same(one.which(), (std::optional<std::size_t>{}));

    one.which(0);
    same(one.which(), (std::optional<std::size_t>{}));
}

// The table is as tall as its rows and its heading, at least four rows; the lines stand under it
// and keep their rows while they say nothing, so the window does not jump with the cursor.
TRIAL("Records: the list is as tall as its rows, and a line keeps its row while it says nothing") {
    twa::ui::Records one = list();

    one.listed(records({"a", "b"}));
    one.line(0, "first");
    one.line(1, {});

    same(one.wants({40, 20}).high, 6);

    const talcite::Snapshot made = one.render({{0, 0}, {40, 6}});

    ought(read(made, 4).find("first") != std::string::npos);

    one.listed(records({"a", "b", "c", "d", "e", "f"}));

    same(one.wants({40, 20}).high, 9);
    same(one.wants({40, 5}).high, 5);
    same(one.wants({40, 2}).high, 2);

    // A line beyond those asked for is ignored.
    one.line(2, "nothing");
    same(one.children().many(), std::size_t{3});
}
