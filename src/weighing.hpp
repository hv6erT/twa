#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

namespace twa {

struct Reweighed : tal::Event {};

class Weights {
public:
    Weights() = default;

    Weights(const Weights&) = delete;
    Weights& operator=(const Weights&) = delete;

    [[nodiscard]] std::optional<std::optional<std::uint64_t>> weight(const tal::Path& folder) const;

    [[nodiscard]] tal::Task<std::uint64_t> weigh(tal::Port<tal::fs::Files> files, tal::Path folder);

    void forget(const tal::Path& changed);

    template <typename E>
    [[nodiscard]] tal::Hook on(tal::Fn<E> what) {
        return bell_.on<E>(std::move(what));
    }

private:
    struct Known {
        tal::Path where;
        std::uint64_t total = 0;
    };

    [[nodiscard]] tal::Task<void> count(tal::Port<tal::fs::Files> files, tal::Path folder);

    [[nodiscard]] tal::Task<std::uint64_t> summed(tal::Port<tal::fs::Files> files, tal::Path folder);

    std::map<std::string, Known> known_;
    std::map<std::string, std::vector<tal::Pending<std::uint64_t>>> waiting_;
    tal::Bell bell_;
    tal::Scope counts_;
};

}
