#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/progress.hpp"
#include "tal/task.hpp"

#include "imdb.hpp"
#include "operations.hpp"
#include "sources.hpp"
#include "web.hpp"

namespace twa {

[[nodiscard]] Candidate imdb_candidate(const ImdbTitle& one);

class ImdbSource : public Source {
public:
    explicit ImdbSource(tal::Port<tal::fs::Files> files = {});

    [[nodiscard]] std::string_view id() const override { return "imdb"; }

    void place(tal::Path folder);

    [[nodiscard]] const tal::Path& folder() const { return folder_; }

    void forget_index();

    [[nodiscard]] tal::Task<std::vector<Candidate>> sought(Query asked) override;

    [[nodiscard]] tal::Task<std::vector<Candidate>> identified(Form form, Identity known) override;

    [[nodiscard]] bool knows(std::string_view kind) const override { return kind == "imdb"; }

    [[nodiscard]] bool offers(Offering what) const override { return what == Offering::telecasts; }

    [[nodiscard]] tal::Task<std::vector<Telecast>> telecasts(Identity known) override;

    [[nodiscard]] tal::Task<std::optional<ImdbTitle>> titled(std::string id);

    [[nodiscard]] tal::Task<std::vector<std::uint32_t>> genres_counted();

    [[nodiscard]] tal::Task<std::shared_ptr<ImdbCrew>> crew();

private:
    [[nodiscard]] tal::Task<std::shared_ptr<ImdbIndex>> index();

    tal::Port<tal::fs::Files> files_;
    tal::Path folder_;
    std::shared_ptr<ImdbIndex> index_;
    std::shared_ptr<ImdbCrew> crew_;
    bool missing_ = false;
    bool crew_missing_ = false;
};

[[nodiscard]] tal::Task<std::optional<std::vector<std::uint64_t>>> imdb_sizes(tal::Port<Web> web, std::vector<std::string_view> names);

class ImdbFetching : public Fetching {
public:
    ImdbFetching(tal::Port<Web> web, tal::Port<tal::fs::Files> files, tal::Path folder, std::vector<std::string_view> names, std::vector<std::uint64_t> sizes, std::string date);

    [[nodiscard]] std::string name() const override;

    [[nodiscard]] std::string origin() const override;

    [[nodiscard]] std::vector<std::string> steps() const override;

    [[nodiscard]] std::vector<std::uint64_t> sizes() const override;

    [[nodiscard]] bool cut(std::size_t step) const override;

    [[nodiscard]] tal::Task<void> step(std::size_t at, std::shared_ptr<tal::Progress> progress, std::shared_ptr<tal::Pause> pause) override;

private:
    tal::Port<Web> web_;
    tal::Port<tal::fs::Files> files_;
    tal::Path folder_;
    std::vector<std::string_view> names_;
    std::vector<std::uint64_t> sizes_;
    std::string date_;
};

}
