#pragma once

#include <filesystem>
#include <memory>

#include "talcite/seam.hpp"
#include "talcite/unpack.hpp"
#include "twa/source.hpp"

namespace twa::sources::imdb {

[[nodiscard]] std::shared_ptr<shelf::Source> source(talcite::Seam<shelf::Fetcher> fetcher,
                                                     talcite::Seam<talcite::UnpackProvider> unpack,
                                                     std::filesystem::path folder);

}
