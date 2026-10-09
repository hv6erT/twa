#pragma once

#include "talcite/form.hpp"
#include "talcite/picture.hpp"
#include "talcite/seam.hpp"

namespace twa::ui {

class About : public talcite::ui::Form {
public:
    explicit About(talcite::Seam<talcite::ImageProvider> images = {});
};

}
