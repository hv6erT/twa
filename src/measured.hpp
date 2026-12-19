#pragma once

#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/task.hpp"

namespace twa {

struct Counts {
    std::uint64_t lists = 0;
    std::uint64_t walks = 0;
    std::uint64_t looks = 0;
    std::uint64_t reads = 0;
    std::uint64_t opens = 0;
    std::uint64_t bytes = 0;
    std::uint64_t refused = 0;
    std::uint64_t at_once = 0;
    std::uint64_t most_at_once = 0;
};

class Measured : public tal::fs::Files {
public:
    Measured(std::shared_ptr<tal::fs::Files> inner, bool writable);

    [[nodiscard]] std::string_view name() const override { return "measured"; }

    [[nodiscard]] const Counts& counts() const { return counts_; }

    void reset() { counts_ = Counts{}; }

    [[nodiscard]] tal::Task<std::vector<tal::fs::Entry>> list(const tal::Path& folder) override;

    [[nodiscard]] tal::fs::Listing listing(const tal::Path& folder, std::size_t most = 256) override;

    [[nodiscard]] tal::Task<std::vector<tal::fs::Entry>> walk(const tal::Path& folder) override;

    [[nodiscard]] tal::Task<std::optional<tal::fs::Entry>> look(const tal::Path& one) override;

    [[nodiscard]] tal::Task<std::optional<tal::Bytes>> read(const tal::Path& file, tal::fs::Range part = {}) override;

    [[nodiscard]] tal::Task<void> write(const tal::Path& file, tal::Bytes what, tal::fs::Writing how = {}) override;

    [[nodiscard]] tal::Task<tal::fs::File> open(const tal::Path& file, tal::fs::Mode how = tal::fs::Mode::read) override;

    [[nodiscard]] tal::Task<void> make(const tal::Path& folder) override;

    [[nodiscard]] tal::Task<void> move(const tal::Path& from, const tal::Path& to, tal::fs::Moving how = {}) override;

    [[nodiscard]] tal::Task<void> copy(const tal::Path& from, const tal::Path& to, tal::fs::Copying how = {}) override;

    [[nodiscard]] tal::Task<void> remove(const tal::Path& what, tal::fs::Removing how = {}) override;

    [[nodiscard]] tal::Task<tal::fs::Trashed> trash(const tal::Path& what) override;

    [[nodiscard]] tal::Task<void> restore(const tal::fs::Trashed& one, tal::fs::Conflict how = tal::fs::Conflict::fail) override;

    [[nodiscard]] tal::Task<std::vector<tal::fs::Binned>> binned() override;

    [[nodiscard]] tal::Task<void> erase(const tal::fs::Trashed& one) override;

    [[nodiscard]] tal::Task<tal::fs::Watch> watch_trash() override;

    [[nodiscard]] tal::Task<void> change(const tal::Path& what, tal::fs::Changing how) override;

    [[nodiscard]] tal::Task<void> link(const tal::Path& where, const tal::Path& onto) override;

    [[nodiscard]] tal::Task<tal::Path> canonical(const tal::Path& one) override;

    [[nodiscard]] tal::Task<tal::fs::Volume> volume(const tal::Path& one) override;

    [[nodiscard]] tal::Task<std::vector<tal::fs::Volume>> volumes() override;

    [[nodiscard]] tal::Task<std::optional<tal::Path>> known(tal::fs::Known which) override;

    [[nodiscard]] tal::Task<tal::fs::Watch> watch(const tal::Path& folder, bool deep = false) override;

private:
    void start_operation();

    void end_operation();

    void refuse(std::string_view what);

    std::shared_ptr<tal::fs::Files> inner_;
    bool writable_;
    Counts counts_;
};

}
