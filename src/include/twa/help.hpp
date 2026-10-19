#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/dialog.hpp"
#include "talcite/viewer.hpp"
#include "twa/hooked.hpp"
#include "twa/store.hpp"

namespace twa::ui {

[[nodiscard]] bool ideographic(char32_t one);

void wrapped(std::string& into, std::string_view line, int indent, int wide);

[[nodiscard]] std::vector<std::string> chapters();

[[nodiscard]] std::string chapter_text(std::string_view chapter, int wide);

class Help : public Hooked<talcite::ui::Dialog> {
public:
    explicit Help(std::string_view chapter = {});

    Help(std::string_view chapter, const Store& settings);

    ~Help() override;

    [[nodiscard]] std::shared_ptr<talcite::ui::Viewer> viewer() const;

    [[nodiscard]] const std::string& shown() const;

    void show(std::string_view chapter);

    [[nodiscard]] std::vector<std::string> listed() const;

    [[nodiscard]] const std::string& found() const;

    void find(std::string text);

protected:
    bool handle(talcite::ui::KeyEvent& what) override;

private:
    struct Held;

    Help(std::string_view chapter, std::unique_ptr<Held> held);

    void composed(int wide);

    void marked();

    void hit();

    std::unique_ptr<Held> kept_;
};

}
