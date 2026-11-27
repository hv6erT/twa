#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/style.hpp"
#include "tal/task.hpp"

namespace twa {

inline constexpr std::string_view first_skin = "zmierzch";

struct Skin {
    std::string name;
    std::string from;
    tal::StyleSheet sheet;
};

struct SkinTrouble {
    std::string file;
    std::string why;
};

[[nodiscard]] Skin skin_of(std::string name, std::string_view text);

class Skins {
public:
    Skins();

    [[nodiscard]] tal::Task<void> read(tal::Port<tal::fs::Files> files, tal::Path folder);

    [[nodiscard]] const std::vector<Skin>& all() const { return all_; }

    [[nodiscard]] const Skin& named(std::string_view name) const;

    [[nodiscard]] const std::vector<SkinTrouble>& troubles() const { return troubles_; }

private:
    void put(Skin one);

    std::vector<Skin> all_;
    std::vector<SkinTrouble> troubles_;
};

}
