#include "editions.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <regex>
#include <utility>

#include "tal/text.hpp"

#include "languagenames.hpp"

// The editions of a book the catalogues know: read from their records, joined where several records
// are of one book, and weighed against what the disk says of it.

namespace twa {

namespace {

using tal::json::Kind;
using tal::json::Value;

// The first year a book is taken to be of, and the last one a record may hold.
constexpr int first_book_year = 1450;
constexpr int last_book_year = 2100;

// How much each thing speaks for an edition; an unknown one weighs 1.
constexpr double title_same = 100.0;
constexpr double title_main = 15.0;
constexpr double title_near = 10.0;
constexpr double title_within = 8.0;
constexpr double title_other = 0.01;
constexpr double author_same = 20.0;
constexpr double author_near = 12.0;
constexpr double author_other = 0.02;
constexpr double narrator_same = 20.0;
constexpr double length_same = 20.0;
constexpr double length_near = 2.0;
constexpr double length_other = 0.3;
constexpr double year_same = 2.0;

// How alike two titles are to count as one written otherwise.
constexpr double alike = 0.85;

// How far apart the lengths of one recording may be, of its length: in the same one, and in one cut
// otherwise.
constexpr double same_apart = 0.02;
constexpr double near_apart = 0.10;

// The weight of none of the editions being the book, and the shares of certainty that settle it.
constexpr double unknown_weight = 20.0;
constexpr double certain_share = 0.95;
constexpr double likely_share = 0.2;

// The share of its book an edition needs to be the very one on the disk.
constexpr double exact_share = 0.8;

// The string at `name` in `one`, or empty.
std::string text_at(const Value& one, std::string_view name) {
    const Value* found = one.kind() == Kind::object ? one.find(name) : nullptr;

    return found != nullptr && found->kind() == Kind::string ? found->string() : std::string{};
}

// The whole number at `name` in `one`, or none.
std::optional<std::int64_t> number_at(const Value& one, std::string_view name) {
    const Value* found = one.kind() == Kind::object ? one.find(name) : nullptr;

    return found != nullptr && found->kind() == Kind::integer ? std::optional<std::int64_t>{found->integer()} : std::nullopt;
}

// The strings of the array at `name` in `one`.
std::vector<std::string> strings_at(const Value& one, std::string_view name) {
    const Value* found = one.kind() == Kind::object ? one.find(name) : nullptr;
    std::vector<std::string> made;

    if (found == nullptr || found->kind() != Kind::array) return made;

    for (std::size_t at = 0; at < found->size(); ++at)
        if (found->at(at).kind() == Kind::string) made.push_back(found->at(at).string());

    return made;
}

// `made` as the year of a book, none for what cannot be one.
std::optional<int> book_year(std::int64_t made) { return made >= first_book_year && made <= last_book_year ? std::optional<int>{static_cast<int>(made)} : std::nullopt; }

// The first year in `text` ("cop. 2007."), or none.
std::optional<int> year_within(const std::string& text) {
    static const std::regex pattern{R"((?:^|\D)(\d{4})(?!\d))"};
    std::smatch found;

    return std::regex_search(text, found, pattern) ? book_year(std::stoi(found.str(1))) : std::nullopt;
}

// `text` of a field of MARC without the marks that part it from the next one (" /", " :", " ;",
// ",") and the spaces around it.
std::string unmarked_end(std::string text) {
    while (!text.empty() && std::string_view{" /:;,="}.find(text.back()) != std::string_view::npos) text.pop_back();

    text.erase(0, std::min(text.find_first_not_of(' '), text.size()));

    return text;
}

// `text` without a full stop at its end, but for one of an ellipsis or of an initial.
std::string unstopped(std::string text) {
    if (text.size() > 2 && text.back() == '.' && text[text.size() - 2] != '.' && text[text.size() - 3] != ' ' && text[text.size() - 3] != '.') text.pop_back();

    return text;
}

// The fields of a record in MARC, by their tags: each its subfields in order.
class Marc {
public:
    using Subfields = std::vector<std::pair<char, std::string>>;

    // The fields of `record` (its "marc").
    explicit Marc(const Value& record) {
        const Value* marc = record.kind() == Kind::object ? record.find("marc") : nullptr;
        const Value* fields = marc != nullptr && marc->kind() == Kind::object ? marc->find("fields") : nullptr;

        if (fields == nullptr || fields->kind() != Kind::array) return;

        for (std::size_t at = 0; at < fields->size(); ++at) {
            const Value& one = fields->at(at);

            if (one.kind() != Kind::object || one.names().empty()) continue;

            const std::string& tag = one.names().front();
            const Value* held = one.find(tag);

            if (held->kind() == Kind::string) {
                controls_[tag] = held->string();

                continue;
            }

            const Value* parts = held->kind() == Kind::object ? held->find("subfields") : nullptr;
            Subfields made;

            for (std::size_t part = 0; parts != nullptr && parts->kind() == Kind::array && part < parts->size(); ++part)
                if (const Value& each = parts->at(part); each.kind() == Kind::object && !each.names().empty() && each.names().front().size() == 1)
                    made.emplace_back(each.names().front().front(), text_at(each, each.names().front()));

            fields_.emplace_back(tag, std::move(made));
        }
    }

    // The text of the control field `tag`, or empty.
    [[nodiscard]] std::string control(const std::string& tag) const {
        const auto found = controls_.find(tag);

        return found != controls_.end() ? found->second : std::string{};
    }

    // The fields `tag`, in order.
    [[nodiscard]] std::vector<const Subfields*> all(std::string_view tag) const {
        std::vector<const Subfields*> made;

        for (const auto& [name, parts] : fields_)
            if (name == tag) made.push_back(&parts);

        return made;
    }

    // The first subfield `code` of the first field `tag` that has one, or empty.
    [[nodiscard]] std::string first(std::string_view tag, char code) const {
        for (const Subfields* one : all(tag))
            if (std::string made = of(*one, code); !made.empty()) return made;

        return {};
    }

    // The first subfield `code` of `one`, or empty.
    [[nodiscard]] static std::string of(const Subfields& one, char code) {
        const auto found = std::find_if(one.begin(), one.end(), [code](const auto& part) { return part.first == code; });

        return found != one.end() ? found->second : std::string{};
    }

private:
    std::map<std::string, std::string> controls_;
    std::vector<std::pair<std::string, Subfields>> fields_;
};

// The name `text` of a person as a heading of a catalogue holds it ("Le Guin, Ursula K."), first
// names first.
std::string turned(const std::string& text) {
    const std::string name = unmarked_end(text);
    const std::size_t comma = name.find(", ");

    return comma == std::string::npos ? name : name.substr(comma + 2) + " " + name.substr(0, comma);
}

// Who reads the recording of `marc`: as its note on the performers says it ("Czyta Marek Walczak.",
// "Czytają: …"), else the people in the role of performers.
std::vector<std::string> readers_of(const Marc& marc) {
    static const std::regex pattern{R"(^\s*(?:czyta(?:j(?:ą|a))?|czyt\.|lektor(?:zy|ka)?)\s*:?\s+(\S.*)$)", std::regex::icase};
    std::smatch found;

    for (const Marc::Subfields* one : marc.all("511"))
        if (const std::string said = Marc::of(*one, 'a'); std::regex_match(said, found, pattern)) return narrators_in(unstopped(found.str(1)));

    std::vector<std::string> made;

    for (const Marc::Subfields* one : marc.all("700"))
        if (tal::text::lowered(Marc::of(*one, 'e')).starts_with("wykonanie")) made.push_back(turned(Marc::of(*one, 'a')));

    return made;
}

// How long the recording of `marc` is: its lengths ("171400", hours, minutes and seconds) together,
// else those its description says ("17 godz. 14 min"); none when it says none.
std::optional<std::chrono::seconds> length_of(const Marc& marc) {
    static const std::regex clock{R"(^(\d{2,3})(\d{2})(\d{2})$)"};
    static const std::regex worded{R"((?:(\d{1,3})\s*godz\.?)?\s*(?:(\d{1,3})\s*min\b)?)"};
    std::chrono::seconds made{0};
    std::smatch found;

    for (const Marc::Subfields* one : marc.all("306"))
        for (const auto& [code, text] : *one)
            if (code == 'a' && std::regex_match(text, found, clock)) made += std::chrono::hours{std::stoi(found.str(1))} + std::chrono::minutes{std::stoi(found.str(2))} + std::chrono::seconds{std::stoi(found.str(3))};

    if (made.count() == 0) {
        const std::string said = marc.first("300", 'a').substr(0, 400);

        for (auto at = std::sregex_iterator(said.begin(), said.end(), worded); at != std::sregex_iterator(); ++at) {
            if ((*at)[1].matched) made += std::chrono::hours{std::stoi(at->str(1))};

            if ((*at)[2].matched) made += std::chrono::minutes{std::stoi(at->str(2))};
        }
    }

    return made.count() > 0 ? std::optional<std::chrono::seconds>{made} : std::nullopt;
}

// The titles `one` goes by.
std::vector<std::string> titles_of(const BookEdition& one) {
    std::vector<std::string> made{one.title};

    if (!one.original.empty()) made.push_back(one.original);

    return made;
}

// The words of `key`, as `words_key` and `author_key` part them.
std::vector<std::string> words_of(const std::string& key) {
    std::vector<std::string> made;

    for (std::size_t from = 0; from < key.size();) {
        const std::size_t end = std::min(key.find(' ', from), key.size());

        if (end > from) made.push_back(key.substr(from, end - from));

        from = end + 1;
    }

    return made;
}

enum class AuthorFit { same, near, other, none };

// The authors of a book as they are compared: the key of them all, and of each his own key, his
// surname and the letter his first name begins with.
struct Authors {
    struct One {
        std::string key;
        std::string surname;
        char initial = '\0';
    };

    std::string key;
    std::vector<One> all;
};

// The authors `text` names, parted by ", ".
Authors authors_of(std::string_view text) {
    Authors made;

    made.key = author_key(text);

    for (const std::string& one : narrators_in(text)) {
        const std::vector<std::string> words = words_of(words_key(one));

        if (!words.empty()) made.all.push_back(Authors::One{author_key(one), words.back(), words.front().front()});
    }

    return made;
}

// How the authors `one` and `other` agree: near when a surname is the same and a first name begins
// with the same letter ("J.R.R. Tolkien"); none when one names nobody.
AuthorFit authors_fit(const Authors& one, const Authors& other) {
    if (one.all.empty() || other.all.empty()) return AuthorFit::none;

    if (one.key == other.key) return AuthorFit::same;

    AuthorFit made = AuthorFit::other;

    for (const Authors::One& mine : one.all)
        for (const Authors::One& theirs : other.all) {
            if (mine.key == theirs.key) return AuthorFit::same;

            if (mine.surname == theirs.surname && mine.initial == theirs.initial) made = AuthorFit::near;
        }

    return made;
}

// An edition as it is compared with others: the keys of its titles, its authors.
struct Compared {
    std::vector<std::string> titles;
    Authors authors;
};

// The edition `one` as it is compared.
Compared compared_of(const BookEdition& one) {
    Compared made;

    for (const std::string& title : titles_of(one)) made.titles.push_back(words_key(title));

    made.authors = authors_of(one.author);

    return made;
}

// Whether `one` and `other` are editions of one book (`same_book`).
bool same_compared(const Compared& one, const Compared& other) {
    const bool named = std::any_of(one.titles.begin(), one.titles.end(), [&other](const std::string& title) { return std::find(other.titles.begin(), other.titles.end(), title) != other.titles.end(); });

    return named && authors_fit(one.authors, other.authors) != AuthorFit::other;
}

// The book each of `all` is an edition of, by the place of the first edition of it.
std::vector<std::size_t> books_of(const std::vector<BookEdition>& all) {
    std::vector<Compared> firsts;
    std::vector<std::size_t> places;
    std::vector<std::size_t> made;

    for (std::size_t at = 0; at < all.size(); ++at) {
        Compared one = compared_of(all[at]);
        const auto found = std::find_if(firsts.begin(), firsts.end(), [&one](const Compared& first) { return same_compared(first, one); });

        if (found != firsts.end()) {
            made.push_back(places[static_cast<std::size_t>(found - firsts.begin())]);
        } else {
            firsts.push_back(std::move(one));
            places.push_back(at);
            made.push_back(at);
        }
    }

    return made;
}

// `title` before its subtitle ("Potop: powieść", "Potop. Tom 1").
std::string_view main_title(std::string_view title) {
    const std::size_t end = std::min(title.find(": "), title.find(". "));

    return end == std::string_view::npos || end < 3 ? title : title.substr(0, end);
}

// How much the title `mine` of the disk speaks for the title `theirs` of an edition.
double title_weight(const std::string& mine, const std::string& theirs) {
    const std::string one = words_key(mine);
    const std::string other = words_key(theirs);

    if (one.empty() || other.empty()) return title_other;

    if (one == other) return title_same;

    if (words_key(main_title(mine)) == words_key(main_title(theirs))) return title_main;

    if (likeness(one, other) >= alike) return title_near;

    const bool within = (" " + one + " ").find(" " + other + " ") != std::string::npos || (" " + other + " ").find(" " + one + " ") != std::string::npos;

    return within ? title_within : title_other;
}

// How far `one` is from `other`, as a share of `other`.
double apart(std::chrono::seconds one, std::chrono::seconds other) {
    const auto far = static_cast<double>(one > other ? (one - other).count() : (other - one).count());

    return other.count() > 0 ? far / static_cast<double>(other.count()) : 1.0;
}

// The strings `all` as an array.
Value strings(const std::vector<std::string>& all) {
    Value made = Value::array();

    for (const std::string& one : all) made.push(one);

    return made;
}

// The parts of one recording kept as records of their own among `all` ("Potop. Cz. 1", "Cz. 2")
// made one: of one author, title, narrators and publisher, numbered from 1 on, each once. The
// length of a part that stays alone tells nothing of the whole and is dropped.
void join_parts(std::vector<BookEdition>& all) {
    std::map<std::string, std::vector<std::size_t>> parts;

    for (std::size_t at = 0; at < all.size(); ++at) {
        const BookEdition& one = all[at];

        if (one.part == 0) continue;

        std::string key = one.source + "\n" + author_key(one.author) + "\n" + words_key(one.title) + "\n" + words_key(one.publisher);

        for (const std::string& reader : one.readers) key += "\n" + author_key(reader);

        parts[key].push_back(at);
    }

    std::vector<std::size_t> gone;

    for (auto& [key, places] : parts) {
        std::stable_sort(places.begin(), places.end(), [&all](std::size_t one, std::size_t other) { return all[one].part < all[other].part; });

        bool whole = places.size() > 1;

        for (std::size_t at = 0; at < places.size(); ++at) whole = whole && all[places[at]].part == static_cast<int>(at) + 1;

        BookEdition& first = all[places.front()];

        if (!whole) {
            for (const std::size_t one : places) all[one].length.reset();

            continue;
        }

        for (std::size_t at = 1; at < places.size(); ++at) {
            const BookEdition& next = all[places[at]];

            first.id += "+" + next.id;

            if (first.length && next.length) *first.length += *next.length;
            else first.length.reset();

            if (!first.first_year) first.first_year = next.first_year;

            gone.push_back(places[at]);
        }

        first.part = 0;
    }

    std::sort(gone.begin(), gone.end(), std::greater<>{});

    for (const std::size_t one : gone) all.erase(all.begin() + static_cast<std::ptrdiff_t>(one));
}

}

// The edition the record `record` of the National Library of Poland describes (MARC 21 as JSON):
// its author (100, else who the record says is one, 700), title and number of a part (245), its
// readers and length when it is a recording (511, 700, 306, 300), the year the book was finished
// (046) and that of the edition, the series of the author (800; those of publishers, 490 and 830,
// are none of the book), its publisher, language and ISBN. None without a number or a title.
std::optional<BookEdition> library_edition(const Value& record) {
    static const std::regex numbered{R"(^\s*(?:cz(?:ęść|\.)?|t(?:om|\.)?|vol\.?|p(?:ł|l)yta)\s*(\d{1,2})\s*$)", std::regex::icase};
    const std::optional<std::int64_t> id = number_at(record, "id");
    const Marc marc{record};
    BookEdition made;

    made.title = unmarked_end(marc.first("245", 'a'));

    const std::string part = unstopped(unmarked_end(marc.first("245", 'n')));

    if (!part.empty()) made.title = unstopped(made.title);

    if (!id || made.title.empty()) return std::nullopt;

    const std::string kind = text_at(record, "kind");

    made.source = "bn";
    made.id = std::to_string(*id);
    made.form = kind == "audiobook" ? EditionForm::recording : kind == "e-book" ? EditionForm::ebook : EditionForm::paper;
    made.author = turned(marc.first("100", 'a'));

    if (made.author.empty())
        for (const Marc::Subfields* one : marc.all("700"))
            if (made.author.empty() && tal::text::lowered(Marc::of(*one, 'e')).starts_with("autor")) made.author = turned(Marc::of(*one, 'a'));

    if (made.form == EditionForm::recording) {
        std::smatch found;

        made.readers = readers_of(marc);
        made.length = length_of(marc);

        if (std::regex_match(part, found, numbered)) made.part = std::stoi(found.str(1));
    }

    made.year = year_within(text_at(record, "publicationYear"));

    for (const char code : {'l', 'k'})
        if (!made.first_year) made.first_year = year_within(marc.first("046", code));

    // A book is not finished after an edition of it.
    if (made.first_year && made.year && *made.first_year > *made.year) made.first_year.reset();

    made.series = unstopped(unmarked_end(marc.first("800", 't')));
    made.volume = made.series.empty() ? std::string{} : volume_tidied(unmarked_end(marc.first("800", 'v')));

    for (const std::string_view tag : {std::string_view{"260"}, std::string_view{"264"}})
        if (made.publisher.empty()) made.publisher = unmarked_end(marc.first(tag, 'b'));

    std::erase(made.publisher, '"');

    if (const std::string fixed = marc.control("008"); fixed.size() >= 38)
        if (const LanguageName* language = language_known(fixed.substr(35, 3))) made.language = language_tag(*language);

    for (const char one : marc.first("020", 'a'))
        if ((one >= '0' && one <= '9') || one == 'X' || one == 'x') made.isbn += one;
        else if (one != '-') break;

    return made;
}

// The work `work` of a search of Open Library as an edition: its title that of the edition found
// for the search, when it gives one (the title of the work is then its other one), its authors, the
// year it was first published, and its covers: that of the edition first, that of the work only
// when it goes by the same title, as it may be of another language. None without a key or a title.
std::optional<BookEdition> open_edition(const Value& work) {
    const std::string key = text_at(work, "key");
    BookEdition made;

    made.title = text_at(work, "title");

    if (key.empty() || made.title.empty()) return std::nullopt;

    made.source = "openlibrary";
    made.id = key.substr(key.rfind('/') + 1);

    for (const std::string& one : strings_at(work, "author_name")) made.author += (made.author.empty() ? "" : ", ") + one;

    if (const std::optional<std::int64_t> year = number_at(work, "first_publish_year")) made.first_year = book_year(*year);

    const Value* editions = work.find("editions");
    const Value* docs = editions != nullptr && editions->kind() == Kind::object ? editions->find("docs") : nullptr;

    if (docs != nullptr && docs->kind() == Kind::array && docs->size() > 0 && docs->at(0).kind() == Kind::object) {
        const Value& edition = docs->at(0);

        if (std::string title = text_at(edition, "title"); !title.empty() && words_key(title) != words_key(made.title)) made.original = std::exchange(made.title, std::move(title));

        if (const std::string its = text_at(edition, "key"); !its.empty()) made.covers.push_back("olid/" + its.substr(its.rfind('/') + 1));

        if (const std::vector<std::string> languages = strings_at(edition, "language"); languages.size() == 1)
            if (const LanguageName* language = language_known(languages.front())) made.language = language_tag(*language);
    }

    if (const std::optional<std::int64_t> cover = number_at(work, "cover_i"); cover && *cover > 0 && made.original.empty()) made.covers.push_back("id/" + std::to_string(*cover));

    return made;
}

// The address of the cover `cover` (`BookEdition::covers`) at Open Library, the large one; where
// there is none the site says so rather than give an empty picture.
std::string cover_address(std::string_view cover) { return "https://covers.openlibrary.org/b/" + std::string{cover} + "-L.jpg?default=false"; }

// `one` as the file of the answers keeps it.
Value edition_saved(const BookEdition& one) {
    constexpr std::array<std::string_view, 4> forms{"recording", "ebook", "paper", "work"};
    Value made = Value::object();

    made.put("source", one.source);
    made.put("id", one.id);
    made.put("form", std::string{forms[static_cast<std::size_t>(one.form)]});
    made.put("author", one.author);
    made.put("title", one.title);

    for (const auto& [name, text] : {std::pair{"original", &one.original}, std::pair{"series", &one.series}, std::pair{"volume", &one.volume}, std::pair{"publisher", &one.publisher},
                                     std::pair{"language", &one.language}, std::pair{"isbn", &one.isbn}})
        if (!text->empty()) made.put(name, *text);

    if (!one.readers.empty()) made.put("readers", strings(one.readers));

    if (!one.covers.empty()) made.put("covers", strings(one.covers));

    if (one.length) made.put("length", static_cast<std::int64_t>(one.length->count()));

    if (one.year) made.put("year", *one.year);

    if (one.first_year) made.put("first_year", *one.first_year);

    if (one.part > 0) made.put("part", one.part);

    return made;
}

// The edition `record` holds (`edition_saved`), or none for what is not one.
std::optional<BookEdition> edition_read(const Value& record) {
    BookEdition made;

    made.source = text_at(record, "source");
    made.id = text_at(record, "id");
    made.title = text_at(record, "title");

    if (made.source.empty() || made.id.empty() || made.title.empty()) return std::nullopt;

    const std::string form = text_at(record, "form");

    made.form = form == "recording" ? EditionForm::recording : form == "ebook" ? EditionForm::ebook : form == "paper" ? EditionForm::paper : EditionForm::work;
    made.author = text_at(record, "author");
    made.original = text_at(record, "original");
    made.series = text_at(record, "series");
    made.volume = text_at(record, "volume");
    made.publisher = text_at(record, "publisher");
    made.language = text_at(record, "language");
    made.isbn = text_at(record, "isbn");
    made.readers = strings_at(record, "readers");
    made.covers = strings_at(record, "covers");

    if (const std::optional<std::int64_t> length = number_at(record, "length"); length && *length > 0) made.length = std::chrono::seconds{*length};

    if (const std::optional<std::int64_t> year = number_at(record, "year")) made.year = book_year(*year);

    if (const std::optional<std::int64_t> year = number_at(record, "first_year")) made.first_year = book_year(*year);

    if (const std::optional<std::int64_t> part = number_at(record, "part"); part && *part > 0 && *part < 100) made.part = static_cast<int>(*part);

    return made;
}

// Whether `one` and `other` are editions of one book: a title of one is a title of the other, and
// their authors do not differ.
bool same_book(const BookEdition& one, const BookEdition& other) { return same_compared(compared_of(one), compared_of(other)); }

// The editions `all` of the sources, in their order, joined: the parts of one recording made one
// (`join_parts`); a work given to the editions there are of its book, which take its covers and the
// first year when none of them says it, and dropped then; printed editions of a book there is an
// e-book of dropped, once they told its first year; that year, the one most editions say, given to
// those that say none.
std::vector<BookEdition> editions_joined(std::vector<BookEdition> all) {
    struct Told {
        std::map<int, std::size_t> years;
        std::optional<int> earliest;
        std::optional<int> of_work;
        std::vector<std::string> covers;
        bool edition = false;
        bool readable = false;
    };

    join_parts(all);

    const std::vector<std::size_t> books = books_of(all);
    std::map<std::size_t, Told> told;

    for (std::size_t at = 0; at < all.size(); ++at) {
        const BookEdition& one = all[at];
        Told& book = told[books[at]];

        if (one.form == EditionForm::work) {
            if (!book.of_work) book.of_work = one.first_year;

            book.covers.insert(book.covers.end(), one.covers.begin(), one.covers.end());

            continue;
        }

        book.edition = true;
        book.readable = book.readable || one.form == EditionForm::ebook;

        if (one.first_year) ++book.years[*one.first_year];

        if (one.year && (!book.earliest || *one.year < *book.earliest)) book.earliest = one.year;
    }

    std::vector<BookEdition> made;

    for (std::size_t at = 0; at < all.size(); ++at) {
        const Told& book = told[books[at]];
        BookEdition& one = all[at];

        if ((one.form == EditionForm::work && book.edition) || (one.form == EditionForm::paper && book.readable)) continue;

        if (one.form != EditionForm::work) {
            const auto commonest = std::max_element(book.years.begin(), book.years.end(), [](const auto& first, const auto& second) { return first.second < second.second; });

            if (!one.first_year && commonest != book.years.end()) one.first_year = commonest->first;

            // A work is not first published after an edition of it.
            if (!one.first_year && book.of_work) one.first_year = book.earliest ? std::min(*book.of_work, *book.earliest) : *book.of_work;

            one.covers = book.covers;
        }

        made.push_back(std::move(one));
    }

    return made;
}

// Whether `narrator` (one, or a few parted by ", ") reads the recording `one`: every one named is
// among its readers; an ensemble (`narrator_tidied`) is that of a recording of many.
bool read_by(const BookEdition& one, std::string_view narrator) {
    std::string readers;

    for (const std::string& reader : one.readers) readers += (readers.empty() ? "" : ", ") + reader;

    if (readers.empty() || narrator.empty()) return false;

    if (author_key(narrator_tidied(readers)) == author_key(narrator)) return true;

    const std::vector<std::string> named = narrators_in(narrator);

    return std::all_of(named.begin(), named.end(), [&one](const std::string& name) {
        return std::any_of(one.readers.begin(), one.readers.end(), [&name](const std::string& reader) { return author_key(reader) == author_key(name); });
    });
}

// How much what the disk says (`clues`) speaks for the edition `one`: its title, its author, its
// readers and its length, and a little its year. A recording read by somebody else is not it.
double edition_weight(const BookClues& clues, const BookEdition& one) {
    double made = title_other;

    for (const std::string& title : titles_of(one)) made = std::max(made, title_weight(clues.title, title));

    switch (authors_fit(authors_of(clues.author), authors_of(one.author))) {
        case AuthorFit::same: made *= author_same; break;
        case AuthorFit::near: made *= author_near; break;
        case AuthorFit::other: made *= author_other; break;
        case AuthorFit::none: break;
    }

    if (clues.year && (one.year == clues.year || one.first_year == clues.year)) made *= year_same;

    if (clues.holding != Holding::audiobooks || one.form != EditionForm::recording) return made;

    if (!clues.narrator.empty() && !one.readers.empty()) {
        if (!read_by(one, clues.narrator)) return 0.0;

        made *= narrator_same;
    }

    if (clues.length && one.length) {
        const double far = apart(*clues.length, *one.length);

        made *= far <= same_apart ? length_same : far <= near_apart ? length_near : length_other;
    }

    return made;
}

// The editions `all` weighed against `clues`. A book, all its editions together (`same_book`),
// weighs as much as the best of them, however many it has; its share of certainty makes it certain
// or close. Each edition has the share it would have were it the best of its book. The best edition
// is of the best book; it is the very recording on the disk (`exact`) when it stands far before
// the others of its book by its readers or its length, not by its name alone.
BookJudged editions_judged(const BookClues& clues, const std::vector<BookEdition>& all) {
    struct Group {
        std::size_t best = 0;
        double most = -1.0;
        double sum = 0.0;
    };

    const std::vector<std::size_t> books = books_of(all);
    BookJudged made;
    std::vector<double> weights;
    std::map<std::size_t, Group> groups;
    double total = unknown_weight;

    for (std::size_t at = 0; at < all.size(); ++at) {
        const double weight = edition_weight(clues, all[at]);

        weights.push_back(weight);

        Group& group = groups[books[at]];

        if (weight > group.most || (weight == group.most && !all[group.best].first_year && all[at].first_year)) {
            group.best = at;
            group.most = weight;
        }

        group.sum += weight;
    }

    for (const auto& [place, one] : groups) total += one.most;

    for (const double one : weights) made.certainties.push_back(one / total);

    for (const auto& [place, one] : groups) made.books.push_back(one.most / total);

    if (groups.empty()) return made;

    const Group& chosen = std::max_element(groups.begin(), groups.end(), [](const auto& one, const auto& other) { return one.second.most < other.second.most; })->second;
    const BookEdition& best = all[chosen.best];

    made.best = chosen.best;
    made.certainty = chosen.most / total;
    made.verdict = made.certainty >= certain_share ? Verdict::certain : made.certainty >= likely_share ? Verdict::close : Verdict::none;

    const bool heard = read_by(best, clues.narrator) || (clues.length && best.length && apart(*clues.length, *best.length) <= same_apart);

    made.exact = made.verdict == Verdict::certain && heard && chosen.most / chosen.sum >= exact_share;

    return made;
}

// The book `known` corrected by its edition `one`: the author and the title as the catalogue
// writes them, the year it was first published (that of the edition only when no other is known),
// the narrators it lacks when the edition is the very recording (`exact`), or as the catalogue
// writes them when they are the same, and a series only where the disk names none.
Book book_by(Book known, const BookEdition& one, bool exact) {
    std::string readers;

    for (const std::string& reader : one.readers) readers += (readers.empty() ? "" : ", ") + reader;

    known.title = one.title;

    // A catalogue may name the first author alone.
    if (!one.author.empty() && narrators_in(known.author).size() <= narrators_in(one.author).size()) known.author = one.author;

    if (one.first_year) known.year = one.first_year;
    else if (!known.year) known.year = one.year;

    if ((known.narrator.empty() && exact) || (!known.narrator.empty() && author_key(narrator_tidied(readers)) == author_key(known.narrator))) known.narrator = narrator_tidied(readers);

    if (known.series.empty()) {
        known.series = one.series;
        known.volume = one.volume;
    } else if (known.volume.empty() && words_key(known.series) == words_key(one.series)) {
        known.volume = one.volume;
    }

    return known;
}

// How long the recording on the disk (`clues`) should be, when it is much shorter (under nine
// tenths) than every recording of the book read by the same narrators that `all` knows the length
// of; none when it is whole, or nothing can be told.
std::optional<std::chrono::seconds> whole_length(const BookClues& clues, const std::vector<BookEdition>& all, const BookJudged& judged) {
    if (!clues.length || clues.narrator.empty() || judged.verdict != Verdict::certain) return std::nullopt;

    std::optional<std::chrono::seconds> made;

    for (const BookEdition& one : all)
        if (one.length && same_book(all[judged.best], one) && read_by(one, clues.narrator) && (!made || *one.length < *made)) made = one.length;

    return made && clues.length->count() * 10 < made->count() * 9 ? made : std::nullopt;
}

}
