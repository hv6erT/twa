#pragma once

#include <array>
#include <memory>
#include <string>
#include <vector>

#include "talcite/form.hpp"
#include "twa/hooked.hpp"
#include "twa/order.hpp"
#include "twa/panel.hpp"

namespace twa::ui {

struct Sieving {
    Filter given;
    bool shelved = false;
    std::vector<std::string> genres;
    std::vector<std::string> ratings;
    std::array<std::string, 6> signs{};
    Tally tally;
};

class FilterDialog : public Hooked<talcite::ui::Form> {
public:
    explicit FilterDialog(Sieving given);

    ~FilterDialog() override;

    FilterDialog(const FilterDialog&) = delete;
    FilterDialog& operator=(const FilterDialog&) = delete;
    FilterDialog(FilterDialog&&) = delete;
    FilterDialog& operator=(FilterDialog&&) = delete;

    [[nodiscard]] const Filter& value() const;

    [[nodiscard]] bool answered() const;

    void tallied(const Tally& given);

private:
    struct Held;

    void stirred();

    void chose_genres();

    std::unique_ptr<Held> kept_;
};

class GenresDialog : public Hooked<talcite::ui::Form> {
public:
    GenresDialog(const std::vector<std::string>& offered, const std::vector<std::string>& chosen);

    ~GenresDialog() override;

    GenresDialog(const GenresDialog&) = delete;
    GenresDialog& operator=(const GenresDialog&) = delete;
    GenresDialog(GenresDialog&&) = delete;
    GenresDialog& operator=(GenresDialog&&) = delete;

    [[nodiscard]] const std::vector<std::string>& chosen() const;

    [[nodiscard]] bool answered() const;

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
