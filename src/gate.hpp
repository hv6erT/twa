#pragma once

#include <vector>

#include "tal/task.hpp"

namespace twa {

class Gate {
public:
    Gate() = default;

    Gate(const Gate&) = delete;
    Gate& operator=(const Gate&) = delete;

    void close();

    void open();

    [[nodiscard]] bool closed() const { return closed_; }

    [[nodiscard]] tal::Task<void> passed();

private:
    bool closed_ = false;
    std::vector<tal::Pending<void>> waiting_;
};

}
