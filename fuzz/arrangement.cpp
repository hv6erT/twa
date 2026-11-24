#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>

#include "tal/executor.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/port.hpp"
#include "tal/trouble.hpp"

#include "arrangement.hpp"
#include "workspace.hpp"

// twa-arrangement-fuzz: any bytes as the text of a saved layout's root. Reading it either gives a
// tree of panes or throws `Trouble`; a tree held by a workspace and saved reads back into a tree
// that saves the same. Anything else (another exception, a different record the second time, a
// crash) is a finding. The folders named are read from an empty disk in memory, so they fail.
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    static tal::Loop loop;
    static const auto disk = std::make_shared<tal::fs::Memory>();
    const std::string text(reinterpret_cast<const char*>(data), size);
    tal::json::Value record;

    try {
        record = tal::json::parsed(text);
    } catch (const tal::Trouble&) {
        return 0;
    }

    std::string first;

    try {
        twa::Workspace space;

        space.hold(twa::arranged(record, tal::Port<tal::fs::Files>{disk}));

        while (loop.turn()) {
        }

        first = tal::json::written(*space.saved().find("root"));
    } catch (const tal::Trouble&) {
        return 0;
    }

    twa::Workspace again;

    again.hold(twa::arranged(tal::json::parsed(first), tal::Port<tal::fs::Files>{disk}));

    while (loop.turn()) {
    }

    if (tal::json::written(*again.saved().find("root")) != first) std::abort();

    return 0;
}
