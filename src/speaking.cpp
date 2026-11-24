#include "speaking.hpp"

#include <cstddef>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/texts.hpp"

#include "languages.hpp"
#include "said.hpp"

namespace twa {

namespace {

// While it lives, files go to `disk` for whoever reaches them through the default port; then back
// to the system's.
struct Lent {
    explicit Lent(std::shared_ptr<tal::fs::Memory> disk) { tal::defaults().set<tal::fs::Files>(std::move(disk)); }

    ~Lent() { tal::defaults().clear<tal::fs::Files>(); }

    Lent(const Lent&) = delete;
    Lent& operator=(const Lent&) = delete;
};

}

// Speaks the language nearest `wanted` (a tag such as "pl-PL") among those twa carries inside it,
// English when none is near. The files are read from a disk in memory, lent to the dictionary as
// the default files while it reads, so twa needs none beside it; it runs before anything else
// reaches the files.
tal::Task<void> spoken(std::string wanted) {
    const std::string chosen = tal::Texts::nearest(wanted, std::vector<std::string>{"en-US", "pl-PL"});
    const std::shared_ptr<tal::fs::Memory> disk = std::make_shared<tal::fs::Memory>();
    const tal::Path folder{"/languages"};
    const tal::Path english = folder / "en-US.json";
    const tal::Path polish = folder / "pl-PL.json";
    tal::Task<void> making = disk->make(folder);

    co_await std::move(making);

    tal::Task<void> first = disk->write(english, tal::bytes(languages::en_US));

    co_await std::move(first);

    tal::Task<void> second = disk->write(polish, tal::bytes(languages::pl_PL));

    co_await std::move(second);

    const std::unique_ptr<Lent> lent = std::make_unique<Lent>(disk);
    tal::Task<void> reading = said::dictionary().read(std::vector<tal::Path>{folder}, chosen);

    co_await std::move(reading);
}

}
