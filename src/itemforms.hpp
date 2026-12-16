#pragma once

#include <cstddef>

#include "tal/document.hpp"
#include "tal/geometry.hpp"
#include "tal/image.hpp"
#include "tal/node.hpp"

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

    void set_loading(bool on);

    [[nodiscard]] bool loading() const { return loading_; }

    [[nodiscard]] bool spinning() const { return spin_ > 0; }

    static constexpr int square_high = 8;

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override;

    void arrange(tal::Area inside) override;

    void paint(tal::Canvas& onto) const override;

private:
    void start_spinner();

    void turn_spinner();

    bool loading_ = false;
    std::size_t spin_ = 0;
    tal::Timer spinner_;
};

}
