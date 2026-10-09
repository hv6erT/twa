#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>

#include "talcite/box.hpp"
#include "talcite/column.hpp"
#include "talcite/frame.hpp"
#include "talcite/image.hpp"
#include "talcite/picture.hpp"
#include "talcite/promise.hpp"
#include "talcite/seam.hpp"
#include "talcite/span.hpp"
#include "talcite/viewer.hpp"
#include "twa/panel.hpp"
#include "twa/preview.hpp"

namespace twa::ui {

class QuickView : public talcite::ui::Frame {
public:
    explicit QuickView(talcite::Seam<talcite::ImageProvider> images = {});

    ~QuickView() override;

    QuickView(const QuickView&) = delete;
    QuickView& operator=(const QuickView&) = delete;
    QuickView(QuickView&&) = delete;
    QuickView& operator=(QuickView&&) = delete;

    void look(const Pointed& what);

    void enter();

    [[nodiscard]] const std::filesystem::path& where() const { return where_; }

    [[nodiscard]] bool carded() const;

    [[nodiscard]] bool blank() const;

    [[nodiscard]] const std::shared_ptr<Preview>& preview() const { return preview_; }

    [[nodiscard]] const std::shared_ptr<talcite::ui::Image>& poster() const { return poster_; }

    [[nodiscard]] const std::shared_ptr<talcite::ui::Viewer>& card() const { return card_; }

private:
    void hold(const std::shared_ptr<talcite::ui::Node>& inside);

    void emptied(std::string title, std::string said = {});

    void filed(const std::filesystem::path& where);

    void shelved(const shelf::Item& item);

    talcite::Seam<talcite::ImageProvider> images_;
    std::shared_ptr<talcite::ui::Box> holder_;
    std::shared_ptr<Preview> preview_;
    std::shared_ptr<talcite::ui::Column> sheet_;
    std::shared_ptr<talcite::ui::Image> poster_;
    std::shared_ptr<talcite::ui::Viewer> card_;
    std::shared_ptr<talcite::ui::Span> empty_;
    std::optional<talcite::Promise<void>> loading_;
    std::filesystem::path where_;
    std::string sheet_text_;
    bool postered_ = false;
};

}
