#pragma once

#include <cstddef>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/clock.hpp"
#include "tal/fs.hpp"
#include "tal/meta.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "books.hpp"
#include "operations.hpp"
#include "shelving.hpp"

namespace twa {

enum class BookField { title, author, artist, narrator, reader, series, volume, year, number };

struct BookChange {
    BookField field = BookField::title;
    std::string was{};
    std::string as{};

    friend bool operator==(const BookChange&, const BookChange&) = default;
};

struct BookChanges {
    std::vector<BookChange> fields{};
    std::size_t files = 0;
    std::size_t sealed = 0;

    friend bool operator==(const BookChanges&, const BookChanges&) = default;
};

struct FieldChange {
    std::string field{};
    std::string was{};
    std::string as{};
};

struct ChangeSaid {
    std::string text{};
    std::size_t field_end = 0;
    std::size_t was = 0;
    std::size_t was_end = 0;
    std::size_t as = 0;
};

struct Numbered {
    std::optional<int> number{};
    std::optional<int> disc{};
};

[[nodiscard]] bool takes_tags(std::string_view name);

[[nodiscard]] BookTags book_tags(std::string_view name, const tal::meta::Description& told, int now);

[[nodiscard]] BookTags book_tags(const BookPackage& one, bool sealed);

[[nodiscard]] std::vector<BookTags> counted_tags(std::vector<BookTags> all);

[[nodiscard]] std::vector<BookChange> changes_of(const BookTags& held, const Book& as);

[[nodiscard]] BookChanges book_changes(const std::vector<BookTags>& held, const Book& as);

[[nodiscard]] std::string field_said(BookField one);

[[nodiscard]] std::vector<ChangeSaid> changes_laid(const std::vector<FieldChange>& changes);

[[nodiscard]] std::vector<ChangeSaid> changes_said(const BookChanges& changes);

[[nodiscard]] Numbered numbered_so(const std::string& place);

[[nodiscard]] std::optional<Operation::Trace> tagging_of(const tal::Path& where, const tal::meta::Description& told, const Book& as, Numbered numbers, int now);

[[nodiscard]] tal::Task<std::vector<Operation::Trace>> book_tagging(tal::Port<tal::fs::Files> files, std::vector<std::pair<tal::Path, std::string>> inside, Book as, int now);

void keep_packages(std::vector<Operation::Trace>& steps, const tal::Path& root, const tal::Port<tal::Clock>& clock, std::set<std::string>& taken);

}
