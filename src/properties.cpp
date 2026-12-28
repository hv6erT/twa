#include "properties.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <ctime>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/clock.hpp"
#include "tal/document.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "compare.hpp"
#include "evidence.hpp"
#include "folder.hpp"
#include "forms.hpp"
#include "imdbsource.hpp"
#include "incoming.hpp"
#include "itemforms.hpp"
#include "languagenames.hpp"
#include "links.hpp"
#include "music.hpp"
#include "options.hpp"
#include "photos.hpp"
#include "said.hpp"
#include "shelving.hpp"
#include "soundtags.hpp"
#include "spinner.hpp"
#include "suggestions.hpp"

// The card of properties: what any entry is, alone or with others marked beside it, and what its
// media are, as a sheet of sections (`sheet_of`), with a filter and switches that narrow what is in
// sight (`sieved`). It follows a folder card, or shows one entry alone. Its values change in their
// rows: each change waits (`pending`) until Ctrl+S saves all of them as one operation of the queue
// and one record of the journal, and while any waits the card keeps its entries. The filter, the
// switches and whether the filter is pinned are the card's, kept with the layout; a filter not
// pinned goes when the card shows another entry.
namespace twa {

using namespace std::chrono_literals;

namespace {

// Where the review of a library takes the item `one`: a series by its folder, a film in a folder of
// its own by that folder, a film loose in the library by its file.
tal::Path reviewed_place(const Item& one) {
    if (one.kind == NfoKind::tvshow) return one.where;

    return one.foldered ? one.video.parent() : one.video;
}

// Whether the review prints the item `one` by the files within its place (`reviewed_place`).
bool reviewed_whole(const Item& one) { return one.kind == NfoKind::tvshow || one.foldered; }


// The picture that the head of `card` keeps room for: a poster for a film or a series (an item of
// a library, or a film alone), a square cover for a track alone; none for anything else.
Cover cover_of(const PropertiesCard& card) {
    if (card.entries().size() != 1) return Cover::none;

    const tal::fs::Entry& one = card.entries().front();
    const bool folder = one.type == tal::fs::Type::folder || (one.type == tal::fs::Type::link && one.reach == tal::fs::Type::folder);

    if (card.item()) return Cover::poster;

    if (folder) return Cover::none;

    if (video(one.where.name())) return Cover::poster;

    return sound(one.where.name()) ? Cover::square : Cover::none;
}

// The switches of the line of the filter, as they are said: only what changes, only what was
// changed, no empty values, the filter pinned.
std::array<std::string, 5> switch_texts() {
    return {said::sheet::switches::editable(), said::sheet::switches::changed(), said::sheet::switches::filled(), said::sheet::switches::differing(), said::sheet::switches::pinned()};
}

// Where the sign `sign` stands in `text`, as marks of the part `part`.
std::vector<tal::Mark> signed_marks(const std::string& text, std::string_view sign, std::string_view part) {
    std::vector<tal::Mark> made;

    for (std::size_t at = text.find(sign); at != std::string::npos; at = text.find(sign, at + sign.size())) made.push_back(tal::Mark{at, at + sign.size(), std::string{part}, {}});

    return made;
}

// A flag of `record` under `name`; `otherwise` without one.
bool flag_of(const tal::json::Value& record, std::string_view name, bool otherwise = false) {
    const tal::json::Value* one = record.kind() == tal::json::Kind::object ? record.find(name) : nullptr;

    return one != nullptr && one->kind() == tal::json::Kind::boolean ? one->boolean() : otherwise;
}

// A text of `record` under `name`; empty without one.
std::string text_of(const tal::json::Value& record, std::string_view name) {
    const tal::json::Value* one = record.kind() == tal::json::Kind::object ? record.find(name) : nullptr;

    return one != nullptr && one->kind() == tal::json::Kind::string ? one->string() : std::string{};
}

// The most choices of a list shown under the row being changed.
constexpr std::size_t most_choices = 6;

// Whether `one` is a folder, or a link to one.
bool foldered(const tal::fs::Entry& one) { return one.type == tal::fs::Type::folder || (one.type == tal::fs::Type::link && one.reach == tal::fs::Type::folder); }

// Whether `change` is of the entry at `where`.
bool touches(const Change& change, const tal::Path& where) {
    return std::any_of(change.paths.begin(), change.paths.end(), [&where](const tal::Path& one) { return one.same(where); });
}

// The row of `key` of `sheet` to change.
SheetRow* row_at(PropertySheet& sheet, const std::string& key) {
    for (SheetSection& section : sheet.sections)
        for (SheetGroup& group : section.groups)
            for (SheetRow& row : group.rows)
                if (row.key == key) return &row;

    return nullptr;
}

}

// A card of the properties of `entry`, as `files` gives them; without one it shows nothing until
// it follows a folder card or is restored.
PropertiesCard::PropertiesCard(tal::Port<tal::fs::Files> files, std::optional<tal::fs::Entry> entry) : files_(std::move(files)) {
    std::vector<tal::fs::Entry> one;

    if (entry) one.push_back(std::move(*entry));

    hold(std::move(one));
}

// A card of the `entries` alone, two files compared (`hold`).
PropertiesCard::PropertiesCard(tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries) : files_(std::move(files)) { hold(std::move(entries)); }

// Stops the reading before the rest goes.
PropertiesCard::~PropertiesCard() { looks_.cancel(); }

// A card out of its record in a layout (also one of the Info there was, "info"): its id, the card
// it follows, its filter, switches and pin, and the entry it showed, looked up again.
std::shared_ptr<PropertiesCard> PropertiesCard::restored(tal::Port<tal::fs::Files> files, const tal::json::Value& record) {
    auto made = std::make_shared<PropertiesCard>(std::move(files));

    made->take_id(record);
    made->take_followed(record);
    made->filter_ = PropertyFilter{text_of(record, "filter")};
    made->sieving_ = Sieving{flag_of(record, "editable", true), flag_of(record, "changed"), flag_of(record, "filled")};
    made->pinned_ = flag_of(record, "pinned");

    if (const std::string path = text_of(record, "path"); !path.empty())
        if (const std::optional<tal::Path> where = tal::Path::restored(path)) made->looks_.run(made->show_looked({*where}, made->generation_));

    return made;
}

// "Properties" with the arrow to the pane followed; while nothing is followed, with the name of the
// entry shown, or the count of several.
std::string PropertiesCard::title() const {
    if (!source_id().empty() || entries_.empty()) return arrowed(said::sheet::title());

    if (entries_.size() > 1) return said::sheet::title() + ": " + said::info::count(entries_.size(), std::to_string(entries_.size()));

    const tal::Path place = !binned_.empty() && binned_.front() ? binned_.front()->trashed.from : entries_.front().where;

    return said::sheet::title() + ": " + (place.name().empty() ? place.text() : std::string{place.name()});
}

// The card as the layout keeps it: its kind and id, the entry, the card followed, the filter, the
// switches and the pin.
tal::json::Value PropertiesCard::saved() const {
    tal::json::Value made = recorded();

    if (entries_.size() == 1) made.put("path", std::string{entries_.front().where.stored()});

    made.put("filter", filter_.text());
    made.put("editable", sieving_.editable);
    made.put("changed", sieving_.changed);
    made.put("filled", sieving_.filled);
    made.put("pinned", pinned_);
    put_followed(made);

    return made;
}

// A view of the card for a pane.
std::shared_ptr<View> PropertiesCard::viewed() { return std::make_shared<PropertiesView>(std::static_pointer_cast<PropertiesCard>(shared_from_this())); }

// Whether what the entries shown are is still being read.
bool PropertiesCard::reading() const {
    return read_ < static_cast<std::size_t>(std::count_if(entries_.begin(), entries_.end(), [](const tal::fs::Entry& one) { return !foldered(one); }));
}

// What of the sheet is in sight, as the filter and the switches leave it (`sieved`).
SievedSheet PropertiesCard::sifted() const { return sieved(sheet_, filter_, sieving_, changed_); }

// Narrows the sheet by `one` (`Moved`).
void PropertiesCard::filter(PropertyFilter one) {
    filter_ = std::move(one);

    Moved made;

    tell(made);
}

// Narrows the sheet by the switches `how` (`Moved`).
void PropertiesCard::set_sieving(Sieving how) {
    sieving_ = how;

    Moved made;

    tell(made);
}

// Pins the filter, so that it stays when the card shows another entry, or unpins it (`Moved`).
void PropertiesCard::pin(bool on) {
    pinned_ = on;

    Moved made;

    tell(made);
}

// The rows in sight as lines of text, "name: value" (`row_said`), each group under its title; that
// nothing is shown without any.
std::vector<std::string> PropertiesCard::lines() const {
    std::vector<std::string> made;

    for (const SievedSection& section : sifted().sections)
        for (const SievedGroup& group : section.groups) {
            made.push_back(group.title);

            for (const SievedRow& one : group.rows) made.push_back(one.row.label + ": " + row_said(one.row));
        }

    if (made.empty()) made.push_back(said::preview::nothing());

    return made;
}

// Asks to go back to the list the card follows (`ReturnAsked`); a card of one side of a comparison
// (`make_passing`) asks to close, so that the comparison shows again.
void PropertiesCard::back() {
    if (passing_) {
        CloseAsked made{*this};

        tell(made);

        return;
    }

    ReturnAsked made{*this};

    tell(made);
}

// The card shows one side of a comparison: it does not last in the layout, and Esc closes it.
void PropertiesCard::make_passing() { passing_ = true; }

// The value of `row` as a line says it: of a comparison, the value of A and of B, "A | B".
std::string PropertiesCard::row_said(const SheetRow& row) const { return comparing() ? row.value + " | " + row.aside : row.value; }

// The inquiry of the sources of the library of the folder card followed, or none.
std::shared_ptr<Inquiry> PropertiesCard::inquiry() const {
    const FolderCard* from = source();
    const Recognition* known = from != nullptr ? from->recognition() : nullptr;

    return known != nullptr ? known->inquiry() : nullptr;
}

// The numbers of the item shown at the sources (`item_identities`), by the recognition of the
// folder card followed; none without an item.
std::vector<Identity> PropertiesCard::identities() const {
    if (!item_) return {};

    const FolderCard* from = source();

    return item_identities(*item_, from != nullptr ? from->recognition() : nullptr);
}

// Opens or closes the season `season` of the series shown.
void PropertiesCard::toggle_season(int season) {
    if (!open_seasons_.erase(season)) open_seasons_.insert(season);

    make_sheet();
}

// Asks for the file of the item at `path` to be opened (`FileOpenAsked`), as a folder card opens
// it.
void PropertiesCard::open(const std::string& path) {
    if (!item_) return;

    for (const Companion& one : item_->files)
        if (one.where.text() == path) {
            tal::fs::Entry entry;

            entry.where = one.where;
            entry.type = one.belonging == Belonging::extra && !video(one.where.name()) ? tal::fs::Type::folder : tal::fs::Type::file;

            FileOpenAsked asked{files_, std::move(entry)};

            tell(asked);

            return;
        }
}

// Picks the row of `key` for copying, or puts it back (`Moved`).
void PropertiesCard::pick(const std::string& key) {
    if (!picked_.erase(key)) picked_.insert(key);

    Moved made;

    tell(made);
}

// What Ctrl+C copies: the rows picked, a value alone or several as "name: value" lines
// (`row_said`); without any picked, the rows in sight under the titles of their groups (`lines`).
std::string PropertiesCard::copied() const {
    std::vector<const SheetRow*> chosen;

    for (const SheetSection& section : sheet_.sections)
        for (const SheetGroup& group : section.groups)
            for (const SheetRow& row : group.rows)
                if (picked_.contains(row.key)) chosen.push_back(&row);

    std::string text;

    if (chosen.empty())
        for (const std::string& line : lines()) text += (text.empty() ? "" : "\n") + line;

    for (const SheetRow* one : chosen) text += (text.empty() ? "" : "\n") + (chosen.size() == 1 ? row_said(*one) : one->label + ": " + row_said(*one));

    return text;
}

// How many entries the changes waiting change.
std::size_t PropertiesCard::files_pending() const {
    std::vector<tal::Path> seen;

    for (const Change& change : pending_)
        for (const tal::Path& one : change.paths)
            if (std::none_of(seen.begin(), seen.end(), [&one](const tal::Path& held) { return held.same(one); })) seen.push_back(one);

    return seen.size();
}

// Why the row cannot change now, or nothing when it can: the card is saving, or the row says why
// (`SheetRow::locked`).
std::string PropertiesCard::locked_of(const SheetRow& row) const {
    if (row.kind == RowKind::read || row.kind == RowKind::action) return {};

    if (saving_) return said::sheet::locked::saving();

    return row.locked;
}

// The state of `row`: read only, to be changed, changed and waiting, being saved, saved (until the
// next move), or locked.
RowState PropertiesCard::state_of(const SheetRow& row) const {
    if (row.kind == RowKind::read || row.kind == RowKind::action) return RowState::read;

    if (saving_ && changed_.contains(row.key)) return RowState::saving;

    if (!locked_of(row).empty()) return RowState::locked;

    if (changed_.contains(row.key)) return RowState::changed;

    if (saved_.contains(row.key)) return RowState::saved;

    return RowState::editable;
}

// Gives the row `row` the value `raw` for every entry shown (a row of the item, for the item), a
// change that waits (`pend`), or why it cannot be: the row is locked, or the value is refused
// (`refusal`). The address pasted in the row of the link of an item asks for the item to be
// searched by it (`LinkGiven`), or is refused as one twa does not know. A moment is written as the
// language writes it. The value they all hold already is no change: what waited for the row goes.
std::optional<std::string> PropertiesCard::give(const SheetRow& row, std::string raw) {
    if (row.key == "sums.compare") {
        compared_ = std::move(raw);
        make_sheet();

        if (!compared_.empty() && (checked_.empty() || !checked_.front())) check();

        return std::nullopt;
    }

    if (row.key == "identity.link") {
        const std::string typed{tal::text::trimmed(raw)};
        const std::optional<Link> link = link_of(typed);
        const bool music = item_ && item_->kind == NfoKind::album;

        if (typed.empty()) return std::nullopt;

        if (!item_) return said::sheet::locked::off();

        if (music ? !link && !address_like(typed) : !link || link->music) return said::search::unrecognized();

        LinkGiven given{*this, item_->where, typed};

        tell(given);

        return std::nullopt;
    }

    if (const std::string why = locked_of(row); !why.empty()) return why;

    if (std::optional<std::string> why = refusal(row, raw, this_year(tal::Port<tal::Clock>{}))) return why;

    const bool of_item = row.key.starts_with("nfo.") || row.key.starts_with("episode.");

    if (of_item && !item_) return said::sheet::locked::off();

    if (row.kind == RowKind::date) raw = tal::text::date(*stamped(raw), tal::text::Style::stamp);

    const SheetRow* was = row_in(base_, row.key);
    const bool same = was != nullptr && (was->values.empty() ? was->raw == raw : std::all_of(was->values.begin(), was->values.end(), [&raw](const std::string& one) { return one == raw; }));
    const std::vector<tal::Path> to = of_item ? std::vector<tal::Path>{item_->where} : paths();

    if (same) {
        std::erase_if(pending_, [&row, &to](const Change& one) { return one.key == row.key && std::any_of(to.begin(), to.end(), [&one](const tal::Path& where) { return touches(one, where); }); });

        if (pending_.empty()) release();
        else make_sheet();

        return std::nullopt;
    }

    pend({Change{row.key, row.label, std::move(raw), was != nullptr ? was->value : std::string{}, to, 0}});

    return std::nullopt;
}

// Gives the row `row` of several entries a value of each (`raws`, in the order of the entries),
// those that differ from what an entry holds waiting as one batch; or why it cannot be (the first
// value refused, or the row locked).
std::optional<std::string> PropertiesCard::give_each(const SheetRow& row, std::vector<std::string> raws) {
    if (const std::string why = locked_of(row); !why.empty()) return why;

    const SheetRow* was = row_in(base_, row.key);
    std::vector<Change> made;

    for (std::size_t at = 0; at < raws.size() && at < entries_.size(); ++at) {
        if (std::optional<std::string> why = refusal(row, raws[at], this_year(tal::Port<tal::Clock>{}))) return std::string{entries_[at].where.name()} + ": " + *why;

        const std::string held = was != nullptr && at < was->values.size() ? was->values[at] : std::string{};

        if (held != raws[at]) made.push_back(Change{row.key, row.label, raws[at], held, {entries_[at].where}, 0});
    }

    pend(std::move(made));

    return std::nullopt;
}

// Puts `changes` among those waiting as one batch, each in place of one waiting for the same row
// of the same entries, and shows them.
void PropertiesCard::pend(std::vector<Change> changes) {
    if (!changes.empty()) ++batch_;

    for (Change& one : changes) {
        std::erase_if(pending_, [&one](const Change& held) { return held.key == one.key && held.paths.size() == one.paths.size() && std::equal(held.paths.begin(), held.paths.end(), one.paths.begin(), [](const tal::Path& left, const tal::Path& right) { return left.same(right); }); });
        one.batch = batch_;
        pending_.push_back(std::move(one));
    }

    saved_.clear();
    trouble_.clear();
    refused_ = false;
    make_sheet();
}

// Ctrl+Z before saving: the last batch of changes waiting goes; whether there was one.
bool PropertiesCard::take_back() {
    if (pending_.empty() || saving_) return false;

    const std::size_t last = pending_.back().batch;

    std::erase_if(pending_, [last](const Change& one) { return one.batch == last; });

    if (pending_.empty()) release();
    else make_sheet();

    return true;
}

// Esc: every change waiting goes, and the card follows the cursor again.
void PropertiesCard::discard() {
    if (pending_.empty() || saving_) return;

    pending_.clear();
    carried_.clear();
    release();
}

// Ctrl+S: asks to save every change waiting (`SaveAsked`); the rows they change are being saved
// meanwhile.
void PropertiesCard::save() {
    if (pending_.empty() || saving_) return;

    saving_ = true;
    trouble_.clear();
    refused_ = false;
    make_sheet();

    SaveAsked asked{*this, pending_};

    tell(asked);
    saves_.run(take_save(asked.outcome, asked.changes.size()));
}

// Asks for the values of the row of `key`, each entry's own, to be shown in a table
// (`ValuesAsked`).
void PropertiesCard::ask_values(const std::string& key) {
    ValuesAsked asked{*this, key};

    tell(asked);
}

// The saved rows lose their sign, and what was done with MediaInfo (with the question of writing
// over a file) its note, at the next move.
void PropertiesCard::calm() {
    if (saved_.empty() && reported_.empty() && !overwriting_) return;

    saved_.clear();
    reported_.clear();
    overwriting_.reset();

    Moved made;

    tell(made);
}

// The entries the changes waiting are of, with what was read of them: those shown, and those the
// changes were carried onto (Alt+P).
std::vector<Edited> PropertiesCard::targets() const {
    std::vector<Edited> made;

    for (std::size_t at = 0; at < entries_.size(); ++at) made.push_back(Edited{entries_[at], at < described_.size() ? described_[at] : std::nullopt});

    for (const Edited& one : carried_)
        if (std::none_of(made.begin(), made.end(), [&one](const Edited& held) { return held.entry.where.same(one.entry.where); })) made.push_back(one);

    return made;
}

// Waits for the outcome of the save asked: of the `total` changes those numbered done were written;
// what was not stays waiting, with the trouble why. The rows written are saved until the next move,
// the entries are looked up again (at their new names), and with nothing waiting the card follows
// the cursor again (`SaveEnded`), or asks for the album card in a library of music (`refitted`).
// Once answered the card holds itself, for whoever hears `SaveEnded` may close it.
tal::Task<void> PropertiesCard::take_save(tal::Pending<SaveOutcome> outcome, std::size_t total) {
    tal::Task<SaveOutcome> answered = outcome.task();
    const SaveOutcome got = co_await std::move(answered);
    const std::shared_ptr<Card> self = shared_from_this();
    const bool describing = pending_.size() != total || total == 0;
    std::vector<Change> written;
    std::vector<Change> left;

    if (!describing) {
        for (std::size_t at = 0; at < pending_.size(); ++at) (std::find(got.done.begin(), got.done.end(), at) != got.done.end() ? written : left).push_back(pending_[at]);

        pending_ = std::move(left);
    }

    saving_ = false;
    trouble_ = got.trouble;
    refused_ = !got.begun;
    saved_.clear();

    for (const Change& one : written) saved_.insert(one.key);

    if (pending_.empty()) carried_.clear();

    std::vector<tal::Path> paths;

    for (const tal::fs::Entry& one : entries_) paths.push_back(renamed_to(written, one.where).value_or(one.where));

    looks_.run(show_looked(std::move(paths), ++generation_));

    SaveEnded ended{*this, trouble_.empty()};

    tell(ended);
    ask_refit();
}

// Looks the entries shown up again, after their properties changed.
void PropertiesCard::relook() {
    std::vector<tal::Path> paths;

    for (const tal::fs::Entry& one : entries_) paths.push_back(one.where);

    looks_.run(show_looked(std::move(paths), ++generation_));
}

// Shows the entry at `where`, looked up, in the place of those shown.
void PropertiesCard::look(tal::Path where) { looks_.run(show_looked({std::move(where)}, ++generation_)); }

// Alt+Y (Sprawdź): asks that the files shown be read whole (`CheckAsked`), for their sums and the
// check of their sound; nothing while they are checked or when only folders are shown.
void PropertiesCard::check() {
    if (checking_ || std::all_of(entries_.begin(), entries_.end(), [](const tal::fs::Entry& one) { return foldered(one); })) return;

    CheckAsked made{*this};

    tell(made);
}

// Whether the film of the item shown has the print of all its bytes.
bool PropertiesCard::counted() const {
    if (!printable_) return false;

    if (counted_ && counted_->place == printable_->second) return !counted_->print.whole.empty();

    return kept_print_ && !kept_print_->whole.empty();
}

// "Count the whole": the print of all the bytes of the film of the item shown, in the background
// (`print_bytes`); nothing where there is no such film, or while it is counted or once it is.
void PropertiesCard::print_whole() {
    if (!printable_ || printing_ || counted()) return;

    printing_ = true;
    trouble_.clear();
    refused_ = false;
    make_sheet();
    wholes_.run(print_bytes(printable_->first, printable_->second));
}

// The print of all the bytes of the film at `place` of the library at `root`, kept in the prints
// of the library with what it knew of the film (else what its name says) and written; the sheet
// shows it, or the trouble that stopped it.
tal::Task<void> PropertiesCard::print_bytes(tal::Path root, std::string place) {
    Prints prints{files_, root};
    Printed made;

    made.place = place;

    try {
        co_await prints.read();
        made.print = co_await print_of(files_, root / place, true);
    } catch (const tal::Trouble& why) {
        printing_ = false;
        trouble_ = why.what();
        refused_ = false;
        make_sheet();

        co_return;
    }

    if (const Printed* kept = prints.at(place)) {
        made.title = kept->title;
        made.year = kept->year;
        made.season = kept->season;
        made.episode = kept->episode;
    } else {
        const Named name = named(root / place, this_year(tal::Port<tal::Clock>{}));

        made.title = name.title;
        made.year = name.year;
    }

    made.when = std::chrono::system_clock::now();
    prints.keep(made);

    try {
        co_await prints.write();
    } catch (const tal::Trouble& why) {
        trouble_ = why.what();
        refused_ = false;
    }

    counted_ = std::move(made);
    printing_ = false;
    make_sheet();
}

// Which of the entries shown are sound, by what they were read to be.
std::vector<bool> PropertiesCard::sounds() const {
    std::vector<bool> made;

    for (std::size_t at = 0; at < entries_.size(); ++at) made.push_back(at < described_.size() && described_[at] && medium_of(*described_[at]) == Medium::sound);

    return made;
}

// The checks kept of the entries shown (`found`, one for each, in their order), the sums beside
// them and whether they are one whole album; the sheet follows.
void PropertiesCard::take_checks(std::vector<std::optional<Checked>> found, std::vector<std::vector<Beside>> beside, bool album_whole) {
    checked_ = std::move(found);
    beside_ = std::move(beside);
    album_whole_ = album_whole;
    checked_.resize(entries_.size());
    beside_.resize(entries_.size());
    make_sheet();
}

// How far the check of the entries shown is, in percent; none once it ended. The sheet follows.
void PropertiesCard::set_checking(std::optional<int> percent) {
    if (checking_ == percent) return;

    checking_ = percent;
    make_sheet();
}

// Folds the other fields of the tags out, or back (Inne pola).
void PropertiesCard::toggle_others() {
    others_open_ = !others_open_;
    make_sheet();
}

// Enter on the version of an item: its mark of the best possible put on or taken off
// (`switch_best`), once what it is is known.
void PropertiesCard::toggle_best() {
    if (!item_ || !best_) return;

    bests_.run(switch_best(*item_, generation_));
}

// Whether the item `item` is marked the best possible in the review of its library, as its files
// are now (`best_marked`), as long as nothing else is shown meanwhile (`generation`); the sheet
// follows.
tal::Task<void> PropertiesCard::look_up_best(Item item, std::uint64_t generation) {
    const bool marked = co_await best_marked(files_, item.root, reviewed_place(item), reviewed_whole(item));

    if (generation != generation_) co_return;

    best_ = marked;
    make_sheet();
}

// The mark of the best possible of the item `item` switched (`best_switched`), the sheet following
// as long as nothing else is shown meanwhile (`generation`). A trouble of the disk leaves it as it
// was, said.
tal::Task<void> PropertiesCard::switch_best(Item item, std::uint64_t generation) {
    bool on = false;

    try {
        on = co_await best_switched(files_, item.root, reviewed_place(item), reviewed_whole(item));
    } catch (const tal::Trouble& why) {
        if (generation != generation_) co_return;

        trouble_ = why.what();
        refused_ = false;
        make_sheet();

        co_return;
    }

    if (generation != generation_) co_return;

    best_ = on;
    make_sheet();
}

// Enter on the loudness measured (`album` for the album's): the gain and the peak of each track as
// changes that wait, and those of the album shared by all; false when nothing was measured.
bool PropertiesCard::take_measured(bool album) {
    const SheetRow* gain_row = row_in(sheet_, "tags.track_gain");
    const SheetRow* peak_row = row_in(sheet_, "tags.track_peak");
    std::vector<Change> made;
    std::vector<tal::meta::Loudness> parts;

    for (std::size_t at = 0; at < entries_.size() && at < checked_.size(); ++at) {
        const std::optional<Checked>& one = checked_[at];

        if (!one || !one->loudness) continue;

        made.push_back(Change{"tags.track_gain", gain_row != nullptr ? gain_row->label : std::string{}, gain_written(-18.0 - *one->loudness), {}, {entries_[at].where}, 0});
        made.push_back(Change{"tags.track_peak", peak_row != nullptr ? peak_row->label : std::string{}, peak_written(one->peak.value_or(0)), {}, {entries_[at].where}, 0});
        parts.push_back(loudness_of(*one));
    }

    if (made.empty()) return false;

    if (album) {
        const tal::meta::Loudness together = tal::meta::together(parts);
        const SheetRow* album_gain = row_in(sheet_, "tags.album_gain");
        const SheetRow* album_peak = row_in(sheet_, "tags.album_peak");

        if (!together.integrated) return false;

        made.push_back(Change{"tags.album_gain", album_gain != nullptr ? album_gain->label : std::string{}, gain_written(-18.0 - *together.integrated), {}, paths(), 0});
        made.push_back(Change{"tags.album_peak", album_peak != nullptr ? album_peak->label : std::string{}, peak_written(together.peak), {}, paths(), 0});
    }

    pend(std::move(made));

    return true;
}

// The track of each entry shown that is sound tagged with a release of MusicBrainz, as its tags
// say it (`track_of`); none for another entry.
std::vector<std::optional<Track>> PropertiesCard::released_tracks() const {
    std::vector<std::optional<Track>> made(entries_.size());

    for (std::size_t at = 0; at < entries_.size() && at < described_.size(); ++at) {
        if (!described_[at] || medium_of(*described_[at]) != Medium::sound) continue;

        Track track = track_of(entries_[at].where, *described_[at], 0);

        if (!track.release_id.empty()) made[at] = std::move(track);
    }

    return made;
}

// What MusicBrainz says of each entry shown (`ReleaseLookups`); the sheet follows.
void PropertiesCard::take_releases(std::vector<Brainz> found) {
    brainz_ = std::move(found);
    brainz_.resize(entries_.size());
    make_sheet();
}

// What Ctrl+B on the row of `key` changes: the value MusicBrainz says, each entry its own, for the
// entries whose tag differs; nothing when there is none, or the row cannot change now.
std::vector<Change> PropertiesCard::brainz_changes(const std::string& key) const {
    const SheetRow* row = row_in(sheet_, key);

    if (row == nullptr || saving_ || !locked_of(*row).empty() || std::find(brainz_keys.begin(), brainz_keys.end(), key) == brainz_keys.end()) return {};

    std::vector<Change> made;

    for (std::size_t at = 0; at < entries_.size() && at < brainz_.size(); ++at) {
        const std::string said = brainz_value(brainz_[at], key);
        const std::string& held = entries_.size() == 1 ? row->raw : at < row->values.size() ? row->values[at] : row->raw;

        if (said.empty() || brainz_agrees(brainz_[at], key, held)) continue;

        made.push_back(Change{key, row->label, said, {}, {entries_[at].where}, 0});
    }

    return made;
}

// Ctrl+B on the row of `key`: what `brainz_changes` gives, as changes that wait; false when there
// is nothing.
bool PropertiesCard::take_brainz(const std::string& key) {
    std::vector<Change> made = brainz_changes(key);

    if (made.empty()) return false;

    pend(std::move(made));

    return true;
}

// Ctrl+E or "⧉ MediaInfo": asks what to do with the report of the entries shown in the form of
// MediaInfo (`ReportAsked`), the choice shown `at` that place (else in the middle); nothing while
// they are read or when only folders are shown.
void PropertiesCard::report(std::optional<tal::Spot> at) {
    if (reading() || std::none_of(described_.begin(), described_.end(), [](const std::optional<tal::meta::Description>& one) { return one.has_value(); })) return;

    ReportAsked asked{*this, at};

    tell(asked);
    reports_.cancel();
    reports_.run(take_report(asked.outcome));
}

// Waits for what was done with the report, said and whether it went; a file that is there already
// is asked about, and the next save of the report there writes over it (`overwrites`). Nothing
// comes when the popup closed without a choice: the next report asked lets the wait go.
tal::Task<void> PropertiesCard::take_report(tal::Pending<ReportOutcome> outcome) {
    tal::Task<ReportOutcome> answered = outcome.task();
    const ReportOutcome got = co_await std::move(answered);

    reported_ = got.said;
    reported_good_ = got.good;
    overwriting_ = got.asking;

    Moved made;

    tell(made);
}

// Ctrl+R: the entries shown read again, and MusicBrainz asked again for their releases.
void PropertiesCard::refresh() {
    refreshing_ = true;
    relook();
}

// Alt+P: the rows picked that change, as the entry under the cursor of the folder card followed has
// them, carried onto the others marked there, as changes that wait (`carry_values`); false when
// there is nothing to carry or nothing to take it.
bool PropertiesCard::carry() {
    FolderCard* from = source();
    const std::optional<tal::fs::Entry> current = from != nullptr ? from->current() : std::nullopt;
    std::vector<tal::fs::Entry> onto;

    if (from != nullptr && current)
        for (tal::fs::Entry& one : from->marked())
            if (!one.where.same(current->where)) onto.push_back(std::move(one));

    std::vector<std::string> keys;

    for (const std::string& key : picked_)
        if (key != "file.name" && !key.starts_with("nfo.") && !key.starts_with("episode.") && !key.starts_with("sums.") && !key.starts_with("loud.")) keys.push_back(key);

    if (keys.empty() || onto.empty() || saving_) return false;

    looks_.run(carry_values(*current, std::move(onto), std::move(keys)));

    return true;
}

// Reads what `from` and the entries `onto` are, then puts the values of the rows `keys` of `from`
// onto them as changes waiting, one batch; a row that `from` lacks, or one locked on an entry, is
// passed over there.
tal::Task<void> PropertiesCard::carry_values(tal::fs::Entry from, std::vector<tal::fs::Entry> onto, std::vector<std::string> keys) {
    const auto reading = [this](const tal::fs::Entry& entry) -> tal::Task<std::optional<tal::meta::Description>> {
        if (foldered(entry)) co_return std::nullopt;

        try {
            tal::Task<tal::meta::Description> describing = tal::meta::described(entry.where, files_);

            co_return co_await std::move(describing);
        } catch (const tal::Trouble&) {
        }

        co_return std::nullopt;
    };
    tal::Task<std::optional<tal::meta::Description>> first = reading(from);
    const std::optional<tal::meta::Description> model = co_await std::move(first);
    const PropertySheet given = sheet_of(SheetSource{from, model ? &*model : nullptr, nullptr, {}, {}});
    std::vector<Change> made;

    for (const tal::fs::Entry& one : onto) {
        tal::Task<std::optional<tal::meta::Description>> next = reading(one);
        std::optional<tal::meta::Description> described = co_await std::move(next);
        const PropertySheet theirs = sheet_of(SheetSource{one, described ? &*described : nullptr, nullptr, {}, {}});

        for (const std::string& key : keys) {
            const SheetRow* value = row_in(given, key);
            const SheetRow* there = row_in(theirs, key);

            if (value == nullptr || there == nullptr || !there->locked.empty() || there->kind == RowKind::read || there->raw == value->raw) continue;

            made.push_back(Change{key, there->label, value->raw, there->value, {one.where}, 0});
        }

        carried_.push_back(Edited{one, std::move(described)});
    }

    pend(std::move(made));
}

// Shows `entry` (and those marked beside it, when several are marked in the card followed); while
// changes wait, the card keeps its entries and follows later.
void PropertiesCard::show(std::optional<tal::fs::Entry> entry) {
    if (busy()) {
        waiting_ = true;

        return;
    }

    const FolderCard* from = source();
    std::vector<tal::fs::Entry> marked = from != nullptr ? from->marked() : std::vector<tal::fs::Entry>{};

    if (marked.size() > 1) {
        hold(std::move(marked));

        return;
    }

    std::vector<tal::fs::Entry> one;

    if (entry) one.push_back(std::move(*entry));

    hold(std::move(one));
}

// The marks of the card followed changed: the entries shown follow.
void PropertiesCard::follow_marks() {
    if (const FolderCard* from = source()) show(from->subject());
}

// Nothing waits any more: the card follows the cursor again when it moved meanwhile, else shows its
// entries anew; then it asks for the album card when it follows a folder of a library of music
// (`refitted`).
void PropertiesCard::release() {
    saved_.clear();

    const FolderCard* from = std::exchange(waiting_, false) ? source() : nullptr;

    if (from != nullptr) show(from->subject());
    else make_sheet();

    ask_refit();
}

// The properties fit any folder but one of a library of music or of books, where the card of the
// album or of the book shows what is there; while changes wait or are saved, they fit any.
bool PropertiesCard::fitting(const FolderCard& source) const { return busy() || (!source.music() && !source.books()); }

// Shows the entries at `where` looked up anew, as long as nothing else was shown meanwhile
// (`generation`); one no longer there is left out. After a save, the card follows the cursor when
// it moved meanwhile.
tal::Task<void> PropertiesCard::show_looked(std::vector<tal::Path> where, std::uint64_t generation) {
    std::vector<tal::fs::Entry> found;

    for (const tal::Path& one : where) {
        try {
            tal::Task<std::optional<tal::fs::Entry>> looking = files_->look(one);

            if (std::optional<tal::fs::Entry> entry = co_await std::move(looking)) found.push_back(std::move(*entry));
        } catch (const tal::Trouble&) {
        }
    }

    if (generation != generation_) co_return;

    if (!busy() && std::exchange(waiting_, false))
        if (const FolderCard* from = source()) {
            const std::set<std::string> kept = std::move(saved_);

            show(from->subject());
            saved_ = kept;

            co_return;
        }

    const std::set<std::string> kept = saved_;

    hold(std::move(found));
    saved_ = kept;
}

// Holds `entries` as those shown: the filter goes unless it is pinned (for others), the title
// follows, and what they are is read anew (`read`), a single one also as an item of a library
// (`read_item`); an entry shown before keeps what it was meanwhile, so that its rows stay put. Two
// files other than before are compared, only their different rows in sight, side A chosen, and when
// they are of one size, whether their bytes are the same is found (`compare_bytes`). Entries of the
// system's trash keep what the trash tells of them (`FolderCard::binned_of`): their name and place
// from before, read only.
void PropertiesCard::hold(std::vector<tal::fs::Entry> entries) {
    std::vector<std::optional<tal::meta::Description>> kept(entries.size());
    const FolderCard* from = source();

    // Entries of the system's trash, as the trash tells of them: shown as they were before.
    binned_.clear();

    for (const tal::fs::Entry& one : entries) {
        const tal::fs::Binned* held = from != nullptr && from->in_trash() ? from->binned_of(one) : nullptr;

        binned_.push_back(held != nullptr ? std::optional<tal::fs::Binned>{*held} : std::nullopt);
    }

    const bool same = entries.size() == entries_.size() && std::equal(entries.begin(), entries.end(), entries_.begin(), [](const tal::fs::Entry& left, const tal::fs::Entry& right) { return left.where.same(right.where); });

    for (std::size_t at = 0; at < entries.size(); ++at)
        for (std::size_t was = 0; was < entries_.size() && was < described_.size(); ++was)
            if (entries[at].where.same(entries_[was].where)) kept[at] = described_[was];

    if (entries.size() != 1 || !item_ || !entries.front().where.same(item_->where)) {
        item_.reset();
        telecasts_.clear();
        open_seasons_.clear();

        if (!poster_picture_.empty()) {
            poster_picture_.clear();
            ++pictured_;
        }
    }

    if (!same) {
        saved_.clear();

        if (!pinned_) filter_ = PropertyFilter{};
    }

    if (!same) {
        compared_.clear();
        others_open_ = false;
        brainz_.clear();
        merged_ = false;
        side_ = 0;
        same_bytes_.reset();
    }

    entries_ = std::move(entries);
    described_ = std::move(kept);
    read_ = 0;
    checked_.assign(entries_.size(), std::nullopt);
    beside_.assign(entries_.size(), {});
    album_whole_ = false;
    brainz_.resize(entries_.size());
    poster_loading_ = entries_.size() == 1;
    ++generation_;

    if (!same) sieving_.differing = comparing();

    tell_retitled();
    make_sheet();
    looks_.run(read(generation_));

    if (entries_.size() == 1) looks_.run(read_item(entries_.front(), generation_));

    if (comparing() && !same_bytes_ && entries_[0].size == entries_[1].size) looks_.run(compare_bytes(entries_[0].where, entries_[1].where, generation_));
}

// Reads what the files shown are (`tal::meta::described`), one after another, as long as nothing
// else is shown meanwhile (`generation`); a file that cannot be read is nothing. The sheet follows
// after the first file, then after every 25th and the last one.
tal::Task<void> PropertiesCard::read(std::uint64_t generation) {
    for (std::size_t at = 0; at < entries_.size(); ++at) {
        if (generation != generation_) co_return;

        if (foldered(entries_[at])) continue;

        const tal::Path where = entries_[at].where;
        std::optional<tal::meta::Description> found;

        try {
            tal::Task<tal::meta::Description> reading = tal::meta::described(where, files_);

            found = co_await std::move(reading);
        } catch (const tal::Trouble&) {
        }

        if (generation != generation_) co_return;

        described_[at] = std::move(found);
        ++read_;

        if (read_ == 1 || read_ % 25 == 0 || !reading()) make_sheet();
    }

    ChecksAsked made{*this};

    tell(made);

    ReleasesAsked asked{*this, refreshing_};

    refreshing_ = false;
    tell(asked);
}

// The rating IMDb's files give the item shown, by its number of IMDb, through the source of IMDb
// among those `asking` consults: "8,7 (2,1 mln głosów)" beside the number; nothing without either.
tal::Task<void> PropertiesCard::read_rating(std::shared_ptr<Inquiry> asking, std::uint64_t generation) {
    imdb_rating_.clear();

    if (asking == nullptr) co_return;

    const std::vector<Identity> known = identities();
    const auto number = std::find_if(known.begin(), known.end(), [](const Identity& one) { return one.kind == "imdb"; });
    std::shared_ptr<ImdbSource> imdb;

    for (const std::shared_ptr<Source>& one : asking->sources())
        if (auto found = std::dynamic_pointer_cast<ImdbSource>(one)) imdb = found;

    if (number == known.end() || imdb == nullptr) co_return;

    const std::optional<ImdbTitle> title = co_await imdb->titled(number->id);

    if (generation != generation_ || !title || !title->rating) co_return;

    const std::uint32_t votes = title->votes;
    std::string counted;

    if (votes >= 1'000'000) counted = said::sheet::votes_millions(tal::text::number(static_cast<double>(votes) / 1'000'000.0, 1));
    else if (votes >= 1'000) counted = said::sheet::votes_thousands(std::to_string(votes / 1'000));
    else counted = std::to_string(votes);

    imdb_rating_ = said::sheet::imdb_rating(votes >= 1'000 ? 5 : votes, tal::text::number(*title->rating, 1), counted);
    make_sheet();
}

// The item of `entry` read in the background (`item_of`), then its poster's picture
// (`poster_read`), as long as nothing else is shown meanwhile (`generation`); the poster is loading
// till then (`poster_loading`). For a series, then its episodes as the sources give them. The sheet
// follows each.
tal::Task<void> PropertiesCard::read_item(tal::fs::Entry entry, std::uint64_t generation) {
    tal::Task<std::optional<Item>> finding = item_of(files_, std::move(entry), this_year(tal::Port<tal::Clock>{}));
    std::optional<Item> found = co_await std::move(finding);

    if (generation != generation_) co_return;

    item_ = std::move(found);
    best_.reset();
    telecasts_.clear();
    imdb_rating_.clear();
    poster_loading_ = item_ && item_->poster_there;

    if (!poster_loading_ && !poster_picture_.empty()) {
        poster_picture_.clear();
        ++pictured_;
    }

    make_sheet();

    if (item_ && item_->kind != NfoKind::episode) bests_.run(look_up_best(*item_, generation));

    if (poster_loading_) {
        tal::Task<tal::Bytes> drawing = poster_read(files_, *item_);
        tal::Bytes poster = co_await std::move(drawing);

        if (generation != generation_) co_return;

        poster_loading_ = false;

        if (poster != poster_picture_) {
            poster_picture_ = std::move(poster);
            ++pictured_;
        }

        make_sheet();
    }

    const std::shared_ptr<Inquiry> asking = inquiry();

    co_await read_rating(asking, generation);

    if (generation != generation_) co_return;


    if (!item_ || item_->kind != NfoKind::tvshow || asking == nullptr) co_return;

    std::vector<Telecast> got;

    try {
        got = co_await asking->telecasts(identities());
    } catch (const tal::Trouble&) {
    }

    if (generation != generation_) co_return;

    telecasts_ = std::move(got);
    make_sheet();
}

// Whether the two files shown, at `one` and `other`, hold the same bytes (`same_bytes`), as long as
// nothing else is shown meanwhile (`generation`); the sheet follows. The paths are taken when the
// work is asked for, since it starts later, when the card may show others.
tal::Task<void> PropertiesCard::compare_bytes(tal::Path one, tal::Path other, std::uint64_t generation) {
    tal::Task<bool> sampling = same_bytes(files_, one, other);
    const bool same = co_await std::move(sampling);

    if (generation != generation_) co_return;

    same_bytes_ = same;
    make_sheet();
}

// Whether the card compares the two files it shows: exactly two, none a folder, not shown as many
// (`toggle_comparison`).
bool PropertiesCard::comparing() const { return !merged_ && entries_.size() == 2 && std::none_of(entries_.begin(), entries_.end(), [](const tal::fs::Entry& one) { return foldered(one); }); }

// Whether the two entries shown can be compared, or shown both at once: two files, no changes
// waiting.
bool PropertiesCard::comparable() const {
    return entries_.size() == 2 && std::none_of(entries_.begin(), entries_.end(), [](const tal::fs::Entry& one) { return foldered(one); }) && pending_.empty();
}

// Ctrl+D with two files shown: compared, only their different rows in sight, or shown as many so
// that both change at once, all their rows in sight; nothing while changes wait or for other
// entries. Whether it switched.
bool PropertiesCard::toggle_comparison() {
    if (!comparable()) return false;

    merged_ = !merged_;
    sieving_.differing = !merged_;
    make_sheet();

    return true;
}

// Chooses the side `side` of a comparison, A (0) or B (1) (`Moved`).
void PropertiesCard::choose(std::size_t side) {
    side_ = std::min<std::size_t>(side, 1);

    Moved made;

    tell(made);
}

// Enter in a comparison: asks for the card of the file of the side chosen (`SideShowAsked`).
void PropertiesCard::show_side() {
    if (!comparing()) return;

    SideShowAsked made{*this, entries_[side_]};

    tell(made);
}

// Del in a comparison: asks for the file of the side chosen to go to the trash (`SideTrashAsked`).
void PropertiesCard::discard_side() {
    if (!comparing()) return;

    SideTrashAsked made{*this, entries_[side_]};

    tell(made);
}

// The paths of the entries shown.
std::vector<tal::Path> PropertiesCard::paths() const {
    std::vector<tal::Path> made;

    for (const tal::fs::Entry& one : entries_) made.push_back(one.where);

    return made;
}

// Makes the sheet anew from what is known of the entries (`sheet_of`; of two compared,
// `comparison_of`, with what is known of their bytes), with the numbers of an item and its state as
// the recognition of the folder card followed has them; then the changes waiting put into it: each
// row changed says its new value, and what it was beside it (`Moved`).
void PropertiesCard::make_sheet() {
    const FolderCard* from = source();
    const Recognition* known = from != nullptr ? from->recognition() : nullptr;
    std::vector<SheetSource> sources;

    if (entries_.size() != 1 || !item_) printable_.reset();

    for (std::size_t at = 0; at < entries_.size(); ++at) {
        SheetSource one{entries_[at], at < described_.size() && described_[at] ? &*described_[at] : nullptr, nullptr, {}, {}};

        one.checked = at < checked_.size() && checked_[at] ? &*checked_[at] : nullptr;
        one.checking = checking_;
        one.beside = at < beside_.size() ? &beside_[at] : nullptr;
        one.compared = compared_;
        one.others_open = others_open_;
        one.album_whole = album_whole_;
        one.brainz = at < brainz_.size() && brainz_[at].state != Brainz::State::none ? &brainz_[at] : nullptr;
        one.binned = at < binned_.size() && binned_[at] ? &*binned_[at] : nullptr;

        if (entries_.size() == 1 && item_) {
            const Recognized* seen = known != nullptr && known->folder().same(item_->where.parent()) ? known->of(item_->where.name()) : nullptr;

            one.item = &*item_;
            one.identities = item_identities(*item_, known);
            one.imdb_rating = imdb_rating_;
            one.standing = item_standing(*item_, known);
            one.placed = item_placed(*item_, known);
            one.telecasts = &telecasts_;
            one.open_seasons = &open_seasons_;
            one.best = one.placed && item_->kind != NfoKind::episode ? best_ : std::nullopt;

            if (seen != nullptr) {
                one.sign = std::string{standing_sign(seen->standing)};
                one.twin = seen->twin;
                one.printed = seen->printed;
            }

            if (seen != nullptr && known->library().holding == Holding::films && seen->episodes == 0 && !seen->now.empty() && video(seen->now)) {
                const Printed* kept = known->prints() != nullptr ? known->prints()->at(seen->now) : nullptr;

                printable_ = {known->root(), seen->now};
                kept_print_ = kept != nullptr ? std::optional<Print>{kept->print} : std::nullopt;
            }

            if (printable_) {
                one.printable = true;
                one.print = counted_ && counted_->place == printable_->second ? &counted_->print : kept_print_ ? &*kept_print_ : nullptr;
                one.printing = printing_;
            }
        }

        sources.push_back(std::move(one));
    }

    base_ = comparing() ? comparison_of(sources[0], sources[1], same_bytes_) : sheet_of(sources);

    // What lies in the system's trash is only read: it changes once it is given back.
    if (std::any_of(sources.begin(), sources.end(), [](const SheetSource& one) { return one.binned != nullptr; })) base_ = frozen(std::move(base_));
    sheet_ = base_;
    changed_.clear();

    for (const Change& change : pending_) {
        SheetRow* row = row_at(sheet_, change.key);

        if (row == nullptr) continue;

        changed_.insert(change.key);

        if (row->values.empty()) {
            if (std::none_of(entries_.begin(), entries_.end(), [&change](const tal::fs::Entry& one) { return touches(change, one.where); })) continue;

            row->aside = said::sheet::was(row->value.empty() ? std::string{"—"} : row->value);
            row->value = shown_value(*row, change.raw);
            row->raw = change.raw;

            continue;
        }

        const SheetRow* was = row_in(base_, change.key);
        std::size_t touched = 0;

        for (std::size_t at = 0; at < entries_.size() && at < row->values.size(); ++at)
            if (touches(change, entries_[at].where)) {
                row->values[at] = change.raw;
                ++touched;
            }

        std::vector<std::string> shown;

        for (const std::string& raw : row->values) shown.push_back(shown_value(*row, raw));

        const bool alike = std::all_of(row->values.begin(), row->values.end(), [row](const std::string& one) { return one == row->values.front(); });

        row->value = alike ? shown.front() : differing(shown);
        row->raw = alike ? row->values.front() : std::string{};
        row->aside = said::sheet::was(was != nullptr && !was->value.empty() ? was->value : std::string{"—"}) + " · " + said::sheet::changes(touched, std::to_string(touched));
    }

    if (!pending_.empty()) {
        const std::size_t many = pending_.size();

        sheet_.head.standing = said::sheet::waiting(many, std::to_string(many));
    }

    Moved made;

    tell(made);
}

// The lines of the table of a view. With nothing narrowing the sheet, the groups of the section
// shown, each under its title; narrowed, the groups of every section with rows in sight, each
// titled "Section › Group", and last the groups folded for having none. A row shows at its left its
// state (a bar in the colour of the part "state-…") or • when it is picked for copying, its name,
// its value (with its hedge in the part "hint") with a sign after it (the kind of change it takes,
// ✎ ⇄ ▾ # ◷, in the part "sign"; or its state, ● waiting, the frame of the spinner being saved, ✓
// saved, ⊘ locked, in the part of the state, as is the whole value) and its aside, with where the
// filter found its terms; a value still worked out has the frame of the spinner before it (with how
// far, when known), the value "—" not shown while it waits for the first frame; a line says so when
// nothing fits the filter. Under the row being changed come the lines that help: a note (the part
// "hint", or "warn" for why a value is refused) and the choices of a list, the one chosen in the
// part "own". In a comparison the aside is the value of B, as plain as that of A, and ▲ after a
// value (in the part "ok") marks the better side.
class PropertiesView::Rows : public tal::Model {
public:
    enum class Kind { group, row, folded, nothing, note, choice };

    struct Line {
        Kind kind = Kind::row;
        std::size_t section = 0;
        std::string text;
        SievedRow row;
        RowState state = RowState::read;
        bool picked = false;
        bool lit = false;
        std::string raw{};
    };

    // Shows what of `sheet` is in sight: when `narrowed`, every section; else the section numbered
    // `section`; each row in its state and picked as `card` has it, of a comparison when it
    // compares.
    void set(const SievedSheet& sheet, bool narrowed, std::size_t section, const PropertiesCard& card) {
        base_.clear();
        comparing_ = card.comparing();

        std::string folded;

        for (std::size_t at = 0; at < sheet.sections.size(); ++at) {
            if (!narrowed && at != section) continue;

            const SievedSection& one = sheet.sections[at];

            for (const SievedGroup& group : one.groups) {
                base_.push_back(Line{Kind::group, at, narrowed ? one.name + " › " + group.title : group.title, {}});

                for (const SievedRow& row : group.rows) base_.push_back(Line{Kind::row, at, {}, row, card.state_of(row.row), card.picked().contains(row.row.key)});
            }

            if (!narrowed) continue;

            for (const FoldedGroup& gone : one.folded)
                folded += (folded.empty() ? "" : ", ") + said::sheet::folded_group(gone.title, std::to_string(gone.total));
        }

        if (narrowed && base_.empty()) base_.push_back(Line{Kind::nothing, 0, said::sheet::nothing(), {}});
        else if (narrowed && !folded.empty()) base_.push_back(Line{Kind::folded, 0, said::sheet::folded(folded), {}});

        lines_ = base_;
        tell(tal::Changes{tal::Changes::Kind::reset});
    }

    // Puts the lines `aids` under the line `under` (in place of those there were), or takes them
    // away without `under`.
    void set_aids(std::optional<std::size_t> under, std::vector<Line> aids = {}) {
        lines_ = base_;

        if (under && *under < lines_.size()) lines_.insert(lines_.begin() + static_cast<std::ptrdiff_t>(*under + 1), aids.begin(), aids.end());

        tell(tal::Changes{tal::Changes::Kind::reset});
    }

    // The line `row`, or none past the end.
    [[nodiscard]] const Line* at(std::size_t row) const { return row < lines_.size() ? &lines_[row] : nullptr; }

    // The spinner shows `frame` now.
    void show_frame(std::string_view frame) {
        frame_ = frame;
        tell(tal::Changes{tal::Changes::Kind::changed, 0, lines_.size()});
    }

    // The first line of the section `section`, or none when it has none in sight.
    [[nodiscard]] std::optional<std::size_t> first_of(std::size_t section) const {
        for (std::size_t row = 0; row < lines_.size(); ++row)
            if ((lines_[row].kind == Kind::group || lines_[row].kind == Kind::row) && lines_[row].section == section) return row;

        return std::nullopt;
    }

    // The line of the row of `key`, or none.
    [[nodiscard]] std::optional<std::size_t> row_of(const std::string& key) const {
        for (std::size_t row = 0; row < lines_.size(); ++row)
            if (lines_[row].kind == Kind::row && lines_[row].row.row.key == key) return row;

        return std::nullopt;
    }

    [[nodiscard]] std::size_t rows() const override { return lines_.size(); }

    // The text of the line `row` in the column `column`.
    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override {
        const Line* one = at(row);

        if (one == nullptr) return {};

        switch (one->kind) {
            case Kind::group: return column == 0 ? tal::Entry{one->text, "group", {}, tal::Elide::end, true} : tal::Entry{};
            case Kind::folded:
            case Kind::nothing: return column == 0 ? tal::Entry{one->text, "hint", {}, tal::Elide::end, true} : tal::Entry{};
            case Kind::note: return column == 0 ? tal::Entry{"  " + one->text, one->lit ? "warn" : "hint", {}, tal::Elide::end, true} : tal::Entry{};
            case Kind::choice: return column == 0 ? tal::Entry{(one->lit ? "  › " : "    ") + one->text, one->lit ? "own" : "hint", {}, tal::Elide::end, true} : tal::Entry{};
            case Kind::row: break;
        }

        const SievedRow& shown = one->row;
        const std::string part = state_part(one->state);

        switch (column) {
            case 0: return one->picked ? tal::Entry{"•", "own", {}, tal::Elide::none, false} : tal::Entry{part.empty() ? " " : "▎", part, {}, tal::Elide::none, false};
            case 1: return tal::Entry{shown.row.label, "hint", shown.label_marks, tal::Elide::end, false};
            case 2: {
                const std::string_view sign = one->state == RowState::saving ? std::string_view{frame_} : state_sign(one->state, shown.row.kind);
                std::string text = shown.row.value.empty() ? std::string{"—"} : shown.row.value;
                std::vector<tal::Mark> marks = shown.row.value.empty() ? std::vector<tal::Mark>{} : shown.value_marks;

                if (shown.row.loading) {
                    const std::string before = frame_.empty() || shown.row.value.empty() ? frame_ : frame_ + " ";

                    text = before + shown.row.value;

                    for (tal::Mark& mark : marks) {
                        mark.from += before.size();
                        mark.upto += before.size();
                    }
                }

                if (!shown.row.value.empty() && !shown.row.hedge.empty()) {
                    marks.push_back(tal::Mark{text.size() + 1, text.size() + 1 + shown.row.hedge.size(), "hint", {}});
                    text += " " + shown.row.hedge;
                }

                if (!sign.empty()) {
                    marks.push_back(tal::Mark{text.size() + 1, text.size() + 1 + sign.size(), part.empty() ? std::string{"sign"} : part, {}});
                    text += " " + std::string{sign};
                }

                if (comparing_ && shown.row.better > 0) mark_better(text, marks);

                return tal::Entry{std::move(text), one->state == RowState::read || one->state == RowState::editable ? std::string{} : part, std::move(marks), tal::Elide::end, false};
            }
            default: {
                if (!comparing_) return tal::Entry{shown.row.aside, "hint", shown.aside_marks, tal::Elide::end, false};

                std::string text = shown.row.aside;
                std::vector<tal::Mark> marks = shown.aside_marks;

                if (shown.row.better < 0) mark_better(text, marks);

                return tal::Entry{std::move(text), {}, std::move(marks), tal::Elide::end, false};
            }
        }
    }

    // The value `text` of the better side of a comparison: ▲ after it, in the part "ok", among
    // `marks`.
    static void mark_better(std::string& text, std::vector<tal::Mark>& marks) {
        marks.push_back(tal::Mark{text.size() + 1, text.size() + 1 + std::string_view{"▲"}.size(), "ok", {}});
        text += " ▲";
    }

    // The part of a row in the state `one`; none for one read or to be changed.
    [[nodiscard]] static std::string state_part(RowState one) {
        switch (one) {
            case RowState::changed: return "changed";
            case RowState::saving: return "saving";
            case RowState::saved: return "saved";
            case RowState::locked: return "locked";
            case RowState::read:
            case RowState::editable: break;
        }

        return {};
    }

    // The sign after the value of a row in the state `one` of the kind `kind`: its state where it
    // has one, else the kind of change it takes.
    [[nodiscard]] static std::string_view state_sign(RowState one, RowKind kind) {
        switch (one) {
            case RowState::changed: return "●";
            case RowState::saving: return {};
            case RowState::saved: return "✓";
            case RowState::locked: return "⊘";
            case RowState::read:
            case RowState::editable: break;
        }

        switch (kind) {
            case RowKind::text: return "✎";
            case RowKind::flag: return "⇄";
            case RowKind::choice: return "▾";
            case RowKind::number: return "#";
            case RowKind::date: return "◷";
            case RowKind::read:
            case RowKind::action: break;
        }

        return {};
    }

private:
    std::vector<Line> base_;
    std::vector<Line> lines_;
    bool comparing_ = false;
    std::string frame_;
};

// The list of the sections of a view: each by its name, with how many rows it has (how many of
// them are in sight, while something narrows them); a section where something is still worked out
// with the frame of the spinner after its name, and while sections are still read a last line with
// the frame alone.
class PropertiesView::Parts : public tal::Model {
public:
    // Lists the sections of `sheet`; `narrowed` when a filter or a switch narrows it; `busy` which
    // of them are worked out; `reading` while more are read.
    void set(const SievedSheet& sheet, bool narrowed, std::vector<bool> busy, bool reading) {
        sections_ = sheet.sections;
        narrowed_ = narrowed;
        busy_ = std::move(busy);
        reading_ = reading;
        tell(tal::Changes{tal::Changes::Kind::reset});
    }

    // The spinner shows `frame` now.
    void show_frame(std::string_view frame) {
        frame_ = frame;
        tell(tal::Changes{tal::Changes::Kind::changed, 0, rows()});
    }

    [[nodiscard]] std::size_t rows() const override { return sections_.size() + (reading_ ? 1 : 0); }

    // The name of the section `row` (with the frame when it is worked out), or how many of its rows
    // are in sight; the frame alone past the sections.
    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override {
        if (row >= sections_.size()) return column == 0 && row < rows() ? tal::Entry{frame_, "hint", {}, tal::Elide::none, false} : tal::Entry{};

        const SievedSection& one = sections_[row];

        if (column == 0) {
            const bool busy = row < busy_.size() && busy_[row] && !frame_.empty();

            return tal::Entry{busy ? one.name + " " + frame_ : one.name, narrowed_ && one.hits == 0 ? "hint" : std::string{}, {}, tal::Elide::end, false};
        }

        return tal::Entry{narrowed_ ? std::to_string(one.hits) + "/" + std::to_string(one.total) : std::to_string(one.total), "hint", {}, tal::Elide::none, false};
    }

private:
    std::vector<SievedSection> sections_;
    bool narrowed_ = false;
    std::vector<bool> busy_;
    bool reading_ = false;
    std::string frame_;
};

// The actions of a card under the list of its sections, each by its sign and name, with its key at
// the right; only those that make sense for what the card shows.
class PropertiesView::Acts : public tal::Model {
public:
    enum class What { check, mediainfo, brainz, both };

    struct Act {
        What what;
        std::string text;
        std::string key;

        friend bool operator==(const Act&, const Act&) = default;
    };

    // Lists `acts`; the table is told only when they are others.
    void set(std::vector<Act> acts) {
        if (acts == acts_) return;

        acts_ = std::move(acts);
        tell(tal::Changes{tal::Changes::Kind::reset});
    }

    // The action `row`, or none past the end.
    [[nodiscard]] const Act* at(std::size_t row) const { return row < acts_.size() ? &acts_[row] : nullptr; }

    [[nodiscard]] std::size_t rows() const override { return acts_.size(); }

    // The sign and name of the action `row`, or its key.
    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override {
        if (row >= acts_.size()) return {};

        return column == 0 ? tal::Entry{acts_[row].text, {}, {}, tal::Elide::end, false} : tal::Entry{acts_[row].key, "hint", {}, tal::Elide::none, false};
    }

private:
    std::vector<Act> acts_;
};

// A table as high as it has lines: the list of the sections and the actions under it.
class PropertiesView::Fitted : public tal::Table {
public:
    // The table of `model` in the columns `headings`, laid out again whenever its lines come or go.
    Fitted(std::shared_ptr<tal::Model> model, std::vector<tal::Heading> headings) : tal::Table(std::move(model), std::move(headings)) {
        told_ = this->model().on<tal::Changes>([this](tal::Changes& what) {
            if (what.kind != tal::Changes::Kind::changed) relayout();
        });
    }

protected:
    // A line for each of its lines.
    [[nodiscard]] tal::Size measure(tal::Limits room) const override { return tal::Size{room.least.wide, static_cast<int>(model().rows())}; }

private:
    tal::Hook told_;
};

// The table of the rows of a view: a table whose field of changing, while there is one, stands
// over the value and the aside of the row changed.
class PropertiesView::Sheet : public tal::Table {
public:
    // The columns of the rows (`plain`).
    explicit Sheet(std::shared_ptr<Rows> rows) : tal::Table(std::move(rows), plain()) {}

    // The columns of the rows of a card: the state, the name, the value, the aside.
    [[nodiscard]] static std::vector<tal::Heading> plain() {
        return {{std::string{}, tal::Share{0, state_wide}, tal::Edge::start},
                {std::string{}, tal::Share{0, label_wide}, tal::Edge::start},
                {std::string{}, tal::Share{4, 14}, tal::Edge::start},
                {std::string{}, tal::Share{2, 8, 1}, tal::Edge::start}};
    }

    // The columns of a comparison: the state, the name, A and B as wide as each other, headed by
    // `one` and `other`.
    [[nodiscard]] static std::vector<tal::Heading> paired(std::string one, std::string other) {
        return {{std::string{}, tal::Share{0, state_wide}, tal::Edge::start},
                {std::string{}, tal::Share{0, label_wide}, tal::Edge::start},
                {std::move(one), tal::Share{3, 12}, tal::Edge::start},
                {std::move(other), tal::Share{3, 12}, tal::Edge::start}};
    }

    // The row whose value the field covers, or none.
    std::optional<std::size_t> covered;

    // Whether the field takes the focus once it is laid out.
    bool focusing = false;

protected:
    // The rows, then the field over the value of the row covered, while that row is seen; a field
    // whose row is not seen gets no room.
    void arrange(tal::Area inside) override {
        tal::Table::arrange(inside);

        for (tal::Node& one : children()) {
            const bool seen = covered && *covered >= top() && *covered < top() + window();
            const int x = state_wide + label_wide + 2;
            const int wide = inside.size.wide - x;

            if (!seen || wide <= 0) {
                one.place(tal::Area{inside.at, {0, 0}});

                continue;
            }

            one.place(tal::Area{{inside.at.x + x, inside.at.y + static_cast<int>(*covered - top())}, {wide, 1}});
        }
    }

private:
    static constexpr int state_wide = 1;
    static constexpr int label_wide = 18;
};

// A view of a card of properties, in the class "properties-view", as the design of the card lays it
// out. The head: the poster of an item; the title (class "title") with the line after it; the chips
// of what the entries are (`ChipFlow`); the state, ✓ in the part "ok" (or how many changes wait).
// The line of the filter (class "filter"): its name, the field with a hint, the switches with their
// words, at the right what is in sight. Under it the sections at the left (a table of the class
// "parts", with the actions of the card under it, `Acts`) and at the right the rows (`Rows`): of
// the section chosen, or of every section while a filter or a switch narrows them. A line at the
// bottom (class "bar", with the state of the row under the cursor as a class of its own) says what
// the keys do there, with the primary button "Save" (class "save" too) at its right while changes
// wait. What is still worked out turns a spinner (`spin`).
//
// A letter typed in the field narrows the rows at once; Enter or Tab goes to the rows, ↑ and ↓ move
// their cursor, Esc clears the filter (in an empty field, goes to the rows). In the rows: Enter or
// F2 changes the row (`enter`); Space picks it for copying (Ctrl+C copies, `copied`); Ctrl+S
// saves what waits, Ctrl+Z takes back the last change waiting (with none, the journal undoes), Esc
// throws away what waits (with nothing waiting, clears the filter, and with none asks to go back to
// the list followed); a digit rates a photo, ← and → turn it or close and open a season, P asks for
// posters; Tab and Shift+Tab go from section to section. In a comparison of two files ← and →
// choose the side, A or B, Enter shows the card of its file and Del sends it to the trash. A click
// on a switch turns it, on a section shows it, on an action does it (as Enter there does).
PropertiesView::PropertiesView(std::shared_ptr<PropertiesCard> card)
    : View(card), rows_(std::make_shared<Rows>()), parts_(std::make_shared<Parts>()), acts_(std::make_shared<Acts>()) {
    add_class("properties-view");

    tal::Column& column = children().add<tal::Column>();

    column.set_share(tal::Share{1, 0});

    tal::Row& head = column.children().add<tal::Row>(1);

    poster_ = &head.children().add<HeadPicture>();
    head_ = &head.children().add<tal::Column>();
    head_->set_share(tal::Share{1, 10});

    tal::Row& named_row = head_->children().add<tal::Row>(1);

    title_ = &named_row.children().add<tal::Label>();
    title_->add_class("title");
    line_ = &named_row.children().add<tal::Label>();
    line_->add_class("hint");
    line_->elide = tal::Elide::end;
    line_->set_share(tal::Share{1, 0});
    chips_ = &head_->children().add<ChipFlow>();
    standing_ = &head_->children().add<tal::Label>();
    standing_->add_class("hint");
    standing_->wrap = true;

    tal::Row& filter = column.children().add<tal::Row>(1);

    filter.add_class("filter");
    (void)filter.children().add<tal::Label>(said::sheet::filter());
    field_ = &filter.children().add<tal::Field>(card->filter().text());
    field_->hint = said::sheet::filter_hint();
    field_->set_share(tal::Share{1, 16});

    const std::array<std::string, 5> texts = switch_texts();

    for (std::size_t which = 0; which < texts.size(); ++which) {
        FilterSwitch& made = filter.children().add<FilterSwitch>(texts[which]);

        made.set_share(tal::Share{0, 0, static_cast<int>(which + 1)});
        switches_.push_back(&made);
        hooks_.add(made.on<Switched>([this, which](Switched&) { turn_switch(which); }));
    }

    count_ = &filter.children().add<tal::Label>();
    count_->add_class("count");
    count_->justify = tal::Edge::end;
    count_->set_share(tal::Share{0, 0, 5});

    tal::Row& body = column.children().add<tal::Row>(1);

    body.set_share(tal::Share{1, 3});

    tal::Column& side = body.children().add<tal::Column>(1);

    side.set_share(tal::Share{1, 18, 1});
    const std::vector<tal::Heading> listed{{std::string{}, tal::Share{1, 10}, tal::Edge::start}, {std::string{}, tal::Share{0, 7}, tal::Edge::end}};

    sections_ = &side.children().add<Fitted>(parts_, listed);
    sections_->add_class("parts");
    sections_->heading = false;

    actions_ = &side.children().add<Fitted>(acts_, listed);
    actions_->add_class("acts");
    actions_->heading = false;
    side.children().add<tal::Label>().set_share(tal::Share{1, 0});
    table_ = &body.children().add<Sheet>(rows_);
    table_->heading = false;
    table_->set_share(tal::Share{6, 30});

    bottom_ = &column.children().add<tal::Row>(1);
    bar_ = &bottom_->children().add<tal::Label>(said::sheet::bar());
    bar_->add_class("bar");
    bar_->elide = tal::Elide::end;
    bar_->set_share(tal::Share{1, 0});
    save_ = std::make_shared<tal::Action>(said::sheet::save());
    save_button_ = &bottom_->children().add<tal::Button>(save_);
    save_button_->add_class("save");
    save_button_->primary = true;
    save_kept_ = bottom_->children().remove(*save_button_);
    whole_ = std::make_shared<tal::Action>(said::prints::count());
    whole_button_ = &bottom_->children().add<tal::Button>(whole_);
    whole_kept_ = bottom_->children().remove(*whole_button_);
    hooks_.add(save_->on<tal::Run>([this](tal::Run&) { properties().save(); }));
    hooks_.add(whole_->on<tal::Run>([this](tal::Run&) { properties().print_whole(); }));

    hooks_.add(card->on<Moved>([this](Moved&) { show_again(); }));
    hooks_.add(field_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(field_->text) && *field_->text != properties().filter().text()) properties().filter(PropertyFilter{*field_->text});
    }));
    hooks_.add(field_->on<tal::Arranged>([this](tal::Arranged&) {
        if (std::exchange(focusing_, false) && field_->focusable()) field_->focus();
    }));
    hooks_.add(field_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        const tal::Code code = what.key.mods() == tal::Mods{} ? what.key.code() : tal::Code::none;

        if (code == tal::Code::enter || code == tal::Code::tab) {
            what.take();
            table_->focus();
        } else if (code == tal::Code::escape) {
            what.take();

            if (field_->text->empty()) table_->focus();
            else field_->text = std::string{};
        } else if ((code == tal::Code::up || code == tal::Code::down) && rows_->rows() != 0) {
            what.take();
            table_->current = code == tal::Code::up ? (*table_->current == 0 ? 0 : *table_->current - 1) : std::min(*table_->current + 1, rows_->rows() - 1);
        }
    }));
    hooks_.add(table_->on<tal::KeyEvent>([this](tal::KeyEvent& what) { answer_key(what); }));
    hooks_.add(actions_->on<tal::Picked>([this](tal::Picked& what) {
        what.take();
        act(what.row, std::nullopt);
    }));
    hooks_.add(actions_->on<tal::MouseEvent>([this](tal::MouseEvent& what) {
        if (what.press != tal::Press::click || what.button != tal::MouseButton::left) return;

        const std::optional<tal::Spot> here = actions_->local(what.screen);

        if (!here || here->y < 0) return;

        what.take();
        act(actions_->top() + static_cast<std::size_t>(here->y), what.screen);
    }));
    hooks_.add(table_->on<tal::Picked>([this](tal::Picked& what) {
        what.take();

        if (editor_ == nullptr) enter();
    }));
    hooks_.add(table_->on<tal::Changed>([this](tal::Changed& what) {
        if (!what.of(table_->current)) return;

        if (editor_ != nullptr && table_->covered && *table_->current != *table_->covered) {
            const std::size_t to = *table_->current;
            const std::size_t from = *table_->covered;
            const Rows::Line* there = rows_->at(to);

            if (there == nullptr || there->kind != Rows::Kind::row) {
                table_->current = from;

                return;
            }

            const std::string key = there->row.row.key;

            if (!take_given()) {
                table_->current = from;

                return;
            }

            if (const std::optional<std::size_t> row = rows_->row_of(key)) table_->current = *row;
        }

        properties().calm();
        show_bar();
        show_acts();

        if (!narrowed()) return;

        if (const Rows::Line* one = rows_->at(*table_->current); one != nullptr && (one->kind == Rows::Kind::group || one->kind == Rows::Kind::row)) {
            reshowing_ = true;
            sections_->current = one->section;
            reshowing_ = false;
        }
    }));
    hooks_.add(sections_->on<tal::Picked>([this](tal::Picked& what) {
        what.take();
        reach(what.row, true);
    }));
    hooks_.add(sections_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(sections_->current) && !reshowing_) reach(*sections_->current, false);
    }));
    show_again();
}

// The card shown.
PropertiesCard& PropertiesView::properties() const { return static_cast<PropertiesCard&>(card()); }

// The focus goes to the field of changing while there is one, else to the rows.
void PropertiesView::focus_in() {
    if (editor_ == nullptr) table_->focus();
    else if (editor_->focusable()) editor_->focus();
    else table_->focusing = true;
}

// Ctrl+F: the focus goes to the field of the filter, once it is laid out.
void PropertiesView::focus_filter() {
    if (field_->focusable()) field_->focus();
    else focusing_ = true;
}

// The table of the rows.
tal::Table& PropertiesView::table() const { return *table_; }

// The list of the sections.
tal::Table& PropertiesView::sections() const { return *sections_; }

// The table of the actions under the sections.
tal::Table& PropertiesView::actions() const { return *actions_; }

// What is in sight, as the line of the filter says it at its right.
std::string PropertiesView::count() const { return *count_->text; }

// The lines of the head, in order: the title, the line after it, the chips (" │ " between them),
// the state.
std::vector<std::string> PropertiesView::head() const {
    std::string chips;

    for (const std::string& one : chips_->texts()) chips += (chips.empty() ? "" : " │ ") + one;

    return {*title_->text, *line_->text, chips, *standing_->text};
}

// The lines of the table, the columns of a row parted by " | " (the state left out).
std::vector<std::string> PropertiesView::lines() const {
    std::vector<std::string> made;

    for (std::size_t row = 0; row < rows_->rows(); ++row) {
        const Rows::Line* one = rows_->at(row);
        std::string line = rows_->entry(row, one->kind == Rows::Kind::row ? 1 : 0).text;

        if (one->kind == Rows::Kind::row)
            for (std::size_t column = 2; column < 4; ++column)
                if (const std::string text = rows_->entry(row, column).text; !text.empty()) line += " | " + text;

        made.push_back(std::move(line));
    }

    return made;
}

// The key of the row being changed, or nothing.
std::string PropertiesView::editing() const { return editor_ != nullptr ? key_ : std::string{}; }

// The note under the row being changed: why its value is refused, else how it goes; nothing
// without one.
std::string PropertiesView::note() const {
    if (editor_ == nullptr || !table_->covered) return {};

    const Rows::Line* one = rows_->at(*table_->covered + 1);

    return one != nullptr && one->kind == Rows::Kind::note ? one->text : std::string{};
}

// Puts the cursor on the row of `key`, its section shown when the sheet is not narrowed; nothing
// when the row is not in sight.
void PropertiesView::go_to(const std::string& key) {
    const SievedSheet sifted = properties().sifted();

    if (!narrowed())
        for (std::size_t at = 0; at < sifted.sections.size(); ++at)
            for (const SievedGroup& group : sifted.sections[at].groups)
                for (const SievedRow& one : group.rows)
                    if (one.row.key == key && at != section_) {
                        section_ = at;
                        show_again();
                    }

    if (const std::optional<std::size_t> row = rows_->row_of(key)) table_->current = *row;
}

// Whether a filter or a switch narrows the sheet.
bool PropertiesView::narrowed() const {
    const Sieving& how = properties().sieving();

    return !properties().filter().empty() || how.editable || how.changed || how.filled || how.differing;
}

// Ctrl+B: what MusicBrainz says for the row under the cursor, taken as changes that wait
// (`PropertiesCard::take_brainz`); whether there was any.
bool PropertiesView::take_brainz() {
    const SheetRow* row = row_under();

    return row != nullptr && properties().take_brainz(row->key);
}

// The row under the cursor, or none on another line.
const SheetRow* PropertiesView::row_under() const {
    const Rows::Line* one = rows_->at(*table_->current);

    return one != nullptr && one->kind == Rows::Kind::row ? &one->row.row : nullptr;
}

// Shows the card anew: the head (the poster when it changed), the field (when the card's filter is
// another), the switches lit as the card's are, what is in sight, the sections and the rows; the
// cursor stays on the row it stood on when that is still in sight, else where it stood (on the
// first row of a group rather than on its title; at the top for two files compared anew, or once
// their first section is another, as when what they hold is read), and the list marks the section
// of that row. The section shown stays while the sheet has it. A change going on in a row stays
// when its row is still there and can change, else it is dropped. The actions under the sections
// are those that make sense now (`show_acts`), and while anything is worked out (the sheet read,
// a row loading or being saved, the head loading) the spinner turns (`spin`).
void PropertiesView::show_again() {
    reshowing_ = true;

    const PropertiesCard& card = properties();
    const PropertySheet& sheet = card.sheet();
    const SievedSheet sifted = card.sifted();
    const Sieving& how = card.sieving();
    const bool narrow = narrowed();
    std::vector<std::string> pair;

    if (card.comparing()) {
        for (const tal::fs::Entry& one : card.entries()) pair.push_back(one.where.text());

        pair.push_back(sheet.sections.empty() ? std::string{} : sheet.sections.front().id);
    }

    const bool anew = !pair.empty() && pair != paired_;

    paired_ = std::move(pair);

    if (anew) {
        section_ = 0;
        table_->current = 0;
    }

    const std::size_t at = editor_ != nullptr && table_->covered ? *table_->covered : *table_->current;
    const Rows::Line* before = rows_->at(at);
    const std::string key = editor_ != nullptr ? key_ : before != nullptr && before->kind == Rows::Kind::row && !anew ? before->row.row.key : std::string{};

    if (section_ >= sheet.sections.size()) section_ = 0;

    title_->text = sheet.head.title;
    line_->text = sheet.head.line;
    chips_->set(sheet.head.chips);
    show_standing(sheet.head.loading ? spinning_after(sheet.head.standing) : sheet.head.standing);

    if (*field_->text != card.filter().text()) field_->text = card.filter().text();

    const std::array<bool, 5> on{how.editable, how.changed, how.filled, how.differing, card.pinned()};

    for (std::size_t which = 0; which < switches_.size(); ++which) {
        if (on[which]) switches_[which]->add_class("on");
        else switches_[which]->drop_class("on");
    }

    if (narrow) {
        count_->text = said::sheet::shown(std::to_string(sifted.shown), std::to_string(sifted.total));
    } else if (section_ < sifted.sections.size()) {
        const SievedSection& one = sifted.sections[section_];

        count_->text = said::sheet::section(one.name) + " · " + said::sheet::parameters(one.total, std::to_string(one.total));
    } else {
        count_->text = std::string{};
    }

    std::vector<bool> busy;
    bool loading = card.reading() || sheet.head.loading;

    for (const SievedSection& one : sifted.sections) {
        bool working = false;

        for (const SheetSection& whole : sheet.sections)
            if (whole.id == one.id)
                for (const SheetGroup& group : whole.groups)
                    for (const SheetRow& row : group.rows)
                        if (row.loading || card.state_of(row) == RowState::saving) working = true;

        busy.push_back(working);
        loading = loading || working;
    }

    parts_->set(sifted, narrow, std::move(busy), card.reading());
    rows_->set(sifted, narrow, section_, card);
    set_columns();
    show_acts();
    spin(loading);

    if (rows_->rows() != 0) {
        const std::optional<std::size_t> kept = key.empty() ? std::nullopt : rows_->row_of(key);
        std::size_t row = kept.value_or(std::min(at, rows_->rows() - 1));
        const Rows::Line* now = rows_->at(row);

        if (now->kind == Rows::Kind::group && rows_->at(row + 1) != nullptr && rows_->at(row + 1)->kind == Rows::Kind::row) ++row;

        table_->current = row;
    }

    const Rows::Line* now = rows_->at(*table_->current);

    if (!narrow) sections_->current = section_;
    else if (now != nullptr && (now->kind == Rows::Kind::group || now->kind == Rows::Kind::row)) sections_->current = now->section;

    if (editor_ != nullptr) {
        const std::optional<std::size_t> row = rows_->row_of(key_);

        if (!row || card.state_of(rows_->at(*row)->row.row) == RowState::locked || card.state_of(rows_->at(*row)->row.row) == RowState::saving) {
            end_change();
        } else {
            table_->covered = *row;
            table_->current = *row;
            show_notes();
        }
    }

    reshowing_ = false;
    show_bar();
    poster_->vacant = cover_of(card);
    poster_->set_loading(card.poster_loading());

    if (card.pictured() == pictured_) return;

    pictured_ = card.pictured();

    if (card.poster_picture().empty()) poster_->clear();
    else poster_->hold(card.poster_picture());
}

// The texts of the actions in sight, each with its key.
std::vector<std::string> PropertiesView::acts() const {
    std::vector<std::string> made;

    for (std::size_t row = 0; row < acts_->rows(); ++row) made.push_back(acts_->at(row)->text + " " + acts_->at(row)->key);

    return made;
}

// The actions under the sections that make sense now: Check while files are shown and no check
// goes on; MediaInfo once what they hold is read; MusicBrainz when it says otherwise in the row
// under the cursor; both at once (or the comparison back) for two files without changes waiting.
// The list has no cursor of its own: an action is done by a click.
void PropertiesView::show_acts() {
    namespace acts = said::sheet::acts;
    const PropertiesCard& card = properties();
    const SheetRow* row = row_under();
    std::vector<Acts::Act> made;

    if (!card.checking() && std::any_of(card.entries().begin(), card.entries().end(), [](const tal::fs::Entry& one) { return !foldered(one); }))
        made.push_back(Acts::Act{Acts::What::check, acts::check(), acts::check_key()});

    if (!card.reading() && std::any_of(card.described().begin(), card.described().end(), [](const std::optional<tal::meta::Description>& one) { return one.has_value(); }))
        made.push_back(Acts::Act{Acts::What::mediainfo, acts::mediainfo(), acts::mediainfo_key()});

    if (row != nullptr && !card.brainz_changes(row->key).empty()) made.push_back(Acts::Act{Acts::What::brainz, acts::brainz(), acts::brainz_key()});

    if (card.comparable()) made.push_back(Acts::Act{Acts::What::both, card.comparing() ? acts::both() : acts::compared(), acts::both_key()});

    acts_->set(std::move(made));
    actions_->current = acts_->rows();
}

// The action of the line `row` done, a choice it asks for shown `at` that place (else in the
// middle); nothing past the actions.
void PropertiesView::act(std::size_t row, std::optional<tal::Spot> at) {
    const Acts::Act* one = acts_->at(row);

    if (one == nullptr) return;

    PropertiesCard& card = properties();

    switch (one->what) {
        case Acts::What::check: card.check(); break;
        case Acts::What::mediainfo: card.report(at); break;
        case Acts::What::brainz: (void)take_brainz(); break;
        case Acts::What::both: (void)card.toggle_comparison(); break;
    }
}

// The spinner while something is `loading`: its first frame after 150 ms (once the view is in a
// document), then a frame every tenth of a second (`turn_spinner`); when nothing loads, it stops
// and its frames go.
void PropertiesView::spin(bool loading) {
    if (loading) {
        if (spinner_.waiting()) return;

        spin_ = 0;

        if (tal::Document* in = document()) {
            spinner_ = in->after(150ms, [this](tal::Timer& again) {
                turn_spinner();
                again.restart(100ms);
            });
        }

        return;
    }

    if (!spinner_.waiting() && spin_ == 0) return;

    spinner_ = tal::Timer{};
    spin_ = 0;
    rows_->show_frame({});
    parts_->show_frame({});
}

// The next frame of the spinner in the rows, the sections and the head.
void PropertiesView::turn_spinner() {
    ++spin_;

    const std::string_view frame = spinner_frame(spin_ - 1);
    const PropertySheet& sheet = properties().sheet();

    rows_->show_frame(frame);
    parts_->show_frame(frame);

    if (sheet.head.loading) show_standing(spinning_after(sheet.head.standing));
}

// `text` with the frame of the spinner after it, once the spinner turns.
std::string PropertiesView::spinning_after(const std::string& text) const {
    if (spin_ == 0) return text;

    const std::string frame{spinner_frame(spin_ - 1)};

    return text.empty() ? frame : text + " " + frame;
}

// The columns of the rows as the card is: of a comparison, A and B headed by the names of their
// files, the side chosen with ▸ before it; else those of a card, without a heading.
void PropertiesView::set_columns() {
    const PropertiesCard& card = properties();

    if (!card.comparing()) {
        if (*table_->heading) {
            table_->heading = false;
            table_->columns = Sheet::plain();
        }

        return;
    }

    const auto headed = [&card](std::size_t side) {
        return (card.side() == side ? "▸ " : "  ") + said::sheet::compare::side(side == 0 ? "A" : "B", std::string{card.entries()[side].where.name()});
    };

    table_->heading = true;
    table_->columns = Sheet::paired(headed(0), headed(1));
}

// The state under the chips: `said`, each ✓ in it in the part "ok"; with nothing to say, no line at
// all (kept in `standing_kept_` meanwhile).
void PropertiesView::show_standing(const std::string& said) {
    standing_->text = said;
    standing_->marks = signed_marks(said, "✓", "ok");

    const bool in = standing_kept_ == nullptr;

    if (said.empty() == !in) return;

    if (said.empty()) standing_kept_ = head_->children().remove(*standing_);
    else (void)head_->children().add(std::exchange(standing_kept_, nullptr));
}

// The line at the bottom, in the colour of the state of the row under the cursor and saying what
// the keys do there: while a row changes, how (or why its value is refused); while the card saves;
// after a save that failed (or was refused before it began), why; after one that went, how many
// were saved; after the report was copied or saved, how that went; on a row locked, why; on
// another, how many changes wait; with none, in a comparison what its keys do, else what the signs
// mean. While changes wait (and no row changes), the button "Save" stands at its right, as Ctrl+S;
// while the film of an item has no print of all its bytes, the button "Count the whole" stands
// before it.
void PropertiesView::show_bar() {
    const PropertiesCard& card = properties();
    const SheetRow* row = row_under();
    const std::size_t waiting = card.pending().size();
    const std::string wait = waiting == 0 ? std::string{} : said::sheet::bars::waiting(waiting, std::to_string(waiting), std::to_string(card.files_pending()));
    std::string text;
    std::string state;

    if (editor_ != nullptr && !wrong_.empty()) {
        text = said::sheet::bars::wrong(wrong_);
        state = "wrong";
    } else if (editor_ != nullptr) {
        text = said::sheet::bars::editing(row != nullptr ? row->label : std::string{}) + (wait.empty() ? std::string{} : " · " + wait);
        state = "editing";
    } else if (card.saving()) {
        text = said::sheet::bars::saving();
        state = "saving";
    } else if (!card.trouble().empty()) {
        text = (card.refused() ? "✗ " + card.trouble() : said::sheet::bars::failed(card.trouble())) + (wait.empty() ? std::string{} : " · " + wait);
        state = "wrong";
    } else if (card.saved_count() > 0) {
        text = said::sheet::bars::saved(card.saved_count(), std::to_string(card.saved_count()));
        state = "saved";
    } else if (!card.reported().empty()) {
        text = card.reported();
        state = card.reported_good() ? "saved" : "wrong";
    } else if (row != nullptr && card.state_of(*row) == RowState::locked) {
        text = "⊘ " + card.locked_of(*row);
        state = "locked";
    } else if (!wait.empty()) {
        text = wait;
        state = "changed";
    } else if (card.comparing()) {
        text = said::sheet::bars::compare();
    } else {
        text = said::sheet::bar();
    }

    bar_->text = text;

    const bool saving = !card.pending().empty() && !card.saving() && editor_ == nullptr;

    if (saving == (save_kept_ != nullptr)) {
        if (saving) (void)bottom_->children().add(std::exchange(save_kept_, nullptr));
        else save_kept_ = bottom_->children().remove(*save_button_);
    }

    const bool counting = card.printable() && !card.printing() && !card.counted() && editor_ == nullptr;

    if (counting == (whole_kept_ != nullptr)) {
        if (counting) (void)bottom_->children().insert(1, std::exchange(whole_kept_, nullptr));
        else whole_kept_ = bottom_->children().remove(*whole_button_);
    }

    for (const std::string_view one : {"wrong", "editing", "saving", "saved", "locked", "changed"}) {
        if (one == state) bar_->add_class(std::string{one});
        else bar_->drop_class(std::string{one});
    }
}

// Turns the switch `which` (in the order of `switch_texts`).
void PropertiesView::turn_switch(std::size_t which) {
    PropertiesCard& card = properties();
    Sieving how = card.sieving();

    switch (which) {
        case 0: how.editable = !how.editable; break;
        case 1: how.changed = !how.changed; break;
        case 2: how.filled = !how.filled; break;
        case 3: how.differing = !how.differing; break;
        default: card.pin(!card.pinned()); return;
    }

    card.set_sieving(how);
}

// The next section (`forward`) or the one before: shown in place of the one shown, the cursor at
// its top; while the sheet is narrowed, the cursor goes to the first line of the next section in
// sight.
void PropertiesView::step_section(bool forward) {
    const std::size_t count = parts_->rows();

    if (count == 0) return;

    if (!narrowed()) {
        section_ = forward ? (section_ + 1) % count : (section_ + count - 1) % count;
        table_->current = 0;
        show_again();

        return;
    }

    const Rows::Line* now = rows_->at(*table_->current);
    const std::size_t from = now != nullptr && now->kind != Rows::Kind::nothing && now->kind != Rows::Kind::folded ? now->section : 0;

    for (std::size_t step = 1; step < count; ++step) {
        const std::size_t section = forward ? (from + step) % count : (from + count - step) % count;

        if (const std::optional<std::size_t> row = rows_->first_of(section)) {
            table_->current = *row;

            return;
        }
    }
}

// The section `section` shown, the cursor at its top (while the sheet is narrowed, the cursor at
// its first line, when it has any in sight); the focus goes to the rows when `focusing`.
void PropertiesView::reach(std::size_t section, bool focusing) {
    if (!narrowed()) {
        if (section != section_) {
            section_ = section;
            table_->current = 0;
            show_again();
        }
    } else if (const std::optional<std::size_t> row = rows_->first_of(section)) {
        table_->current = *row;
    }

    if (focusing) table_->focus();
}

// The keys of the rows (see the view).
void PropertiesView::answer_key(tal::KeyEvent& what) {
    if (editor_ != nullptr) return;

    PropertiesCard& card = properties();
    const SheetRow* row = row_under();
    const tal::Code code = what.key.code();
    const bool plain = what.key.mods() == tal::Mods{};
    const char32_t typed = plain ? what.key.letter() : 0;
    const bool ctrl = what.key.mods() == tal::Mods{.ctrl = true};

    if (code == tal::Code::tab && (plain || what.key.mods() == tal::Mods{.shift = true})) {
        what.take();
        step_section(plain);
    } else if (card.comparing() && plain && (code == tal::Code::left || code == tal::Code::right)) {
        what.take();
        card.choose(code == tal::Code::left ? 0 : 1);
    } else if (card.comparing() && plain && code == tal::Code::remove) {
        what.take();
        card.discard_side();
    } else if (plain && code == tal::Code::f2) {
        what.take();
        enter();
    } else if (ctrl && what.key.letter() == U's') {
        what.take();
        card.save();
    } else if (ctrl && what.key.letter() == U'z' && !card.pending().empty()) {
        what.take();
        (void)card.take_back();
    } else if (plain && code == tal::Code::escape) {
        what.take();

        if (!card.pending().empty()) card.discard();
        else if (!card.filter().empty()) card.filter(PropertyFilter{});
        else card.back();
    } else if (plain && typed == U' ') {
        what.take();

        if (row != nullptr) card.pick(row->key);
    } else if (row != nullptr && row->key.starts_with("season.") && (code == tal::Code::left || code == tal::Code::right) && plain) {
        what.take();

        if (row->label.starts_with("▾") == (code == tal::Code::left)) card.toggle_season(std::stoi(row->raw));
    } else if (row != nullptr && row->key == "photo.rating" && typed >= U'0' && typed <= U'5') {
        what.take();
        (void)card.give(*row, std::string(1, static_cast<char>(typed)));
    } else if (row != nullptr && row->key == "photo.orientation" && plain && (code == tal::Code::left || code == tal::Code::right) && !row->raw.empty()) {
        what.take();

        const auto now = static_cast<std::uint8_t>(std::stoi(row->raw));

        (void)card.give(*row, std::to_string(turned(now, code == tal::Code::right)));
    }
}

// Enter or F2 on the row under the cursor: in a comparison, the card of the side chosen; else an
// action is taken (`act_on_cursor`); a flag turns at once; a value of several that differ and is
// each one's own opens the table of their values; any other value that changes opens its field
// (`edit`). A row locked does nothing (the bar says why).
void PropertiesView::enter() {
    if (properties().comparing()) {
        properties().show_side();

        return;
    }

    const SheetRow* row = row_under();

    if (row == nullptr || act_on_cursor(*row)) return;

    PropertiesCard& card = properties();

    if (card.state_of(*row) == RowState::read || card.state_of(*row) == RowState::locked || card.state_of(*row) == RowState::saving) return;

    if (row->kind == RowKind::flag) {
        const bool on = row->raw == "1" || (row->raw.empty() && !row->values.empty() && std::count(row->values.begin(), row->values.end(), "1") * 2 > static_cast<std::ptrdiff_t>(row->values.size()));

        (void)card.give(*row, on ? "0" : "1");

        return;
    }

    if (!row->values.empty() && row->own) {
        card.ask_values(row->key);

        return;
    }

    edit(*row);
}

// Enter on a row that does something other than change: a number opens the page of the item at its
// source, a file opens, the print of the whole film is counted, a season opens or closes, the other
// fields of the tags fold out or back, the mark of the best possible version goes on or off, the
// loudness measured goes into the tags (of the album too), a row of MusicBrainz opens its page;
// whether it was such.
bool PropertiesView::act_on_cursor(const SheetRow& row) {
    PropertiesCard& card = properties();

    if (row.kind != RowKind::action) return false;

    if (row.key.starts_with("identity.")) {
        const std::size_t colon = row.raw.find(':');
        const std::string kind = row.raw.substr(0, colon);
        const std::string id = colon == std::string::npos ? std::string{} : row.raw.substr(colon + 1);
        const bool series = card.item() && card.item()->kind == NfoKind::tvshow;
        std::string address;

        if (kind == "tmdb") address = std::string{"https://www.themoviedb.org/"} + (series ? "tv/" : "movie/") + id;
        else if (kind == "imdb") address = "https://www.imdb.com/title/" + id + "/";
        else if (kind == "wikidata") address = "https://www.wikidata.org/wiki/" + id;
        else if (kind == "tvmaze") address = "https://www.tvmaze.com/shows/" + id;
        else if (kind == "anilist") address = "https://anilist.co/anime/" + id;

        if (tal::Document* in = document(); in != nullptr && !address.empty()) in->follow(address);
    } else if (row.key.starts_with("files.")) {
        card.open(row.raw);
    } else if (row.key == "print.whole") {
        card.print_whole();
    } else if (row.key.starts_with("season.")) {
        card.toggle_season(std::stoi(row.raw));
    } else if (row.key == "tags.others") {
        card.toggle_others();
    } else if (row.key == "review.best") {
        card.toggle_best();
    } else if (row.key == "loud.measured" || row.key == "loud.album") {
        (void)card.take_measured(row.key == "loud.album");
    } else if (row.key.starts_with("mb.") && !row.raw.empty()) {
        if (tal::Document* in = document()) in->follow(row.raw);
    }

    return true;
}

// Changes `row` in its row: a field over its value with the value as it is edited (empty for
// several that differ), the cursor before the extension of a name; under the row the note of how it
// goes, or the choices of a list.
void PropertiesView::edit(const SheetRow& row) {
    if (editor_ != nullptr) end_change();

    const std::optional<std::size_t> line = rows_->row_of(row.key);

    if (!line) return;

    key_ = row.key;
    first_ = row.raw;
    wrong_.clear();
    chosen_ = 0;
    table_->current = *line;
    table_->covered = *line;
    editor_ = &table_->children().add<tal::Field>(row.kind == RowKind::choice ? std::string{} : row.raw);
    editor_->set_share(tal::Share{1, 1});
    editor_->add_class("editing");
    add_class("editing");

    const std::string& shown = *editor_->text;
    const std::size_t dot = row.key == "file.name" && !properties().entries().empty() && properties().entries().front().type != tal::fs::Type::folder ? shown.rfind('.') : std::string::npos;

    editor_->cursor = dot != std::string::npos && dot > 0 ? dot : shown.size();
    editing_.add(editor_->on<tal::KeyEvent>([this](tal::KeyEvent& what) { answer_field_key(what); }));
    editing_.add(editor_->on<tal::Arranged>([this](tal::Arranged&) {
        if (editor_ == nullptr || !table_->focusing || !editor_->focusable()) return;

        table_->focusing = false;
        editor_->focus();
    }));
    editing_.add(editor_->on<tal::Changed>([this](tal::Changed& what) {
        if (editor_ == nullptr || !what.of(editor_->text)) return;

        wrong_.clear();
        editor_->drop_class("wrong");
        chosen_ = 0;
        show_notes();
        show_bar();
    }));
    table_->focusing = true;
    show_notes();
    show_bar();
}

// The lines under the row being changed: the choices of a list that the letters typed name (some
// of them, the one chosen lit), else why the value is refused, else how the value goes (the rights
// with their letters, a moment with how it is written).
void PropertiesView::show_notes() {
    if (editor_ == nullptr || !table_->covered) return;

    const Rows::Line* line = rows_->at(*table_->covered);

    if (line == nullptr || line->kind != Rows::Kind::row) return;

    const SheetRow& row = line->row.row;
    std::vector<Rows::Line> aids;

    if (!wrong_.empty()) aids.push_back(Rows::Line{Rows::Kind::note, line->section, "✗ " + wrong_, {}, RowState::read, false, true});

    if (row.kind == RowKind::choice) {
        std::vector<SheetChoice> choices;

        if (row.key.ends_with(".language")) {
            for (const LanguageName* one : languages_matching(*editor_->text)) choices.push_back(SheetChoice{one->code, language_named(one->code)});
        } else {
            const std::string typed = tal::text::folded(*editor_->text);

            for (const SheetChoice& one : row.choices)
                if (typed.empty() || tal::text::folded(one.said).find(typed) != std::string::npos || one.raw == *editor_->text) choices.push_back(one);
        }

        if (chosen_ >= choices.size()) chosen_ = choices.empty() ? 0 : choices.size() - 1;

        const std::size_t from = chosen_ >= most_choices ? chosen_ - most_choices + 1 : 0;

        for (std::size_t at = from; at < choices.size() && at < from + most_choices; ++at)
            aids.push_back(Rows::Line{Rows::Kind::choice, line->section, choices[at].said, {}, RowState::read, false, at == chosen_, choices[at].raw});

        if (choices.empty()) aids.push_back(Rows::Line{Rows::Kind::note, line->section, said::sheet::notes::no_choice(), {}, RowState::read, false, false});
        else aids.push_back(Rows::Line{Rows::Kind::note, line->section, said::sheet::notes::choice(std::to_string(choices.size())), {}, RowState::read, false, false});
    } else if (wrong_.empty()) {
        std::string how = said::sheet::notes::text();

        if (row.key == "file.rights") {
            unsigned rights = 0;
            const std::string& typed = *editor_->text;

            (void)std::from_chars(typed.data(), typed.data() + typed.size(), rights, 8);
            how = said::sheet::notes::rights(rights_text(static_cast<std::uint16_t>(rights & 0777U)));
        } else if (row.kind == RowKind::date) {
            how = said::sheet::notes::date();
        } else if (row.kind == RowKind::number) {
            how = said::sheet::notes::number();
        }

        if (!row.values.empty()) how += " · " + said::sheet::notes::all(std::to_string(row.values.size()));

        aids.push_back(Rows::Line{Rows::Kind::note, line->section, how, {}, RowState::read, false, false});
    }

    rows_->set_aids(table_->covered, std::move(aids));
}

// The keys of the field of changing: Enter takes the value (a choice, the one chosen), Esc leaves
// the row as it was, Tab takes it and changes the next row that changes; ↑ and ↓ move the choice of
// a list, step the part of a moment under the cursor, or take the value and go on; Ctrl+N writes
// now into a moment.
void PropertiesView::answer_field_key(tal::KeyEvent& what) {
    if (editor_ == nullptr) return;

    const tal::Code code = what.key.code();
    const bool plain = what.key.mods() == tal::Mods{};
    const Rows::Line* line = table_->covered ? rows_->at(*table_->covered) : nullptr;
    const SheetRow* row = line != nullptr && line->kind == Rows::Kind::row ? &line->row.row : nullptr;

    if (row == nullptr) return;

    if (plain && code == tal::Code::enter) {
        what.take();
        (void)take_given();

        return;
    }

    if (plain && code == tal::Code::escape) {
        what.take();
        end_change();

        return;
    }

    if (plain && code == tal::Code::tab) {
        what.take();

        const std::string from = key_;

        if (!take_given()) return;

        if (const std::optional<std::size_t> at = rows_->row_of(from))
            for (std::size_t next = *at + 1; next < rows_->rows(); ++next)
                if (const Rows::Line* one = rows_->at(next); one != nullptr && one->kind == Rows::Kind::row && properties().state_of(one->row.row) == RowState::editable &&
                                                           (one->row.row.kind == RowKind::text || one->row.row.kind == RowKind::number || one->row.row.kind == RowKind::date || one->row.row.kind == RowKind::choice)) {
                    table_->current = next;
                    edit(one->row.row);

                    return;
                }

        return;
    }

    if (row->kind == RowKind::choice && plain && (code == tal::Code::up || code == tal::Code::down)) {
        what.take();

        if (code == tal::Code::up && chosen_ > 0) --chosen_;
        else if (code == tal::Code::down) ++chosen_;

        show_notes();

        return;
    }

    if (row->kind == RowKind::date && plain && (code == tal::Code::up || code == tal::Code::down)) {
        what.take();
        step_date(code == tal::Code::up);

        return;
    }

    if (plain && (code == tal::Code::up || code == tal::Code::down)) {
        what.take();

        const std::size_t from = *table_->covered;

        if (!take_given()) return;

        if (code == tal::Code::up && from > 0) table_->current = from - 1;
        else if (code == tal::Code::down && from + 1 < rows_->rows()) table_->current = from + 1;

        return;
    }

    if (row->kind == RowKind::date && what.key == tal::Key{U'n', tal::Mods{.ctrl = true}}) {
        what.take();
        editor_->text = tal::text::date(std::chrono::system_clock::now(), tal::text::Style::stamp);
        editor_->cursor = editor_->text->size();
    }
}

// ↑ or ↓ in the field of a moment: the part of it under the cursor (the year, the month, the day,
// the hour, the minute, the second, in the order the language writes them) one more or one less,
// the rest following as the calendar goes; a text that is no moment stays.
void PropertiesView::step_date(bool up) {
    const std::string text = *editor_->text;
    const std::optional<std::chrono::system_clock::time_point> when = stamped(text);

    if (!when) return;

    std::vector<std::pair<std::size_t, std::size_t>> parts;

    for (std::size_t at = 0; at < text.size();) {
        if (text[at] < '0' || text[at] > '9') {
            ++at;

            continue;
        }

        const std::size_t from = at;

        while (at < text.size() && text[at] >= '0' && text[at] <= '9') ++at;

        parts.emplace_back(from, at);
    }

    const std::size_t cursor = std::min(*editor_->cursor, text.size());
    std::size_t which = parts.size();

    for (std::size_t at = 0; at < parts.size(); ++at)
        if (cursor >= parts[at].first && cursor <= parts[at].second) which = at;

    if (which == parts.size() || parts.size() < 3) return;

    const char separator = parts[0].second < text.size() ? text[parts[0].second] : '-';
    const std::array<int, 6> order = separator == '.' ? std::array<int, 6>{2, 1, 0, 3, 4, 5} : separator == '/' ? std::array<int, 6>{1, 2, 0, 3, 4, 5} : std::array<int, 6>{0, 1, 2, 3, 4, 5};
    const std::time_t moment = std::chrono::system_clock::to_time_t(*when);
    std::tm local{};

#ifdef _WIN32
    (void)localtime_s(&local, &moment);
#else
    (void)localtime_r(&moment, &local);
#endif

    const int step = up ? 1 : -1;

    switch (order[std::min<std::size_t>(which, 5)]) {
        case 0: local.tm_year += step; break;
        case 1: local.tm_mon += step; break;
        case 2: local.tm_mday += step; break;
        case 3: local.tm_hour += step; break;
        case 4: local.tm_min += step; break;
        default: local.tm_sec += step; break;
    }

    local.tm_isdst = -1;

    const std::time_t stepped = std::mktime(&local);

    if (stepped == static_cast<std::time_t>(-1)) return;

    editor_->text = tal::text::date(std::chrono::system_clock::from_time_t(stepped), tal::text::Style::stamp);
    editor_->cursor = std::min(cursor, editor_->text->size());
}

// Takes the value of the field of changing: a choice the one chosen, a value as it was nothing; any
// other given to the card (`PropertiesCard::give`), which may refuse it: then the field turns red
// with why under it and stays, and Enter does nothing until it changes. Whether the field went.
bool PropertiesView::take_given() {
    if (editor_ == nullptr || !table_->covered) return true;

    if (!wrong_.empty()) return false;

    const Rows::Line* line = rows_->at(*table_->covered);

    if (line == nullptr || line->kind != Rows::Kind::row) {
        end_change();

        return true;
    }

    const SheetRow row = line->row.row;
    std::string text = *editor_->text;

    if (row.kind == RowKind::choice) {
        const Rows::Line* chosen = nullptr;

        for (std::size_t at = *table_->covered + 1; const Rows::Line* one = rows_->at(at); ++at) {
            if (one->kind != Rows::Kind::choice && one->kind != Rows::Kind::note) break;

            if (one->kind == Rows::Kind::choice && one->lit) chosen = one;
        }

        if (chosen == nullptr) {
            end_change();

            return true;
        }

        text = chosen->raw;
    }

    if (text == first_ && row.values.empty()) {
        end_change();

        return true;
    }

    if (std::optional<std::string> why = properties().give(row, text)) {
        wrong_ = *why;
        editor_->add_class("wrong");
        show_notes();
        show_bar();

        return false;
    }

    end_change();

    return true;
}

// Ends the change in the row: the field and the lines under the row go, the focus back to the
// table. The field is kept until the next change ends, since this may run in a handler of its own
// events.
void PropertiesView::end_change() {
    if (editor_ == nullptr) return;

    editing_ = tal::Hooks{};

    tal::Field* going = editor_;

    editor_ = nullptr;
    wrong_.clear();
    key_.clear();
    drop_class("editing");
    table_->covered.reset();
    table_->focusing = false;
    rows_->set_aids(std::nullopt);
    gone_ = table_->children().remove(*going);
    table_->focus();
    show_bar();
}

// The rows of the table of values: each entry's name with its value.
class ValuesForm::Rows : public tal::Model {
public:
    // The entries `names` with their `values`.
    Rows(std::vector<std::string> names, std::vector<std::string> values) : names_(std::move(names)), values_(std::move(values)) {}

    // The values, in the order of the entries.
    [[nodiscard]] const std::vector<std::string>& values() const { return values_; }

    // Gives the entry `row` the value `value`.
    void set(std::size_t row, std::string value) {
        if (row >= values_.size()) return;

        values_[row] = std::move(value);
        tell(tal::Changes{tal::Changes::Kind::changed, row, 1});
    }

    // Numbers the entries in their order from 1, each "n/count".
    void number() {
        for (std::size_t at = 0; at < values_.size(); ++at) values_[at] = std::to_string(at + 1) + "/" + std::to_string(values_.size());

        tell(tal::Changes{tal::Changes::Kind::reset});
    }

    [[nodiscard]] std::size_t rows() const override { return names_.size(); }

    // The name of the entry `row`, or its value.
    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override {
        if (row >= names_.size()) return {};

        if (column == 0) return tal::Entry{names_[row], {}, {}, tal::Elide::middle, false};

        return tal::Entry{values_[row].empty() ? std::string{"—"} : values_[row], {}, {}, tal::Elide::end, false};
    }

private:
    std::vector<std::string> names_;
    std::vector<std::string> values_;
};

// The window of the values of a row of several entries, entry by entry (in the class "values"): a
// table of their names and values, a field that changes the value of the entry under the cursor of
// the table (Enter there takes it and goes to the next), a note; "Number from 1" (Alt+N) for the
// track numbers (`numbering`), each "n/count" in the order of the panel; "Take" (Ctrl+Enter) tells
// `ValuesGiven` with every value, which may be refused (`refuse`), the window staying open.
ValuesForm::ValuesForm(std::string label, std::vector<std::string> names, std::vector<std::string> values, bool numbering)
    : Form(said::sheet::values::title(label)), rows_(std::make_shared<Rows>(std::move(names), std::move(values))) {
    add_class("values");
    table_ = &body().children().add<tal::Table>(rows_, std::vector<tal::Heading>{{said::sheet::values::file(), tal::Share{1, 24}, tal::Edge::start}, {label, tal::Share{1, 20}, tal::Edge::start}});
    table_->set_share(tal::Share{1, 8});
    field_ = &body().children().add<tal::Row>().children().add<tal::Field>();
    field_->set_share(tal::Share{1, 40});
    note_ = &body().children().add<tal::Label>(said::sheet::values::note());
    note_->add_class("hint");
    note_->wrap = true;
    number_ = std::make_shared<tal::Action>(said::sheet::values::number(), std::nullopt, tal::Key{U'n', tal::Mods{.alt = true}});
    go_ = std::make_shared<tal::Action>(said::sheet::values::ok(), std::nullopt, tal::Key{tal::Code::enter, tal::Mods{.ctrl = true}});
    cancel_ = std::make_shared<tal::Action>(said::forms::cancel());

    if (numbering) answer(number_);

    answer(go_);
    answer(cancel_);
    take_cursor_value();

    heard_.add(table_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(table_->current)) take_cursor_value();
    }));
    heard_.add(field_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(field_->text) && !choosing_) rows_->set(*table_->current, *field_->text);
    }));
    heard_.add(field_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        const tal::Code code = what.key.mods() == tal::Mods{} ? what.key.code() : tal::Code::none;

        if (code == tal::Code::enter || code == tal::Code::down) {
            what.take();

            if (*table_->current + 1 < rows_->rows()) table_->current = *table_->current + 1;
        } else if (code == tal::Code::up) {
            what.take();

            if (*table_->current > 0) table_->current = *table_->current - 1;
        }
    }));
    heard_.add(number_->on<tal::Run>([this](tal::Run&) {
        rows_->number();
        take_cursor_value();
    }));
    heard_.add(go_->on<tal::Run>([this](tal::Run&) {
        ValuesGiven given{rows_->values()};

        notify(given);
    }));
    heard_.add(cancel_->on<tal::Run>([this](tal::Run&) { close(); }));
}

// The values, in the order of the entries.
const std::vector<std::string>& ValuesForm::values() const { return rows_->values(); }

// Says why the values were refused; the window stays open.
void ValuesForm::refuse(std::string why) {
    note_->text = std::move(why);
    note_->add_class("warn");
}

// The focus goes to the field once the window is shown.
void ValuesForm::focus_first() { standing_ = standing(*this, *field_); }

// The field takes the value of the entry under the cursor of the table.
void ValuesForm::take_cursor_value() {
    const std::size_t row = *table_->current;

    choosing_ = true;
    field_->text = row < rows_->values().size() ? rows_->values()[row] : std::string{};
    field_->cursor = field_->text->size();
    choosing_ = false;
}

}
