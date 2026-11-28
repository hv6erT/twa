#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "library.hpp"

namespace twa {

enum class Standing { waiting, placed, moving, deciding, unknown };

inline constexpr std::array<Standing, 4> tallied{Standing::placed, Standing::moving, Standing::deciding, Standing::unknown};

struct Recognized {
    Standing standing = Standing::waiting;
    Named name{};
    std::string now{};
    std::string target{};
    std::string length{};
    std::size_t episodes = 0;

    friend bool operator==(const Recognized&, const Recognized&) = default;
};

struct Recognizing : tal::Event {};

[[nodiscard]] std::string_view standing_sign(Standing one);

[[nodiscard]] bool snapshot(std::string_view name);

[[nodiscard]] std::string runtime_of(std::string_view nfo);

class Recognition {
public:
    Recognition(tal::Port<tal::fs::Files> files, tal::Path root, Library library);

    Recognition(const Recognition&) = delete;
    Recognition& operator=(const Recognition&) = delete;

    [[nodiscard]] const tal::Path& root() const { return root_; }

    [[nodiscard]] const Library& library() const { return library_; }

    [[nodiscard]] const tal::Path& folder() const { return folder_; }

    [[nodiscard]] const std::map<std::string, Recognized>& all() const { return results_; }

    void start(const tal::Path& folder, const std::vector<tal::fs::Entry>& entries);

    void stop();

    [[nodiscard]] const Recognized* of(std::string_view name) const;

    [[nodiscard]] std::size_t counted(Standing one) const;

    [[nodiscard]] std::size_t done() const;

    [[nodiscard]] std::size_t total() const { return results_.size(); }

    [[nodiscard]] bool running() const { return running_; }

    template <typename E>
    [[nodiscard]] tal::Hook on(tal::Fn<E> what) {
        return bell_.on<E>(std::move(what));
    }

private:
    [[nodiscard]] tal::Task<void> recognizing(std::vector<tal::fs::Entry> waiting, std::uint64_t generation);

    [[nodiscard]] tal::Task<Recognized> examined(tal::fs::Entry one);

    [[nodiscard]] tal::Task<Recognized> foldered(tal::Path folder);

    [[nodiscard]] tal::Task<std::string> length_of(tal::Path video);

    void rang();

    tal::Port<tal::fs::Files> files_;
    tal::Path root_;
    Library library_;
    tal::Path folder_;
    std::map<std::string, Recognized> results_;
    bool running_ = false;
    std::uint64_t generation_ = 0;
    tal::Bell bell_;
    tal::Scope works_;
};

}
