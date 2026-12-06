#pragma once

#include <string_view>

#include "tal/fs.hpp"

namespace twa {

enum class FileKind { folder, up, film, music, image, archive, text, other };

[[nodiscard]] FileKind file_kind(const tal::fs::Entry& one);

[[nodiscard]] std::string_view kind_name(FileKind one);

}
