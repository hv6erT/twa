#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "tal/fs.hpp"
#include "tal/model.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

namespace twa {

class SystemTrash : public tal::Model {
public:
    explicit SystemTrash(tal::Port<tal::fs::Files> files);

    ~SystemTrash() override;

    void follow();

    void reread();

    [[nodiscard]] tal::Task<void> wait_known();

    [[nodiscard]] bool known() const { return known_; }

    [[nodiscard]] const tal::Port<tal::fs::Files>& files() const { return files_; }

    [[nodiscard]] const std::vector<tal::fs::Binned>& held() const { return held_; }

    [[nodiscard]] std::optional<tal::fs::Binned> held_at(const tal::Path& kept) const;

    [[nodiscard]] std::uint64_t size() const;

    [[nodiscard]] std::size_t rows() const override { return held_.size(); }

    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override;

private:
    [[nodiscard]] tal::Task<void> read();

    [[nodiscard]] tal::Task<void> watch(tal::fs::Watch watch);

    tal::Port<tal::fs::Files> files_;
    std::vector<tal::fs::Binned> held_;
    std::map<std::string, std::size_t> at_;
    std::vector<tal::Pending<void>> waiting_;
    bool following_ = false;
    bool known_ = false;
    bool reading_ = false;
    bool again_ = false;
    bool watched_ = false;
    tal::Scope reads_;
    tal::Scope watches_;
};

}
