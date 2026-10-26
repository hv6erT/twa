#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace twa::shelf {

enum class Kind : std::uint8_t { movie, series, season, episode, album, track, book, cycle };

using Kinds = std::uint8_t;

[[nodiscard]] constexpr Kinds bit(Kind one) {
    return static_cast<Kinds>(1u << static_cast<unsigned>(one));
}

[[nodiscard]] constexpr bool has(Kinds set, Kind one) { return (set & bit(one)) != 0; }

struct Nature {
    Kind kind;
    std::string_view name;
    std::optional<Kind> parent;
    bool by;
    bool ranged;
    std::string_view root;
};

[[nodiscard]] const Nature& nature(Kind one);

[[nodiscard]] std::optional<Kind> kind_named(std::string_view named);

struct Years {
    std::optional<int> from;
    std::optional<int> to;

    friend bool operator==(const Years&, const Years&) = default;
};

struct Identity {
    Kind kind = Kind::movie;
    std::string title{};
    std::string by{};
    Years years{};
    std::optional<int> number{};
    std::optional<int> through{};
    std::optional<int> disc{};
    std::shared_ptr<const Identity> parent{};

    friend bool operator==(const Identity& left, const Identity& right);
};

[[nodiscard]] bool valid(const Identity& one);

[[nodiscard]] bool under(const Identity& higher, const Identity& lower);

enum class Trait : std::uint8_t {
    original,
    tagline,
    outline,
    plot,
    status,
    rated,
    collection,
    language,
    runtime,
    aired,
    premiered,
    genre,
    tag,
    country,
    studio,
    label,
    director,
    writer,
    cast,
    ids,
    style,
    mood,
    theme,
    compilation
};

struct Actor {
    std::string name;
    std::string role;
    std::string thumb;

    friend bool operator==(const Actor&, const Actor&) = default;
};

using Value = std::variant<std::string, bool, std::chrono::minutes, std::chrono::year_month_day,
                           std::vector<std::string>, std::vector<Actor>,
                           std::map<std::string, std::string>>;

template <typename Held, std::size_t At = 0>
[[nodiscard]] constexpr std::size_t typed() {
    static_assert(At < std::variant_size_v<Value>, "twa::shelf: the type is not a Value");

    if constexpr (std::is_same_v<std::variant_alternative_t<At, Value>, Held>) {
        return At;
    } else {
        return typed<Held, At + 1>();
    }
}

struct Rule {
    Trait trait;
    std::string_view name;
    std::size_t type;
    Kinds kinds;
    std::string_view tag;

    template <typename T>
    [[nodiscard]] constexpr bool holds() const {
        return type == typed<T>();
    }
};

[[nodiscard]] std::span<const Rule> rules();

[[nodiscard]] const Rule& rule(Trait one);

class Description {
public:
    template <typename Held>
    [[nodiscard]] const Held* get(Trait trait) const {
        const Value* found = find(trait);

        return found == nullptr ? nullptr : std::get_if<Held>(found);
    }

    void set(Trait trait, Value given);

    void drop(Trait trait);

    [[nodiscard]] bool has(Trait trait) const { return find(trait) != nullptr; }

    [[nodiscard]] bool empty() const { return held_.empty(); }

    [[nodiscard]] std::span<const std::pair<Trait, Value>> all() const { return held_; }

    Description& operator+=(const Description& from);

    friend bool operator==(const Description&, const Description&) = default;

private:
    [[nodiscard]] const Value* find(Trait trait) const;

    std::vector<std::pair<Trait, Value>> held_;
};

struct Card {
    Identity identity;
    Description description;

    friend bool operator==(const Card&, const Card&) = default;
};

[[nodiscard]] std::string texted(const Value& value);

[[nodiscard]] std::optional<Value> valued(const Rule& rule, std::string_view text,
                                          const std::vector<Actor>& known = {});

[[nodiscard]] std::string yeared(const Years& years, bool ranged);

[[nodiscard]] std::optional<Years> unyeared(std::string_view text);

}
