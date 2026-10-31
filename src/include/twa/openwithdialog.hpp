#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/desktop.hpp"
#include "talcite/form.hpp"
#include "twa/hooked.hpp"

namespace twa::ui {

class OpenWithDialog : public Hooked<talcite::ui::Form> {
public:
    struct Answer {
        std::optional<talcite::Application> application;
        std::string program;
        bool system = false;
        bool always = false;
    };

    OpenWithDialog(const std::filesystem::path& file, std::vector<talcite::Application> applications, std::string note, bool system,
                   bool always = false);

    OpenWithDialog(const std::string& extension, std::vector<talcite::Application> applications);

    ~OpenWithDialog() override;

    [[nodiscard]] std::optional<Answer> answer() const;

    void begin();

    void browsed(const std::optional<std::string>& program);

private:
    struct Held;

    void laid(const std::string& subject, std::string note, bool system, const std::string& ticked, bool always, const char* button);

    std::unique_ptr<Held> kept_;
};

}
