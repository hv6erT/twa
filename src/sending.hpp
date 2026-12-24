#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "tal/archive.hpp"
#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"

#include "foldercomparison.hpp"

namespace twa {

enum class Sent { copy, move, unpack, restore, pack, compare };

enum class Clashing { ask, replace, skip, both };

enum class Tone { plain, fresh, warn, bad, pending };

struct Offer {
    std::string mark;
    std::string path;
};

struct Outcome {
    std::string said;
    std::string brief;
    Tone tone = Tone::plain;
};

struct Packing {
    std::string typed;
    std::vector<tal::archive::Format> formats{};
    tal::archive::Format format = tal::archive::Format::zip;
};

struct Sending {
    enum class There { reading, folder, missing, file, unreadable, itself, nested, unfit };

    Sent what = Sent::copy;
    tal::Port<tal::fs::Files> files;
    std::vector<tal::fs::Entry> entries{};
    std::vector<std::string> names{};
    std::vector<std::string> refused{};
    bool whole = false;
    std::vector<tal::fs::Entry> inside{};
    std::vector<Offer> offered{};
    std::optional<Packing> packing{};
    std::string target{};
    Clashing clashing = Clashing::ask;
    bool options = false;
    std::optional<tal::Key> options_key{};
    There there = There::reading;
    std::vector<tal::fs::Entry> held{};
    tal::Path home{};
    std::optional<std::string> home_cursor{};
    bool viewing = false;
    bool typed = false;
    Direction direction = Direction::both;
    Likeness likeness = Likeness::stamp;
    bool alike = false;
};

struct SendingChanged : tal::Event {};

struct SendingGiven : tal::Event {
    explicit SendingGiven(Sending given, std::optional<tal::archive::Lock> by = std::nullopt) : sending(std::move(given)), lock(std::move(by)) {}

    Sending sending;
    std::optional<tal::archive::Lock> lock;
};

[[nodiscard]] std::vector<Outcome> foreseen(const Sending& one);

[[nodiscard]] bool blocked(const std::vector<Outcome>& outcomes);

[[nodiscard]] std::string summed(const Sending& one, const std::vector<Outcome>& outcomes);

[[nodiscard]] std::string sending_sign(Sent what);

[[nodiscard]] std::string sending_verb(Sent what);

[[nodiscard]] std::vector<std::string> clashing_said();

[[nodiscard]] std::string line_text(const Sending& one);

[[nodiscard]] Packing retyped(Packing one, std::string typed);

[[nodiscard]] Packing reformatted(Packing one, tal::archive::Format format);

[[nodiscard]] tal::Path folder_typed(const Packing& one, const tal::Path& home);

[[nodiscard]] std::string typed_into(const Packing& one, const tal::Path& folder, const tal::Path& home);

[[nodiscard]] tal::Path packed_place(const Sending& one);

[[nodiscard]] std::string packing_flaw(const Sending& one);

[[nodiscard]] bool lockable(const Sending& one);

[[nodiscard]] std::string packing_held(const Sending& one);

}
