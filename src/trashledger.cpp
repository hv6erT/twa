#include "trashledger.hpp"

#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>

#include "tal/bytes.hpp"
#include "tal/json.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "gate.hpp"
#include "item.hpp"
#include "library.hpp"

namespace twa {

namespace {

// The version of the ledger this twa writes.
constexpr std::int64_t ledger_version = 1;

// The name of the ledger in `.twa`, beside the trash it tells of.
constexpr std::string_view ledger_name = "trash.json";

// What the ledger of a library says: for the name of each thing in its trash, where it was, as the
// records of the library keep a place (`kept_place`).
using Ledger = std::map<std::string, std::string>;

// The gates of the ledgers, one for each library, by the text of its root: twa writes a ledger one
// write after another, never two at once.
std::map<std::string, std::shared_ptr<Gate>>& ledger_gates() {
    static std::map<std::string, std::shared_ptr<Gate>> made;

    return made;
}

// The turn to write the ledger of the library at `root`, once no other write of it goes on; the
// gate opens again once the turn is let go.
tal::Task<std::shared_ptr<void>> ledger_turn(tal::Path root) {
    std::shared_ptr<Gate>& slot = ledger_gates()[root.text()];

    if (slot == nullptr) slot = std::make_shared<Gate>();

    const std::shared_ptr<Gate> gate = slot;

    while (gate->closed()) co_await gate->pass();

    gate->close();

    co_return std::shared_ptr<void>{gate.get(), [gate](void*) { gate->open(); }};
}

// What the ledger of the library at `root` of `files` says; nothing for one missing, unreadable or
// of another shape, and of an entry not of its shape.
tal::Task<Ledger> ledger_read(tal::Port<tal::fs::Files> files, tal::Path root) {
    Ledger made;
    tal::json::Value document;

    try {
        const std::optional<tal::Bytes> bytes = co_await files->read(trash_ledger(root));

        if (!bytes) co_return made;

        document = tal::json::parsed(tal::text::of(*bytes));
    } catch (const tal::Trouble&) {
        co_return made;
    }

    const tal::json::Value* items = document.kind() == tal::json::Kind::object ? document.find("items") : nullptr;

    if (items == nullptr || items->kind() != tal::json::Kind::array) co_return made;

    for (std::size_t at = 0; at < items->size(); ++at) {
        const tal::json::Value& one = items->at(at);

        if (one.kind() != tal::json::Kind::object) continue;

        const tal::json::Value* name = one.find("name");
        const tal::json::Value* from = one.find("from");

        if (name == nullptr || from == nullptr || name->kind() != tal::json::Kind::string || from->kind() != tal::json::Kind::string || name->string().empty() || from->string().empty()) continue;

        made[name->string()] = from->string();
    }

    co_return made;
}

// Writes `ledger` as the ledger of the library at `root` of `files`.
tal::Task<void> ledger_write(tal::Port<tal::fs::Files> files, tal::Path root, const Ledger& ledger) {
    tal::json::Value document = tal::json::Value::object();
    tal::json::Value items = tal::json::Value::array();

    for (const auto& [name, from] : ledger) {
        tal::json::Value one = tal::json::Value::object();

        one.put("name", name);
        one.put("from", from);
        items.push(std::move(one));
    }

    document.put("version", tal::json::Value{ledger_version});
    document.put("items", std::move(items));

    co_await files->write(trash_ledger(root), tal::bytes(tal::json::written(document, true) + "\n"));
}

}

// The ledger of the trash of the library at `root`: where each thing put aside there came from, in
// its `.twa` beside the trash.
tal::Path trash_ledger(const tal::Path& root) { return root / den / ledger_name; }

// Notes in the ledger of its library that `from` is about to be put aside as `kept`, which lies in
// the trash of a library (`library_of_aside`); nothing for a `kept` anywhere else or a `from` of
// that trash itself. Written before the move, the ledger tells where it came from as soon as the
// trash shows it; what the ledger says of names the trash no longer holds goes in the same write
// (a move that fails leaves its name until the next one). A ledger that cannot be written passes:
// the thing in the trash then shows without its origin.
tal::Task<void> note_aside(tal::Port<tal::fs::Files> files, tal::Path from, tal::Path kept) {
    const std::optional<tal::Path> root = library_of_aside(kept);

    if (!root || from.empty() || from.within(library_trash(*root))) co_return;

    try {
        const std::shared_ptr<void> turn = co_await ledger_turn(*root);
        Ledger ledger = co_await ledger_read(files, *root);
        std::set<std::string> held;

        try {
            for (const tal::fs::Entry& one : co_await files->list(library_trash(*root))) held.insert(std::string{one.where.name()});
        } catch (const tal::Trouble& why) {
            if (why.kind() != tal::Kind::missing) throw;
        }

        const std::string name{kept.name()};

        std::erase_if(ledger, [&held, &name](const auto& one) { return one.first != name && !held.contains(one.first); });
        ledger[name] = kept_place(from, *root);
        co_await ledger_write(files, *root, ledger);
    } catch (const tal::Trouble&) {
    }
}

// What the trash of the library at `root` of `files` holds, each thing known by the name it had
// (`named_before`) and the moment in its name (`stamped_at`; else its change), a folder by the
// bytes of all it holds; where it came from as the ledger says (`trash_ledger`), or for a thing the
// ledger does not know only that name, a place of no folder (`restorable`). Nothing for a library
// without a trash; a trash that cannot be read throws its trouble.
tal::Task<std::vector<tal::fs::Binned>> held_aside(tal::Port<tal::fs::Files> files, tal::Path root) {
    std::vector<tal::fs::Binned> made;
    std::vector<tal::fs::Entry> inside;

    try {
        inside = co_await files->list(library_trash(root));
    } catch (const tal::Trouble& why) {
        if (why.kind() == tal::Kind::missing) co_return made;

        throw;
    }

    const Ledger ledger = co_await ledger_read(files, root);

    for (tal::fs::Entry& one : inside) {
        const std::string name{one.where.name()};
        const auto known = ledger.find(name);
        const tal::Path from = known != ledger.end() ? place_kept(known->second, root) : tal::Path{named_before(name)};

        if (one.type == tal::fs::Type::folder) {
            one.size = 0;

            try {
                for (const tal::fs::Entry& part : co_await files->walk(one.where))
                    if (part.type != tal::fs::Type::folder) one.size += part.size;
            } catch (const tal::Trouble&) {
            }
        }

        const std::chrono::system_clock::time_point thrown = stamped_at(name).value_or(one.modified);

        made.push_back(tal::fs::Binned{tal::fs::Trashed{from, one.where}, std::move(one), thrown});
    }

    co_return made;
}

// Whether `one` can go back where it was: the trash knows that place (in a library's trash, only
// what its ledger knows; `held_aside`).
bool restorable(const tal::fs::Binned& one) { return one.trashed.from.absolute(); }

}
