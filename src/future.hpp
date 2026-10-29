#pragma once

#include <filesystem>
#include <map>

namespace twa::shelf {

class Future {
public:
    [[nodiscard]] std::filesystem::path today(const std::filesystem::path& tomorrow) const;

    [[nodiscard]] bool vacated(const std::filesystem::path& tomorrow) const;

    void moved(const std::filesystem::path& from, const std::filesystem::path& to);

    void left(const std::filesystem::path& from);

    void came(const std::filesystem::path& to, const std::filesystem::path& origin);

private:
    struct Event {
        bool arrived = false;
        std::filesystem::path from;
    };

    std::map<std::filesystem::path, Event> events_;
};

}
