#pragma once

#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"

namespace twa {

class Leftover {
public:
    Leftover(tal::Port<tal::fs::Files> files, tal::Path where);

    ~Leftover();

    Leftover(const Leftover&) = delete;
    Leftover& operator=(const Leftover&) = delete;

    void settle();

private:
    tal::Port<tal::fs::Files> files_;
    tal::Path where_;
    bool settled_ = false;
};

}
