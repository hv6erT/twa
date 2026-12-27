#include "comics.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <map>
#include <regex>
#include <set>

#include "tal/text.hpp"
#include "tal/trouble.hpp"
#include "tal/xml.hpp"

#include "books.hpp"
#include "library.hpp"

// Comics, of albums, issues and manga alike: what the name of a file or a folder and the
// ComicInfo.xml inside say of one, and where it goes in a library. Kavita and Komga share one
// layout: a folder for each series with its files right in it, since Kavita sees none lying in the
// root and Komga makes a series of every folder.

namespace twa {

namespace {

// The endings of comics that say so themselves.
constexpr std::array<std::string_view, 4> bound_endings{"cbz", "cbr", "cb7", "cbt"};

// The endings of what may be a comic, by what it holds.
constexpr std::array<std::string_view, 4> other_endings{"pdf", "zip", "rar", "7z"};

// The endings of the pages of a comic.
constexpr std::array<std::string_view, 9> page_endings{"jpg", "jpeg", "png", "webp", "gif", "bmp", "avif", "jxl", "jp2"};

// How much of a name is read, in bytes, as patterns are sought in it.
constexpr std::size_t longest_read = 500;

// The first year a comic or its series is taken to be of; a smaller number is that of a volume.
constexpr int first_comic_year = 1900;

// A field of ComicInfo.xml: its element, its name in the files twa keeps, and where `ComicTold`
// holds it (nowhere as text for the year).
struct NamedField {
    ComicField field;
    std::string_view name;
    std::string_view kept;
    std::string ComicTold::*held;
};

constexpr std::array<NamedField, 12> told_fields{{
    {ComicField::title, "Title", "title", &ComicTold::title},
    {ComicField::series, "Series", "series", &ComicTold::series},
    {ComicField::number, "Number", "number", &ComicTold::number},
    {ComicField::volume, "Volume", "volume", &ComicTold::volume},
    {ComicField::format, "Format", "format", &ComicTold::format},
    {ComicField::year, "Year", "year", nullptr},
    {ComicField::writer, "Writer", "writer", &ComicTold::writer},
    {ComicField::artist, "Penciller", "artist", &ComicTold::artist},
    {ComicField::translator, "Translator", "translator", &ComicTold::translator},
    {ComicField::publisher, "Publisher", "publisher", &ComicTold::publisher},
    {ComicField::language, "LanguageISO", "language", &ComicTold::language},
    {ComicField::reading, "Manga", "reading", &ComicTold::reading},
}};

// The elements of ComicInfo.xml in the order its schema wants them, those of the draft of 2.1 in
// their places.
constexpr std::array<std::string_view, 44> schema_order{"Title",     "Series",      "Number",      "Count",     "Volume",   "AlternateSeries", "AlternateNumber", "AlternateCount", "Summary",
                                                        "Notes",     "Year",        "Month",       "Day",       "Writer",   "Penciller",       "Inker",           "Colorist",       "Letterer",
                                                        "CoverArtist", "Editor",    "Translator",  "Publisher", "Imprint",  "Genre",           "Tags",            "Web",            "PageCount",
                                                        "LanguageISO", "Format",    "BlackAndWhite", "Manga",   "Characters", "Teams",         "Locations",       "ScanInformation", "StoryArc",
                                                        "StoryArcNumber", "SeriesGroup", "AgeRating", "Pages", "CommunityRating", "MainCharacterOrTeam", "Review", "GTIN"};

// The field `field` by its names.
const NamedField& named_of(ComicField field) {
    return *std::find_if(told_fields.begin(), told_fields.end(), [field](const NamedField& one) { return one.field == field; });
}

// A number as the names write it, in the group of a pattern: "3", "007", "7.5", "1-6".
const std::string any_number = R"((\d{1,4}(?:[.,]\d{1,2})?(?:-\d{1,4})?))";

// `text` without the spaces, dashes and commas around it.
std::string bare(std::string_view text) {
    constexpr std::string_view edge = " \t\r\n-,;";
    const std::size_t first = text.find_first_not_of(edge);

    return first == std::string_view::npos ? std::string{} : std::string{text.substr(first, text.find_last_not_of(edge) - first + 1)};
}

// Whether `one` is a digit.
bool digit(char one) { return one >= '0' && one <= '9'; }

// The ending of `name` in lower case.
std::string ending_in(std::string_view name) {
    const std::size_t dot = name.rfind('.');

    return dot == std::string_view::npos || dot == 0 ? std::string{} : tal::text::lowered(name.substr(dot + 1));
}

// The year `text` is, whole, when a comic can be of it on the disk `now`; none for anything else.
std::optional<int> year_of(std::string_view text, int now) {
    if (text.size() != 4 || !std::all_of(text.begin(), text.end(), digit)) return std::nullopt;

    const int made = std::atoi(std::string{text}.c_str());

    return made >= first_comic_year && made <= now ? std::optional<int>{made} : std::nullopt;
}

// A name without what stands in brackets (groups, "digital", years), its underscores and, when it
// has no spaces, its dots made spaces; where the year of its series and that it came out in stood:
// "{2019}" is of the series, "(2019)" of whichever it stands by, told by the place it was at.
struct Cleaned {
    std::string text{};
    std::optional<int> began{};
    std::optional<std::pair<std::size_t, int>> year{};
};

// `name` cleaned (`Cleaned`), read in the year `now`.
Cleaned cleaned(std::string_view name, int now) {
    std::string even{name.substr(0, longest_read)};
    const bool spaced = even.find(' ') != std::string::npos || even.find('_') != std::string::npos;
    Cleaned made;

    for (std::size_t at = 0; at < even.size(); ++at) {
        const bool within = at > 0 && at + 1 < even.size() && digit(even[at - 1]) && digit(even[at + 1]);

        if (even[at] == '_' || (even[at] == '.' && !spaced && !within)) even[at] = ' ';
    }

    for (std::size_t at = 0; at < even.size(); ++at) {
        const std::size_t kind = std::string_view{"({["}.find(even[at]);
        const std::size_t end = kind == std::string_view::npos ? std::string::npos : even.find(")}]"[kind], at);

        if (end == std::string::npos) {
            if (even[at] != ' ' || (!made.text.empty() && made.text.back() != ' ')) made.text += even[at];

            continue;
        }

        const std::string held = even.substr(at + 1, end - at - 1);

        if (const std::optional<int> year = year_of(held, now)) {
            if (kind == 1) made.began = year;
            else if (!made.year) made.year = std::pair{made.text.size() - (made.text.ends_with(' ') ? 1 : 0), *year};
        }

        if (!made.text.empty() && made.text.back() != ' ') made.text += ' ';

        at = end;
    }

    while (!made.text.empty() && made.text.back() == ' ') made.text.pop_back();

    return made;
}

// A number a pattern found in a name, with where the mark before it begins and where it ends.
struct Marked {
    std::string number{};
    std::size_t from = 0;
    std::size_t to = 0;
};

// What `pattern` finds first in `text`, its number the first group; none when nothing.
std::optional<Marked> marked(const std::string& text, const std::regex& pattern) {
    std::smatch found;

    if (!std::regex_search(text, found, pattern)) return std::nullopt;

    return Marked{comic_number(found.str(1)), static_cast<std::size_t>(found.position(0)), static_cast<std::size_t>(found.position(0) + found.length(0))};
}

// Whether `text` begins with the name `folder`, as the names of series are compared, and goes on
// with something apart from it; what follows it then.
std::optional<std::string> after_series(const std::string& text, std::string_view folder) {
    const std::string key = words_key(folder);

    if (key.empty() || !words_key(text).starts_with(key)) return std::nullopt;

    for (std::size_t end = text.find_first_of(" -,");; end = text.find_first_of(" -,", end + 1)) {
        if (words_key(std::string_view{text}.substr(0, end)) == key) return end == std::string::npos ? std::string{} : bare(std::string_view{text}.substr(end));

        if (end == std::string::npos) return std::nullopt;
    }
}

// Whether every word of `title` tells how the comic was scanned or shared, not what it is called:
// "hq", "digital", "skan PL".
bool release_said(std::string_view title) {
    static const std::set<std::string, std::less<>> words{"hq", "hd", "lq", "digital", "c2c", "scan", "scans", "skan", "skany", "pl", "eng", "en", "webrip", "retail"};
    const std::string lowered = tal::text::lowered(title);

    for (std::size_t from = 0; from < lowered.size();) {
        const std::size_t end = std::min(lowered.find_first_of(" -", from), lowered.size());

        if (end > from && !words.contains(std::string_view{lowered}.substr(from, end - from))) return false;

        from = end + 1;
    }

    return !title.empty();
}

// `number` with at least `wide` digits before what follows its whole part, both ends of a range:
// "3" of two is "03", "7.5" is "07.5", "1-6" of three "001-006".
std::string widened(const std::string& number, std::size_t wide) {
    std::string made;

    for (std::size_t from = 0; from <= number.size();) {
        const std::size_t end = std::min(number.find('-', from), number.size());
        const std::string part = number.substr(from, end - from);
        const std::size_t whole = std::min(part.find('.'), part.size());

        made += (from > 0 ? "-" : "") + std::string(whole < wide ? wide - whole : 0, '0') + part;
        from = end + 1;
    }

    return made;
}

// The mark and the number of `one` as they stand after the name of its series in that of its file.
std::string mark_of(const Comic& one) {
    switch (one.form) {
        case ComicForm::volume: return " v" + widened(one.number, 2);
        case ComicForm::issue: return (one.within.empty() ? std::string{} : " v" + widened(one.within, 2)) + " #" + widened(one.number, 3);
        case ComicForm::special: return " SP" + widened(one.number, 2);
        case ComicForm::alone: break;
    }

    return {};
}

}

// Whether `name` may be that of a comic: an archive of pages, or a PDF.
bool comic(std::string_view name) { return comic_bound(name) || std::find(other_endings.begin(), other_endings.end(), ending_in(name)) != other_endings.end(); }

// Whether `name` says by its ending that it is a comic.
bool comic_bound(std::string_view name) { return std::find(bound_endings.begin(), bound_endings.end(), ending_in(name)) != bound_endings.end(); }

// Whether `name`, a path inside an archive or a name, is that of a page of a comic: a picture, but
// not one macOS keeps beside it.
bool page(std::string_view name) {
    const std::size_t slash = name.rfind('/');
    const std::string_view its = slash == std::string_view::npos ? name : name.substr(slash + 1);

    return !its.empty() && its.front() != '.' && !name.starts_with("__MACOSX/") && std::find(page_endings.begin(), page_endings.end(), ending_in(its)) != page_endings.end();
}

// `text`, a number of a comic, as it is compared and shown: without the zeros before it, a point
// for a comma, a range as "1-6"; empty for what is none.
std::string comic_number(std::string_view text) {
    static const std::regex number{R"(^\s*#?0*(\d+)(?:[.,](\d+))?(?:\s*-\s*0*(\d+))?\s*$)"};

    if (text.size() > 24) return {};

    const std::string given{text};
    std::smatch found;

    if (!std::regex_match(given, found, number)) return {};

    std::string part = found.str(2);

    while (!part.empty() && part.back() == '0') part.pop_back();

    std::string made = found.str(1) + (part.empty() ? std::string{} : "." + part);

    if (found[3].matched && found.str(3) != found.str(1)) made += "-" + found.str(3);

    return made;
}

// How the series `series` is compared with others: without case and marks, by its words.
std::string series_key(std::string_view series) { return words_key(series); }

// What the name `name` of a file, without its ending, says of a comic, `folder` the name of the
// series its folder is of (empty for none), in the year `now`. A mark tells the number: "v03",
// "t. 3", "tom 3" and "vol. 3" of a volume, "#3", "nr 3", "zeszyt 3" and "c003" of an issue (of the
// volume named too, "v03 c012"), "SP01" of a special. Without one, the number after the name of the
// folder, before a title (" - ") or at the end is of a volume, and in the folder of a series so is
// that the name begins with; a number that may be a year is none. What stands before the mark names
// the series, else the folder does; what follows it is the title. A year in round brackets before
// the number is that the series began in, after it that the comic came out in.
Comic comic_named(std::string_view name, std::string_view folder, int now) {
    static const std::regex special{R"((?:^|\s)SP\s?(\d{1,3})(?=$|[\s\-]))"};
    static const std::regex volume{std::string{R"((?:^|[\s\-,])(?:[vt]\.?|[vt]\.\s+|(?:vol(?:ume)?|tome?|ksi(?:ę|e)ga)\.?\s*))"} + any_number + R"((?=$|[\s\-,]))", std::regex::icase};
    static const std::regex issue{std::string{R"((?:^|[\s\-,])(?:#\s*|c|ch\.?\s*|(?:nr|no|zesz(?:yt)?|issue|chapter|rozdzia(?:ł|l)|ep(?:isode)?)\.?\s*))"} + any_number + R"((?=$|[\s\-,]))", std::regex::icase};
    static const std::regex titled{"^(.+?)\\s+(?:-\\s+)?" + any_number + "\\s+-\\s+(.+)$"};
    static const std::regex ended{"^(.+?)\\s+(?:-\\s+)?" + any_number + "$"};
    static const std::regex padded{R"(^(.+?)\s+(0\d{1,2})\s+(.+)$)"};
    static const std::regex begun{"^" + any_number + "(?:\\s*-\\s*|\\.?\\s+|$)(.*)$"};
    static const std::regex glued{R"(^([^\d\s]{3,})(\d{1,3})$)"};
    const Comic above = series_named(folder, now);
    Cleaned clean = cleaned(name, now);
    const auto counts = [](const std::string& number) { return !number.empty() && std::atoi(number.c_str()) < first_comic_year; };
    Comic made;
    std::size_t numbered_at = clean.text.size();
    std::smatch found;

    // "thorgal5" is the fifth of Thorgal, unless its folder has the number in its name.
    if (std::regex_match(clean.text, found, glued) && series_key(clean.text) != series_key(above.series)) clean.text.insert(static_cast<std::size_t>(found.length(1)), " ");

    made.began = clean.began;

    if (const std::optional<Marked> its = marked(clean.text, special)) {
        made.form = ComicForm::special;
        made.number = its->number;
        made.series = bare(std::string_view{clean.text}.substr(0, its->from));
        made.title = bare(std::string_view{clean.text}.substr(its->to));
        numbered_at = its->from;
    } else {
        std::optional<Marked> of_volume = marked(clean.text, volume);
        const std::optional<Marked> of_issue = marked(clean.text, issue);

        // "Batgirl Vol.2000 #57": a volume numbered by the year its series began in.
        if (of_volume && !counts(of_volume->number)) {
            if (!made.began) made.began = year_of(of_volume->number, now);

            if (!of_issue) of_volume.reset();
        }

        if (of_volume || of_issue) {
            const bool both = of_volume && of_issue;
            const std::size_t from = both ? std::min(of_volume->from, of_issue->from) : of_volume ? of_volume->from : of_issue->from;
            const std::size_t to = both ? std::max(of_volume->to, of_issue->to) : of_volume ? of_volume->to : of_issue->to;

            made.form = of_issue ? ComicForm::issue : ComicForm::volume;
            made.number = of_issue ? of_issue->number : of_volume->number;

            if (both && counts(of_volume->number)) made.within = of_volume->number;

            made.series = bare(std::string_view{clean.text}.substr(0, from));
            made.title = bare(std::string_view{clean.text}.substr(to));
            numbered_at = from;
        } else if (const std::optional<std::string> rest = after_series(clean.text, above.series)) {
            const std::string own = clean.text.substr(0, above.series.size());

            // "thorgal/Thorgal 1": the file spells the name better than a folder without capitals.
            made.series = tal::text::folded(own) == above.series ? own : above.series;
            made.title = *rest;

            if (std::regex_match(*rest, found, begun) && counts(comic_number(found.str(1)))) {
                made.form = ComicForm::volume;
                made.number = comic_number(found.str(1));
                made.title = bare(found.str(2));
                numbered_at = above.series.size();
            }
        } else if (std::regex_match(clean.text, found, begun) && counts(comic_number(found.str(1)))) {
            // Without a folder of its series a comic that begins with a number names none.
            made.form = ComicForm::volume;
            made.number = comic_number(found.str(1));
            made.title = bare(found.str(2));
            numbered_at = 0;
        } else if (std::regex_match(clean.text, found, titled) && counts(comic_number(found.str(2)))) {
            const std::string title = found.str(3);

            made.form = ComicForm::volume;
            made.series = bare(found.str(1));
            made.number = comic_number(found.str(2));
            made.title = title;
            numbered_at = static_cast<std::size_t>(found.position(2));

            // "Golgo 13 - 05 - Tytuł": the first number is of the name of the series.
            static const std::regex next{"^" + any_number + "(?:\\s+-\\s+(.+))?$"};
            const std::string series = made.series + " " + found.str(2);

            if (std::smatch after; std::regex_match(title, after, next) && counts(comic_number(after.str(1)))) {
                made.series = series;
                made.number = comic_number(after.str(1));
                made.title = after.str(2);
            }
        } else if (std::regex_match(clean.text, found, ended) && counts(comic_number(found.str(2)))) {
            made.form = ComicForm::volume;
            made.series = bare(found.str(1));
            made.number = comic_number(found.str(2));
            numbered_at = static_cast<std::size_t>(found.position(2));
        } else if (std::regex_match(clean.text, found, padded)) {
            made.form = ComicForm::volume;
            made.series = bare(found.str(1));
            made.number = comic_number(found.str(2));
            made.title = bare(found.str(3));
            numbered_at = static_cast<std::size_t>(found.position(2));
        } else {
            made.series = bare(clean.text);
        }

        if (release_said(made.title)) made.title.clear();
    }

    if (clean.year) {
        if (clean.year->first <= numbered_at && made.form != ComicForm::alone && !made.began) made.began = clean.year->second;
        else made.year = clean.year->second;
    }

    if (made.series.empty()) made.series = above.series;

    if (!made.began && series_key(made.series) == series_key(above.series)) made.began = above.began;

    return made;
}

// The series the folder `folder` is of: its name without what stands in brackets, and the year it
// began in when the brackets say it; what it says of the volumes in it ("tomy 1-5") left out.
Comic series_named(std::string_view folder, int now) {
    static const std::regex held{R"(^(.*?\S)[\s,\-]+(?:tomy|tom|vols?\.?|volumes?|t\.|v|#|nr|zeszyty)\s*\d+(?:\s*-\s*\d+)?$)", std::regex::icase};
    const Cleaned clean = cleaned(folder, now);
    std::smatch found;
    Comic made;

    made.series = bare(clean.text);
    made.began = clean.began ? clean.began : clean.year ? std::optional<int>{clean.year->second} : std::nullopt;

    if (std::regex_match(made.series, found, held)) made.series = bare(std::string{found.str(1)});

    return made;
}

// What ComicInfo.xml, `text`, says of its comic, in the year `now`; none for what is none.
std::optional<ComicTold> comic_told(std::string_view text, int now) {
    tal::xml::Document document;

    try {
        document = tal::xml::parsed(text);
    } catch (const tal::Trouble&) {
        return std::nullopt;
    }

    const tal::xml::Node* root = tal::xml::root(document);

    if (root == nullptr || root->name != "ComicInfo") return std::nullopt;

    const auto said = [root](std::string_view name) {
        const tal::xml::Node* one = tal::xml::child(*root, name);
        const std::string held = one != nullptr ? tal::xml::text(*one) : std::string{};
        const std::size_t first = held.find_first_not_of(" \t\r\n");

        return first == std::string::npos ? std::string{} : held.substr(first, std::min(held.find_last_not_of(" \t\r\n") - first + 1, longest_read));
    };
    const auto counted = [](std::string number) { return number == "-1" ? std::string{} : std::move(number); };

    return ComicTold{said("Series"), counted(said("Number")), counted(said("Volume")), said("Title"), tal::text::lowered(said("Format")), year_of(said("Year"), now), said("Manga"),
                     said("Writer"), said("Penciller"), said("Translator"), said("Publisher"), said("LanguageISO")};
}

// The text of the field `field` of `told`, empty for none.
std::string told_in(const ComicTold& told, ComicField field) {
    if (field == ComicField::year) return told.year ? std::to_string(*told.year) : std::string{};

    return told.*named_of(field).held;
}

// What `as` says otherwise than `told`, field by field.
std::vector<ComicChange> comic_changes(const ComicTold& told, const ComicTold& as) {
    std::vector<ComicChange> made;

    for (const NamedField& one : told_fields) {
        ComicChange change{one.field, told_in(told, one.field), told_in(as, one.field)};

        if (change.was != change.as) made.push_back(std::move(change));
    }

    return made;
}

// The ComicInfo.xml `text` (one begun anew for a text that is none) with the fields of `changes` as
// they are to be, each where the schema wants it, an empty one taken out; the rest stays as it was.
std::string comic_info_written(std::string_view text, const std::vector<ComicChange>& changes) {
    tal::xml::Document document;

    if (comic_told(text, 0)) {
        document = tal::xml::parsed(text);
    } else {
        tal::xml::Node declaration;
        tal::xml::Node node;

        declaration.kind = tal::xml::Kind::declaration;
        declaration.name = "xml";
        declaration.attributes = {{"version", "1.0"}, {"encoding", "utf-8"}};
        node.name = "ComicInfo";
        node.attributes = {{"xmlns:xsi", "http://www.w3.org/2001/XMLSchema-instance"}, {"xmlns:xsd", "http://www.w3.org/2001/XMLSchema"}};
        document.nodes = {std::move(declaration), std::move(node)};
    }

    tal::xml::Node& root = *tal::xml::root(document);
    const auto rank = [](std::string_view name) { return std::find(schema_order.begin(), schema_order.end(), name) - schema_order.begin(); };

    for (const ComicChange& one : changes) {
        const std::string name{named_of(one.field).name};
        tal::xml::Node* there = tal::xml::child(root, name);

        if (one.as.empty()) {
            std::erase_if(root.children, [&name](const tal::xml::Node& node) { return node.kind == tal::xml::Kind::element && node.name == name; });

            continue;
        }

        const std::string value = one.field == ComicField::format && one.as == "special" ? std::string{"Special"} : one.as;

        if (there != nullptr) {
            tal::xml::set_text(*there, value);

            continue;
        }

        const auto after = std::find_if(root.children.begin(), root.children.end(), [&](const tal::xml::Node& node) { return node.kind == tal::xml::Kind::element && rank(node.name) > rank(name); });
        tal::xml::Node made;

        made.name = name;
        tal::xml::set_text(made, value);
        root.children.insert(after, std::move(made));
    }

    return tal::xml::written(document);
}

// What the file of the comic `one`, which says `told`, is to say of its series, its number and its
// title for `server`. Kavita takes a number alone for a chapter, so a volume goes there as the
// volume alone; Komga puts the volume after the name of the series, so there it is the number. The
// year a series began in is the volume of its issues, as ComicRack writes it. A title stays that
// the name of the comic does not say.
ComicTold told_as(const Comic& one, ComicTold told, Server server) {
    const auto dated = [](const std::string& volume) { return std::atoi(volume.c_str()) >= first_comic_year; };
    const auto number = [](std::string& held, const std::string& wanted) {
        if (comic_number(held) != wanted) held = wanted;
    };

    told.series = one.series;

    if (!one.title.empty()) told.title = one.title;

    if (one.year) told.year = one.year;

    switch (one.form) {
        case ComicForm::alone: break;
        case ComicForm::volume:
            if (server == Server::kavita) {
                number(told.volume, one.number);
                told.number.clear();
            } else {
                number(told.number, one.number);

                if (!dated(told.volume) && told.volume != "1") told.volume = one.began ? std::to_string(*one.began) : std::string{};
            }

            break;
        case ComicForm::issue:
            number(told.number, one.number);

            if (!one.within.empty()) number(told.volume, one.within);
            else if (told.volume.empty() && one.began) told.volume = std::to_string(*one.began);

            break;
        case ComicForm::special:
            number(told.number, one.number);

            if (told.format.empty()) told.format = "special";

            break;
    }

    return told;
}

// What a comic says, `one`, as the files of twa keep it.
tal::json::Value told_saved(const ComicTold& one) {
    tal::json::Value made = tal::json::Value::object();

    for (const NamedField& field : told_fields)
        if (std::string text = told_in(one, field.field); !text.empty()) made.put(std::string{field.kept}, std::move(text));

    return made;
}

// What `record` keeps (`told_saved`).
ComicTold told_kept(const tal::json::Value& record) {
    ComicTold made;

    if (record.kind() != tal::json::Kind::object) return made;

    for (const NamedField& field : told_fields) {
        const tal::json::Value* found = record.find(field.kept);

        if (found == nullptr || found->kind() != tal::json::Kind::string) continue;

        if (field.held != nullptr) made.*field.held = found->string();
        else if (const int year = std::atoi(found->string().c_str()); year > 0) made.year = year;
    }

    return made;
}

// The changes `all` as the files of twa keep them.
tal::json::Value changes_saved(const std::vector<ComicChange>& all) {
    tal::json::Value made = tal::json::Value::array();

    for (const ComicChange& one : all) {
        tal::json::Value each = tal::json::Value::object();

        each.put("field", std::string{named_of(one.field).kept});
        each.put("was", one.was);
        each.put("as", one.as);
        made.push(std::move(each));
    }

    return made;
}

// The changes `record` keeps (`changes_saved`).
std::vector<ComicChange> changes_kept(const tal::json::Value& record) {
    std::vector<ComicChange> made;

    for (std::size_t at = 0; record.kind() == tal::json::Kind::array && at < record.size(); ++at) {
        const tal::json::Value& each = record.at(at);
        const auto text = [&each](std::string_view name) {
            const tal::json::Value* found = each.kind() == tal::json::Kind::object ? each.find(name) : nullptr;

            return found != nullptr && found->kind() == tal::json::Kind::string ? found->string() : std::string{};
        };
        const std::string kept = text("field");
        const auto field = std::find_if(told_fields.begin(), told_fields.end(), [&kept](const NamedField& one) { return one.kept == kept; });

        if (field != told_fields.end()) made.push_back(ComicChange{field->field, text("was"), text("as")});
    }

    return made;
}

// Whether `name` says itself that its number is of a volume: "v03", "tom 3", "Vol. 3".
bool volume_marked(std::string_view name) {
    static const std::regex mark{R"((^|[\s_.(\[-])(?:v|t|tom|vol|volume)[\s_.]*\d)", std::regex::icase};

    return name.size() < 512 && std::regex_search(std::string{name}, mark);
}

// The comic `named` by its file as what lies inside it, `told`, says, over the name where the two
// differ. The volume from 1900 on is the year its series began in. A number and another volume are
// of an issue in that volume, but volume 1, which programs write of a series that has no other. The
// number alone is what the name says it is, else of a volume for a manga and for what was bound as
// a book, of an issue otherwise; a bare number in the name (not `marked`, `volume_marked`) says
// nothing against an issue of a series known by its year. What came out as a special is one.
Comic agreed(Comic named, const ComicTold& told, bool marked) {
    static const std::set<std::string> bound{"tpb", "tbp", "trade paperback", "hc", "hardcover", "gn", "graphic novel", "album", "omnibus", "compendium"};
    static const std::set<std::string> apart{"special", "annual", "reference", "fcbd"};
    static const std::regex numbered{R"(^(?:tom|vol(?:ume)?\.?|issue|chapter|zeszyt|#)?\s*#?\d+$)", std::regex::icase};
    const std::string number = comic_number(told.number);
    std::string volume = comic_number(told.volume);

    if (!told.series.empty()) named.series = told.series;

    if (std::atoi(volume.c_str()) >= first_comic_year) {
        named.began = std::atoi(volume.c_str());
        volume.clear();

        if (named.form == ComicForm::volume && !marked && !number.empty()) named.form = ComicForm::alone;
    }

    if (volume == "1" && !number.empty() && number != volume) volume.clear();

    if (apart.contains(told.format)) {
        named.form = ComicForm::special;
        named.within.clear();

        if (!number.empty()) named.number = number;
        else if (named.number.empty()) named.number = "1";
    } else if (named.form != ComicForm::special && (!number.empty() || !volume.empty())) {
        if (!number.empty() && !volume.empty() && number != volume) {
            named.form = ComicForm::issue;
            named.within = volume;
        } else if (!volume.empty()) {
            named.form = ComicForm::volume;
            named.within.clear();
        } else if (named.form == ComicForm::alone) {
            named.form = told.manga() || bound.contains(told.format) ? ComicForm::volume : ComicForm::issue;
        }

        named.number = number.empty() ? volume : number;
    }

    if (!told.title.empty() && !std::regex_match(told.title, numbered) && series_key(told.title) != series_key(named.series)) named.title = told.title;

    if (told.year) named.year = told.year;

    return named;
}

// The name of the folder of the series of `one`; with the year it began in when `dated`, in curly
// brackets, since Kavita leaves out of the name of a series what stands in round ones.
std::string comic_folder(const Comic& one, bool dated) { return file_safe(one.series) + (dated && one.began ? " {" + std::to_string(*one.began) + "}" : std::string{}); }

// The place of `one` in the folder `folder` of its series, the name of its file without its ending
// begun with that of the folder: "Thorgal v03 - Trzech starców z krainy Aran", "Saga #001", "Saga
// SP01 - Szkicownik". A title with a digit stays out of it, since Kavita may take it for a number.
ComicPlace comic_placed(const Comic& one, const std::string& folder) {
    const std::string title = one.form == ComicForm::alone || std::any_of(one.title.begin(), one.title.end(), digit) ? std::string{} : file_safe(one.title);

    return ComicPlace{folder, folder + mark_of(one) + (title.empty() ? std::string{} : " - " + title)};
}

// The number of `one` as a column shows it: "3", "#12", "v2 #12", "SP1"; empty for one alone.
std::string number_said(const Comic& one) {
    switch (one.form) {
        case ComicForm::volume: return one.number;
        case ComicForm::issue: return (one.within.empty() ? std::string{} : "v" + one.within + " ") + "#" + one.number;
        case ComicForm::special: return "SP" + one.number;
        case ComicForm::alone: break;
    }

    return {};
}

// Whether `one` and `other`, of one series, are the same of it.
bool same_number(const Comic& one, const Comic& other) { return one.form == other.form && one.number == other.number && one.within == other.within; }

// What the comics `held` of one series miss from the first to the last they have, as runs of
// numbers, of volumes and of issues apart (a range holds every number in it, a part of a number is
// none); and the numbers held twice, as they are said. Issues counted anew in every volume miss
// nothing that can be told.
ComicGaps comic_gaps(const std::vector<Comic>& held) {
    std::set<int> volumes;
    std::set<int> issues;
    std::map<std::string, int> times;
    bool nested = false;
    ComicGaps made;

    for (const Comic& one : held) {
        if (one.form == ComicForm::alone) continue;

        if (++times[number_said(one)] == 2) made.repeated.push_back(number_said(one));

        if (one.form == ComicForm::special || one.number.find('.') != std::string::npos) continue;

        nested = nested || !one.within.empty();

        const std::size_t dash = one.number.find('-');
        const int from = std::atoi(one.number.c_str());
        const int to = dash == std::string::npos ? from : std::atoi(one.number.c_str() + dash + 1);

        for (int number = from; number <= to; ++number) (one.form == ComicForm::volume ? volumes : issues).insert(number);
    }

    const auto missing = [](const std::set<int>& all) {
        std::vector<std::pair<int, int>> runs;
        int next = 1;

        for (const int number : all) {
            if (number > next) runs.emplace_back(next, number - 1);

            next = std::max(next, number + 1);
        }

        return runs;
    };

    made.volumes = missing(volumes);

    if (!nested) made.issues = missing(issues);

    return made;
}

// Takes the number `text` says for `one`: "3" a volume, "#12" an issue, "v2 #12" one of the second
// volume, "SP1" a special, nothing one alone; false, `one` as it was, for what is none.
bool take_number(Comic& one, std::string_view text) {
    static const std::regex shape{R"(^\s*(?:(?:v|t)\.?\s*)?([\d.,\s-]*?)\s*(#|sp)?\s*([\d.,-]+)?\s*$)", std::regex::icase};

    const std::string given{text};
    std::smatch found;

    if (given.size() > 64 || !std::regex_match(given, found, shape)) return false;

    const bool marked = found[2].matched;
    const std::string first = found.str(1).find_first_not_of(' ') == std::string::npos ? std::string{} : found.str(1);
    const std::string before = marked ? first : first + found.str(3);
    const std::string leading = comic_number(before);

    if (!before.empty() && leading.empty()) return false;

    if (!marked) {
        one.form = leading.empty() ? ComicForm::alone : ComicForm::volume;
        one.number = leading;
        one.within.clear();

        return true;
    }

    const std::string number = comic_number(found.str(3));
    const bool issue = found.str(2) == "#";

    if (number.empty() || (!issue && !leading.empty())) return false;

    one.form = issue ? ComicForm::issue : ComicForm::special;
    one.number = number;
    one.within = leading;

    return true;
}

// `one` in one line, as it is kept, its parts by "|", which no name of a file holds: "Daredevil
// {2019} | #1 | Tytuł | 1992".
std::string comic_written(const Comic& one) {
    const auto part = [](std::string text) {
        std::replace(text.begin(), text.end(), '|', ' ');

        return text;
    };

    return part(one.series) + (one.began ? " {" + std::to_string(*one.began) + "}" : std::string{}) + " | " + number_said(one) + " | " + part(one.title) + " | " + (one.year ? std::to_string(*one.year) : std::string{});
}

// The comic the line `text` says, by its parts (`comic_written`), or, without "|", as the name of a
// file would; none without a series.
std::optional<Comic> comic_typed(std::string_view text, int now) {
    if (text.find('|') == std::string_view::npos) {
        Comic made = comic_named(text, {}, now);

        return made.series.empty() ? std::nullopt : std::optional<Comic>{std::move(made)};
    }

    std::vector<std::string> parts;

    for (std::size_t from = 0; from <= text.size();) {
        const std::size_t end = std::min(text.find('|', from), text.size());

        parts.push_back(bare(text.substr(from, end - from)));
        from = end + 1;
    }

    parts.resize(4);

    Comic made;
    static const std::regex dated{R"(^(.*?)\s*\{(\d{4})\}$)"};
    std::smatch found;

    made.series = parts[0];
    made.title = parts[2];
    made.year = year_of(parts[3], now);

    if (parts[0].size() < 512 && std::regex_match(parts[0], found, dated)) {
        made.began = year_of(found.str(2), now);

        if (made.began) made.series = found.str(1);
    }

    if (made.series.empty() || !take_number(made, parts[1])) return std::nullopt;

    return made;
}

}
