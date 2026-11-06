#include "cells.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <ctime>
#include <optional>
#include <string_view>
#include <utility>

#include "talcite/encoding.hpp"
#include "talcite/fs.hpp"
#include "twa/lang.hpp"
#include "twa/sizes.hpp"
#include "shelfwords.hpp"
#include "text.hpp"

namespace twa::ui::cells {

// The years of an identity as the screen says them: "2006", or "2001–2004" with an end other than
// the start; nothing without a year. Names on disk write the range with a plain hyphen
// (`ranged`), since a file name keeps to ASCII punctuation.
std::string years_of(const shelf::Years& one) {
    if (!one.from) return {};

    if (one.to && *one.to != *one.from) return std::to_string(*one.from) + "–" + std::to_string(*one.to);

    return std::to_string(*one.from);
}

// The title with its author before it, as an album has: "Pink Floyd — The Wall"; the title alone
// without one.
std::string authored(const shelf::Identity& one) { return one.by.empty() ? one.title : one.by + " — " + one.title; }

// A number with thousands separators, like size_trunc_sep in Midnight Commander: 1,234,567. Both
// the panel footer and the screen's overwrite dialog use it.
std::string grouped(std::uintmax_t much) {
    std::string made = std::to_string(much);

    for (int at = static_cast<int>(made.size()) - 3; at > 0; at -= 3)
        made.insert(static_cast<std::size_t>(at), ",");

    return made;
}

namespace {

using talcite::fs::Entry;
using talcite::fs::Kind;

// The columns come from the settings: `panel.columns` outside a shelf and `shelf.columns` on one,
// because a title column would be empty in an ordinary directory. Three are as in Midnight Commander
// (the name takes the remaining width, size and time are right-aligned with a fixed width), five
// come from the item's card, and one shows the lens state; an entry without an item has them empty.
// An unknown name in the list is dropped silently, and an empty list gives the three from Midnight
// Commander, because a panel without columns is no panel. Sorting stays by name, size and time;
// sorting by title is a separate matter. The headers come from `Lang`.
constexpr int sizing = 7;
constexpr int timing = 12;

struct Columned {
    std::string_view key;
    Column column;
    const char* header;
    int wide;
    talcite::ui::Justify justify;
    const char* section = "panel";
};

constexpr std::array<Columned, 9> columned{{
    {"name", Column::name, "name", 0, talcite::ui::Justify::left},
    {"size", Column::size, "size", sizing, talcite::ui::Justify::right},
    {"written", Column::modified, "time", timing, talcite::ui::Justify::right},
    {"title", Column::title, "title", 0, talcite::ui::Justify::left},
    {"year", Column::year, "year", 9, talcite::ui::Justify::right},
    {"genre", Column::genre, "genre", 16, talcite::ui::Justify::left},
    {"runtime", Column::runtime, "runtime", 5, talcite::ui::Justify::right},
    {"rated", Column::rated, "rated", 7, talcite::ui::Justify::left},
    {"state", Column::state, "lens", 1, talcite::ui::Justify::left},
}};

// The columns of the library's trash at its top, beside the name and the time: what made the
// entry and how long the trash still keeps it. `picked` knows them, but `names` does not, so no
// list in the options offers them.
constexpr std::array<Columned, 2> bin_columned{{
    {"cause", Column::cause, "cause", 13, talcite::ui::Justify::left, "bin"},
    {"stays", Column::stays, "stays", 14, talcite::ui::Justify::right, "bin"},
}};

// The table entry of a column; the name column if the column is somehow missing.
const Columned& entry_of(Column one) {
    for (const Columned& each : columned)
        if (each.column == one) return each;

    for (const Columned& each : bin_columned)
        if (each.column == one) return each;

    return columned.front();
}

// The cell of a card column. The year of a series is a range, as in the card field; an open one is
// 2001-.
std::string carded(Column one, const shelf::Item& item) {
    const shelf::Card& card = item.card;

    switch (one) {
        case Column::title: return card.identity.title;
        case Column::year: return shelf::yeared(card.identity.years, shelf::nature(card.identity.kind).ranged);
        case Column::genre:
            if (const auto* genres = card.description.get<std::vector<std::string>>(shelf::Trait::genre)) return joined(*genres);

            return {};
        case Column::runtime:
            if (const auto* minutes = card.description.get<std::chrono::minutes>(shelf::Trait::runtime))
                return std::to_string(minutes->count());

            return {};
        case Column::rated:
            if (const auto* rated = card.description.get<std::string>(shelf::Trait::rated)) return *rated;

            return {};
        default: return {};
    }
}

// File kinds by extension: the lists from misc/filehighlight.ini of Midnight Commander, copied in
// full, so that the same file has the same color here and there.
struct Kinded {
    const char* role;
    std::string_view extensions;
};

constexpr std::array<Kinded, 6> kinded{{
    {"twa.file.archive",
     ";7z;aab;aar;ace;apk;arc;arj;ark;br;bz2;cab;cpio;ddeb;deb;gz;lha;lz;lz4;lzh;lzma;lzo;rar;rpm;"
     "tar;tbz;tbz2;tgz;tlz;txz;tzo;tzst;udeb;vsix;xapk;xz;z;zip;zoo;zst;"},
    {"twa.file.doc",
     ";chm;css;ctl;diz;doc;docm;docx;dtd;fodg;fodp;fods;fodt;htm;html;json;letter;lsm;mail;man;"
     "markdown;md;me;mkd;msg;nroff;odg;odp;ods;odt;pdf;po;ppt;pptm;pptx;ps;rtf;sgml;shtml;tex;text;"
     "txt;xls;xlsm;xlsx;xml;xsd;xslt;"},
    {"twa.file.source",
     ";ada;asm;awk;bash;bnf;c;c++;caml;cc;cgi;cpp;cxx;diff;ebnf;erl;go;h;h++;hh;hi;hpp;hs;inc;jasm;"
     "jav;java;js;m2;m2o;m4;mak;mjs;ml;mli;mll;mlp;mly;pas;patch;php;phps;pl;pm;prg;py;rb;s;sas;sh;"
     "sl;st;swift;tcl;tk;tm;tmo;tsx;xq;"},
    {"twa.file.media",
     ";3gp;aac;ac3;ape;asf;avi;awb;dts;flac;flv;it;m3u;m4a;m4v;med;mid;midi;mkv;mod;mol;mov;mp2;"
     "mp3;mp4;mpeg;mpg;mpl;ogg;ogv;opus;s3m;ts;umx;vob;wav;webm;wma;wmv;xm;y4m;"},
    {"twa.file.graph",
     ";ai;avif;bmp;cdr;eps;gif;heic;heif;hif;ico;jp2;jpeg;jpg;jxl;omf;pcx;pic;png;psb;psd;rle;svg;"
     "tga;tif;tiff;webp;wmf;xbm;xcf;xpm;"},
    {"twa.file.database", ";cdx;dat;db;dbf;dbi;dbx;fox;mdb;mdn;mdx;msql;mssql;pgsql;sql;ssql;"},
}};

// The role of a name, in the order of filehighlight.ini in Midnight Commander: the kind of entry
// first (directory, dangling link, link, device, special), then executable, then name and
// extension.
std::string roled(const Entry& one) {
    switch (one.kind) {
        case Kind::folder: return "twa.file.directory";
        case Kind::link: return one.attributes.stale ? "twa.file.stalelink" : "twa.file.symlink";
        case Kind::device: return "twa.file.device";
        case Kind::special: return "twa.file.special";
        default: break;
    }

    if (one.attributes.executable) return "twa.file.executable";

    const std::string name = lowered(talcite::fs::to_string(one.where.filename()));

    if (name.starts_with("core.") || name == "core") return "twa.file.core";
    if (name.starts_with("#") || name.ends_with("~")) return "twa.file.temp";

    const std::string ending = lowered(talcite::fs::to_string(one.where.extension()));

    if (ending.empty()) return {};

    const std::string needle = ';' + ending.substr(1) + ';';

    if (needle == ";bak;" || needle == ";part;" || needle == ";tmp;") return "twa.file.temp";

    for (const Kinded& which : kinded)
        if (which.extensions.find(needle) != std::string_view::npos) return which.role;

    return {};
}

// The time as in Midnight Commander: "Sep  8 05:40" for the current year, "Sep  8  2025" for older
// ones, twelve cells wide. The month names are English, like everything that does not go through
// `Lang`; this is a date format, not interface text.
std::string timed(std::chrono::sys_seconds when, std::chrono::sys_seconds now) {
    constexpr std::array<const char*, 12> months{"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                                 "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

    const std::chrono::year_month_day day{std::chrono::floor<std::chrono::days>(when)};
    const std::chrono::year_month_day today{std::chrono::floor<std::chrono::days>(now)};

    const std::chrono::hh_mm_ss clock{when - std::chrono::floor<std::chrono::days>(when)};

    const unsigned month = static_cast<unsigned>(day.month());
    const unsigned which = month >= 1 && month <= 12 ? month - 1 : 0;

    char made[16];

    if (day.year() == today.year())
        std::snprintf(made, sizeof made, "%s %2u %02d:%02d", months[which],
                      static_cast<unsigned>(day.day()), static_cast<int>(clock.hours().count()),
                      static_cast<int>(clock.minutes().count()));
    else
        std::snprintf(made, sizeof made, "%s %2u  %4d", months[which],
                      static_cast<unsigned>(day.day()), static_cast<int>(day.year()));

    return made;
}

}

// A time on the user's local clock. The system gives a file's time in UTC; shown as is, it would be
// off by the zone offset (in Poland one hour in winter and two in summer), and a file written at
// 00:30 would carry the previous day's date. The offset is taken for that moment, not for today, so
// a file from July shows summer time in December too. It comes from the system's zone tables, the
// same ones Explorer and ls use. On failure the time stays in UTC.
std::chrono::sys_seconds localized(std::chrono::sys_seconds when) {
    const std::time_t at = static_cast<std::time_t>(when.time_since_epoch().count());

    std::tm local{};

#ifdef _WIN32
    if (localtime_s(&local, &at) != 0) return when;

    const std::time_t back = _mkgmtime(&local);
#else
    if (localtime_r(&at, &local) == nullptr) return when;

    const std::time_t back = timegm(&local);
#endif

    if (back == static_cast<std::time_t>(-1)) return when;

    return when + std::chrono::seconds{back - at};
}

// A time written as in the panel column, so that the history dialog dates its entries the same way
// the panel dates files.
std::string stamped(std::chrono::sys_seconds when, std::chrono::sys_seconds now) {
    return timed(localized(when), localized(now));
}

// A day on the user's local clock in ISO 8601, "2026-10-03": the date a library was founded. Like
// the panel's time, a date format, not interface text.
std::string dated(std::chrono::sys_seconds when) {
    const std::chrono::year_month_day day{std::chrono::floor<std::chrono::days>(localized(when))};

    char made[16];

    std::snprintf(made, sizeof made, "%04d-%02u-%02u", static_cast<int>(day.year()), static_cast<unsigned>(day.month()),
                  static_cast<unsigned>(day.day()));

    return made;
}

namespace {

// The hour of a moment on the user's local clock, "21:14".
std::string hour_of(std::chrono::sys_seconds local) {
    const std::chrono::hh_mm_ss clock{local - std::chrono::floor<std::chrono::days>(local)};

    char made[8];

    std::snprintf(made, sizeof made, "%02d:%02d", static_cast<int>(clock.hours().count()), static_cast<int>(clock.minutes().count()));

    return made;
}

}

// A moment on the user's local clock in words, "November 1, 12:00": the day of the month as the
// language writes it (`time.dates`, one pattern a month, with the day in it), then the hour, both
// joined by `time.at`. Where an invitation ends; it is never more than a month away, so the year
// is left out.
std::string moment(std::chrono::sys_seconds when) {
    const Lang& said = Lang::instance();
    const std::chrono::sys_seconds local = localized(when);
    const std::chrono::sys_days midnight = std::chrono::floor<std::chrono::days>(local);
    const std::chrono::year_month_day day{midnight};
    const std::string hour = hour_of(local);
    const std::string month = "m" + std::to_string(static_cast<unsigned>(day.month()));
    const std::string date = filled(said.get("time", "dates", month), {std::to_string(static_cast<unsigned>(day.day()))});

    return filled(said.get("time", "at"), {date, hour});
}

// A moment on the user's local clock to the second, "2026-10-29 19:47:10": the time of a file in
// Info and in the window that changes it. A date format, not interface text.
std::string instant(std::chrono::sys_seconds when) {
    const std::chrono::sys_seconds local = localized(when);
    const std::chrono::sys_days midnight = std::chrono::floor<std::chrono::days>(local);
    const std::chrono::year_month_day day{midnight};
    const std::chrono::hh_mm_ss clock{local - midnight};

    char made[32];

    std::snprintf(made, sizeof made, "%04d-%02u-%02u %02d:%02d:%02d", static_cast<int>(day.year()), static_cast<unsigned>(day.month()),
                  static_cast<unsigned>(day.day()), static_cast<int>(clock.hours().count()), static_cast<int>(clock.minutes().count()),
                  static_cast<int>(clock.seconds().count()));

    return made;
}

// The moment a person wrote on the local clock as `instant` writes it, spaces around it aside; a
// text of another shape, a day that is not in the calendar, or an hour the clock skips (the
// change to summer time) gives nothing. The system's zone tables turn the local time into one
// moment, and the moment written back must be the text, so nothing is moved silently.
std::optional<std::chrono::sys_seconds> instant_of(std::string_view written) {
    while (!written.empty() && written.front() == ' ') written.remove_prefix(1);
    while (!written.empty() && written.back() == ' ') written.remove_suffix(1);

    constexpr std::string_view shape = "0000-00-00 00:00:00";

    if (written.size() != shape.size()) return std::nullopt;

    for (std::size_t at = 0; at < shape.size(); ++at) {
        const bool digit = written[at] >= '0' && written[at] <= '9';

        if (shape[at] == '0' ? !digit : written[at] != shape[at]) return std::nullopt;
    }

    const auto number = [written](std::size_t from, std::size_t wide) {
        int made = 0;

        for (std::size_t at = from; at < from + wide; ++at) made = made * 10 + (written[at] - '0');

        return made;
    };

    std::tm local{};

    local.tm_year = number(0, 4) - 1900;
    local.tm_mon = number(5, 2) - 1;
    local.tm_mday = number(8, 2);
    local.tm_hour = number(11, 2);
    local.tm_min = number(14, 2);
    local.tm_sec = number(17, 2);
    local.tm_isdst = -1;

    const std::time_t at = std::mktime(&local);

    if (at == static_cast<std::time_t>(-1)) return std::nullopt;

    const std::chrono::sys_seconds made{std::chrono::seconds{at}};

    if (instant(made) != written) return std::nullopt;

    return made;
}

// The hour of a moment on the user's local clock, "14:09": when a drop-in of the result window was
// carried out, which is never long ago.
std::string clocked(std::chrono::sys_seconds when) { return hour_of(localized(when)); }

// How long ago something happened, as a person says it: just now, minutes or a few hours ago, today
// or yesterday with the hour, then days ago. Where the sharing window says when a friend last
// talked or what the last entry of an invitation's log was. A moment ahead of `now` (another
// computer's clock) counts as just now.
std::string ago(std::chrono::sys_seconds when, std::chrono::sys_seconds now) {
    const Lang& said = Lang::instance();
    const auto past = now - when;

    if (past < std::chrono::minutes{1}) return said.get("time", "ago", "now");

    if (past < std::chrono::hours{1}) {
        const auto much = static_cast<std::uint64_t>(std::chrono::floor<std::chrono::minutes>(past).count());

        return filled(said.counted(much, "time", "ago", "minutes"), {std::to_string(much)});
    }

    if (past < std::chrono::hours{6}) {
        const auto much = static_cast<std::uint64_t>(std::chrono::floor<std::chrono::hours>(past).count());

        return filled(said.counted(much, "time", "ago", "hours"), {std::to_string(much)});
    }

    const std::chrono::sys_seconds local = localized(when);
    const auto day = std::chrono::floor<std::chrono::days>(local);
    const auto today = std::chrono::floor<std::chrono::days>(localized(now));

    if (day == today) return filled(said.get("time", "ago", "today"), {hour_of(local)});

    if (day + std::chrono::days{1} == today) return filled(said.get("time", "ago", "yesterday"), {hour_of(local)});

    const auto much = static_cast<std::uint64_t>((today - day).count());

    return filled(said.counted(much, "time", "ago", "days"), {std::to_string(much)});
}

// How long something still lasts: minutes within the hour, hours within two days, then whole days
// ("6 more days" for a week less a day). Where the sharing window says how long an invitation
// still works; the caller says what an end already passed means.
std::string left(std::chrono::sys_seconds until, std::chrono::sys_seconds now) {
    const Lang& said = Lang::instance();
    const auto rest = until - now;

    if (rest < std::chrono::hours{1}) {
        const auto much = static_cast<std::uint64_t>(std::max<std::int64_t>(1, std::chrono::ceil<std::chrono::minutes>(rest).count()));

        return filled(said.counted(much, "time", "left", "minutes"), {std::to_string(much)});
    }

    if (rest < std::chrono::hours{48}) {
        const auto much = static_cast<std::uint64_t>(std::chrono::floor<std::chrono::hours>(rest).count());

        return filled(said.counted(much, "time", "left", "hours"), {std::to_string(much)});
    }

    const auto much = static_cast<std::uint64_t>(std::chrono::floor<std::chrono::days>(rest).count());

    return filled(said.counted(much, "time", "left", "days"), {std::to_string(much)});
}

// Shared files and folders as the sharing windows name them: one or two by name, more as the first
// two and "+N" for the rest.
std::string items(const std::vector<std::filesystem::path>& these) {
    std::string made;

    for (std::size_t at = 0; at < these.size() && at < 2; ++at)
        made += (at > 0 ? ", " : "") + talcite::fs::to_string(these[at].filename());

    if (these.size() > 2) made += " +" + std::to_string(these.size() - 2);

    return made;
}

// "This computer" in three columns: name, free space and size, like the list of drives in Explorer
// and in Far. The size column also tells what cannot be measured: an unreachable volume and the
// domain of a library.
std::vector<talcite::ui::TableColumn> place_headers() {
    const Lang& said = Lang::instance();

    return {talcite::ui::TableColumn{said.get("panel", "name"), 0, talcite::ui::Justify::left},
            talcite::ui::TableColumn{said.get("places", "free"), sizing, talcite::ui::Justify::right},
            talcite::ui::TableColumn{said.get("panel", "size"), sizing + 4, talcite::ui::Justify::right}};
}

namespace {

constexpr std::array<std::pair<talcite::fs::Known, const char*>, 7> knowns{{{talcite::fs::Known::home, "home"},
                                                                           {talcite::fs::Known::desktop, "desktop"},
                                                                           {talcite::fs::Known::documents, "documents"},
                                                                           {talcite::fs::Known::downloads, "downloads"},
                                                                           {talcite::fs::Known::music, "music"},
                                                                           {talcite::fs::Known::pictures, "pictures"},
                                                                           {talcite::fs::Known::videos, "videos"}}};

// A root as a person names it: C: without a slash, / as /, anything else without a trailing
// slash.
std::string shown(const std::filesystem::path& where) {
    std::string made = talcite::fs::to_string(where);

    while (made.size() > 1 && (made.back() == '/' || made.back() == '\\')) made.pop_back();

    return made;
}

}

// The name of a place in the first column. A known folder shows its name from `Lang` with a leading
// slash, like a directory. A volume shows its root and next to it what is known about it: after the
// letter of a network drive its share, next to a disk its label (but not a device name such as
// /dev/..., which tells a person nothing). A library shows the name of its directory.
std::string place_name(const Place& one) {
    switch (one.group) {
        case Place::Group::folder:
            for (const auto& [known, key] : knowns)
                if (one.known == known) return "/" + Lang::instance().get("places", key);

            return "/" + shown(one.where);
        case Place::Group::volume: {
            const std::string base = shown(one.where);

            if (!one.volume.has_value()) return base;

            if (one.volume->mount == talcite::fs::Mount::remote && !one.volume->source.empty())
                return base + "  " + shown(one.volume->source);

            const std::string& label = one.volume->label;

            if (!label.empty() && label.front() != '/' && label != base) return base + "  " + label;

            return base;
        }
        case Place::Group::share: return shown(one.where);
        case Place::Group::library:
            return one.where.has_filename() ? talcite::fs::to_string(one.where.filename()) : shown(one.where);
    }

    return shown(one.where);
}

// The row of a place. A volume that does not answer takes the color of a dangling link, which is
// where a person looks for something that is not there.
talcite::ui::TableRow place_row(const Place& one) {
    const Lang& said = Lang::instance();

    const std::string role = one.reachable ? "twa.file.directory" : "twa.file.stalelink";

    std::string free;
    std::string size;

    if (!one.reachable) {
        size = said.get("places", "away");
    } else if (one.group == Place::Group::library && one.realm.has_value()) {
        size = said.get("realm", std::string{shelf::name_of(*one.realm)});
    } else if (one.volume.has_value() && one.volume->space.total > 0) {
        free = sized(one.volume->space.free);
        size = sized(one.volume->space.total);
    }

    return {talcite::ui::TableCell{place_name(one), role}, talcite::ui::TableCell{free, {}},
            talcite::ui::TableCell{size, {}}};
}

// The names of the columns the panel knows: the vocabulary for the options dialog
// (`Panel::columns()`), so that it does not copy the table.
std::vector<std::string> names() {
    std::vector<std::string> made;

    for (const Columned& each : columned) made.emplace_back(each.key);

    return made;
}

// The columns by name, in the given order; the panel gives the list, and the screen gives it to the
// panel from the settings. An unknown name is dropped silently, and an empty list gives the three
// from Midnight Commander, because a panel without columns is no panel.
std::vector<Column> picked(const std::vector<std::string>& keys) {
    std::vector<Column> made;

    for (const std::string& key : keys) {
        for (const Columned& each : columned)
            if (each.key == key) made.push_back(each.column);

        for (const Columned& each : bin_columned)
            if (each.key == key) made.push_back(each.column);
    }

    if (made.empty()) made = {Column::name, Column::size, Column::modified};

    return made;
}

// The rows of one sifting. The labels UP--DIR and SUB-DIR and "now" for the time column, already on
// the local clock, are taken once, at construction, not for every row, because the table's source
// calls `row` on every paint.
Rows::Rows(std::vector<Column> these)
    : these_(std::move(these)),
      updir_(Lang::instance().get("panel", "updir")),
      subdir_(Lang::instance().get("panel", "subdir")),
      now_(localized(std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()))) {}

// The order a click on a column header gives: every column but those of the trash has one. Name,
// size and time sort the entries on the disk, as in Midnight Commander; the card columns and the
// state of the lens sort the shelf items by what the column shows (`carded`).
std::optional<Order> order_of(Column one) {
    switch (one) {
        case Column::name: return Order::name;
        case Column::size: return Order::size;
        case Column::modified: return Order::modified;
        case Column::title: return Order::title;
        case Column::year: return Order::year;
        case Column::genre: return Order::genre;
        case Column::runtime: return Order::runtime;
        case Column::rated: return Order::rated;
        case Column::state: return Order::state;
        case Column::cause:
        case Column::stays: return std::nullopt;
    }

    return std::nullopt;
}

// The headers from `Lang`, with the width and alignment from the table of columns.
std::vector<talcite::ui::TableColumn> Rows::headers() const {
    const Lang& said = Lang::instance();

    std::vector<talcite::ui::TableColumn> made;

    for (const Column one : these_) {
        const Columned& each = entry_of(one);

        made.push_back(talcite::ui::TableColumn{said.get(each.section, each.header), each.wide, each.justify});
    }

    return made;
}

// The row of one entry. A directory carries a leading slash, as in Midnight Commander; that is
// information, not decoration, since it tells a directory from a file on a terminal without colors
// too. The card columns take their values from the shelf item, and an entry without an item has them
// empty. The directory of a shelf item shows its weight in the size column once it has arrived
// (`Panels::Scales`), like a directory in Midnight Commander after its size is counted
// (Ctrl+Space); until then it shows the directory label.
//
// `seen` is what the lens says about the row: its judgment of the item, the state mark from the
// skin and the mark's role. A zero mark means no mark: an entry that is not an item, or a panel
// outside the root of a library. It also says whether the entry waits in the queue of file
// operations (`queued`): then every cell takes the role `twa.file.queued`, the skin's dimmed color,
// over the color of the file's type and of the lens, so the rows still to be carried stand apart
// from the ones done and the one under way, marked or not.
talcite::ui::TableRow Rows::row(const Entry& one, const shelf::Item* item, bool up, const Seen& seen) const {
    const bool folder = one.kind == Kind::folder;

    const std::string name =
        up ? std::string{".."} : (folder ? "/" : "") + talcite::fs::to_string(one.where.filename());

    talcite::ui::TableRow made;

    for (const Column column : these_) {
        switch (column) {
            case Column::name:
                made.push_back(talcite::ui::TableCell{name, up ? std::string{"twa.file.directory"} : roled(one)});
                break;
            case Column::size: {
                const bool weighed = item != nullptr && item->size.has_value();

                made.push_back(talcite::ui::TableCell{
                    up ? updir_ : !folder ? sized(one.size) : weighed ? sized(*item->size) : subdir_, {}});
                break;
            }
            case Column::modified:
                made.push_back(talcite::ui::TableCell{up ? std::string{} : timed(localized(one.modified), now_), {}});
                break;
            case Column::state: {
                std::string mark;

                if (!up && seen.mark != 0) talcite::utf8::encode(seen.mark, mark);

                made.push_back(talcite::ui::TableCell{std::move(mark), up ? std::string{} : seen.role});
                break;
            }
            case Column::cause:
                made.push_back(talcite::ui::TableCell{
                    !up && seen.binned != nullptr && seen.binned->cause ? cause_name(Lang::instance(), *seen.binned->cause) : std::string{}, {}});
                break;
            case Column::stays: {
                // A period already over says that the next sweep takes the entry, which runs once a
                // day; a period of zero keeps it for good.
                const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());

                std::string stays;

                if (!up && seen.binned != nullptr)
                    stays = !seen.fades       ? Lang::instance().get("library", "forever")
                            : *seen.fades > now ? left(*seen.fades, now)
                                                : Lang::instance().get("bin", "soon");

                made.push_back(talcite::ui::TableCell{std::move(stays), {}});
                break;
            }
            case Column::title:
            case Column::year:
                // The lens shows the title of the candidate the item will follow, in the language
                // from the settings; an item still to decide shows what its card says, and how many
                // candidates wait is told by the status line, not the cell. A row whose item has
                // not come yet shows what the memory of the library says (`Seen::remembered`).
                if (!up && ((seen.judgment != nullptr && seen.judgment->identity) || (item == nullptr && seen.remembered != nullptr))) {
                    const shelf::Identity& known =
                        seen.judgment != nullptr && seen.judgment->identity ? *seen.judgment->identity : *seen.remembered;

                    if (column == Column::year) {
                        made.push_back(talcite::ui::TableCell{shelf::yeared(known.years, shelf::nature(known.kind).ranged), {}});
                    } else {
                        made.push_back(talcite::ui::TableCell{known.title, {}});
                    }

                    break;
                }

                made.push_back(talcite::ui::TableCell{item != nullptr ? carded(column, *item) : std::string{}, {}});
                break;
            default:
                made.push_back(talcite::ui::TableCell{item != nullptr ? carded(column, *item) : std::string{}, {}});
                break;
        }
    }

    if (!up && seen.queued)
        for (talcite::ui::TableCell& cell : made) cell.role = "twa.file.queued";

    return made;
}

}
