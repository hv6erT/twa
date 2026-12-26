#include "booksources.hpp"

#include <algorithm>
#include <chrono>
#include <iterator>
#include <optional>
#include <utility>

#include "tal/json.hpp"
#include "tal/trouble.hpp"

// The catalogues of books: that of the National Library of Poland (data.bn.org.pl, its records CC0)
// for recordings, who reads them and how long they are, and Open Library for covers and the years
// books were first published. Neither asks for a key.

namespace twa {

namespace {

using tal::json::Kind;
using tal::json::Value;

// How many records one question to the National Library brings, the most it gives, and how many
// works one to Open Library does.
constexpr std::string_view most_records = "100";
constexpr std::string_view most_works = "20";

// The array at `name` in `one`, or none.
const Value* array_at(const Value& one, std::string_view name) {
    const Value* found = one.kind() == Kind::object ? one.find(name) : nullptr;

    return found != nullptr && found->kind() == Kind::array ? found : nullptr;
}

// The title asked for: `title` before its subtitle, which catalogues keep apart.
std::string sought_title(const std::string& title) {
    const std::size_t end = title.find(": ");

    return end == std::string::npos || end < 3 ? title : title.substr(0, end);
}

// The first of the authors `author` names, parted by ", ".
std::string first_author(const std::string& author) { return author.substr(0, author.find(", ")); }

}

// The catalogue of the National Library through `web`: two questions a second, one at a time.
NationalLibrarySource::NationalLibrarySource(tal::Port<Web> web) : web_(std::move(web)), pace_(1, 2, std::chrono::milliseconds{1000}) {}

// It knows books alone.
bool NationalLibrarySource::offers(Offering what) const { return what == Offering::books; }

// It knows no films: unsupported.
tal::Task<std::vector<Candidate>> NationalLibrarySource::sought(Query) {
    throw tal::Trouble{tal::Kind::unsupported, "bn: no films"};
    co_return std::vector<Candidate>{};
}

// The records of the kind `kind` in the catalogue `catalogue` ("institutions", its own; "networks",
// with those of other libraries) by the author and the title of `asked`, those given.
tal::Task<std::vector<BookEdition>> NationalLibrarySource::records(std::string catalogue, std::string kind, BookAsked asked) {
    std::string address = "https://data.bn.org.pl/api/" + catalogue + "/bibs.json?limit=" + std::string{most_records} + "&kind=" + query_encoded(kind);

    if (!asked.author.empty()) address += "&author=" + query_encoded(first_author(asked.author));

    if (!asked.title.empty()) address += "&title=" + query_encoded(sought_title(asked.title));

    const Value got = co_await answered(*web_, pace_, request_to(std::move(address)));
    const Value* list = array_at(got, "bibs");
    std::vector<BookEdition> made;

    for (std::size_t at = 0; list != nullptr && at < list->size(); ++at)
        if (std::optional<BookEdition> one = library_edition(list->at(at))) made.push_back(std::move(*one));

    co_return made;
}

// The editions of the book `asked`: recordings of an audiobook; of an e-book its e-books and its
// printed editions, which say its year. By the author and the title in the library's own catalogue;
// where nothing is, all of the author's there with a title close to the one asked, as a name on the
// disk may lack its Polish letters; else in the catalogues of other libraries.
tal::Task<std::vector<BookEdition>> NationalLibrarySource::books(BookAsked asked) {
    if (asked.title.empty()) co_return std::vector<BookEdition>{};

    std::vector<std::string> kinds;

    if (asked.holding == Holding::audiobooks) {
        kinds.emplace_back("audiobook");
    } else {
        kinds.emplace_back("e-book");
        kinds.emplace_back("książka");
    }

    std::vector<BookEdition> made;

    for (const std::string& kind : kinds) {
        std::vector<BookEdition> found = co_await records("institutions", kind, asked);

        made.insert(made.end(), std::make_move_iterator(found.begin()), std::make_move_iterator(found.end()));
    }

    if (!made.empty()) co_return made;

    if (!asked.author.empty()) {
        BookAsked author = asked;
        BookClues clues;

        author.title.clear();
        clues.title = asked.title;

        for (BookEdition& one : co_await records("institutions", kinds.front(), std::move(author)))
            if (edition_weight(clues, one) >= 1.0) made.push_back(std::move(one));

        if (!made.empty()) co_return made;
    }

    co_return co_await records("networks", kinds.front(), asked);
}

// Open Library through `web`: one question a second, as it asks of programs that give no address
// of their owner.
OpenLibrarySource::OpenLibrarySource(tal::Port<Web> web) : web_(std::move(web)), pace_(1, 1, std::chrono::milliseconds{1000}) {}

// It knows books alone.
bool OpenLibrarySource::offers(Offering what) const { return what == Offering::books; }

// It knows no films: unsupported.
tal::Task<std::vector<Candidate>> OpenLibrarySource::sought(Query) {
    throw tal::Trouble{tal::Kind::unsupported, "openlibrary: no films"};
    co_return std::vector<Candidate>{};
}

// The works found by the title and the author of `asked`, each with its edition that answers best,
// a Polish one first.
tal::Task<std::vector<BookEdition>> OpenLibrarySource::books(BookAsked asked) {
    if (asked.title.empty()) co_return std::vector<BookEdition>{};

    std::string address = "https://openlibrary.org/search.json?limit=" + std::string{most_works} +
                          "&lang=pl&fields=key,title,author_name,first_publish_year,cover_i,editions,editions.key,editions.title,editions.language&title=" + query_encoded(sought_title(asked.title));

    if (!asked.author.empty()) address += "&author=" + query_encoded(first_author(asked.author));

    const Value got = co_await answered(*web_, pace_, request_to(std::move(address)));
    const Value* list = array_at(got, "docs");
    std::vector<BookEdition> made;

    for (std::size_t at = 0; list != nullptr && at < list->size(); ++at)
        if (std::optional<BookEdition> one = open_edition(list->at(at))) made.push_back(std::move(*one));

    co_return made;
}

}
