#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "tal/archive.hpp"
#include "tal/bytes.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "bookpackage.hpp"
#include "books.hpp"

namespace twa {

struct Epub {
    tal::fs::File file{};
    std::shared_ptr<const tal::archive::Listed> listed{};
    std::string package{};
    std::string text{};
    BookDescription described{};
    bool sealed = false;
};

[[nodiscard]] tal::Task<std::optional<Epub>> epub_opened(tal::Port<tal::fs::Files> files, tal::Path where, int now);

[[nodiscard]] tal::Task<tal::Bytes> member_read(std::shared_ptr<const tal::archive::Listed> listed, tal::fs::File file, std::string name, std::uint64_t most);

[[nodiscard]] std::string member_named(const std::string& package, const std::string& reference);

[[nodiscard]] BookPackage package_of(const Epub& one);

[[nodiscard]] tal::Task<void> write_epub(tal::Port<tal::fs::Files> files, tal::Path from, tal::Path to, BookPackage as);

[[nodiscard]] tal::Task<void> exchange_epub(tal::Port<tal::fs::Files> files, tal::Port<tal::fs::Files> records, tal::Path where, BookPackage was, BookPackage as);

[[nodiscard]] tal::Task<void> restore_epub(tal::Port<tal::fs::Files> files, tal::Port<tal::fs::Files> records, tal::Path where, BookPackage was, BookPackage as);

}
