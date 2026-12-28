#include "options.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <string_view>
#include <system_error>
#include <utility>

#include "tal/controls.hpp"
#include "tal/crypto.hpp"
#include "tal/json.hpp"
#include "tal/key.hpp"
#include "tal/layouts.hpp"
#include "tal/secrets.hpp"
#include "tal/style.hpp"
#include "tal/surface.hpp"
#include "tal/text.hpp"
#include "tal/views.hpp"

#include "preset.hpp"
#include "console.hpp"
#include "founding.hpp"
#include "hearing.hpp"
#include "library.hpp"
#include "said.hpp"
#include "tiles.hpp"

namespace twa {

namespace {

// The names of the parts in the settings of a layout, in the order of `OptionsPart`.
constexpr std::array<std::string_view, 15> part_ids{"look", "language", "layouts", "panes", "removing", "library", "network", "keys", "opening", "journal", "console", "reading", "sources", "sieve", "furnish"};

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

// The skins twa carries, read once for every options that has no others.
std::shared_ptr<const Skins> carried_skins() {
    static const std::shared_ptr<const Skins> made = std::make_shared<const Skins>();

    return made;
}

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

    const auto known = [&made](const std::string& id) { return tal::workspace::layout_of(id) != nullptr && std::none_of(made.begin(), made.end(), [&id](const LayoutOption& one) { return one.id == id; }); };
    const auto shown = [&hidden](const std::string& id) { return std::find(hidden.begin(), hidden.end(), id) == hidden.end(); };

    for (const std::string& id : settings_->get(preset::layouts::order))
        if (known(id)) made.push_back(LayoutOption{id, shown(id)});

    for (const tal::workspace::Layout& one : tal::workspace::layouts())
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

    settle(preset::layouts::hidden, hidden);
    tell_altered();

    return true;
}

// Moves the layout at `at` one place up (or down), past the one beside it; false at the end.
bool Options::shift(std::size_t at, bool up) {
    std::vector<LayoutOption> all = layouts();

    if (at >= all.size() || (up && at == 0) || (!up && at + 1 >= all.size())) return false;

    std::swap(all[at], all[up ? at - 1 : at + 1]);

    std::vector<std::string> order;

    for (const LayoutOption& one : all) order.push_back(one.id);

    settle(preset::layouts::order, order);
    tell_altered();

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

    settle(preset::layouts::order, order);
    tell_altered();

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

    if (id == "bn") return said::sources::bn();

    if (id == "openlibrary") return said::sources::openlibrary();

    if (id == "bn-comics") return said::sources::bn();

    if (id == "anilist-manga") return said::sources::anilist();

    if (id == "comicvine") return said::sources::comicvine();

    return std::string{id};
}

// The sources of the data of libraries in the order they come first (`sources.order`, the ids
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

// Turns on the source `source` when it is off.
void Options::turn_on(std::string_view source) {
    const std::vector<SourceOption> all = sources();
    const auto at = std::find_if(all.begin(), all.end(), [source](const SourceOption& one) { return one.id == source; });

    if (at != all.end() && !at->on) (void)switch_source(static_cast<std::size_t>(at - all.begin()));
}

// Turns the source at `at` on or off; false for a place there is not.
bool Options::switch_source(std::size_t at) {
    std::vector<SourceOption> all = sources();

    if (at >= all.size()) return false;

    all[at].on = !all[at].on;

    std::vector<std::string> off;

    for (const SourceOption& one : all)
        if (!one.on) off.push_back(one.id);

    settle(preset::sources::off, off);
    tell_altered();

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

    settle(preset::sources::order, order);
    tell_altered();

    return true;
}

// Something the options show changed outside them (a key kept by the system): tells
// `OptionsAltered`, so that they show it.
void Options::tell_touched() const { tell_altered(); }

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
    set_rules(all);
}

// Takes away the rule for files of `extension` (in any case of letters); nothing when there is
// none.
void Options::unrule(std::string_view extension) {
    std::map<std::string, Rule, std::less<>> all = rules();

    if (all.erase(tal::text::folded(extension)) == 0) return;

    set_rules(all);
}

// Keeps `all` as the rules, and tells that the options changed.
void Options::set_rules(const std::map<std::string, Rule, std::less<>>& all) {
    tal::Records records;

    for (const auto& [kept, rule] : all) {
        std::map<std::string, std::string> entry{{"extension", kept}, {"name", rule.name}};

        if (rule.program.empty()) entry["application"] = rule.application;
        else entry["program"] = rule.program;

        records.push_back(std::move(entry));
    }

    settle(preset::rules, records);
    tell_altered();
}

// The options a filter starts with: those of the filter used last.
Filtering Options::filtering() const {
    return Filtering{matching_of(settings_->get(preset::filter::matching)), settings_->get(preset::filter::cased), settings_->get(preset::filter::unmarked),
                     settings_->get(preset::filter::inverted), settings_->get(preset::filter::folders)};
}

// Keeps `how` as the options the next filter starts with, but the search in depth and the
// conditions, which every filter starts without; the same options change nothing.
void Options::set_filtering(Filtering how) {
    how.deep = false;
    how.conditioned = false;

    if (how == filtering()) return;

    settle(preset::filter::matching, std::string{matching_name(how.matching)});
    settle(preset::filter::cased, how.cased);
    settle(preset::filter::unmarked, how.unmarked);
    settle(preset::filter::inverted, how.inverted);
    settle(preset::filter::folders, how.folders);
    tell_altered();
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
void Options::set_key(std::string_view id, std::optional<tal::Key> one) {
    const std::string road = "keys." + std::string{id};

    settle(tal::Setting<std::string>{road}, one ? tal::to_string(*one) : std::string{});
    tell_altered();
}

// Gives the command `id` its built-in key again.
void Options::reset_key(std::string_view id) {
    const std::string road = "keys." + std::string{id};

    settings_->reset(tal::Setting<std::string>{road});
    tell_altered();
}

// How many entries of a folder of a library its recognition reads at once, on the network or on
// this computer, from `fewest_reads` to `most_reads`.
int Options::reads(bool network) const {
    return std::clamp(settings_->get(network ? preset::reading::network : preset::reading::local), fewest_reads, most_reads);
}

// Keeps `many` (within `fewest_reads` and `most_reads`) as how many entries the recognition reads
// at once, on the network or on this computer.
void Options::set_reads(bool network, int many) {
    settle(network ? preset::reading::network : preset::reading::local, std::clamp(many, fewest_reads, most_reads));
    tell_altered();
}

// The commands whose keys the options show, in order, with their texts (`entries`); the program
// gives them once it knows its commands.
void Options::set_catalogue(std::vector<KeyEntry> entries) { catalogue_ = std::move(entries); }

// How many changes the journal keeps, from `fewest_kept` to `most_kept`.
int Options::journal_most() const { return std::clamp(settings_->get(preset::journal::most), fewest_kept, most_kept); }

// Keeps `most` (within `fewest_kept` and `most_kept`) as how many changes the journal keeps.
void Options::set_journal_most(int most) {
    settle(preset::journal::most, std::clamp(most, fewest_kept, most_kept));
    tell_altered();
}

// The folders pinned among the favourites of the tree, in the order they were pinned.
std::vector<tal::Path> Options::favourites() const {
    std::vector<tal::Path> made;

    for (const std::string& one : settings_->get(preset::tree::favourites))
        if (!one.empty()) made.push_back(tal::Path::restored(one));

    return made;
}

// Keeps `all` as the folders pinned among the favourites of the tree.
void Options::set_favourites(const std::vector<tal::Path>& all) {
    std::vector<std::string> kept;

    for (const tal::Path& one : all) kept.emplace_back(one.stored());

    settle(preset::tree::favourites, kept);
    tell_altered();
}

// The program a new console runs, as the person gave it; empty for the system's shell.
std::string Options::console_shell() const { return settings_->get(preset::console::shell); }

// Keeps `program` as the program a new console runs; empty for the system's shell.
void Options::set_console_shell(std::string_view program) {
    settle(preset::console::shell, std::string{program});
    tell_altered();
}

// The editor F4 opens files in: the program chosen (none for the system's editor) and whether it
// runs on a terminal, in a console card.
Editor Options::editor() const { return Editor{tal::Path::restored(settings_->get(preset::editor::program)), settings_->get(preset::editor::console)}; }

// Keeps `one` as the editor.
void Options::set_editor(const Editor& one) {
    settle(preset::editor::program, std::string{one.program.stored()});
    settle(preset::editor::console, one.console);
    tell_altered();
}

// The kinds of link this system makes, the first when none is chosen: on Windows the shortcut of
// the shell and the symbolic link, which wants rights most have not; elsewhere the symbolic link.
std::vector<LinkKind> Options::link_kinds() {
#ifdef _WIN32
    return {LinkKind::shortcut, LinkKind::symbolic};
#else
    return {LinkKind::symbolic};
#endif
}

// The kind of link twa makes: the one chosen (`set_link_kind`) where this system makes it, else the
// first of `link_kinds`.
LinkKind Options::link_kind() const {
    const std::vector<LinkKind> kinds = link_kinds();
    const LinkKind chosen = settings_->get(preset::links::kind) == "symbolic" ? LinkKind::symbolic : LinkKind::shortcut;

    return std::find(kinds.begin(), kinds.end(), chosen) != kinds.end() ? chosen : kinds.front();
}

// Keeps `kind` as the kind of link twa makes.
void Options::set_link_kind(LinkKind kind) {
    settle(preset::links::kind, std::string{kind == LinkKind::shortcut ? "shortcut" : "symbolic"});
    tell_altered();
}

// The sieve of the libraries as the options give it: the endings that go in, those that are junk
// and those blocked (`vetting`).
Vetting Options::vetting() const { return Vetting{settings_->get(preset::sieve::kept), settings_->get(preset::sieve::junk), settings_->get(preset::sieve::blocked)}; }

// Keeps `endings` as the list `list` of the sieve: those that go in (`Lot::kept`), the junk or the
// blocked.
void Options::set_endings(Lot list, const std::vector<std::string>& endings) {
    switch (list) {
        case Lot::kept: settle(preset::sieve::kept, endings); break;
        case Lot::junk: settle(preset::sieve::junk, endings); break;
        case Lot::blocked: settle(preset::sieve::blocked, endings); break;
    }

    tell_altered();
}

// What the libraries furnish what comes into them with: posters and backgrounds of films, their
// descriptions, the covers of albums, the descriptions of music.
Furnish Options::furnish() const {
    return Furnish{settings_->get(preset::furnish::artwork), settings_->get(preset::furnish::descriptions), settings_->get(preset::furnish::covers), settings_->get(preset::furnish::music)};
}

// Keeps what the libraries furnish what comes into them with (`one`).
void Options::furnish(const Furnish& one) {
    settle(preset::furnish::artwork, one.artwork);
    settle(preset::furnish::descriptions, one.descriptions);
    settle(preset::furnish::covers, one.covers);
    settle(preset::furnish::music, one.music);
    tell_altered();
}

// Offers the skins `given` from now on.
void Options::set_skins(std::shared_ptr<const Skins> given) { skins_ = std::move(given); }

// The folder of the person's languages: "texts" beside the file of the settings of `options`, or
// none when they are kept in no file.
tal::Path texts_folder(const Options& options) {
    const tal::Path& file = options.settings().where();

    return file.empty() ? tal::Path{} : file.parent() / "texts";
}

// Offers the languages `given` from now on, and tells `TranslationsRead`.
void Options::set_translations(std::shared_ptr<const Translations> given) {
    translations_ = std::move(given);

    TranslationsRead made;

    bell_.ring(made);
}

// How IMDb's files stand: the date of the index, and how far a fetching of them is; tells
// `ImdbChanged` when that changed.
void Options::set_imdb(ImdbState given) {
    if (given == imdb_) return;

    imdb_ = std::move(given);

    ImdbChanged made;

    bell_.ring(made);
}

// What a new card shows: the folder of the card shown, the home folder or this computer; a name the
// settings give that twa does not know is the first.
CardStart Options::card_start() const { return static_cast<CardStart>(named_at(start_names, settings_->get(preset::cards::start), 0)); }

// Chooses what a new card shows.
void Options::set_card_start(CardStart one) {
    settle(preset::cards::start, std::string{start_names[static_cast<std::size_t>(one)]});
    tell_altered();
}

// What twa brings back when it starts: the layout of last time with all its cards, the layout with
// only its folder cards, or one pane with the home folder; a name the settings give that twa does
// not know is the first.
Restored Options::restored() const { return static_cast<Restored>(named_at(restored_names, settings_->get(preset::cards::restored), 0)); }

// Chooses what twa brings back when it starts.
void Options::set_restored(Restored one) {
    settle(preset::cards::restored, std::string{restored_names[static_cast<std::size_t>(one)]});
    tell_altered();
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
    made.system_folders = settings_->get(preset::cards::system_folders);
    made.frequent = settings_->get(preset::cards::frequent);
    made.frequent_count = std::clamp(static_cast<int>(settings_->get(preset::cards::frequent_count)), 1, 12);

    return made;
}

// Keeps `how` as the way folder cards show their entries.
void Options::set_listing(const Listing& how) {
    std::vector<std::string> columns;
    const std::array<bool, 4> on{how.columns.size, how.columns.modified, how.columns.created, how.columns.attributes};

    for (std::size_t at = 0; at < on.size(); ++at)
        if (on[at]) columns.emplace_back(column_names[at]);

    settle(preset::cards::hidden, how.hidden);
    settle(preset::cards::folders_first, how.folders_first);
    settle(preset::cards::columns, columns);
    settle(preset::cards::bytes, how.bytes);
    settle(preset::cards::system_folders, how.system_folders);
    settle(preset::cards::frequent, how.frequent);
    settle(preset::cards::frequent_count, std::clamp(how.frequent_count, 1, 12));
    tell_altered();
}

// The order a new card starts in; a name twa does not know is by name.
Sorting Options::sorting() const {
    return Sorting{static_cast<Order>(named_at(order_names, settings_->get(preset::cards::order), 0)), settings_->get(preset::cards::down)};
}

// Keeps `how` as the order a new card starts in.
void Options::set_sorting(Sorting how) {
    settle(preset::cards::order, std::string{order_names[static_cast<std::size_t>(how.by)]});
    settle(preset::cards::down, how.down);
    tell_altered();
}

// Whether Del asks before it throws entries into the trash.
bool Options::trash_asks() const { return settings_->get(preset::removing::trash_asks); }

// Makes Del ask before the trash, or not.
void Options::set_trash_asks(bool on) {
    settle(preset::removing::trash_asks, on);
    tell_altered();
}

// Whether Shift+Del asks before it erases entries.
bool Options::erase_asks() const { return settings_->get(preset::removing::erase_asks); }

// Makes Shift+Del ask before erasing, or not.
void Options::erase_asks(bool on) {
    settle(preset::removing::erase_asks, on);
    tell_altered();
}

// What throwing into the trash does where there is none: ask, skip the entry or erase it; a name
// twa does not know is asking.
Trashless Options::trashless() const { return static_cast<Trashless>(named_at(trashless_names, settings_->get(preset::removing::trashless), 0)); }

// Keeps what throwing into the trash does where there is none.
void Options::set_trashless(Trashless how) {
    settle(preset::removing::trashless, std::string{trashless_names[static_cast<std::size_t>(how)]});
    tell_altered();
}

// The format of the archives packed last, by its ending without the dot ("zip", "tar.gz").
std::string Options::pack_format() const { return settings_->get(preset::archives::pack_format); }

// Keeps the format of the archives packed last.
void Options::set_pack_format(std::string ending) {
    settle(preset::archives::pack_format, std::move(ending));
    tell_altered();
}

// The window that asks for the login of a share: twa's own, or the system's.
Login Options::login() const { return static_cast<Login>(named_at(login_names, settings_->get(preset::network::login), 0)); }

// Keeps which window asks for the login of a share.
void Options::set_login(Login how) {
    settle(preset::network::login, std::string{login_names[static_cast<std::size_t>(how)]});
    tell_altered();
}

// The language chosen: a code of one twa carries, or "auto" for the system's.
std::string Options::language() const { return settings_->get(preset::language::spoken); }

// Chooses the language `code` ("auto" for the system's).
void Options::set_language(std::string_view code) {
    settle(preset::language::spoken, std::string{code});
    tell_altered();
}

// The name of the skin chosen, as the settings hold it.
std::string Options::skin() const { return settings_->get(preset::look::skin); }

// Chooses the skin `name`; a skin tried gives way to it.
void Options::set_skin(std::string_view name) {
    settle(preset::look::skin, std::string{name});
    try_skin(std::nullopt);
    tell_altered();
}

// Whether twa draws with Unicode characters where the terminal has them; without, letters only
// (ASCII) everywhere, frames and bars too.
bool Options::unicode() const { return settings_->get(preset::look::unicode); }

// Draws with Unicode characters (`on`) or letters only.
void Options::set_unicode(bool on) {
    settle(preset::look::unicode, on);
    tell_altered();
}

// Shows the skin `name` on trial, not chosen and not kept, or none again (`SkinTried` on a change).
void Options::try_skin(std::optional<std::string> name) {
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
void Options::settle(tal::Setting<T> one, const T& value) {
    if (value == settings_->builtin(one)) settings_->reset(one);
    else settings_->set(one, value);
}

// Tells `OptionsAltered`.
void Options::tell_altered() const {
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

    made->take_id(record);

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

// Shows the part `one` from now on, the removal of a library forgotten (`removal`); a change
// tells `Restated`.
void OptionsCard::set_part(OptionsPart one) {
    if (one == part_) return;

    part_ = one;
    removal_ = false;

    Restated made;

    tell(made);
}

// Shows the library of `folder` of `files` in the part of the library, as the folder of the active
// pane; a change tells `Restated`.
void OptionsCard::place(tal::Port<tal::fs::Files> files, tal::Path folder) {
    if (folder_ && folder_->same(folder)) return;

    files_ = std::move(files);
    folder_ = std::move(folder);

    Restated made;

    tell(made);
}

// The library of the folder shown looked at again, as one was removed (`Restated`).
// Whether the part of the library is shown for the removal of its library, asked elsewhere (Del on
// its `.twa`): the part says how it goes and stands on its button; another part forgets it. A
// change tells `Restated`.
void OptionsCard::set_removal(bool asked) {
    if (asked == removal_) return;

    removal_ = asked;

    Restated made;

    tell(made);
}

void OptionsCard::relook() {
    Restated made;

    tell(made);
}

// The places of the network kept in this computer, as the part "Network" shows them; the views
// hear `Restated` when they changed.
void OptionsCard::keep_places(std::vector<tal::fs::Share> places) {
    if (places == kept_) return;

    kept_ = std::move(places);

    Restated made;

    tell(made);
}

// Asks for the place `one` to be forgotten (`PlaceForgetAsked`).
void OptionsCard::forget(const tal::fs::Share& one) const {
    PlaceForgetAsked asked{one};

    tell(asked);
}

// Tells `OptionAsked`: the program is to change the option `what` for `id` (a key or a rule).
void OptionsCard::ask(OptionAsked::What what, std::string id) const {
    OptionAsked made{what, std::move(id)};

    tell(made);
}

}
