#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/json.hpp"

namespace twa {

struct Scene {
    const talcite::fs::Entry* entry = nullptr;
    std::vector<const talcite::fs::Entry*> marked;
    std::filesystem::path where;
    const talcite::fs::Entry* other = nullptr;
    std::vector<const talcite::fs::Entry*> other_marked;
    std::filesystem::path other_where;
};

using Answers = std::map<std::string, std::string>;

[[nodiscard]] std::string quoted(std::string_view said);

[[nodiscard]] bool fits(std::string_view when, const Scene& scene);

[[nodiscard]] std::vector<std::string> questions(std::string_view line);

[[nodiscard]] std::string expanded(std::string_view line, const Scene& scene, const Answers& answers);

class Handbook {
public:
    struct Command {
        std::string key;
        std::string text;
        std::string when;
        std::string chosen;
        std::vector<std::string> run;
        bool view = false;
    };

    explicit Handbook(const talcite::json::Value& given);

    [[nodiscard]] static std::filesystem::path where();

    [[nodiscard]] const std::vector<Command>& commands() const { return commands_; }

    [[nodiscard]] std::vector<const Command*> shown(const Scene& scene) const;

    [[nodiscard]] const Command* preferred(const Scene& scene) const;

private:
    std::vector<Command> commands_;
};

}
