#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <utility>

#include "talcite/bytes.hpp"
#include "talcite/event.hpp"
#include "talcite/legend.hpp"
#include "talcite/picture.hpp"
#include "talcite/promise.hpp"
#include "talcite/seam.hpp"
#include "talcite/modals.hpp"
#include "twa/preview.hpp"
#include "twa/screen.hpp"
#include "twa/shortcuts.hpp"

namespace twa::ui {

class ViewScreen : public Screen {
public:
    explicit ViewScreen(talcite::Seam<talcite::ImageProvider> images = {});

    void view(std::filesystem::path where);

    void show(std::string title, talcite::Bytes what);

    void leave() override;

    void open_help();

    void shortcuts(Shortcuts given) { shortcuts_ = std::move(given); }

    void tune(const talcite::ui::Skin& worn) override;

    [[nodiscard]] const std::shared_ptr<Preview>& preview() const { return preview_; }

    [[nodiscard]] const std::shared_ptr<talcite::ui::Legend>& legend() const { return legend_; }

    [[nodiscard]] const std::shared_ptr<talcite::ui::Modals>& modals() const override { return modals_; }

protected:
    bool handle(talcite::ui::KeyEvent& what) override;

private:
    talcite::Seam<talcite::ImageProvider> images_;
    Shortcuts shortcuts_ = Shortcuts::built();
    std::shared_ptr<talcite::ui::Modals> modals_;
    std::shared_ptr<talcite::ui::Legend> legend_;
    std::shared_ptr<Preview> preview_;
    std::optional<talcite::Promise<void>> viewing_;
};

}
