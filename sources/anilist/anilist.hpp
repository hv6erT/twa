#pragma once

#include <chrono>
#include <cstddef>
#include <memory>

#include "talcite/seam.hpp"
#include "twa/codecs.hpp"
#include "twa/source.hpp"

namespace twa::sources::anilist {

struct Setting {
    std::size_t together = 1;
    int attempts = 3;
    std::chrono::milliseconds pause{2000};
    std::chrono::milliseconds spacing{2100};
};

[[nodiscard]] std::shared_ptr<shelf::Source> source(talcite::Seam<shelf::Fetcher> fetcher, codecs::Json codec,
                                                     Setting setting = {});

}
