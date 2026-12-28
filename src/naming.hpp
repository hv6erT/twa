#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "forms.hpp"

namespace twa {

struct Naming {
    std::optional<tal::Path> from;
    std::size_t row = 0;
    std::string flaw{};
    bool left = false;
    bool asked = false;
    std::string fresh{};
    std::size_t back = 0;
    bool file = false;
};

struct NamingBegun : tal::Event {
    NamingBegun(std::string said, std::size_t at, std::string shown_empty) : text(std::move(said)), cursor(at), hint(std::move(shown_empty)) {}

    std::string text;
    std::size_t cursor;
    std::string hint;
};

struct NamingChanged : tal::Event {};

struct NamingEnded : tal::Event {};

struct NameOutcome {
    enum class End { given, refused, withdrawn };

    End end = End::given;
    std::string why{};
};

struct NameEntered : tal::Event {
    NameEntered(std::optional<tal::Path> was, tal::Path now, bool empty_file = false) : from(std::move(was)), to(std::move(now)), file(empty_file) {}

    std::optional<tal::Path> from;
    tal::Path to;
    bool file;
    tal::Pending<NameOutcome> outcome;
};

class Nameable {
public:
    Nameable() = default;

    Nameable(const Nameable&) = delete;
    Nameable& operator=(const Nameable&) = delete;

    [[nodiscard]] virtual const std::optional<Naming>& naming() const = 0;

    virtual bool rename() = 0;

    virtual bool make_folder() = 0;

    [[nodiscard]] virtual const tal::Port<tal::fs::Files>& files() const = 0;

protected:
    ~Nameable() = default;
};

[[nodiscard]] std::string naming_flaw(std::string_view name, const std::vector<std::string>& taken, bool windows = windows_names);

[[nodiscard]] std::string fresh_folder(const std::vector<std::string>& taken, bool windows = windows_names);

[[nodiscard]] std::string fresh_file(const std::vector<std::string>& taken, bool windows = windows_names);

[[nodiscard]] std::size_t name_cursor(std::string_view name, bool folder);

}
