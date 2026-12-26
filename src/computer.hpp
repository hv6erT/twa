#pragma once

#include <memory>
#include <string>
#include <vector>

#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/port.hpp"
#include "tal/share.hpp"
#include "tal/task.hpp"

namespace twa {

class Places {
public:
    [[nodiscard]] const std::vector<tal::fs::Share>& all() const { return kept_; }

    bool add(tal::fs::Share one);

    bool remove(const tal::fs::Share& one);

    [[nodiscard]] bool holds(const tal::fs::Share& one) const;

    [[nodiscard]] tal::json::Value saved() const;

    void read(const tal::json::Value& record);

private:
    std::vector<tal::fs::Share> kept_;
};

struct Place {
    enum class Kind { heading, share, server, adding, known, favourite, frequent, trash, missing };

    Kind kind = Kind::heading;
    std::string text;
    tal::fs::Share share{};
    bool connected = false;
    tal::Path where{};
    std::string sign{};
    std::string note{};
};

[[nodiscard]] bool same_share(const tal::fs::Share& one, const tal::fs::Share& other);

[[nodiscard]] std::vector<Place> networked(const std::vector<tal::fs::Connection>& connections, const Places* kept);

[[nodiscard]] tal::Task<std::vector<Place>> network_of(tal::Port<tal::fs::Files> files, std::shared_ptr<const Places> kept);

}
