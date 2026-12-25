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
};

using AuthorFolders = std::map<std::string, std::string>;

[[nodiscard]] tal::Task<std::vector<BookFound>> books_read(tal::Port<tal::fs::Files> files, tal::fs::Entry entry, Holding holding, std::vector<std::string> above, bool shelved, int now,
                                                          std::vector<tal::fs::Entry>& folders);

[[nodiscard]] tal::Task<AuthorFolders> author_folders(tal::Port<tal::fs::Files> files, tal::Path root);

[[nodiscard]] tal::Task<std::optional<std::string>> narrator_there(tal::Port<tal::fs::Files> files, tal::Path folder, int now);

[[nodiscard]] Recognized book_recognized(const tal::Path& root, const BookFound& found, const Library& library, const AuthorFolders& authors, bool narrated);

[[nodiscard]] Recognized books_recognized(const tal::Path& root, const tal::Path& folder, const std::vector<Recognized>& all);

[[nodiscard]] Book book_of(const Recognized& known);

[[nodiscard]] std::optional<Recognized> book_retitled(Recognized known, const Library& library, const std::string& given, int now);

[[nodiscard]] tal::Task<std::optional<BookPlace>> book_home(tal::Port<tal::fs::Files> files, tal::Path root, Recognized known, Library library);

[[nodiscard]] Recognized book_settled(Recognized known, const BookPlace& place);

[[nodiscard]] Recognized book_doubled(Recognized known, int number);

}
