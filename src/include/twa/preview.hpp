#pragma once

#include <cstddef>
#include <filesystem>
#include <memory>
#include <string>

#include "talcite/bytes.hpp"
#include "talcite/feed.hpp"
#include "talcite/image.hpp"
#include "talcite/pixels.hpp"
#include "talcite/viewer.hpp"
#include "twa/slate.hpp"

namespace twa::ui {

class Preview : public Slate {
public:
    Preview();

    void show(std::filesystem::path where, talcite::Bytes what) override;

    void show(std::filesystem::path where, talcite::Feed feed, Head head);

    void show(std::filesystem::path where, talcite::Figure figure);

    [[nodiscard]] talcite::Format format() const;

    [[nodiscard]] const std::shared_ptr<talcite::ui::Viewer>& viewer() const { return viewer_; }

    [[nodiscard]] const std::shared_ptr<talcite::ui::Image>& image() const { return image_; }

    [[nodiscard]] bool focusable() const override;

private:
    explicit Preview(std::shared_ptr<talcite::ui::Viewer> viewer);

    [[nodiscard]] std::string foretold(const Head& head) const override;

    [[nodiscard]] std::string says(int wide) const override;

    void emptied() override;

    void entered() override;

    std::shared_ptr<talcite::ui::Viewer> viewer_;
    std::shared_ptr<talcite::ui::Image> image_;
};

}
