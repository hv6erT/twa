#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include "tal/action.hpp"
#include "tal/bytes.hpp"
#include "tal/controls.hpp"
#include "tal/event.hpp"
#include "tal/image.hpp"
#include "tal/window.hpp"

#include "sources.hpp"

namespace twa {

class PosterPicture : public tal::Image {
public:
    static constexpr int most_wide = 16;
    static constexpr int most_high = 11;

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override;
};

enum class Cover { none, poster, square };

class HeadPicture : public PosterPicture {
public:
    HeadPicture();

    tal::Property<Cover> vacant{*this, tal::Effect::layout, Cover::none};
    tal::Property<int> tallest{*this, tal::Effect::layout, most_high};

    [[nodiscard]] bool framed() const;

    static constexpr int square_high = 8;

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override;

    void arrange(tal::Area inside) override;

    void paint(tal::Canvas& onto) const override;
};

struct PosterChosen : tal::Event {
    explicit PosterChosen(std::size_t which) : chosen(which) {}

    std::size_t chosen;
};

struct PostersPaged : tal::Event {
    explicit PostersPaged(std::size_t from) : first(from) {}

    std::size_t first;
};

class PosterForm : public tal::Form {
public:
    static constexpr std::size_t on_page = 4;

    PosterForm(std::string item, std::string source, std::string kept_as, bool cover = false);

    [[nodiscard]] const std::vector<Poster>& posters() const { return posters_; }

    [[nodiscard]] std::size_t chosen() const { return chosen_; }

    [[nodiscard]] std::size_t first() const { return first_; }

    void silent();

    void none();

    void offered(std::vector<Poster> posters);

    void pictured(std::size_t which, tal::Bytes picture);

    void refused(std::string why);

    void choose(std::size_t which);

private:
    class Thumb;

    void shown();

    std::string source_;
    bool cover_ = false;
    std::vector<Poster> posters_;
    std::vector<tal::Bytes> pictures_;
    std::size_t chosen_ = 0;
    std::size_t first_ = 0;
    tal::Label* hint_ = nullptr;
    tal::Label* note_ = nullptr;
    std::vector<tal::Image*> thumbs_;
    std::vector<tal::Label*> captions_;
    std::shared_ptr<tal::Action> keep_;
    std::shared_ptr<tal::Action> cancel_;
    tal::Hooks heard_;
};

struct FillAccepted : tal::Event {};

class FillForm : public tal::Form {
public:
    explicit FillForm(std::string item);

    [[nodiscard]] const std::vector<std::string>& lines() const { return lines_; }

    void silent();

    void none();

    void same();

    void offered(std::vector<std::string> lines);

private:
    tal::Column* rows_ = nullptr;
    tal::Label* note_ = nullptr;
    std::vector<std::string> lines_;
    std::shared_ptr<tal::Action> keep_;
    std::shared_ptr<tal::Action> cancel_;
    bool offered_ = false;
    tal::Hooks heard_;
};

}
