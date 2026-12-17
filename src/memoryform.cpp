#include "memoryform.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <map>
#include <set>
#include <string_view>
#include <tuple>
#include <utility>

#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/meta.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "chips.hpp"
#include "forms.hpp"
#include "said.hpp"
#include "spinner.hpp"

namespace twa {

namespace {

// How many files the pane lists, at most, and how wide their names go.
constexpr std::size_t most_files = 8;
constexpr int most_named = 28;

// The largest photo read whole for the picture of a day, when it holds no thumbnail.
constexpr std::uint64_t most_pictured = std::uint64_t{16} << 20;

// The endings of photos drawn as the picture of a day.
constexpr std::array<std::string_view, 4> drawn_endings{"jpg", "jpeg", "png", "webp"};

// The folder at `root` by its name, or its path when it has none.
std::string named_folder(const tal::Path& root) { return root.name().empty() ? root.text() : std::string{root.name()}; }

// `text` and spaces after it, `wide` cells in all.
std::string padded(std::string text, int wide) {
    const int now = tal::text::width(text);

    if (now < wide) text.append(static_cast<std::size_t>(wide - now), ' ');

    return text;
}

// `text` cut to `wide` cells at most, "…" in its middle where it is cut.
std::string fitted(const std::string& text, int wide) {
    if (tal::text::width(text) <= wide) return text;

    std::vector<std::string> letters;

    for (std::size_t at = 0; at < text.size();) {
        std::size_t end = at + 1;

        while (end < text.size() && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) ++end;

        letters.push_back(text.substr(at, end - at));
        at = end;
    }

    const std::size_t kept = static_cast<std::size_t>(std::max(wide - 1, 2));
    const std::size_t head = kept / 2;
    const std::size_t tail = kept - head;
    std::string made;

    for (std::size_t at = 0; at < head && at < letters.size(); ++at) made += letters[at];

    made += "…";

    for (std::size_t at = letters.size() > tail ? letters.size() - tail : 0; at < letters.size(); ++at) made += letters[at];

    return made;
}

// The folder of `place` (parted by "/"), with "/" after it; none for a place at the top.
std::string folder_of(const std::string& place) {
    const std::size_t slash = place.rfind('/');

    return slash == std::string::npos ? std::string{} : place.substr(0, slash + 1);
}

// The name of `place` (parted by "/") alone.
std::string name_of(const std::string& place) {
    const std::size_t slash = place.rfind('/');

    return slash == std::string::npos ? place : place.substr(slash + 1);
}

// The one folder of `all` after `base`, or `base` and "several folders" where they differ; none
// for none.
std::string one_of(const std::string& base, const std::set<std::string>& all) {
    if (all.empty()) return {};

    return all.size() == 1 ? base + *all.begin() : base + (base.empty() ? "" : " · ") + said::memories::many_folders();
}

// The word of what dated a memory: "metadata", "name", "file"…
std::string whence_word(Whence whence) {
    switch (whence) {
        case Whence::metadata: return said::memories::whence_metadata();
        case Whence::sidecar: return said::memories::whence_sidecar();
        case Whence::recording: return said::memories::whence_recording();
        case Whence::takeout: return said::memories::whence_takeout();
        case Whence::name: return said::memories::whence_name();
        case Whence::file: return said::memories::whence_file();
        case Whence::given: return said::memories::whence_given();
    }

    return {};
}

// `at` as twa names memories: "2024-07-14 18.32.05", or the day alone.
std::string moment_named_as(const Moment& at) {
    const std::string text = moment_text(at);

    if (!at.timed) return text;

    std::string clock = text.substr(11, 8);

    std::replace(clock.begin(), clock.end(), ':', '.');

    return text.substr(0, 10) + " " + clock;
}

// What disagrees with when the memory `one` was taken: the name, else the time of its file, with
// the moment it says ("name 2024-07-14 08.15.00"); none where nothing does.
std::string disagreeing(const MemoryIntake::Memory& one) {
    const Witnesses& said = one.witnesses;

    if (!one.taken) return {};

    if (one.taken->whence != Whence::name && said.named && (seconds_between(*said.named, one.taken->at) > 120 || seconds_between(*said.named, one.taken->at) < -120))
        return whence_word(Whence::name) + " " + moment_named_as(*said.named);

    if (said.modified) return whence_word(Whence::file) + " " + moment_named_as(*said.modified);

    return {};
}

// The day `day` of `intake` as its row and its head name it: "2024-07-14 · Hel", or the day alone.
std::string day_named(const MemoryIntake& intake, std::size_t day) {
    const MemoryIntake::Day& one = intake.days()[day];

    return moment_text(one.day) + (one.event.empty() ? std::string{} : " · " + one.event);
}

}

// The lines of the list: a group, or a pick (its box, its sign, its name, how many memories).
class MemoryForm::Rows : public tal::Model {
public:
    [[nodiscard]] std::size_t rows() const override { return rows_.size(); }

    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override {
        const std::vector<tal::Entry>& one = rows_.at(row);

        return column < one.size() ? one[column] : tal::Entry{};
    }

    // Holds `made` in place of the lines there were.
    void set(std::vector<std::vector<tal::Entry>> made) {
        if (made == rows_) return;

        rows_ = std::move(made);
        tell(tal::Changes{tal::Changes::Kind::reset});
    }

    // The spinners among the signs turned to `frame` (`rows_turned`), the lines they stand on told
    // changed; whether there was any.
    bool spun(std::string_view frame) {
        const std::optional<std::pair<std::size_t, std::size_t>> turned = rows_turned(rows_, frame);

        if (turned) tell(tal::Changes{tal::Changes::Kind::changed, turned->first, turned->second});

        return turned.has_value();
    }

private:
    std::vector<std::vector<tal::Entry>> rows_;
};

// The pane of what the window of memories picks, in the class "item-pane": a head (the picture of
// the first photo that can be drawn, the title, the chips, where the memories lie and where they
// go), the event the day is named by where the layout takes one (`naming`), and the files.
DayPane::DayPane(std::shared_ptr<MemoryIntake> intake) : intake_(std::move(intake)) {
    add_class("item-pane");
    view_ = &children().add<Viewport>();
    view_->set_share(tal::Share{1, 0});
    content_ = &view_->children().add<tal::Column>();
    head_ = &content_->children().add<PaneHead>();
    events_ = std::make_shared<Section>();
    events_->start_section(said::memories::event());

    tal::Row& asking = events_->children().add<tal::Row>(1);

    asking.children().add<tal::Label>(said::memories::event_field()).add_class("hint");
    event_ = &asking.children().add<tal::Field>();
    event_->set_share(tal::Share{1, 20});
    event_hint_ = &asking.children().add<tal::Label>();
    event_hint_->add_class("hint");
    files_ = &content_->children().add<Section>();
    (void)children().add<PaneScroll>(*view_);
    view_->watch(*event_);

    heard_.add(event_->on<tal::Focused>([this](tal::Focused&) {
        PaneFocused told;

        notify(told);
    }));
    heard_.add(event_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (what.key == tal::Key{tal::Code::enter}) {
            what.take();

            EventGiven given{*event_->text};

            notify(given);
        } else if (what.key == tal::Key{tal::Code::escape}) {
            what.take();

            if (shown_ && shown_->lot == Gathered::Lot::day && shown_->day < intake_->days().size()) event_->text = intake_->days()[shown_->day].event;

            PaneLeft left;

            notify(left);
        } else if (what.key == tal::Key{tal::Code::tab} || what.key == *tal::Key::from_string("Shift+Tab")) {
            what.take();
        } else if (what.key == tal::Key{tal::Code::pageup} || what.key == tal::Key{tal::Code::pagedown}) {
            what.take();
            page(what.key == tal::Key{tal::Code::pageup} ? -1 : 1);
        }
    }));
}

// Its pictures are read no more.
DayPane::~DayPane() { fetches_.cancel(); }

// Shows `one` (none: nothing): a day, the memories without a date, or the other files.
void DayPane::show(std::optional<Gathered> one) {
    const bool again = one == shown_;

    shown_ = one;

    if (!again) view_->set_top(0);

    if (one && one->lot == Gathered::Lot::day && one->day < intake_->days().size() && intake_->evented()) {
        if (events_->parent() == nullptr) (void)content_->children().insert(1, events_);
    } else if (events_->parent() != nullptr) {
        (void)content_->children().remove(*events_);
    }

    if (!one) {
        head_->show({}, {}, {}, {});
        files_->clear();
        show_picture(std::nullopt);

        return;
    }

    switch (one->lot) {
        case Gathered::Lot::day: show_day(one->day); break;
        case Gathered::Lot::differing:
        case Gathered::Lot::modified:
        case Gathered::Lot::undated: show_aside(one->lot); break;
        case Gathered::Lot::others: show_others(); break;
    }
}

// The focus to the name of the event of the day shown, where the layout takes one.
void DayPane::focus_name() {
    if (eventful()) event_->focus();
}

// Scrolls the pane by `pages` of its height.
void DayPane::page(int pages) {
    const long long step = std::max<long long>(static_cast<long long>(view_->window()) - 1, 1);
    const long long made = static_cast<long long>(view_->top()) + step * pages;

    view_->set_top(made < 0 ? 0 : static_cast<std::size_t>(made));
}

// The day `day`: its name, the chips of how many photos and recordings it holds and what dated
// them, where its memories lie and the folder they go to; the name of its event (the field kept
// while it is being typed); its files, each with its new name (or its new place, where the day's
// memories go to several folders), a recording with "time of the recording", its companions after
// it. While its places are worked out, the files wait.
void DayPane::show_day(std::size_t day) {
    const MemoryIntake& intake = *intake_;
    const MemoryIntake::Day& one = intake.days()[day];
    std::size_t photos = 0;
    std::size_t recordings = 0;
    std::map<Whence, std::size_t> by;
    std::set<std::string> whence;
    std::set<std::string> whither;
    std::optional<tal::Path> drawn;

    for (const std::size_t at : one.memories) {
        const MemoryIntake::Memory& memory = intake.memories()[at];
        const std::string ending = tal::text::lowered(memory.entry.where.extension());

        (recording(memory.entry.where.name()) ? recordings : photos) += 1;
        ++by[memory.taken->whence];
        whence.insert(folder_of(memory.now));

        if (!memory.target.empty()) whither.insert(folder_of(memory.target));

        if (!drawn && std::find(drawn_endings.begin(), drawn_endings.end(), ending) != drawn_endings.end()) drawn = memory.entry.where;
    }

    std::vector<SheetChip> chips;

    if (photos > 0) chips.push_back({said::memories::photos(photos, std::to_string(photos))});

    if (recordings > 0) chips.push_back({said::memories::recordings(recordings, std::to_string(recordings))});

    std::string dated;

    for (const auto& [source, many] : by) dated += (dated.empty() ? "" : " · ") + whence_word(source) + " " + std::to_string(many);

    chips.push_back({said::memories::dated(dated)});

    const std::string from = intake.reviewing() ? std::string{} : named_folder(intake.from()) + "/";

    head_->show(day_named(intake, day), chips, one_of(from, whence), one.placing ? std::string{} : one_of({}, whither));
    show_picture(drawn);

    if (eventful() && !event_->focused()) {
        event_->text = one.event;
        event_hint_->text = intake.library().layout == MemoryLayout::days ? said::memories::event_days() : said::memories::event_events();
    }

    files_->clear();
    files_->start_section(said::intake::files());

    if (one.placing) {
        files_->line(said::intake::sifting(), "hint");

        return;
    }

    int widest = 0;

    for (const std::size_t at : one.memories) {
        widest = std::max(widest, tal::text::width(name_of(intake.memories()[at].now)));

        for (const tal::fs::Entry& companion : intake.memories()[at].companions) widest = std::max(widest, tal::text::width(std::string{companion.where.name()}));
    }

    widest = std::min(widest, most_named);

    std::size_t listed = 0;

    for (const std::size_t at : one.memories) {
        if (listed == most_files) {
            files_->line(said::intake::more_files(std::to_string(one.memories.size() - most_files)), "hint");

            break;
        }

        ++listed;

        const MemoryIntake::Memory& memory = intake.memories()[at];
        const bool placed = intake.reviewing() && memory.target == memory.now;
        const std::string sign = placed || !intake.reviewing() ? "✔" : "→";
        const std::string where = placed ? said::review::unchanged() : "→ " + (whither.size() == 1 ? name_of(memory.target) : memory.target);
        std::string why = memory.taken->whence == Whence::recording ? said::memories::from_recording() : std::string{};

        if (intake.rewritten(memory)) why += (why.empty() ? "" : " · ") + said::memories::written();
        const std::string start = sign + " " + padded(fitted(name_of(memory.now), widest), widest) + "  ";
        tal::Label& made = files_->line(start + where + (why.empty() ? std::string{} : "  " + why));
        std::vector<tal::Mark> marks{tal::Mark{0, sign.size(), "keep", {}}};

        if (!why.empty()) marks.push_back(tal::Mark{start.size() + where.size() + 2, start.size() + where.size() + 2 + why.size(), "why", {}});

        made.marks = std::move(marks);

        for (const tal::fs::Entry& companion : memory.companions) {
            const std::string added = "+ " + padded(fitted(std::string{companion.where.name()}, widest), widest) + "  ";
            const std::string to = placed ? said::review::unchanged() : "→ " + companion_named(companion.where.name(), memory.entry.where.name(), name_of(memory.target));

            files_->line(added + to).marks = std::vector<tal::Mark>{tal::Mark{0, 1, "add", {}}};
        }
    }
}

// The memories waiting aside in `lot`: how many there are, of what camera when of one, and for
// those whose dates differ how the first one's do; each with its date and what dated it, and what
// disagrees with it (a date of the file alone; none, staying where it lies).
void DayPane::show_aside(Gathered::Lot lot) {
    const MemoryIntake& intake = *intake_;
    const std::vector<std::size_t>& all = intake.aside(lot);
    std::size_t photos = 0;
    std::size_t recordings = 0;
    std::set<std::string> whence;
    std::set<std::string> cameras;
    std::optional<tal::Path> drawn;

    for (const std::size_t at : all) {
        const MemoryIntake::Memory& memory = intake.memories()[at];
        const std::string ending = tal::text::lowered(memory.entry.where.extension());

        (recording(memory.entry.where.name()) ? recordings : photos) += 1;
        whence.insert(folder_of(memory.now));
        cameras.insert(memory.camera);

        if (!drawn && std::find(drawn_endings.begin(), drawn_endings.end(), ending) != drawn_endings.end()) drawn = memory.entry.where;
    }

    std::vector<SheetChip> chips;

    if (photos > 0) chips.push_back({said::memories::photos(photos, std::to_string(photos))});

    if (recordings > 0) chips.push_back({said::memories::recordings(recordings, std::to_string(recordings))});

    if (lot == Gathered::Lot::differing && !all.empty()) {
        const MemoryIntake::Memory& first = intake.memories()[all.front()];

        chips.push_back({whence_word(first.taken->whence) + " " + moment_named_as(first.taken->at) + " · " + disagreeing(first), false, true});
    }

    if (cameras.size() == 1 && !cameras.begin()->empty()) chips.push_back({said::memories::camera(*cameras.begin())});

    const std::string from = intake.reviewing() ? std::string{} : named_folder(intake.from()) + "/";
    const std::string title = lot == Gathered::Lot::differing ? said::memories::differing() : lot == Gathered::Lot::modified ? said::memories::modified() : said::memories::undated();

    head_->show(title, chips, one_of(from, whence), {});
    show_picture(drawn);
    files_->clear();
    files_->start_section(said::intake::files());

    int widest = 0;

    for (const std::size_t at : all) widest = std::max(widest, tal::text::width(name_of(intake.memories()[at].now)));

    widest = std::min(widest, most_named);

    std::size_t listed = 0;

    for (const std::size_t at : all) {
        if (listed++ == most_files) {
            files_->line(said::intake::more_files(std::to_string(all.size() - most_files)), "hint");

            break;
        }

        const MemoryIntake::Memory& memory = intake.memories()[at];
        const std::string sign = lot == Gathered::Lot::differing ? "!" : "?";
        const std::string start = sign + " " + padded(fitted(name_of(memory.now), widest), widest) + "  ";
        std::string why = said::memories::undated_why();

        if (lot == Gathered::Lot::differing) why = whence_word(memory.taken->whence) + " " + moment_named_as(memory.taken->at) + "  " + disagreeing(memory);
        else if (lot == Gathered::Lot::modified) why = whence_word(Whence::file) + " " + moment_named_as(memory.taken->at);

        files_->line(start + why).marks = std::vector<tal::Mark>{tal::Mark{0, sign.size(), "decide", {}}, tal::Mark{start.size(), start.size() + why.size(), "why", {}}};
    }

    if (lot != Gathered::Lot::undated) files_->line(said::memories::accept() + " · " + said::memories::keys_shift(), "hint");
    else files_->line(said::memories::keys_shift(), "hint");
}

// The files that are neither photos nor recordings nor their companions: each stays where it lies.
void DayPane::show_others() {
    const MemoryIntake& intake = *intake_;

    head_->show(said::memories::others(), {SheetChip{std::to_string(intake.staying().size())}}, intake.reviewing() ? std::string{} : named_folder(intake.from()) + "/", {});
    show_picture(std::nullopt);
    files_->clear();
    files_->start_section(said::intake::files());

    std::size_t listed = 0;

    for (const tal::fs::Entry& one : intake.staying()) {
        if (listed++ == most_files) {
            files_->line(said::intake::more_files(std::to_string(intake.staying().size() - most_files)), "hint");

            break;
        }

        const std::string start = "– " + padded(fitted(under(intake.from(), one.where), most_named), most_named) + "  ";
        const std::string why = said::memories::stays();

        files_->line(start + why).marks = std::vector<tal::Mark>{tal::Mark{0, std::string{"–"}.size(), "junk", {}}, tal::Mark{start.size(), start.size() + why.size(), "why", {}}};
    }
}

// The photo at `where` as the picture of the head (none: no picture): read once and kept.
void DayPane::show_picture(std::optional<tal::Path> where) {
    HeadPicture& picture = head_->picture();
    const std::string key = where ? where->text() : std::string{};

    if (key == picture_key_) return;

    picture_key_ = key;

    const auto held = pictures_.find(key);

    if (key.empty() || held == pictures_.end() || held->second.empty()) picture.clear();
    else picture.hold(held->second);

    if (!key.empty() && held == pictures_.end()) {
        pictures_.emplace(key, tal::Bytes{});
        picture.set_loading(true);
        fetches_.run(read_picture(*where));
    } else {
        picture.set_loading(false);
    }
}

// The picture of the photo at `where`: the thumbnail its metadata hold, else the photo itself when
// it is not too large; kept, and shown when it is still the one wanted. One that cannot be read
// stays blank.
tal::Task<void> DayPane::read_picture(tal::Path where) {
    tal::Bytes made;

    try {
        const tal::meta::Description told = co_await tal::meta::described(where, intake_->files());

        if (!told.pictures.empty()) made = co_await tal::meta::pictured(where, 0, intake_->files());
    } catch (const tal::Trouble&) {
        made.clear();
    }

    try {
        if (made.empty()) {
            const std::optional<tal::fs::Entry> found = co_await intake_->files()->look(where);

            if (found && found->size <= most_pictured) made = (co_await intake_->files()->read(where)).value_or(tal::Bytes{});
        }
    } catch (const tal::Trouble&) {
        made.clear();
    }

    pictures_[where.text()] = made;

    if (where.text() != picture_key_) co_return;

    head_->picture().set_loading(false);

    if (!made.empty()) head_->picture().hold(std::move(made));
}

// The window of the memories `intake` gathers, in the class "intake", titled with the library they
// go into (or its review). Under the title where they come from and whether they are copied or
// moved, and while they are read, a spinner and how far it got. At the left the days in groups (coming
// in, or to be put right and in their place under review; to be decided: those without a date;
// staying: the other files), each with its box, its sign and how many memories it holds; at the
// right what is under the cursor (`DayPane`). At the foot how many go in and how many stay, "Cancel"
// and "Carry in N" (Ctrl+Enter), and the line of the keys where the focus is (`show_keys`). Space turns
// a day in or out, Enter names its event in the pane, Esc there comes back, PgUp and PgDn scroll the
// pane; the window closes as "Carry in" starts (`MemoryIntake::run`).
MemoryForm::MemoryForm(std::shared_ptr<MemoryIntake> intake)
    : Form(intake->reviewing() ? said::review::title(named_folder(intake->root())) : said::intake::title(named_folder(intake->root()))), intake_(std::move(intake)), rows_(std::make_shared<Rows>()) {
    add_class("intake");

    tal::Row& top = body().children().add<tal::Row>(2);

    from_ = &top.children().add<tal::Label>();
    busy_ = &top.children().add<tal::Label>();
    busy_->add_class("busy");
    busy_->elide = tal::Elide::end;
    busy_->set_share(tal::Share{1, 0});
    (void)body().children().add<tal::Rule>();

    tal::Row& sides = body().children().add<tal::Row>(1);

    sides.set_share(tal::Share{1, 0});
    list_ = &sides.children().add<tal::Table>(rows_, std::vector<tal::Heading>{{std::string{}, tal::Share{0, 1}}, {std::string{}, tal::Share{0, 1}}, {std::string{}, tal::Share{1, 20}}, {std::string{}, tal::Share{0, 5}, tal::Edge::end}});
    list_->heading = false;
    list_->set_share(tal::Share{2, 28});
    (void)sides.children().add<tal::Rule>(tal::Axis::vertical);
    pane_ = &sides.children().add<DayPane>(intake_);
    pane_->set_share(tal::Share{3, 36});
    (void)body().children().add<tal::Rule>();

    tal::Row& foot = body().children().add<tal::Row>(2);

    summary_ = &foot.children().add<tal::Label>();
    summary_->elide = tal::Elide::end;
    summary_->set_share(tal::Share{1, 10});
    cancel_ = std::make_shared<tal::Action>(said::forms::cancel());
    go_ = std::make_shared<tal::Action>(said::intake::go("0"), std::nullopt, *tal::Key::from_string("Ctrl+Enter"));
    (void)foot.children().add<tal::Button>(cancel_);
    foot.children().add<tal::Button>(go_).primary = true;

    keys_ = &body().children().add<tal::Label>();
    keys_->add_class("hint");
    keys_->elide = tal::Elide::end;

    bind(go_);
    bind(cancel_);
    heard_.add(on<tal::Arranged>([this](tal::Arranged&) { keep_spinning(); }));
    heard_.add(go_->on<tal::Run>([this](tal::Run&) {
        if (intake_->running() || intake_->gathering() || intake_->chosen() == 0) return;

        intake_->run();
        close();
    }));
    heard_.add(cancel_->on<tal::Run>([this](tal::Run&) { close(); }));
    heard_.add(list_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(list_->current)) step(*list_->current);
    }));
    heard_.add(list_->on<tal::Picked>([this](tal::Picked& what) {
        what.take();

        const std::optional<Gathered> at = picked();

        if (at && at->lot == Gathered::Lot::day) pane_->focus_name();
    }));
    heard_.add(list_->on<tal::Focused>([this](tal::Focused&) { show_keys(); }));
    heard_.add(pane_->on<PaneFocused>([this](PaneFocused&) { show_keys(); }));
    heard_.add(pane_->on<PaneLeft>([this](PaneLeft&) { list_->focus(); }));
    heard_.add(pane_->on<EventGiven>([this](EventGiven& what) {
        const std::optional<Gathered> at = picked();

        if (at && at->lot == Gathered::Lot::day) intake_->name(at->day, what.text);

        list_->focus();
    }));
    heard_.add(list_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (what.key == tal::Key{tal::Code::pageup} || what.key == tal::Key{tal::Code::pagedown}) {
            what.take();
            pane_->page(what.key == tal::Key{tal::Code::pageup} ? -1 : 1);

            return;
        }

        if (what.key == *tal::Key::from_string("Ctrl+T")) {
            what.take();
            open_time_shift();

            return;
        }

        if (what.key != *tal::Key::from_string("Space")) return;

        what.take();

        const std::optional<Gathered> at = picked();

        if (at && at->lot == Gathered::Lot::day && !intake_->in_place(at->day)) intake_->toggle(at->day);
        else if (at && (at->lot == Gathered::Lot::differing || at->lot == Gathered::Lot::modified)) intake_->accept(*at);
    }));
    changed_ = intake_->on<IntakeChanged>([this](IntakeChanged&) { show(); });
    show();
}

// What is under the cursor, or none.
std::optional<Gathered> MemoryForm::picked() const {
    const std::size_t row = *list_->current;

    return row < picks_.size() ? picks_[row] : std::nullopt;
}

// The focus goes to the list once the window is shown.
void MemoryForm::focus_first() { standing_focus_ = twa::standing(*this, *list_); }

// Most of the room: nine tenths across, all but four rows down.
tal::Size MemoryForm::measure(tal::Limits room) const {
    const int wide = std::max(80, room.most.wide * 9 / 10);
    const int high = std::max(20, room.most.high - 4);

    return tal::Size{std::clamp(wide, room.least.wide, std::max(room.most.wide, room.least.wide)), std::clamp(high, room.least.high, std::max(room.most.high, room.least.high))};
}

// The list, the foot and the pane as the intake stands: the days in their groups (coming in; under
// review those to be put right, then those in their place, faint, last), then the memories without
// a date and the other files, the cursor staying on what it was on (once all is read and placed,
// first on the first line under the first group).
void MemoryForm::show() {
    const MemoryIntake& intake = *intake_;
    const std::optional<Gathered> was = picked();
    std::vector<std::vector<tal::Entry>> made;
    std::vector<std::optional<Gathered>> picks;
    const auto group = [&made, &picks](const std::string& named) {
        made.push_back({tal::Entry{"── " + named + " ──", "group", {}, tal::Elide::end, true}});
        picks.push_back(std::nullopt);
    };
    const auto row = [&made, &picks](std::string box, std::string sign, std::string part, const std::string& named, std::string faint, std::size_t many, Gathered pick) {
        made.push_back({tal::Entry{std::move(box), {}, {}, tal::Elide::none, false},
                        tal::Entry{std::move(sign), std::move(part), {}, tal::Elide::none, false},
                        tal::Entry{named, {}, faint.empty() ? std::vector<tal::Mark>{} : std::vector<tal::Mark>{tal::Mark{0, named.size(), std::move(faint), {}}}, tal::Elide::end, false},
                        tal::Entry{std::to_string(many), "hint", {}, tal::Elide::none, false}});
        picks.push_back(pick);
    };
    std::size_t placed = 0;

    for (const bool fine : {false, true}) {
        bool headed = false;

        for (std::size_t at = 0; at < intake.days().size(); ++at) {
            if (intake.in_place(at) != fine) continue;

            if (!headed) {
                group(fine ? said::review::fine() : intake.reviewing() ? said::review::fix() : said::intake::coming());
                headed = true;
            }

            const MemoryIntake::Day& one = intake.days()[at];
            const std::string sign = one.placing ? std::string{spinner_now(*this)} : intake.reviewing() && !fine ? "→" : "✔";

            row(fine ? " " : one.chosen ? "■" : "□", sign, one.placing ? "busy" : "ok", day_named(intake, at), fine ? "out" : one.chosen ? std::string{} : "off", one.memories.size(), Gathered{Gathered::Lot::day, at});
            placed += fine ? one.memories.size() : 0;
        }
    }

    bool deciding = false;

    for (const auto& [lot, sign, named] : {std::tuple{Gathered::Lot::differing, "!", said::memories::differing()}, std::tuple{Gathered::Lot::modified, "?", said::memories::modified()},
                                           std::tuple{Gathered::Lot::undated, "?", said::memories::undated()}}) {
        const std::size_t many = intake.aside(lot).size();

        if (many == 0) continue;

        if (!deciding) group(said::intake::deciding());

        deciding = true;
        row(lot == Gathered::Lot::undated ? " " : "□", sign, "decide", named, "off", many, Gathered{lot});
    }

    if (!intake.staying().empty()) {
        group(intake.reviewing() ? said::memories::kept() : said::intake::out());
        row(" ", "–", "out", said::memories::others(), "out", intake.staying().size(), Gathered{Gathered::Lot::others});
    }

    picks_ = std::move(picks);
    rows_->set(std::move(made));

    const auto again = was ? std::find(picks_.begin(), picks_.end(), was) : picks_.end();
    const bool first = !gathered_ && intake.settled();

    gathered_ = gathered_ || first;

    if (first && picks_.size() > 1) list_->current = std::size_t{1};
    else if (again != picks_.end()) list_->current = static_cast<std::size_t>(again - picks_.begin());
    else if (*list_->current < picks_.size() && !picks_[*list_->current] && *list_->current + 1 < picks_.size()) list_->current = *list_->current + 1;

    const std::string from = named_folder(intake.from());
    const std::string chosen = std::to_string(intake.chosen());
    const std::size_t waiting = intake.aside(Gathered::Lot::differing).size() + intake.aside(Gathered::Lot::modified).size() + intake.aside(Gathered::Lot::undated).size();

    if (intake.reviewing()) {
        from_->text = std::string{};
        summary_->text = said::memories::review_summary(chosen, std::to_string(waiting), std::to_string(placed));
        go_->set_text(said::review::go(chosen));
    } else {
        from_->text = intake.kind() == Operation::Kind::move ? said::intake::from_moving(intake.from().text()) : said::intake::from_copying(intake.from().text());
        summary_->text = said::memories::summary(chosen, std::to_string(waiting), from, std::to_string(intake.staying().size()));
        go_->set_text(said::intake::go(chosen));
    }

    busy_->text = intake.gathering() ? std::string{spinner_now(*this)} + " " + said::memories::reading(std::to_string(intake.read()), std::to_string(intake.found())) : std::string{};
    go_->enable(!intake.gathering() && intake.chosen() > 0);
    show_details();
}

// The cursor came to the line `row`: past a group, to the pick after it (before it, when it came
// up), and the pick in the pane.
void MemoryForm::step(std::size_t row) {
    const bool up = row < last_row_;

    last_row_ = row;

    if (row < picks_.size() && !picks_[row]) {
        if (up && row > 0) list_->current = row - 1;
        else if (row + 1 < picks_.size()) list_->current = row + 1;

        return;
    }

    show_details();
}

// The pick under the cursor in the pane, and the keys it takes; the spinners turning.
void MemoryForm::show_details() {
    pane_->show(picked());
    show_keys();
    keep_spinning();
}

// The spinners of the window turning while anything in it is under way: the next frame every tenth
// of a second (`turn_spinners`), the clock standing once none is left, till the window shows anew.
void MemoryForm::keep_spinning() {
    tal::Document* in = document();

    if (spinner_.waiting() || in == nullptr) return;

    spinner_ = in->after(std::chrono::milliseconds{100}, [this](tal::Timer& again) {
        if (turn_spinners()) again.restart(std::chrono::milliseconds{100});
    });
}

// The spinners of the window turned to the frame of now: the signs of the list and the line at the
// top; whether any is left.
bool MemoryForm::turn_spinners() {
    const std::string_view frame = spinner_now(*this);
    const bool listed = rows_->spun(frame);

    return turn_spinners_in(*this, frame) || listed;
}

// The line of the keys where the focus is: in the name of the event, Enter that sets it and Esc
// back to the list; in the list, the cursor, Enter that names the event of a day (where the layout
// takes one), Space that turns a day out of its place in or out or takes the dates waiting aside,
// Ctrl+T that shifts the time, PgUp and PgDn, Ctrl+Enter and Esc.
void MemoryForm::show_keys() {
    std::vector<std::string> parts;

    if (pane_->event().focused()) {
        parts = {said::intake::keys_name(), said::intake::keys_back()};
    } else {
        const std::optional<Gathered> at = picked();
        const bool day = at && at->lot == Gathered::Lot::day;

        parts.push_back(said::intake::keys_items());

        if (day && intake_->evented()) parts.push_back(said::memories::keys_event());

        if (day && !intake_->in_place(at->day)) parts.push_back(said::intake::keys_toggle());

        if (at && (at->lot == Gathered::Lot::differing || at->lot == Gathered::Lot::modified)) parts.push_back(said::memories::accept());

        if (at && at->lot != Gathered::Lot::others) parts.push_back(said::memories::keys_shift());

        parts.push_back(said::intake::keys_page());
        parts.push_back(intake_->reviewing() ? said::review::keys_go() : said::intake::keys_go());
        parts.push_back(said::intake::keys_close());
    }

    std::string made;

    for (const std::string& one : parts) made += (made.empty() ? "" : " · ") + one;

    keys_->text = made;
}

// Ctrl+T: the window that shifts the time of the day or of the memories waiting aside under the
// cursor (`TimeShiftForm`), over this one; nothing while it is read, and nothing for the other files.
void MemoryForm::open_time_shift() {
    const std::optional<Gathered> at = picked();

    if (!at || at->lot == Gathered::Lot::others || intake_->gathering() || intake_->held(*at).empty()) return;

    auto* above = dynamic_cast<tal::Layers*>(parent());

    if (above == nullptr) return;

    auto form = std::make_shared<TimeShiftForm>(intake_, *at);
    const Gathered pick = *at;

    heard_.add(form->on<ShiftAsked>([this, pick](ShiftAsked& what) { intake_->shift(pick, what.real); }));
    (void)above->open(form);
    form->focus_first();
}

namespace {

// `seconds` as a shift says it: "+5 days 08:11:48", "−00:01:00".
std::string shift_said(std::int64_t seconds) {
    const bool back = seconds < 0;
    const std::int64_t all = back ? -seconds : seconds;
    const std::int64_t days = all / 86'400;
    const std::int64_t rest = all % 86'400;
    const auto two = [](std::int64_t value) { return std::string{value < 10 ? "0" : ""} + std::to_string(value); };
    const std::string clock = two(rest / 3600) + ":" + two(rest / 60 % 60) + ":" + two(rest % 60);

    return std::string{back ? "−" : "+"} + (days > 0 ? said::memories::days(static_cast<std::size_t>(days), std::to_string(days)) + " " : std::string{}) + clock;
}

}

// The small window that shifts the time of the memories of `pick` in `intake`, in the class
// "shift": what the first of them has as its date and what dated it (or how many have none), the
// real time typed (starting from the date it has), under it the shift that makes and how many
// memories move with it, of what camera (`MemoryIntake::shifted_with`), or what a time wants, and
// whether the dates are written into the files; "Shift" (Enter), which tells `ShiftAsked` and
// closes, and "Cancel".
TimeShiftForm::TimeShiftForm(std::shared_ptr<MemoryIntake> intake, Gathered pick) : Form(said::memories::shift_title()), intake_(std::move(intake)), pick_(pick) {
    add_class("shift");

    const std::vector<std::size_t> moving = intake_->shifted_with(pick_);
    const MemoryIntake::Memory& first = intake_->memories()[moving.front()];

    said_ = &body().children().add<tal::Label>(first.taken ? said::memories::shift_has(std::string{first.entry.where.name()}, whence_word(first.taken->whence), moment_named_as(first.taken->at))
                                                         : said::memories::shift_none(std::to_string(moving.size())));
    said_->wrap = true;

    tal::Row& row = body().children().add<tal::Row>(1);

    row.children().add<tal::Label>(said::memories::shift_field()).add_class("hint");
    field_ = &row.children().add<tal::Field>(first.taken ? moment_named_as(first.taken->at) : std::string{});
    field_->set_share(tal::Share{1, 24});
    shifting_ = &body().children().add<tal::Label>();
    shifting_->add_class("hint");
    shifting_->elide = tal::Elide::end;
    body().children().add<tal::Label>(intake_->library().write_dates ? said::memories::shift_written() : said::memories::shift_unwritten()).add_class("hint");

    go_ = std::make_shared<tal::Action>(said::memories::shift_go(), std::nullopt, tal::Key{tal::Code::enter});
    cancel_ = std::make_shared<tal::Action>(said::forms::cancel());
    answer(go_);
    answer(cancel_);
    make_primary(*this, *go_);

    heard_.add(go_->on<tal::Run>([this](tal::Run&) {
        const std::optional<Moment> real = moment_typed(*field_->text);

        if (!real) return;

        ShiftAsked asked{*real};

        notify(asked);
        close();
    }));
    heard_.add(cancel_->on<tal::Run>([this](tal::Run&) { close(); }));
    heard_.add(field_->on<tal::Changed>([this](tal::Changed&) { take_typed(); }));
    take_typed();
}

// The focus goes to the time once the window is shown.
void TimeShiftForm::focus_first() { standing_ = twa::standing(*this, *field_); }

// What the time typed makes: the shift and the memories it moves, or what a time wants.
void TimeShiftForm::take_typed() {
    const std::optional<Moment> real = moment_typed(*field_->text);
    const std::vector<std::size_t> moving = intake_->shifted_with(pick_);
    const MemoryIntake::Memory& first = intake_->memories()[moving.front()];

    go_->enable(real.has_value());

    if (!real) {
        shifting_->text = said::memories::shift_wrong();

        return;
    }

    std::size_t photos = 0;

    for (const std::size_t at : moving) photos += recording(intake_->memories()[at].entry.where.name()) ? 0U : 1U;

    const std::size_t recordings = moving.size() - photos;
    std::string many = photos > 0 ? said::memories::photos(photos, std::to_string(photos)) : std::string{};

    if (recordings > 0) many += (many.empty() ? "" : ", ") + said::memories::recordings(recordings, std::to_string(recordings));

    if (!first.camera.empty()) many = said::memories::shift_from(many, first.camera);

    shifting_->text = first.taken ? said::memories::shift_by(shift_said(seconds_between(first.taken->at, *real)), many) : many;
}

}
