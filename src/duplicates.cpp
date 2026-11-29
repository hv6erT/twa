#include "duplicates.hpp"

#include <algorithm>
#include <map>
#include <utility>

#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "library.hpp"
#include "said.hpp"

namespace twa {

// The films of the library at `root` of `files` that hold the same bytes, by their prints: the
// whole library walked (but its `.twa`), the samples read only of films whose size another film
// shares; each group of two or more, by its size, the largest first.
tal::Task<std::vector<Twins>> twins_in(tal::Port<tal::fs::Files> files, tal::Path root) {
    const std::vector<tal::fs::Entry> all = co_await files->walk(root);
    std::map<std::uint64_t, std::vector<tal::Path>> sized;

    for (const tal::fs::Entry& one : all) {
        if (one.type != tal::fs::Type::file || one.size == 0 || !video(one.where.name())) continue;

        if (under(root, one.where).rfind(std::string{den}, 0) == 0) continue;

        sized[one.size].push_back(one.where);
    }

    std::vector<Twins> made;

    for (auto& [size, alike] : sized) {
        if (alike.size() < 2) continue;

        std::map<std::string, std::vector<tal::Path>> printed;

        for (const tal::Path& one : alike) {
            try {
                const Print print = co_await print_of(files, one);

                printed[print_key(print)].push_back(one);
            } catch (const tal::Trouble&) {
            }
        }

        for (auto& [key, same] : printed)
            if (same.size() >= 2) made.push_back(Twins{size, std::move(same)});
    }

    std::sort(made.begin(), made.end(), [](const Twins& one, const Twins& other) { return one.size > other.size; });

    co_return made;
}

// The duplicates of the library at `root` of `files`, looked for in the background at once.
DuplicatesCard::DuplicatesCard(tal::Port<tal::fs::Files> files, tal::Path root) : files_(std::move(files)), root_(std::move(root)) { relook(); }

// Stops looking before the rest goes.
DuplicatesCard::~DuplicatesCard() { reads_.cancel(); }

// The card out of its record in a layout: its id and the root of its library.
std::shared_ptr<DuplicatesCard> DuplicatesCard::restored(tal::Port<tal::fs::Files> files, const tal::json::Value& record) {
    const tal::json::Value* root = record.kind() == tal::json::Kind::object ? record.find("root") : nullptr;
    auto made = std::make_shared<DuplicatesCard>(std::move(files), root != nullptr && root->kind() == tal::json::Kind::string ? tal::Path::restored(root->string()) : tal::Path{});

    made->named_from(record);

    return made;
}

// "Duplicates: " and the name of the library.
std::string DuplicatesCard::title() const { return said::prints::duplicates_title(std::string{root_.name()}); }

// The card as the layout keeps it: its kind and id and the root of its library.
tal::json::Value DuplicatesCard::saved() const {
    tal::json::Value made = recorded();

    made.put("root", std::string{root_.stored()});

    return made;
}

// A view of the card for a pane.
std::shared_ptr<View> DuplicatesCard::viewed() { return std::make_shared<DuplicatesView>(std::static_pointer_cast<DuplicatesCard>(shared_from_this())); }

// Looks again, in the background (`read`).
void DuplicatesCard::relook() {
    ++generation_;
    reading_ = true;

    Restated made;

    told(made);
    reads_.run(read(generation_));
}

// The duplicates of the library (`twins_in`); nothing once it was asked again (`generation`).
tal::Task<void> DuplicatesCard::read(std::uint64_t generation) {
    std::vector<Twins> got;

    try {
        got = co_await twins_in(files_, root_);
    } catch (const tal::Trouble&) {
    }

    if (generation != generation_) co_return;

    found_ = std::move(got);
    reading_ = false;

    Restated made;

    told(made);
}

// The lines of the card, given whole.
class DuplicatesView::Lines : public tal::Model {
public:
    [[nodiscard]] std::size_t rows() const override { return rows_.size(); }

    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override { return column == 0 ? rows_.at(row) : tal::Entry{}; }

    // Holds `made` in place of the lines there were.
    void set(std::vector<tal::Entry> made) {
        rows_ = std::move(made);
        told(tal::Changes{tal::Changes::Kind::reset});
    }

    // The text of the line `row`.
    [[nodiscard]] const std::string& text(std::size_t row) const { return rows_.at(row).text; }

private:
    std::vector<tal::Entry> rows_;
};

// The view of the card, in the class "duplicates": each group of the same bytes with how many and
// how large, its files under it, relative to the library; while it looks, that it looks.
DuplicatesView::DuplicatesView(std::shared_ptr<DuplicatesCard> card) : View(card), lines_(std::make_shared<Lines>()) {
    add_class("duplicates");
    table_ = &children().add<tal::Table>(lines_, std::vector<tal::Heading>{{std::string{}, tal::Share{1, 30}, tal::Edge::start}});
    table_->heading = false;
    hooks_.add(card->on<Restated>([this](Restated&) { shown(); }));
    shown();
}

// The focus goes to the lines.
void DuplicatesView::focus_in() { table_->focus(); }

// The texts of the lines, in order.
std::vector<std::string> DuplicatesView::lines() const {
    std::vector<std::string> made;

    for (std::size_t at = 0; at < lines_->rows(); ++at) made.push_back(lines_->text(at));

    return made;
}

// Shows the groups as the card stands.
void DuplicatesView::shown() {
    const auto& card = static_cast<const DuplicatesCard&>(this->card());
    std::vector<tal::Entry> made;
    const auto line = [&made](std::string text, std::string part) { made.push_back(tal::Entry{std::move(text), std::move(part), {}, tal::Elide::end, false}); };

    if (card.reading()) line(said::prints::duplicates_reading(), "hint");
    else if (card.found().empty()) line(said::prints::duplicates_none(), "hint");

    for (const Twins& one : card.found()) {
        line(said::prints::group(std::to_string(one.files.size()), tal::text::size(one.size)), "group");

        for (const tal::Path& file : one.files) line("    " + under(card.root(), file), {});
    }

    lines_->set(std::move(made));
}

}
