#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>

#include "talcite/frame.hpp"
#include "talcite/fs.hpp"
#include "talcite/promise.hpp"
#include "talcite/viewer.hpp"
#include "twa/panel.hpp"

namespace twa::ui {

class InfoView : public talcite::ui::Frame {
public:
    InfoView();

    ~InfoView() override;

    InfoView(const InfoView&) = delete;
    InfoView& operator=(const InfoView&) = delete;
    InfoView(InfoView&&) = delete;
    InfoView& operator=(InfoView&&) = delete;

    void look(const Pointed& what);

    void enter();

    [[nodiscard]] const std::string& text() const { return text_; }

    [[nodiscard]] const std::shared_ptr<talcite::ui::Viewer>& viewer() const { return viewer_; }

private:
    void told();

    std::shared_ptr<talcite::ui::Viewer> viewer_;
    Pointed pointed_;
    std::optional<talcite::fs::Volume> volume_;
    std::string owner_;
    std::string group_;
    std::string text_;
    std::optional<talcite::Promise<void>> volumed_;
    std::optional<talcite::Promise<void>> owned_;
    std::optional<talcite::Promise<void>> grouped_;
};

}
