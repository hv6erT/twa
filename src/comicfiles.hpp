#pragma once

#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "tal/archive.hpp"
#include "tal/bytes.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/progress.hpp"
#include "tal/task.hpp"

#include "comicbinding.hpp"
#include "comics.hpp"

namespace twa {

inline constexpr std::size_t most_told = std::size_t{4} << 20;

struct Unbound {
    std::string ending{};
    tal::fs::File file{};
    std::shared_ptr<const tal::archive::Listed> listed{};
};

[[nodiscard]] tal::Task<std::optional<Unbound>> comic_opened(tal::Port<tal::fs::Files> files, tal::Path where);

[[nodiscard]] tal::Task<std::map<std::size_t, tal::Bytes>> members_read(Unbound one, std::vector<std::size_t> wanted, std::size_t most);

[[nodiscard]] bool paged(const tal::archive::Member& one);

[[nodiscard]] bool describes(const tal::archive::Member& one);

[[nodiscard]] std::vector<std::size_t> pages_in_order(const tal::archive::Listed& one);

[[nodiscard]] bool rewritable(const tal::archive::Listed& one);

[[nodiscard]] tal::Task<std::vector<tal::fs::Entry>> scans_in(tal::Port<tal::fs::Files> files, tal::Path folder);

[[nodiscard]] tal::Task<void> write_cbz(tal::Port<tal::fs::Files> files, tal::Path from, tal::Path to, std::vector<ComicChange> says, std::shared_ptr<tal::Progress> progress = nullptr);

[[nodiscard]] tal::Task<void> bind_comic(tal::Port<tal::fs::Files> files, tal::Port<tal::fs::Files> records, tal::Path from, tal::Path to, ComicBinding binding, std::shared_ptr<tal::Progress> progress = nullptr);

[[nodiscard]] tal::Task<void> unbind_comic(tal::Port<tal::fs::Files> files, tal::Port<tal::fs::Files> records, tal::Path from, tal::Path to, ComicBinding binding);

}
