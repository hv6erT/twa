#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/promise.hpp"
#include "twa/store.hpp"

namespace twa {

struct Spoken {
    std::string code;
    std::string name;
};

class Lang : private Store {
public:
    static Lang& instance();

    template <typename... Keys>
    [[nodiscard]] const std::string& get(const Keys&... keys) const {
        static_assert(sizeof...(Keys) >= 1, "twa::Lang::get: the path needs at least one part");

        const std::array<std::string_view, sizeof...(Keys)> road{std::string_view{keys}...};

        return text(road, Reach::whole);
    }

    template <typename... Keys>
    [[nodiscard]] const std::string& plain(const Keys&... keys) const {
        static_assert(sizeof...(Keys) >= 1, "twa::Lang::plain: the path needs at least one part");

        const std::array<std::string_view, sizeof...(Keys)> road{std::string_view{keys}...};

        return text(road, Reach::plain);
    }

    template <typename... Keys>
    [[nodiscard]] const std::string& counted(std::uint64_t many, const Keys&... keys) const {
        static_assert(sizeof...(Keys) >= 1, "twa::Lang::counted: the path needs at least one part");

        std::array<std::string_view, sizeof...(Keys) + 1> road{std::string_view{keys}..., std::string_view{}};

        return numbered(road, many);
    }

    [[nodiscard]] static std::string_view form(std::string_view code, std::uint64_t many);

    [[nodiscard]] static std::vector<std::string_view> forms(std::string_view code);

    [[nodiscard]] static talcite::Promise<std::vector<std::string>> all();

    [[nodiscard]] static talcite::Promise<std::vector<Spoken>> named();

    [[nodiscard]] static std::string nearest(std::string_view wanted, const std::vector<std::string>& known);

    [[nodiscard]] static std::string spoken(std::string_view chosen);

    [[nodiscard]] const std::string& code() const;

    [[nodiscard]] talcite::Promise<void> read(std::string code);

    [[nodiscard]] static std::filesystem::path where();

private:
    Lang();
    ~Lang();

    [[nodiscard]] const std::string& numbered(std::span<std::string_view> road, std::uint64_t many) const;

    std::string code_;
};

[[nodiscard]] std::string filled(std::string said, std::initializer_list<std::string_view> with);

}
