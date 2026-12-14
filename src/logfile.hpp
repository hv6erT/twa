#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

namespace twa {

class LogFile {
public:
    LogFile() = default;

    LogFile(const LogFile&) = delete;
    LogFile& operator=(const LogFile&) = delete;

    void keep(tal::Port<tal::fs::Files> files, tal::Path file);

    [[nodiscard]] bool kept() const { return files_.has_value(); }

    void append(std::string_view line);

    void rewrite(std::string whole);

    [[nodiscard]] bool whole_wanted(std::size_t living) const;

    [[nodiscard]] bool writing() const { return writing_; }

private:
    void write();

    [[nodiscard]] tal::Task<void> write_waiting();

    std::optional<tal::Port<tal::fs::Files>> files_;
    tal::Path file_;
    std::string appended_;
    std::optional<std::string> whole_;
    std::size_t lines_ = 0;
    bool fresh_ = true;
    bool failed_ = false;
    bool writing_ = false;
    tal::Scope scope_;
};

[[nodiscard]] std::vector<std::string_view> lines_of(std::string_view text);

}
