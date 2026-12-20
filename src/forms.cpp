#include "forms.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <utility>

#include "tal/crypto.hpp"
#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/menu.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "archiving.hpp"
#include "library.hpp"
#include "said.hpp"

namespace twa {

namespace {

// How wide the labels before the fields of the window of a login are.
constexpr int login_label_wide = 13;

// The names Windows keeps for devices, whatever the extension after them.
constexpr std::array<std::string_view, 22> reserved{"CON",  "PRN",  "AUX",  "NUL",  "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7",
                                                    "COM8", "COM9", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"};

// The text and the letter of an answer.
std::pair<std::string, char32_t> answer_said(Answer one) {
    switch (one) {
        case Answer::replace: return {said::forms::answers::replace::text(), said::forms::answers::replace::key()};
        case Answer::both: return {said::forms::answers::both::text(), said::forms::answers::both::key()};
        case Answer::merge: return {said::forms::answers::merge::text(), said::forms::answers::merge::key()};
        case Answer::skip: return {said::forms::answers::skip::text(), said::forms::answers::skip::key()};
        case Answer::retry: return {said::forms::answers::retry::text(), said::forms::answers::retry::key()};
        case Answer::erase: return {said::forms::answers::erase::text(), said::forms::answers::erase::key()};
        case Answer::abort: return {said::forms::answers::abort::text(), said::forms::answers::abort::key()};
        case Answer::elevate: return {said::forms::answers::elevate::text(), said::forms::answers::elevate::key()};
    }

    return {};
}

// Whether `one` is a folder itself.
bool folder(const tal::fs::Entry& one) { return one.type == tal::fs::Type::folder; }

// The number of characters of `text` (not of its bytes).
std::size_t letters(std::string_view text) {
    return static_cast<std::size_t>(std::count_if(text.begin(), text.end(), [](char one) { return (static_cast<unsigned char>(one) & 0xC0U) != 0x80U; }));
}

// A line of a clash about one side, its label padded to `wide` characters: its size and when it
// changed.
std::string side_said(const std::string& label, std::size_t wide, const tal::fs::Entry& one) {
    const std::string when = tal::text::date(one.modified, tal::text::Style::stamp);

    return label + std::string(wide - std::min(wide, letters(label)) + 1, ' ') + tal::text::size(one.size) + " · " + when;
}

// The title of the window asking `one` for an operation of the kind `kind`.
std::string title_of(const Question& one, Operation::Kind kind) {
    if (one.concern == Question::Concern::trashless) return said::forms::trashless();

    if (one.concern == Question::Concern::readonly) {
        if (folder(one.source)) return said::forms::readonly::inside_title();

        return one.source.attributes.readonly ? said::forms::readonly::title() : said::forms::readonly::system_title();
    }

    if (one.concern == Question::Concern::clash && one.target) {
        if (folder(one.source) && folder(*one.target)) return said::forms::clash_folder();

        if (folder(one.source) != folder(*one.target)) return said::forms::clash_mixed();

        return said::forms::clash_file();
    }

    switch (kind) {
        case Operation::Kind::copy: return said::forms::cannot::copy();
        case Operation::Kind::move: return said::forms::cannot::move();
        case Operation::Kind::trash: return said::forms::cannot::trash();
        case Operation::Kind::erase: return said::forms::cannot::erase();
        case Operation::Kind::undo: return said::forms::cannot::undo();
        case Operation::Kind::redo: return said::forms::cannot::redo();
        case Operation::Kind::alter: return said::forms::cannot::alter();
        case Operation::Kind::check: return said::forms::cannot::check();
        case Operation::Kind::finish: return said::forms::cannot::finish();
        case Operation::Kind::take_back: return said::forms::cannot::take_back();
        case Operation::Kind::fetch: return said::forms::cannot::fetch();
        case Operation::Kind::review: return said::forms::cannot::review();
        case Operation::Kind::archive: return said::forms::cannot::archive();
        case Operation::Kind::pack: return said::forms::cannot::pack();
        case Operation::Kind::restore: return said::forms::cannot::restore();
    }

    return {};
}

// The words of the tick that answers the rest of the same sort the same way: for a refusal that
// offers the rights of an administrator, the next refusals.
std::string always_said(const Question& one) {
    if (one.concern == Question::Concern::trouble && std::find(one.offered.begin(), one.offered.end(), Answer::elevate) != one.offered.end()) return said::forms::always::refusals();

    if (one.concern == Question::Concern::trouble) return said::forms::always::troubles();

    if (one.concern == Question::Concern::readonly) return said::forms::always::readonly();

    if (one.concern == Question::Concern::clash && one.target && folder(one.source) && folder(*one.target)) return said::forms::always::folders();

    if (one.concern == Question::Concern::clash && one.target && !folder(one.source) && !folder(*one.target)) return said::forms::always::files();

    return said::forms::always::rest();
}

}

// Why `name` cannot name an entry, or none: empty, "." or "..", a slash or a NUL anywhere; on
// Windows (`windows`) also the letters <>:"|?*\ and the control characters, a dot or a space at
// the end, and the names kept for devices (CON, NUL, COM1, … also with an extension).
std::optional<std::string> flaw(std::string_view name, bool windows) {
    if (name.empty()) return said::forms::flaw::empty();

    if (name == "." || name == "..") return said::forms::flaw::dots();

    for (const char one : name) {
        const auto code = static_cast<unsigned char>(one);

        if (one == '/' || one == '\0') return said::forms::flaw::letter(std::string(1, one == '\0' ? '?' : one));

        if (windows && (code < 32 || std::string_view{"<>:\"|?*\\"}.find(one) != std::string_view::npos)) return said::forms::flaw::letter(code < 32 ? "^" + std::string(1, static_cast<char>('@' + code)) : std::string(1, one));
    }

    if (!windows) return std::nullopt;

    if (name.back() == '.' || name.back() == ' ') return said::forms::flaw::end();

    std::string base{name.substr(0, name.find('.'))};

    std::transform(base.begin(), base.end(), base.begin(), [](char one) { return static_cast<char>(std::toupper(static_cast<unsigned char>(one))); });

    if (std::find(reserved.begin(), reserved.end(), base) != reserved.end()) return said::forms::flaw::reserved(std::string{name});

    return std::nullopt;
}

// The button of the action `one` inside `from`, or none.
tal::Button* button_of(tal::Node& from, const tal::Action& one) {
    if (auto* button = dynamic_cast<tal::Button*>(&from); button != nullptr && &button->action() == &one) return button;

    for (tal::Node& child : from.children())
        if (tal::Button* found = button_of(child, one)) return found;

    return nullptr;
}

// Makes the button of the action `one` inside `within` the primary one, the window's main answer
// in the look of the primary button; nothing when there is no such button.
void make_primary(tal::Node& within, const tal::Action& one) {
    if (tal::Button* found = button_of(within, one)) found->primary = true;
}

// Puts the focus on `on` once `window` is first laid out, after its layers gave it to the first
// node that takes it; to be called right after the window is opened. The hook keeps it so.
tal::Hook standing(tal::Window& window, tal::Node& on) {
    auto done = std::make_shared<bool>(false);
    const std::weak_ptr<tal::Node> target = on.weak_from_this();

    return window.on<tal::Arranged>([done, target](tal::Arranged&) {
        if (*done) return;

        *done = true;

        if (const std::shared_ptr<tal::Node> held = target.lock()) held->focus();
    });
}

// The entries chosen as a line says them: how many, their bytes, their names after a colon.
std::string chosen_said(const std::vector<tal::fs::Entry>& chosen) {
    std::uint64_t bytes = 0;
    std::string names;

    for (const tal::fs::Entry& one : chosen) {
        bytes += folder(one) ? 0 : one.size;
        names += (names.empty() ? "" : ", ") + std::string{one.where.name()};
    }

    return said::forms::chosen(chosen.size(), std::to_string(chosen.size()), tal::text::size(bytes), names);
}

// The entries of the trash `binned` as they were before they were thrown away: where they were, by
// the names they had, as large as they are; what the windows say of them.
std::vector<tal::fs::Entry> as_they_were(const std::vector<tal::fs::Binned>& binned) {
    std::vector<tal::fs::Entry> made;

    for (const tal::fs::Binned& one : binned) {
        made.push_back(one.entry);
        made.back().where = one.trashed.from;
    }

    return made;
}

// The window of the folder to copy or move `chosen` into (to unpack them, when they lie in an
// archive): what goes, and the field of the target, which starts with the first of `offered` and
// drops all of them down, each after its mark (the number of the pane of a shown folder, ↶ for an
// earlier target), on the down arrow or a click on ▾; "Browse…" beside it asks for the window of
// the folders (`BrowseAsked`, with the folder typed), and a click outside the window is told
// (`OutsideClicked`), for a pane there to give its folder (`take_pointed`), said under the field.
// The field guesses the names of folders as they are typed, read through `files`; typing clears
// what is said under it. Enter or the first button closes the window and tells the path
// (`DestinationChosen`).
DestinationForm::DestinationForm(Operation::Kind kind, const std::vector<tal::fs::Entry>& chosen, tal::Port<tal::fs::Files> files, std::vector<Offer> offered)
    : DestinationForm(kind == Operation::Kind::move                                ? said::forms::move_to()
                      : !chosen.empty() && within_archive(chosen.front().where) ? said::forms::unpack_to()
                                                                                : said::forms::copy_to(),
                      kind == Operation::Kind::move ? said::forms::move() : said::forms::copy(), chosen, std::move(files), std::move(offered), Linking{}) {}

// The window "Make a link" for `chosen`, as the window of a copy goes, with the ways of `linking`
// to choose among (its `usual` one at first; none when there is one way), each with the ending
// its link's name takes. For one entry the field holds the whole path of the link, the folder with
// the name of `linking`, which a folder offered, browsed or pointed at keeps (its way's ending
// shown after the field); for more, the folder alone. `DestinationChosen` tells the path (with the
// ending, for one) and the way chosen.
DestinationForm::DestinationForm(Linking linking, const std::vector<tal::fs::Entry>& chosen, tal::Port<tal::fs::Files> files, std::vector<Offer> offered)
    : DestinationForm(said::forms::link_title(), said::forms::link(), chosen, std::move(files), std::move(offered), std::move(linking)) {}

// The window titled `named`, its first button `going`, as the two above say.
DestinationForm::DestinationForm(std::string named, std::string going, const std::vector<tal::fs::Entry>& chosen, tal::Port<tal::fs::Files> files, std::vector<Offer> offered,
                                 Linking linking)
    : Form(std::move(named)), files_(std::move(files)), offered_(std::move(offered)), name_(std::move(linking.name)), ways_(std::move(linking.ways)) {
    add_class("destination");

    tal::Label& said = body().children().add<tal::Label>(chosen_said(chosen));

    said.elide = tal::Elide::end;

    tal::Row& row = body().children().add<tal::Row>(1);

    (void)row.children().add<tal::Label>(said::forms::where());

    const std::string first = offered_.empty() ? std::string{} : placed(tal::Path{offered_.front().path});

    field_ = &row.children().add<tal::Field>(first);
    field_->set_share(tal::Share{1, 40});

    if (!name_.empty()) field_->cursor = field_->text->size();

    ending_ = &row.children().add<tal::Label>();

    tal::Label& drop = row.children().add<tal::Label>("▾");

    browse_ = std::make_shared<tal::Action>(said::forms::browse());
    (void)row.children().add<tal::Button>(browse_);
    note_ = &body().children().add<tal::Label>();
    note_->add_class("from-pane");

    if (ways_.size() > 1) {
        std::vector<std::string> said_ways;

        for (const LinkWay& one : ways_) said_ways.push_back(one.said);

        tal::Row& kinds = body().children().add<tal::Row>(1);

        (void)kinds.children().add<tal::Label>(said::forms::link_way());
        choice_ = &kinds.children().add<tal::Choice>(std::move(said_ways), std::min(linking.usual, ways_.size() - 1));
        heard_.add(choice_->on<tal::Changed>([this](tal::Changed& what) {
            if (what.of(choice_->chosen)) ending_->text = ending();
        }));
    }

    ending_->text = ending();

    drop.add_class("drop-mark");
    heard_.add(drop.on<tal::MouseEvent>([this](tal::MouseEvent& what) {
        if (what.press != tal::Press::click || what.button != tal::MouseButton::left) return;

        what.take();
        drop_offers();
    }));
    heard_.add(field_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (what.key != tal::Key{tal::Code::down}) return;

        what.take();
        drop_offers();
    }));

    go_ = std::make_shared<tal::Action>(std::move(going), std::nullopt, tal::Key{tal::Code::enter});
    cancel_ = std::make_shared<tal::Action>(said::forms::cancel());
    answer(go_);
    answer(cancel_);
    make_primary(*this, *go_);

    heard_.add(go_->on<tal::Run>([this](tal::Run&) {
        const std::string typed = *field_->text;

        if (typed.empty()) return;

        const std::shared_ptr<tal::Node> kept = shared_from_this();
        DestinationChosen told{tal::Path{typed + ending()}, way()};

        close();
        notify(told);
    }));
    heard_.add(cancel_->on<tal::Run>([this](tal::Run&) { close(); }));
    heard_.add(browse_->on<tal::Run>([this](tal::Run&) {
        BrowseAsked asked{tal::Path{*field_->text}};

        notify(asked);
    }));
    heard_.add(field_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(field_->text)) note_->text = std::string{};
    }));
    heard_.add(on<tal::MouseEvent>([this](tal::MouseEvent& what) {
        if (what.press != tal::Press::down || what.button != tal::MouseButton::left || &what.target() != this) return;

        const std::optional<tal::Spot> here = local(what.screen);

        if (here && here->x >= 0 && here->y >= 0 && here->x < area().size.wide && here->y < area().size.high) return;

        what.take();

        OutsideClicked told{what.screen};

        notify(told);
    }));
    heard_.add(field_->on<tal::Guessing>([this](tal::Guessing& what_typed) {
        const std::string& typed = what_typed.text;
        const std::size_t slash = typed.find_last_of("/\\");

        if (slash == std::string::npos) return;

        const std::string parent = typed.substr(0, slash + 1);
        const std::string start = typed.substr(slash + 1);
        const auto names = folders_.find(parent);

        if (names == folders_.end()) {
            folders_[parent];
            lists_.run(list_folders(tal::Path{parent}));

            return;
        }

        for (const std::string& one : names->second)
            if (one.size() > start.size() && one.compare(0, start.size(), start) == 0) {
                what_typed.ahead = one.substr(start.size());

                return;
            }
    }));
}

// The focus goes to the field once the window is shown.
void DestinationForm::focus_first() { standing_ = standing(*this, *field_); }

// The way of linking chosen; 0 with one way, or in a window of a copy.
std::size_t DestinationForm::way() const { return choice_ != nullptr ? *choice_->chosen : 0; }

// `folder` as the field holds it: with the name of the one link made in it, when there is one.
std::string DestinationForm::placed(const tal::Path& folder) const { return name_.empty() ? folder.text() : (folder / name_).text(); }

// What the name of the one link made ends with (".lnk" for a shortcut); nothing for more links or in
// a window of a copy.
std::string DestinationForm::ending() const { return name_.empty() || ways_.empty() ? std::string{} : ways_.at(std::min(way(), ways_.size() - 1)).ending; }

// Puts `folder`, chosen in the window of the folders, in the field (with the name of the one link
// made, when there is one), the focus back on it.
void DestinationForm::take_browsed(const tal::Path& folder) {
    field_->text = placed(folder);
    field_->cursor = field_->text->size();
    field_->focus();
}

// Puts `folder`, shown by the pane numbered `pane`, in the field (with the name of the one link
// made, when there is one), and says so under it.
void DestinationForm::take_pointed(const tal::Path& folder, std::size_t pane) {
    field_->text = placed(folder);
    field_->cursor = field_->text->size();
    note_->text = said::forms::from_pane(std::to_string(pane));
}

// The list of the folders offered, under the field: a choice puts its path in the field. Esc or a
// press outside closes it with the field as it was.
void DestinationForm::drop_offers() {
    auto* layers = dynamic_cast<tal::Layers*>(parent());
    const std::optional<tal::Spot> corner = field_->local(tal::Spot{0, 0});

    if (layers == nullptr || offered_.empty()) return;

    auto list = std::make_shared<tal::Window>(std::string{}, tal::Modal::yes);
    tal::Menu& menu = list->children().add<tal::Menu>();
    const std::weak_ptr<tal::Window> held = list;

    list->add_class("popup");
    list->add_class("offers");

    for (const Offer& one : offered_) {
        auto made = std::make_shared<tal::Action>(one.mark + "  " + one.path);
        const std::string path = one.path;

        menu.add(made);
        list->bind(made);
        heard_.add(made->on<tal::Run>([this, path, held](tal::Run&) {
            field_->text = placed(tal::Path{path});
            field_->cursor = field_->text->size();

            if (const std::shared_ptr<tal::Window> open = held.lock()) open->close();
        }));
    }

    if (corner) list->set_anchor(tal::Spot{-corner->x - 1, -corner->y + 1});

    (void)layers->open(list);
}

// Reads the names of the folders in `folder` for the guesses of the field, which asks again once
// they are there; a folder that cannot be read has none.
tal::Task<void> DestinationForm::list_folders(tal::Path folder_read) {
    std::vector<std::string> names;

    try {
        tal::Task<std::vector<tal::fs::Entry>> listing = files_->list(folder_read);
        const std::vector<tal::fs::Entry> all = co_await std::move(listing);

        for (const tal::fs::Entry& one : all)
            if (folder(one)) names.emplace_back(one.where.name());
    } catch (const tal::Trouble&) {
    }

    std::sort(names.begin(), names.end());

    std::string key = folder_read.text();

    if (!key.empty() && key.back() != '/' && key.back() != '\\') key += '/';

    for (auto& [parent, kept] : folders_)
        if (tal::Path{parent} == folder_read) kept = names;

    folders_[key] = std::move(names);
    field_->text = std::string{*field_->text};
}

// The window that opens a card, in the class "opening": the field of its folder, starting with
// `folder`, "Browse…" beside it, which asks for the window of the folders (`BrowseAsked`, with the
// folder typed), and under them a note of what was wrong. Enter or "Open" tells the folder
// (`OpenChosen`), which may be refused (`refuse`), the window staying open; typing clears the
// note. The words "This computer" in the field stand for this computer, an empty path
// (`folder_of`); no other text is mistaken for it, since only whole paths name folders.
OpenForm::OpenForm(tal::Path folder) : Form(said::forms::open_card()) {
    add_class("opening");

    tal::Row& row = body().children().add<tal::Row>(1);

    (void)row.children().add<tal::Label>(said::forms::folder());
    field_ = &row.children().add<tal::Field>(folder.text());
    field_->set_share(tal::Share{1, 40});
    field_->cursor = field_->text->size();
    browse_ = std::make_shared<tal::Action>(said::forms::browse());
    (void)row.children().add<tal::Button>(browse_);
    note_ = &body().children().add<tal::Label>();
    go_ = std::make_shared<tal::Action>(said::forms::open(), std::nullopt, tal::Key{tal::Code::enter});
    cancel_ = std::make_shared<tal::Action>(said::forms::cancel());
    answer(go_);
    answer(cancel_);
    make_primary(*this, *go_);

    heard_.add(go_->on<tal::Run>([this](tal::Run&) {
        if (field_->text->empty()) return;

        OpenChosen told{folder_of(*field_->text)};

        notify(told);
    }));
    heard_.add(cancel_->on<tal::Run>([this](tal::Run&) { close(); }));
    heard_.add(browse_->on<tal::Run>([this](tal::Run&) {
        BrowseAsked asked{tal::Path{*field_->text}};

        notify(asked);
    }));
    heard_.add(field_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(field_->text)) note_->text = std::string{};
    }));
}

// Shows why the folder was refused (not there, say); the window stays open.
void OpenForm::refuse(std::string why) { note_->text = std::move(why); }

// The window that packs `chosen` (in the class "packing"): what goes, the name of the archive
// (`name` at first, without its ending) with the ending of the format chosen beside it, and the
// formats `formats` to choose among, `usual` chosen at first (the first when it is not among
// them). "Pack" (Enter) tells the name with its ending and the format (`PackChosen`); a name the
// system would not take (`flaw`) is refused under the field.
PackForm::PackForm(const std::vector<tal::fs::Entry>& chosen, std::string name, std::vector<tal::archive::Format> formats, tal::archive::Format usual)
    : Form(said::archive::pack_title()), formats_(std::move(formats)) {
    add_class("packing");

    tal::Label& going = body().children().add<tal::Label>(chosen_said(chosen));

    going.elide = tal::Elide::end;

    std::vector<std::string> named;

    for (const tal::archive::Format one : formats_) named.push_back(std::string{format_ending(one)}.substr(1));

    const auto at = std::find(formats_.begin(), formats_.end(), usual);
    tal::Row& row = body().children().add<tal::Row>(1);

    (void)row.children().add<tal::Label>(said::archive::name());
    field_ = &row.children().add<tal::Field>(std::move(name));
    field_->set_share(tal::Share{1, 30});
    field_->cursor = field_->text->size();
    ending_ = &row.children().add<tal::Label>();

    tal::Row& kinds = body().children().add<tal::Row>(1);

    (void)kinds.children().add<tal::Label>(said::archive::format());
    choice_ = &kinds.children().add<tal::Choice>(std::move(named), at == formats_.end() ? 0 : static_cast<std::size_t>(at - formats_.begin()));
    note_ = &body().children().add<tal::Label>();
    ending_->text = std::string{format_ending(format())};
    pack_ = std::make_shared<tal::Action>(said::archive::pack(), std::nullopt, tal::Key{tal::Code::enter});
    cancel_ = std::make_shared<tal::Action>(said::forms::cancel());
    answer(pack_);
    answer(cancel_);
    make_primary(*this, *pack_);

    heard_.add(choice_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(choice_->chosen)) ending_->text = std::string{format_ending(format())};
    }));
    heard_.add(field_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(field_->text)) note_->text = std::string{};
    }));
    heard_.add(pack_->on<tal::Run>([this](tal::Run&) {
        const std::string typed = *field_->text + std::string{format_ending(format())};

        if (const std::optional<std::string> wrong = flaw(typed)) {
            refuse(*wrong);

            return;
        }

        PackChosen told{typed, format()};

        notify(told);
        close();
    }));
    heard_.add(cancel_->on<tal::Run>([this](tal::Run&) { close(); }));
}

// The format chosen.
tal::archive::Format PackForm::format() const { return formats_.at(std::min<std::size_t>(*choice_->chosen, formats_.size() - 1)); }

// Shows why the name was refused; the window stays open.
void PackForm::refuse(std::string why) { note_->text = std::move(why); }

// The focus in the field of the name, where it stays as the window opens.
void PackForm::focus_first() { standing_ = standing(*this, *field_); }

// Puts `folder`, chosen in the window of the folders, in the field ("This computer" for an empty
// path), the focus back on it.
void OpenForm::take_browsed(const tal::Path& folder) {
    field_->text = folder.empty() ? said::folder::computer() : folder.text();
    field_->cursor = field_->text->size();
    field_->focus();
}

// The focus goes to the field once the window is shown.
void OpenForm::focus_first() { standing_ = standing(*this, *field_); }

// The folder the text `typed` names: this computer for its words "This computer", else the path.
tal::Path folder_of(std::string_view typed) { return typed == said::folder::computer() ? tal::Path{} : tal::Path{typed}; }

// The window asking the question of `asking`: what it is about in a line or two (the entry and the
// name of the folder it goes to), the answers it offers (each with its letter) and under them a
// tick to answer the rest of the same sort the same way. An answer goes to the operation and closes
// the window; Esc closes it unanswered, and the operation waits on.
QuestionForm::QuestionForm(std::shared_ptr<Operation> asking) : Form({}), asking_(std::move(asking)) {
    add_class("question");

    const Question& one = *asking_->question();

    if (one.concern == Question::Concern::trashless) add_class("error");

    title = title_of(one, asking_->kind());

    const std::string folder_to = asking_->target() ? (asking_->target()->name().empty() ? asking_->target()->text() : std::string{asking_->target()->name()}) : std::string{};
    const std::string where = asking_->target() ? std::string{one.source.where.name()} + "  →  " + folder_to : one.source.where.text();
    tal::Label& about = body().children().add<tal::Label>(where);

    about.elide = tal::Elide::middle;

    if (one.concern == Question::Concern::clash && one.target && !folder(one.source)) {
        const std::size_t wide = std::max(letters(said::forms::coming()), letters(said::forms::standing()));

        (void)body().children().add<tal::Label>(side_said(said::forms::coming(), wide, one.source));
        (void)body().children().add<tal::Label>(side_said(said::forms::standing(), wide, *one.target));
    } else if (one.concern == Question::Concern::trashless) {
        (void)body().children().add<tal::Label>(said::forms::trashless_said());
    } else if (!one.trouble.empty()) {
        tal::Label& why = body().children().add<tal::Label>(one.trouble);

        why.elide = tal::Elide::end;
    }

    const Answer standing = one.concern == Question::Concern::trashless ? Answer::abort : Answer::skip;
    tal::Row& buttons = body().children().add<tal::Row>(1);

    for (const Answer offered : one.offered) {
        const auto [text, letter] = answer_said(offered);
        auto made = std::make_shared<tal::Action>(text, letter);

        answers_.push_back(made);
        (void)buttons.children().add<tal::Button>(made);
        bind(made);
        heard_.add(made->on<tal::Run>([this, offered](tal::Run&) {
            const std::shared_ptr<tal::Node> kept = shared_from_this();
            const bool rest = always_ != nullptr && *always_->ticked;

            close();
            asking_->answer(offered, rest);
        }));
    }

    always_ = &body().children().add<tal::Tick>(std::make_shared<tal::Action>(always_said(one)));

    const auto kept = std::find(one.offered.begin(), one.offered.end(), standing);

    if (kept != one.offered.end()) first_ = button_of(*this, *answers_[static_cast<std::size_t>(kept - one.offered.begin())]);
}

// The focus goes to the answer that undoes nothing: Skip, or Abort where there is no trash.
void QuestionForm::focus_first() {
    if (first_ != nullptr) standing_ = standing(*this, *first_);
}

// How many rows of programs "Open with" shows at most; more scroll.
constexpr std::size_t most_programs = 12;

// The programs a file can be opened with, a row each, the default one marked "★" (the part
// "preferred"), one that runs on a terminal marked so; then "Other program…" and, where the system
// has one, its own window for choosing (the part "other").
Programs::Programs(std::vector<tal::Application> programs, bool system) : programs_(std::move(programs)), system_(system) {}

// The row `row`: a program, or one of the two ways after them.
tal::Entry Programs::entry(std::size_t row, std::size_t column) const {
    (void)column;

    if (row == programs_.size()) return tal::Entry{"  " + said::forms::other_program(), "other", {}, tal::Elide::end, false};

    if (row > programs_.size()) return tal::Entry{"  " + said::forms::system_choice(), "other", {}, tal::Elide::end, false};

    const tal::Application& one = programs_[row];
    const std::string name = one.terminal ? said::forms::on_terminal(one.name) : one.name;

    return tal::Entry{(one.preferred ? "★ " : "  ") + name, one.preferred ? "preferred" : "", {}, tal::Elide::end, false};
}

// The window "Open with" for the file `file` (its name) in the class "open-with": the list of
// `programs` with "Other program…" and, when `system`, the system's own window for choosing; the
// box "always open .ext files with this program" for a file with an extension; Open and Cancel.
// Enter on a row, a double click or Open take the row: a program tells `ProgramChosen`, "Other
// program…" `ProgramNamed`, both with whether the box is ticked, and the system's window
// `SystemChosen`; the window closes first. The list, its first part, takes the focus.
OpenWithForm::OpenWithForm(std::string file, std::string extension, std::vector<tal::Application> programs, bool system)
    : Form(said::forms::open_with(file)), programs_(std::make_shared<Programs>(std::move(programs), system)) {
    add_class("open-with");

    list_ = &body().children().add<tal::List>(programs_);
    list_->set_share(tal::Share{1, static_cast<int>(std::min<std::size_t>(programs_->rows(), most_programs))});

    if (!extension.empty()) always_ = &body().children().add<tal::Tick>(std::make_shared<tal::Action>(said::forms::always_open(extension)));

    go_ = std::make_shared<tal::Action>(said::forms::open());
    cancel_ = std::make_shared<tal::Action>(said::forms::cancel());
    answer(go_);
    answer(cancel_);
    make_primary(*this, *go_);

    heard_.add(list_->on<tal::Picked>([this](tal::Picked& what) {
        what.take();
        pick(what.row);
    }));
    heard_.add(go_->on<tal::Run>([this](tal::Run&) { pick(*list_->current); }));
    heard_.add(cancel_->on<tal::Run>([this](tal::Run&) { close(); }));
}

// Takes the row `row`: closes the window and tells what was chosen.
void OpenWithForm::pick(std::size_t row) {
    const std::shared_ptr<tal::Node> kept = shared_from_this();
    const bool rest = always_ != nullptr && *always_->ticked;
    const std::vector<tal::Application>& all = programs_->programs();

    close();

    if (row < all.size()) {
        ProgramChosen chosen{all[row], rest};

        notify(chosen);
    } else if (row == all.size()) {
        ProgramNamed named{rest};

        notify(named);
    } else {
        SystemChosen chosen;

        notify(chosen);
    }
}

// The window that records a new key for `command`, in the class "record": the key pressed shows
// as it is written (class "keycap"), with the key now and the built-in one under it, and whether
// one of `holders` has it already. Every key but Esc pressed while it records becomes the new
// one, the focus then going to Assign; Esc closes it. Assign (Assign and take when another command
// has the key), Default, No key and Cancel close it, telling `ShortcutChosen` for the first three.
RecordForm::RecordForm(std::string command, std::optional<tal::Key> now, std::optional<tal::Key> builtin, std::vector<Holder> holders)
    : Form(said::record::title(command)), holders_(std::move(holders)) {
    add_class("record");

    const auto written = [](std::optional<tal::Key> one) { return one ? tal::to_string(*one) : said::record::nothing(); };

    key_ = &body().children().add<tal::Label>(said::record::press());
    key_->add_class("keycap");
    (void)body().children().add<tal::Label>(said::record::now(written(now), written(builtin)));
    note_ = &body().children().add<tal::Label>(said::record::escape());
    note_->add_class("hint");

    assign_ = std::make_shared<tal::Action>(said::record::assign());
    builtin_ = std::make_shared<tal::Action>(said::record::builtin());
    none_ = std::make_shared<tal::Action>(said::record::none());
    cancel_ = std::make_shared<tal::Action>(said::forms::cancel());
    assign_->enable(false);
    answer(assign_);
    make_primary(*this, *assign_);
    answer(builtin_);
    answer(none_);
    answer(cancel_);

    heard_.add(on<tal::KeyEvent>(
        [this](tal::KeyEvent& what) {
            if (got_) return;

            what.take();

            if (what.key == tal::Key{tal::Code::escape}) {
                close();

                return;
            }

            take_recorded(what.key);
        },
        tal::Phase::capture));
    heard_.add(assign_->on<tal::Run>([this](tal::Run&) { choose(ShortcutChosen::Way::key); }));
    heard_.add(builtin_->on<tal::Run>([this](tal::Run&) { choose(ShortcutChosen::Way::builtin); }));
    heard_.add(none_->on<tal::Run>([this](tal::Run&) { choose(ShortcutChosen::Way::none); }));
    heard_.add(cancel_->on<tal::Run>([this](tal::Run&) { close(); }));
}

// `one` recorded: shown, the holder that has it named (Assign becomes Assign and take), and the
// focus on Assign.
void RecordForm::take_recorded(tal::Key one) {
    got_ = one;
    key_->text = tal::to_string(one);

    const auto found = std::find_if(holders_.begin(), holders_.end(), [one](const Holder& held) { return tal::alike(held.key, one); });

    holder_ = found != holders_.end() ? &*found : nullptr;
    note_->text = holder_ != nullptr ? said::record::taken(holder_->text) : said::record::free();

    if (holder_ != nullptr) {
        note_->add_class("warn");
        assign_->set_text(said::record::take());
    }

    assign_->enable(true);

    if (tal::Button* button = button_of(*this, *assign_)) button->focus();
}

// Closes the window and tells `way`, with the key recorded and its holder for `Way::key`.
void RecordForm::choose(ShortcutChosen::Way way) {
    const std::shared_ptr<tal::Node> kept = shared_from_this();
    ShortcutChosen made{way, way == ShortcutChosen::Way::key ? got_ : std::nullopt, way == ShortcutChosen::Way::key && holder_ != nullptr ? holder_->id : std::string{}};

    close();
    notify(made);
}

// The window of the key of a source (`about`: TMDB, AcoustID; in the class "keying"): what it
// takes, a field that hides what is typed, where the key goes (`store`, the system's, under the
// name of its secret) and where a key is had for free; "Check and save" (Enter) tells `KeyGiven`
// with it, to be checked with the source first, which may refuse it (`refuse`) or not be reached
// (`say_unreached`, which offers "Save without checking"); "Show" shows it and hides it again; "Forget
// the key" tells `KeyForgotten`. twa holds the key only on its way to the store.
KeyForm::KeyForm(std::string_view store, const KeyAbout& about) : Form(said::sources::key_title(about.source)) {
    add_class("keying");

    (void)body().children().add<tal::Label>(about.label);
    field_ = &body().children().add<tal::Row>().children().add<tal::Field>();
    field_->hidden = true;
    field_->set_share(tal::Share{1, 40});
    note_ = &body().children().add<tal::Label>(said::sources::key_goes(std::string{store}, about.secret));
    note_->wrap = true;
    body().children().add<tal::Label>(about.free).add_class("hint");
    save_ = std::make_shared<tal::Action>(said::sources::check_save(), std::nullopt, tal::Key{tal::Code::enter});
    unchecked_ = std::make_shared<tal::Action>(said::sources::save_unchecked());
    show_ = std::make_shared<tal::Action>(said::sources::show());
    forget_ = std::make_shared<tal::Action>(said::sources::forget());
    cancel_ = std::make_shared<tal::Action>(said::forms::cancel());
    answer(save_);
    make_primary(*this, *save_);
    answer(show_);
    answer(forget_);
    answer(cancel_);

    heard_.add(save_->on<tal::Run>([this](tal::Run&) {
        if (field_->text->empty()) return;

        KeyGiven given{*field_->text, true};

        notify(given);
    }));
    heard_.add(unchecked_->on<tal::Run>([this](tal::Run&) {
        if (field_->text->empty()) return;

        KeyGiven given{*field_->text, false};

        notify(given);
    }));
    heard_.add(show_->on<tal::Run>([this](tal::Run&) {
        field_->hidden = !*field_->hidden;
        show_->set_text(*field_->hidden ? said::sources::show() : said::sources::hide());
    }));
    heard_.add(forget_->on<tal::Run>([this](tal::Run&) {
        KeyForgotten forgotten;

        notify(forgotten);
    }));
    heard_.add(cancel_->on<tal::Run>([this](tal::Run&) { close(); }));
}

// The last window before a library goes (in the class "error"), named `name`: what goes and where
// (`lines`), then a field where its name is typed. Remove (the primary button, Enter) is enabled
// only once the field holds that name (`removal_confirmed`), and then tells `RemovalConfirmed` and
// closes; Cancel and Esc close it.
RemovalForm::RemovalForm(std::string name, const std::vector<std::string>& lines) : Form(said::library::remove_title()), name_(std::move(name)) {
    add_class("error");

    for (const std::string& line : lines) body().children().add<tal::Label>(line).wrap = true;

    (void)body().children().add<tal::Label>(said::library::remove_typed());
    field_ = &body().children().add<tal::Row>().children().add<tal::Field>();
    field_->set_share(tal::Share{1, 30});
    remove_ = std::make_shared<tal::Action>(said::forms::remove(), std::nullopt, tal::Key{tal::Code::enter});
    cancel_ = std::make_shared<tal::Action>(said::forms::cancel());
    remove_->enable(false);
    answer(remove_);
    make_primary(*this, *remove_);
    answer(cancel_);

    heard_.add(field_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(field_->text)) remove_->enable(removal_confirmed(*field_->text, name_));
    }));
    heard_.add(remove_->on<tal::Run>([this](tal::Run&) {
        if (!removal_confirmed(*field_->text, name_)) return;

        RemovalConfirmed confirmed;

        notify(confirmed);
        close();
    }));
    heard_.add(cancel_->on<tal::Run>([this](tal::Run&) { close(); }));
}

// The focus in the field of the name, where it stays as the window opens.
void RemovalForm::focus_first() { standing_ = standing(*this, *field_); }

// The window of IMDb's files (in the class "imdb"): how much there is to download, said once the
// server told it (`take_sizes`), what to fetch besides IMDb's four files (the crew of films from
// title.crew, ticked when it is there; its names from name.basics, ticked when it has them, which
// go with the crew) and "Download" (Enter), which tells `ImdbFetchAsked` with them; with the files
// there (`held`), "Refresh" in its place and "Remove files", which tells `ImdbRemoveAsked`. To add
// the crew to files there (`adding`), the crew ticked, "Download" fetches the ticked alone, none
// ticked offering nothing. Without the sizes the download and the ticks wait; when the server does
// not answer, the window says so.
ImdbForm::ImdbForm(bool held, bool crew, bool named, bool adding) : Form(said::sources::imdb_title()), adding_(adding) {
    add_class("imdb");

    size_ = &body().children().add<tal::Label>(said::sources::imdb_asking());

    auto crewing = std::make_shared<tal::Action>(said::sources::imdb_crew_tick());
    auto naming = std::make_shared<tal::Action>(said::sources::imdb_names_tick());

    crew_ = &body().children().add<tal::Tick>(crewing, crew || adding);
    names_ = &body().children().add<tal::Tick>(naming, named);
    crewing->enable(false);
    naming->enable(false);
    fetch_ = std::make_shared<tal::Action>(held && !adding ? said::sources::imdb_refresh() : said::sources::imdb_download(), std::nullopt, tal::Key{tal::Code::enter});
    remove_ = std::make_shared<tal::Action>(said::sources::imdb_remove());
    cancel_ = std::make_shared<tal::Action>(said::forms::cancel());
    fetch_->enable(false);
    answer(fetch_);
    make_primary(*this, *fetch_);

    if (held && !adding) answer(remove_);

    answer(cancel_);

    heard_.add(crewing->on<tal::Run>([this](tal::Run&) {
        if (!*crew_->ticked) names_->ticked = false;

        show_sum();
    }));
    heard_.add(naming->on<tal::Run>([this](tal::Run&) {
        if (*names_->ticked) crew_->ticked = true;

        show_sum();
    }));
    heard_.add(fetch_->on<tal::Run>([this](tal::Run&) {
        ImdbFetchAsked asked{*crew_->ticked, *names_->ticked};

        notify(asked);
    }));
    heard_.add(remove_->on<tal::Run>([this](tal::Run&) {
        ImdbRemoveAsked asked;

        notify(asked);
    }));
    heard_.add(cancel_->on<tal::Run>([this](tal::Run&) { close(); }));
}

// How many bytes IMDb's four files (`files`), title.crew (`crew`) and name.basics (`names`) have,
// as the server told them (none for one it did not): the ticks offered with their sizes, the
// download from now on, its button focused (it could not be while it was off).
void ImdbForm::take_sizes(std::optional<std::uint64_t> files, std::optional<std::uint64_t> crew, std::optional<std::uint64_t> names) {
    files_bytes_ = files;
    crew_bytes_ = crew;
    names_bytes_ = names;
    sized_ = true;

    if (crew) crew_->action().set_text(said::sources::imdb_crew_sized(tal::text::size(*crew)));

    if (names) names_->action().set_text(said::sources::imdb_names_sized(tal::text::size(*names)));

    crew_->action().enable(crew.has_value());
    names_->action().enable(crew.has_value() && names.has_value());

    show_sum();

    if (tal::Button* fetching = button_of(*this, *fetch_); fetch_->enabled() && fetching != nullptr) fetching->focus();
}

// The bytes of what is ticked said, IMDb's four files with them unless only adding; the download
// offered when there is something to fetch; that the server did not answer when it did not.
void ImdbForm::show_sum() {
    if (!sized_) return;

    const bool crew = *crew_->ticked && crew_bytes_;
    const bool names = *names_->ticked && names_bytes_;

    if ((!adding_ && !files_bytes_) || (adding_ && !crew_bytes_)) {
        size_->text = said::sources::imdb_unreached();
        fetch_->enable(false);

        return;
    }

    const std::uint64_t all = (adding_ ? 0 : *files_bytes_) + (crew ? *crew_bytes_ : 0) + (names ? *names_bytes_ : 0);

    size_->text = said::sources::imdb_size(tal::text::size(all));
    fetch_->enable(!adding_ || crew || names);
}

// The window of the login of a share (in the class "login"), `address`, of `server`: what the
// server asks, the user (`user` when the share names one), the domain, the password hidden as it is
// typed, and "Remember" where the build lets the system remember logins (`rememberable`), with
// who keeps it; "Connect" (Enter) tells `LoginGiven` with "DOMAIN\user" and the password, which
// the field forgets at once; a login refused is said (`refuse`), the window staying open. "Show"
// shows the password and hides it again; where the system's window is chosen instead, the
// options say.
LoginForm::LoginForm(std::string address, std::string server, std::string user, bool rememberable) : Form(said::network::login_title(address)) {
    add_class("login");

    tal::Label& asks = body().children().add<tal::Label>(said::network::login_asks(server));

    asks.wrap = true;
    user_ = &add_field(said::network::login_user());
    user_->text = std::move(user);
    domain_ = &add_field(said::network::login_domain());
    password_ = &add_field(said::network::login_password());
    password_->hidden = true;
    note_ = &body().children().add<tal::Label>();
    note_->wrap = true;
    note_->add_class("warning");

    if (rememberable) {
        remember_ = &body().children().add<tal::Tick>(std::make_shared<tal::Action>(said::network::login_remember()));
        body().children().add<tal::Label>(said::network::login_kept()).add_class("hint");
    }

    body().children().add<tal::Label>(said::network::login_system()).add_class("hint");
    go_ = std::make_shared<tal::Action>(said::network::login_go(), std::nullopt, tal::Key{tal::Code::enter});
    show_ = std::make_shared<tal::Action>(said::sources::show());
    cancel_ = std::make_shared<tal::Action>(said::forms::cancel());
    answer(go_);
    answer(show_);
    make_primary(*this, *go_);
    answer(cancel_);

    heard_.add(go_->on<tal::Run>([this](tal::Run&) {
        if (user_->text->empty()) return;

        const std::string who = domain_->text->empty() ? *user_->text : *domain_->text + "\\" + *user_->text;
        LoginGiven given{who, *password_->text, remember_ != nullptr && *remember_->ticked};

        password_->text = std::string{};
        notify(given);
        tal::crypto::wipe(given.password);
    }));
    heard_.add(show_->on<tal::Run>([this](tal::Run&) {
        password_->hidden = !*password_->hidden;
        show_->set_text(*password_->hidden ? said::sources::show() : said::sources::hide());
    }));
    heard_.add(cancel_->on<tal::Run>([this](tal::Run&) { close(); }));
}

// A field in a row after its label `label`, laid out as the others.
tal::Field& LoginForm::add_field(std::string label) {
    tal::Row& row = body().children().add<tal::Row>(1);
    tal::Label& said = row.children().add<tal::Label>(std::move(label));

    said.set_share(tal::Share{0, login_label_wide});

    tal::Field& made = row.children().add<tal::Field>();

    made.set_share(tal::Share{1, 40});

    return made;
}

// Says why the login was refused; the window stays open, the focus on the password.
void LoginForm::refuse(std::string why) {
    note_->text = std::move(why);
    standing_ = standing(*this, *password_);
}

// The focus goes to the user, or to the password when the user is known, once the window is shown.
void LoginForm::focus_first() { standing_ = standing(*this, user_->text->empty() ? *user_ : *password_); }

// The window of the password of an archive (in the class "password"), `archive` by its name: the
// password hidden as it is typed; "Open" (Enter) tells `PasswordGiven` with it, which the field
// forgets at once, and stays off until the password is answered (`refuse`, the window staying open,
// or the window closing). "Show" shows the password and hides it again.
PasswordForm::PasswordForm(std::string archive) : Form(said::archive::password_title(archive)) {
    add_class("password");
    body().children().add<tal::Label>(said::archive::password_said()).wrap = true;

    tal::Row& row = body().children().add<tal::Row>(1);
    tal::Label& said = row.children().add<tal::Label>(said::archive::password());

    said.set_share(tal::Share{0, login_label_wide});
    password_ = &row.children().add<tal::Field>();
    password_->set_share(tal::Share{1, 40});
    password_->hidden = true;
    note_ = &body().children().add<tal::Label>();
    note_->wrap = true;
    note_->add_class("warning");
    go_ = std::make_shared<tal::Action>(said::archive::open(), std::nullopt, tal::Key{tal::Code::enter});
    show_ = std::make_shared<tal::Action>(said::sources::show());
    cancel_ = std::make_shared<tal::Action>(said::forms::cancel());
    answer(go_);
    answer(show_);
    make_primary(*this, *go_);
    answer(cancel_);

    heard_.add(go_->on<tal::Run>([this](tal::Run&) {
        if (password_->text->empty()) return;

        PasswordGiven given{*password_->text};

        password_->text = std::string{};
        note_->text = std::string{};
        go_->enable(false);
        notify(given);
        tal::crypto::wipe(given.password);
    }));
    heard_.add(show_->on<tal::Run>([this](tal::Run&) {
        password_->hidden = !*password_->hidden;
        show_->set_text(*password_->hidden ? said::sources::show() : said::sources::hide());
    }));
    heard_.add(cancel_->on<tal::Run>([this](tal::Run&) { close(); }));
}

// Says why the password did not open the archive; the window stays open, "Open" on again, the focus
// on the password.
void PasswordForm::refuse(std::string why) {
    note_->text = std::move(why);
    go_->enable(true);
    standing_ = standing(*this, *password_);
}

// The focus goes to the password once the window is shown.
void PasswordForm::focus_first() { standing_ = standing(*this, *password_); }

// Says why the key was not kept; the window stays open.
void KeyForm::refuse(std::string why) { note_->text = std::move(why); }

// Says why the key could not be checked (no network, TMDB not answering) and offers to save it
// without checking, once; the window stays open.
void KeyForm::say_unreached(std::string why) {
    note_->text = std::move(why);

    if (!unchecked_offered_) answer(unchecked_);

    unchecked_offered_ = true;
}

// The focus goes to the field once the window is shown.
void KeyForm::focus_first() { standing_ = standing(*this, *field_); }

}
