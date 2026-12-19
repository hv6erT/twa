#pragma once

#include <optional>
#include <string>

#include "tal/archive.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

namespace twa {

void bind_archives();

[[nodiscard]] bool archive_named(const tal::Path& one);

[[nodiscard]] bool within_archive(const tal::Path& one);

[[nodiscard]] tal::Task<std::optional<tal::archive::Archive>> archive_of(tal::Port<tal::fs::Files> files, tal::Path one);

[[nodiscard]] std::string archive_stem(const tal::Path& one);

[[nodiscard]] tal::Path inner_of(const tal::archive::Archive& archive, const tal::Path& one);

[[nodiscard]] std::string refusal_said(tal::archive::Refusal why);

[[nodiscard]] tal::Task<tal::Path> unpacked_aside(tal::Port<tal::fs::Files> files, tal::Path one);

[[nodiscard]] tal::Task<void> clear_aside(tal::Port<tal::fs::Files> files);

}
