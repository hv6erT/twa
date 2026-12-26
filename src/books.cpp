#include "books.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <map>
#include <regex>
#include <set>
#include <utility>

#include "tal/path.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"
#include "tal/xml.hpp"

#include "codepages.hpp"
#include "said.hpp"

// Books, spoken and to be read: what the name of a file or a folder, the tags of a recording and
// the descriptions inside e-books say of one, and where the layout of a server puts it.

namespace twa {

namespace {

// The endings of e-books, in lower case.
constexpr std::array<std::string_view, 4> ebook_endings{"epub", "mobi", "azw3", "pdf"};

// The first year a book is taken to be of: a smaller number in a name is something else.
constexpr int first_book_year = 1450;

// How much of a title, a name or a series is kept, in bytes: more than any book has.
constexpr std::size_t longest_name = 500;

// How long a number of a volume is written, at most.
constexpr std::size_t longest_volume = 32;

// What a description twa wrote beside a book says made it.
constexpr std::string_view opf_generator = "twa";

// How many narrators a book is named by: past that they are an ensemble.
constexpr std::size_t most_narrators = 2;

// `text` without the spaces, dashes, commas and underscores around it.
std::string trimmed(std::string_view text) {
    constexpr std::string_view edge = " \t\r\n-_,;";
    const std::size_t first = text.find_first_not_of(edge);

    return first == std::string_view::npos ? std::string{} : std::string{text.substr(first, text.find_last_not_of(edge) - first + 1)};
}

// `text` with every run of white space made one space, trimmed of them; no more of it than
// `longest_name`, as what files hold may be of any length and patterns are sought in it.
std::string spaced(std::string_view text) {
    std::string made;

    for (const char one : text) {
        if (made.size() >= longest_name && (static_cast<unsigned char>(one) & 0xC0U) != 0x80U) break;

        const bool blank = one == ' ' || one == '\t' || one == '\n' || one == '\r';

        if (!blank) made += one;
        else if (!made.empty() && made.back() != ' ') made += ' ';
    }

    while (!made.empty() && made.back() == ' ') made.pop_back();

    return made;
}

// The year `text` begins with, when a book can be of it on the disk `now`; none without one.
std::optional<int> year_in(std::string_view text, int now) {
    if (text.size() < 4 || !std::all_of(text.begin(), text.begin() + 4, [](char one) { return one >= '0' && one <= '9'; })) return std::nullopt;

    if (text.size() > 4 && text[4] >= '0' && text[4] <= '9') return std::nullopt;

    const int made = (text[0] - '0') * 1000 + (text[1] - '0') * 100 + (text[2] - '0') * 10 + (text[3] - '0');

    return made >= first_book_year && made <= now ? std::optional<int>{made} : std::nullopt;
}

// The parts of `text` between `between`, each trimmed, the empty ones left out.
std::vector<std::string> parted(std::string_view text, std::string_view between) {
    std::vector<std::string> made;
    std::size_t from = 0;

    while (from <= text.size()) {
        const std::size_t end = std::min(text.find(between, from), text.size());

        if (std::string part = trimmed(text.substr(from, end - from)); !part.empty()) made.push_back(std::move(part));

        from = end + between.size();
    }

    return made;
}

// The people `text` names, parted by any of `marks`, a "&" or a semicolon.
std::vector<std::string> people(std::string_view text, bool commas) {
    std::string even{text};

    for (const std::string_view mark : {std::string_view{" & "}, std::string_view{" and "}, std::string_view{" i "}, std::string_view{"/"}})
        for (std::size_t at = even.find(mark); at != std::string::npos; at = even.find(mark, at + 1)) even.replace(at, mark.size(), ";");

    if (commas) std::replace(even.begin(), even.end(), ',', ';');

    return parted(even, ";");
}

// `all` parted by ", ".
std::string listed_so(const std::vector<std::string>& all) {
    std::string made;

    for (const std::string& one : all) made += (made.empty() ? "" : ", ") + one;

    return made;
}

// The words of `text` as they are compared: without case and marks, each run of letters and digits.
std::vector<std::string> compared_words(std::string_view text) {
    const std::string folded = tal::text::folded(tal::text::unmarked(text));
    std::vector<std::string> made;
    std::string word;

    for (const char one : folded) {
        const auto code = static_cast<unsigned char>(one);

        if (code >= 0x80 || std::isalnum(code) != 0) word += one;
        else if (!word.empty()) made.push_back(std::exchange(word, {}));
    }

    if (!word.empty()) made.push_back(std::move(word));

    return made;
}

// Takes from `name` what `pattern` finds, `taken` told of it; whether it was found.
template <typename Taken>
bool cut(std::string& name, const std::regex& pattern, Taken taken) {
    std::smatch found;

    if (!std::regex_search(name, found, pattern)) return false;

    taken(found);
    name = found.prefix().str() + " " + found.suffix().str();

    return true;
}

// Whether `text` begins with a capital letter.
bool capital(std::string_view text) {
    std::size_t at = 0;

    if (text.empty()) return false;

    (void)tal::text::decoded(text, at);

    const std::string first{text.substr(0, at)};

    return tal::text::lowered(first) != first;
}

// `name` without what is not of the book in it, told into `made`: its narrator ("{Anna Nowak}",
// "(czyta Anna Nowak)", "czyta Anna Nowak" at the end), its year in brackets, the series in them
// ("(Trylogia #2)", "[Trylogia 2]"), and dropped: the numbers of Audible and of Calibre, the words
// of formats and of recordings ("[audiobook PL]", "mp3 128kbps"). A name of one word has its
// underscores, else its dots, as spaces.
std::string bared(std::string name, Book& made, int now) {
    static const std::regex braced{R"(\{([^}]*)\})"};
    static const std::regex read_within{R"([\[(]\s*(?:czytaj(?:ą|a)|czyta|czyt\.|lektor(?:ka|zy)?|read by|narrated by)\s*:?\s+([^\])]+)[\])])", std::regex::icase};
    static const std::regex read_after{R"((?:\s[-,]?\s*|^)(?:czytaj(?:ą|a)|czyta|czyt\.|lektor(?:ka|zy)?:|read by|narrated by)\s*:?\s+(\S.*)$)", std::regex::icase};
    static const std::regex audible{R"(\[B0[A-Z0-9]{8}\])"};
    static const std::regex dated{R"([\[(](\d{4})[\])])"};
    static const std::regex numbered{R"(\s\(\d{1,6}\)\s*$)"};
    static const std::regex series_within{R"(\(([^()]+?),?\s*(?:#|tom\s|t\.\s?|vol(?:ume|\.)?\s|book\s|cz(?:ęść|\.)?\s)\s*(\d{1,3}(?:[.,]\d{1,2})?)\))", std::regex::icase};
    static const std::regex series_before{R"(^\s*\[([^\]]+?)\s+#?(\d{1,3}(?:[.,]\d{1,2})?)\]\s*)"};
    static const std::regex formal{
        R"([\[(][^\])]*\b(?:audiobook|audio\s?book|s(?:ł|l)uchowisko|mp3|m4b|aac|flac|opus|epub|mobi|azw3|pdf|kbps|unabridged|abridged|retail|e-?book|polish|pl)\b[^\])]*[\])])", std::regex::icase};
    static const std::regex formal_after{R"((?:\s[-,]?\s*)(?:audiobook|mp3|m4b|unabridged|abridged|e-?book|\d{2,3}\s?kbps|pl)\s*$)", std::regex::icase};
    static const std::regex formal_before{R"(^\s*(?:audiobook|e-?book)\s*[-:]?\s+)", std::regex::icase};

    const std::string given = name;

    if (name.find(' ') == std::string::npos) {
        if (name.find('_') != std::string::npos) std::replace(name.begin(), name.end(), '_', ' ');
        else std::replace(name.begin(), name.end(), '.', ' ');
    }

    for (const std::string_view dash : {std::string_view{" – "}, std::string_view{" — "}})
        for (std::size_t at = name.find(dash); at != std::string::npos; at = name.find(dash)) name.replace(at, dash.size(), " - ");

    const auto read_by = [&made](const std::smatch& found) {
        if (made.narrator.empty()) made.narrator = narrator_tidied(found.str(1));
    };
    const auto dropped = [](const std::smatch&) {};

    (void)cut(name, braced, read_by);
    (void)cut(name, read_within, read_by);

    while (cut(name, audible, dropped) || cut(name, formal, dropped)) {
    }

    while (cut(name, formal_after, dropped) || cut(name, formal_before, dropped)) {
    }

    if (std::smatch found; std::regex_search(name, found, read_after) && capital(found.str(1))) (void)cut(name, read_after, read_by);

    while (cut(name, formal_after, dropped)) {
    }

    if (std::smatch found; std::regex_search(name, found, dated))
        if (const std::optional<int> year = year_in(found.str(1), now)) {
            (void)cut(name, dated, dropped);
            made.year = year;
        }

    (void)cut(name, numbered, dropped);

    for (const std::regex* pattern : {&series_within, &series_before})
        (void)cut(name, *pattern, [&made](const std::smatch& found) {
            made.series = trimmed(found.str(1));
            made.volume = volume_tidied(found.str(2));
        });

    std::string rest = trimmed(spaced(name));

    // A number alone is no title where words stood beside it ("audiobook 7").
    const auto letters = [](const std::string& text) { return std::any_of(text.begin(), text.end(), [](char one) { return std::isalpha(static_cast<unsigned char>(one)) != 0 || static_cast<unsigned char>(one) >= 0x80; }); };

    return letters(rest) || !letters(given) ? rest : trimmed(spaced(given));
}

// Takes the volume ("1. ", "02 - ", "Vol 2 - ", "Tom 2. ") and the year ("1886 - ") before the
// title from the start of `name` into `made`, in any order.
void led(std::string& name, Book& made, int now) {
    static const std::regex sequence{
        R"(^(?:(?:vol(?:ume)?|tom|t|book|cz(?:ęść)?)\b\.?\s*)?(\d{1,3}(?:[.,]\d{1,2})?)\s*(?:\.\s+|\s-\s+|\.\s*-\s+)(\S.*)$)", std::regex::icase};
    static const std::regex dated{R"(^\(?(\d{4})\)?\s*-\s+(\S.*)$)"};
    std::smatch found;

    for (int turn = 0; turn < 2; ++turn) {
        if (std::regex_match(name, found, dated) && !made.year)
            if (const std::optional<int> year = year_in(found.str(1), now)) {
                const std::string rest = found.str(2);

                made.year = year;
                name = rest;

                continue;
            }

        if (made.volume.empty() && std::regex_match(name, found, sequence)) {
            const std::string rest = found.str(2);

            made.volume = volume_tidied(found.str(1));
            name = rest;
        }
    }
}

// The name `part` as a series with a number ("Trylogia 2", "Trylogia, tom 2", "Trylogia #2") told
// into `made`; whether it is one.
bool numbered_series(const std::string& part, Book& made) {
    static const std::regex pattern{R"(^(.*?\S)[\s,]+(?:#|tom\s+|t\.\s*|vol(?:ume|\.)?\s*|book\s+|cz(?:ęść|\.)?\s*)?(\d{1,3}(?:[.,]\d{1,2})?)$)", std::regex::icase};
    std::smatch found;

    if (!std::regex_match(part, found, pattern)) return false;

    made.series = trimmed(found.str(1));
    made.volume = volume_tidied(found.str(2));

    return true;
}

// The number `part` is whole ("2", "Vol 2", "tom 2"), or empty.
std::string volume_alone(const std::string& part) {
    static const std::regex pattern{R"(^(?:vol(?:ume)?\.?\s*|tom\s*|t\.\s*|book\s*|cz(?:ęść|\.)?\s*|#)?(\d{1,3}(?:[.,]\d{1,2})?)$)", std::regex::icase};
    std::smatch found;

    return std::regex_match(part, found, pattern) ? volume_tidied(found.str(1)) : std::string{};
}

// The value of a field as text.
std::string said_by(const tal::meta::Field& field) {
    if (const auto* text = std::get_if<std::string>(&field.value)) return spaced(unmangled(*text));

    return std::to_string(std::get<std::int64_t>(field.value));
}

// The first value among `fields` whose key is one of `keys`, in any case of letters; a freeform
// field of ID3 or of MP4 goes by its name alone ("TXXX:SERIES", "----:com.apple.iTunes:SERIES").
std::string value_of(const std::vector<tal::meta::Field>& fields, std::initializer_list<std::string_view> keys) {
    for (const std::string_view wanted : keys)
        for (const tal::meta::Field& field : fields) {
            const std::string key = tal::text::lowered(field.key);
            const std::size_t colon = key.starts_with("txxx:") || key.starts_with("----:") ? key.rfind(':') + 1 : 0;

            if (key.substr(colon) != tal::text::lowered(wanted)) continue;

            if (std::string value = said_by(field); !value.empty()) return value;
        }

    return {};
}

// The name of `node` without its namespace.
std::string_view local(const tal::xml::Node& node) {
    const std::string_view name = node.name;
    const std::size_t colon = name.find(':');

    return colon == std::string_view::npos ? name : name.substr(colon + 1);
}

// The first child of `node` named `name` whatever its namespace, or none.
const tal::xml::Node* local_child(const tal::xml::Node& node, std::string_view name) {
    const auto found = std::find_if(node.children.begin(), node.children.end(), [name](const tal::xml::Node& one) { return one.kind == tal::xml::Kind::element && local(one) == name; });

    return found != node.children.end() ? &*found : nullptr;
}

// The attribute `name` of `node` whatever its namespace, or empty.
std::string local_attribute(const tal::xml::Node& node, std::string_view name) {
    for (const tal::xml::Attribute& one : node.attributes) {
        const std::size_t colon = one.name.find(':');

        if (std::string_view{one.name}.substr(colon == std::string::npos ? 0 : colon + 1) == name) return one.value;
    }

    return {};
}

// The prefix of the name of `node` with its colon ("dc:"), or empty.
std::string prefix_of(const tal::xml::Node& node) { return node.name.substr(0, node.name.size() - local(node).size()); }

// Whether `one` is the entry of a package that says something more of the entry `id` of it.
bool says_more(const tal::xml::Node& one, const std::string& id) { return local(one) == "meta" && !id.empty() && local_attribute(one, "refines") == "#" + id; }

// The numbers of the entries `one` and all in it have.
void gather_ids(const tal::xml::Node& one, std::set<std::string>& into) {
    if (std::string id = local_attribute(one, "id"); !id.empty()) into.insert(std::move(id));

    for (const tal::xml::Node& child : one.children) gather_ids(child, into);
}

// The metadata of a package as it is changed entry by entry: those told apart by their place, what
// refines one going with it.
class PackageMetadata {
public:
    PackageMetadata(tal::xml::Node& package, tal::xml::Node& metadata) : package_(package), metadata_(metadata) {}

    // The title said to be `title`: the first that says anything takes it, or a new one.
    void say_title(const std::string& title) {
        for (tal::xml::Node& one : metadata_.children) {
            if (local(one) != "title") continue;

            const std::string held = spaced(tal::xml::text(one));

            if (held.empty()) continue;

            if (held != title) tal::xml::set_text(one, title);

            return;
        }

        metadata_.children.push_back(told("title", title));
    }

    // The authors said to be `authors`: those there take their names in turn, without the form they
    // were sorted by; those too many go, those too few come after them.
    void say_authors(const std::vector<std::string>& authors) {
        std::vector<tal::xml::Node> kept;
        std::vector<std::string> gone;
        std::vector<std::string> renamed;
        std::size_t next = 0;
        std::size_t after = 0;

        for (tal::xml::Node& one : metadata_.children) {
            const bool author = local(one) == "creator" && of_author(one);

            if (author && next == authors.size()) {
                gone.push_back(local_attribute(one, "id"));

                continue;
            }

            if (author) {
                tal::xml::set_text(one, authors[next++]);
                std::erase_if(one.attributes, [](const tal::xml::Attribute& held) { return held.name.ends_with("file-as"); });
                renamed.push_back(local_attribute(one, "id"));
            }

            kept.push_back(one);

            if (author) after = kept.size();
        }

        if (after == 0) after = kept.size();

        for (; next < authors.size(); ++next, ++after) kept.insert(kept.begin() + static_cast<std::ptrdiff_t>(after), told("creator", authors[next]));

        metadata_.children = std::move(kept);

        for (const std::string& id : gone) forget(id, {});

        for (const std::string& id : renamed) forget(id, "file-as");
    }

    // The series said to be `series`, its volume `volume`, as Calibre says it, and in an EPUB 3 as
    // that does too.
    void say_series(const std::string& series, const std::string& volume) {
        note("calibre:series", series);
        note("calibre:series_index", volume);

        if (local_attribute(package_, "version").starts_with('3')) collect(series, volume);
    }

private:
    // Whether the creator `one` is an author: in that role, or in none.
    [[nodiscard]] bool of_author(const tal::xml::Node& one) const {
        std::string role = tal::text::lowered(local_attribute(one, "role"));

        if (role.empty())
            for (const tal::xml::Node& other : metadata_.children)
                if (says_more(other, local_attribute(one, "id")) && local_attribute(other, "property") == "role") role = tal::text::lowered(spaced(tal::xml::text(other)));

        return role.empty() || role == "aut";
    }

    // What refines the entry `id` goes: its `property`, or all of it for none.
    void forget(const std::string& id, std::string_view property) {
        std::erase_if(metadata_.children, [&](const tal::xml::Node& one) { return says_more(one, id) && (property.empty() || local_attribute(one, "property") == property); });
    }

    // A new entry of Dublin Core named `name` that says `text`, its namespace with it where the
    // package gives it no prefix.
    [[nodiscard]] tal::xml::Node told(std::string_view name, const std::string& text) const {
        constexpr std::string_view dublin_core = "http://purl.org/dc/elements/1.1/";
        std::string prefix;
        tal::xml::Node made;

        for (const tal::xml::Node* holder : {&metadata_, &package_})
            for (const tal::xml::Attribute& one : holder->attributes)
                if (prefix.empty() && one.value == dublin_core && one.name.starts_with("xmlns:")) prefix = one.name.substr(6);

        made.name = (prefix.empty() ? std::string{"dc"} : prefix) + ":" + std::string{name};

        if (prefix.empty()) made.attributes.push_back({"xmlns:dc", std::string{dublin_core}});

        tal::xml::set_text(made, text);

        return made;
    }

    // The entry of EPUB 2 named `name` said to be `content`; without a content it goes.
    void note(std::string_view name, const std::string& content) {
        const auto named = [name](const tal::xml::Node& one) { return local(one) == "meta" && local_attribute(one, "name") == name; };
        const auto found = std::find_if(metadata_.children.begin(), metadata_.children.end(), named);

        if (content.empty()) {
            std::erase_if(metadata_.children, named);
        } else if (found != metadata_.children.end()) {
            if (local_attribute(*found, "content") != content) tal::xml::set_attribute(*found, "content", content);
        } else {
            tal::xml::Node made;

            made.name = prefix_of(metadata_) + "meta";
            made.attributes = {{"name", std::string{name}}, {"content", content}};
            metadata_.children.push_back(std::move(made));
        }
    }

    // The series of the book as EPUB 3 says it: the collection it belongs to that is a series (or
    // is not told apart) takes its name and its volume, or a new one says them.
    void collect(const std::string& series, const std::string& volume) {
        std::string id;

        for (tal::xml::Node& one : metadata_.children) {
            if (local(one) != "meta" || local_attribute(one, "property") != "belongs-to-collection") continue;

            const std::string its = local_attribute(one, "id");
            const auto kind = std::find_if(metadata_.children.begin(), metadata_.children.end(), [&its](const tal::xml::Node& other) { return says_more(other, its) && local_attribute(other, "property") == "collection-type"; });

            if (kind != metadata_.children.end() && spaced(tal::xml::text(*kind)) != "series") continue;

            id = its.empty() ? free_id() : its;

            if (its.empty()) tal::xml::set_attribute(one, "id", id);

            if (spaced(tal::xml::text(one)) != series) tal::xml::set_text(one, series);

            break;
        }

        if (id.empty()) {
            id = free_id();
            metadata_.children.push_back(property({{"property", "belongs-to-collection"}, {"id", id}}, series));
            metadata_.children.push_back(property({{"refines", "#" + id}, {"property", "collection-type"}}, "series"));
        }

        forget(id, "group-position");

        if (!volume.empty()) metadata_.children.push_back(property({{"refines", "#" + id}, {"property", "group-position"}}, volume));
    }

    // An entry of EPUB 3 with `attributes` that says `text`.
    [[nodiscard]] tal::xml::Node property(std::vector<tal::xml::Attribute> attributes, const std::string& text) const {
        tal::xml::Node made;

        made.name = prefix_of(metadata_) + "meta";
        made.attributes = std::move(attributes);
        tal::xml::set_text(made, text);

        return made;
    }

    // A number no entry of the package has.
    [[nodiscard]] std::string free_id() const {
        std::set<std::string> held;
        std::string made = "series";

        gather_ids(package_, held);

        for (int number = 2; held.contains(made); ++number) made = "series-" + std::to_string(number);

        return made;
    }

    tal::xml::Node& package_;
    tal::xml::Node& metadata_;
};

// The number at `at` of `head`, `size` bytes with the highest first, or none past its end.
std::optional<std::uint32_t> number_at(const tal::Bytes& head, std::size_t at, std::size_t size) {
    if (at > head.size() || head.size() - at < size) return std::nullopt;

    std::uint32_t made = 0;

    for (std::size_t step = 0; step < size; ++step) made = (made << 8) | std::to_integer<std::uint32_t>(head[at + step]);

    return made;
}

// The `size` bytes at `at` of `head` as text, UTF-8 when `utf8`, else of Windows-1252; empty past
// its end.
std::string text_at(const tal::Bytes& head, std::size_t at, std::size_t size, bool utf8) {
    if (at > head.size() || head.size() - at < size) return {};

    std::string made;

    for (std::size_t step = 0; step < size; ++step) {
        const auto code = std::to_integer<unsigned char>(head[at + step]);

        if (utf8 || code < 0x80) made += static_cast<char>(code);
        else tal::text::append_utf8(made, static_cast<char32_t>(code));
    }

    return spaced(made);
}

// The volume `volume` for the name of a file in the order of a series: "02", "01.5".
std::string volume_ordered(const std::string& volume) { return volume.size() == 1 || (volume.size() > 1 && volume[1] == '.') ? "0" + volume : volume; }

}

// Whether `name` is of an e-book by its ending: EPUB, MOBI, AZW3 or PDF.
bool ebook(std::string_view name) {
    const std::string ending = tal::text::lowered(tal::Path{std::string{name}}.extension());

    return std::find(ebook_endings.begin(), ebook_endings.end(), ending) != ebook_endings.end();
}

// Whether `name` is of a recording a book is spoken in: sound, or M4B.
bool spoken(std::string_view name) { return sound(name) || tal::text::lowered(tal::Path{std::string{name}}.extension()) == "m4b"; }

// The volume `text` says as names hold it: "02" and "2/3" as "2", "1,5" as "1.5", "2.0" as "2";
// empty for what is no number.
std::string volume_tidied(std::string_view text) {
    static const std::regex number{R"(^\s*#?0*(\d+)(?:[.,](\d+))?\s*(?:/.*)?$)"};
    if (text.size() > longest_volume) return {};

    const std::string given{text};
    std::smatch found;

    if (!std::regex_match(given, found, number)) return {};

    std::string part = found.str(2);

    while (!part.empty() && part.back() == '0') part.pop_back();

    return found.str(1) + (part.empty() ? std::string{} : "." + part);
}

// The authors `text` names, first names first, parted by ", ": "Sienkiewicz, Henryk" as "Henryk
// Sienkiewicz" (one word, or one with a particle before it, then the first names); two whole names
// parted by a comma stay two people.
std::string author_tidied(std::string_view text) {
    std::vector<std::string> made;

    for (const std::string& one : people(spaced(text), false)) {
        const std::vector<std::string> parts = parted(one, ",");
        const bool turned = parts.size() == 2 && parts[0].find(' ') == std::string::npos;

        made.push_back(turned ? parts[1] + " " + parts[0] : spaced(listed_so(parts)));
    }

    return listed_so(made);
}

// The narrators `text` names, each apart.
std::vector<std::string> narrators_in(std::string_view text) { return people(spaced(text), true); }

// The narrators `text` names, parted by ", "; more than `most_narrators` are the ensemble in the
// words of the language.
std::string narrator_tidied(std::string_view text) {
    const std::vector<std::string> all = narrators_in(text);

    return all.size() > most_narrators ? said::books::ensemble() : listed_so(all);
}

// `text` as titles and series are compared: its words, without case, marks and what stands between.
std::string words_key(std::string_view text) {
    std::string made;

    for (const std::string& one : compared_words(text)) made += (made.empty() ? "" : " ") + one;

    return made;
}

// `author` as authors are compared: the words of the names in any order ("Sienkiewicz Henryk" is
// "Henryk Sienkiewicz", "J.R.R. Tolkien" is "J. R. R. Tolkien").
std::string author_key(std::string_view author) {
    std::vector<std::string> words = compared_words(author);
    std::string made;

    std::sort(words.begin(), words.end());

    for (const std::string& one : words) made += (made.empty() ? "" : " ") + one;

    return made;
}

// Whether `text` reads as the name of a person: two to four words, each with a capital letter but
// for the particles of surnames, and no digit nor a dash between them.
bool person_like(std::string_view text) {
    constexpr std::array<std::string_view, 12> particles{"van", "von", "de", "del", "der", "den", "di", "da", "du", "la", "le", "ten"};
    const std::vector<std::string> words = parted(text, " ");

    if (words.size() < 2 || words.size() > 4 || std::any_of(text.begin(), text.end(), [](char one) { return one >= '0' && one <= '9'; })) return false;

    if (text.find(" - ") != std::string_view::npos) return false;

    return capital(words.front()) && capital(words.back()) &&
           std::all_of(words.begin(), words.end(), [&particles](const std::string& one) { return capital(one) || std::find(particles.begin(), particles.end(), one) != particles.end(); });
}

// The book that `name`, of a folder or of a file without its ending, says it is on the disk `now`,
// in the folders `above` it (the outermost first): the author, then the series they are named by.
// After what is not of the book (`bared`) come the volume and the year before the title (`led`),
// then the parts between dashes: the author (known from above, he is passed by), a series with its
// number, the title. Of two parts without an author known the one that reads as a person is him,
// the first when both do or neither does.
Book book_named(std::string_view name, const std::vector<std::string>& above, int now) {
    Book made;
    std::string rest = bared(spaced(name), made, now);

    if (!above.empty()) made.author = author_tidied(above.front());

    if (above.size() > 1 && made.series.empty()) made.series = above[1];

    led(rest, made, now);

    std::vector<std::string> parts = parted(rest, " - ");
    const std::string author = author_key(made.author);

    if (!author.empty() && parts.size() > 1)
        if (const auto same = std::find_if(parts.begin(), parts.end(), [&author](const std::string& one) { return author_key(one) == author; }); same != parts.end()) parts.erase(same);

    if (parts.size() > 1 && made.author.empty()) {
        Book series;
        const bool named_first = numbered_series(parts[0], series) || !volume_alone(parts[1]).empty();
        const bool turned = parts.size() == 2 && person_like(parts[1]) && !person_like(parts[0]);

        if (turned) {
            made.author = author_tidied(parts[1]);
            parts.pop_back();
        } else if (!named_first) {
            made.author = author_tidied(parts[0]);
            parts.erase(parts.begin());
        }
    }

    if (parts.size() > 1) {
        if (const std::string volume = volume_alone(parts[1]); !volume.empty()) {
            made.volume = volume;

            if (parts.size() > 2) {
                made.series = parts[0];
                parts.erase(parts.begin(), parts.begin() + 2);
            } else {
                parts.pop_back();
            }
        } else if (numbered_series(parts[0], made)) {
            parts.erase(parts.begin());
        }
    }

    for (const std::string& one : parts) made.title += (made.title.empty() ? "" : " - ") + one;

    led(made.title, made, now);

    return made;
}

// The book the tags `told` of a recording say it is of: its author the artist of the album, else
// of the track; its title the album; its narrator a field of his own, else the composer, where it
// is no other than the author; its series and volume the movement, or fields of their own, else
// the grouping when it holds a number ("Trylogia #2"). The album is read as a name is
// (`book_named`), so what it holds beside the title is taken too.
Book book_tagged(const tal::meta::Description& told, int now) {
    Book made;
    Book named;

    made.author = author_tidied(value_of(told.fields, {"TPE2", "ALBUMARTIST", "ALBUM ARTIST", "aART"}));

    if (made.author.empty()) made.author = author_tidied(value_of(told.fields, {"TPE1", "ARTIST", "\xC2\xA9" "ART"}));

    if (const std::string album = value_of(told.fields, {"TALB", "ALBUM", "\xC2\xA9" "alb"}); !album.empty()) named = book_named(album, made.author.empty() ? std::vector<std::string>{} : std::vector<std::string>{made.author}, now);

    made.year = year_in(value_of(told.fields, {"TDRC", "TYER", "DATE", "YEAR", "\xC2\xA9" "day"}), now);
    made.narrator = narrator_tidied(value_of(told.fields, {"NARRATOR", "NARRATEDBY", "NARRATED BY", "READER", "LEKTOR", "\xC2\xA9nrt"}));

    if (made.narrator.empty())
        if (std::string composer = narrator_tidied(value_of(told.fields, {"TCOM", "COMPOSER", "\xC2\xA9wrt"})); author_key(composer) != author_key(made.author)) made.narrator = std::move(composer);

    made.series = value_of(told.fields, {"SERIES", "MVNM", "MOVEMENTNAME", "\xC2\xA9mvn"});
    made.volume = volume_tidied(value_of(told.fields, {"SERIES-PART", "SERIESPART", "SERIES_PART", "VOLUME", "MVIN", "MOVEMENT", "\xC2\xA9mvi"}));

    if (made.series.empty()) {
        Book grouped;

        if (numbered_series(value_of(told.fields, {"TIT1", "GRP1", "GROUPING", "CONTENTGROUP", "\xC2\xA9grp"}), grouped)) {
            made.series = grouped.series;
            made.volume = grouped.volume;
        } else {
            made.volume.clear();
        }
    }

    return completed(std::move(made), named);
}

// The book the fields `told` of a document (PDF) say it is: its title and its author, when both are
// there and the title is not the name of the file it was printed from ("Microsoft Word - x.doc").
Book document_book(const tal::meta::Description& told, int now) {
    static const std::regex printed{R"(microsoft|untitled|\.(?:docx?|rtf|indd|qxd|odt|tex|pdf)\b)", std::regex::icase};
    Book made;
    const std::string title = value_of(told.fields, {"Title"});
    const std::string author = author_tidied(value_of(told.fields, {"Author"}));

    if (title.empty() || author.empty() || std::regex_search(title, printed)) return made;

    made = book_named(title, {author}, now);

    return made;
}

// `first` with what it does not say taken from `rest`: the series with its volume together, the
// volume alone only of the same series.
Book completed(Book first, const Book& rest) {
    if (first.author.empty()) first.author = rest.author;

    if (first.title.empty()) first.title = rest.title;

    if (!first.year) first.year = rest.year;

    if (first.narrator.empty()) first.narrator = rest.narrator;

    if (first.series.empty()) {
        first.series = rest.series;
        first.volume = rest.series.empty() && !first.volume.empty() ? first.volume : rest.volume;
    } else if (first.volume.empty() && (rest.series.empty() || words_key(rest.series) == words_key(first.series))) {
        first.volume = rest.volume;
    }

    return first;
}

// The place in an EPUB of its package, as its container `text` (META-INF/container.xml) says it, or
// empty.
std::string package_named(std::string_view text) {
    try {
        const tal::xml::Document document = tal::xml::parsed(text);
        const tal::xml::Node* container = tal::xml::root(document);
        const tal::xml::Node* files = container != nullptr ? local_child(*container, "rootfiles") : nullptr;
        const tal::xml::Node* file = files != nullptr ? local_child(*files, "rootfile") : nullptr;

        if (file != nullptr) return local_attribute(*file, "full-path");
    } catch (const tal::Trouble&) {
    }

    return {};
}

// The book an OPF package `text` describes (inside an EPUB, or beside a book as Calibre writes it):
// its title, its creators in the role of the author or in none, its narrators, the year of its
// publication, and its series as Calibre says it (`calibre:series`) or as EPUB 3 does
// (`belongs-to-collection`); its publisher, language and ISBN, the picture of its cover inside an
// EPUB (by its place there, relative to the package), whether twa wrote it (`opf_written`), and its
// authors word for word. None for what is no such package.
std::optional<BookDescription> opf_read(std::string_view text, int now) {
    tal::xml::Document document;

    try {
        document = tal::xml::parsed(text);
    } catch (const tal::Trouble&) {
        return std::nullopt;
    }

    const tal::xml::Node* package = tal::xml::root(document);
    const tal::xml::Node* metadata = package != nullptr && local(*package) == "package" ? local_child(*package, "metadata") : nullptr;

    if (metadata == nullptr) return std::nullopt;

    // What the entries of EPUB 3 that refine another say of it, by its number and their property.
    std::map<std::pair<std::string, std::string>, std::string> refined;

    for (const tal::xml::Node& one : metadata->children)
        if (local(one) == "meta")
            if (const std::string refines = local_attribute(one, "refines"); refines.starts_with('#')) refined[{refines.substr(1), local_attribute(one, "property")}] = spaced(tal::xml::text(one));

    const auto refining = [&refined](const tal::xml::Node& node, const std::string& property) {
        const auto found = refined.find({local_attribute(node, "id"), property});

        return found != refined.end() ? found->second : std::string{};
    };

    BookDescription described;
    Book& made = described.book;
    std::vector<std::string> authors;
    std::vector<std::string>& narrators = described.readers;
    std::string pictured;

    for (const tal::xml::Node& one : metadata->children) {
        if (one.kind != tal::xml::Kind::element) continue;

        const std::string_view name = local(one);
        const std::string value = spaced(tal::xml::text(one));

        if (name == "title" && made.title.empty()) {
            made.title = value;
        } else if ((name == "creator" || name == "contributor") && !value.empty()) {
            std::string role = tal::text::lowered(local_attribute(one, "role"));

            if (role.empty()) role = tal::text::lowered(refining(one, "role"));

            if (role == "nrt") narrators.push_back(value);
            else if (name == "creator" && (role.empty() || role == "aut")) {
                authors.push_back(author_tidied(value));
                described.creators += (described.creators.empty() ? "" : ", ") + value;
            }
        } else if (name == "publisher" && described.publisher.empty()) {
            described.publisher = value;
        } else if (name == "language" && described.language.empty()) {
            described.language = value;
        } else if (name == "identifier" && described.isbn.empty()) {
            const std::string lowered = tal::text::lowered(value);
            const std::string bare = lowered.starts_with("urn:isbn:") ? value.substr(9) : value;

            if (lowered.starts_with("urn:isbn:") || tal::text::lowered(local_attribute(one, "scheme")) == "isbn") std::copy_if(bare.begin(), bare.end(), std::back_inserter(described.isbn), [](char letter) { return letter != '-' && letter != ' '; });
        } else if (name == "date") {
            const std::string event = tal::text::lowered(local_attribute(one, "event"));

            if ((event.empty() || event.find("publication") != std::string::npos) && !made.year) made.year = year_in(value, now);
        } else if (name == "meta") {
            const std::string property = local_attribute(one, "name");

            if (property == "generator" && local_attribute(one, "content") == opf_generator) described.own = true;
            else if (property == "cover") pictured = local_attribute(one, "content");
            else if (property == "calibre:series") made.series = spaced(local_attribute(one, "content"));
            else if (property == "calibre:series_index") made.volume = volume_tidied(local_attribute(one, "content"));
        }
    }

    if (made.series.empty()) {
        made.volume.clear();

        for (const tal::xml::Node& one : metadata->children) {
            if (local(one) != "meta" || local_attribute(one, "property") != "belongs-to-collection") continue;

            if (const std::string kind = refining(one, "collection-type"); !kind.empty() && kind != "series") continue;

            made.series = spaced(tal::xml::text(one));
            made.volume = volume_tidied(refining(one, "group-position"));

            break;
        }
    }

    made.author = listed_so(authors);
    made.narrator = narrators.empty() ? std::string{} : narrator_tidied(listed_so(narrators));

    if (const tal::xml::Node* manifest = local_child(*package, "manifest"))
        for (const tal::xml::Node& one : manifest->children) {
            if (one.kind != tal::xml::Kind::element || local(one) != "item") continue;

            const std::string properties = " " + local_attribute(one, "properties") + " ";
            const bool named = !pictured.empty() && local_attribute(one, "id") == pictured;

            if (properties.find(" cover-image ") != std::string::npos || (named && described.cover.empty())) described.cover = local_attribute(one, "href");
        }

    return described;
}

// The description `one` as an OPF package beside a book, as Calibre writes one and Audiobookshelf
// and Jellyfin read it, marked as written by twa.
std::string opf_written(const BookDescription& one) {
    tal::xml::Document document;
    tal::xml::Node declaration;
    tal::xml::Node package;
    tal::xml::Node metadata;

    declaration.kind = tal::xml::Kind::declaration;
    declaration.name = "xml";
    declaration.attributes = {{"version", "1.0"}, {"encoding", "utf-8"}};
    package.name = "package";
    package.attributes = {{"xmlns", "http://www.idpf.org/2007/opf"}, {"version", "2.0"}};
    metadata.name = "metadata";
    metadata.attributes = {{"xmlns:dc", "http://purl.org/dc/elements/1.1/"}, {"xmlns:opf", "http://www.idpf.org/2007/opf"}};

    const auto add = [&metadata](std::string name, const std::string& value, std::vector<tal::xml::Attribute> attributes) {
        if (value.empty()) return;

        tal::xml::Node node;

        node.name = std::move(name);
        node.attributes = std::move(attributes);
        tal::xml::set_text(node, value);
        metadata.children.push_back(std::move(node));
    };
    const auto note = [&metadata](const std::string& name, const std::string& content) {
        if (content.empty()) return;

        tal::xml::Node node;

        node.name = "meta";
        node.attributes = {{"name", name}, {"content", content}};
        metadata.children.push_back(std::move(node));
    };

    add("dc:title", one.book.title, {});

    for (const std::string& author : parted(one.book.author, ", ")) add("dc:creator", author, {{"opf:role", "aut"}});

    for (const std::string& reader : one.readers) add("dc:creator", reader, {{"opf:role", "nrt"}});

    add("dc:publisher", one.publisher, {});
    add("dc:date", one.book.year ? std::to_string(*one.book.year) : std::string{}, {});
    add("dc:language", one.language, {});
    add("dc:identifier", one.isbn, {{"opf:scheme", "ISBN"}});
    note("calibre:series", one.book.series);
    note("calibre:series_index", one.book.series.empty() ? std::string{} : one.book.volume);
    note("generator", std::string{opf_generator});
    package.children.push_back(std::move(metadata));
    document.nodes = {std::move(declaration), std::move(package)};

    return tal::xml::written(document);
}

// The OPF package `text` of an EPUB saying `as` in place of what it says of its title, its authors
// and its series: only what differs is written, what `as` leaves empty stays as it was, and so does
// the rest of the package. None for what is no such package.
std::optional<std::string> opf_rewritten(std::string_view text, const BookPackage& as) {
    const std::optional<BookDescription> told = opf_read(text, 9999);

    if (!told) return std::nullopt;

    tal::xml::Document document = tal::xml::parsed(text);
    tal::xml::Node& package = *tal::xml::root(document);
    tal::xml::Node& metadata = *std::find_if(package.children.begin(), package.children.end(), [](const tal::xml::Node& one) { return one.kind == tal::xml::Kind::element && local(one) == "metadata"; });
    PackageMetadata changed{package, metadata};
    const Book& book = told->book;

    if (!as.title.empty() && as.title != book.title) changed.say_title(as.title);

    if (!as.author.empty() && as.author != told->creators) changed.say_authors(parted(as.author, ", "));

    if (!as.series.empty() && (as.series != book.series || (!as.volume.empty() && as.volume != book.volume))) changed.say_series(as.series, as.volume);

    return tal::xml::written(document);
}

// The book the head `head` of a MOBI or an AZW3 file says it is: the first record of its Palm
// database holds the header of the book, with its full title, then its EXTH records, of which 100
// names an author, 503 the title and 106 the date. None for what is no such file.
std::optional<Book> mobi_read(const tal::Bytes& head, int now) {
    constexpr std::uint32_t mobi_mark = 0x4D4F4249;
    constexpr std::uint32_t exth_mark = 0x45585448;
    constexpr std::uint32_t utf8_page = 65001;
    constexpr std::uint32_t most_records = 1000;
    const std::optional<std::uint32_t> first = number_at(head, 78, 4);

    if (!first || number_at(head, *first + std::size_t{16}, 4) != mobi_mark) return std::nullopt;

    const std::size_t record = *first;
    const std::uint32_t size = number_at(head, record + 20, 4).value_or(0);
    const bool utf8 = number_at(head, record + 28, 4) == utf8_page;
    Book made;
    std::vector<std::string> authors;

    if (const auto at = number_at(head, record + 84, 4), length = number_at(head, record + 88, 4); at && length) made.title = text_at(head, record + *at, *length, utf8);

    const std::size_t extra = record + 16 + size;

    if (number_at(head, extra, 4) == exth_mark) {
        const std::uint32_t count = std::min(number_at(head, extra + 8, 4).value_or(0), most_records);
        std::size_t at = extra + 12;

        for (std::uint32_t one = 0; one < count; ++one) {
            const std::optional<std::uint32_t> kind = number_at(head, at, 4);
            const std::optional<std::uint32_t> length = number_at(head, at + 4, 4);

            if (!kind || !length || *length < 8) break;

            const std::string value = text_at(head, at + 8, *length - 8, utf8);

            if (*kind == 100 && !value.empty()) authors.push_back(author_tidied(value));
            else if (*kind == 503 && !value.empty()) made.title = value;
            else if (*kind == 106) made.year = year_in(value, now);

            at += *length;
        }
    }

    made.author = listed_so(authors);

    return made;
}

// `one` as a name typed by hand holds it, all of it: "Author - Title (Year) {Narrator} [Series
// #2]".
std::string book_written(const Book& one) {
    std::string made = one.author + " - " + one.title;

    if (one.year) made += " (" + std::to_string(*one.year) + ")";

    if (!one.narrator.empty()) made += " {" + one.narrator + "}";

    if (!one.series.empty()) made += " [" + one.series + (one.volume.empty() ? std::string{} : " #" + one.volume) + "]";

    return made;
}

// The book `text` names, typed by hand or written by `book_written`: the author before the first
// dash, then the title, with the year, the narrator and the series after it when they are given.
// None without an author or a title.
std::optional<Book> book_typed(std::string_view text, int now) {
    static const std::regex series{R"(^(.*\S)\s*\[([^\]#]+?)\s*(?:#\s*([\d.,]+)\s*)?\]\s*$)"};
    static const std::regex narrator{R"(^(.*\S)\s*\{([^}]*)\}\s*$)"};
    static const std::regex year{R"(^(.*\S)\s*\((\d{4})\)\s*$)"};
    std::string rest = spaced(text);
    std::smatch found;
    Book made;

    if (std::regex_match(rest, found, series)) {
        made.series = found.str(2);
        made.volume = volume_tidied(found.str(3));
        rest = std::string{found.str(1)};
    }

    if (std::regex_match(rest, found, narrator)) {
        made.narrator = narrator_tidied(found.str(2));
        rest = std::string{found.str(1)};
    }

    if (std::regex_match(rest, found, year))
        if ((made.year = year_in(found.str(2), now))) rest = std::string{found.str(1)};

    const std::size_t dash = rest.find(" - ");

    if (dash == std::string::npos) return std::nullopt;

    made.author = trimmed(rest.substr(0, dash));
    made.title = trimmed(rest.substr(dash + 3));

    return made.author.empty() || made.title.empty() ? std::nullopt : std::optional<Book>{std::move(made)};
}

// Where the layout of `server` puts the book `one` under the root of a library that holds
// `holding`: its folder, and the name its own files take. Audiobookshelf reads the series, the
// volume, the year and the narrator from the names of folders; Jellyfin and Plex know the author
// and the book, so the series goes before the title, and the narrator after it only where two
// recordings must be told apart (`narrated`); Kavita keeps the books of a series in one folder
// (`shared`), a book without one in its own. Each part is safe for every system (`file_safe`).
BookPlace book_placed(const Book& one, Holding holding, Server server, bool narrated) {
    const std::string author = file_safe(one.author);
    const std::string title = file_safe(one.title);
    const std::string series = file_safe(one.series);
    const std::string volume = series.empty() ? std::string{} : one.volume;
    const std::string read_by = holding == Holding::audiobooks && !one.narrator.empty() ? " {" + file_safe(one.narrator) + "}" : std::string{};

    if (server == Server::audiobookshelf) {
        const std::string before = (volume.empty() ? std::string{} : "Vol " + volume + " - ") + (one.year ? std::to_string(*one.year) + " - " : std::string{});

        return BookPlace{author + "/" + (series.empty() ? std::string{} : series + "/") + before + title + read_by, title};
    }

    if (server == Server::kavita) {
        if (series.empty()) return BookPlace{author + "/" + title, title};

        return BookPlace{author + "/" + series, series + " - " + (volume.empty() ? std::string{} : volume_ordered(volume) + " - ") + title, true};
    }

    const std::string before = series.empty() ? std::string{} : series + (volume.empty() ? std::string{} : " " + volume) + " - ";

    return BookPlace{author + "/" + before + title + (one.year ? " (" + std::to_string(*one.year) + ")" : std::string{}) + (narrated ? read_by : std::string{}), title};
}

}
