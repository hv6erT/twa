#pragma once

#include <cstddef>
#include <filesystem>
#include <optional>
#include <vector>

namespace twa::ui {

class Panel;

class Trail {
public:
    Trail(const Trail&) = delete;
    Trail& operator=(const Trail&) = delete;
    Trail(Trail&&) = delete;
    Trail& operator=(Trail&&) = delete;

    [[nodiscard]] std::size_t many() const { return inside_.size(); }

    [[nodiscard]] bool empty() const { return inside_.empty(); }

    [[nodiscard]] bool contains(const std::filesystem::path& one) const;

    [[nodiscard]] const std::filesystem::path& operator[](std::size_t which) const;

    [[nodiscard]] const std::filesystem::path& front() const;

    [[nodiscard]] const std::filesystem::path& back() const;

    [[nodiscard]] std::vector<std::filesystem::path>::const_iterator begin() const {
        return inside_.begin();
    }

    [[nodiscard]] std::vector<std::filesystem::path>::const_iterator end() const {
        return inside_.end();
    }

    void clear();

    [[nodiscard]] std::optional<std::size_t> which() const;

    [[nodiscard]] const std::filesystem::path* current() const;

    bool step(int much);

private:
    friend class Panel;

    Trail() = default;
    ~Trail() = default;

    void went(std::filesystem::path where);

    void laid(std::vector<std::filesystem::path> given);

    std::vector<std::filesystem::path> inside_;
    std::size_t at_ = 0;
};

}
