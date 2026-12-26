#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/meta.hpp"

#include "bookpackage.hpp"
#include "library.hpp"

namespace twa {

struct Book {
    std::string author{};
    std::string title{};
    std::optional<int> year{};
    std::string series{};
    std::string volume{};
    std::string narrator{};

    friend bool operator==(const Book&, const Book&) = default;
};

struct BookDescription {
    Book book{};
    std::vector<std::string> readers{};
    std::string publisher{};
    std::string language{};
    std::string isbn{};
    std::string cover{};
    bool own = false;
    std::string creators{};

    friend bool operator==(const BookDescription&, const BookDescription&) = default;
};

struct BookPlace {
    std::string folder{};
    std::string stem{};
    bool shared = false;

    friend bool operator==(const BookPlace&, const BookPlace&) = default;
};

[[nodiscard]] bool ebook(std::string_view name);

[[nodiscard]] bool spoken(std::string_view name);

[[nodiscard]] std::string volume_tidied(std::string_view text);

[[nodiscard]] std::string author_tidied(std::string_view text);

[[nodiscard]] std::vector<std::string> narrators_in(std::string_view text);

[[nodiscard]] std::string narrator_tidied(std::string_view text);

[[nodiscard]] std::string words_key(std::string_view text);

[[nodiscard]] std::string author_key(std::string_view author);

[[nodiscard]] bool person_like(std::string_view text);

[[nodiscard]] Book book_named(std::string_view name, const std::vector<std::string>& above, int now);

[[nodiscard]] Book book_tagged(const tal::meta::Description& told, int now);

[[nodiscard]] Book document_book(const tal::meta::Description& told, int now);

[[nodiscard]] Book completed(Book first, const Book& rest);

[[nodiscard]] std::string package_named(std::string_view text);

[[nodiscard]] std::optional<BookDescription> opf_read(std::string_view text, int now);

[[nodiscard]] std::string opf_written(const BookDescription& one);

[[nodiscard]] std::optional<std::string> opf_rewritten(std::string_view text, const BookPackage& as);

[[nodiscard]] std::optional<Book> mobi_read(const tal::Bytes& head, int now);

[[nodiscard]] std::string book_written(const Book& one);

[[nodiscard]] std::optional<Book> book_typed(std::string_view text, int now);

[[nodiscard]] BookPlace book_placed(const Book& one, Holding holding, Server server, bool narrated);

}
