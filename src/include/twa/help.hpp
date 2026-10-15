#pragma once

#include <memory>
#include <string>
#include <string_view>

#include "talcite/dialog.hpp"
#include "talcite/viewer.hpp"
#include "twa/hooked.hpp"
#include "twa/shortcuts.hpp"

namespace twa::ui {

[[nodiscard]] bool ideographic(char32_t one);

void wrapped(std::string& into, std::string_view line, int indent, int wide);

class Help : public Hooked<talcite::ui::Dialog> {
public:
    explicit Help(std::string_view section = {}, Shortcuts shortcuts = Shortcuts::built());

    [[nodiscard]] const std::shared_ptr<talcite::ui::Viewer>& viewer() const { return viewer_; }

private:
    void composed(int wide);

    Shortcuts shortcuts_;
    std::shared_ptr<talcite::ui::Viewer> viewer_;
    std::string section_;
    int wide_ = 0;
};

}
