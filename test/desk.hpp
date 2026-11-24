#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/executor.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/task.hpp"
#include "tal/testing.hpp"

#define QUIETED(loop) UNTIL((loop), !(loop).turn())

namespace twa::trial {

class Slow : public tal::fs::Files {
public:
    explicit Slow(std::shared_ptr<tal::fs::Memory> memory) : memory_(std::move(memory)) {}

    [[nodiscard]] std::string_view name() const override { return "slow"; }

    void hold() { held_ = true; }

    std::map<std::string, std::uint64_t> sizes;

    void release();

    [[nodiscard]] int waiting() const { return waiting_; }

    [[nodiscard]] tal::Task<std::vector<tal::fs::Entry>> list(const tal::Path& folder) override;

    [[nodiscard]] tal::Task<std::vector<tal::fs::Entry>> walk(const tal::Path& folder) override { return memory_->walk(folder); }

    [[nodiscard]] tal::Task<tal::fs::Entry> look(const tal::Path& one) override { return memory_->look(one); }

    [[nodiscard]] tal::Task<tal::Bytes> read(const tal::Path& file, tal::fs::Range part = {}) override { return memory_->read(file, part); }

    [[nodiscard]] tal::Task<void> write(const tal::Path& file, tal::Bytes what, tal::fs::Writing how = {}) override { return memory_->write(file, std::move(what), how); }

    [[nodiscard]] tal::Task<tal::fs::File> open(const tal::Path& file, tal::fs::Mode how = tal::fs::Mode::read) override { return memory_->open(file, how); }

    [[nodiscard]] tal::Task<void> make(const tal::Path& folder) override { return memory_->make(folder); }

    [[nodiscard]] tal::Task<void> move(const tal::Path& from, const tal::Path& to, tal::fs::Conflict how = tal::fs::Conflict::fail) override { return memory_->move(from, to, how); }

    [[nodiscard]] tal::Task<void> copy(const tal::Path& from, const tal::Path& to, tal::fs::Copying how = {}) override { return memory_->copy(from, to, how); }

    [[nodiscard]] tal::Task<void> remove(const tal::Path& what, tal::fs::Removing how = {}) override { return memory_->remove(what, how); }

    [[nodiscard]] tal::Task<void> change(const tal::Path& what, tal::fs::Changing how) override { return memory_->change(what, how); }

    [[nodiscard]] tal::Task<void> link(const tal::Path& where, const tal::Path& onto) override { return memory_->link(where, onto); }

    [[nodiscard]] tal::Task<tal::Path> canonical(const tal::Path& one) override { return memory_->canonical(one); }

    [[nodiscard]] tal::Task<tal::fs::Volume> volume(const tal::Path& one) override { return memory_->volume(one); }

    [[nodiscard]] tal::Task<std::vector<tal::fs::Volume>> volumes() override { return memory_->volumes(); }

    [[nodiscard]] tal::Task<std::optional<tal::Path>> known(tal::fs::Known which) override { return memory_->known(which); }

    [[nodiscard]] tal::fs::Watch watch(const tal::Path& folder, bool deep = false) override { return memory_->watch(folder, deep); }

private:
    std::shared_ptr<tal::fs::Memory> memory_;
    std::vector<tal::Pending<void>> gates_;
    bool held_ = false;
    int waiting_ = 0;
};

struct Desk {
    Desk();

    void folder(std::string_view where);

    void file(std::string_view where, std::string_view text);

    void gone(std::string_view where);

    tal::Loop loop;
    std::shared_ptr<tal::fs::Memory> memory = std::make_shared<tal::fs::Memory>();
    std::shared_ptr<Slow> slow = std::make_shared<Slow>(memory);
};

}
