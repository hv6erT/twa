#include "contents.hpp"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/encoding.hpp"
#include "talcite/shape.hpp"
#include "talcite/skin.hpp"
#include "messages.hpp"
#include "prompts.hpp"

// The table of contents of a window with many pages, the same in the options and in the help: Find
// at the top, a row under it for a word about the search, and the list of topics, those of a group
// indented under the group's heading, which cannot be chosen. The topic shown is marked on its row
// (`TopicRow`), so it stands out also while the list's own marking is elsewhere. A window that
// searches its topics narrows the list to the ones found, in the order it gives (`only`); the list
// keeps its height then, so the window does not jump. What a topic shows and how the window
// searches is the window's own: the table knows only keys and titles.
namespace twa::ui {

// The line in the role of the window's frame.
Upright::Upright() { role("twa.frame"); }

// No children.
int Upright::capacity() const { return 0; }

// One cell wide, as high as the room.
talcite::ui::Size Upright::wants(talcite::ui::Size room) const { return {std::min(1, room.wide), room.high}; }

// The upright glyph of a thin line in every row.
talcite::View Upright::paint(talcite::ui::Size given, talcite::ui::Area seen) {
    talcite::View made{seen.size};

    made.clear({{0, 0}, seen.size});

    if (given.wide <= 0) return made;

    const talcite::ui::Skin& how = skin();
    const talcite::Style look = how.style(role());
    const char32_t upright = how.lines(talcite::ui::Border::thin).upright;

    for (int y = 0; y < given.high; ++y) made.put({-seen.at.x, y - seen.at.y}, upright, look);

    return made;
}

// The row with the title as the list shows it.
TopicRow::TopicRow(std::string text) : talcite::ui::ListItem(std::move(text)) {}

// The row as any row of a list, then a cell before its right edge the mark of the topic shown, a
// glyph of the skin (`twa.options.current`), in the style the row gave its cell.
talcite::View TopicRow::paint(talcite::ui::Size given, talcite::ui::Area seen) {
    talcite::View made = talcite::ui::ListItem::paint(given, seen);

    const int x = given.wide - 2 - seen.at.x;

    if (!shown_ || x < 0 || x >= seen.size.wide || seen.at.y > 0) return made;

    made.put({x, -seen.at.y}, skin().glyph("twa.options.current"), made.at({x, -seen.at.y}).style);

    return made;
}

// The table: Find with its purpose written inside while it is empty (`prompt`), the row for a word
// about the search, one of `notes`, and the list of the topics in their order. The list has a fixed
// width, the widest title with its indent, a cell, the mark of the topic shown and a cell before
// the line, or the widest note when that is wider, because a layout row gives its children what
// they ask for and a list without a width asks for all; and a fixed height, all its rows, so
// narrowing it moves nothing around it.
Contents::Contents(std::string prompt, const std::vector<std::string>& notes, std::vector<Topic> topics)
    : topics_(std::move(topics)) {
    std::string group;

    for (const Topic& one : topics_) {
        if (!one.group.empty() && one.group != group) {
            const auto heading = std::make_shared<talcite::ui::ListItem>(one.group);

            heading->enabled(false);

            rows_.push_back({std::nullopt, heading, nullptr});
        }

        group = one.group;

        const auto row = std::make_shared<TopicRow>((one.group.empty() ? "" : "  ") + one.title);

        rows_.push_back({one.key, row, row});
    }

    int widest = 0;

    for (const Row& one : rows_) widest = std::max(widest, talcite::measured(one.item->text()).wide + 3);

    for (const std::string& one : notes) widest = std::max(widest, talcite::measured(one).wide);

    list_ = std::make_shared<talcite::ui::List>(widest, static_cast<int>(rows_.size()));
    find_ = std::make_shared<talcite::ui::Field>(widest);

    note_ = std::make_shared<talcite::ui::Span>(std::string{" "});
    note_->role("twa.hint");
    note_->elide(talcite::ui::Elide::right);

    children().add(std::make_shared<Prompted>(find_, std::move(prompt)));
    children().add(note_);
    children().add(list_);

    filled();
}

// The topic of the row under the list's cursor; nothing on a group's heading or an empty list.
std::optional<std::string> Contents::pointed() const {
    const std::optional<std::size_t> at = list_->which();

    if (!at.has_value() || *at >= shown_rows_.size()) return std::nullopt;

    return shown_rows_[*at].key;
}

// Marks the topic as the one shown and puts the list's cursor on it, when the list holds it.
void Contents::show(const std::string& key) {
    shown_ = key;

    for (const std::vector<Row>* rows : {&rows_, &shown_rows_})
        for (const Row& one : *rows)
            if (one.topic) one.topic->shown(one.key == key);

    for (std::size_t at = 0; at < shown_rows_.size(); ++at)
        if (shown_rows_[at].key == key) list_->which(at);
}

// Narrows the list to these topics, in this order and without the groups' headings; nothing gives
// the whole table back.
void Contents::only(std::optional<std::vector<std::string>> keys) {
    only_ = std::move(keys);

    filled();
}

// The topics the list holds now, in its order.
std::vector<std::string> Contents::listed() const {
    std::vector<std::string> made;

    for (const Row& one : shown_rows_)
        if (one.key.has_value()) made.push_back(*one.key);

    return made;
}

// The word about the search under Find; an empty one leaves the row empty.
void Contents::note(const std::string& text) { note_->text(text.empty() ? std::string{" "} : text); }

// Puts the rows into the list: the whole table, or the topics it was narrowed to, each under its
// own title without the indent of its group.
void Contents::filled() {
    list_->children().clear();
    shown_rows_.clear();

    if (!only_.has_value()) {
        shown_rows_ = rows_;
    } else {
        for (const std::string& key : *only_) {
            const auto found = std::find_if(topics_.begin(), topics_.end(), [&key](const Topic& one) { return one.key == key; });

            if (found == topics_.end()) continue;

            const auto row = std::make_shared<TopicRow>(found->title);

            shown_rows_.push_back({key, row, row});
        }
    }

    for (const Row& one : shown_rows_) list_->children().add(one.item);

    show(shown_);
}

}
