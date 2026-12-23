#include "renameline.hpp"

#include <algorithm>
#include <utility>

#include "tal/key.hpp"
#include "tal/menu.hpp"
#include "tal/text.hpp"

#include "said.hpp"

namespace twa {

namespace {

// The width of a card in which the rules stand in two rows, and in which the two cases stand in one
// row; in a narrower card each has its own.
constexpr int rules_in_two = 92;
constexpr int cases_in_one = 54;

// Gives `field` the text `text`, its cursor at the end, when it holds another.
void put(tal::Field* field, const std::string& text) {
    if (field == nullptr || *field->text == text) return;

    field->text = text;
    field->cursor = text.size();
}

// `node` in the class `name` when `on`, else out of it.
void turn(tal::Node* node, const std::string& name, bool on) {
    if (node == nullptr) return;

    if (on) node->add_class(name);
    else node->drop_class(name);
}

}

// Opens `list` over the layers `from` lies in, its foot just above `from`; `rows` is how many rows
// it has inside its frame. Nothing outside any layers.
void drop_above(tal::Node& from, std::shared_ptr<tal::Window> list, int rows) {
    tal::Layers* layers = nullptr;

    for (tal::Node* at = from.parent(); at != nullptr && layers == nullptr; at = at->parent()) layers = dynamic_cast<tal::Layers*>(at);

    if (layers == nullptr) return;

    if (const std::optional<tal::Spot> corner = from.local(tal::Spot{0, 0})) list->set_anchor(tal::Spot{-corner->x - 1, -corner->y - 1 - rows - 1});

    (void)layers->open(std::move(list));
}

// The line of the renaming of `card` in `width` columns (class "filter"): the sign, the field of
// the mask, what comes of it (`renaming_summed`), the button that renames and the switch "⋯" of the
// rows of rules. All that is typed or chosen goes to the card at once
// (`FolderCard::set_rename_rules`). The focus goes to the mask once it is laid out.
RenameLine::RenameLine(std::shared_ptr<FolderCard> card, int width) : tal::Column(0), card_(std::move(card)), width_(width) {
    tal::Row& line = children().add<tal::Row>(1);

    line.set_classes({"filter", "renaming"});
    (void)line.children().add<tal::Label>(said::renaming::sign());
    mask_ = &line.children().add<tal::Field>();
    mask_->set_share(tal::Share{1, 8});
    summed_ = &line.children().add<tal::Label>();
    summed_->add_class("count");
    summed_->set_share(tal::Share{0, 0, 6});
    giving_ = std::make_shared<tal::Action>(said::renaming::give());
    (void)line.children().add<tal::Button>(giving_);
    more_ = &line.children().add<FilterSwitch>("⋯");
    more_->set_share(tal::Share{0, 0, 1});

    hooks_.add(giving_->on<tal::Run>([this](tal::Run&) { card_->give_renaming(); }));
    hooks_.add(more_->on<Switched>([this](Switched&) {
        if (card_->renaming()) card_->open_rename_rules(!card_->renaming()->ruled);
    }));
    hooks_.add(mask_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(mask_->text)) take_rules();
    }));
    hooks_.add(mask_->on<tal::Arranged>([this](tal::Arranged&) {
        if (std::exchange(focusing_, false)) mask_->focus();
    }));
    hooks_.add(on<tal::KeyEvent>([this](tal::KeyEvent& what) { take_key(what); }));

    show();
}

// Whether the focus is in the line or its rules.
bool RenameLine::typing() const {
    return mask_->focused() || std::any_of(fields_.begin(), fields_.end(), [](const tal::Field* one) { return one != nullptr && one->focused(); }) ||
           std::any_of(casings_.begin(), casings_.end(), [](const tal::Select* one) { return one != nullptr && one->focused(); });
}

// The line as the renaming of the card stands: the rules in the fields, a field at fault in red
// (class "wrong"), the button enabled when the names may be given (`renamable`), and the rows of
// rules open or not. Nothing once the renaming ended.
void RenameLine::show() {
    if (!card_->renaming()) return;

    const Renaming one = *card_->renaming();
    const RenameRules& rules = one.rules;

    turn(more_, "on", one.ruled);

    if (one.ruled && rules_ == nullptr) add_rules();
    else if (!one.ruled && rules_ != nullptr) drop_rules();

    put(mask_, rules.mask);
    put(field(Entry::find), rules.find);
    put(field(Entry::replacement), rules.replacement);
    put(field(Entry::start), rules.start);
    put(field(Entry::step), rules.step);
    put(field(Entry::digits), rules.digits);
    turn(pattern_, "on", rules.pattern);
    turn(cased_, "on", rules.cased);

    for (const bool extension : {false, true})
        if (tal::Select* chosen = casing(extension)) {
            const auto now = static_cast<std::size_t>(extension ? rules.extension : rules.name);

            if (*chosen->chosen != now) chosen->chosen = now;
        }

    // Each part of the rules asked about alone tells which field is at fault.
    RenameRules masked;
    RenameRules found;
    RenameRules counted;

    masked.mask = rules.mask;
    found.find = rules.find;
    found.pattern = rules.pattern;
    counted.start = rules.start;
    counted.step = rules.step;
    counted.digits = rules.digits;
    turn(mask_, "wrong", !rules_fault(masked).empty() || (one.archived && !facts_wanted(rules).empty()));
    turn(field(Entry::find), "wrong", !rules_fault(found).empty());

    for (const Entry each : {Entry::start, Entry::step, Entry::digits}) turn(field(each), "wrong", !rules_fault(counted).empty());

    summed_->text = renaming_summed(one, card_->new_names());
    giving_->enable(renamable(one, card_->new_names()));
}

// Adds the rows of the rules under the line: what is found and what it is replaced with, with the
// switches ".*" of an expression and "Aa" of case; the case of the name and of the extension; and
// the counter's start, step and digits. In a wide card they stand in two rows, in a narrower one in
// more.
void RenameLine::add_rules() {
    const bool wide = width_ >= rules_in_two;
    const auto row = [this]() -> tal::Row& {
        tal::Row& made = rules_->children().add<tal::Row>(1);

        made.set_classes({"filter", "renaming"});

        return made;
    };

    rules_ = &children().add<tal::Column>(0);

    tal::Row& finding = row();

    (void)add_field(finding, Entry::find, said::renaming::find(), tal::Share{1, 6});

    tal::Row& replacing = wide ? finding : row();

    (void)add_field(replacing, Entry::replacement, said::renaming::replace(), tal::Share{1, 6});
    pattern_ = &replacing.children().add<FilterSwitch>(".*");
    cased_ = &replacing.children().add<FilterSwitch>("Aa");

    tal::Row& naming = row();

    add_casing(naming, false);

    tal::Row& extending = width_ >= cases_in_one ? naming : row();

    add_casing(extending, true);

    tal::Row& counting = wide ? naming : row();

    (void)add_field(counting, Entry::start, said::renaming::counter_from(), tal::Share{1, 3});
    (void)add_field(counting, Entry::step, said::renaming::counter_step(), tal::Share{1, 3});
    (void)add_field(counting, Entry::digits, said::renaming::counter_digits(), tal::Share{1, 2});

    const auto switched = [this](FilterSwitch& one, bool RenameRules::*which) {
        rules_hooks_.add(one.on<Switched>([this, which](Switched&) {
            if (!card_->renaming()) return;

            RenameRules rules = card_->renaming()->rules;

            rules.*which = !(rules.*which);
            card_->set_rename_rules(std::move(rules));
        }));
    };

    switched(*pattern_, &RenameRules::pattern);
    switched(*cased_, &RenameRules::cased);
}

// Adds to `row` the field `one` after the words `said`.
tal::Field& RenameLine::add_field(tal::Row& row, Entry one, std::string said, tal::Share share) {
    (void)row.children().add<tal::Label>(std::move(said));

    tal::Field& made = row.children().add<tal::Field>();

    made.set_share(share);
    fields_[static_cast<std::size_t>(one)] = &made;
    rules_hooks_.add(made.on<tal::Changed>([this, &made](tal::Changed& what) {
        if (what.of(made.text)) take_rules();
    }));

    return made;
}

// Adds to `row` the choice of the case of the name, or of the extension (`extension`).
void RenameLine::add_casing(tal::Row& row, bool extension) {
    (void)row.children().add<tal::Label>(extension ? said::renaming::extension() : said::renaming::name());

    tal::Select& made = row.children().add<tal::Select>(casings_said(extension));

    casings_[extension ? 1 : 0] = &made;
    rules_hooks_.add(made.on<tal::Changed>([this, &made](tal::Changed& what) {
        if (what.of(made.chosen)) take_rules();
    }));
}

// Takes the rows of the rules away, the rules staying as they are; the focus goes back to the mask.
// The rows are kept until others go: an event of one of them may have led here.
void RenameLine::drop_rules() {
    rules_hooks_ = tal::Hooks{};
    fields_ = {};
    casings_ = {};
    pattern_ = nullptr;
    cased_ = nullptr;
    gone_ = children().remove(*std::exchange(rules_, nullptr));
    mask_->focus();
}

// The rules as the fields give them, for the card at once; what stands in no field open stays.
void RenameLine::take_rules() {
    if (!card_->renaming()) return;

    RenameRules rules = card_->renaming()->rules;

    rules.mask = *mask_->text;

    if (rules_ != nullptr) {
        rules.find = *field(Entry::find)->text;
        rules.replacement = *field(Entry::replacement)->text;
        rules.start = *field(Entry::start)->text;
        rules.step = *field(Entry::step)->text;
        rules.digits = *field(Entry::digits)->text;
        rules.name = static_cast<Casing>(*casing(false)->chosen);
        rules.extension = static_cast<Casing>(*casing(true)->chosen);
    }

    card_->set_rename_rules(std::move(rules));
}

// A key in the line or its rules: Enter (Ctrl+Enter too) renames, Esc ends it with nothing done; ↓
// in the mask drops down its fields and the masks used before (`drop_list`); Tab and Shift+Tab go
// round the fields; Ctrl+↑ and Ctrl+↓ move the cursor of the card; the key of the rules opens or
// closes them, and those of an expression and of case, as in the filter, switch them while open.
void RenameLine::take_key(tal::KeyEvent& what) {
    if (!card_->renaming()) return;

    const Renaming& one = *card_->renaming();
    const tal::Mods mods = what.key.mods();
    const tal::Code code = what.key.code();
    const std::size_t many = card_->rows()->rows();
    const auto pressed = [&what](const std::optional<tal::Key>& key) { return key && tal::alike(*key, what.key); };
    const auto turned = [this, &what](bool RenameRules::*which) {
        RenameRules rules = card_->renaming()->rules;

        what.take();
        rules.*which = !(rules.*which);
        card_->set_rename_rules(std::move(rules));
    };

    if (code == tal::Code::enter && (mods == tal::Mods{} || mods == tal::Mods{.ctrl = true})) {
        what.take();
        card_->give_renaming();
    } else if (what.key == tal::Key{tal::Code::escape}) {
        what.take();
        card_->end_renaming();
    } else if (what.key == tal::Key{tal::Code::down} && mask_->focused()) {
        what.take();
        drop_list();
    } else if (code == tal::Code::tab && (mods == tal::Mods{} || mods == tal::Mods{.shift = true})) {
        what.take();
        step_focus(mods.shift);
    } else if (mods == tal::Mods{.ctrl = true} && (code == tal::Code::up || code == tal::Code::down) && many != 0) {
        what.take();
        card_->set_cursor(code == tal::Code::up ? (card_->cursor() == 0 ? 0 : card_->cursor() - 1) : std::min(card_->cursor() + 1, many - 1));
    } else if (pressed(one.keys.rules)) {
        what.take();
        card_->open_rename_rules(!one.ruled);
    } else if (rules_ != nullptr && pressed(one.keys.pattern)) {
        turned(&RenameRules::pattern);
    } else if (rules_ != nullptr && pressed(one.keys.cased)) {
        turned(&RenameRules::cased);
    }
}

// The focus on the next field of the line and its rules, or the one before (`back`), going round.
void RenameLine::step_focus(bool back) {
    std::vector<tal::Node*> round{mask_};

    for (tal::Node* one : std::initializer_list<tal::Node*>{field(Entry::find), field(Entry::replacement), casing(false), casing(true), field(Entry::start), field(Entry::step), field(Entry::digits)})
        if (one != nullptr) round.push_back(one);

    const auto at = std::find_if(round.begin(), round.end(), [](const tal::Node* one) { return one->focused(); });
    const std::size_t now = at == round.end() ? 0 : static_cast<std::size_t>(at - round.begin());

    round[(now + (back ? round.size() - 1 : 1)) % round.size()]->focus();
}

// Drops down over the mask the fields it may have, each with what it stands for, a position for each
// kind of file with fields of its own (`mask_groups`), and the masks used before; or with `group` the
// fields of that kind alone. A field chosen goes in where the cursor is, a mask takes the place of
// the one typed; Enter or → on a kind opens its list in place of this one, and ← goes back.
void RenameLine::drop_list(std::optional<std::size_t> group) {
    if (!card_->renaming()) return;

    auto list = std::make_shared<tal::Window>(std::string{}, tal::Modal::yes);
    tal::Menu& menu = list->children().add<tal::Menu>();
    const std::weak_ptr<tal::Window> held = list;
    const std::vector<MaskGroup> groups = mask_groups();
    const std::vector<MaskField> fields = group ? groups.at(*group).fields : mask_fields();
    const std::vector<std::string> recent = group ? std::vector<std::string>{} : card_->renaming()->recent;
    const std::string typed = *mask_->text;
    const std::size_t at = std::min<std::size_t>(*mask_->cursor, typed.size());
    std::vector<const tal::Node*> kinds;
    int widest = 0;
    int rows = 0;

    // One of the list before may be what led here.
    spent_hooks_ = std::exchange(list_hooks_, tal::Hooks{});
    list->add_class("popup");
    list->add_class("offers");

    const auto close = [held] {
        if (const std::shared_ptr<tal::Window> open = held.lock()) open->close();
    };
    const auto add = [&](std::string text) {
        auto made = std::make_shared<tal::Action>(std::move(text));

        menu.add(made);
        list->bind(made);
        ++rows;

        return made;
    };
    const auto add_mask = [&](std::string text, std::string mask, std::size_t cursor) {
        list_hooks_.add(add(std::move(text))->on<tal::Run>([this, close, mask = std::move(mask), cursor](tal::Run&) {
            mask_->text = mask;
            mask_->cursor = cursor;
            close();
            mask_->focus();
        }));
    };
    const auto separate = [&] {
        menu.add_separator();
        ++rows;
    };

    for (const MaskField& one : fields) widest = std::max(widest, tal::text::width(one.text));

    for (const MaskField& one : fields) {
        const std::string room = one.said.empty() ? std::string{} : std::string(static_cast<std::size_t>(widest + 2 - tal::text::width(one.text)), ' ') + one.said;

        add_mask(one.text + room, typed.substr(0, at) + one.text + typed.substr(at), at + one.text.size());
    }

    if (!group) {
        separate();

        for (std::size_t kind = 0; kind < groups.size(); ++kind) {
            list_hooks_.add(add(groups[kind].said + " " + std::string{glyph("menu.more")})->on<tal::Run>([this, close, kind](tal::Run&) {
                close();
                drop_list(kind);
            }));

            const tal::Node* last = nullptr;

            for (const tal::Node& one : menu.children()) last = &one;

            kinds.push_back(last);
        }
    }

    if (!recent.empty()) separate();

    for (const std::string& one : recent) add_mask("↶  " + one, one, one.size());

    list_hooks_.add(list->on<tal::KeyEvent>([this, close, group, kinds](tal::KeyEvent& what) {
        const auto kind = std::find_if(kinds.begin(), kinds.end(), [](const tal::Node* one) { return one->focused(); });

        if (what.key == tal::Key{tal::Code::left} && group) {
            what.take();
            close();
            drop_list();
        } else if (what.key == tal::Key{tal::Code::right} && kind != kinds.end()) {
            what.take();
            close();
            drop_list(static_cast<std::size_t>(kind - kinds.begin()));
        }
    }));
    drop_above(*mask_, std::move(list), rows);
}

}
