#include "options.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <string_view>
#include <system_error>
#include <utility>

#include "tal/crypto.hpp"
#include "tal/secrets.hpp"
#include "tal/controls.hpp"
#include "tal/json.hpp"
#include "tal/key.hpp"
#include "tal/style.hpp"
#include "tal/surface.hpp"
#include "tal/text.hpp"
#include "tal/views.hpp"

#include "gallery.hpp"
#include "layouts.hpp"
#include "preset.hpp"
#include "console.hpp"
#include "founding.hpp"
#include "hearing.hpp"
#include "library.hpp"
#include "said.hpp"
#include "tiles.hpp"

namespace twa {

namespace {

// How wide the list of the parts of the options is.
constexpr int parts_wide = 18;

// The names of the parts in the settings of a layout, in the order of `OptionsPart`.
constexpr std::array<std::string_view, 12> part_ids{"look", "language", "layouts", "panes", "removing", "library", "network", "keys", "opening", "journal", "console", "reading"};

// The names of the starts of a new card, the columns, the orders and the ways where there is no
// trash, as the settings write them, in the order of their enums.
constexpr std::array<std::string_view, 3> start_names{"current", "home", "computer"};

// The words of `Restored` in the settings.
constexpr std::array<std::string_view, 3> restored_names{"all", "folders", "none"};
constexpr std::array<std::string_view, 4> column_names{"size", "modified", "created", "attributes"};
constexpr std::array<std::string_view, 3> order_names{"name", "size", "modified"};
constexpr std::array<std::string_view, 3> trashless_names{"ask", "skip", "erase"};

// The windows that ask for the login of a share, as the settings name them.
constexpr std::array<std::string_view, 2> login_names{"twa", "system"};

// The place of `name` among `names`, or `fallback` for a name not among them.
template <std::size_t N>
std::size_t named_at(const std::array<std::string_view, N>& names, std::string_view name, std::size_t fallback) {
    const auto found = std::find(names.begin(), names.end(), name);

    return found != names.end() ? static_cast<std::size_t>(found - names.begin()) : fallback;
}

// Rows of entries given whole, for the lists and tables of the options; a new set tells `Changes`.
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
        told(tal::Changes{tal::Changes::Kind::reset});
    }

private:
    std::vector<std::vector<tal::Entry>> rows_;
};

// An entry of `text` in the part `part`.
tal::Entry entry_of(std::string text, std::string part = {}) { return tal::Entry{std::move(text), std::move(part), {}, tal::Elide::end, false}; }

// A line from top to bottom, in the look of the part "edge" of the class "options", between the
// parts and what the part chosen holds.
class Upright : public tal::Node {
public:
    Upright() { classes({"options"}); }

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override {
        (void)room;

        return tal::Size{1, 0};
    }

    void paint(tal::Canvas& onto) const override {
        for (int y = 0; y < onto.size().high; ++y) (void)onto.put({0, y}, glyph("line.thin.upright"), look("edge"));
    }
};

// A list whose click on a row also tells `Clicked` with the row and the column of the click
// inside it, after the list made the row current.
struct Clicked : tal::Event {
    Clicked(std::size_t at, int across) : row(at), x(across) {}

    std::size_t row;
    int x;
};

class Clickable : public tal::List {
public:
    using tal::List::List;

protected:
    void clicked(std::size_t row, int x) override {
        tal::List::clicked(row, x);

        Clicked made{row, x};

        notified(made);
    }
};

// A table whose click on a row also tells `Clicked` with the row and the column of the click
// inside it, after the table made the row current.
class ClickTable : public tal::Table {
public:
    using tal::Table::Table;

protected:
    void clicked(std::size_t row, int x) override {
        tal::Table::clicked(row, x);

        Clicked made{row, x};

        notified(made);
    }
};

// A table as high as it has rows, clicked as `ClickTable` is.
class RowsTable : public ClickTable {
public:
    using ClickTable::ClickTable;

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override {
        const int high = static_cast<int>(model().rows());

        return tal::Size{room.least.wide, std::clamp(high, room.least.high, std::max(room.most.high, room.least.high))};
    }
};

// The list of the parts, as wide as `parts_wide` and as high as it has parts.
class Parts : public tal::List {
public:
    using tal::List::List;

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override {
        (void)room;

        return tal::Size{parts_wide, static_cast<int>(model().rows())};
    }
};

// What a source is dragged by, before its box.
constexpr std::string_view grip = "⠿ ";

// The size the choice of sizes shows as an example.
constexpr std::uint64_t sample_size = 1234567;

// The skins twa carries, read once for every options that has no others.
std::shared_ptr<const Skins> carried_skins() {
    static const std::shared_ptr<const Skins> made = std::make_shared<const Skins>();

    return made;
}

// Whether `key` is a letter typed without Ctrl and Alt.
bool typed(const tal::Key& key) { return key.letter() != 0 && !key.mods().ctrl && !key.mods().alt; }

}

// Options on the built-in values alone, kept nowhere: what a trial or a card without settings
// starts with.
Options::Options() : Options(std::make_shared<tal::Settings>(preset::builtin(), tal::Path{})) {}

// The options as `settings` hold them: the built-in values of twa (settings/defaults.json) and
// above them what the person changed, which is all the file keeps.
Options::Options(std::shared_ptr<tal::Settings> settings)
    : settings_(std::move(settings)), skins_(carried_skins()), translations_(std::make_shared<const Translations>()) {}

// The layouts in the order the settings give, each offered unless they hide it. Ids twa does not
// know and a layout twice are passed over, the layouts twa knows the order leaves out come after
// it, and when none would be offered, the first is.
std::vector<LayoutOption> Options::layouts() const {
    const std::vector<std::string> hidden = settings_->get(preset::layouts::hidden);
    std::vector<LayoutOption> made;

    const auto known = [&made](const std::string& id) { return layout_of(id) != nullptr && std::none_of(made.begin(), made.end(), [&id](const LayoutOption& one) { return one.id == id; }); };
    const auto shown = [&hidden](const std::string& id) { return std::find(hidden.begin(), hidden.end(), id) == hidden.end(); };

    for (const std::string& id : settings_->get(preset::layouts::order))
        if (known(id)) made.push_back(LayoutOption{id, shown(id)});

    for (const Layout& one : twa::layouts())
        if (known(one.id)) made.push_back(LayoutOption{one.id, shown(one.id)});

    if (std::none_of(made.begin(), made.end(), [](const LayoutOption& one) { return one.shown; })) made.front().shown = true;

    return made;
}

// The ids of the layouts the window of layouts offers, in order.
std::vector<std::string> Options::offered() const {
    std::vector<std::string> made;

    for (const LayoutOption& one : layouts())
        if (one.shown) made.push_back(one.id);

    return made;
}

// Offers the layout at `at` when it was not, and not when it was, unless it is the last one
// offered; false when nothing changed.
bool Options::toggle(std::size_t at) {
    std::vector<LayoutOption> all = layouts();

    if (at >= all.size()) return false;

    if (all[at].shown && offered().size() < 2) return false;

    all[at].shown = !all[at].shown;

    std::vector<std::string> hidden;

    for (const LayoutOption& one : all)
        if (!one.shown) hidden.push_back(one.id);

    settled(preset::layouts::hidden, hidden);
    altered();

    return true;
}

// Moves the layout at `at` one place up (or down), past the one beside it; false at the end.
bool Options::shift(std::size_t at, bool up) {
    std::vector<LayoutOption> all = layouts();

    if (at >= all.size() || (up && at == 0) || (!up && at + 1 >= all.size())) return false;

    std::swap(all[at], all[up ? at - 1 : at + 1]);

    std::vector<std::string> order;

    for (const LayoutOption& one : all) order.push_back(one.id);

    settled(preset::layouts::order, order);
    altered();

    return true;
}

// Moves the layout at `from` to `to`, those between moving over by one; false where nothing moves.
bool Options::move_layout(std::size_t from, std::size_t to) {
    std::vector<LayoutOption> all = layouts();

    if (from >= all.size() || to >= all.size() || from == to) return false;

    LayoutOption carried = all[from];

    all.erase(all.begin() + static_cast<std::ptrdiff_t>(from));
    all.insert(all.begin() + static_cast<std::ptrdiff_t>(to), std::move(carried));

    std::vector<std::string> order;

    for (const LayoutOption& one : all) order.push_back(one.id);

    settled(preset::layouts::order, order);
    altered();

    return true;
}

// The name of the source `id` as people know it: "TMDB", "Wikidata"; the id itself for one twa does
// not know.
std::string source_named(std::string_view id) {
    if (id == "tmdb") return said::sources::tmdb();

    if (id == "wikidata") return said::sources::wikidata();

    if (id == "tvmaze") return said::sources::tvmaze();

    if (id == "anilist") return said::sources::anilist();

    if (id == "imdb") return said::sources::imdb();

    if (id == "musicbrainz") return said::sources::musicbrainz();

    if (id == "acoustid") return said::sources::acoustid();

    if (id == "coverart") return said::sources::coverart();

    return std::string{id};
}

// The sources of the data of films and music in the order they come first (`sources.order`, the ids
// twa knows, each once, those left out after them in twa's order), each on unless it is off
// (`sources.off`).
std::vector<SourceOption> Options::sources() const {
    const std::vector<std::string> off = settings_->get(preset::sources::off);
    std::vector<SourceOption> made;
    const auto add = [&made, &off](std::string_view id) {
        if (std::find(source_ids.begin(), source_ids.end(), id) == source_ids.end()) return;

        if (std::any_of(made.begin(), made.end(), [id](const SourceOption& one) { return one.id == id; })) return;

        made.push_back(SourceOption{std::string{id}, std::find(off.begin(), off.end(), id) == off.end()});
    };

    for (const std::string& id : settings_->get(preset::sources::order)) add(id);

    for (const std::string_view id : source_ids) add(id);

    return made;
}

// Turns the source at `at` on or off; false for a place there is not.
bool Options::switch_source(std::size_t at) {
    std::vector<SourceOption> all = sources();

    if (at >= all.size()) return false;

    all[at].on = !all[at].on;

    std::vector<std::string> off;

    for (const SourceOption& one : all)
        if (!one.on) off.push_back(one.id);

    settled(preset::sources::off, off);
    altered();

    return true;
}

// Moves the source at `from` to `to`, those between moving over by one; false where nothing moves.
bool Options::move_source(std::size_t from, std::size_t to) {
    std::vector<SourceOption> all = sources();

    if (from >= all.size() || to >= all.size() || from == to) return false;

    SourceOption moved = all[from];

    all.erase(all.begin() + static_cast<std::ptrdiff_t>(from));
    all.insert(all.begin() + static_cast<std::ptrdiff_t>(to), std::move(moved));

    std::vector<std::string> order;

    for (const SourceOption& one : all) order.push_back(one.id);

    settled(preset::sources::order, order);
    altered();

    return true;
}

// Something the options show changed outside them (a key kept by the system): tells
// `OptionsAltered`, so that they show it.
void Options::touched() const { altered(); }

// The rules of twa by extension (folded, without its dot): the program that opens files of each.
// A record without an extension, a name, or exactly one of an application and a program is passed
// over.
std::map<std::string, Rule, std::less<>> Options::rules() const {
    std::map<std::string, Rule, std::less<>> made;

    for (const std::map<std::string, std::string>& entry : settings_->get(preset::rules)) {
        const auto text = [&entry](const std::string& name) {
            const auto found = entry.find(name);

            return found == entry.end() ? std::string{} : found->second;
        };

        Rule one{text("name"), text("application"), text("program")};
        const std::string extension = text("extension");

        if (extension.empty() || one.name.empty() || one.application.empty() == one.program.empty()) continue;

        made[tal::text::folded(extension)] = std::move(one);
    }

    return made;
}

// The rule of twa for files of `extension` (without its dot, in any case of letters): the program
// that opens them; none when there is no rule for it.
std::optional<Rule> Options::rule_for(std::string_view extension) const {
    const std::map<std::string, Rule, std::less<>> all = rules();
    const auto found = all.find(tal::text::folded(extension));

    return found == all.end() ? std::nullopt : std::optional<Rule>{found->second};
}

// Makes `one` the rule for files of `extension` (without its dot, in any case of letters), in place
// of the one there was. A file without an extension has no rule.
void Options::rule(std::string_view extension, Rule one) {
    if (extension.empty()) return;

    std::map<std::string, Rule, std::less<>> all = rules();

    all[tal::text::folded(extension)] = std::move(one);
    ruled(all);
}

// Takes away the rule for files of `extension` (in any case of letters); nothing when there is
// none.
void Options::unrule(std::string_view extension) {
    std::map<std::string, Rule, std::less<>> all = rules();

    if (all.erase(tal::text::folded(extension)) == 0) return;

    ruled(all);
}

// Keeps `all` as the rules, and tells that the options changed.
void Options::ruled(const std::map<std::string, Rule, std::less<>>& all) {
    tal::Records records;

    for (const auto& [kept, rule] : all) {
        std::map<std::string, std::string> entry{{"extension", kept}, {"name", rule.name}};

        if (rule.program.empty()) entry["application"] = rule.application;
        else entry["program"] = rule.program;

        records.push_back(std::move(entry));
    }

    settled(preset::rules, records);
    altered();
}

// The options a filter starts with: those of the filter used last.
Filtering Options::filtering() const {
    return Filtering{matching_of(settings_->get(preset::filter::matching)), settings_->get(preset::filter::cased), settings_->get(preset::filter::unmarked),
                     settings_->get(preset::filter::inverted), settings_->get(preset::filter::folders)};
}

// Keeps `how` as the options the next filter starts with; the same options change nothing.
void Options::filtering(Filtering how) {
    if (how == filtering()) return;

    settled(preset::filter::matching, std::string{matching_name(how.matching)});
    settled(preset::filter::cased, how.cased);
    settled(preset::filter::unmarked, how.unmarked);
    settled(preset::filter::inverted, how.inverted);
    settled(preset::filter::folders, how.folders);
    altered();
}

// The key of the command `id` (as the settings name it under "keys"): the person's when it reads
// as a key, none when they left it empty, otherwise the built-in one. A command the built-in
// values lack is a mistake of the program (std::logic_error).
std::optional<tal::Key> Options::key(std::string_view id) const {
    const std::string road = "keys." + std::string{id};
    const std::string written = settings_->get(tal::Setting<std::string>{road});

    if (written.empty()) return std::nullopt;

    if (const std::optional<tal::Key> made = tal::Key::from_string(written)) return made;

    return builtin_key(id);
}

// The built-in key of the command `id`, or none when it has none.
std::optional<tal::Key> Options::builtin_key(std::string_view id) const {
    const std::string road = "keys." + std::string{id};
    const std::string written = settings_->builtin(tal::Setting<std::string>{road});

    return written.empty() ? std::nullopt : tal::Key::from_string(written);
}

// Whether the person gave the command `id` a key of their own.
bool Options::key_changed(std::string_view id) const {
    const std::string road = "keys." + std::string{id};

    return settings_->changed(tal::Setting<std::string>{road});
}

// Whether the person's key of the command `id` is a text that does not read as a key, so that the
// built-in one stands in for it (the built-in keys all read). A value of another shape gives way
// silently, as every setting's.
bool Options::key_flawed(std::string_view id) const {
    const std::string road = "keys." + std::string{id};
    const std::string written = settings_->get(tal::Setting<std::string>{road});

    return !written.empty() && !tal::Key::from_string(written);
}

// Gives the command `id` the key `one`, or none; the built-in key leaves nothing in the file.
void Options::key(std::string_view id, std::optional<tal::Key> one) {
    const std::string road = "keys." + std::string{id};

    settled(tal::Setting<std::string>{road}, one ? tal::to_string(*one) : std::string{});
    altered();
}

// Gives the command `id` its built-in key again.
void Options::key_reset(std::string_view id) {
    const std::string road = "keys." + std::string{id};

    settings_->reset(tal::Setting<std::string>{road});
    altered();
}

// How many entries of a folder of a library its recognition reads at once, on the network or on
// this computer, from `fewest_reads` to `most_reads`.
int Options::reads(bool network) const {
    return std::clamp(settings_->get(network ? preset::reading::network : preset::reading::local), fewest_reads, most_reads);
}

// Keeps `many` (within `fewest_reads` and `most_reads`) as how many entries the recognition reads
// at once, on the network or on this computer.
void Options::reads(bool network, int many) {
    settled(network ? preset::reading::network : preset::reading::local, std::clamp(many, fewest_reads, most_reads));
    altered();
}

// The commands whose keys the options show, in order, with their texts (`entries`); the program
// gives them once it knows its commands.
void Options::catalogue(std::vector<KeyEntry> entries) { catalogue_ = std::move(entries); }

// How many changes the journal keeps, from `fewest_kept` to `most_kept`.
int Options::journal_most() const { return std::clamp(settings_->get(preset::journal::most), fewest_kept, most_kept); }

// Keeps `most` (within `fewest_kept` and `most_kept`) as how many changes the journal keeps.
void Options::journal_most(int most) {
    settled(preset::journal::most, std::clamp(most, fewest_kept, most_kept));
    altered();
}

// The folders pinned among the favourites of the tree, in the order they were pinned.
std::vector<tal::Path> Options::favourites() const {
    std::vector<tal::Path> made;

    for (const std::string& one : settings_->get(preset::tree::favourites))
        if (!one.empty()) made.push_back(tal::Path::restored(one));

    return made;
}

// Keeps `all` as the folders pinned among the favourites of the tree.
void Options::favourites(const std::vector<tal::Path>& all) {
    std::vector<std::string> kept;

    for (const tal::Path& one : all) kept.emplace_back(one.stored());

    settled(preset::tree::favourites, kept);
    altered();
}

// The program a new console runs, as the person gave it; empty for the system's shell.
std::string Options::console_shell() const { return settings_->get(preset::console::shell); }

// Keeps `program` as the program a new console runs; empty for the system's shell.
void Options::console_shell(std::string_view program) {
    settled(preset::console::shell, std::string{program});
    altered();
}

// The sieve of the libraries as the options give it: the endings that go in, those that are junk
// and those blocked (`vetting`).
Vetting Options::vetting() const { return Vetting{settings_->get(preset::sieve::kept), settings_->get(preset::sieve::junk), settings_->get(preset::sieve::blocked)}; }

// Keeps `endings` as the list `list` of the sieve: those that go in (`Lot::kept`), the junk or the
// blocked.
void Options::vetting(Lot list, const std::vector<std::string>& endings) {
    switch (list) {
        case Lot::kept: settled(preset::sieve::kept, endings); break;
        case Lot::junk: settled(preset::sieve::junk, endings); break;
        case Lot::blocked: settled(preset::sieve::blocked, endings); break;
    }

    altered();
}

// What the libraries furnish what comes into them with: posters and backgrounds of films, their
// descriptions, the covers of albums, the descriptions of music.
Furnish Options::furnish() const {
    return Furnish{settings_->get(preset::furnish::artwork), settings_->get(preset::furnish::descriptions), settings_->get(preset::furnish::covers), settings_->get(preset::furnish::music)};
}

// Keeps what the libraries furnish what comes into them with (`one`).
void Options::furnish(const Furnish& one) {
    settled(preset::furnish::artwork, one.artwork);
    settled(preset::furnish::descriptions, one.descriptions);
    settled(preset::furnish::covers, one.covers);
    settled(preset::furnish::music, one.music);
    altered();
}

// What the review of a library reports: what lies out of place or under a wrong name, what lacks
// its poster, cover or description, a poster or cover too small, junk and blocked files in the
// folders of its items, and two copies of one film.
Reports Options::reports() const {
    return Reports{settings_->get(preset::reports::misplaced), settings_->get(preset::reports::missing), settings_->get(preset::reports::narrow), settings_->get(preset::reports::junk),
                   settings_->get(preset::reports::copies)};
}

// Keeps what the review of a library reports (`one`).
void Options::reports(const Reports& one) {
    settled(preset::reports::misplaced, one.misplaced);
    settled(preset::reports::missing, one.missing);
    settled(preset::reports::narrow, one.narrow);
    settled(preset::reports::junk, one.junk);
    settled(preset::reports::copies, one.copies);
    altered();
}

// Offers the skins `given` from now on.
void Options::skins(std::shared_ptr<const Skins> given) { skins_ = std::move(given); }

// The folder of the person's languages: "texts" beside the file of the settings of `options`, or
// none when they are kept in no file.
tal::Path texts_folder(const Options& options) {
    const tal::Path& file = options.settings().where();

    return file.empty() ? tal::Path{} : file.parent() / "texts";
}

// Offers the languages `given` from now on, and tells `TranslationsRead`.
void Options::translations(std::shared_ptr<const Translations> given) {
    translations_ = std::move(given);

    TranslationsRead made;

    bell_.ring(made);
}

// What a new card shows: the folder of the card shown, the home folder or this computer; a name the
// settings give that twa does not know is the first.
CardStart Options::card_start() const { return static_cast<CardStart>(named_at(start_names, settings_->get(preset::cards::start), 0)); }

// Chooses what a new card shows.
void Options::card_start(CardStart one) {
    settled(preset::cards::start, std::string{start_names[static_cast<std::size_t>(one)]});
    altered();
}

// What twa brings back when it starts: the layout of last time with all its cards, the layout with
// only its folder cards, or one pane with the home folder; a name the settings give that twa does
// not know is the first.
Restored Options::restored() const { return static_cast<Restored>(named_at(restored_names, settings_->get(preset::cards::restored), 0)); }

// Chooses what twa brings back when it starts.
void Options::restored(Restored one) {
    settled(preset::cards::restored, std::string{restored_names[static_cast<std::size_t>(one)]});
    altered();
}

// How folder cards show their entries: hidden ones or not, folders first or not, the columns the
// settings name (names twa does not know passed over), sizes in bytes or in units.
Listing Options::listing() const {
    Listing made;
    const std::vector<std::string> columns = settings_->get(preset::cards::columns);
    const auto on = [&columns](std::string_view name) { return std::find(columns.begin(), columns.end(), name) != columns.end(); };

    made.hidden = settings_->get(preset::cards::hidden);
    made.folders_first = settings_->get(preset::cards::folders_first);
    made.columns = Columns{on(column_names[0]), on(column_names[1]), on(column_names[2]), on(column_names[3])};
    made.bytes = settings_->get(preset::cards::bytes);

    return made;
}

// Keeps `how` as the way folder cards show their entries.
void Options::listing(const Listing& how) {
    std::vector<std::string> columns;
    const std::array<bool, 4> on{how.columns.size, how.columns.modified, how.columns.created, how.columns.attributes};

    for (std::size_t at = 0; at < on.size(); ++at)
        if (on[at]) columns.emplace_back(column_names[at]);

    settled(preset::cards::hidden, how.hidden);
    settled(preset::cards::folders_first, how.folders_first);
    settled(preset::cards::columns, columns);
    settled(preset::cards::bytes, how.bytes);
    altered();
}

// The order a new card starts in; a name twa does not know is by name.
Sorting Options::sorting() const {
    return Sorting{static_cast<Order>(named_at(order_names, settings_->get(preset::cards::order), 0)), settings_->get(preset::cards::down)};
}

// Keeps `how` as the order a new card starts in.
void Options::sorting(Sorting how) {
    settled(preset::cards::order, std::string{order_names[static_cast<std::size_t>(how.by)]});
    settled(preset::cards::down, how.down);
    altered();
}

// Whether Del asks before it throws entries into the trash.
bool Options::trash_asks() const { return settings_->get(preset::removing::trash_asks); }

// Makes Del ask before the trash, or not.
void Options::trash_asks(bool on) {
    settled(preset::removing::trash_asks, on);
    altered();
}

// Whether Shift+Del asks before it erases entries.
bool Options::erase_asks() const { return settings_->get(preset::removing::erase_asks); }

// Makes Shift+Del ask before erasing, or not.
void Options::erase_asks(bool on) {
    settled(preset::removing::erase_asks, on);
    altered();
}

// What throwing into the trash does where there is none: ask, skip the entry or erase it; a name
// twa does not know is asking.
Trashless Options::trashless() const { return static_cast<Trashless>(named_at(trashless_names, settings_->get(preset::removing::trashless), 0)); }

// Keeps what throwing into the trash does where there is none.
void Options::trashless(Trashless how) {
    settled(preset::removing::trashless, std::string{trashless_names[static_cast<std::size_t>(how)]});
    altered();
}

// The window that asks for the login of a share: twa's own, or the system's.
Login Options::login() const { return static_cast<Login>(named_at(login_names, settings_->get(preset::network::login), 0)); }

// Keeps which window asks for the login of a share.
void Options::login(Login how) {
    settled(preset::network::login, std::string{login_names[static_cast<std::size_t>(how)]});
    altered();
}

// The language chosen: a code of one twa carries, or "auto" for the system's.
std::string Options::language() const { return settings_->get(preset::language::spoken); }

// Chooses the language `code` ("auto" for the system's).
void Options::language(std::string_view code) {
    settled(preset::language::spoken, std::string{code});
    altered();
}

// The name of the skin chosen, as the settings hold it.
std::string Options::skin() const { return settings_->get(preset::look::skin); }

// Chooses the skin `name`; a skin tried gives way to it.
void Options::skin(std::string_view name) {
    settled(preset::look::skin, std::string{name});
    tried(std::nullopt);
    altered();
}

// Shows the skin `name` on trial, not chosen and not kept, or none again (`SkinTried` on a change).
void Options::tried(std::optional<std::string> name) {
    if (name == tried_) return;

    tried_ = std::move(name);

    SkinTried made;

    bell_.ring(made);
}

// The skin to be seen: the one on trial, else the one chosen; zmierzch for a name no skin has.
const Skin& Options::shown_skin() const { return skins_->named(tried_.value_or(skin())); }

// Sets `one` to `value`, or drops the person's value when `value` is the built-in one, so that the
// file keeps only what differs and a default changed later reaches them.
template <typename T>
void Options::settled(tal::Setting<T> one, const T& value) {
    if (value == settings_->builtin(one)) settings_->reset(one);
    else settings_->set(one, value);
}

// Tells `OptionsAltered`.
void Options::altered() const {
    OptionsAltered made;

    bell_.ring(made);
}

// The card of the options, which shows `options` on the part `part`.
OptionsCard::OptionsCard(std::shared_ptr<Options> options, OptionsPart part) : options_(std::move(options)), part_(part) {}

// The card out of its record in a layout, showing `options` on the part it names (the layouts when
// it names none twa knows).
std::shared_ptr<OptionsCard> OptionsCard::restored(std::shared_ptr<Options> options, const tal::json::Value& record) {
    OptionsPart part = OptionsPart::look;

    if (const tal::json::Value* named = record.kind() == tal::json::Kind::object ? record.find("part") : nullptr; named != nullptr && named->kind() == tal::json::Kind::string) {
        const auto found = std::find(part_ids.begin(), part_ids.end(), named->string());

        if (found != part_ids.end()) part = static_cast<OptionsPart>(found - part_ids.begin());
    }

    auto made = std::make_shared<OptionsCard>(std::move(options), part);

    made->named_from(record);

    return made;
}

// "Options".
std::string OptionsCard::title() const { return said::options::title(); }

// The card as a layout keeps it, with its part.
tal::json::Value OptionsCard::saved() const {
    tal::json::Value made = recorded();

    made.put("part", std::string{part_ids[static_cast<std::size_t>(part_)]});

    return made;
}

// A view of the card for a pane.
std::shared_ptr<View> OptionsCard::viewed() { return std::make_shared<OptionsView>(std::static_pointer_cast<OptionsCard>(shared_from_this())); }

// Shows the part `one` from now on; a change tells `Restated`.
void OptionsCard::part(OptionsPart one) {
    if (one == part_) return;

    part_ = one;

    Restated made;

    told(made);
}

// Shows the library of `folder` of `files` in the part of the library, as the folder of the active
// pane; a change tells `Restated`.
void OptionsCard::place(tal::Port<tal::fs::Files> files, tal::Path folder) {
    if (folder_ && folder_->same(folder)) return;

    files_ = std::move(files);
    folder_ = std::move(folder);

    Restated made;

    told(made);
}

// The library of the folder shown looked at again, as one was removed (`Restated`).
void OptionsCard::relook() {
    Restated made;

    told(made);
}

// The places of the network kept in this computer, as the part "Network" shows them; the views
// hear `Restated` when they changed.
void OptionsCard::kept(std::vector<tal::fs::Share> places) {
    if (places == kept_) return;

    kept_ = std::move(places);

    Restated made;

    told(made);
}

// Asks for the place `one` to be forgotten (`PlaceForgetAsked`).
void OptionsCard::forget(const tal::fs::Share& one) const {
    PlaceForgetAsked asked{one};

    told(asked);
}

// Tells `OptionAsked`: the program is to change the option `what` for `id` (a key or a rule).
void OptionsCard::ask(OptionAsked::What what, std::string id) const {
    OptionAsked made{what, std::move(id)};

    told(made);
}

// A part of the view of the options: a column of what it holds, which knows where the focus goes
// in it and follows the options as they change.
class OptionsView::Part : public tal::Column {
public:
    explicit Part(OptionsCard& card) : card_(card) {}

    virtual void focus_in() = 0;

    virtual void refreshed() = 0;

    [[nodiscard]] virtual tal::List* list() const { return nullptr; }

    [[nodiscard]] virtual tal::Field* field() const { return nullptr; }

    [[nodiscard]] virtual Tiles* tiles() const { return nullptr; }

protected:
    [[nodiscard]] Options& options() const { return card_.options(); }

    // A label of `text` in the class `kind`.
    void labeled(std::string text, std::string_view kind) { children().add<tal::Label>(std::move(text)).add_class(std::string{kind}); }

    OptionsCard& card_;
    tal::Hooks hooks_;
};

// The look: a heading and the skins as thumbnails (`SkinTiles`), a bar beside them where they do
// not all fit, and how to choose. The cursor on
// a skin shows it on the whole screen on trial (`Options::tried`); Enter, Space or a click chooses
// it. Leaving the thumbnails gives up the trial, the cursor back on the skin chosen.
class OptionsView::Look : public Part {
public:
    explicit Look(OptionsCard& card) : Part(card) {
        labeled(said::options::skin(), "heading");

        tal::Row& row = children().add<tal::Row>(1);

        row.share(tal::Share{1, 3});
        tiles_ = &row.children().add<SkinTiles>(options());
        tiles_->share(tal::Share{1, 0});
        (void)row.children().add<tal::Scroll>(*tiles_);
        labeled(said::options::skins_hint(), "hint");

        hooks_.add(tiles_->on<tal::Changed>([this](tal::Changed& what) {
            if (!what.of(tiles_->at)) return;

            const std::string& name = options().skins().all()[*tiles_->at].name;

            options().tried(name == options().skins().named(options().skin()).name ? std::nullopt : std::optional<std::string>{name});
        }));
        hooks_.add(tiles_->on<TileChosen>([this](TileChosen& what) { options().skin(options().skins().all()[what.which].name); }));
        hooks_.add(tiles_->on<tal::Blurred>([this](tal::Blurred&) {
            options().tried(std::nullopt);
            refreshed();
        }));
    }

    void focus_in() override { tiles_->focus(); }

    // The cursor on the skin chosen while no other is on trial, and the captions as they stand.
    void refreshed() override {
        if (!options().tried()) {
            const std::vector<Skin>& all = options().skins().all();
            const std::string& chosen = options().skins().named(options().skin()).name;

            for (std::size_t which = 0; which < all.size(); ++which)
                if (all[which].name == chosen) tiles_->at = which;
        }

        tiles_->refreshed();
    }

    [[nodiscard]] Tiles* tiles() const override { return tiles_; }

private:
    SkinTiles* tiles_ = nullptr;
};

// The language: a heading, "System" (with the language twa speaks for it now) and the languages,
// twa's and the person's (`Options::translations`), each in its own language, the one chosen after
// (•) and the others after ( ), with what a file of the person's does to it (how much of a language
// of their own it translates, how many texts it changes in one of twa's) and its name; what a
// change does; the files that were not read, and why; where the files lie; "Save the template" and
// "Fill in missing" (`OptionAsked`) with what they do. Enter, Space or a click chooses a language;
// ↓ from the last one goes to the buttons, ← → between them, ↑ back.
class OptionsView::Language : public Part {
public:
    explicit Language(OptionsCard& card) : Part(card) {
        labeled(said::options::language(), "heading");
        list_ = &children().add<Clickable>(rows_);
        list_->share(tal::Share{1, 3});
        labeled(said::options::language_note(), "hint");
        labeled(said::options::language_hint(), "hint");
        unread_ = &children().add<tal::Column>();
        where_ = &children().add<tal::Label>();
        where_->add_class("hint");
        labeled(said::options::texts_english(), "hint");

        tal::Row& buttons = children().add<tal::Row>(2);

        sample_ = &buttons.children().add<tal::Button>(std::make_shared<tal::Action>(said::options::keep_template()));
        fill_ = &buttons.children().add<tal::Button>(std::make_shared<tal::Action>(said::options::fill()));
        fill_hint_ = &children().add<tal::Label>();
        fill_hint_->add_class("hint");
        fill_hint_->wrap = true;
        refreshed();

        for (std::size_t row = 0; row < codes().size(); ++row)
            if (codes()[row] == options().language()) list_->current = row;

        hooks_.add(list_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
            if (what.key == tal::Key{tal::Code::down} && *list_->current + 1 == codes().size()) {
                what.take();
                sample_->focus();

                return;
            }

            if (what.key != *tal::Key::from_string("Space")) return;

            what.take();
            chosen(*list_->current);
        }));
        hooks_.add(list_->on<tal::Picked>([this](tal::Picked& what) {
            what.take();
            chosen(what.row);
        }));
        hooks_.add(list_->on<Clicked>([this](Clicked& what) { chosen(what.row); }));

        for (tal::Button* one : {sample_, fill_})
            hooks_.add(one->on<tal::KeyEvent>([this, one](tal::KeyEvent& what) {
                const tal::Code code = what.key.mods() == tal::Mods{} ? what.key.code() : tal::Code::none;

                if (code == tal::Code::up) list_->focus();
                else if (code == tal::Code::left || code == tal::Code::right) (one == sample_ ? fill_ : sample_)->focus();
                else return;

                what.take();
            }));

        hooks_.add(sample_->action().on<tal::Run>([this](tal::Run&) { card_.ask(OptionAsked::What::sample, {}); }));
        hooks_.add(fill_->action().on<tal::Run>([this](tal::Run&) { card_.ask(OptionAsked::What::fill, own_chosen()); }));
    }

    void focus_in() override { list_->focus(); }

    // The rows as the language chosen and the files stand, the files not read, and the hints.
    void refreshed() override {
        const Translations& all = options().translations();
        const std::string now = options().language();
        const std::string system = all.system();
        std::string system_name = system;
        std::vector<std::vector<tal::Entry>> made;
        int widest = 0;

        for (const Translation& one : all.all()) {
            widest = std::max(widest, tal::text::width(one.name));

            if (one.code == system) system_name = one.name;
        }

        made.push_back({entry_of(std::string{now == "auto" ? "(•) " : "( ) "} + said::options::system(system_name))});

        for (const Translation& one : all.all()) {
            std::string text = std::string{now == one.code ? "(•) " : "( ) "} + one.name;
            const std::string what = one.own ? said::options::own_share(std::to_string(share_of(one))) : !one.file.empty() ? said::options::file_changes(one.texts, one.file, std::to_string(one.texts)) : std::string{};

            if (one.own) text += std::string(static_cast<std::size_t>(widest - tal::text::width(one.name) + 2), ' ') + what + " · " + one.file;
            else if (!what.empty()) text += std::string(static_cast<std::size_t>(widest - tal::text::width(one.name) + 2), ' ') + what;

            made.push_back({entry_of(std::move(text))});
        }

        rows_->set(std::move(made));

        unread_->children().clear();

        if (!all.troubles().empty()) unread_->children().add<tal::Label>(said::options::unread()).add_class("heading");

        for (const TranslationTrouble& one : all.troubles()) unread_->children().add<tal::Label>(said::options::unread_line(one.file, one.why)).add_class("warn");

        const tal::Path folder = texts_folder(options());

        where_->text = said::options::texts_hint(folder.empty() ? std::string{"texts"} : folder.text());

        const std::string own = own_chosen();
        std::size_t missing = 0;

        if (!own.empty()) (void)all.filled(own, missing);

        fill_hint_->text = own.empty() ? said::options::fill_none(std::string{template_file}) : said::options::fill_hint(std::string{template_file}, all.find(own)->file, std::to_string(missing));
    }

    [[nodiscard]] tal::List* list() const override { return list_; }

private:
    // The codes of the rows: "auto" for the system's, then the languages'.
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

    // Chooses the language of the row `row`.
    void chosen(std::size_t row) {
        const std::vector<std::string> all = codes();

        if (row < all.size()) options().language(all[row]);
    }

    std::shared_ptr<Rows> rows_ = std::make_shared<Rows>();
    tal::List* list_ = nullptr;
    tal::Column* unread_ = nullptr;
    tal::Label* where_ = nullptr;
    tal::Button* sample_ = nullptr;
    tal::Button* fill_ = nullptr;
    tal::Label* fill_hint_ = nullptr;
};

// The layouts: a heading, the layouts in order as tiles (`LayoutTiles`), a bar beside them where
// they do not all fit, and how to change them. Enter, Space or a click offers a layout or not, Alt
// with an arrow moves it earlier (← ↑) or later (→ ↓), and so does carrying it with the mouse
// (`Tiles::reorderable`).
class OptionsView::Layouts : public Part {
public:
    explicit Layouts(OptionsCard& card) : Part(card) {
        labeled(said::options::offered(), "heading");

        tal::Row& row = children().add<tal::Row>(1);

        row.share(tal::Share{1, 3});
        tiles_ = &row.children().add<LayoutTiles>(options());
        tiles_->share(tal::Share{1, 0});
        tiles_->reorderable = true;
        (void)row.children().add<tal::Scroll>(*tiles_);
        labeled(said::options::tiles_hint(), "hint");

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

    void focus_in() override { tiles_->focus(); }

    // The tiles as the options give the layouts.
    void refreshed() override { tiles_->refreshed(); }

    [[nodiscard]] Tiles* tiles() const override { return tiles_; }

private:
    LayoutTiles* tiles_ = nullptr;
};

// A part of choices in groups, without headings: under the title of each group (the part "group",
// across the row, or with a note beside it in the part "hint") its choices, one of a group after
// (•) or ( ), or on and off after [x] or [ ], a hint beside some. The panes and cards: what a new
// card shows, hidden files, the columns of a folder, sizes in units or bytes, the order of a new
// card and folders first; the trash and erasing: whether Del and Shift+Del ask, and what a place
// without a trash does. Enter, Space or a click chooses; a group's title does nothing.
class OptionsView::Choices : public Part {
public:
    Choices(OptionsCard& card, OptionsPart part) : Part(card), panes_(part == OptionsPart::panes) {
        labeled(part == OptionsPart::panes ? said::options::panes() : said::options::removing(), "heading");
        table_ = &children().add<ClickTable>(rows_, std::vector<tal::Heading>{{std::string{}, tal::Share{0, 36}, tal::Edge::start}, {std::string{}, tal::Share{1, 10}, tal::Edge::start}});
        table_->heading = false;
        table_->share(tal::Share{1, 3});
        labeled(said::options::choices::hint(), "hint");
        refreshed();

        hooks_.add(table_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
            if (what.key != *tal::Key::from_string("Space")) return;

            what.take();
            chosen(*table_->current);
        }));
        hooks_.add(table_->on<tal::Picked>([this](tal::Picked& what) {
            what.take();
            chosen(what.row);
        }));
        hooks_.add(table_->on<Clicked>([this](Clicked& what) { chosen(what.row); }));
    }

    void focus_in() override { table_->focus(); }

    // The rows as the options stand, the keys named in them too.
    void refreshed() override {
        std::vector<std::vector<tal::Entry>> made;

        lines_ = panes_ ? panes() : removing();

        for (const Line& one : lines_) {
            if (!one.pick) {
                made.push_back({tal::Entry{one.text, "group", {}, tal::Elide::end, one.hint.empty()}, entry_of(one.hint, "hint")});

                continue;
            }

            const std::string mark = one.radio ? (on(*one.pick) ? "(•) " : "( ) ") : (on(*one.pick) ? "[x] " : "[ ] ");

            made.push_back({entry_of("  " + mark + one.text), entry_of(one.hint, "hint")});
        }

        rows_->set(std::move(made));
    }

    [[nodiscard]] tal::List* list() const override { return table_; }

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
        units,
        bytes,
        by_name,
        by_size,
        by_modified,
        down,
        folders_first,
        trash_asks,
        erase_asks,
        trashless_ask,
        trashless_skip,
        trashless_erase,
    };

    struct Line {
        std::optional<Pick> pick;
        std::string text;
        std::string hint;
        bool radio = false;
    };

    // The lines of the panes and cards.
    [[nodiscard]] std::vector<Line> panes() const {
        const std::optional<tal::Key> key = options().key("hidden");

        return {
            Line{std::nullopt, said::options::choices::restored(), said::options::choices::restored_note(), false},
            Line{Pick::restored_all, said::options::choices::restored_all(), said::options::choices::restored_all_hint(), true},
            Line{Pick::restored_folders, said::options::choices::restored_folders(), said::options::choices::restored_folders_hint(), true},
            Line{Pick::restored_none, said::options::choices::restored_none(), {}, true},
            Line{std::nullopt, said::options::choices::start(), {}, false},
            Line{Pick::start_current, said::options::choices::start_current(), {}, true},
            Line{Pick::start_home, said::options::choices::start_home(), {}, true},
            Line{Pick::start_computer, said::folder::computer(), {}, true},
            Line{std::nullopt, said::options::choices::hidden(), key ? said::options::choices::hidden_key(tal::to_string(*key)) : std::string{}, false},
            Line{Pick::hidden, said::options::choices::hidden_shown(), {}, false},
            Line{std::nullopt, said::options::choices::columns(), said::options::choices::columns_note(), false},
            Line{Pick::size, said::folder::size(), {}, false},
            Line{Pick::modified, said::folder::modified(), {}, false},
            Line{Pick::created, said::folder::created(), {}, false},
            Line{Pick::attributes, said::folder::attributes(), said::options::choices::attributes_hint(), false},
            Line{std::nullopt, said::options::choices::sizes(), {}, false},
            Line{Pick::units, said::options::choices::units(), tal::text::size(sample_size), true},
            Line{Pick::bytes, said::options::choices::bytes(), tal::text::number(static_cast<double>(sample_size), 0), true},
            Line{std::nullopt, said::options::choices::order(), {}, false},
            Line{Pick::by_name, said::options::choices::by_name(), {}, true},
            Line{Pick::by_size, said::options::choices::by_size(), {}, true},
            Line{Pick::by_modified, said::options::choices::by_modified(), {}, true},
            Line{Pick::down, said::options::choices::down(), {}, false},
            Line{Pick::folders_first, said::options::choices::folders_first(), said::options::choices::folders_hint(), false},
        };
    }

    // The lines of the trash and erasing, with the keys of Del and Shift+Del as the options give
    // them.
    [[nodiscard]] std::vector<Line> removing() const {
        const auto keyed = [this](std::string_view id) {
            const std::optional<tal::Key> key = options().key(id);

            return key ? tal::to_string(*key) : std::string{"—"};
        };

        return {
            Line{std::nullopt, said::options::choices::trash(keyed("trash")), {}, false},
            Line{Pick::trash_asks, said::options::choices::trash_asks(), {}, false},
            Line{std::nullopt, said::options::choices::erase(keyed("erase")), {}, false},
            Line{Pick::erase_asks, said::options::choices::erase_asks(), {}, false},
            Line{std::nullopt, said::options::choices::trashless(), {}, false},
            Line{Pick::trashless_ask, said::options::choices::trashless_ask(), {}, true},
            Line{Pick::trashless_skip, said::options::choices::trashless_skip(), said::options::choices::skip_hint(), true},
            Line{Pick::trashless_erase, said::options::choices::trashless_erase(), said::options::choices::erase_hint(), true},
        };
    }

    // Whether `one` is chosen, as the options stand.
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
            case Pick::units: return !shown.bytes;
            case Pick::bytes: return shown.bytes;
            case Pick::by_name: return order.by == Order::name;
            case Pick::by_size: return order.by == Order::size;
            case Pick::by_modified: return order.by == Order::modified;
            case Pick::down: return order.down;
            case Pick::folders_first: return shown.folders_first;
            case Pick::trash_asks: return options().trash_asks();
            case Pick::erase_asks: return options().erase_asks();
            case Pick::trashless_ask: return options().trashless() == Trashless::ask;
            case Pick::trashless_skip: return options().trashless() == Trashless::skip;
            case Pick::trashless_erase: return options().trashless() == Trashless::erase;
        }

        return false;
    }

    // Chooses the line of the row `row`: one of a group, or another state of one on and off; a
    // group's title does nothing.
    void chosen(std::size_t row) {
        if (row >= lines_.size() || !lines_[row].pick) return;

        Listing shown = options().listing();
        Sorting order = options().sorting();

        switch (*lines_[row].pick) {
            case Pick::restored_all: options().restored(Restored::all); return;
            case Pick::restored_folders: options().restored(Restored::folders); return;
            case Pick::restored_none: options().restored(Restored::none); return;
            case Pick::start_current: options().card_start(CardStart::current); return;
            case Pick::start_home: options().card_start(CardStart::home); return;
            case Pick::start_computer: options().card_start(CardStart::computer); return;
            case Pick::hidden: shown.hidden = !shown.hidden; break;
            case Pick::size: shown.columns.size = !shown.columns.size; break;
            case Pick::modified: shown.columns.modified = !shown.columns.modified; break;
            case Pick::created: shown.columns.created = !shown.columns.created; break;
            case Pick::attributes: shown.columns.attributes = !shown.columns.attributes; break;
            case Pick::units: shown.bytes = false; break;
            case Pick::bytes: shown.bytes = true; break;
            case Pick::by_name: order.by = Order::name; options().sorting(order); return;
            case Pick::by_size: order.by = Order::size; options().sorting(order); return;
            case Pick::by_modified: order.by = Order::modified; options().sorting(order); return;
            case Pick::down: order.down = !order.down; options().sorting(order); return;
            case Pick::folders_first: shown.folders_first = !shown.folders_first; break;
            case Pick::trash_asks: options().trash_asks(!options().trash_asks()); return;
            case Pick::erase_asks: options().erase_asks(!options().erase_asks()); return;
            case Pick::trashless_ask: options().trashless(Trashless::ask); return;
            case Pick::trashless_skip: options().trashless(Trashless::skip); return;
            case Pick::trashless_erase: options().trashless(Trashless::erase); return;
        }

        options().listing(shown);
    }

    bool panes_;
    std::vector<Line> lines_;
    std::shared_ptr<Rows> rows_ = std::make_shared<Rows>();
    tal::Table* table_ = nullptr;
};

// The network: which window asks for the name and the password of a share, twa's own (one window
// everywhere; the password goes to the system and twa keeps nothing) or the system's (Windows'
// window of credentials, gio in a console card on Linux), each "(•)" when chosen; then the places
// kept in this computer, each with what it is, where Del forgets one (`PlaceForgetAsked`, asked
// first and undone with Ctrl+Z). Enter, Space or a click chooses a window.
class OptionsView::Network : public Part {
public:
    explicit Network(OptionsCard& card) : Part(card) {
        labeled(said::options::network(), "heading");
        table_ = &children().add<ClickTable>(rows_, std::vector<tal::Heading>{{std::string{}, tal::Share{0, 30}, tal::Edge::start}, {std::string{}, tal::Share{1, 10}, tal::Edge::start}});
        table_->heading = false;
        table_->share(tal::Share{1, 3});
        labeled(said::options::network_kept(), "hint");
        labeled(said::options::network_hint(), "hint");
        refreshed();

        hooks_.add(table_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
            if (what.key == *tal::Key::from_string("Space")) {
                what.take();
                chosen(*table_->current);
            } else if (what.key == tal::Key{tal::Code::remove}) {
                what.take();
                forgotten(*table_->current);
            }
        }));
        hooks_.add(table_->on<tal::Picked>([this](tal::Picked& what) {
            what.take();
            chosen(what.row);
        }));
        hooks_.add(table_->on<Clicked>([this](Clicked& what) { chosen(what.row); }));
    }

    void focus_in() override { table_->focus(); }

    // The windows, the one chosen marked, then the places kept.
    void refreshed() override {
        const Login now = options().login();
        std::vector<std::vector<tal::Entry>> made{
            {tal::Entry{said::options::network_asks(), "group", {}, tal::Elide::end, true}, entry_of({})},
            {entry_of(std::string{now == Login::twa ? "  (•) " : "  ( ) "} + said::options::network_twa()), entry_of(said::options::network_twa_hint(), "hint")},
            {entry_of(std::string{now == Login::system ? "  (•) " : "  ( ) "} + said::options::network_system()), entry_of(said::options::network_system_hint(), "hint")},
            {tal::Entry{said::options::network_places(), "group", {}, tal::Elide::end, true}, entry_of({})}};

        for (const tal::fs::Share& one : card_.kept())
            made.push_back({entry_of("  " + tal::fs::written(one)), entry_of(one.name.empty() ? said::options::network_server() : said::options::network_share(), "hint")});

        if (card_.kept().empty()) made.push_back({entry_of("  " + said::options::network_none(), "hint"), entry_of({})});

        rows_->set(std::move(made));
    }

    [[nodiscard]] tal::List* list() const override { return table_; }

private:
    // The rows before the places: the heading, the two windows and the heading of the places.
    static constexpr std::size_t before_places = 4;

    // Chooses the window of the row `row`; another row does nothing.
    void chosen(std::size_t row) {
        if (row == 1) options().login(Login::twa);
        else if (row == 2) options().login(Login::system);
    }

    // Asks for the place of the row `row` to be forgotten; another row does nothing.
    void forgotten(std::size_t row) {
        if (row < before_places || row - before_places >= card_.kept().size()) return;

        card_.forget(card_.kept()[row - before_places]);
    }

    std::shared_ptr<Rows> rows_ = std::make_shared<Rows>();
    tal::Table* table_ = nullptr;
};

// The keys: a field that narrows the list as it is typed, then every command of the catalogue
// with its key ("—" for none) and "own" when it differs from the built-in one, the switches of the
// filter's line after a heading row of their own (the part "group"), and how to change them. Enter
// or a double click asks for a new key (`OptionAsked`), Del leaves the command without one;
// letters typed in the table go to the field, Backspace takes the last one away, and Esc empties
// the field before it goes back to the parts.
class OptionsView::Keys : public Part {
public:
    explicit Keys(OptionsCard& card) : Part(card) {
        tal::Row& search = children().add<tal::Row>(1);

        search.children().add<tal::Label>(said::options::search()).add_class("hint");
        field_ = &search.children().add<tal::Field>();
        field_->share(tal::Share{1, 10});
        table_ = &children().add<tal::Table>(rows_, std::vector<tal::Heading>{{said::options::command(), tal::Share{1, 12}, tal::Edge::start},
                                                                            {said::options::key(), tal::Share{0, 16}, tal::Edge::start},
                                                                            {std::string{}, tal::Share{0, 8}, tal::Edge::start}});
        table_->share(tal::Share{1, 3});
        labeled(said::options::keys_hint(), "hint");
        refreshed();

        hooks_.add(field_->on<tal::Changed>([this](tal::Changed& what) {
            if (what.of(field_->text)) refreshed();
        }));
        hooks_.add(field_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
            if (what.key == tal::Key{tal::Code::down}) {
                what.take();
                table_->focus();
            } else if (what.key == tal::Key{tal::Code::escape} && !field_->text->empty()) {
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

                if (const KeyEntry* one = at(*table_->current)) options().key(one->id, std::nullopt);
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

                tal::text::encoded(text, key.letter());
                field_->text = text;
            }
        }));
    }

    void focus_in() override { table_->focus(); }

    // The rows as the catalogue and the keys stand, narrowed by the field: what folded holds the
    // field's text folded.
    void refreshed() override {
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

    [[nodiscard]] tal::List* list() const override { return table_; }

    [[nodiscard]] tal::Field* field() const override { return field_; }

private:
    // The entry of the catalogue on `row`, or none for a heading row or past the end.
    [[nodiscard]] const KeyEntry* at(std::size_t row) const { return row < shown_.size() ? shown_[row] : nullptr; }

    std::shared_ptr<Rows> rows_ = std::make_shared<Rows>();
    std::vector<const KeyEntry*> shown_;
    tal::Field* field_ = nullptr;
    tal::Table* table_ = nullptr;
};

// The opening: a heading, the rules "always open with" (extension and program) and how they come
// about, or that there are none. Enter or a double click asks for another program for the rule
// (`OptionAsked`), Del takes it away.
class OptionsView::Opening : public Part {
public:
    explicit Opening(OptionsCard& card) : Part(card) {
        labeled(said::options::rules(), "heading");
        table_ = &children().add<tal::Table>(rows_, std::vector<tal::Heading>{{said::options::extension(), tal::Share{0, 14}, tal::Edge::start},
                                                                            {said::options::program(), tal::Share{1, 12}, tal::Edge::start}});
        table_->share(tal::Share{1, 3});
        labeled(said::options::rules_hint(), "hint");
        refreshed();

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

    void focus_in() override { table_->focus(); }

    // The rows as the rules stand, by extension; with none, a row that says how a rule comes about.
    void refreshed() override {
        std::vector<std::vector<tal::Entry>> made;

        extensions_.clear();

        for (const auto& [extension, rule] : options().rules()) {
            made.push_back({entry_of("." + extension), entry_of(rule.program.empty() ? rule.name : rule.name + " (" + rule.program + ")")});
            extensions_.push_back(extension);
        }

        if (made.empty()) made.push_back({tal::Entry{said::options::no_rules(), "none", {}, tal::Elide::end, true}});

        rows_->set(std::move(made));
    }

    [[nodiscard]] tal::List* list() const override { return table_; }

private:
    std::shared_ptr<Rows> rows_ = std::make_shared<Rows>();
    std::vector<std::string> extensions_;
    tal::Table* table_ = nullptr;
};

// The journal: how many changes it keeps, a number at the right of its field, from `fewest_kept`
// to `most_kept`, and what that means. Enter, or the focus leaving the field, keeps a number in
// bounds; another one turns the field red (class "wrong") on Enter and gives way to the number
// kept when the focus leaves.
class OptionsView::Journal : public Part {
public:
    explicit Journal(OptionsCard& card) : Part(card) {
        labeled(said::options::kept(), "heading");

        tal::Row& line = children().add<tal::Row>(1);

        field_ = &line.children().add<tal::Field>(std::to_string(options().journal_most()));
        field_->justify = tal::Edge::end;
        field_->share(tal::Share{0, 8});
        line.children().add<tal::Label>(said::options::changes(std::to_string(fewest_kept), std::to_string(most_kept)));
        labeled(said::options::journal_hint(), "hint");

        hooks_.add(field_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
            if (what.key != tal::Key{tal::Code::enter}) return;

            what.take();
            (void)applied();
        }));
        hooks_.add(field_->on<tal::Blurred>([this](tal::Blurred&) {
            if (!applied()) field_->text = std::to_string(options().journal_most());

            field_->drop_class("wrong");
        }));
    }

    void focus_in() override { field_->focus(); }

    // The field as the options give the number, unless it is being typed.
    void refreshed() override {
        if (!field_->focused()) field_->text = std::to_string(options().journal_most());
    }

    [[nodiscard]] tal::Field* field() const override { return field_; }

private:
    // Keeps the field's number when it is one in bounds, and says whether it was.
    bool applied() {
        const std::string& text = *field_->text;
        int made = 0;
        const auto [end, fault] = std::from_chars(text.data(), text.data() + text.size(), made);

        if (text.empty() || fault != std::errc{} || end != text.data() + text.size() || made < fewest_kept || made > most_kept) {
            field_->add_class("wrong");

            return false;
        }

        field_->drop_class("wrong");
        options().journal_most(made);

        return true;
    }

    tal::Field* field_ = nullptr;
};

// The reading of the disk: a heading and the fields of how many entries the recognition of a
// folder of a library reads at once, on this computer and on the network, each a number at the
// right of its field from `fewest_reads` to `most_reads`. Enter keeps what a field holds, as does
// leaving it; a number out of bounds or none is marked wrong and given up on leaving. Down and Up
// go from one field to the other.
class OptionsView::Reading : public Part {
public:
    explicit Reading(OptionsCard& card) : Part(card) {
        labeled(said::options::reading_heading(), "heading");
        local_ = &added(false, said::options::reading_local(std::to_string(fewest_reads), std::to_string(most_reads)));
        network_ = &added(true, said::options::reading_network(std::to_string(fewest_reads), std::to_string(most_reads)));
        labeled(said::options::reading_hint(), "hint");
    }

    void focus_in() override { local_->focus(); }

    // The fields as the options give the numbers, unless one is being typed.
    void refreshed() override {
        if (!local_->focused()) local_->text = std::to_string(options().reads(false));

        if (!network_->focused()) network_->text = std::to_string(options().reads(true));
    }

    [[nodiscard]] tal::Field* field() const override { return network_->focused() ? network_ : local_; }

private:
    // A line of the field of the number for the network or this computer, `said` beside it.
    tal::Field& added(bool network, std::string said) {
        tal::Row& line = children().add<tal::Row>(1);
        tal::Field& made = line.children().add<tal::Field>(std::to_string(options().reads(network)));

        made.justify = tal::Edge::end;
        made.share(tal::Share{0, 8});
        line.children().add<tal::Label>(std::move(said));

        hooks_.add(made.on<tal::KeyEvent>([this, network](tal::KeyEvent& what) {
            if (what.key == tal::Key{tal::Code::enter}) {
                what.take();
                (void)applied(network);
            } else if (what.key == tal::Key{network ? tal::Code::up : tal::Code::down}) {
                what.take();
                (network ? local_ : network_)->focus();
            }
        }));
        hooks_.add(made.on<tal::Blurred>([this, network](tal::Blurred&) {
            tal::Field& one = network ? *network_ : *local_;

            if (!applied(network)) one.text = std::to_string(options().reads(network));

            one.drop_class("wrong");
        }));

        return made;
    }

    // Keeps the number of the field for the network or this computer when it is one in bounds,
    // and says whether it was.
    bool applied(bool network) {
        tal::Field& one = network ? *network_ : *local_;
        const std::string& text = *one.text;
        int made = 0;
        const auto [end, fault] = std::from_chars(text.data(), text.data() + text.size(), made);

        if (text.empty() || fault != std::errc{} || end != text.data() + text.size() || made < fewest_reads || made > most_reads) {
            one.add_class("wrong");

            return false;
        }

        one.drop_class("wrong");
        options().reads(network, made);

        return true;
    }

    tal::Field* local_ = nullptr;
    tal::Field* network_ = nullptr;
};

// The console: a heading and the field of the program a new console runs, empty for the system's
// shell, which the hint names. Enter keeps what the field holds, as does leaving it.
class OptionsView::Console : public Part {
public:
    explicit Console(OptionsCard& card) : Part(card) {
        labeled(said::options::shell(), "heading");
        field_ = &children().add<tal::Field>(options().console_shell());
        labeled(said::options::shell_hint(system_shell().text()), "hint");

        hooks_.add(field_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
            if (what.key != tal::Key{tal::Code::enter}) return;

            what.take();
            options().console_shell(*field_->text);
        }));
        hooks_.add(field_->on<tal::Blurred>([this](tal::Blurred&) { options().console_shell(*field_->text); }));
    }

    void focus_in() override { field_->focus(); }

    // The field as the options give the program, unless it is being typed.
    void refreshed() override {
        if (!field_->focused()) field_->text = options().console_shell();
    }

    [[nodiscard]] tal::Field* field() const override { return field_; }

private:
    tal::Field* field_ = nullptr;
};

// The library of the folder of the active pane (`OptionsCard::place`): its root and its choices
// (`LibraryChoices`, put in once it is read), each change written at once to its library.json;
// without a library a line says so and how to found one, for the old twa's or a broken one what is
// wrong. Reading and writing go on in the background; what fails to be written is said. Under it
// the sources of the data of films (`Options::sources`), in their order of precedence: each "[x]"
// when on, what it gives and how it stands (for TMDB whether the system keeps its key); dragged by
// the grip (`grip`) or moved with Alt+↑ ↓ they change places, Space or a click on the box or the
// name turns one on or off, Enter on TMDB asks for its key (`OptionAsked`). Where the keys are kept
// is said under them. Then the sieve of the libraries (`Options::vetting`): the endings that go in,
// the junk and the blocked, each list a field of endings parted by commas, kept on Enter or on
// leaving it (`endings_of`), with what the sieve judges beyond the endings said under them; and
// what the libraries furnish what comes in with (`Options::furnish`), four switches turned by Space
// or a click; beside them, the same way, five switches of what the review of a library reports
// (`Options::reports`). Last, in a library, the button "Remove the library…" (class "error"), which
// asks for its removal (`OptionAsked`): the files stay.
class OptionsView::Library : public Part {
public:
    explicit Library(OptionsCard& card) : Part(card), rows_(std::make_shared<Rows>()) {
        heading_ = &children().add<tal::Label>(said::options::library());
        heading_->add_class("heading");
        note_ = &children().add<tal::Label>(said::library::options_reading());
        note_->wrap = true;
        holder_ = &children().add<tal::Column>();
        holder_->share(tal::Share{1, 3});
        labeled(said::library::options_hint(), "hint");
        labeled(said::sources::heading(), "heading");
        int named = 0;

        for (const std::string_view id : source_ids) named = std::max(named, tal::text::width(std::string{grip} + "[x] " + source_named(id)));

        sources_ = &children().add<ClickTable>(rows_, std::vector<tal::Heading>{{std::string{}, tal::Share{0, named}, tal::Edge::start},
                                                                             {std::string{}, tal::Share{1, 20, 1}, tal::Edge::start},
                                                                             {std::string{}, tal::Share{0, 30, 2}, tal::Edge::start}});
        sources_->heading = false;
        sources_->reorderable = true;
        sources_->share(tal::Share{1, static_cast<int>(source_ids.size())});
        labeled(said::sources::hint(), "hint");
        labeled(said::sources::offline(), "hint");
        const std::string store{tal::Port<tal::Secrets>{}->store()};

        labeled(store == "file" ? said::sources::store_file() : said::sources::store(store), "hint");
        labeled(said::options::sieve::heading(), "heading");
        labeled(said::options::sieve::hint(), "hint");

        for (const Lot one : {Lot::kept, Lot::junk, Lot::blocked}) {
            (void)children().add<tal::Label>(one == Lot::kept ? said::options::sieve::kept() : one == Lot::junk ? said::options::sieve::junk() : said::options::sieve::blocked());

            tal::Field& field = children().add<tal::Field>();

            field.add_class("sieve");
            sieve_.push_back(&field);
            hooks_.add(field.on<tal::KeyEvent>([this, one, &field](tal::KeyEvent& what) {
                if (what.key != tal::Key{tal::Code::enter}) return;

                what.take();
                sifted(one, field);
            }));
            hooks_.add(field.on<tal::Blurred>([this, one, &field](tal::Blurred&) { sifted(one, field); }));
        }

        labeled(said::options::sieve::grounds(), "hint");
        tal::Row& switches = children().add<tal::Row>(2);

        removal_ = &children().add<tal::Row>(2);
        tal::Column& furnishes = switches.children().add<tal::Column>();
        tal::Column& reports = switches.children().add<tal::Column>();

        furnishes.share(tal::Share{1, 20});
        reports.share(tal::Share{1, 20});
        furnishes.children().add<tal::Label>(said::options::furnish::heading()).add_class("heading");
        furnishing_ = &furnishes.children().add<RowsTable>(furnished_rows_, std::vector<tal::Heading>{{std::string{}, tal::Share{1, 20}, tal::Edge::start}});
        furnishing_->heading = false;
        reports.children().add<tal::Label>(said::options::reports::heading()).add_class("heading");
        reporting_ = &reports.children().add<RowsTable>(reported_rows_, std::vector<tal::Heading>{{std::string{}, tal::Share{1, 20}, tal::Edge::start}});
        reporting_->heading = false;
        furnishes.children().add<tal::Label>(said::options::furnish::hint()).add_class("hint");

        hooks_.add(furnishing_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
            if (what.key != *tal::Key::from_string("Space")) return;

            what.take();
            furnished(*furnishing_->current);
        }));
        hooks_.add(furnishing_->on<Clicked>([this](Clicked& what) { furnished(what.row); }));
        hooks_.add(reporting_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
            if (what.key != *tal::Key::from_string("Space")) return;

            what.take();
            reported(*reporting_->current);
        }));
        hooks_.add(reporting_->on<Clicked>([this](Clicked& what) { reported(what.row); }));
        hooks_.add(sources_->on<tal::Reordered>([this](tal::Reordered& what) { (void)options().move_source(what.from, what.to); }));
        hooks_.add(sources_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
            if (what.key != *tal::Key::from_string("Space")) return;

            what.take();
            switching(*sources_->current);
        }));
        hooks_.add(sources_->on<Clicked>([this](Clicked& what) {
            if (what.row >= rows_->rows()) return;

            const tal::text::Rendering how = rendering();

            if (what.x >= tal::text::width(grip, how) && what.x < tal::text::width(rows_->entry(what.row, 0).text, how)) switching(what.row);
        }));
        hooks_.add(sources_->on<tal::Picked>([this](tal::Picked& what) {
            what.take();

            const std::vector<SourceOption> all = options().sources();

            if (what.row < all.size() && (all[what.row].id == "tmdb" || all[what.row].id == "acoustid")) card_.ask(OptionAsked::What::secret, all[what.row].id);
        }));
        reads_.run(read());
        refreshed();
    }

    ~Library() override {
        works_.cancel();
        reads_.cancel();
    }

    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

    void focus_in() override {
        if (choices_ != nullptr) choices_->list().focus();
        else sources_->focus();
    }

    // The sources as the options stand, whether the key of TMDB is kept asked anew; the lists of
    // the sieve as the options keep them, but the one being typed.
    void refreshed() override {
        shown_sources();
        keys_.run(keyed());

        const Vetting rules = options().vetting();
        const std::array<const std::vector<std::string>*, 3> lists{&rules.kept, &rules.junk, &rules.blocked};

        for (std::size_t at = 0; at < sieve_.size(); ++at)
            if (!sieve_[at]->focused()) sieve_[at]->text = endings_said(*lists[at]);

        const Furnish furnish = options().furnish();
        const std::array<std::pair<bool, std::string>, 4> switches{{{furnish.artwork, said::options::furnish::artwork()},
                                                                    {furnish.descriptions, said::options::furnish::descriptions()},
                                                                    {furnish.covers, said::options::furnish::covers()},
                                                                    {furnish.music, said::options::furnish::music()}}};
        std::vector<std::vector<tal::Entry>> made;

        for (const auto& [on, text] : switches) made.push_back({tal::Entry{std::string{on ? "[x] " : "[ ] "} + text, {}, {}, tal::Elide::end, false}});

        furnished_rows_->set(std::move(made));

        const Reports reports = options().reports();
        const std::array<std::pair<bool, std::string>, 5> reported{{{reports.misplaced, said::options::reports::misplaced()},
                                                                    {reports.missing, said::options::reports::missing()},
                                                                    {reports.narrow, said::options::reports::narrow()},
                                                                    {reports.junk, said::options::reports::junk()},
                                                                    {reports.copies, said::options::reports::copies()}}};
        std::vector<std::vector<tal::Entry>> lines;

        for (const auto& [on, text] : reported) lines.push_back({tal::Entry{std::string{on ? "[x] " : "[ ] "} + text, {}, {}, tal::Elide::end, false}});

        reported_rows_->set(std::move(lines));
    }

    [[nodiscard]] tal::List* list() const override { return choices_ != nullptr ? &choices_->list() : nullptr; }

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
            heading_->text = said::library::options_heading(root_->text());
            note_->text = std::string{};
            choices_ = &holder_->children().add<LibraryChoices>(true);
            choices_->share(tal::Share{1, 3});
            choices_->show(found->second.library, {}, {});
            hooks_.add(choices_->on<LibraryChosen>([this](LibraryChosen& what) { works_.run(written(what.library)); }));

            auto removing = std::make_shared<tal::Action>(said::library::remove());

            removal_->children().add<tal::Button>(removing).add_class("error");
            removal_->children().add<tal::Label>(said::library::remove_note()).add_class("hint");
            hooks_.add(removing->on<tal::Run>([this](tal::Run&) { card_.ask(OptionAsked::What::unfound, std::string{root_->stored()}); }));
        }
    }

    // Turns the switch on the row `row` of what the libraries furnish what comes in with: posters
    // and backgrounds, descriptions of films, covers of albums, descriptions of music.
    void furnished(std::size_t row) {
        Furnish furnish = options().furnish();
        const std::array<bool*, 4> switches{&furnish.artwork, &furnish.descriptions, &furnish.covers, &furnish.music};

        if (row >= switches.size()) return;

        *switches[row] = !*switches[row];
        options().furnish(furnish);
    }

    // Turns the switch on the row `row` of what the review of a library reports: what lies out of
    // place, what lacks a picture or description, a picture too small, junk, two copies.
    void reported(std::size_t row) {
        Reports reports = options().reports();
        const std::array<bool*, 5> switches{&reports.misplaced, &reports.missing, &reports.narrow, &reports.junk, &reports.copies};

        if (row >= switches.size()) return;

        *switches[row] = !*switches[row];
        options().reports(reports);
    }

    // Keeps the endings `field` gives as the list `one` of the sieve (`endings_of`), shown again as
    // they were kept.
    void sifted(Lot one, tal::Field& field) {
        const std::vector<std::string> endings = endings_of(*field.text);

        options().vetting(one, endings);
        field.text = endings_said(endings);
    }

    // Writes `library` to the library shown; what fails stays in the note.
    tal::Task<void> written(twa::Library library) {
        if (!root_) co_return;

        std::string trouble;

        try {
            tal::Task<void> writing = rewritten(card_.files(), *root_, library);

            co_await std::move(writing);
        } catch (const tal::Trouble& why) {
            trouble = why.what();
        }

        note_->text = trouble.empty() ? std::string{} : said::library::options_unwritten(trouble);
    }

    // The rows of the sources, given whole.
    class Rows : public tal::Model {
    public:
        [[nodiscard]] std::size_t rows() const override { return rows_.size(); }

        [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override { return column < 3 ? rows_.at(row)[column] : tal::Entry{}; }

        // Holds `made` in place of the rows there were.
        void set(std::vector<std::array<tal::Entry, 3>> made) {
            rows_ = std::move(made);
            told(tal::Changes{tal::Changes::Kind::reset});
        }

    private:
        std::vector<std::array<tal::Entry, 3>> rows_;
    };

    // Shows the sources: "⠿ [x] TMDB", what it gives, how it stands.
    void shown_sources() {
        std::vector<std::array<tal::Entry, 3>> made;

        for (const SourceOption& one : options().sources()) {
            const std::string name = source_named(one.id);
            std::string gives;

            if (one.id == "tmdb") gives = said::sources::gives_tmdb();
            else if (one.id == "wikidata") gives = said::sources::gives_wikidata();
            else if (one.id == "tvmaze") gives = said::sources::gives_tvmaze();
            else if (one.id == "anilist") gives = said::sources::gives_anilist();
            else if (one.id == "musicbrainz") gives = said::sources::gives_musicbrainz();
            else if (one.id == "coverart") gives = said::sources::gives_coverart();
            else if (one.id == "acoustid") gives = said::sources::gives_acoustid();
            else gives = said::sources::gives_imdb();

            std::string state = one.on ? said::sources::on() : said::sources::off();
            std::string marked;
            bool on = one.on;

            if (one.on && one.id == "tmdb") state = !keyed_ ? said::sources::unkeyed() : *keyed_ ? said::sources::keyed() : said::sources::no_key();

            if (one.id == "acoustid") {
                on = one.on && fpcalc_ == true && heard_keyed_ == true;

                if (fpcalc_ == false) state = said::sources::no_fpcalc();
                else if (!heard_keyed_) state = said::sources::unkeyed();
                else if (!*heard_keyed_) state = said::sources::no_key();
                else if (one.on) state = said::sources::keyed();

                if (fpcalc_ == false || heard_keyed_ == false) marked = "warning";
            }

            made.push_back({tal::Entry{std::string{grip} + (on ? "[x] " : "[ ] ") + name, {}, {}, tal::Elide::end, false}, tal::Entry{gives, "hint", {}, tal::Elide::end, false},
                            tal::Entry{state, marked, {}, tal::Elide::end, false}});
        }

        rows_->set(std::move(made));
    }

    // Whether the system keeps the keys of TMDB and of AcoustID, none when its store cannot be asked
    // (each key wiped at once); and whether fpcalc is beside the program.
    tal::Task<void> keyed() {
        const auto kept = [](std::string_view secret) -> tal::Task<std::optional<bool>> {
            try {
                std::optional<std::string> key = co_await tal::Port<tal::Secrets>{}->read(std::string{secret});
                const bool found = key.has_value() && !key->empty();

                if (key) tal::crypto::wiped(*key);

                co_return found;
            } catch (const tal::Trouble&) {
            }

            co_return std::nullopt;
        };

        keyed_ = co_await kept(tmdb_secret);
        heard_keyed_ = co_await kept(acoustid_secret);
        fpcalc_ = co_await fpcalc_present();
        shown_sources();
    }

    // Space (or a click on its box) on the source at `row`: turned on or off; AcoustID only with
    // fpcalc beside the program, and without its key the window of the key comes first.
    void switching(std::size_t row) {
        const std::vector<SourceOption> all = options().sources();

        if (row < all.size() && all[row].id == "acoustid") {
            if (fpcalc_ == false) return;

            if (heard_keyed_ == false && !all[row].on) {
                card_.ask(OptionAsked::What::secret, "acoustid");

                return;
            }
        }

        (void)options().switch_source(row);
    }

    tal::Label* heading_ = nullptr;
    tal::Label* note_ = nullptr;
    tal::Column* holder_ = nullptr;
    LibraryChoices* choices_ = nullptr;
    tal::Row* removal_ = nullptr;
    std::shared_ptr<Rows> rows_;
    tal::Table* sources_ = nullptr;
    std::optional<bool> keyed_;
    std::optional<bool> heard_keyed_;
    std::optional<bool> fpcalc_;
    std::optional<tal::Path> root_;
    std::vector<tal::Field*> sieve_;
    std::shared_ptr<twa::Rows> furnished_rows_ = std::make_shared<twa::Rows>();
    RowsTable* furnishing_ = nullptr;
    std::shared_ptr<twa::Rows> reported_rows_ = std::make_shared<twa::Rows>();
    RowsTable* reporting_ = nullptr;
    tal::Scope reads_;
    tal::Scope works_;
    tal::Scope keys_;
};

// The view of the options, in the class "options": on the left the parts (look, language, layouts,
// panes and cards, trash and erasing, library, keys, opening, journal, console), the card's part
// current; a line; on the right what that part holds. ↑ and ↓ on the parts choose one, Enter or →
// goes into it, and ← (outside a field) or Esc in it comes back. The part follows the card's
// (`Restated`). The focus goes into the part.
OptionsView::OptionsView(std::shared_ptr<OptionsCard> card) : View(card) {
    add_class("options");

    tal::Row& row = children().add<tal::Row>(1);
    auto names = std::make_shared<Rows>();

    names->set({{entry_of(said::options::look())},
                {entry_of(said::options::language())},
                {entry_of(said::options::layouts())},
                {entry_of(said::options::panes())},
                {entry_of(said::options::removing())},
                {entry_of(said::options::library())},
                {entry_of(said::options::network())},
                {entry_of(said::options::keys())},
                {entry_of(said::options::opening())},
                {entry_of(said::options::journal())},
                {entry_of(said::options::console())},
                {entry_of(said::options::reading())}});
    parts_ = &row.children().add<Parts>(names);
    parts_->add_class("parts");
    parts_->current = static_cast<std::size_t>(card->part());
    (void)row.children().add<Upright>();
    content_ = &row.children().add<tal::Column>();
    content_->share(tal::Share{1, 20});
    shown();

    hooks_.add(parts_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(parts_->current)) options_card().part(static_cast<OptionsPart>(*parts_->current));
    }));
    hooks_.add(card->on<Restated>([this](Restated&) {
        parts_->current = static_cast<std::size_t>(options_card().part());
        shown();
    }));
    hooks_.add(parts_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (what.key == tal::Key{tal::Code::enter} || what.key == tal::Key{tal::Code::right}) part_->focus_in();
    }));
    hooks_.add(content_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        const bool back = what.key == tal::Key{tal::Code::escape} || (what.key == tal::Key{tal::Code::left} && dynamic_cast<tal::Field*>(&what.target()) == nullptr);

        if (!back) return;

        what.take();
        parts_->focus();
    }));
    hooks_.add(card->options().on<OptionsAltered>([this](OptionsAltered&) { part_->refreshed(); }));
    hooks_.add(card->options().on<TranslationsRead>([this](TranslationsRead&) { part_->refreshed(); }));
}

// The focus goes into the part shown.
void OptionsView::focus_in() { part_->focus_in(); }

// The list of the part shown, if it has one.
tal::List* OptionsView::list() const { return part_->list(); }

// The field of the part shown, if it has one.
tal::Field* OptionsView::field() const { return part_->field(); }

// The tiles of the part shown, if it has them.
Tiles* OptionsView::tiles() const { return part_->tiles(); }

// The card shown.
OptionsCard& OptionsView::options_card() const { return static_cast<OptionsCard&>(card()); }

// Shows what the card's part holds in place of what was shown.
void OptionsView::shown() {
    if (part_ != nullptr) (void)content_->children().remove(*part_);

    OptionsCard& card = options_card();

    switch (card.part()) {
        case OptionsPart::keys: part_ = &content_->children().add<Keys>(card); break;
        case OptionsPart::opening: part_ = &content_->children().add<Opening>(card); break;
        case OptionsPart::journal: part_ = &content_->children().add<Journal>(card); break;
        case OptionsPart::console: part_ = &content_->children().add<Console>(card); break;
        case OptionsPart::layouts: part_ = &content_->children().add<Layouts>(card); break;
        case OptionsPart::look: part_ = &content_->children().add<Look>(card); break;
        case OptionsPart::language: part_ = &content_->children().add<Language>(card); break;
        case OptionsPart::panes: part_ = &content_->children().add<Choices>(card, OptionsPart::panes); break;
        case OptionsPart::removing: part_ = &content_->children().add<Choices>(card, OptionsPart::removing); break;
        case OptionsPart::library: part_ = &content_->children().add<Library>(card); break;
        case OptionsPart::network: part_ = &content_->children().add<Network>(card); break;
        case OptionsPart::reading: part_ = &content_->children().add<Reading>(card); break;
    }

    part_->share(tal::Share{1, 1});
}

}
