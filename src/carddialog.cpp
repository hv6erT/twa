#include "twa/carddialog.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/button.hpp"
#include "talcite/bytes.hpp"
#include "talcite/column.hpp"
#include "talcite/editor.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/following.hpp"
#include "talcite/fs.hpp"
#include "talcite/grid.hpp"
#include "talcite/line.hpp"
#include "talcite/modals.hpp"
#include "talcite/promise.hpp"
#include "talcite/row.hpp"
#include "talcite/scroll.hpp"
#include "talcite/select.hpp"
#include "talcite/shape.hpp"
#include "talcite/span.hpp"
#include "talcite/tick.hpp"
#include "twa/candidatesdialog.hpp"
#include "twa/codecs.hpp"
#include "twa/episodesdialog.hpp"
#include "twa/lang.hpp"
#include "twa/layout.hpp"
#include "twa/nfo.hpp"
#include "twa/rewrite.hpp"
#include "dialogs.hpp"
#include "hotkey.hpp"
#include "matchwords.hpp"
#include "pictures.hpp"
#include "prompts.hpp"
#include "sheets.hpp"
#include "strokes.hpp"
#include "text.hpp"
#include "troubles.hpp"

namespace twa::ui {

// The card dialog: what is known about an item, and the only place that writes an NFO. It opens
// without any I/O (the fields come from the item's card, which the panel already has after the scan)
// and writes nothing by itself: Write is an explicit command, and Cancel and Esc leave without a
// trace. The form does not fit in twenty-four rows (a film has seventeen traits, plus the plot and
// the cast), so it is one column in a scroller: the identity, then the traits in the order of the
// rules table. Tab goes through the fields in order, and the view follows it, a mechanism of
// talcite.
//
// Field and trait: an empty field is an absent trait, which `describe` leaves alone; a field that
// had a value at opening and is empty at writing is an explicit "I cleared it", which goes to
// `drop`. The values stand in the fields as text: a list separated by commas, minutes as a number,
// a date as yyyy-mm-dd, yes/no as a choice, identifiers as kind=value, and the cast one row per
// actor as "Name as Role" (the thumbnail from the existing NFO stays when the name matches). Bad
// text does not go to disk: `value` throws, and the status line says in which field.
//
// The skeleton is talcite's `Form`, as for every dialog with buttons: title, body, buttons in the
// middle. The status line stands in the body, above the buttons. The field of one trait is a
// `Slot` node, like `Setting` in the options, and the translation between value and text belongs to
// the card model (`texted`, `valued`, `yeared`, `unyeared` in card.hpp).
//
// Writing is a promise held by the dialog: does the file exist, if so read it, `Nfo::bytes`,
// `describe` and `drop`, write beside, rename, close. Meanwhile the dialog says "writing..." and
// cannot be closed; after an error it stays open with the fields as entered, and the file beside
// is removed.

namespace {

using shelf::Actor;
using shelf::Kind;
using shelf::Rule;
using shelf::Trait;
using shelf::Value;

// The field text for a trait of the description, empty when the trait is absent.
std::string texted(const shelf::Description& what, Trait trait) {
    for (const auto& [held, value] : what.all())
        if (held == trait) return shelf::texted(value);

    return {};
}

// The field of one trait as a node, like `Setting` in the options: the control is its child (a
// text field, a yes/no choice, or an editor in a box of fixed height), and there is only one, so it
// is held in a variant. The field remembers whether it had a value at opening (only then does
// emptiness at writing mean `drop`) and the text from opening, by which it knows nobody touched it.
class Slot : public Hooked<talcite::ui::Node> {
public:
    // Builds the control that fits the rule's type, filled from the description.
    Slot(const Rule& rule, const shelf::Description& given, const Lang& said, const Keys<Deed>& keys)
        : trait_(rule.trait), had_(given.has(rule.trait)) {
        const std::string text = texted(given, rule.trait);

        if (rule.holds<bool>()) {
            const auto pick = std::make_shared<talcite::ui::Select>(
                std::vector<std::string>{said.get("card", "unset"), said.get("card", "yes"), said.get("card", "no")});

            if (const bool* flag = given.get<bool>(rule.trait)) pick->value(said.get("card", *flag ? "yes" : "no"));

            children().add(pick);
            control_ = pick;
        } else if (rule.trait == Trait::plot || rule.holds<std::vector<Actor>>()) {
            // An editor wants all the room there is, and in a scroller it would get an endless
            // one, so it sits in a box of fixed height: eight rows for the plot, six for the cast.
            const auto editor = std::make_shared<talcite::ui::Editor>();
            const auto box = std::make_shared<talcite::ui::Box>(
                talcite::ui::Size{talcite::ui::plenty, rule.trait == Trait::plot ? 8 : 6});

            editor->hold(talcite::bytes(text));
            keep(clipping(editor, keys));
            box->children().add(editor);
            children().add(box);

            control_ = editor;
            shown_ = editor->text();
        } else {
            const auto field = std::make_shared<talcite::ui::Field>(48, text);

            if (rule.holds<std::chrono::minutes>())
                field->allows([](char32_t one) { return one >= U'0' && one <= U'9'; });

            children().add(field);

            control_ = field;
            shown_ = trimmed(field->text());
        }
    }

    // The trait this field edits.
    [[nodiscard]] Trait trait() const { return trait_; }

    // Whether the trait had a value when the dialog opened.
    [[nodiscard]] bool had() const { return had_; }

    // Whether the control is an editor, which stands below its label rather than beside it.
    [[nodiscard]] bool tall() const { return std::holds_alternative<std::shared_ptr<talcite::ui::Editor>>(control_); }

    // The value from the field: emptiness is an absent trait; an untouched field gives the value
    // from opening, because the way through text does not always come back equal (a list goes
    // through commas, so the studio "Universal Pictures, Inc." would fall apart in two); bad text
    // throws with the trait's name.
    [[nodiscard]] std::optional<Value> value(const shelf::Description& given, const std::vector<Actor>& known) const {
        const Lang& said = Lang::instance();

        if (const auto* pick = std::get_if<std::shared_ptr<talcite::ui::Select>>(&control_)) {
            const std::optional<std::string> which = (*pick)->value();

            if (which == said.get("card", "yes")) return Value{true};
            if (which == said.get("card", "no")) return Value{false};

            return std::nullopt;
        }

        const auto* editor = std::get_if<std::shared_ptr<talcite::ui::Editor>>(&control_);
        const std::string text =
            editor != nullptr ? (*editor)->text()
                              : trimmed(std::get<std::shared_ptr<talcite::ui::Field>>(control_)->text());

        if (trimmed(text).empty()) return std::nullopt;

        if (adopted_ && text == adopted_text_) return adopted_;

        if (had_ && text == shown_)
            for (const auto& [trait, value] : given.all())
                if (trait == trait_) return value;

        const std::optional<Value> made = shelf::valued(shelf::rule(trait_), text, known);

        if (!made)
            throw std::invalid_argument{filled(said.get("card", "invalid"), {said.get("card", "trait", shelf::rule(trait_).name)})};

        return made;
    }

    // Focusing the field focuses its control.
    void focus() override {
        std::visit([](const auto& one) { one->focus(); }, control_);
    }

    // Puts a value from a candidate into the field. The field remembers it together with the text it
    // made of it: until somebody touches the field, writing takes the value, not the text, so a
    // comma-separated list does not split a studio with a comma in its name, and the cast keeps its
    // thumbnails.
    void adopt(const Value& given) {
        const Lang& said = Lang::instance();

        if (const auto* pick = std::get_if<std::shared_ptr<talcite::ui::Select>>(&control_)) {
            if (const bool* flag = std::get_if<bool>(&given)) (*pick)->value(said.get("card", *flag ? "yes" : "no"));

            return;
        }

        adopted_ = given;

        if (const auto* editor = std::get_if<std::shared_ptr<talcite::ui::Editor>>(&control_)) {
            (*editor)->hold(talcite::bytes(shelf::texted(given)));
            adopted_text_ = (*editor)->text();

            return;
        }

        const auto& field = std::get<std::shared_ptr<talcite::ui::Field>>(control_);

        field->text(shelf::texted(given));
        adopted_text_ = trimmed(field->text());
    }

private:
    Trait trait_;
    bool had_;
    std::string shown_;
    std::optional<Value> adopted_;
    std::string adopted_text_;
    std::variant<std::shared_ptr<talcite::ui::Field>, std::shared_ptr<talcite::ui::Select>,
                 std::shared_ptr<talcite::ui::Editor>>
        control_;
};

}

namespace {

// Where the picture goes: in place of the existing one when it has the same type; otherwise as
// poster in a film's folder, as folder in an album's folder, and for a loose film next to the video,
// under its name with the layout's suffix, just where the shelf scan looks for them.
std::filesystem::path postered(const shelf::Item& item, shelf::Layout layout, const std::string& ending) {
    if (!item.poster.empty() && lowered(talcite::fs::to_string(item.poster.extension())) == ending) return item.poster;

    if (shelf::media(item.path) != shelf::Media::video)
        return item.path / talcite::fs::from_string(std::string{shelf::pictured_as(item.card.identity.kind)} + ending);

    return item.path.parent_path() / talcite::fs::from_string(talcite::fs::to_string(item.path.stem()) +
                                                              std::string{shelf::convention(layout).poster} + ending);
}

// The words of the picture, for a film's poster or an album's cover: the field, the writing, a
// picture that did not arrive, the button and window for a picture from a file, the sentence when it
// is ready, the writing with it, and the field when it holds it.
struct Worded {
    const char* tick;
    const char* busy;
    const char* missed;
    const char* file;
    const char* ready;
    const char* placing;
    const char* from;
};

// The picture words for the kind: cover words for an album, poster words for everything else.
Worded worded(shelf::Kind kind) {
    if (kind == shelf::Kind::album)
        return {"cover", "covering", "uncovered", "coverfile", "coverready", "coverplacing", "coverfrom"};

    return {"poster", "posting", "unpostered", "posterfile", "posterready", "posterplacing", "posterfrom"};
}

}

struct CardDialog::Held {
    shelf::Item item;
    shelf::Library on;
    codecs::Xml codec;
    std::optional<shelf::Search> search;
    talcite::Seam<talcite::ImageProvider> images;
    Purpose purpose = Purpose::writing;

    // The card the person described, when the dialog only describes (`Purpose::describing`).
    std::optional<shelf::Card> described;

    std::shared_ptr<talcite::ui::Span> status;
    std::shared_ptr<talcite::ui::Span> whence;
    std::shared_ptr<talcite::ui::Button> write;

    // The picture that goes with Write, in one field (`poster`): the poster of the candidate whose
    // description stands in the fields (`picked`), or a picture from a file on the disk (`drawn`),
    // whichever was chosen last. The field joins the dialog's body (`body`) the first time there is
    // a picture to offer; before that it would be a meaningless disabled bar. Its text says where
    // the picture comes from, unticking it sends none, and it is disabled when there is none. A
    // picture from a file is read and checked when it is chosen (`drawing`), and nothing goes to
    // disk before Write. The candidate's poster the candidates window already brought (`fetched`)
    // is written as it came, so it is not downloaded a second time.
    std::shared_ptr<talcite::ui::Tick> poster;
    std::optional<shelf::Candidate> picked;
    std::optional<talcite::Bytes> fetched;
    std::shared_ptr<talcite::ui::Column> body;

    struct Drawn {
        talcite::Bytes bytes;
        std::string ending;
        std::string name;
    };

    std::optional<Drawn> drawn;
    std::optional<talcite::Promise<void>> drawing;

    std::shared_ptr<talcite::ui::Field> named;
    std::shared_ptr<talcite::ui::Field> yeared;
    std::shared_ptr<talcite::ui::Field> by;

    std::vector<std::shared_ptr<Slot>> slots;

    std::optional<talcite::Promise<void>> writing;
    std::optional<talcite::Promise<void>> seeking;
    bool changed = false;

    // The description from a candidate into the fields: the title and the year into the identity,
    // the traits the kind has into their fields. A trait the candidate does not have stays as it
    // was, since a source does not know everything about it. The status line names the button that
    // takes the description, and below it stand the sources the description was made from, with the
    // addresses of their entries. The candidate's poster comes along when it is already here
    // (`brought`).
    void adopted(const shelf::Candidate& from, std::optional<talcite::Bytes> brought) {
        const Lang& said = Lang::instance();
        const shelf::Card& card = from.card;

        if (!card.identity.title.empty()) named->text(card.identity.title);

        if (card.identity.years.from) yeared->text(std::to_string(*card.identity.years.from));

        for (const std::shared_ptr<Slot>& slot : slots)
            for (const auto& [trait, value] : card.description.all())
                if (trait == slot->trait()) slot->adopt(value);

        status->text(said.get("card", purpose == Purpose::describing ? "adopted" : "sourced"));

        // The addresses of the sources are links to their entries (`twa.link`).
        if (search) {
            whence->text(credited(shelf::origins(*search, from), said));
            whence->marks().all(talcite::ui::addressed(whence->text(), "twa.link"));
        }

        picked = from;
        fetched = std::move(brought);

        // A candidate with a poster comes after the picture from a file, so it takes its place; one
        // without leaves the picture as it is.
        const bool fetching = fetchable();

        if (fetching) drawn.reset();

        pictured(fetching);
    }

    // Whether the candidate in the fields has a poster to fetch.
    [[nodiscard]] bool fetchable() const { return search && picked && shelf::picturable(*search, *picked); }

    // Brings the picture field in line with what there is to send: the picture from a file when one
    // is drawn, else the candidate's poster, else nothing, and then the field is disabled. A picture
    // just chosen (`fresh`) ticks the field.
    void pictured(bool fresh) {
        if (!poster) return;

        const Lang& said = Lang::instance();
        const Worded words = worded(item.card.identity.kind);
        const bool any = drawn || fetchable();

        if (any && poster->parent() == nullptr) body->children().add(poster);

        poster->text(drawn ? filled(said.get("card", words.from), {drawn->name}) : said.get("card", words.tick, "text"));
        poster->enabled(any);

        if (fresh && any) poster->ticked(true);
    }

    // Reads the picture file and checks it as a poster, on the pool, without writing anything: a
    // file larger than a poster may be is refused before it is read, one that is not a picture
    // after. A good one stands ready for Write (`drawn`) in place of the candidate's poster, in the
    // ticked picture field; a bad one takes back an earlier picture from a file too, since another
    // was asked for. The status line tells either way.
    void drawn_from(const std::filesystem::path& where) {
        const Worded words = worded(item.card.identity.kind);
        const std::string name = talcite::fs::to_string(where.filename());

        status->text(Lang::instance().get("card", "reading"));

        drawing.emplace(talcite::fs::size(where)
                            .then([where](std::uintmax_t much) {
                                if (much > shelf::poster_most) throw std::runtime_error{"The poster is too large."};

                                return talcite::fs::read(where);
                            })
                            .then([pictures = images, name](talcite::Bytes got) {
                                std::string ending = shelf::proven(got, pictures);

                                return Drawn{std::move(got), std::move(ending), name};
                            })
                            .here()
                            .then([this, words, name](Drawn got) {
                                drawn = std::move(got);
                                drawing.reset();

                                pictured(true);

                                status->text(filled(Lang::instance().get("card", words.ready), {name}));
                            })
                            .recover([this](const std::exception& why) {
                                drawn.reset();
                                drawing.reset();

                                pictured(false);

                                status->text(explained(why, Lang::instance()));
                            }));
    }

    // A writing that did not end, with the reason in the status line. When the NFO stands but the
    // picture did not arrive (`noted`), the dialog stays with the reason, and a second writing does
    // not retry it, since the picture field is unticked and a picture from a file is let go.
    void missed(bool noted, const Worded& words, const std::exception& why) {
        if (noted) {
            changed = true;
            drawn.reset();

            if (poster) poster->ticked(false);

            pictured(false);
        }

        const std::string told = explained(why, Lang::instance());

        status->text(noted ? filled(Lang::instance().get("card", words.missed), {told}) : told);
        writing.reset();
    }
};

namespace {

// The sections of the card: identity, description, people, identifiers, each under a separator,
// without tabs. A trait belongs to a section by its kind; within the section it stands in the order
// of the rules table.
enum class Part : std::uint8_t { identity, description, people, ids };

constexpr std::array<std::pair<Part, const char*>, 4> parts{{{Part::identity, "identity"},
                                                             {Part::description, "description"},
                                                             {Part::people, "people"},
                                                             {Part::ids, "ids"}}};

// The section a trait belongs to.
Part part_of(Trait trait) {
    switch (trait) {
        case Trait::original: return Part::identity;
        case Trait::director:
        case Trait::writer:
        case Trait::cast: return Part::people;
        case Trait::ids: return Part::ids;
        default: return Part::description;
    }
}

using Lines = std::vector<std::pair<std::string, std::shared_ptr<talcite::ui::Node>>>;

// The page, built once: the sections in order, each with its rows, in a grid whose first column
// holds the labels, as wide as the widest on the whole page, so every value starts in one column.
// An editor stands below its label, over the whole width, because it wants all of it; so does a
// section's separator. A section without any trait gets no separator.
std::shared_ptr<talcite::ui::Grid> paged(const Lines& lines, const std::vector<std::shared_ptr<Slot>>& slots, const Lang& said) {
    std::vector<std::pair<std::string, Lines>> sections;

    for (const auto& [part, key] : parts) {
        Lines all = part == Part::identity ? lines : Lines{};

        for (const std::shared_ptr<Slot>& slot : slots) {
            if (part_of(slot->trait()) != part) continue;

            const std::string label = said.get("card", "trait", shelf::rule(slot->trait()).name);

            if (slot->tall()) {
                all.emplace_back(label, nullptr);
                all.emplace_back(std::string{}, slot);
            } else {
                all.emplace_back(label, slot);
            }
        }

        if (!all.empty()) sections.emplace_back(said.get("card", "section", key), std::move(all));
    }

    const auto page = std::make_shared<talcite::ui::Grid>(1);

    for (const auto& [title, all] : sections) {
        page->children().add(std::make_shared<talcite::ui::Line>(title));

        for (const auto& [label, node] : all) {
            if (!node) {
                page->children().add(std::make_shared<talcite::ui::Span>(label));

                continue;
            }

            if (label.empty()) {
                page->children().add(node);

                continue;
            }

            page->children().add(ranked({std::make_shared<talcite::ui::Span>(label), node}));
        }
    }

    return page;
}

}

// The fields and the body of the card: the identity fields (the title, the year or years, the
// author when the kind has one), a field for every trait the kind has in the order of the rules
// table, the heading with what the item is made of, the page in a scroller, the status line, the
// sources line of a card that searches the web, and, when `picturing`, the tick of the picture.
// The settings give the clipboard keys of the editors (the plot and the cast), the same as in the
// editor; the dialog reads them once and keeps no hold on the settings.
void CardDialog::bodied(const Store& settings, bool picturing) {
    const Lang& said = Lang::instance();
    const Keys<Deed> keys = Keys<Deed>::read(settings);

    const shelf::Identity& who = kept_->item.card.identity;
    const shelf::Nature& nature = shelf::nature(who.kind);

    kept_->named = std::make_shared<talcite::ui::Field>(48, who.title);
    kept_->yeared = std::make_shared<talcite::ui::Field>(12, shelf::yeared(who.years, nature.ranged));
    kept_->yeared->allows([](char32_t one) { return (one >= U'0' && one <= U'9') || one == U'-'; });

    if (nature.by) kept_->by = std::make_shared<talcite::ui::Field>(48, who.by);

    for (const Rule& rule : shelf::rules())
        if (shelf::has(rule.kinds, who.kind)) kept_->slots.push_back(std::make_shared<Slot>(rule, kept_->item.card.description, said, keys));

    Lines lines;

    lines.emplace_back(said.get("card", "name"), kept_->named);
    lines.emplace_back(said.get("card", nature.ranged ? "years" : "year"), kept_->yeared);

    if (kept_->by) lines.emplace_back(said.get("card", "by"), kept_->by);

    // The body: the heading, the page in a scroller, the status line. A scroller wants as much as it
    // gets, and a column gives to its children in turn, so a tall page would push the status line
    // past the frame; hence a box that wants "as much as the page wants, but leave two rows": the
    // gap and the status. The form sets the buttons aside itself before it asks the body (talcite's
    // `Form` counts the room from the bottom).
    const auto heading = std::make_shared<Hint>(said.get("kind", nature.name) + " · " + talcite::fs::to_string(kept_->item.path.filename()));

    const auto scrolled = std::make_shared<talcite::ui::Scroll>(talcite::ui::Axis::vertical, talcite::ui::ScrollShape{true, true});

    scrolled->children().add(paged(lines, kept_->slots, said));

    const std::weak_ptr<talcite::ui::Scroll> midst = scrolled;

    // The width is up to eighty columns with a gap from the edges: the scroller wants the full
    // width, so without a limit the card would stretch across the whole screen of a wide terminal.
    const std::string made_of = composition(kept_->item);
    // Below the status, for a card that searches the web, two rows for "Sources:" with addresses.
    const int below = (picturing ? 3 : 2) + (kept_->search ? 2 : 0);

    const auto bounded = std::make_shared<talcite::ui::Box>([midst, below](talcite::ui::Size room) {
        const auto kept = midst.lock();
        const int wide = std::min(76, std::max(room.wide - 6, 0));
        const int most = std::max(room.high - below, 0);

        if (!kept) return talcite::ui::Size{wide, most};

        return talcite::ui::Size{wide, std::min(kept->wants({wide, most}).high, most)};
    });

    bounded->children().add(scrolled);

    kept_->status = std::make_shared<HintStatus>();
    kept_->whence = std::make_shared<HintStatus>();
    kept_->whence->wrapped(true);

    body()->children().add(heading);

    if (!made_of.empty()) body()->children().add(std::make_shared<Hint>(made_of));

    body()->children().add(std::make_shared<talcite::ui::Blank>(talcite::ui::Size{0, 1}));
    body()->children().add(bounded);
    body()->children().add(std::make_shared<talcite::ui::Blank>(talcite::ui::Size{0, 1}));
    body()->children().add(kept_->status);

    if (kept_->search) body()->children().add(kept_->whence);

    // The picture field is made when the kind has a poster or a cover and the dialog has a decoder
    // to check one with; it joins the dialog when there is a picture to offer (`pictured`), from the
    // web or from a file. The page box keeps a row for it from the start (`below`), so that the
    // choice does not rearrange the dialog.
    if (picturing) {
        const char* tick = worded(who.kind).tick;

        kept_->poster = std::make_shared<talcite::ui::Tick>(said.get("card", tick, "text"), true);
        kept_->body = body();

        hotkeyed(kept_->poster->keys(), said.get("card", tick, "key"));
    }
}

// The buttons of the card: Write (Use when `describing`), Search the web for a card that searches,
// the picture from a file when `picturing`, the episodes of a series, and Cancel, each with its
// key. Without a place for the NFO (a kind without NFO) or without an XML provider there is no
// writing: the button is disabled, and the status line says why, so the user does not guess. A
// picture from a file would wait for a Write that cannot come, so its button goes dim too. A
// dialog that only describes needs neither.
void CardDialog::buttoned(bool describing, bool picturing) {
    const Lang& said = Lang::instance();
    const shelf::Identity& who = kept_->item.card.identity;

    const char* first = describing ? "use" : "write";

    kept_->write = buttons().add(said.get("card", first, "text"));

    std::shared_ptr<talcite::ui::Button> online;

    if (kept_->search) online = buttons().add(said.get("card", "online", "text"));

    // A picture from a file needs only a decoder to check it with, not the web.
    const char* filing = worded(who.kind).file;

    std::shared_ptr<talcite::ui::Button> filed;

    if (picturing) filed = buttons().add(said.get("card", filing, "text"));

    // A series has its episodes in a window of their own, where their titles are corrected all at
    // once.
    std::shared_ptr<talcite::ui::Button> listed;

    if (!describing && who.kind == Kind::series) listed = buttons().add(said.get("card", "episodes", "text"));

    const auto cancel = buttons().add(said.get("dialog", "cancel", "text"));

    for (const auto& [button, branch, key] :
         {std::tuple{kept_->write, "card", first}, std::tuple{online, "card", "online"}, std::tuple{filed, "card", filing},
          std::tuple{listed, "card", "episodes"}, std::tuple{cancel, "dialog", "cancel"}}) {
        if (!button) continue;

        hotkeyed(button->keys(), said.get(branch, key, "key"));
    }

    if (online)
        keep(online->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            sought_online();

            return true;
        }));

    if (filed)
        keep(filed->on<talcite::ui::PickEvent>([this, filing](talcite::ui::PickEvent&) {
            filed_picture(filing);

            return true;
        }));

    if (listed)
        keep(listed->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            listed_episodes();

            return true;
        }));

    kept_->write->primary(true);

    if (!describing && kept_->item.nfo.empty()) {
        kept_->write->enabled(false);
        kept_->status->text(said.get("card", "nowhere"));
    } else if (!describing && !kept_->codec.bound()) {
        kept_->write->enabled(false);
        kept_->status->text(said.get("card", "unbound"));
    }

    if (filed && !kept_->write->enabled()) filed->enabled(false);

    keep(kept_->write->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        write();

        return true;
    }));

    keep(cancel->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        if (!busy()) close();

        return true;
    }));
}

// Builds the dialog for the item: its fields and body (`bodied`) and its buttons (`buttoned`), and
// Esc, which closes it unless it is busy. The picture field is there when the kind has a poster or
// a cover and the dialog has a decoder.
//
// A dialog that only describes (`Purpose::describing`, the plan window's "Describe by hand") writes
// nothing: its first button takes the card from the fields as the answer (`described`) and closes,
// and the NFO is written when the plan is carried out. It has no picture field and no episodes,
// since those go to the disk at once.
CardDialog::CardDialog(const Store& settings, shelf::Item item, shelf::Library library, codecs::Xml codec,
                       std::optional<shelf::Search> search, talcite::Seam<talcite::ImageProvider> images, Purpose purpose)
    : Hooked<talcite::ui::Form>(Lang::instance().get("card", "title")), kept_(std::make_unique<Held>()) {
    kept_->item = std::move(item);
    kept_->on = std::move(library);
    kept_->codec = std::move(codec);
    kept_->images = std::move(images);
    kept_->purpose = purpose;

    const bool describing = purpose == Purpose::describing;

    if (search && !search->sources.empty()) kept_->search = std::move(search);

    const shelf::Kind kind = kept_->item.card.identity.kind;
    const bool picturing = !describing && kept_->images.bound() && (kind == shelf::Kind::movie || kind == shelf::Kind::album);

    bodied(settings, picturing);

    spare(*this);
    keep(helpful(*this, "card"));

    buttoned(describing, picturing);

    keep(on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::escape) return false;

        if (!busy()) close();

        return true;
    }));
}

CardDialog::~CardDialog() = default;

// Search the web: candidates for the title and year from the fields, in the candidates dialog;
// the choice fetches the description from the source (unless the candidates dialog already has
// it) and puts it into the fields. Nothing goes to disk: only Write writes, so Cancel leaves the
// file as it was. A problem with the source is told in the status line.
void CardDialog::sought_online() {
    Held& mine = *kept_;

    if (busy() || mine.seeking || mine.drawing) return;

    shelf::Identity wanted = mine.item.card.identity;

    wanted.title = trimmed(mine.named->text());

    if (const std::optional<shelf::Years> years = shelf::unyeared(mine.yeared->text())) wanted.years = *years;

    mine.status->text(Lang::instance().get("card", "seeking"));

    mine.seeking.emplace(
        shelf::sought(*mine.search, wanted)
            .here()
            .then([this, wanted](std::vector<shelf::Ranked> found) {
                Held& self = *kept_;

                self.status->text({});

                talcite::ui::Modals* modals = layered(*this);

                // The promise is released in the last link, as in the plan window: released
                // at the start, it would take `recover` with it, and a problem with the
                // candidates dialog would leave the status line at "searching".
                if (modals == nullptr) {
                    self.seeking.reset();

                    return;
                }

                const auto dialog =
                    std::make_shared<CandidatesDialog>(wanted, std::move(found), *self.search, self.images);
                const std::weak_ptr<CandidatesDialog> held = dialog;

                dialog->keep(dialog->on<talcite::ui::CloseEvent>([this, held](talcite::ui::CloseEvent&) {
                    const auto answered = held.lock();

                    if (!answered) return false;

                    const std::optional<CandidatesDialog::Answer> answer = answered->answer();

                    if (!answer || answer->kind != CandidatesDialog::Answer::Kind::picked) return false;

                    const shelf::Candidate one = answer->candidates[answer->chosen].candidate;

                    if (answer->detail) {
                        kept_->adopted(*answer->detail, answer->poster);

                        return false;
                    }

                    kept_->status->text(Lang::instance().get("card", "fetching"));

                    kept_->seeking.emplace(shelf::detailed(*kept_->search, one)
                                               .here()
                                               .then([this, brought = answer->poster](shelf::Candidate got) {
                                                   kept_->seeking.reset();
                                                   kept_->adopted(got, brought);
                                               })
                                               .recover([this](const std::exception& why) {
                                                   kept_->seeking.reset();
                                                   kept_->status->text(troubled(why, Lang::instance()));
                                               }));

                    return false;
                }));

                modals->open(dialog);

                kept_->seeking.reset();
            })
            .recover([this](const std::exception& why) {
                kept_->seeking.reset();
                kept_->status->text(troubled(why, Lang::instance()));
            }));
}

// Poster from file...: a window for the path of the picture, starting in the item's folder,
// where a picture usually lies; a relative path counts from there. The picture is read and
// checked at once (`drawn_from`), and only Write puts it in place.
void CardDialog::filed_picture(const char* filing) {
    Held& mine = *kept_;

    // While a description is on its way, its answer would come after the picture and take
    // its place; one choice at a time.
    if (busy() || mine.drawing || mine.seeking) return;

    talcite::ui::Modals* modals = layered(*this);

    if (modals == nullptr) return;

    const Lang& said = Lang::instance();

    const std::filesystem::path base =
        shelf::media(mine.item.path) == shelf::Media::video ? mine.item.path.parent_path() : mine.item.path;

    const auto asked = std::make_shared<Destination>(said.get("card", filing, "title"), said.get("card", "picture"),
                                                     talcite::fs::to_string(base / ""), std::vector<std::filesystem::path>{});
    const std::weak_ptr<Destination> held = asked;

    asked->keep(asked->on<talcite::ui::CloseEvent>([this, held, base](talcite::ui::CloseEvent&) {
        const auto answered = held.lock();

        if (answered && answered->changed()) kept_->drawn_from(base / talcite::fs::from_string(answered->value()));

        return false;
    }));

    modals->open(asked);
}

// The episodes window writes episode NFOs of its own, so the card stays as it is; it only learns
// that the disk changed, for the panel to look again.
void CardDialog::listed_episodes() {
    Held& mine = *kept_;

    // A description or a picture on its way would answer over the episodes window.
    if (busy() || mine.seeking || mine.drawing) return;

    talcite::ui::Modals* modals = layered(*this);

    if (modals == nullptr) return;

    const auto asked = std::make_shared<EpisodesDialog>(mine.item, mine.on, codecs::Readers{mine.codec});
    const std::weak_ptr<EpisodesDialog> held = asked;

    asked->keep(asked->on<talcite::ui::CloseEvent>([this, held](talcite::ui::CloseEvent&) {
        const auto answered = held.lock();

        if (answered && answered->changed()) kept_->changed = true;

        return false;
    }));

    modals->open(asked);
}


// The card from the fields: the identity from the identity fields (the kind, number and parent
// stay, since the place on the shelf tells them, not the dialog), the description from the traits
// whose field is not empty. Bad text throws `invalid_argument` with the field's name.
shelf::Card CardDialog::value() const {
    const Lang& said = Lang::instance();

    shelf::Card made = kept_->item.card;

    made.identity.title = trimmed(kept_->named->text());

    const std::optional<shelf::Years> years = shelf::unyeared(kept_->yeared->text());

    if (!years) throw std::invalid_argument{filled(said.get("card", "invalid"), {said.get("card", "year")})};

    made.identity.years = *years;

    if (kept_->by) made.identity.by = trimmed(kept_->by->text());

    const shelf::Description& given = kept_->item.card.description;
    const std::vector<Actor>* known = given.get<std::vector<Actor>>(Trait::cast);

    made.description = {};

    for (const std::shared_ptr<Slot>& slot : kept_->slots)
        if (const std::optional<Value> value = slot->value(given, known ? *known : std::vector<Actor>{}))
            made.description.set(slot->trait(), *value);

    // The same check as for a name from disk: the kinds table promises it at every entry point.
    if (!shelf::valid(made.identity)) throw std::invalid_argument{said.get("card", "unsound")};

    return made;
}

namespace {

// Opens the rewrite, writes the bytes into it and seals it; dropping what is left is the caller's.
talcite::Promise<void> sealed(const Rewrite& put, talcite::Bytes bytes) {
    return put.open().then([put, bytes = std::move(bytes)] { return put.write(bytes); }).then([put] {
        return put.seal();
    });
}

// The card into the NFO at `where`: the file read when it is there, the card described over it, the
// traits the person emptied dropped (`forgotten`), and the result written through `rewrite`.
talcite::Promise<void> carded(const std::filesystem::path& where, const Rewrite& rewrite, const codecs::Xml& codec,
                              const shelf::Card& card, shelf::Layout layout, const std::vector<Trait>& forgotten) {
    return talcite::fs::exists(where)
        .then([where](bool there) -> talcite::Promise<talcite::Bytes> {
            if (there) return talcite::fs::read(where);

            return talcite::ready(talcite::Bytes{});
        })
        .then([codec, card, layout, forgotten](talcite::Bytes got) {
            shelf::Nfo one{codec};

            if (!got.empty()) one.bytes(got);

            one.describe(card, layout);

            for (const Trait trait : forgotten) one.drop(trait);

            return one.bytes();
        })
        .then([rewrite](talcite::Bytes made) { return sealed(rewrite, std::move(made)); });
}

// The picture from a file, checked when it was chosen, written beside the NFO like the NFO.
talcite::Promise<void> drawn_put(const shelf::Item& item, shelf::Layout layout, const std::string& ending,
                                 talcite::Bytes bytes) {
    const Rewrite put{postered(item, layout, ending), Rewrite::Way::automatic};

    return sealed(put, std::move(bytes)).finally([put] { put.drop(); });
}

// The candidate's poster after the NFO: downloaded unless the candidates window brought it
// (`brought`), checked as a picture, and written like the NFO, through `Rewrite`.
talcite::Promise<void> poster_put(const shelf::Search& search, const shelf::Candidate& wanted,
                                  std::optional<talcite::Bytes> brought, talcite::Seam<talcite::ImageProvider> images,
                                  const shelf::Item& item, shelf::Layout layout) {
    const auto aside = std::make_shared<std::optional<Rewrite>>();

    return (brought ? talcite::ready(*brought) : shelf::posted(search, wanted))
        .then([images, item, layout, aside](talcite::Bytes got) {
            const std::string ending = shelf::proven(got, images);

            aside->emplace(postered(item, layout, ending), Rewrite::Way::automatic);

            return sealed(**aside, std::move(got));
        })
        .finally([aside] {
            if (*aside) (*aside)->drop();
        });
}

}

// Writing: the card is checked at once, on the main thread, so that an error in a field costs not a
// single read; then the promise. Reading the existing file is inside it, not at the dialog's
// opening: the dialog opens without the disk, and the file may have changed since the scan saw it.
// A dialog that only describes takes the checked card as its answer and closes.
void CardDialog::write() {
    const Lang& said = Lang::instance();

    if (kept_->purpose == Purpose::describing) {
        if (kept_->seeking) return;

        try {
            kept_->described = value();
        } catch (const std::exception& why) {
            kept_->status->text(why.what());

            return;
        }

        const auto held = shared_from_this();

        close();

        return;
    }

    if (busy() || kept_->drawing || kept_->item.nfo.empty() || !kept_->codec.bound()) return;

    shelf::Card card;

    try {
        card = value();
    } catch (const std::exception& why) {
        kept_->status->text(why.what());

        return;
    }

    std::vector<Trait> forgotten;

    for (const std::shared_ptr<Slot>& slot : kept_->slots)
        if (slot->had() && !card.description.has(slot->trait())) forgotten.push_back(slot->trait());

    const std::filesystem::path where = kept_->item.nfo;

    // The NFO lies in the user's library, so it is written like a file from the editor: through
    // `Rewrite`, the automatic way. A link stays a link, the permissions follow the target, and an
    // abandoned write is cleaned up by the pool.
    const Rewrite rewrite{where, Rewrite::Way::automatic};

    const codecs::Xml codec = kept_->codec;
    const shelf::Layout layout = kept_->on.layout;
    const std::weak_ptr<CardDialog> weak = std::static_pointer_cast<CardDialog>(shared_from_this());

    // The picture goes with the writing when its field stands in the dialog, is ticked and is
    // enabled: the one from a file when there is one (`drawn`), otherwise the candidate's poster.
    const bool sending =
        kept_->poster && kept_->poster->parent() != nullptr && kept_->poster->enabled() && kept_->poster->ticked();
    const std::optional<Held::Drawn> filed = sending ? kept_->drawn : std::nullopt;
    const std::optional<shelf::Candidate> wanted = sending && !filed ? kept_->picked : std::nullopt;
    const std::optional<talcite::Bytes> brought = wanted ? kept_->fetched : std::nullopt;
    const auto noted = std::make_shared<bool>(false);

    const Worded words = worded(kept_->item.card.identity.kind);

    kept_->status->text(said.get("card", filed ? words.placing : wanted ? words.busy : "writing"));

    kept_->writing.emplace(
        carded(where, rewrite, codec, card, layout, forgotten)
            .then([noted, filed, wanted, brought, search = kept_->search, images = kept_->images, item = kept_->item,
                   layout]() -> talcite::Promise<void> {
                *noted = true;

                if (filed) return drawn_put(item, layout, filed->ending, filed->bytes);

                if (!wanted) return talcite::ready();

                return poster_put(*search, *wanted, brought, images, item, layout);
            })
            .here()
            .then([weak] {
                const auto self = weak.lock();

                if (!self) return;

                self->kept_->changed = true;
                self->kept_->writing.reset();
                self->close();
            })
            .recover([weak, noted, words](const std::exception& why) {
                if (const auto self = weak.lock()) self->kept_->missed(*noted, words, why);
            })
            // Whatever the ending, a write that did not seal leaves nothing beside the NFO; a sealed
            // one has nothing left to drop.
            .finally([rewrite] { rewrite.drop(); }));
}

// Whether a writing is in progress; meanwhile the dialog cannot be closed.
bool CardDialog::busy() const { return kept_->writing.has_value(); }

// Whether anything was written to disk, so that the panel knows to look again.
bool CardDialog::changed() const { return kept_->changed; }

// The text of the status line.
const std::string& CardDialog::status() const { return kept_->status->text(); }

// The text of the sources line below the status.
const std::string& CardDialog::whence() const { return kept_->whence->text(); }

// The card the person described, when the dialog only describes; nothing before that, after Cancel,
// and in a dialog that writes.
const std::optional<shelf::Card>& CardDialog::described() const { return kept_->described; }

}
