#pragma once

#include <chrono>
#include <cstddef>
#include <memory>

#include "talcite/seam.hpp"
#include "twa/codecs.hpp"
#include "twa/source.hpp"

namespace twa::sources::listenbrainz {

struct Setting {
    std::size_t together = 1;
    int attempts = 6;
    std::chrono::milliseconds pause{1000};
    std::chrono::milliseconds spacing{1000};
};

[[nodiscard]] std::shared_ptr<shelf::Source> source(talcite::Seam<shelf::Fetcher> fetcher, codecs::Json codec,
                                                     Setting setting = {});

}
