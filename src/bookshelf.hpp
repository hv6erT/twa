#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "books.hpp"
#include "decisions.hpp"
#include "library.hpp"
#include "music.hpp"
#include "shelving.hpp"

namespace twa {

struct BookFound {
    Book book{};
    tal::Path where{};
    bool foldered = false;
    std::vector<Track> parts{};
    std::vector<tal::fs::Entry> formats{};
    std::vector<tal::fs::Entry> rest{};
    bool torn = false;
    bool guessed = false;
    bool own = false;
    std::vector<BookTags> tags{};
};

using AuthorFolders = std::map<std::string, std::string>;

[[nodiscard]] tal::Task<std::vector<BookFound>> books_read(tal::Port<tal::fs::Files> files, tal::fs::Entry entry, Holding holding, std::vector<std::string> above, bool shelved, int now,
                                                          std::vector<tal::fs::Entry>& folders);

[[nodiscard]] tal::Task<std::optional<BookDescription>> description_there(tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> beside, int now);

[[nodiscard]] tal::Task<std::optional<tal::Bytes>> cover_within(tal::Port<tal::fs::Files> files, tal::Path book);

[[nodiscard]] AlbumOrder part_order(const std::vector<Track>& parts);

[[nodiscard]] std::string_view description_named(const Library& library);

[[nodiscard]] tal::Task<AuthorFolders> author_folders(tal::Port<tal::fs::Files> files, tal::Path root);

[[nodiscard]] tal::Task<std::optional<std::string>> narrator_there(tal::Port<tal::fs::Files> files, tal::Path folder, int now);

[[nodiscard]] Recognized book_recognized(const tal::Path& root, const BookFound& found, const Library& library, const AuthorFolders& authors, bool narrated);

[[nodiscard]] Recognized books_recognized(const tal::Path& root, const tal::Path& folder, const std::vector<Recognized>& all);

struct BookThere {
    BookFound found{};
    Recognized known{};
};

[[nodiscard]] tal::Task<std::optional<BookThere>> book_there(tal::Port<tal::fs::Files> files, tal::Path root, Library library, tal::fs::Entry entry, int now);

[[nodiscard]] Recognized book_decided(Recognized known, const tal::Path& root, const tal::Path& where, const Library& library, const Decisions& decisions, const AuthorFolders& authors, int now);

[[nodiscard]] Book book_of(const Recognized& known);

[[nodiscard]] Recognized book_renamed(Recognized known, const Library& library, const Book& as, const AuthorFolders& authors);

[[nodiscard]] std::string book_decision_key(const tal::Path& root, const tal::Path& where);

[[nodiscard]] std::optional<Recognized> book_retitled(Recognized known, const Library& library, const std::string& given, int now);

[[nodiscard]] tal::Task<std::optional<BookPlace>> book_home(tal::Port<tal::fs::Files> files, tal::Path root, Recognized known, Library library);

[[nodiscard]] Recognized book_settled(Recognized known, const BookPlace& place);

[[nodiscard]] Recognized book_doubled(Recognized known, int number);

}
