#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"
#include "tal/texts.hpp"

namespace twa {

inline constexpr std::string_view template_file = "_template.json";

struct Translation {
    std::string code;
    std::string name;
    std::string file;
    bool own = false;
    std::size_t texts = 0;
    std::size_t of = 0;

    friend bool operator==(const Translation&, const Translation&) = default;
};

struct TranslationTrouble {
    std::string file;
    std::string why;

    friend bool operator==(const TranslationTrouble&, const TranslationTrouble&) = default;
};

[[nodiscard]] bool plural_known(std::string_view code);

[[nodiscard]] std::size_t share_of(const Translation& one);

class Translations {
public:
    Translations();

    [[nodiscard]] tal::Task<void> read(tal::Port<tal::fs::Files> files, tal::Path folder);

    [[nodiscard]] const std::vector<Translation>& all() const { return all_; }

    [[nodiscard]] const std::vector<TranslationTrouble>& troubles() const { return troubles_; }

    [[nodiscard]] const Translation* find(std::string_view code) const;

    [[nodiscard]] std::optional<std::string> text(std::string_view code) const;

    [[nodiscard]] std::vector<tal::Spoken> spoken() const;

    [[nodiscard]] std::string system() const;

    [[nodiscard]] std::optional<std::string> filled(std::string_view code, std::size_t& added) const;

    friend bool operator==(const Translations&, const Translations&) = default;

private:
    std::vector<Translation> all_;
    std::vector<TranslationTrouble> troubles_;
    std::map<std::string, std::string, std::less<>> texts_;
    std::map<std::string, std::string, std::less<>> given_;
};

[[nodiscard]] std::string template_text();

}
