#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "tal/port.hpp"
#include "tal/task.hpp"

#include "editions.hpp"
#include "sources.hpp"
#include "web.hpp"

namespace twa {

class NationalLibrarySource : public Source {
public:
    explicit NationalLibrarySource(tal::Port<Web> web = {});

    [[nodiscard]] std::string_view id() const override { return "bn"; }

    [[nodiscard]] bool offers(Offering what) const override;

    [[nodiscard]] Subject subject() const override { return Subject::books; }

    [[nodiscard]] tal::Task<std::vector<Candidate>> sought(Query asked) override;

    [[nodiscard]] tal::Task<std::vector<BookEdition>> books(BookAsked asked) override;

private:
    [[nodiscard]] tal::Task<std::vector<BookEdition>> records(std::string catalogue, std::string kind, BookAsked asked);

    tal::Port<Web> web_;
    Pacer pace_;
};

class OpenLibrarySource : public Source {
public:
    explicit OpenLibrarySource(tal::Port<Web> web = {});

    [[nodiscard]] std::string_view id() const override { return "openlibrary"; }

    [[nodiscard]] bool offers(Offering what) const override;

    [[nodiscard]] Subject subject() const override { return Subject::books; }

    [[nodiscard]] tal::Task<std::vector<Candidate>> sought(Query asked) override;

    [[nodiscard]] tal::Task<std::vector<BookEdition>> books(BookAsked asked) override;

private:
    tal::Port<Web> web_;
    Pacer pace_;
};

}
