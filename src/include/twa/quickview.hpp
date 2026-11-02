#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

#include "talcite/box.hpp"
#include "talcite/event.hpp"
#include "talcite/frame.hpp"
#include "talcite/image.hpp"
#include "talcite/meta.hpp"
#include "talcite/picture.hpp"
#include "talcite/promise.hpp"
#include "talcite/seam.hpp"
#include "talcite/span.hpp"
#include "talcite/viewer.hpp"
#include "twa/codecs.hpp"
#include "twa/panel.hpp"
#include "twa/preview.hpp"
#include "twa/shelf.hpp"

namespace twa::ui {

class PosterPage;

class QuickView : public talcite::ui::Frame {
public:
    explicit QuickView(talcite::Seam<talcite::ImageProvider> images = {}, codecs::Readers readers = {});

    ~QuickView() override;

    QuickView(const QuickView&) = delete;
    QuickView& operator=(const QuickView&) = delete;
    QuickView(QuickView&&) = delete;
    QuickView& operator=(QuickView&&) = delete;

    void look(const Pointed& what);

    void enter();

    void tidied_by(std::string key);

    void reword();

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

    void shelved(const shelf::Item& item, const std::optional<shelf::Judgment>& judgment);

    void tracked(const std::filesystem::path& where, std::chrono::sys_seconds changed);

    void foldered(const std::filesystem::path& where, std::chrono::sys_seconds changed);

    enum class Showing : std::uint8_t { nothing, file, shelf, track, folder };

    void described();

    struct Contents {
        std::size_t files = 0;
        std::size_t folders = 0;
        std::size_t positions = 0;
        bool films = false;
    };

    talcite::Seam<talcite::ImageProvider> images_;
    codecs::Readers readers_;
    std::string tidy_;
    std::shared_ptr<talcite::ui::Box> holder_;
    std::shared_ptr<Preview> preview_;
    std::shared_ptr<talcite::ui::Image> poster_;
    std::shared_ptr<talcite::ui::Viewer> card_;
    std::shared_ptr<PosterPage> sheet_;
    std::shared_ptr<talcite::ui::Span> empty_;
    std::optional<talcite::Promise<void>> loading_;
    std::optional<talcite::Promise<void>> weighing_;
    std::optional<Contents> contents_;
    std::optional<std::uintmax_t> weight_;
    std::optional<talcite::meta::Description> told_;
    std::optional<shelf::Item> item_;
    std::optional<shelf::Judgment> judgment_;
    Showing showing_ = Showing::nothing;
    std::chrono::sys_seconds changed_{};
    std::filesystem::path where_;
    std::string sheet_text_;
    talcite::ui::Hook roomed_;
};

}
