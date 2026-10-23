#include "twa/session.hpp"

#include <memory>
#include <optional>
#include <utility>

#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "twa/codecs.hpp"
#include "twa/paths.hpp"

namespace twa {

namespace {

namespace stdfs = std::filesystem;

constexpr const char* named = "state.json";

// State is not settings. Settings say what the user wants; state says what happened: where the
// panels stood, how each one was sorted and filtered (the card part of a filter under `card`, the
// marks it leaves out as words, a bound of zero meaning none), which one was active, where the user
// went and which network shares were visited. An empty order means a panel that follows the default
// of the settings. It is a separate file because state changes on every directory change, while the
// settings file is read and edited by hand; mixing the two would turn that file into a log. An
// empty path means "This computer".
constexpr const char* plain_text = R"({
  "left": {
    "where": "",
    "trail": [],
    "filter": "",
    "files": true,
    "exact": false,
    "card": {
      "dropped": [],
      "genres": [],
      "years": {"from": 0, "upto": 0},
      "minutes": {"from": 0, "upto": 0},
      "rated": ""
    },
    "sort": {
      "order": "",
      "reverse": false,
      "exact": false,
      "runnable": false
    }
  },
  "right": {
    "where": "",
    "trail": [],
    "filter": "",
    "files": true,
    "exact": false,
    "card": {
      "dropped": [],
      "genres": [],
      "years": {"from": 0, "upto": 0},
      "minutes": {"from": 0, "upto": 0},
      "rated": ""
    },
    "sort": {
      "order": "",
      "reverse": false,
      "exact": false,
      "runnable": false
    }
  },
  "panels": {
    "active": "left",
    "went": [],
    "shares": [],
    "libraries": [],
    "commands": []
  }
})";

}

// The session kept in state.json in the user's directory.
Session::Session() : Session(paths::user() / named) {}

// A session kept in the given file, starting from the built-in state until it is read.
Session::Session(stdfs::path where) : Store(std::move(where), codecs::json()) { lay(plain_text); }

Session::~Session() = default;

// The file the state lives in.
const stdfs::path& Session::where() const { return disk().where(); }

// Reads the way the settings do (the disk on the pool, the layer on the loop), with one difference:
// a broken state is not repaired. It holds nothing the user would miss; the program starts as it
// does the first time, and the first write lays the file down anew. The promise always resolves.
talcite::Promise<void> Session::read() {
    const auto layer = std::make_shared<std::optional<talcite::json::Value>>();

    talcite::Promise<talcite::json::Value> content = disk().read();

    talcite::Promise<void> looked =
        talcite::fs::kind(where()).then([layer, content = std::move(content)](talcite::fs::Kind kind) mutable {
            if (kind != talcite::fs::Kind::file && kind != talcite::fs::Kind::link)
                return talcite::ready();

            return std::move(content).then([layer](talcite::json::Value made) { *layer = std::move(made); });
        });

    return std::move(looked).recover([](const std::exception&) {}).here().then([this, layer] {
        reset();

        if (layer->has_value()) disk().take(**layer);
    });
}

// Writes the state to disk.
talcite::Promise<void> Session::write() const { return disk().write(); }

}
