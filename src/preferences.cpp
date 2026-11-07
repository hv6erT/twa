#include "twa/preferences.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/float.hpp"
#include "talcite/frame.hpp"
#include "talcite/fs.hpp"
#include "talcite/grid.hpp"
#include "talcite/line.hpp"
#include "talcite/list.hpp"
#include "talcite/listitem.hpp"
#include "talcite/modals.hpp"
#include "talcite/row.hpp"
#include "talcite/scroll.hpp"
#include "talcite/shape.hpp"
#include "talcite/skin.hpp"
#include "talcite/span.hpp"
#include "twa/event.hpp"
#include "twa/lang.hpp"
#include "twa/order.hpp"
#include "twa/panel.hpp"
#include "twa/setting.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"
#include "twa/shortcuts.hpp"
#include "twa/strokedialog.hpp"
#include "contents.hpp"
#include "dialogs.hpp"
#include "hotkey.hpp"
#include "query.hpp"
#include "sights.hpp"
#include "assignments.hpp"
#include "pacing.hpp"
#include "stocks.hpp"
#include "strokes.hpp"
#include "text.hpp"

namespace twa::ui {

// The options window: Find and the list of sections on the left, a thin line, the page on the
// right, and under a line across the window the hint and the buttons. It is built from `Setting<T>`
// nodes and knows about the settings only what the table of pages below says: which section, which
// keys, of what type, with what word lists and ranges, under which labels from `Lang`. This is
// knowledge of the interface: `Settings` does not have it and does not get it; the store knows the
// values, the window knows how to show them. Adding a setting to the window is one row in that
// table.
//
// All nodes are created once, on opening, for all sections, because the draft lives in the nodes
// and a person moves between pages and comes back; a page is only a matter of attaching the nodes
// of its blocks under the column. `apply()` and `revert()` go over all nodes, and Find over all
// settings, with the table of contents and the search the help has too (`Contents`, `Query`). The
// nodes do not duplicate values: they read them from their controls, and the defaults from the
// store.
//
// The page follows the arrow on the list at once (a `ScrollEvent` from the list), without Enter:
// the list of sections is a table of contents, not a menu. Esc means Cancel: `revert()` and close.
//
// Above the page stands one line on what it is for, in the `twa.hint` role. Every page lays its
// rows in the same grid (setting.cpp), so the labels and the controls stand in the same columns
// whichever page is shown; a heading opens a group, with an empty row before it. The hint line
// speaks of the focused setting: its default and the range of a number, or why it is marked.
//
// The Libraries page holds no list of libraries: a library is a directory with `.twa`, and its own
// settings are changed in its own window. The page holds how the panel behaves in libraries and
// what new libraries start with (the tidying mode and the trash period, copied into a library when
// it is founded, so changing them here changes no library that exists).
//
// The settings window does not write. It reads from the `const Settings&` it got on opening
// (current values, defaults, `revert`), and confirms only in the sense that it closes through OK
// (`changed`). The screen that holds the `Settings&` applies the changes: it calls `apply(into)`,
// and the window then goes over the nodes and each writes its value. When and into what is up to
// the screen.

namespace {

enum class Kind : std::uint8_t { flag, number, secret, choice, list, keys, heading, remark, stocks, programs };

// One row of the table of pages: the key in the section, the type, and what the type needs: a range
// for a number, a list of values with labels for a choice, a dictionary for a word list (without a
// dictionary the list takes any text). The field label and the section title come from `Lang` under
// settings.<section>.<key> and settings.<section>, so they are not in the table.
//
// `Offered` says where the values of a choice and the words of a list come from. It names the
// source rather than holding a function, so the table stays data, and `offered` builds the list
// only when the window is built. Skins and languages lie on the disk, so the window does not read
// them: it gets ready lists (`Offers`) from the screen, which read them on the pool.
enum class Offered : std::uint8_t {
    none, skins, languages, tongues, colors, glyphs, orders, columns, saves, drops, films, music, recognitions, tidies, pictures,
    sizes, units, prefixes, scans, carets, trees
};

// An entry lives under its block's section, or one level deeper, under `inner`: the keys of the
// editor are shortcuts.editor.copy, and their labels settings.shortcuts.editor.copy. A heading
// opens a block (`Kind::heading`, its text under settings.<section>.<key>.title). The local bases
// of the sources (`Kind::stocks`) are no setting but a part of the page with their own heading and
// buttons (stocks.cpp), shown only when some source keeps a base; the programs of kinds of files
// (`Kind::programs`) are one list of rows (assignments.cpp). A number may have a unit after
// its field (`unit`, a key under settings.unit) and a word for a zero that means something of its
// own (`zero`, a key under settings: "no limit", "automatic"). A remark (`Kind::remark`, its text
// under settings.<section>.<key>) shows only while the draft of a setting that takes effect when
// sharing starts again (`restarts`) differs from what the settings hold.
struct Entry {
    std::string_view key;
    Kind kind;
    int least = 0;
    int most = 0;
    Offered offered = Offered::none;
    std::string_view inner = {};
    std::string_view unit = {};
    std::string_view zero = {};
    bool restarts = false;
};

// A block of one page: the page it stands on (`page`, its title and description under
// settings.<page>), the section of the store its entries live in, and the entries. A page may hold
// several blocks, even from different sections, one under the other.
struct Page {
    const char* page;
    const char* section;
    std::vector<Entry> entries;
};

// The keys of one screen on a page of their own: one field for every action, in the order of the
// settings. The field holds the written form of `Keys`, so what one types here is what stands in
// the file.
template <typename Action>
Page keyed(const char* page) {
    Page made{page, "shortcuts", {}};

    for (const Action act : Keys<Action>::acts())
        made.entries.push_back({Keys<Action>::name(act), Kind::keys, 0, 0, Offered::none, Keys<Action>::branch()});

    return made;
}

// Labels beside values for lists written into the program: the value goes to the store, the label
// to the screen.
std::pair<std::vector<std::string>, std::vector<std::string>> labeled(
    const char* branch, std::initializer_list<std::pair<const char*, const char*>> these) {
    const Lang& said = Lang::instance();

    std::vector<std::string> values;
    std::vector<std::string> labels;

    for (const auto& [value, key] : these) {
        values.emplace_back(value);
        labels.push_back(said.get(branch, key));
    }

    return {std::move(values), std::move(labels)};
}

// A list whose labels are the values themselves.
std::pair<std::vector<std::string>, std::vector<std::string>> plain(std::vector<std::string> these) {
    return {these, these};
}

// The list of languages with `auto` at the top, shown as "System": the system language, matched at
// start (`Lang::read`, `Lang::spoken`). The rest go under their own names.
std::pair<std::vector<std::string>, std::vector<std::string>> systemic(std::vector<std::string> these) {
    std::vector<std::string> labels = these;

    these.insert(these.begin(), "auto");
    labels.insert(labels.begin(), Lang::instance().get("options", "system"));

    return {std::move(these), std::move(labels)};
}

// The program's languages: the code in the settings, and on the list the name in its own language
// with the code in parentheses, "Deutsch (de-DE)", or the code alone when the file has no name.
std::pair<std::vector<std::string>, std::vector<std::string>> voiced(const std::vector<Spoken>& these) {
    std::vector<std::string> codes;

    for (const Spoken& one : these) codes.push_back(one.code);

    auto [values, labels] = systemic(codes);

    for (std::size_t at = 0; at < these.size(); ++at)
        if (!these[at].name.empty()) labels[at + 1] = these[at].name + " (" + these[at].code + ")";

    return {std::move(values), std::move(labels)};
}

// The languages of descriptions from the sources, written the way the sources want them: language
// and country ("pl-PL"), because TMDB tells apart, for example, the Portuguese of Portugal and of
// Brazil. Each goes under its own name with the code, as the languages of the program do,
// "Deutsch (de-DE)": the name in its own language needs no translation, and the code tells the two
// Englishes apart. The list is a choice to start with, not a limit: a value outside it, written in
// the file, joins the list under its code.
std::pair<std::vector<std::string>, std::vector<std::string>> tongues() {
    static constexpr std::array<std::pair<const char*, const char*>, 18> known{{
        {"pl-PL", "Polski"},     {"en-US", "English"},   {"en-GB", "English"},    {"de-DE", "Deutsch"},
        {"fr-FR", "Français"},   {"es-ES", "Español"},   {"it-IT", "Italiano"},   {"pt-PT", "Português"},
        {"pt-BR", "Português"},  {"cs-CZ", "Čeština"},   {"sk-SK", "Slovenčina"}, {"uk-UA", "Українська"},
        {"ru-RU", "Русский"},    {"sv-SE", "Svenska"},   {"nl-NL", "Nederlands"}, {"ja-JP", "日本語"},
        {"zh-CN", "简体中文"},   {"ko-KR", "한국어"},
    }};

    std::vector<std::string> codes;

    for (const auto& [code, name] : known) codes.emplace_back(code);

    auto [values, labels] = systemic(codes);

    for (std::size_t at = 0; at < known.size(); ++at)
        labels[at + 1] = std::string{known[at].second} + " (" + known[at].first + ")";

    return {std::move(values), std::move(labels)};
}

// The orders of the panel under the names the sort window gives them (`order_named`).
std::pair<std::vector<std::string>, std::vector<std::string>> orders() {
    std::vector<std::string> values;
    std::vector<std::string> labels;

    for (const auto& [order, word] : order_words()) {
        values.emplace_back(word);
        labels.push_back(order_named(order));
    }

    return {std::move(values), std::move(labels)};
}

// The columns a panel knows, under their names from `Lang` (columns.<key>), so the page speaks the
// language of the program rather than that of the settings file.
std::pair<std::vector<std::string>, std::vector<std::string>> columned() {
    const Lang& said = Lang::instance();

    std::vector<std::string> values = Panel::columns();
    std::vector<std::string> labels;

    for (const std::string& one : values) labels.push_back(said.get("columns", one));

    return {std::move(values), std::move(labels)};
}

// Sources under their names from `Lang` (sources.<id>, "TMDB", "IMDb"); a source the language files
// do not name, such as one added later, stands under its id.
std::pair<std::vector<std::string>, std::vector<std::string>> sourced(const std::vector<std::string>& ids) {
    const Lang& said = Lang::instance();

    std::vector<std::string> labels;

    for (const std::string& one : ids) {
        try {
            labels.push_back(said.get("sources", one));
        } catch (const std::out_of_range&) {
            labels.push_back(one);
        }
    }

    return {ids, std::move(labels)};
}

// The values and labels of a source; for a word list they are its dictionary, and the `none` source
// has no dictionary.
std::pair<std::vector<std::string>, std::vector<std::string>> offered(Offered one, const Offers& offers) {
    switch (one) {
        case Offered::none: return {};
        case Offered::skins: return plain(offers.skins);
        case Offered::languages: return voiced(offers.languages);
        case Offered::tongues: return tongues();
        case Offered::colors:
            return labeled("options",
                           {{"auto", "auto"}, {"mono", "mono"}, {"16", "ansi"}, {"256", "palette"}, {"rgb", "rgb"}});
        case Offered::glyphs: return labeled("options", {{"auto", "auto"}, {"ascii", "ascii"}, {"unicode", "unicode"}});
        case Offered::orders: return orders();
        case Offered::columns: return columned();
        case Offered::saves: return labeled("save", {{"safe", "safe"}, {"auto", "auto"}, {"direct", "direct"}});
        case Offered::carets: return labeled("caret", {{"block", "block"}, {"underline", "underline"}, {"bar", "bar"}});
        case Offered::drops: return labeled("drop", {{"place", "place"}, {"copy", "copy"}});
        case Offered::films: return sourced(offers.films);
        case Offered::music: return sourced(offers.music);
        case Offered::recognitions: return labeled("recognize", {{"ask", "ask"}, {"menu", "menu"}});
        case Offered::tidies: return labeled("tidy", {{"plan", "plan"}, {"certain", "certain"}});
        case Offered::pictures:
            return labeled("options", {{"pixels", "pixels"}, {"sextants", "sextants"}, {"blocks", "blocks"}});
        case Offered::sizes: return labeled("sizes", {{"long", "long"}, {"short", "short"}});
        case Offered::units: return labeled("units", {{"1024", "binary"}, {"1000", "decimal"}});
        case Offered::prefixes: return labeled("prefixes", {{"mc", "mc"}, {"norm", "norm"}});
        case Offered::trees: return labeled("trees", {{"dynamic", "dynamic"}, {"static", "static"}});
        case Offered::scans: return labeled("scan", {{"auto", "auto"}, {"ask", "ask"}, {"off", "off"}});
    }

    return {};
}

// The table of pages, in the order of the file. The Libraries page shows the `shelf` section. The
// keys get a page for each screen, grouped under one heading on the
// list of pages: a page of a group is named group.page. Word lists with a dictionary (the columns
// of the panel and the shelf, the sources of films and music) are chosen in a window, under the
// names of their words; a list without one (`share.blocked`) is chosen in an open window, where a
// word is typed.
//
// Pages exist only for what works: a setting whose feature is not there yet gets no row, and the
// log has no page at all.
std::vector<Page> tabled() {
    return {
        {"appearance",
         "appearance",
         {{"skin", Kind::choice, 0, 0, Offered::skins},
          {"language", Kind::choice, 0, 0, Offered::languages},
          {"colors", Kind::choice, 0, 0, Offered::colors},
          {"glyphs", Kind::choice, 0, 0, Offered::glyphs},
          {"pictures", Kind::choice, 0, 0, Offered::pictures},
          {"dropdown", Kind::flag},
          {"tips", Kind::flag}}},
        {"panel",
         "panel",
         {{"hidden", Kind::flag},
          {"scrollbar", Kind::flag},
          {"sort", Kind::choice, 0, 0, Offered::orders},
          {"reverse", Kind::flag},
          {"exact", Kind::flag},
          {"runnable", Kind::flag},
          {"columns", Kind::list, 0, 0, Offered::columns},
          {"sizes", Kind::choice, 0, 0, Offered::sizes},
          {"units", Kind::choice, 0, 0, Offered::units},
          {"prefixes", Kind::choice, 0, 0, Offered::prefixes},
          {"tree", Kind::choice, 0, 0, Offered::trees}}},
        {"panel", "panel", {{"popups", Kind::heading}, {"guard", Kind::number, 0, guard_most, Offered::none, {}, "ms"}}},
        {"panel",
         "terminal",
         {{"pane", Kind::heading},
          {"shown", Kind::flag},
          {"lines", Kind::number, 3, 1000, Offered::none, {}, "lines"},
          {"follow", Kind::flag},
          {"cursor", Kind::choice, 0, 0, Offered::carets},
          {"blink", Kind::flag}}},
        {"editor",
         "editor",
         {{"wrap", Kind::flag},
          {"scrollbar", Kind::flag},
          {"cursor", Kind::choice, 0, 0, Offered::carets},
          {"blink", Kind::flag},
          {"save", Kind::choice, 0, 0, Offered::saves}}},
        keyed<Act>("shortcuts.panels"),
        keyed<Deed>("shortcuts.editor"),
        keyed<Sight>("shortcuts.viewer"),
        keyed<Twig>("shortcuts.tree"),
        {"programs", "programs", {{"list", Kind::programs}}},
        {"libraries", "shelf", {{"view", Kind::heading}, {"only", Kind::flag}, {"columns", Kind::list, 0, 0, Offered::columns}}},
        {"libraries",
         "shelf",
         {{"incoming", Kind::heading},
          {"drop", Kind::choice, 0, 0, Offered::drops},
          {"recognize", Kind::choice, 0, 0, Offered::recognitions}}},
        {"libraries",
         "shelf",
         {{"fresh", Kind::heading},
          {"tidy", Kind::choice, 0, 0, Offered::tidies},
          {"trash_days", Kind::number, 0, shelf::max_trash_days, Offered::none, {}, "days"},
          {"recheck_days", Kind::number, 0, shelf::max_recheck_days, Offered::none, {}, "days"}}},
        {"libraries",
         "shelf",
         {{"safety", Kind::heading},
          {"confirm_erase", Kind::flag},
          {"least_room", Kind::number, 0, 1000000, Offered::none, {}, "mb"}}},
        {"metadata",
         "metadata",
         {{"results", Kind::number, 1, 50},
          {"pictures", Kind::flag},
          {"language", Kind::choice, 0, 0, Offered::tongues},
          {"fallback", Kind::choice, 0, 0, Offered::tongues},
          {"films", Kind::list, 0, 0, Offered::films},
          {"music", Kind::list, 0, 0, Offered::music},
          {"stocks", Kind::stocks}}},
        {"share", "share", {{"autostart", Kind::flag}, {"scan", Kind::choice, 0, 0, Offered::scans}}},
        {"share",
         "share",
         {{"incoming", Kind::heading}, {"blocked", Kind::list}, {"largest", Kind::number, 0, 100000, Offered::none, {}, "gb", "unlimited"}}},
        {"share",
         "share",
         {{"network", Kind::heading},
          {"port", Kind::number, 0, 65535, Offered::none, {}, {}, "automatic", true},
          {"limit", Kind::number, 0, 10000000, Offered::none, {}, {}, "unlimited"},
          {"discovery", Kind::list, 0, 0, Offered::none, {}, {}, {}, true},
          {"restart", Kind::remark}}},
        {"keys", "keys", {{"tmdb", Kind::secret}}},
    };
}

// A node without its type: the window treats all of them alike through `Knob` (apply and revert),
// and only whoever built it knows its type.
struct Made {
    std::string page;
    std::string section;
    std::string key;
    std::string label;
    std::shared_ptr<Knob> node;
};

// A field of the keys page with its action, for the checks of the draft (`Preferences::checked`).
template <typename Action>
struct Keyed {
    Action act;
    std::shared_ptr<Setting<std::string>> node;
};

// The fields of the keys page, one list for each screen.
struct Keyboards {
    std::vector<Keyed<Act>> panels;
    std::vector<Keyed<Deed>> editor;
    std::vector<Keyed<Sight>> viewer;
    std::vector<Keyed<Twig>> tree;
};

// Adds a field to the list of its screen, when the name is one of that screen's actions.
template <typename Action>
void enlisted(std::vector<Keyed<Action>>& into, std::string_view name, const std::shared_ptr<Setting<std::string>>& node) {
    if (const std::optional<Action> act = Keys<Action>::named(name)) into.push_back({*act, node});
}

// The label of an entry in the language file: settings.section.key, one level deeper for an entry
// under an inner level, and a heading's title under its group.
std::string labeled(const Lang& said, const Page& page, const Entry& one) {
    if (one.kind == Kind::heading) return said.get("settings", page.section, one.key, "title");

    if (!one.inner.empty()) return said.get("settings", page.section, one.inner, one.key);

    return said.get("settings", page.section, one.key);
}

// A text of a page from `Lang`: settings.<page>.<what>, and for a page of a group
// ("shortcuts.panels") settings.shortcuts.panels.<what>.
const std::string& paged_as(const Lang& said, std::string_view page, const char* what) {
    const std::size_t dot = page.find('.');

    if (dot == std::string_view::npos) return said.get("settings", page, what);

    return said.get("settings", page.substr(0, dot), page.substr(dot + 1), what);
}

// Gives the choice under appearance.key the list that came after the window opened. The choice
// keeps what is chosen in it now, also a value the window did not know yet.
void relisted(const std::vector<Made>& all, std::string_view key, Offered kind, const Offers& offers) {
    for (const Made& one : all) {
        if (one.section != "appearance" || one.key != key) continue;

        if (const auto node = std::dynamic_pointer_cast<Setting<std::string>>(one.node)) {
            auto [values, labels] = offered(kind, offers);

            node->options(std::move(values), std::move(labels));
        }

        return;
    }
}


// The keys of one screen as its fields have them now, read as the screen would read them: the
// draft goes into settings of its own, so nothing reaches the real ones before OK, and a field
// that cannot be read stays out of it, as the screen would ignore it too.
template <typename Action>
Keys<Action> drafted(const std::vector<Keyed<Action>>& fields) {
    Settings draft{std::filesystem::path{}};

    for (const Keyed<Action>& one : fields)
        if (Keys<Action>::readable(one.act, one.node->value())) one.node->apply(draft);

    return Keys<Action>::read(draft);
}

// The alternatives of a written value, apart: "Ins, Ctrl+T" gives two. The separator is a comma
// with a space, as `Keys::parsed` reads it, so "Ctrl+," stays one key.
std::vector<std::string> parted(std::string_view written) {
    std::vector<std::string> made;

    while (!written.empty()) {
        const std::size_t cut = written.find(", ");
        std::string one = trimmed(written.substr(0, cut));

        if (!one.empty()) made.push_back(std::move(one));

        if (cut == std::string_view::npos) break;

        written.remove_prefix(cut + 2);
    }

    return made;
}

// Whether a written alternative (a key, a chord or a gesture) cannot live beside the recorded
// shortcut: the rule of the settings (`Keys::collide`), and the same gesture.
template <typename Action>
bool clashing(std::string_view part, const typename StrokeDialog<Action>::Answer& made) {
    if (made.gesture.has_value()) {
        const std::optional<std::vector<Gesture>> one = Keys<Action>::gestured(part);

        return one.has_value() && one->size() == 1 && one->front() == *made.gesture;
    }

    const std::optional<std::vector<Chord>> one = Keys<Action>::parsed(part);

    return made.chord.has_value() && one.has_value() && one->size() == 1 && Keys<Action>::collide(one->front(), *made.chord);
}

// Writes the recorded shortcut into the field of its action, after what the field has: "auto"
// gives way to the keys behind it, so the language's key stays beside the new one. Replace first
// takes what clashes with it out of every field of the screen, the action's own included (a key
// that would begin its new chord); a field that loses its last key leaves its action in the menu
// only. Each changed field notifies as any change from the program does, so the page checks the
// keys again.
template <typename Action>
void recorded(const std::vector<Keyed<Action>>& fields, Action act, const typename StrokeDialog<Action>::Answer& made) {
    const Keys<Action> keys = drafted(fields);
    const std::string stroke = made.gesture.has_value() ? Keys<Action>::written(*made.gesture) : Keys<Action>::written(*made.chord);

    for (const Keyed<Action>& one : fields) {
        const std::string now = trimmed(one.node->value());

        std::vector<std::string> kept;
        bool dropped = false;

        for (std::string& part : parted(now == "auto" ? keys.listed(one.act) : now)) {
            if (made.replacing && clashing<Action>(part, made)) dropped = true;
            else kept.push_back(std::move(part));
        }

        if (one.act == act) kept.push_back(stroke);

        if (one.act == act || dropped) one.node->value(joined(kept));
    }
}

// Opens the window that records a shortcut for the field that asked (`RecordEvent`), when it is a
// field of this screen's keys, and says whether it was. The window gets the keys as the page has
// them now; Set or Replace writes the answer into the fields (`recorded`). The window holds the
// page weakly: it stands above the options window, which could go first when the program ends.
template <typename Action>
bool recording(talcite::ui::Node& near, const std::vector<Keyed<Action>>& fields, const talcite::ui::Handler* asked) {
    const auto found = std::find_if(fields.begin(), fields.end(), [asked](const Keyed<Action>& one) { return one.node.get() == asked; });

    if (found == fields.end()) return false;

    talcite::ui::Modals* modals = layered(near);

    if (modals == nullptr) return true;

    const auto window = std::make_shared<StrokeDialog<Action>>(found->act, drafted(fields));
    const std::weak_ptr<StrokeDialog<Action>> weak = window;

    window->keep(window->template on<talcite::ui::CloseEvent>([weak, page = near.weak_from_this(), &fields, act = found->act](talcite::ui::CloseEvent&) {
        const auto kept = weak.lock();
        const auto alive = page.lock();

        if (kept && alive && kept->answer().has_value()) recorded(fields, act, *kept->answer());

        return false;
    }));

    modals->open(window);
    window->begin();

    return true;
}
}

// The settings that take effect when sharing starts again, by type, and the remarks that say so
// while their draft differs from what the settings hold (`Preferences::remarked`).
struct Restarting {
    std::vector<std::shared_ptr<Setting<int>>> numbers;
    std::vector<std::shared_ptr<Setting<std::vector<std::string>>>> lists;
    std::vector<std::shared_ptr<Remark>> remarks;
};

struct Preferences::Held {
    const Settings& settings;

    std::vector<std::string> sections;
    std::vector<Made> all;

    std::shared_ptr<Contents> contents;
    std::shared_ptr<talcite::ui::Field> find;
    std::shared_ptr<talcite::ui::Span> title;
    std::shared_ptr<talcite::ui::Column> page;
    std::shared_ptr<talcite::ui::Scroll> scrolled;
    std::shared_ptr<talcite::ui::Span> hint;
    Knob* aimed = nullptr;

    Keyboards keyed;
    Restarting restarting;
    std::map<const Knob*, std::string> warned;
    std::map<const Knob*, std::string> chorded;
    std::vector<std::size_t> hits;
    bool partly = false;

    std::string shown;
    std::string found;
    bool changed = false;
    std::optional<std::string> stocked;

    explicit Held(const Settings& given) : settings(given) {}
};

namespace {

// A `Setting<T>` node for one entry of the table, bound to the key section.key, or
// section.inner.key for an entry under an inner level.
template <typename T>
std::shared_ptr<Setting<T>> made(const Settings& from, const Page& page, const Entry& one, const std::string& label) {
    std::vector<std::string> road{page.section};

    if (!one.inner.empty()) road.emplace_back(one.inner);

    road.emplace_back(one.key);

    return std::make_shared<Setting<T>>(from, label, std::move(road));
}

}

// Builds the whole window: the nodes for every page, the layout, the buttons and the handlers, and
// shows the first section.
Preferences::Preferences(const Settings& settings, Offers offers) : kept_(std::make_unique<Held>(settings)) {
    const Lang& said = Lang::instance();

    // Nodes for all pages. Each lays its row in the grid of the settings, so the controls of every
    // page stand in one column without the window measuring the labels.
    for (const Page& page : tabled()) {
        if (std::find(kept_->sections.begin(), kept_->sections.end(), page.page) == kept_->sections.end())
            kept_->sections.emplace_back(page.page);

        for (const Entry& one : page.entries) {
            if (one.kind == Kind::heading) {
                kept_->all.push_back(Made{page.page, page.section, {}, {}, std::make_shared<Heading>(labeled(said, page, one))});

                continue;
            }

            if (one.kind == Kind::remark) {
                const auto said_here = std::make_shared<Remark>(said.get("settings", page.section, std::string{one.key}));

                kept_->restarting.remarks.push_back(said_here);
                kept_->all.push_back(Made{page.page, page.section, std::string{one.key}, {}, said_here});

                continue;
            }

            if (one.kind == Kind::programs) {
                kept_->all.push_back(Made{page.page, page.section, std::string{one.key}, labeled(said, page, one),
                                          std::make_shared<Assignments>(settings)});

                continue;
            }

            if (one.kind == Kind::stocks) {
                if (!offers.stocked.empty())
                    kept_->all.push_back(Made{page.page, page.section, std::string{one.key}, labeled(said, page, one),
                                              std::make_shared<Stocks>(offers.stocked, offers.restocks)});

                continue;
            }

            const std::string label = labeled(said, page, one);

            std::shared_ptr<Knob> node;

            switch (one.kind) {
                case Kind::heading: break;
                case Kind::remark: break;
                case Kind::stocks: break;
                case Kind::programs: break;
                case Kind::flag: node = made<bool>(settings, page, one, label); break;
                case Kind::number: {
                    const auto shaped = made<int>(settings, page, one, label);

                    shaped->range(one.least, one.most);

                    if (!one.unit.empty()) shaped->unit(std::string{one.unit});

                    if (!one.zero.empty()) shaped->zero(said.get("settings", std::string{one.zero}));

                    if (one.restarts) kept_->restarting.numbers.push_back(shaped);

                    node = shaped;
                    break;
                }
                case Kind::secret: {
                    const auto shaped = made<std::string>(settings, page, one, label);

                    shaped->concealed(true);
                    node = shaped;
                    break;
                }
                case Kind::choice: {
                    const auto shaped = made<std::string>(settings, page, one, label);
                    auto [values, labels] = offered(one.offered, offers);

                    shaped->options(std::move(values), std::move(labels));
                    node = shaped;
                    break;
                }
                case Kind::list: {
                    const auto shaped = made<std::vector<std::string>>(settings, page, one, label);
                    auto [values, labels] = offered(one.offered, offers);

                    shaped->options(std::move(values), std::move(labels));

                    if (one.restarts) kept_->restarting.lists.push_back(shaped);

                    node = shaped;
                    break;
                }
                case Kind::keys: {
                    const auto shaped = made<std::string>(settings, page, one, label);

                    shaped->recordable(true);

                    if (one.inner == Keys<Act>::branch()) enlisted(kept_->keyed.panels, one.key, shaped);
                    if (one.inner == Keys<Deed>::branch()) enlisted(kept_->keyed.editor, one.key, shaped);
                    if (one.inner == Keys<Sight>::branch()) enlisted(kept_->keyed.viewer, one.key, shaped);
                    if (one.inner == Keys<Twig>::branch()) enlisted(kept_->keyed.tree, one.key, shaped);

                    node = shaped;
                    break;
                }
            }

            // Find matches the path of the file too, so the keys answer to "editor.copy" as well.
            const std::string key =
                one.inner.empty() ? std::string{one.key} : std::string{one.inner} + "." + std::string{one.key};

            kept_->all.push_back(Made{page.page, page.section, key, label, node});
        }
    }

    // Layout: Box, Frame, Column{ Box{ Row{ Contents, line, Column{ title, Scroll{ page } } } },
    // line, hint, buttons }. The outer `Box` is necessary, as in the help: the overlay
    // computes the box from the child's wish. The page sits in a scroller with a bar, and the focus
    // from Tab and the arrows follows the field by itself.
    const auto whole = std::make_shared<talcite::ui::Column>();

    // Width as in the help: up to eighty columns, with a margin from the edge. The height stays the
    // same on every page, that of the tallest one, so the window does not jump up and down while
    // the pages are turned. The tallest page is the keys page, longer than any screen, so the
    // window takes the height of the room less a margin, and a shorter page leaves empty rows at
    // its bottom.
    const talcite::ui::Box::Wish wish = [](talcite::ui::Size room) {
        return talcite::ui::Size{std::min(80, room.wide - 8), std::max(room.high - 2, 6)};
    };

    const auto box = std::make_shared<talcite::ui::Box>(wish);
    const auto frame = std::make_shared<talcite::ui::Frame>(
        said.get("settings", "title"), talcite::ui::FrameShape{talcite::ui::Border::twin});

    const auto middle = std::make_shared<talcite::ui::Row>();

    // The table of the pages (`Contents`, shared with the help): Find, a row for a word about the
    // search, and the list of sections, the pages of a group indented under its heading.
    std::vector<Contents::Topic> topics;

    for (const std::string& one : kept_->sections) {
        const std::size_t dot = one.find('.');
        const std::string head = dot == std::string::npos ? std::string{} : one.substr(0, dot);

        topics.push_back({one, paged_as(said, one, "title"), head.empty() ? std::string{} : said.get("settings", head, "title")});
    }

    kept_->contents = std::make_shared<Contents>(said.get("contents", "find"), std::vector<std::string>{}, std::move(topics));
    kept_->find = kept_->contents->find();

    const std::shared_ptr<Contents>& left = kept_->contents;

    const auto right = std::make_shared<talcite::ui::Column>();

    // Above the page stands one line on what it is for, not its name, which is already visible
    // marked on the list. It stands where the labels begin, past the margin of the marks, dimmed
    // like a hint; an empty row parts it from the settings, level with the one that parts Find from
    // the list.
    kept_->title = std::make_shared<talcite::ui::Span>(std::string{});
    kept_->title->role("twa.hint");
    kept_->title->elide(talcite::ui::Elide::right);
    kept_->page = std::make_shared<talcite::ui::Column>();

    const auto titled = std::make_shared<talcite::ui::Row>();

    titled->children().add(std::make_shared<talcite::ui::Box>(talcite::ui::Size{1, 1}));
    titled->children().add(kept_->title);

    // A bar only when the page does not fit: short pages have nothing to scroll.
    const auto scrolled =
        std::make_shared<talcite::ui::Scroll>(talcite::ui::Axis::vertical, talcite::ui::ScrollShape{true, true});

    scrolled->children().add(kept_->page);
    kept_->scrolled = scrolled;

    right->children().add(titled);
    right->children().add(std::make_shared<talcite::ui::Blank>(talcite::ui::Size{0, 1}));
    right->children().add(scrolled);

    // The right part takes all the remaining width: the bar, when there is one, stands by the
    // window's frame, not right after the widest field of the page, and does not jump when a page
    // has other fields.
    const std::weak_ptr<talcite::ui::Column> righted = right;

    const auto stretched = std::make_shared<talcite::ui::Box>([righted](talcite::ui::Size room) {
        const auto kept = righted.lock();

        return talcite::ui::Size{room.wide, kept ? kept->wants(room).high : room.high};
    });

    stretched->children().add(right);

    middle->children().add(left);
    middle->children().add(std::make_shared<Upright>());
    middle->children().add(std::make_shared<talcite::ui::Box>(talcite::ui::Size{1, 1}));
    middle->children().add(stretched);

    // A scroller wants as much as it gets, and a column gives to its children in turn, so a tall
    // page would push the buttons past the frame. The middle therefore sits in a box that takes
    // what is left minus three rows: the line, the hint and the buttons. A short page leaves its
    // empty rows there, so the hint and the buttons stand at the bottom of the window on every
    // page. `room` in the wish is the free space from the column, so the box knows how much is left
    // even though it knows nothing about the siblings below.
    const auto bounded = std::make_shared<talcite::ui::Box>(
        [](talcite::ui::Size room) { return talcite::ui::Size{room.wide, std::max(room.high - 3, 0)}; });

    bounded->children().add(middle);

    // The bottom as in every form: the hint on its own line, the buttons centered below it.
    const auto bottom = std::make_shared<talcite::ui::Row>(1);

    // The default of a long list may not fit on the line; it ends with an ellipsis rather than a
    // cut.
    kept_->hint = std::make_shared<talcite::ui::Span>(said.get("settings", "hint"));
    kept_->hint->role("twa.hint");
    kept_->hint->elide(talcite::ui::Elide::right);

    const auto ok = std::make_shared<talcite::ui::Button>(said.get("dialog", "ok", "text"));
    const auto cancel = std::make_shared<talcite::ui::Button>(said.get("dialog", "cancel", "text"));

    for (const auto& [button, key] : {std::pair{ok, "ok"}, std::pair{cancel, "cancel"}}) {
        hotkeyed(button->keys(), said.get("dialog", key, "key"));
    }

    ok->primary(true);

    bottom->children().add(ok);
    bottom->children().add(cancel);

    const auto centered = std::make_shared<talcite::ui::Center>();

    centered->children().add(bottom);

    // A thin line across the window parts the pages from what speaks of them and closes the window.
    const auto across = std::make_shared<talcite::ui::Line>();

    across->role("twa.frame");

    whole->children().add(bounded);
    whole->children().add(across);
    whole->children().add(kept_->hint);
    whole->children().add(centered);

    frame->children().add(whole);
    box->children().add(frame);
    children().add(box);

    // OK waits while some keys cannot be read: the window shows the field and says why
    // (`readable`).
    keep(ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        if (!readable()) return true;

        kept_->changed = true;
        close();

        return true;
    }));

    keep(cancel->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        revert();
        close();

        return true;
    }));

    keep(helpful(*this, "options"));

    keep(on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::escape) return false;

        // Esc in a Find field with text first clears the filter; a second Esc closes.
        if (!kept_->found.empty()) {
            kept_->find->text({});
            find({});

            return true;
        }

        revert();
        close();

        return true;
    }));

    // Download, Refresh or Stop beside a local base: the window remembers the source and closes as
    // after OK, because two windows at once make no sense; the screen applies the draft and then
    // starts or stops the build.
    keep(on<StockEvent>([this](StockEvent& what) {
        const auto kept = shared_from_this();

        kept_->stocked = what.id();
        kept_->changed = true;

        close();

        return true;
    }));

    // An arrow on the list switches the page; typing in Find switches to the list of matches.
    keep(kept_->contents->list()->on<talcite::ui::ScrollEvent>([this](talcite::ui::ScrollEvent&) {
        if (const std::optional<std::string> page = kept_->contents->pointed(); page && *page != kept_->shown) show(*page);

        return false;
    }));

    // The focus is on a control, and the setting above it is the one the hint line speaks of
    // (`hinted`) and whose label is lit, so we go up to it and find it among the nodes of the
    // window. A change of value (Ctrl+D too) checks the keys again and updates the text, always for
    // the focused setting, whichever one changed.
    keep(on<talcite::ui::FocusEvent>([this](talcite::ui::FocusEvent& what) {
        const talcite::ui::Node* one = dynamic_cast<const talcite::ui::Node*>(what.target());

        while (one != nullptr && one != this && dynamic_cast<const Knob*>(one) == nullptr) one = one->parent();

        Knob* now = nullptr;

        for (const Made& each : kept_->all)
            if (each.node.get() == one) now = each.node.get();

        if (now != kept_->aimed) {
            if (kept_->aimed != nullptr) kept_->aimed->lit(false);

            if (now != nullptr) now->lit(true);

            kept_->aimed = now;
        }

        hinted();

        return false;
    }));

    keep(on<SettingEvent>([this](SettingEvent&) {
        checked();
        remarked();
        hinted();

        return false;
    }));

    // The button after a field of keys, or Ctrl+K in it, records a shortcut (`recording`).
    keep(on<RecordEvent>([this](RecordEvent& what) {
        const talcite::ui::Handler* asked = what.target();

        (void)(recording(*this, kept_->keyed.panels, asked) || recording(*this, kept_->keyed.editor, asked) ||
               recording(*this, kept_->keyed.viewer, asked) || recording(*this, kept_->keyed.tree, asked));

        return true;
    }));

    // On opening the focus lands on Find, the first taker, and that is intended: letters go
    // straight into the search, as in any settings window with a search field. The up and down
    // arrows in Find turn the pages (`handle`), and Enter means OK (below).
    keep(kept_->find->on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent&) {
        if (kept_->find->text() != kept_->found) find(kept_->find->text());

        return false;
    }));

    // Talcite announces Enter in Find as a `SubmitEvent`, and the handler presses OK, so the action
    // lives in one place, the button's handler. Only Find does this: Enter in the fields of the
    // pages confirms nothing.
    keep(kept_->find->on<talcite::ui::SubmitEvent>([&pressed = *ok](talcite::ui::SubmitEvent&) {
        pressed.pick();

        return true;
    }));

    // A paste into Find updates the matches like typing does.
    keep(kept_->find->on<talcite::ui::PasteEvent>([this](talcite::ui::PasteEvent&) {
        if (kept_->find->text() != kept_->found) find(kept_->find->text());

        return false;
    }));

    checked();

    show(kept_->sections.front());
}

Preferences::~Preferences() = default;

namespace {

// Checks the draft of one screen's keys, as that screen would read it (`drafted`): a field that
// cannot be read, one that gives a key of the screen's own (`Keys::fixed`) and two actions that
// want one key get an exclamation mark, and `warned` says why. Each field also gets the word beside
// it.
template <typename Action>
void checked_keys(const std::vector<Keyed<Action>>& fields, std::map<const Knob*, std::string>& warned,
                  std::map<const Knob*, std::string>& chorded) {
    const Lang& said = Lang::instance();

    for (const Keyed<Action>& one : fields) {
        one.node->flagged(false);

        if (Keys<Action>::readable(one.act, one.node->value())) continue;

        const std::vector<std::string> own = Keys<Action>::fixed_in(one.node->value());

        warned[one.node.get()] =
            own.empty() ? filled(said.get("settings", "unread"), {one.node->value()}) : Keys<Action>::fixed_told(own);
    }

    const Keys<Action> keys = drafted(fields);

    // The label of an action, without the padding that aligns the fields.
    const auto named = [&said](Action act) {
        return said.get("settings", "shortcuts", Keys<Action>::branch(), Keys<Action>::name(act));
    };

    for (const typename Keys<Action>::Clash& one : keys.clashes()) {
        const std::string chord = one.gesture ? Keys<Action>::written(*one.gesture) : Keys<Action>::written(one.chord);

        for (const Keyed<Action>& each : fields) {
            if (each.act == one.kept)
                warned.try_emplace(each.node.get(), filled(said.get("settings", "kept"), {chord, named(one.lost)}));

            if (each.act == one.lost)
                warned.try_emplace(each.node.get(), filled(said.get("settings", "lost"), {chord, named(one.kept)}));
        }
    }

    for (const Keyed<Action>& one : fields)
        if (warned.contains(one.node.get())) one.node->flagged(true);

    // Beside the field, what it stands for when the text does not say: the key behind "auto", as
    // the language gives it and the clashes leave it, and a dash for an action without a key. Of
    // several keys the first stands there, as on the key bar; the room beside a field is short.
    constexpr const char* dash = "\xe2\x80\x94";

    // Find looks for a key as it works now, all of its keys: the written ones, or those behind
    // "auto".
    for (const Keyed<Action>& one : fields) {
        const std::string now = trimmed(one.node->value());

        if (now == "auto") {
            const std::string got = keys.shown(one.act);

            one.node->aside("(" + (got.empty() ? std::string{dash} : got) + ")");
        } else {
            one.node->aside(now.empty() ? std::string{dash} : std::string{});
        }

        chorded[one.node.get()] = now == "auto" ? keys.listed(one.act) : now;
    }
}

// The first field of one screen's keys that cannot be read, or null.
template <typename Action>
Setting<std::string>* unread(const std::vector<Keyed<Action>>& fields) {
    for (const Keyed<Action>& one : fields)
        if (!Keys<Action>::readable(one.act, one.node->value())) return one.node.get();

    return nullptr;
}

}

// Checks the drafts of the keys page, screen by screen (`checked_keys`); the hint line says why a
// field has its exclamation mark when the field has the focus.
void Preferences::checked() {
    kept_->warned.clear();

    checked_keys(kept_->keyed.panels, kept_->warned, kept_->chorded);
    checked_keys(kept_->keyed.editor, kept_->warned, kept_->chorded);
    checked_keys(kept_->keyed.viewer, kept_->warned, kept_->chorded);
    checked_keys(kept_->keyed.tree, kept_->warned, kept_->chorded);
}

// The remarks about settings that take effect when sharing starts again: shown while the draft of
// any of them differs from what the settings hold.
void Preferences::remarked() {
    const Restarting& kept = kept_->restarting;
    const Settings& from = kept_->settings;

    // Whether the draft of the setting differs from what the settings hold.
    const auto moved = [&from](const auto& one) {
        std::vector<std::string_view> road;

        for (const std::string& part : one->road()) road.emplace_back(part);

        using Value = std::decay_t<decltype(one->value())>;

        return one->value() != from.template get<Value>(std::span<const std::string_view>{road});
    };

    const bool differs = std::any_of(kept.numbers.begin(), kept.numbers.end(), moved) || std::any_of(kept.lists.begin(), kept.lists.end(), moved);

    for (const std::shared_ptr<Remark>& one : kept.remarks) one->shown(differs);
}

// The hint line for the focused setting: why it has an exclamation mark, when it has one, or what
// Ctrl+D would bring back, with the range of a number after it: "Ctrl+D restores the default: 750
// ms · from 0 to 5000 ms", and on a field of keys how to record one (Ctrl+K). A part of a page
// that is no single value, such as the list of programs, says its own keys (`Knob::hint`). The
// setting's own row has only a dot for a changed value, as the label and the control fill the
// window.
void Preferences::hinted() {
    const Lang& said = Lang::instance();

    if (const auto found = kept_->warned.find(kept_->aimed); found != kept_->warned.end()) {
        kept_->hint->text(found->second);

        return;
    }

    // A part of a page that is no single value says its own keys.
    if (const std::string own = kept_->aimed != nullptr ? kept_->aimed->hint() : std::string{}; !own.empty()) {
        kept_->hint->text(own);

        return;
    }

    const std::string fallback = kept_->aimed != nullptr ? kept_->aimed->fallback() : std::string{};
    const std::string scope = kept_->aimed != nullptr ? kept_->aimed->scope() : std::string{};

    std::string text = fallback.empty() ? said.get("settings", "hint") : filled(said.get("settings", "reverts"), {fallback});

    if (!scope.empty()) text += " · " + scope;

    if (kept_->chorded.contains(kept_->aimed)) text += " · " + said.get("settings", "record");

    kept_->hint->text(std::move(text));
}

// Whether every field of the keys page can be read. When one cannot, the window goes to its page,
// the field gets the focus and the hint line says what is wrong, so OK has nothing to save yet.
bool Preferences::readable() {
    Setting<std::string>* wrong = unread(kept_->keyed.panels);

    if (wrong == nullptr) wrong = unread(kept_->keyed.editor);
    if (wrong == nullptr) wrong = unread(kept_->keyed.viewer);
    if (wrong == nullptr) wrong = unread(kept_->keyed.tree);

    if (wrong == nullptr) return true;

    if (!kept_->found.empty()) find({});

    for (const Made& one : kept_->all)
        if (one.node.get() == wrong) show(one.page);

    wrong->focus();

    return false;
}

// The names of all sections, in the order of the pages.
std::vector<std::string> Preferences::sections() const { return kept_->sections; }

// The section whose page is shown.
const std::string& Preferences::shown() const { return kept_->shown; }

// Switches to the page of a section and marks it on the list; an unknown section changes nothing.
void Preferences::show(std::string_view section) {
    const auto found = std::find(kept_->sections.begin(), kept_->sections.end(), section);

    if (found == kept_->sections.end()) return;

    kept_->shown = *found;

    kept_->contents->show(kept_->shown);

    paged();
}

// The text being searched for; empty when a page is shown.
const std::string& Preferences::found() const { return kept_->found; }

// Searches all settings for the text (`Query`) and narrows the list of pages to those it found
// something on, the best first; empty text gives the whole list and the page back. A setting is
// searched in its label, in its terms (words people use for it, from the language file), in the
// title of its page, in its key in the settings file and, on the keys pages, in its keys as they
// work now, so "Ctrl+O" finds the action behind it. When no setting holds every word, those that
// hold some of them are found, and the line above them says so. The page shown stays: Esc gives it
// back, and the arrows in Find go from it to the pages found.
void Preferences::find(std::string text) {
    const Lang& said = Lang::instance();

    kept_->found = std::move(text);

    if (kept_->find->text() != kept_->found) kept_->find->text(kept_->found);

    kept_->hits.clear();

    if (kept_->found.empty()) {
        kept_->contents->only(std::nullopt);

        paged();

        return;
    }

    const Query query{kept_->found};

    struct Ranked {
        std::size_t at;
        Query::Score score;
    };

    std::vector<Ranked> whole;
    std::vector<Ranked> part;

    for (std::size_t at = 0; at < kept_->all.size(); ++at) {
        const Made& one = kept_->all[at];

        if (one.label.empty() || query.empty()) continue;

        // The keys of the screens have no terms: their labels name the actions already.
        const bool keyed = one.key.find('.') != std::string::npos;
        const std::string_view terms = keyed ? std::string_view{} : std::string_view{said.get("terms", "settings", one.section, one.key)};

        const auto chord = kept_->chorded.find(one.node.get());

        std::string text = paged_as(said, one.page, "title") + " " + one.section + "." + one.key;

        if (chord != kept_->chorded.end()) text += " " + chord->second;

        const Query::Score score = query.scored(one.label, terms, text);

        if (score.matched == 0) continue;

        (score.matched == query.words() ? whole : part).push_back({at, score});
    }

    const bool partly = whole.empty();
    std::vector<Ranked>& ranked = partly ? part : whole;

    std::stable_sort(ranked.begin(), ranked.end(), [](const Ranked& one, const Ranked& two) {
        if (one.score.matched != two.score.matched) return one.score.matched > two.score.matched;

        return one.score.weight > two.score.weight;
    });

    // The pages in the order of their best setting, and on each page its settings, best first.
    std::vector<std::string> pages;

    for (const Ranked& one : ranked)
        if (std::find(pages.begin(), pages.end(), kept_->all[one.at].page) == pages.end())
            pages.push_back(kept_->all[one.at].page);

    for (const std::string& page : pages)
        for (const Ranked& one : ranked)
            if (kept_->all[one.at].page == page) kept_->hits.push_back(one.at);

    kept_->contents->only(pages);
    kept_->partly = partly;

    paged();
}

// Rebuilds the right part: the page of a section or the list of what Find found. Nodes are
// reattached, not created, so the draft stays in them. A heading gets an empty row before it,
// unless it opens the page. The list of what was found gathers it under a heading for each page it
// stands on, as the node itself does not show its page, and stands with the heading of the page
// marked on the list at its top: the arrows in Find walk the pages found that way. A page starts at
// its top.
void Preferences::paged() {
    const Lang& said = Lang::instance();

    kept_->page->children().clear();

    // A group opens with an empty row, but not at the top of the page.
    const auto opened = [this](std::shared_ptr<talcite::ui::Node> node) {
        if (dynamic_cast<const Heading*>(node.get()) != nullptr && kept_->page->children().many() > 0)
            kept_->page->children().add(std::make_shared<talcite::ui::Blank>(talcite::ui::Size{0, 1}));

        kept_->page->children().add(std::move(node));
    };

    if (kept_->found.empty()) {
        kept_->title->text(paged_as(said, kept_->shown, "about"));

        for (const Made& one : kept_->all)
            if (one.page == kept_->shown) opened(one.node);

        kept_->scrolled->shift({0, 0});

        return;
    }

    // The line above says whether all words were found, some of them or none.
    const char* told = kept_->hits.empty() ? "none" : kept_->partly ? "partly" : nullptr;

    kept_->title->text(told == nullptr ? said.get("settings", "matches") : said.get("contents", told));

    // The rows above a node: the heights its elder siblings want at the width the scroller had.
    const int wide = std::max(kept_->scrolled->area().size.wide - 1, 1);

    const auto above = [this, wide] {
        int made = 0;

        for (const auto& one : kept_->page->children()) made += one->wants({wide, std::numeric_limits<int>::max() / 4}).high;

        return made;
    };

    std::string last;
    int top = 0;

    for (const std::size_t at : kept_->hits) {
        const Made& one = kept_->all[at];

        if (one.page != last) {
            const auto heading = std::make_shared<Heading>(paged_as(said, one.page, "title"));

            opened(heading);

            if (one.page == kept_->shown) top = above() - heading->wants({wide, 1}).high;
        }

        last = one.page;

        opened(one.node);
    }

    kept_->scrolled->shift({0, top});
}

// Values from the nodes into the store; the screen calls it after OK, because it holds the
// `Settings&`.
void Preferences::apply(Settings& into) const {
    for (const Made& one : kept_->all) one.node->apply(into);
}

// Whether the window was closed through OK. The screen asks after `CloseEvent`, because it cannot
// tell OK from Cancel itself, and it applies the changes and puts on the skin only after OK.
bool Preferences::changed() const { return kept_->changed; }

// The up and down arrows in Find turn the pages, to keep the list of sections at hand while the
// focus waits in the search. Here, in the window's own handling and not in a handler on the field,
// so that the arrow ends with the page: past the field the window would move the focus with it, as
// it does everywhere else on the pages.
bool Preferences::handle(talcite::ui::KeyEvent& what) {
    const talcite::ui::Code code = what.key().code();
    const bool arrow = code == talcite::ui::Code::up || code == talcite::ui::Code::down;

    if (!arrow || what.mods().shift || what.mods().ctrl || what.mods().alt || !kept_->find->focused())
        return talcite::ui::Dialog::handle(what);

    // While Find holds text, the arrows walk the pages it found something on, in the list's order.
    const std::vector<std::string> pages = kept_->found.empty() ? kept_->sections : kept_->contents->listed();

    if (pages.empty()) return true;

    const auto found = std::find(pages.begin(), pages.end(), kept_->shown);
    const bool down = code == talcite::ui::Code::down;
    const int many = static_cast<int>(pages.size());
    const int at = found == pages.end() ? (down ? -1 : 0) : static_cast<int>(found - pages.begin());
    const int next = ((at + (down ? 1 : -1)) % many + many) % many;

    show(pages[static_cast<std::size_t>(next)]);

    return true;
}

// The source whose local base the Metadata page asks to build or to stop building; nothing when the
// window was closed otherwise.
const std::optional<std::string>& Preferences::stocked() const { return kept_->stocked; }

// The list of skins, read on the pool after the window opened.
void Preferences::skinned(std::vector<std::string> skins) { relisted(kept_->all, "skin", Offered::skins, Offers{.skins = std::move(skins)}); }

// The languages of the program with their names, read on the pool after the window opened.
void Preferences::voiced(std::vector<Spoken> languages) {
    relisted(kept_->all, "language", Offered::languages, Offers{.languages = std::move(languages)});
}

// The state of a local base, read on the pool after the window opened.
void Preferences::restated(const std::string& id, shelf::Stock stock) {
    for (const Made& one : kept_->all)
        if (const auto node = std::dynamic_pointer_cast<Stocks>(one.node)) node->stated(id, stock);
}

// The program the screen's window chose for a kind of files on the Programs page.
void Preferences::programmed(Program one) {
    for (const Made& each : kept_->all)
        if (const auto node = std::dynamic_pointer_cast<Assignments>(each.node)) node->chosen(one);
}

// Brings every node back to the value in the settings, dropping the draft.
void Preferences::revert() {
    for (const Made& one : kept_->all) one.node->revert(kept_->settings);
}

}
