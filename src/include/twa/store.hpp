#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "talcite/json.hpp"
#include "talcite/promise.hpp"
#include "talcite/seam.hpp"
#include "twa/codecs.hpp"

namespace twa {

class Store {
private:
    struct Held;

public:
    using Road = std::span<const std::string_view>;

    class Disk {
    public:
        Disk(const Disk&) = delete;
        Disk& operator=(const Disk&) = delete;
        Disk(Disk&&) = delete;
        Disk& operator=(Disk&&) = delete;

        [[nodiscard]] const std::filesystem::path& where() const { return where_; }

        void where(std::filesystem::path given);

        [[nodiscard]] talcite::Promise<talcite::json::Value> read() const;

        void take(const talcite::json::Value& layer);

        [[nodiscard]] talcite::Promise<void> write() const;

    private:
        friend struct Store::Held;

        explicit Disk(Held& held);
        ~Disk() = default;

        Held& held_;
        std::filesystem::path where_;
    };

    explicit Store(std::filesystem::path where = {},
                   codecs::Json codec = {});

    ~Store();

    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;
    Store(Store&&) = delete;
    Store& operator=(Store&&) = delete;

    template <typename Value>
    [[nodiscard]] Value get(Road road) const {
        return taken<Value>(road, Reach::whole);
    }

    template <typename Value>
    [[nodiscard]] Value plain(Road road) const {
        return taken<Value>(road, Reach::plain);
    }

    template <typename Value>
    void set(Road road, const Value& given) {
        keep(road, Meant<Value>{given});
    }

    void reset(Road road);

    [[nodiscard]] bool has(Road road) const;

    [[nodiscard]] bool changed(Road road) const;

    template <typename Value, typename... Keys>
    [[nodiscard]] Value get(const Keys&... keys) const {
        static_assert(sizeof...(Keys) >= 1, "twa::Store::get: the path needs at least one part");

        const std::array<std::string_view, sizeof...(Keys)> road{std::string_view{keys}...};

        return taken<Value>(road, Reach::whole);
    }

    template <typename Value, typename... Keys>
    [[nodiscard]] Value plain(const Keys&... keys) const {
        static_assert(sizeof...(Keys) >= 1, "twa::Store::plain: the path needs at least one part");

        const std::array<std::string_view, sizeof...(Keys)> road{std::string_view{keys}...};

        return taken<Value>(road, Reach::plain);
    }

    template <typename First, typename... Rest>
        requires std::convertible_to<const First&, std::string_view>
    void set(First&& first, Rest&&... rest) {
        static_assert(sizeof...(Rest) >= 1,
                      "twa::Store::set: the path needs at least one part and a value");

        constexpr std::size_t last = sizeof...(Rest);

        const auto given = std::forward_as_tuple(std::forward<First>(first), std::forward<Rest>(rest)...);

        using Value = Meant<std::tuple_element_t<last, std::tuple<First, Rest...>>>;

        keep(roaded(given, std::make_index_sequence<last>{}), Value{std::get<last>(given)});
    }

    template <typename... Keys>
    void reset(const Keys&... keys) {
        static_assert(sizeof...(Keys) >= 1, "twa::Store::reset: the path needs at least one part");

        const std::array<std::string_view, sizeof...(Keys)> road{std::string_view{keys}...};

        shed(road);
    }

    void reset();

    template <typename... Keys>
    [[nodiscard]] bool has(const Keys&... keys) const {
        static_assert(sizeof...(Keys) >= 1, "twa::Store::has: the path needs at least one part");

        const std::array<std::string_view, sizeof...(Keys)> road{std::string_view{keys}...};

        return known(road);
    }

    template <typename... Keys>
    [[nodiscard]] bool changed(const Keys&... keys) const {
        static_assert(sizeof...(Keys) >= 1,
                      "twa::Store::changed: the path needs at least one part");

        const std::array<std::string_view, sizeof...(Keys)> road{std::string_view{keys}...};

        return stirred(road);
    }

    [[nodiscard]] std::vector<std::string> keys() const;

protected:
    enum class Reach : std::uint8_t { whole, plain };

    [[nodiscard]] Disk& disk();

    [[nodiscard]] const Disk& disk() const;

    void lay(std::string_view given);

    [[nodiscard]] const std::string& text(Road road, Reach reach) const;

private:
    template <typename Value>
    using Meant = std::conditional_t<std::is_convertible_v<Value, std::string_view>, std::string,
                                     std::decay_t<Value>>;

    template <typename Given, std::size_t... Which>
    [[nodiscard]] static std::array<std::string_view, sizeof...(Which)> roaded(
        const Given& given, std::index_sequence<Which...>) {
        return {std::string_view{std::get<Which>(given)}...};
    }

    template <typename Value>
    [[nodiscard]] Value taken(Road road, Reach reach) const;

    template <typename Value>
    void keep(Road road, const Value& given);

    void shed(Road road);

    [[nodiscard]] bool known(Road road) const;

    [[nodiscard]] bool stirred(Road road) const;

    std::unique_ptr<Held> kept_;
};

}
