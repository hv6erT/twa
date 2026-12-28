#include "options.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <string_view>
#include <utility>

#include "tal/controls.hpp"
#include "tal/crypto.hpp"
#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/secrets.hpp"
#include "tal/text.hpp"
#include "tal/views.hpp"

#include "comicsources.hpp"
#include "console.hpp"
#include "founding.hpp"
#include "hearing.hpp"
#include "library.hpp"
#include "optionsheet.hpp"
#include "said.hpp"
#include "suggestions.hpp"
#include "tiles.hpp"

namespace twa {

namespace {

// How many of `lessons` say that a title is kept.
std::size_t lessons_kept(const std::vector<KeepLesson>& lessons) {
    return static_cast<std::size_t>(std::count_if(lessons.begin(), lessons.end(), [](const KeepLesson& one) { return one.kept; }));
}

// The day and the month of a date written "2026-12-09", as "9.12"; the date itself for anything
// else.
std::string day_month(const std::string& date) {
    if (date.size() != 10 || date[4] != '-' || date[7] != '-') return date;

    const int month = std::atoi(date.substr(5, 2).c_str());
    const int day = std::atoi(date.substr(8, 2).c_str());

    return month > 0 && day > 0 ? std::to_string(day) + "." + std::to_string(month) : date;
}

// How wide the tree of the parts is, and how wide with its icons alone.
constexpr int parts_wide = 24;
constexpr int parts_slim = 4;

// Below how many columns the view shows the icons of the parts alone.
constexpr int narrow_below = 100;

// What a source is dragged by, before its box.
constexpr std::string_view grip = "⠿ ";

// The size the choice of sizes shows as an example.
constexpr std::uint64_t sample_size = 1234567;

// Where a part stands in the tree: its group (`group_names`), whether it is a part of the library
// under "This library", and the glyph of its icon.
struct PartPlace {
    OptionsPart part;
    std::size_t group;
    bool sub;
    std::string_view icon;
};

constexpr std::array<PartPlace, 15> places{{
    {OptionsPart::look, 0, false, "options.look"},
    {OptionsPart::language, 0, false, "options.language"},
    {OptionsPart::layouts, 1, false, "options.layouts"},
    {OptionsPart::panes, 1, false, "options.panes"},
    {OptionsPart::keys, 1, false, "options.keys"},
    {OptionsPart::removing, 2, false, "options.removing"},
    {OptionsPart::opening, 2, false, "options.opening"},
    {OptionsPart::journal, 2, false, "options.journal"},
    {OptionsPart::console, 2, false, "options.console"},
    {OptionsPart::library, 3, false, "options.library"},
    {OptionsPart::sources, 3, true, "options.library"},
    {OptionsPart::sieve, 3, true, "options.library"},
    {OptionsPart::furnish, 3, true, "options.library"},
    {OptionsPart::reading, 3, false, "options.reading"},
    {OptionsPart::network, 4, false, "options.network"},
}};

// The place of `one` in the tree.
const PartPlace& place_of(OptionsPart one) {
    for (const PartPlace& each : places)
        if (each.part == one) return each;

    return places.front();
}

// The name of the group `at` of the tree.
std::string group_named(std::size_t at) {
    switch (at) {
        case 0: return said::options::groups::look();
        case 1: return said::options::groups::screen();
        case 2: return said::options::groups::files();
        case 3: return said::options::groups::library();
        default: return said::options::groups::system();
    }
}

// The name of the part `one`.
std::string part_named(OptionsPart one) {
    switch (one) {
        case OptionsPart::look: return said::options::look();
        case OptionsPart::language: return said::options::language();
        case OptionsPart::layouts: return said::options::layouts();
        case OptionsPart::panes: return said::options::panes();
        case OptionsPart::removing: return said::options::removing();
        case OptionsPart::library: return said::options::this_library();
        case OptionsPart::network: return said::options::network();
        case OptionsPart::keys: return said::options::keys();
        case OptionsPart::opening: return said::options::opening();
        case OptionsPart::journal: return said::options::journal();
        case OptionsPart::console: return said::options::console();
        case OptionsPart::reading: return said::options::reading();
        case OptionsPart::sources: return said::sources::heading();
        case OptionsPart::sieve: return said::options::sieve::heading();
        case OptionsPart::furnish: return said::options::furnishing();
    }

    return {};
}

// What the part `one` is for, in a sentence.
std::string part_about(OptionsPart one) {
    switch (one) {
        case OptionsPart::look: return said::options::about::look();
        case OptionsPart::language: return said::options::about::language();
        case OptionsPart::layouts: return said::options::about::layouts();
        case OptionsPart::panes: return said::options::about::panes();
        case OptionsPart::removing: return said::options::about::removing();
        case OptionsPart::library: return said::options::about::library();
        case OptionsPart::network: return said::options::about::network();
        case OptionsPart::keys: return said::options::about::keys();
        case OptionsPart::opening: return said::options::about::opening();
        case OptionsPart::journal: return said::options::about::journal();
        case OptionsPart::console: return said::options::about::console();
        case OptionsPart::reading: return said::options::about::reading();
        case OptionsPart::sources: return said::options::about::sources();
        case OptionsPart::sieve: return said::options::about::sieve();
        case OptionsPart::furnish: return said::options::about::furnish();
    }

    return {};
}

// The keys of the part `one`, for the line at the bottom of the view.
std::string part_keys(OptionsPart one) {
    switch (one) {
        case OptionsPart::look: return said::options::keyline::look();
        case OptionsPart::language: return said::options::keyline::language();
        case OptionsPart::layouts: return said::options::keyline::layouts();
        case OptionsPart::panes: return said::options::keyline::panes();
        case OptionsPart::removing: return said::options::keyline::removing();
        case OptionsPart::library: return said::options::keyline::library();
        case OptionsPart::network: return said::options::keyline::network();
        case OptionsPart::keys: return said::options::keyline::keys();
        case OptionsPart::opening: return said::options::keyline::opening();
        case OptionsPart::journal: return said::options::keyline::journal();
        case OptionsPart::console: return said::options::keyline::console();
        case OptionsPart::reading: return said::options::keyline::reading();
        case OptionsPart::sources: return said::options::keyline::sources();
        case OptionsPart::sieve: return said::options::keyline::sieve();
        case OptionsPart::furnish: return said::options::keyline::furnish();
    }

    return {};
}

// Rows of entries given whole; a new set tells `Changes`.
class Rows : public tal::Model {
public:
    [[nodiscard]] std::size_t rows() const override { return rows_.size(); }

    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override {
        const std::vector<tal::Entry>& one = rows_.at(row);

        return column < one.size() ? one[column] : tal::Entry{};
    }

    // Holds `made` in place of the rows there were.
    void set(std::vector<std::vector<tal::Entry>> made) {
        rows_ = std::move(made);
        tell(tal::Changes{tal::Changes::Kind::reset});
    }

private:
    std::vector<std::vector<tal::Entry>> rows_;
};

// An entry of `text` in the part `part`.
tal::Entry entry_of(std::string text, std::string part = {}) { return tal::Entry{std::move(text), std::move(part), {}, tal::Elide::end, false}; }

// A line from top to bottom, in the look of the part "edge" of the class "options", between the
// tree of the parts and the part chosen.
class Upright : public tal::Node {
public:
    Upright() { set_classes({"options"}); }

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override {
        (void)room;

        return tal::Size{1, 0};
    }

    void paint(tal::Canvas& onto) const override {
        for (int y = 0; y < onto.size().high; ++y) (void)onto.put({0, y}, glyph("line.thin.upright"), look("edge"));
    }
};

// A table whose click on a row also tells `Clicked` with the row and the column of the click inside
// it, after the table made the row current; as high as it has rows.
struct Clicked : tal::Event {
    Clicked(std::size_t at, int across) : row(at), x(across) {}

    std::size_t row;
    int x;
};

class RowsTable : public tal::Table {
public:
    using tal::Table::Table;

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override {
        const int high = static_cast<int>(model().rows()) + (*heading ? 1 : 0);

        return tal::Size{room.least.wide, std::clamp(high, room.least.high, std::max(room.most.high, room.least.high))};
    }

    void click_row(std::size_t row, int x) override {
        tal::Table::click_row(row, x);

        Clicked made{row, x};

        notify(made);
    }
};

// The tree of the parts, in the class "parts": the names of the groups (the part "group") and under
// each its parts, an icon before each name, the parts of a library a step in; narrow, the icons
// alone. The rows are written again when the glyphs change, so the icons follow letters only.
class PartsTree : public tal::List {
public:
    explicit PartsTree(std::shared_ptr<Rows> rows) : tal::List(rows), rows_(std::move(rows)) {
        add_class("parts");

        hooks_.add(on<tal::Arranged>([this](tal::Arranged&) {
            if (icons_ != glyph("options.look")) fill_rows();
        }));
    }

    // The parts whose words hold `wanted` (folded), under their groups; all of them for nothing.
    void narrow(std::string wanted) {
        wanted_ = std::move(wanted);
        fill_rows();
    }

    // Icons alone (`on`) or icons and names.
    void set_slim(bool on) {
        if (on == slim_) return;

        slim_ = on;
        fill_rows();
        relayout();
    }

    [[nodiscard]] bool slim() const { return slim_; }

    // The part on `row`, none for the name of a group.
    [[nodiscard]] std::optional<OptionsPart> part(std::size_t row) const { return row < parts_.size() ? parts_[row] : std::nullopt; }

    // The row of `one`, if the tree shows it.
    [[nodiscard]] std::optional<std::size_t> row(OptionsPart one) const {
        for (std::size_t at = 0; at < parts_.size(); ++at)
            if (parts_[at] == one) return at;

        return std::nullopt;
    }

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override { return tal::Size{slim_ ? parts_slim : parts_wide, std::max(room.least.high, static_cast<int>(parts_.size()))}; }

private:
    // Whether the words of `one` hold what is looked for.
    [[nodiscard]] bool matches(const PartPlace& one) const {
        if (wanted_.empty()) return true;

        const std::string words = part_named(one.part) + " " + part_about(one.part) + " " + part_keys(one.part) + " " + group_named(one.group);

        return tal::text::folded(words).find(wanted_) != std::string::npos;
    }

    // The rows as the parts, what is looked for and the width stand.
    void fill_rows() {
        std::vector<std::vector<tal::Entry>> made;
        std::optional<std::size_t> group;

        icons_ = std::string{glyph("options.look")};
        parts_.clear();

        for (const PartPlace& one : places) {
            if (!matches(one)) continue;

            if (!slim_ && group != one.group) {
                made.push_back({entry_of(group_named(one.group), "group")});
                parts_.push_back(std::nullopt);
            }

            group = one.group;

            const std::string icon{glyph(one.icon)};
            std::string text = slim_ ? (one.sub ? "  " : " ") + icon : (one.sub ? "   " : " ") + icon + " " + part_named(one.part);

            made.push_back({entry_of(std::move(text))});
            parts_.push_back(one.part);
        }

        if (parts_.empty()) {
            made.push_back({entry_of(said::options::found_none(), "hint")});
            parts_.push_back(std::nullopt);
        }

        rows_->set(std::move(made));
    }

    std::shared_ptr<Rows> rows_;
    std::vector<std::optional<OptionsPart>> parts_;
    std::string wanted_;
    std::string icons_;
    bool slim_ = false;
    tal::Hooks hooks_;
};

// Whether `key` is a letter typed without Ctrl and Alt.
bool typed(const tal::Key& key) { return key.letter() != 0 && !key.mods().ctrl && !key.mods().alt; }

// A step of a number set with ← and →: by ones to 99, by tens to 999, and so on.
int step_of(int value) {
    int step = 1;

    for (int at = value; at >= 100; at /= 10) step *= 10;

    return step;
}

}

// A part of the view of the options: a column of groups that scrolls (`Viewport`, a bar beside
// it), or one that fills its room without scrolling for the parts whose lists scroll themselves.
// It knows the places of the focus in it, in order (`stop`): ↑ on the first line of a list and ↓ on
// its last go to the place before and after, as they do in a field; the place in focus stays in
// sight. It follows the options as they change (`refresh`).
class OptionsView::Part : public tal::Column {
public:
    Part(OptionsCard& card, bool scrolled) : card_(card) {
        if (scrolled) {
            tal::Row& row = children().add<tal::Row>(0);

            row.set_share(tal::Share{1, 1});
            viewport_ = &row.children().add<Viewport>();
            viewport_->set_share(tal::Share{1, 1});
            body_ = &viewport_->children().add<tal::Column>();
            (void)row.children().add<tal::Scroll>(*viewport_);
        } else {
            body_ = this;
        }

        hooks_.add(on<tal::KeyEvent>([this](tal::KeyEvent& what) {
            const tal::Code code = what.key.mods() == tal::Mods{} ? what.key.code() : tal::Code::none;

            if (code != tal::Code::up && code != tal::Code::down) return;

            tal::Node* from = stop_of(what.target());

            if (from == nullptr || dynamic_cast<tal::List*>(from) != nullptr || dynamic_cast<Tiles*>(from) != nullptr) return;

            what.take();
            move_focus(*from, code == tal::Code::up);
        }));
    }

    // The focus goes to the first place of the part, its cursor where it stood.
    virtual void focus_in() {
        if (!stops_.empty()) stops_.front()->focus();
    }

    virtual void refresh() = 0;

    // The list of the part in focus, else its first.
    [[nodiscard]] tal::List* list() const { return found<tal::List>(); }

    // The field of the part in focus, else its first.
    [[nodiscard]] tal::Field* field() const { return found<tal::Field>(); }

    // The tiles of the part, if it has them.
    [[nodiscard]] Tiles* tiles() const { return found<Tiles>(); }

    // The sheets of the part, in order.
    [[nodiscard]] std::vector<OptionSheet*> sheets() const {
        std::vector<OptionSheet*> made;

        for (tal::Node* one : stops_)
            if (auto* sheet = dynamic_cast<OptionSheet*>(one)) made.push_back(sheet);

        return made;
    }

protected:
    [[nodiscard]] Options& options() const { return card_.options(); }

    // A group titled `title` at the end of the part.
    OptionGroup& group(std::string title) { return body_->children().add<OptionGroup>(std::move(title)); }

    // A sheet at the end of `in`, a place of the focus.
    OptionSheet& sheet(tal::Node& in) {
        OptionSheet& made = in.children().add<OptionSheet>();

        stop(made);

        return made;
    }

    // A hint of `text` at the end of `in`, wrapped.
    tal::Label& hint(tal::Node& in, std::string text) {
        tal::Label& made = in.children().add<tal::Label>(std::move(text));

        made.add_class("hint");
        made.wrap = true;

        return made;
    }

    // Makes `one` a place of the focus, after those there are (`first`: before them).
    void stop(tal::Node& one, bool first = false) {
        if (first) stops_.insert(stops_.begin(), &one);
        else stops_.push_back(&one);

        if (viewport_ != nullptr) viewport_->watch(one);

        if (auto* made = dynamic_cast<OptionSheet*>(&one)) {
            hooks_.add(made->on<SheetLeft>([this, made](SheetLeft& what) { move_focus(*made, what.up); }));

            return;
        }

        if (auto* list = dynamic_cast<tal::List*>(&one))
            hooks_.add(list->on<tal::KeyEvent>([this, list](tal::KeyEvent& what) {
                const tal::Code code = what.key.mods() == tal::Mods{} ? what.key.code() : tal::Code::none;
                const std::size_t many = list->model().rows();

                if ((code == tal::Code::up && *list->current == 0) || (code == tal::Code::down && *list->current + 1 >= many)) {
                    what.take();
                    move_focus(*list, code == tal::Code::up);
                }
            }));
    }

    OptionsCard& card_;
    tal::Node* body_ = nullptr;
    tal::Hooks hooks_;

private:
    // The place of the focus `one` lies in, if any.
    [[nodiscard]] tal::Node* stop_of(tal::Node& one) const {
        for (tal::Node* at = &one; at != nullptr && at != this; at = at->parent())
            if (std::find(stops_.begin(), stops_.end(), at) != stops_.end()) return at;

        return nullptr;
    }

    // The place of the focus in `T` that has the focus, else the first.
    template <typename T>
    [[nodiscard]] T* found() const {
        T* first = nullptr;

        for (tal::Node* one : stops_) {
            auto* made = dynamic_cast<T*>(one);

            if (made == nullptr) continue;

            if (made->focused()) return made;

            if (first == nullptr) first = made;
        }

        return first;
    }

    // The focus from `from` to the place before (`up`) or after it, if there is one.
    void move_focus(tal::Node& from, bool up) {
        const auto at = std::find(stops_.begin(), stops_.end(), &from);

        if (at == stops_.end()) return;

        const auto index = static_cast<std::size_t>(at - stops_.begin());

        if ((up && index == 0) || (!up && index + 1 >= stops_.size())) return;

        enter(*stops_[up ? index - 1 : index + 1], up);
    }

    // The focus on `one`, a list on its last line when it is entered from below, else its first.
    void enter(tal::Node& one, bool below) {
        if (auto* list = dynamic_cast<tal::List*>(&one); list != nullptr && list->model().rows() > 0) list->current = below ? list->model().rows() - 1 : 0;

        one.focus();
    }

    Viewport* viewport_ = nullptr;
    std::vector<tal::Node*> stops_;
};

// The look: the skins as thumbnails (`SkinTiles`) with a bar beside them where they do not all fit,
// then the icons: Unicode or letters only. The cursor on a skin shows it on the whole screen on
// trial (`Options::try_skin`); Enter, Space or a click chooses it. Leaving the thumbnails gives up
// the trial, the cursor back on the skin chosen.
class OptionsView::Look : public Part {
public:
    explicit Look(OptionsCard& card) : Part(card, false) {
        OptionGroup& skins = group(said::options::skin());

        skins.set_share(tal::Share{1, 3});

        tal::Row& row = skins.children().add<tal::Row>(1);

        row.set_share(tal::Share{1, 3});
        tiles_ = &row.children().add<SkinTiles>(options());
        tiles_->set_share(tal::Share{1, 0});
        (void)row.children().add<tal::Scroll>(*tiles_);
        stop(*tiles_);

        OptionGroup& icons = group(said::options::icons());

        icons_ = &sheet(icons);
        hint(icons, said::options::icons_hint());
        refresh();

        hooks_.add(tiles_->on<tal::Changed>([this](tal::Changed& what) {
            if (!what.of(tiles_->at)) return;

            const std::string& name = options().skins().all()[*tiles_->at].name;

            options().try_skin(name == options().skins().named(options().skin()).name ? std::nullopt : std::optional<std::string>{name});
        }));
        hooks_.add(tiles_->on<TileChosen>([this](TileChosen& what) { options().set_skin(options().skins().all()[what.which].name); }));
        hooks_.add(tiles_->on<tal::Blurred>([this](tal::Blurred&) {
            options().try_skin(std::nullopt);
            refresh();
        }));
        hooks_.add(icons_->on<LineChosen>([this](LineChosen& what) { options().set_unicode(what.row == 0); }));
    }

    // The cursor on the skin chosen while no other is on trial, the captions and the icons as they
    // stand.
    void refresh() override {
        if (!options().tried()) {
            const std::vector<Skin>& all = options().skins().all();
            const std::string& chosen = options().skins().named(options().skin()).name;

            for (std::size_t which = 0; which < all.size(); ++which)
                if (all[which].name == chosen) tiles_->at = which;
        }

        tiles_->refresh();

        const bool unicode = options().unicode();

        icons_->set_lines({OptionLine{OptionLine::Kind::pick, said::options::icons_unicode(), {}, unicode, {}}, OptionLine{OptionLine::Kind::pick, said::options::icons_letters(), {}, !unicode, {}}});
    }

private:
    SkinTiles* tiles_ = nullptr;
    OptionSheet* icons_ = nullptr;
};

// The language: "System" (with the language twa speaks for it now) and the languages, twa's and the
// person's (`Options::translations`), each in its own language, the one chosen picked, with what a
// file of the person's does to it (how much of a language of their own it translates, how many
// texts it changes in one of twa's); the files that were not read, and why. Then the person's own
// translations: "Save the template" and "Fill in missing" (`OptionAsked`), where the files lie and
// what the two do.
class OptionsView::Language : public Part {
public:
    explicit Language(OptionsCard& card) : Part(card, true) {
        OptionGroup& spoken = group(said::options::language());

        languages_ = &sheet(spoken);
        hint(spoken, said::options::language_note());
        unread_ = &body_->children().add<tal::Column>();

        OptionGroup& own = group(said::options::own_texts());

        actions_ = &sheet(own);
        actions_->set_lines({OptionLine{OptionLine::Kind::action, said::options::keep_template(), {}, false, {}}, OptionLine{OptionLine::Kind::action, said::options::fill(), {}, false, {}}});
        where_ = &hint(own, {});
        hint(own, said::options::texts_english());
        fill_hint_ = &hint(own, {});
        refresh();

        for (std::size_t row = 0; row < codes().size(); ++row)
            if (codes()[row] == options().language()) languages_->current = row;

        hooks_.add(languages_->on<LineChosen>([this](LineChosen& what) { choose_language(what.row); }));
        hooks_.add(actions_->on<LineChosen>([this](LineChosen& what) {
            if (what.row == 0) card_.ask(OptionAsked::What::sample, {});
            else card_.ask(OptionAsked::What::fill, own_chosen());
        }));
    }

    // The lines as the language chosen and the files stand, the files not read, and the hints.
    void refresh() override {
        const Translations& all = options().translations();
        const std::string now = options().language();
        const std::string system = all.system();
        std::string system_name = system;
        std::vector<OptionLine> made;

        for (const Translation& one : all.all())
            if (one.code == system) system_name = one.name;

        made.push_back(OptionLine{OptionLine::Kind::pick, said::options::system(system_name), {}, now == "auto", {}});

        for (const Translation& one : all.all()) {
            std::string name = one.name;
            const std::string what = one.own ? said::options::own_share(std::to_string(share_of(one))) : !one.file.empty() ? said::options::file_changes(one.texts, one.file, std::to_string(one.texts)) : std::string{};

            if (!what.empty()) name += " · " + what;

            if (one.own) name += " · " + one.file;

            made.push_back(OptionLine{OptionLine::Kind::pick, std::move(name), {}, now == one.code, {}});
        }

        languages_->set_lines(std::move(made));
        unread_->children().clear();

        if (!all.troubles().empty()) {
            OptionGroup& troubles = unread_->children().add<OptionGroup>(said::options::unread());

            for (const TranslationTrouble& one : all.troubles()) hint(troubles, said::options::unread_line(one.file, one.why)).add_class("warn");
        }

        const tal::Path folder = texts_folder(options());

        where_->text = said::options::texts_hint(folder.empty() ? std::string{"texts"} : folder.text());

        const std::string own = own_chosen();
        std::size_t missing = 0;

        if (!own.empty()) (void)all.filled(own, missing);

        fill_hint_->text = own.empty() ? said::options::fill_none(std::string{template_file}) : said::options::fill_hint(std::string{template_file}, all.find(own)->file, std::to_string(missing));
    }

private:
    // The codes of the lines: "auto" for the system's, then the languages'.
    [[nodiscard]] std::vector<std::string> codes() const {
        std::vector<std::string> made{"auto"};

        for (const Translation& one : options().translations().all()) made.push_back(one.code);

        return made;
    }

    // The code of the language spoken when it is one of the person's own, else empty.
    [[nodiscard]] std::string own_chosen() const {
        const Translations& all = options().translations();
        const std::string now = options().language() == "auto" ? all.system() : options().language();
        const Translation* one = all.find(now);

        return one != nullptr && one->own ? now : std::string{};
    }

    // Chooses the language of the line `row`.
    void choose_language(std::size_t row) {
        const std::vector<std::string> all = codes();

        if (row < all.size()) options().set_language(all[row]);
    }

    OptionSheet* languages_ = nullptr;
    OptionSheet* actions_ = nullptr;
    tal::Column* unread_ = nullptr;
    tal::Label* where_ = nullptr;
    tal::Label* fill_hint_ = nullptr;
};

// The layouts: the layouts in order as tiles (`LayoutTiles`), a bar beside them where they do not
// all fit. Enter, Space or a click offers a layout or not, Alt with an arrow moves it earlier (← ↑)
// or later (→ ↓), and so does carrying it with the mouse (`Tiles::reorderable`).
class OptionsView::Layouts : public Part {
public:
    explicit Layouts(OptionsCard& card) : Part(card, false) {
        OptionGroup& offered = group(said::options::offered());

        offered.set_share(tal::Share{1, 3});

        tal::Row& row = offered.children().add<tal::Row>(1);

        row.set_share(tal::Share{1, 3});
        tiles_ = &row.children().add<LayoutTiles>(options());
        tiles_->set_share(tal::Share{1, 0});
        tiles_->reorderable = true;
        (void)row.children().add<tal::Scroll>(*tiles_);
        stop(*tiles_);

        hooks_.add(tiles_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
            const tal::Code code = what.key.code();
            const bool earlier = code == tal::Code::up || code == tal::Code::left;
            const std::size_t now = *tiles_->at;

            if (what.key.mods() != tal::Mods{.alt = true} || (!earlier && code != tal::Code::down && code != tal::Code::right)) return;

            what.take();

            if (options().shift(now, earlier)) tiles_->at = earlier ? now - 1 : now + 1;
        }));
        hooks_.add(tiles_->on<TileChosen>([this](TileChosen& what) { (void)options().toggle(what.which); }));
        hooks_.add(tiles_->on<tal::Reordered>([this](tal::Reordered& what) { (void)options().move_layout(what.from, what.to); }));
    }

    // The tiles as the options give the layouts.
    void refresh() override { tiles_->refresh(); }

private:
    LayoutTiles* tiles_ = nullptr;
};

// A part of choices in groups. The panes and cards: what twa restores at the start; what a new card
// shows, its order, whether it falls and folders first; hidden files, sizes in units or bytes and
// the columns of a folder; what this computer shows (its folders, the folders visited most and how
// many) and the folders visited most forgotten; the kind of link made. The trash and erasing:
// whether Del and Shift+Del ask, and what a place without a trash does. A pick is one of its group,
// a toggle on or off, a choice steps through its values with ← → (or Space and Enter, forward).
class OptionsView::Choices : public Part {
public:
    Choices(OptionsCard& card, OptionsPart part) : Part(card, true) {
        if (part == OptionsPart::panes) add_panes();
        else add_removing();

        for (Block& one : blocks_) {
            hooks_.add(one.sheet->on<LineChosen>([this, &one](LineChosen& what) {
                if (what.row < one.items.size()) choose(one.items[what.row].pick, 1);
            }));
            hooks_.add(one.sheet->on<LineStepped>([this, &one](LineStepped& what) {
                if (what.row < one.items.size()) choose(one.items[what.row].pick, what.by);
            }));
        }

        refresh();
    }

    // The lines as the options stand, and the key of hidden files as the options give it.
    void refresh() override {
        if (hidden_key_ != nullptr) {
            const std::optional<tal::Key> key = options().key("hidden");

            hidden_key_->text = key ? said::options::choices::hidden_key(tal::to_string(*key)) : std::string{};
        }

        for (Block& one : blocks_) {
            std::vector<OptionLine> made;

            for (const Item& item : one.items) made.push_back(OptionLine{item.kind, item.name, valued(item.pick), on(item.pick), {}});

            one.sheet->set_lines(std::move(made));
        }
    }

private:
    enum class Pick {
        restored_all,
        restored_folders,
        restored_none,
        start_current,
        start_home,
        start_computer,
        hidden,
        size,
        modified,
        created,
        attributes,
        sizes,
        order,
        down,
        folders_first,
        system_folders,
        frequent,
        frequent_count,
        frequent_clear,
        trash_asks,
        erase_asks,
        trashless_ask,
        trashless_skip,
        trashless_erase,
        links_shortcut,
        links_symbolic,
    };

    struct Item {
        OptionLine::Kind kind;
        Pick pick;
        std::string name;
    };

    struct Block {
        OptionSheet* sheet;
        std::vector<Item> items;
    };

    // `name` and `hint` joined, or `name` alone.
    static std::string joined(std::string name, const std::string& hint) { return hint.empty() ? name : name + " · " + hint; }

    // The groups of the panes and cards; that of links only where the system makes more than one
    // kind.
    void add_panes() {
        OptionGroup& restored = group(said::options::choices::restored());

        blocks_.push_back(Block{&sheet(restored),
                                {Item{OptionLine::Kind::pick, Pick::restored_all, joined(said::options::choices::restored_all(), said::options::choices::restored_all_hint())},
                                 Item{OptionLine::Kind::pick, Pick::restored_folders, joined(said::options::choices::restored_folders(), said::options::choices::restored_folders_hint())},
                                 Item{OptionLine::Kind::pick, Pick::restored_none, said::options::choices::restored_none()}}});
        hint(restored, said::options::choices::restored_note());

        OptionGroup& card = group(said::options::choices::card());

        blocks_.push_back(Block{&sheet(card),
                                {Item{OptionLine::Kind::pick, Pick::start_current, said::options::choices::card_shows(said::options::choices::start_current())},
                                 Item{OptionLine::Kind::pick, Pick::start_home, said::options::choices::card_shows(said::options::choices::start_home())},
                                 Item{OptionLine::Kind::pick, Pick::start_computer, said::options::choices::card_shows(said::folder::computer())},
                                 Item{OptionLine::Kind::choice, Pick::order, said::options::choices::order_line()},
                                 Item{OptionLine::Kind::toggle, Pick::down, said::options::choices::down()},
                                 Item{OptionLine::Kind::toggle, Pick::folders_first, joined(said::options::choices::folders_first(), said::options::choices::folders_hint())}}});

        OptionGroup& folder = group(said::options::choices::folder());

        blocks_.push_back(Block{&sheet(folder),
                                {Item{OptionLine::Kind::toggle, Pick::hidden, said::options::choices::hidden()},
                                 Item{OptionLine::Kind::choice, Pick::sizes, said::options::choices::sizes_line()},
                                 Item{OptionLine::Kind::toggle, Pick::size, said::options::choices::column(said::folder::size())},
                                 Item{OptionLine::Kind::toggle, Pick::modified, said::options::choices::column(said::folder::modified())},
                                 Item{OptionLine::Kind::toggle, Pick::created, said::options::choices::column(said::folder::created())},
                                 Item{OptionLine::Kind::toggle, Pick::attributes, joined(said::options::choices::column(said::folder::attributes()), said::options::choices::attributes_hint())}}});

        hidden_key_ = &hint(folder, {});
        hint(folder, said::options::choices::columns_note());

        OptionGroup& computer = group(said::options::choices::computer());

        blocks_.push_back(Block{&sheet(computer),
                                {Item{OptionLine::Kind::toggle, Pick::system_folders, said::options::choices::system_folders()},
                                 Item{OptionLine::Kind::toggle, Pick::frequent, said::options::choices::frequent()},
                                 Item{OptionLine::Kind::choice, Pick::frequent_count, said::options::choices::frequent_count()},
                                 Item{OptionLine::Kind::action, Pick::frequent_clear, said::options::choices::frequent_clear()}}});
        hint(computer, said::options::choices::frequent_note());

        if (Options::link_kinds().size() < 2) return;

        OptionGroup& links = group(said::options::choices::links());

        blocks_.push_back(Block{&sheet(links),
                                {Item{OptionLine::Kind::pick, Pick::links_shortcut, joined(said::options::choices::links_shortcut(), said::options::choices::links_shortcut_hint())},
                                 Item{OptionLine::Kind::pick, Pick::links_symbolic, joined(said::options::choices::links_symbolic(), said::options::choices::links_symbolic_hint())}}});
    }

    // The groups of the trash and erasing, with the keys of Del and Shift+Del as the options give
    // them.
    void add_removing() {
        const auto keyed = [this](std::string_view id) {
            const std::optional<tal::Key> key = options().key(id);

            return key ? tal::to_string(*key) : std::string{"—"};
        };

        OptionGroup& asks = group(said::options::choices::asks());

        blocks_.push_back(Block{&sheet(asks),
                                {Item{OptionLine::Kind::toggle, Pick::trash_asks, joined(said::options::choices::trash(keyed("trash")), said::options::choices::trash_asks())},
                                 Item{OptionLine::Kind::toggle, Pick::erase_asks, joined(said::options::choices::erase(keyed("erase")), said::options::choices::erase_asks())}}});

        OptionGroup& trashless = group(said::options::choices::trashless());

        blocks_.push_back(Block{&sheet(trashless),
                                {Item{OptionLine::Kind::pick, Pick::trashless_ask, said::options::choices::trashless_ask()},
                                 Item{OptionLine::Kind::pick, Pick::trashless_skip, joined(said::options::choices::trashless_skip(), said::options::choices::skip_hint())},
                                 Item{OptionLine::Kind::pick, Pick::trashless_erase, joined(said::options::choices::trashless_erase(), said::options::choices::erase_hint())}}});
    }

    // Whether `one` is on, as the options stand.
    [[nodiscard]] bool on(Pick one) const {
        const Listing shown = options().listing();
        const Sorting order = options().sorting();

        switch (one) {
            case Pick::restored_all: return options().restored() == Restored::all;
            case Pick::restored_folders: return options().restored() == Restored::folders;
            case Pick::restored_none: return options().restored() == Restored::none;
            case Pick::start_current: return options().card_start() == CardStart::current;
            case Pick::start_home: return options().card_start() == CardStart::home;
            case Pick::start_computer: return options().card_start() == CardStart::computer;
            case Pick::hidden: return shown.hidden;
            case Pick::size: return shown.columns.size;
            case Pick::modified: return shown.columns.modified;
            case Pick::created: return shown.columns.created;
            case Pick::attributes: return shown.columns.attributes;
            case Pick::down: return order.down;
            case Pick::folders_first: return shown.folders_first;
            case Pick::system_folders: return shown.system_folders;
            case Pick::frequent: return shown.frequent;
            case Pick::trash_asks: return options().trash_asks();
            case Pick::erase_asks: return options().erase_asks();
            case Pick::trashless_ask: return options().trashless() == Trashless::ask;
            case Pick::trashless_skip: return options().trashless() == Trashless::skip;
            case Pick::trashless_erase: return options().trashless() == Trashless::erase;
            case Pick::links_shortcut: return options().link_kind() == LinkKind::shortcut;
            case Pick::links_symbolic: return options().link_kind() == LinkKind::symbolic;
            case Pick::sizes:
            case Pick::order:
            case Pick::frequent_count:
            case Pick::frequent_clear: break;
        }

        return false;
    }

    // The value of a choice: the order of a new card, or sizes in units or bytes with an example.
    [[nodiscard]] std::string valued(Pick one) const {
        if (one == Pick::order) {
            switch (options().sorting().by) {
                case Order::name: return said::options::choices::by_name();
                case Order::size: return said::options::choices::by_size();
                case Order::modified: return said::options::choices::by_modified();
                case Order::created:
                case Order::title:
                case Order::year:
                case Order::extent:
                case Order::format:
                case Order::origin:
                case Order::thrown:
                case Order::series:
                case Order::narrator: break;
            }
        }

        if (one == Pick::frequent_count) return std::to_string(options().listing().frequent_count);

        if (one == Pick::sizes)
            return options().listing().bytes ? said::options::choices::bytes() + " (" + tal::text::number(static_cast<double>(sample_size), 0) + ")"
                                             : said::options::choices::units() + " (" + tal::text::size(sample_size) + ")";

        return {};
    }

    // Chooses `one`: one of a group, another state of a toggle, or a choice stepped by `by`.
    void choose(Pick one, int by) {
        Listing shown = options().listing();
        Sorting order = options().sorting();

        switch (one) {
            case Pick::restored_all: options().set_restored(Restored::all); return;
            case Pick::restored_folders: options().set_restored(Restored::folders); return;
            case Pick::restored_none: options().set_restored(Restored::none); return;
            case Pick::start_current: options().set_card_start(CardStart::current); return;
            case Pick::start_home: options().set_card_start(CardStart::home); return;
            case Pick::start_computer: options().set_card_start(CardStart::computer); return;
            case Pick::hidden: shown.hidden = !shown.hidden; break;
            case Pick::size: shown.columns.size = !shown.columns.size; break;
            case Pick::modified: shown.columns.modified = !shown.columns.modified; break;
            case Pick::created: shown.columns.created = !shown.columns.created; break;
            case Pick::attributes: shown.columns.attributes = !shown.columns.attributes; break;
            case Pick::sizes: shown.bytes = !shown.bytes; break;
            case Pick::order: {
                constexpr std::array<Order, 3> all{Order::name, Order::size, Order::modified};
                const auto at = static_cast<int>(std::find(all.begin(), all.end(), order.by) - all.begin());

                order.by = all[static_cast<std::size_t>(((at + by) % 3 + 3) % 3)];
                options().set_sorting(order);

                return;
            }
            case Pick::down: order.down = !order.down; options().set_sorting(order); return;
            case Pick::folders_first: shown.folders_first = !shown.folders_first; break;
            case Pick::system_folders: shown.system_folders = !shown.system_folders; break;
            case Pick::frequent: shown.frequent = !shown.frequent; break;
            case Pick::frequent_count: shown.frequent_count = std::clamp(shown.frequent_count + by, 1, 12); break;
            case Pick::frequent_clear: card_.ask(OptionAsked::What::unvisited, {}); return;
            case Pick::trash_asks: options().set_trash_asks(!options().trash_asks()); return;
            case Pick::erase_asks: options().erase_asks(!options().erase_asks()); return;
            case Pick::trashless_ask: options().set_trashless(Trashless::ask); return;
            case Pick::trashless_skip: options().set_trashless(Trashless::skip); return;
            case Pick::trashless_erase: options().set_trashless(Trashless::erase); return;
            case Pick::links_shortcut: options().set_link_kind(LinkKind::shortcut); return;
            case Pick::links_symbolic: options().set_link_kind(LinkKind::symbolic); return;
        }

        options().set_listing(shown);
    }

    std::vector<Block> blocks_;
    tal::Label* hidden_key_ = nullptr;
};

// The network: which window asks for the name and the password of a share, twa's own (one window
// everywhere; the password goes to the system and twa keeps nothing) or the system's (Windows'
// window of credentials, gio in a console card on Linux); then the places kept in this computer,
// each with what it is, where Del forgets one (`PlaceForgetAsked`, asked first and undone with
// Ctrl+Z).
class OptionsView::Network : public Part {
public:
    explicit Network(OptionsCard& card) : Part(card, true) {
        windows_ = &sheet(group(said::options::network_asks()));

        OptionGroup& kept = group(said::options::network_places());

        places_ = &sheet(kept);
        hint(kept, said::options::network_kept());
        refresh();

        hooks_.add(windows_->on<LineChosen>([this](LineChosen& what) { options().set_login(what.row == 0 ? Login::twa : Login::system); }));
        hooks_.add(places_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
            if (what.key != tal::Key{tal::Code::remove}) return;

            what.take();

            if (*places_->current < card_.kept().size()) card_.forget(card_.kept()[*places_->current]);
        }));
    }

    // The windows, the one chosen picked, then the places kept.
    void refresh() override {
        const Login now = options().login();

        windows_->set_lines({OptionLine{OptionLine::Kind::pick, said::options::network_twa() + " · " + said::options::network_twa_hint(), {}, now == Login::twa, {}},
                         OptionLine{OptionLine::Kind::pick, said::options::network_system() + " · " + said::options::network_system_hint(), {}, now == Login::system, {}}});

        std::vector<OptionLine> made;

        for (const tal::fs::Share& one : card_.kept())
            made.push_back(OptionLine{OptionLine::Kind::text, tal::fs::written(one), one.name.empty() ? said::options::network_server() : said::options::network_share(), false, "hint"});

        if (made.empty()) made.push_back(OptionLine{OptionLine::Kind::text, said::options::network_none(), {}, false, "hint"});

        places_->set_lines(std::move(made));
    }

private:
    OptionSheet* windows_ = nullptr;
    OptionSheet* places_ = nullptr;
};

// The keys: a field that narrows the list as it is typed, then every command of the catalogue with
// its key ("—" for none) and "own" when it differs from the built-in one, the switches of the
// filter's line after a heading row of their own (the part "group"). Enter or a double click asks
// for a new key (`OptionAsked`), Del leaves the command without one; letters typed in the table go
// to the field, Backspace takes the last one away, and Esc empties the field before it goes back
// to the parts. The table fills the room, a bar beside it.
class OptionsView::Keys : public Part {
public:
    explicit Keys(OptionsCard& card) : Part(card, false) {
        tal::Row& search = children().add<tal::Row>(1);

        search.children().add<tal::Label>(said::options::search()).add_class("hint");
        field_ = &search.children().add<tal::Field>();
        field_->set_share(tal::Share{1, 10});

        OptionGroup& commands = group(said::options::commands());

        commands.set_share(tal::Share{1, 3});

        tal::Row& row = commands.children().add<tal::Row>(0);

        row.set_share(tal::Share{1, 3});
        table_ = &row.children().add<tal::Table>(rows_, std::vector<tal::Heading>{{said::options::command(), tal::Share{1, 12}, tal::Edge::start},
                                                                                {said::options::key(), tal::Share{0, 16}, tal::Edge::start},
                                                                                {std::string{}, tal::Share{0, 8}, tal::Edge::start}});
        table_->set_share(tal::Share{1, 3});
        (void)row.children().add<tal::Scroll>(*table_);
        stop(*field_);
        stop(*table_);
        refresh();

        hooks_.add(field_->on<tal::Changed>([this](tal::Changed& what) {
            if (what.of(field_->text)) refresh();
        }));
        hooks_.add(field_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
            if (what.key == tal::Key{tal::Code::escape} && !field_->text->empty()) {
                what.take();
                field_->text = std::string{};
            }
        }));
        hooks_.add(table_->on<tal::Picked>([this](tal::Picked& what) {
            what.take();

            if (const KeyEntry* one = at(what.row)) card_.ask(OptionAsked::What::key, one->id);
        }));
        hooks_.add(table_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
            const tal::Key key = what.key;

            if (key == tal::Key{tal::Code::remove}) {
                what.take();

                if (const KeyEntry* one = at(*table_->current)) options().set_key(one->id, std::nullopt);
            } else if (key == tal::Key{tal::Code::backspace}) {
                what.take();

                std::string text = *field_->text;

                text.erase(text.empty() ? 0 : tal::text::before(text, text.size()));
                field_->text = text;
            } else if (key == tal::Key{tal::Code::escape} && !field_->text->empty()) {
                what.take();
                field_->text = std::string{};
            } else if (typed(key) && key != *tal::Key::from_string("Space")) {
                what.take();

                std::string text = *field_->text;

                tal::text::append_utf8(text, key.letter());
                field_->text = text;
            }
        }));
    }

    void focus_in() override { table_->focus(); }

    // The rows as the catalogue and the keys stand, narrowed by the field.
    void refresh() override {
        const std::string wanted = tal::text::folded(*field_->text);
        std::vector<std::vector<tal::Entry>> made;
        bool lined = false;

        shown_.clear();

        for (const KeyEntry& one : options().catalogue()) {
            if (!wanted.empty() && tal::text::folded(one.text).find(wanted) == std::string::npos) continue;

            if (one.line && !lined && wanted.empty()) {
                made.push_back({tal::Entry{said::options::line(), "group", {}, tal::Elide::end, true}});
                shown_.push_back(nullptr);
                lined = true;
            }

            const std::optional<tal::Key> key = options().key(one.id);
            const bool own = options().key_changed(one.id);

            made.push_back({entry_of(one.text), entry_of(key ? tal::to_string(*key) : std::string{"—"}, key ? "" : "none"), entry_of(own ? said::options::own() : std::string{}, "own")});
            shown_.push_back(&one);
        }

        rows_->set(std::move(made));
    }

private:
    // The entry of the catalogue on `row`, or none for a heading row or past the end.
    [[nodiscard]] const KeyEntry* at(std::size_t row) const { return row < shown_.size() ? shown_[row] : nullptr; }

    std::shared_ptr<Rows> rows_ = std::make_shared<Rows>();
    std::vector<const KeyEntry*> shown_;
    tal::Field* field_ = nullptr;
    tal::Table* table_ = nullptr;
};

// The opening: the editor F4 opens files in (its program, the system's editor when none: Enter asks
// for one in the window of the folders through `OptionAsked`, Del takes it away; and whether it
// runs in a console card), then the rules "always open with" (extension and program), or that there
// are none and how they come about. Enter or a double click asks for another program for the rule
// (`OptionAsked`), Del takes it away. The table fills the room, a bar beside it.
class OptionsView::Opening : public Part {
public:
    explicit Opening(OptionsCard& card) : Part(card, false) {
        OptionGroup& editing = group(said::options::editor());

        editor_ = &sheet(editing);
        hooks_.add(editor_->on<LineChosen>([this](LineChosen& what) {
            if (what.row == 0) {
                card_.ask(OptionAsked::What::editor, {});

                return;
            }

            Editor made = options().editor();

            made.console = !made.console;
            options().set_editor(made);
        }));
        hooks_.add(editor_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
            if (what.key != tal::Key{tal::Code::remove} || *editor_->current != 0) return;

            what.take();

            Editor made = options().editor();

            made.program = tal::Path{};
            options().set_editor(made);
        }));

        OptionGroup& rules = group(said::options::rules());

        rules.set_share(tal::Share{1, 3});

        tal::Row& row = rules.children().add<tal::Row>(0);

        row.set_share(tal::Share{1, 3});
        table_ = &row.children().add<tal::Table>(rows_, std::vector<tal::Heading>{{said::options::extension(), tal::Share{0, 14}, tal::Edge::start},
                                                                                {said::options::program(), tal::Share{1, 12}, tal::Edge::start}});
        table_->set_share(tal::Share{1, 3});
        (void)row.children().add<tal::Scroll>(*table_);
        stop(*table_);
        refresh();

        hooks_.add(table_->on<tal::Picked>([this](tal::Picked& what) {
            what.take();

            if (what.row < extensions_.size()) card_.ask(OptionAsked::What::rule, extensions_[what.row]);
        }));
        hooks_.add(table_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
            if (what.key != tal::Key{tal::Code::remove}) return;

            what.take();

            if (*table_->current < extensions_.size()) options().unrule(extensions_[*table_->current]);
        }));
    }

    // The editor's lines, then the rows as the rules stand, by extension; with none, a row that
    // says how a rule comes about.
    void refresh() override {
        const Editor editor = options().editor();

        editor_->set_lines({OptionLine{OptionLine::Kind::action, said::options::editor_program(), editor.program.empty() ? said::options::editor_system() : editor.program.text(), false, {}},
                            OptionLine{OptionLine::Kind::toggle, said::options::editor_console(), {}, editor.console, {}}});

        std::vector<std::vector<tal::Entry>> made;

        extensions_.clear();

        for (const auto& [extension, rule] : options().rules()) {
            made.push_back({entry_of("." + extension), entry_of(rule.program.empty() ? rule.name : rule.name + " (" + rule.program + ")")});
            extensions_.push_back(extension);
        }

        if (made.empty()) made.push_back({tal::Entry{said::options::no_rules(), "none", {}, tal::Elide::end, true}});

        rows_->set(std::move(made));
    }

private:
    std::shared_ptr<Rows> rows_ = std::make_shared<Rows>();
    std::vector<std::string> extensions_;
    tal::Table* table_ = nullptr;
    OptionSheet* editor_ = nullptr;
};

// The numbers of the options: how many changes the journal keeps (from `fewest_kept` to
// `most_kept`), or how many entries the recognition of a folder of a library reads at once, on this
// computer and on the network (from `fewest_reads` to `most_reads`). ← and → step a number, digits
// typed and Enter set it; a number out of bounds goes to the nearest bound.
class OptionsView::Numbers : public Part {
public:
    Numbers(OptionsCard& card, OptionsPart part) : Part(card, true), journal_(part == OptionsPart::journal) {
        OptionGroup& numbers = group(journal_ ? said::options::kept() : said::options::reading_heading());

        sheet_ = &sheet(numbers);
        hint(numbers, journal_ ? said::options::journal_hint() : said::options::reading_hint());
        refresh();

        hooks_.add(sheet_->on<LineStepped>([this](LineStepped& what) {
            const int now = value(what.row);

            set(what.row, now + what.by * step_of(what.by < 0 ? std::max(now - 1, 0) : now));
        }));
        hooks_.add(sheet_->on<LineTyped>([this](LineTyped& what) { set(what.row, static_cast<int>(std::min<long long>(what.value, most_kept))); }));
    }

    // The numbers as the options give them.
    void refresh() override {
        if (journal_) {
            sheet_->set_lines({OptionLine{OptionLine::Kind::number, said::options::changes(std::to_string(fewest_kept), std::to_string(most_kept)), std::to_string(options().journal_most()), false, {}}});

            return;
        }

        sheet_->set_lines({OptionLine{OptionLine::Kind::number, said::options::reading_local(std::to_string(fewest_reads), std::to_string(most_reads)), std::to_string(options().reads(false)), false, {}},
                       OptionLine{OptionLine::Kind::number, said::options::reading_network(std::to_string(fewest_reads), std::to_string(most_reads)), std::to_string(options().reads(true)), false, {}}});
    }

private:
    // The number of the line `row`.
    [[nodiscard]] int value(std::size_t row) const { return journal_ ? options().journal_most() : options().reads(row == 1); }

    // Keeps `made` for the line `row`, within its bounds.
    void set(std::size_t row, int made) {
        if (journal_) options().set_journal_most(std::clamp(made, fewest_kept, most_kept));
        else options().set_reads(row == 1, std::clamp(made, fewest_reads, most_reads));
    }

    bool journal_;
    OptionSheet* sheet_ = nullptr;
};

// The console: the field of the program a new console runs, empty for the system's shell, which the
// hint names. Enter keeps what the field holds, as does leaving it.
class OptionsView::Console : public Part {
public:
    explicit Console(OptionsCard& card) : Part(card, true) {
        OptionGroup& shell = group(said::options::shell());

        field_ = &shell.children().add<tal::Field>(options().console_shell());
        stop(*field_);
        hint(shell, said::options::shell_hint(system_shell().text()));

        hooks_.add(field_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
            if (what.key != tal::Key{tal::Code::enter}) return;

            what.take();
            options().set_console_shell(*field_->text);
        }));
        hooks_.add(field_->on<tal::Blurred>([this](tal::Blurred&) { options().set_console_shell(*field_->text); }));
    }

    // The field as the options give the program, unless it is being typed.
    void refresh() override {
        if (!field_->focused()) field_->text = options().console_shell();
    }

private:
    tal::Field* field_ = nullptr;
};

// The library of the folder of the active pane (`OptionsCard::place`): its root and its choices
// (`LibraryChoices`, put in once it is read), each change written at once to its library.json;
// without a library a line says so and how to found one, for the old twa's or a broken one what is
// wrong. Reading and writing go on in the background; what fails to be written is said. Last, in a
// library, the button "Remove the library…" (class "error"), which asks for its removal
// (`OptionAsked`): the files stay; it takes the focus when the card is shown for the removal
// (`OptionsCard::removal`).
class OptionsView::Library : public Part {
public:
    explicit Library(OptionsCard& card) : Part(card, true) {
        group_ = &group(said::options::this_library());
        note_ = &hint(*group_, said::library::options_reading());
        holder_ = &group_->children().add<tal::Column>();
        hint(*group_, said::library::options_hint());
        removal_ = &body_->children().add<tal::Row>(2);
        reads_.run(read());
    }

    ~Library() override {
        works_.cancel();
        reads_.cancel();
    }

    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

    void refresh() override {}

private:
    // Reads the library of the card's folder and shows it, or why there is none to show.
    tal::Task<void> read() {
        if (!card_.folder()) {
            note_->text = said::library::options_none() + " " + said::library::options_found_hint();

            co_return;
        }

        tal::Task<std::optional<std::pair<tal::Path, Shelf>>> looking = shelf_of(card_.files(), *card_.folder());
        const std::optional<std::pair<tal::Path, Shelf>> found = co_await std::move(looking);

        if (!found) {
            note_->text = said::library::options_none() + " " + said::library::options_found_hint();
        } else if (found->second.found == Found::old) {
            note_->text = said::library::options_old();
        } else if (found->second.found == Found::broken) {
            note_->text = said::library::options_broken(found->second.trouble);
        } else {
            root_ = found->first;
            group_->title = said::library::options_heading(root_->text());
            note_->text = std::string{};
            choices_ = &holder_->children().add<LibraryChoices>();
            choices_->show(found->second.library, {}, {});
            stop(choices_->list(), true);
            hooks_.add(choices_->on<LibraryChosen>([this](LibraryChosen& what) { works_.run(write_library(what.library)); }));
            hooks_.add(choices_->on<LessonsForgotten>([this](LessonsForgotten&) { works_.run(forget_lessons()); }));

            if (found->second.library.holding == Holding::films) {
                const ReviewMemory memory = co_await review_memory_at(card_.files(), *root_);

                choices_->show_lessons(lessons_kept(memory.lessons), memory.lessons.size() - lessons_kept(memory.lessons));
            }

            auto removing = std::make_shared<tal::Action>(said::library::remove());
            tal::Button& button = removal_->children().add<tal::Button>(removing);

            button.add_class("error");
            removal_->children().add<tal::Label>(said::library::remove_note()).add_class("hint");
            stop(button);

            if (card_.removal()) {
                focusing_ = true;
                hooks_.add(button.on<tal::Arranged>([this, &button](tal::Arranged&) {
                    if (!focusing_ || !button.focusable()) return;

                    focusing_ = false;
                    button.focus();
                }));
            }

            hooks_.add(removing->on<tal::Run>([this](tal::Run&) { card_.ask(OptionAsked::What::unfound, std::string{root_->stored()}); }));
        }
    }

    // Writes `library` to the library shown (`keep`).
    tal::Task<void> write_library(twa::Library library) {
        if (!root_) co_return;

        tal::Task<bool> keeping = keep([root = *root_, library](tal::Port<tal::fs::Files> files) { return rewrite_library(std::move(files), root, library); });

        (void)co_await std::move(keeping);
    }

    // The lessons of the review of the library shown forgotten: its suggestions.json written
    // without them (its marks stay; `keep`).
    tal::Task<void> forget_lessons() {
        if (!root_) co_return;

        tal::Task<bool> keeping = keep([root = *root_](tal::Port<tal::fs::Files> files) { return without_lessons(std::move(files), root); });

        if (co_await std::move(keeping)) choices_->show_lessons(0, 0);
    }

    // The suggestions.json of the library at `root` written without the lessons of its review.
    [[nodiscard]] static tal::Task<void> without_lessons(tal::Port<tal::fs::Files> files, tal::Path root) {
        ReviewMemory memory = co_await review_memory_at(files, root);

        memory.lessons.clear();
        co_await keep_review_memory(files, root, std::move(memory));
    }

    // Writes to the library shown what `writing` writes on the files it is given; whether it did.
    // Refused for want of rights, it asks for those of an administrator (`LendingCard::ask_rights`)
    // and writes with them; what fails stays in the note.
    template <typename Writing>
    [[nodiscard]] tal::Task<bool> keep(Writing writing) {
        std::optional<tal::Trouble> met;
        std::string trouble;

        try {
            tal::Task<void> going = writing(card_.files());

            co_await std::move(going);
        } catch (const tal::Trouble& why) {
            met = why;
        }

        if (met) {
            tal::Task<Lending> asking = card_.ask_rights(said::library::options_heading(root_->text()), card_.files(), *met, met->where().empty() ? *root_ / den : tal::Path{met->where()});
            const Lending lent = co_await std::move(asking);

            trouble = lent.refusal;

            if (lent.files) {
                try {
                    tal::Task<void> going = writing(*lent.files);

                    co_await std::move(going);
                } catch (const tal::Trouble& why) {
                    trouble = why.what();
                }
            }
        }

        note_->text = trouble.empty() ? std::string{} : said::library::options_unwritten(trouble);

        co_return trouble.empty();
    }

    OptionGroup* group_ = nullptr;
    tal::Label* note_ = nullptr;
    tal::Column* holder_ = nullptr;
    LibraryChoices* choices_ = nullptr;
    tal::Row* removal_ = nullptr;
    bool focusing_ = false;
    std::optional<tal::Path> root_;
    tal::Scope reads_;
    tal::Scope works_;
};

// The sources of the data (`Options::sources`), those of films, of music, of books and of comics
// each in a group, in their order of precedence: each with its box, what it gives and how it stands
// (for TMDB, Comic Vine and AcoustID whether the system keeps the key, for AcoustID whether fpcalc
// is beside the program); dragged by the grip (`grip`) or moved with Alt+↑ ↓ they change places
// within their group, Space or a click on the box or the name turns one on or off, Enter on one
// with a key asks for it (`OptionAsked`). Where the keys are kept is said under them.
class OptionsView::Sources : public Part {
public:
    explicit Sources(OptionsCard& card) : Part(card, true) {
        int named = 0;

        for (const std::string_view id : source_ids) named = std::max(named, tal::text::width(std::string{grip} + "[x] " + source_named(id)));

        for (const Subject subject : {Subject::films, Subject::music, Subject::books, Subject::comics}) {
            OptionGroup& kind = group(subject == Subject::films ? said::options::films() : subject == Subject::music ? said::options::music() : subject == Subject::books ? said::options::books() : said::options::comics());
            Shown& one = shown_[static_cast<std::size_t>(subject)];

            one.table = &kind.children().add<RowsTable>(one.rows, std::vector<tal::Heading>{{std::string{}, tal::Share{0, named}, tal::Edge::start},
                                                                                            {std::string{}, tal::Share{1, 20, 1}, tal::Edge::start},
                                                                                            {std::string{}, tal::Share{0, 30, 2}, tal::Edge::start}});
            one.table->heading = false;
            one.table->reorderable = true;
            stop(*one.table);
            hooks_.add(one.table->on<tal::Reordered>([this, &one](tal::Reordered& what) {
                if (std::max(what.from, what.to) < one.ids.size()) (void)options().move_source(one.ids[what.from], one.ids[what.to]);
            }));
            hooks_.add(one.table->on<tal::KeyEvent>([this, &one](tal::KeyEvent& what) {
                if (what.key != *tal::Key::from_string("Space")) return;

                what.take();

                if (*one.table->current < one.ids.size()) switch_source(one.ids[*one.table->current]);
            }));
            hooks_.add(one.table->on<Clicked>([this, &one](Clicked& what) {
                if (what.row >= one.ids.size()) return;

                const tal::text::Rendering how = rendering();

                if (what.x >= tal::text::width(grip, how) && what.x < tal::text::width(one.rows->entry(what.row, 0).text, how)) switch_source(one.ids[what.row]);
            }));
            hooks_.add(one.table->on<tal::Picked>([this, &one](tal::Picked& what) {
                what.take();

                const std::vector<SourceOption> all = options().sources();

                if (what.row >= one.ids.size()) return;

                const std::string& id = all[one.ids[what.row]].id;

                if (id == "tmdb" || id == "acoustid" || id == "comicvine") card_.ask(OptionAsked::What::secret, id);
                else if (id == "imdb") card_.ask(OptionAsked::What::imdb, id);
            }));
        }

        OptionGroup& keys = group(said::options::keys_kept());
        const std::string store{tal::Port<tal::Secrets>{}->store()};

        hint(keys, store == "file" ? said::sources::store_file() : said::sources::store(store));
        hint(keys, said::sources::offline());
        refresh();

        hooks_.add(on<tal::Arranged>([this](tal::Arranged&) {
            if (glyphs_ != glyph("options.on")) show_sources();
        }));
    }

    ~Sources() override { keys_.cancel(); }

    Sources(const Sources&) = delete;
    Sources& operator=(const Sources&) = delete;

    // The sources as the options stand, whether the keys are kept asked anew.
    void refresh() override {
        show_sources();
        keys_.run(ask_keys());
    }

private:
    struct Shown {
        std::shared_ptr<Rows> rows = std::make_shared<Rows>();
        RowsTable* table = nullptr;
        std::vector<std::size_t> ids;
    };

    // What the source `id` knows of.
    [[nodiscard]] static Subject subject_of(std::string_view id) {
        if (id == "bn" || id == "openlibrary") return Subject::books;

        if (id == "bn-comics" || id == "anilist-manga" || id == "comicvine") return Subject::comics;

        return id == "musicbrainz" || id == "acoustid" || id == "coverart" ? Subject::music : Subject::films;
    }

    // Shows the sources: "⠿ ■ TMDB", what it gives, how it stands.
    void show_sources() {
        std::array<std::vector<std::vector<tal::Entry>>, 4> rows;
        const std::vector<SourceOption> all = options().sources();

        for (Shown& one : shown_) one.ids.clear();

        glyphs_ = std::string{glyph("options.on")};

        for (std::size_t at = 0; at < all.size(); ++at) {
            const SourceOption& one = all[at];
            std::string gives;

            if (one.id == "tmdb") gives = said::sources::gives_tmdb();
            else if (one.id == "wikidata") gives = said::sources::gives_wikidata();
            else if (one.id == "tvmaze") gives = said::sources::gives_tvmaze();
            else if (one.id == "anilist") gives = said::sources::gives_anilist();
            else if (one.id == "musicbrainz") gives = said::sources::gives_musicbrainz();
            else if (one.id == "coverart") gives = said::sources::gives_coverart();
            else if (one.id == "acoustid") gives = said::sources::gives_acoustid();
            else if (one.id == "bn") gives = said::sources::gives_bn();
            else if (one.id == "openlibrary") gives = said::sources::gives_openlibrary();
            else if (one.id == "bn-comics") gives = said::sources::gives_bn_comics();
            else if (one.id == "anilist-manga") gives = said::sources::gives_anilist_manga();
            else if (one.id == "comicvine") gives = said::sources::gives_comicvine();
            else gives = said::sources::gives_imdb();

            std::string state = one.on ? said::sources::on() : said::sources::off();
            std::string marked = one.on ? std::string{} : std::string{"none"};
            bool on = one.on;

            if (one.on && one.id == "tmdb") state = !keyed_ ? said::sources::unkeyed() : *keyed_ ? said::sources::keyed() : said::sources::no_key();

            if (one.id == "comicvine") {
                on = one.on && vine_keyed_ == true;

                if (!vine_keyed_) state = said::sources::unkeyed();
                else if (!*vine_keyed_) state = said::sources::no_key();
                else if (one.on) state = said::sources::keyed();

                if (vine_keyed_ == false) marked = "warn";
            }

            if (one.id == "imdb") {
                const ImdbState& imdb = options().imdb();

                if (imdb.loading) state = said::sources::imdb_loading(std::to_string(*imdb.loading));
                else if (imdb.date) state = said::sources::imdb_dated(day_month(*imdb.date));
                else state = said::sources::imdb_none();

                if (!imdb.loading && !imdb.date) marked = "warn";
            }

            if (one.id == "acoustid") {
                on = one.on && fpcalc_ == true && heard_keyed_ == true;

                if (fpcalc_ == false) state = said::sources::no_fpcalc();
                else if (!heard_keyed_) state = said::sources::unkeyed();
                else if (!*heard_keyed_) state = said::sources::no_key();
                else if (one.on) state = said::sources::keyed();

                if (fpcalc_ == false || heard_keyed_ == false) marked = "warn";
            }

            std::vector<tal::Entry> row{entry_of(std::string{grip} + std::string{glyph(on ? "options.on" : "options.off")} + " " + source_named(one.id)), entry_of(gives, "hint"),
                                        entry_of(state, marked)};

            const auto subject = static_cast<std::size_t>(subject_of(one.id));

            rows[subject].push_back(std::move(row));
            shown_[subject].ids.push_back(at);
        }

        for (std::size_t at = 0; at < shown_.size(); ++at) shown_[at].rows->set(std::move(rows[at]));
    }

    // Whether the system keeps the keys of TMDB, of AcoustID and of Comic Vine, none when its store
    // cannot be asked (each key wiped at once); and whether fpcalc is beside the program.
    tal::Task<void> ask_keys() {
        const auto kept = [](std::string_view secret) -> tal::Task<std::optional<bool>> {
            try {
                std::optional<std::string> key = co_await tal::Port<tal::Secrets>{}->read(std::string{secret});
                const bool found = key.has_value() && !key->empty();

                if (key) tal::crypto::wipe(*key);

                co_return found;
            } catch (const tal::Trouble&) {
            }

            co_return std::nullopt;
        };

        keyed_ = co_await kept(tmdb_secret);
        heard_keyed_ = co_await kept(acoustid_secret);
        vine_keyed_ = co_await kept(comicvine_secret);
        fpcalc_ = co_await fpcalc_present();
        show_sources();
    }

    // Space (or a click on its box) on the source `at` of all: turned on or off; AcoustID only with
    // fpcalc beside the program; without the key of AcoustID or Comic Vine the window of the key
    // comes first.
    void switch_source(std::size_t at) {
        const std::vector<SourceOption> all = options().sources();

        if (at < all.size() && all[at].id == "acoustid") {
            if (fpcalc_ == false) return;

            if (heard_keyed_ == false && !all[at].on) {
                card_.ask(OptionAsked::What::secret, "acoustid");

                return;
            }
        }

        if (at < all.size() && all[at].id == "comicvine" && vine_keyed_ == false && !all[at].on) {
            card_.ask(OptionAsked::What::secret, "comicvine");

            return;
        }

        (void)options().switch_source(at);
    }

    std::array<Shown, 4> shown_;
    std::string glyphs_;
    std::optional<bool> keyed_;
    std::optional<bool> heard_keyed_;
    std::optional<bool> vine_keyed_;
    std::optional<bool> fpcalc_;
    tal::Scope keys_;
};

// The sieve of the libraries (`Options::vetting`): the endings that go in, the junk and the
// blocked, each a field of endings parted by commas in a group, kept on Enter or on leaving it
// (`endings_of`), with what the sieve judges beyond the endings said under them.
class OptionsView::Sieve : public Part {
public:
    explicit Sieve(OptionsCard& card) : Part(card, true) {
        for (const Lot one : {Lot::kept, Lot::junk, Lot::blocked}) {
            OptionGroup& lot = group(one == Lot::kept ? said::options::sieve::kept() : one == Lot::junk ? said::options::sieve::junk() : said::options::sieve::blocked());
            tal::Field& field = lot.children().add<tal::Field>();

            field.add_class("sieve");
            fields_.push_back(&field);
            stop(field);
            hooks_.add(field.on<tal::KeyEvent>([this, one, &field](tal::KeyEvent& what) {
                if (what.key != tal::Key{tal::Code::enter}) return;

                what.take();
                keep_endings(one, field);
            }));
            hooks_.add(field.on<tal::Blurred>([this, one, &field](tal::Blurred&) { keep_endings(one, field); }));

            if (one == Lot::blocked) hint(lot, said::options::sieve::grounds());
        }

        hint(*body_, said::options::sieve::hint());
        refresh();
    }

    // The lists as the options keep them, but the one being typed.
    void refresh() override {
        const Vetting rules = options().vetting();
        const std::array<const std::vector<std::string>*, 3> lists{&rules.kept, &rules.junk, &rules.blocked};

        for (std::size_t at = 0; at < fields_.size(); ++at)
            if (!fields_[at]->focused()) fields_[at]->text = endings_said(*lists[at]);
    }

private:
    // Keeps the endings `field` gives as the list `one` (`endings_of`), shown again as they were
    // kept.
    void keep_endings(Lot one, tal::Field& field) {
        const std::vector<std::string> endings = endings_of(*field.text);

        options().set_endings(one, endings);
        field.text = endings_said(endings);
    }

    std::vector<tal::Field*> fields_;
};

// Switches of the libraries: what they furnish what comes in with (`Options::furnish`: pictures
// and descriptions of films and series, covers and descriptions of music). Space, Enter or a click
// turns one.
class OptionsView::Switches : public Part {
public:
    explicit Switches(OptionsCard& card) : Part(card, true) {
        films_ = &sheet(group(said::options::films_series()));
        music_ = &sheet(group(said::options::music()));

        for (OptionSheet* one : sheets()) hooks_.add(one->on<LineChosen>([this, one](LineChosen& what) { turn_switch(one == music_ ? what.row + 2 : what.row); }));

        refresh();
    }

    // The switches as the options stand.
    void refresh() override {
        const auto line = [](bool on, std::string name) { return OptionLine{OptionLine::Kind::toggle, std::move(name), {}, on, {}}; };
        const Furnish furnish = options().furnish();

        films_->set_lines({line(furnish.artwork, said::options::furnish::artwork()), line(furnish.descriptions, said::options::furnish::descriptions())});
        music_->set_lines({line(furnish.covers, said::options::furnish::covers()), line(furnish.music, said::options::furnish::music())});
    }

private:
    // Turns the switch `at`, counted over all the switches of the part.
    void turn_switch(std::size_t at) {
        Furnish furnish = options().furnish();
        const std::array<bool*, 4> switches{&furnish.artwork, &furnish.descriptions, &furnish.covers, &furnish.music};

        if (at >= switches.size()) return;

        *switches[at] = !*switches[at];
        options().furnish(furnish);
    }

    OptionSheet* films_ = nullptr;
    OptionSheet* music_ = nullptr;
};

// The view of the options, in the class "options": on the left the field that looks for a part
// (Ctrl+F) and the tree of the parts in their groups, the card's part current; a line; on the right
// the part chosen under its icon, its name and what it is for, and the line of its keys at the
// bottom. ↑ and ↓ on the tree choose a part (past the names of the groups), Enter or → goes into
// it, a letter goes to the field; ← (outside a field and a value) or Esc in the part comes back.
// Below `narrow_below` columns the tree shows the icons alone. The part follows the card's
// (`Restated`).
OptionsView::OptionsView(std::shared_ptr<OptionsCard> card) : View(card) {
    add_class("options");

    tal::Row& row = children().add<tal::Row>(1);
    tal::Column& left = row.children().add<tal::Column>();

    find_ = &left.children().add<tal::Field>();
    find_->add_class("find");
    find_->hint = said::options::find();

    tal::Row& tree = left.children().add<tal::Row>(0);

    tree.set_share(tal::Share{1, 1});

    auto* parts = &tree.children().add<PartsTree>(std::make_shared<Rows>());

    parts->set_share(tal::Share{1, 1});
    parts->narrow({});
    parts_ = parts;
    (void)tree.children().add<tal::Scroll>(*parts_);
    (void)row.children().add<Upright>();

    tal::Column& right = row.children().add<tal::Column>();

    right.set_share(tal::Share{1, 20});
    title_ = &right.children().add<tal::Label>();
    title_->add_class("title");
    about_ = &right.children().add<tal::Label>();
    about_->add_class("hint");
    about_->wrap = true;
    content_ = &right.children().add<tal::Column>();
    content_->set_share(tal::Share{1, 20});
    keyline_ = &right.children().add<tal::Label>();
    keyline_->add_class("keys");
    sync_tree();
    show();

    hooks_.add(parts_->on<tal::Changed>([this, parts](tal::Changed& what) {
        if (!what.of(parts_->current)) return;

        const std::size_t now = *parts_->current;
        const std::size_t was = was_;

        was_ = now;

        if (const std::optional<OptionsPart> one = parts->part(now)) {
            options_card().set_part(*one);

            return;
        }

        // The name of a group: the cursor goes on past it, the way it went, or back at the end.
        const std::size_t many = parts_->model().rows();
        const bool down = now >= was;

        if (down && now + 1 < many && parts->part(now + 1)) parts_->current = now + 1;
        else if (now > 0 && parts->part(now - 1)) parts_->current = now - 1;
        else if (now + 1 < many && parts->part(now + 1)) parts_->current = now + 1;
    }));
    hooks_.add(card->on<Restated>([this](Restated&) {
        sync_tree();
        show();
    }));
    hooks_.add(parts_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (what.key == tal::Key{tal::Code::enter} || what.key == tal::Key{tal::Code::right}) {
            what.take();
            part_->focus_in();
        } else if (typed(what.key) && what.key != *tal::Key::from_string("Space")) {
            what.take();

            std::string text = *find_->text;

            tal::text::append_utf8(text, what.key.letter());
            find_->text = text;
            find_->cursor = text.size();
            find_->focus();
        }
    }));
    hooks_.add(find_->on<tal::Changed>([this, parts](tal::Changed& what) {
        if (!what.of(find_->text)) return;

        parts->narrow(tal::text::folded(*find_->text));
        sync_tree();

        if (!parts->row(options_card().part())) {
            for (std::size_t at = 0; at < parts_->model().rows(); ++at)
                if (const std::optional<OptionsPart> one = parts->part(at)) {
                    options_card().set_part(*one);
                    break;
                }
        }
    }));
    hooks_.add(find_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        const tal::Code code = what.key.mods() == tal::Mods{} ? what.key.code() : tal::Code::none;

        if (code == tal::Code::escape && !find_->text->empty()) {
            what.take();
            find_->text = std::string{};
        } else if (code == tal::Code::down || code == tal::Code::enter || code == tal::Code::escape) {
            what.take();
            parts_->focus();
        }
    }));
    hooks_.add(on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (what.key != *tal::Key::from_string("Ctrl+F")) return;

        what.take();
        find_->focus();
    }));
    hooks_.add(content_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        const bool back = what.key == tal::Key{tal::Code::escape} || (what.key == tal::Key{tal::Code::left} && dynamic_cast<tal::Field*>(&what.target()) == nullptr);

        if (!back) return;

        what.take();
        parts_->focus();
    }));
    hooks_.add(on<tal::Arranged>([this, parts](tal::Arranged&) {
        const bool slim = area().size.wide < narrow_below;

        show_head();

        if (slim == parts->slim()) return;

        parts->set_slim(slim);
        find_->hint = slim ? std::string{} : said::options::find();
        sync_tree();
    }));
    hooks_.add(card->options().on<OptionsAltered>([this](OptionsAltered&) { part_->refresh(); }));
    hooks_.add(card->options().on<TranslationsRead>([this](TranslationsRead&) { part_->refresh(); }));
    hooks_.add(card->options().on<ImdbChanged>([this](ImdbChanged&) { part_->refresh(); }));
}

// The focus goes into the part shown.
void OptionsView::focus_in() { part_->focus_in(); }

// The list of the part shown, if it has one: the one in focus, else the first.
tal::List* OptionsView::list() const { return part_->list(); }

// The field of the part shown, if it has one: the one in focus, else the first.
tal::Field* OptionsView::field() const { return part_->field(); }

// The tiles of the part shown, if it has them.
Tiles* OptionsView::tiles() const { return part_->tiles(); }

// The sheets of the part shown, in order.
std::vector<OptionSheet*> OptionsView::sheets() const { return part_->sheets(); }

// The card shown.
OptionsCard& OptionsView::options_card() const { return static_cast<OptionsCard&>(card()); }

// The cursor of the tree on the card's part, when the tree shows it.
void OptionsView::sync_tree() {
    const auto* parts = static_cast<const PartsTree*>(parts_);

    if (const std::optional<std::size_t> row = parts->row(options_card().part())) {
        was_ = *row;
        parts_->current = *row;
    }
}

// The head of the card's part: its icon, its name (after its group's for a part of the library).
void OptionsView::show_head() {
    const OptionsPart one = options_card().part();
    const PartPlace& place = place_of(one);

    title_->text = std::string{glyph(place.icon)} + " " + (place.sub ? group_named(place.group) + " · " : std::string{}) + part_named(one);
}

// Shows the card's part in place of what was shown: its head, what it holds and its keys; the
// part of the library shown for a removal (`OptionsCard::removal`) says above how it goes, warned.
void OptionsView::show() {
    if (part_ != nullptr) (void)content_->children().remove(*part_);

    OptionsCard& card = options_card();
    const OptionsPart one = card.part();

    show_head();

    const bool removal = one == OptionsPart::library && card.removal();

    about_->text = removal ? said::library::options_removal() : part_about(one);

    if (removal) {
        about_->drop_class("hint");
        about_->add_class("warned");
    } else {
        about_->drop_class("warned");
        about_->add_class("hint");
    }

    keyline_->text = part_keys(one);

    switch (one) {
        case OptionsPart::keys: part_ = &content_->children().add<Keys>(card); break;
        case OptionsPart::opening: part_ = &content_->children().add<Opening>(card); break;
        case OptionsPart::journal: part_ = &content_->children().add<Numbers>(card, one); break;
        case OptionsPart::console: part_ = &content_->children().add<Console>(card); break;
        case OptionsPart::layouts: part_ = &content_->children().add<Layouts>(card); break;
        case OptionsPart::look: part_ = &content_->children().add<Look>(card); break;
        case OptionsPart::language: part_ = &content_->children().add<Language>(card); break;
        case OptionsPart::panes: part_ = &content_->children().add<Choices>(card, one); break;
        case OptionsPart::removing: part_ = &content_->children().add<Choices>(card, one); break;
        case OptionsPart::library: part_ = &content_->children().add<Library>(card); break;
        case OptionsPart::network: part_ = &content_->children().add<Network>(card); break;
        case OptionsPart::reading: part_ = &content_->children().add<Numbers>(card, one); break;
        case OptionsPart::sources: part_ = &content_->children().add<Sources>(card); break;
        case OptionsPart::sieve: part_ = &content_->children().add<Sieve>(card); break;
        case OptionsPart::furnish: part_ = &content_->children().add<Switches>(card); break;
    }

    part_->set_share(tal::Share{1, 1});
}

}
