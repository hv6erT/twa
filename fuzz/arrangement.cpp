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

// twa-arrangement-fuzz: any bytes as the text of a saved layout. Reading it either gives cards and
// panes or throws `Trouble`; cards and panes held by a workspace and saved read back into ones
// that save the same. Anything else (another exception, a different record the second time, a
// crash) is a finding. The folders named are read from an empty disk in memory, so they fail.
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    static tal::Loop loop;
    static const auto disk = std::make_shared<tal::fs::Memory>();
    static const auto options = std::make_shared<twa::Options>();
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
        twa::Arrangement made = twa::arranged(record, tal::Port<tal::fs::Files>{disk}, options);

        space.hold(std::move(made.decks), made.layout, std::move(made.parts));

        while (loop.turn()) {
        }

        first = tal::json::written(space.saved());
    } catch (const tal::Trouble&) {
        return 0;
    }

    twa::Workspace again;
    twa::Arrangement made = twa::arranged(tal::json::parsed(first), tal::Port<tal::fs::Files>{disk}, options);

    again.hold(std::move(made.decks), made.layout, std::move(made.parts));

    while (loop.turn()) {
    }

    if (tal::json::written(again.saved()) != first) std::abort();

    return 0;
}
