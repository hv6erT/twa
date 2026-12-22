#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"

namespace twa {

enum class Sent { copy, move, unpack, restore };

enum class Clashing { ask, replace, skip, both };

enum class Tone { plain, warn, bad, pending };

struct Offer {
    std::string mark;
    std::string path;
};

struct Outcome {
    std::string said;
    std::string brief;
    Tone tone = Tone::plain;
};

struct Sending {
    enum class There { reading, folder, missing, file, unreadable };

    Sent what = Sent::copy;
    tal::Port<tal::fs::Files> files;
    std::vector<tal::fs::Entry> entries{};
    std::vector<std::string> names{};
    std::vector<std::string> refused{};
    bool whole = false;
    std::vector<tal::fs::Entry> inside{};
    std::vector<Offer> offered{};
    std::string target{};
    Clashing clashing = Clashing::ask;
    bool options = false;
    std::optional<tal::Key> options_key{};
    There there = There::reading;
    std::vector<tal::fs::Entry> held{};
    tal::Path home{};
    std::optional<std::string> home_cursor{};
    bool viewing = false;
};

struct SendingChanged : tal::Event {};

struct SendingGiven : tal::Event {
    explicit SendingGiven(Sending given) : sending(std::move(given)) {}

    Sending sending;
};

[[nodiscard]] std::vector<Outcome> foreseen(const Sending& one);

[[nodiscard]] bool blocked(const std::vector<Outcome>& outcomes);

[[nodiscard]] std::string summed(const Sending& one, const std::vector<Outcome>& outcomes);

[[nodiscard]] std::string sending_sign(Sent what);

[[nodiscard]] std::string sending_verb(Sent what);

[[nodiscard]] std::vector<std::string> clashing_said();

}
