#pragma once

#include <filesystem>
#include <memory>
#include <optional>

#include "talcite/bytes.hpp"
#include "talcite/event.hpp"
#include "talcite/keybar.hpp"
#include "talcite/picture.hpp"
#include "talcite/promise.hpp"
#include "talcite/seam.hpp"
#include "talcite/modals.hpp"
#include "twa/hooked.hpp"
#include "twa/preview.hpp"
#include "twa/screen.hpp"
#include "twa/settings.hpp"

namespace twa::ui {

class ViewScreen : public Screen {
public:
    explicit ViewScreen(talcite::Seam<talcite::ImageProvider> images = {});

    void view(std::filesystem::path where, std::filesystem::path seen = {});

    [[nodiscard]] std::filesystem::path seen() const;

    void show(std::string title, talcite::Bytes what);

    void leave() override;

    void open_help();

    void settings(const Settings& given) { settings_ = &given; }

    [[nodiscard]] const Settings* settings() const { return settings_; }

    void tune(const talcite::ui::Skin& worn) override;

    [[nodiscard]] const std::shared_ptr<Preview>& preview() const { return preview_; }

    [[nodiscard]] const std::shared_ptr<talcite::ui::KeyBar>& keybar() const { return keybar_; }

    [[nodiscard]] const std::shared_ptr<talcite::ui::Modals>& modals() const override { return modals_; }

protected:
    bool handle(talcite::ui::KeyEvent& what) override;

    [[nodiscard]] bool foresee(talcite::ui::KeyEvent& what) override;

private:
    talcite::Seam<talcite::ImageProvider> images_;
    const Settings* settings_ = nullptr;
    std::optional<talcite::ui::Key> waiting_;
    std::shared_ptr<talcite::ui::Modals> modals_;
    std::shared_ptr<talcite::ui::KeyBar> keybar_;
    std::shared_ptr<Preview> preview_;
    Hooks keybar_hooks_;
    std::optional<talcite::Promise<void>> viewing_;
    std::filesystem::path seen_;
};

}
