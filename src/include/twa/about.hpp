#pragma once

#include <memory>

#include "talcite/form.hpp"
#include "talcite/picture.hpp"
#include "talcite/seam.hpp"
#include "twa/hooked.hpp"

namespace twa::ui {

class About : public Hooked<talcite::ui::Form> {
public:
    explicit About(talcite::Seam<talcite::ImageProvider> images = {});

    ~About() override;

private:
    struct Kept;

    std::unique_ptr<Kept> kept_;
};

}
