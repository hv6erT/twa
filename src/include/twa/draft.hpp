#pragma once

#include <filesystem>
#include <memory>
#include <string>

#include "talcite/bytes.hpp"
#include "talcite/clipboard.hpp"
#include "talcite/editor.hpp"
#include "twa/slate.hpp"

namespace twa::ui {

class Draft : public Slate {
public:
    explicit Draft(talcite::Seam<talcite::Clipboard> clipboard = talcite::clipboard());

    void show(std::filesystem::path where, talcite::Bytes what) override;

    [[nodiscard]] const std::shared_ptr<talcite::ui::Editor>& editor() const { return editor_; }

private:
    explicit Draft(std::shared_ptr<talcite::ui::Editor> editor);

    [[nodiscard]] std::string says(int wide) const override;

    void emptied() override;

    void entered() override;

    std::shared_ptr<talcite::ui::Editor> editor_;
};

}
