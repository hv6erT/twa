#pragma once

#include <array>
#include <cstddef>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/event.hpp"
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

    std::string code_;
};

[[nodiscard]] std::string filled(std::string said, std::initializer_list<std::string_view> with);

[[nodiscard]] std::vector<talcite::ui::Key> keys_from(std::string_view written);

[[nodiscard]] std::string key_shown(std::string_view written);

[[nodiscard]] bool struck(std::string_view written, talcite::ui::Key pressed);

}
