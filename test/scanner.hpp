#pragma once

#include <filesystem>
#include <optional>
#include <string>

namespace sharing {

class Scanner {
public:
    explicit Scanner(const std::filesystem::path& bin, bool present = true);

    Scanner(const Scanner&) = delete;
    Scanner& operator=(const Scanner&) = delete;

    ~Scanner();

private:
    std::optional<std::string> was_;
};

}
