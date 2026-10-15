#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/dialog.hpp"
#include "twa/hooked.hpp"
#include "twa/lang.hpp"
#include "twa/settings.hpp"
#include "twa/stocks.hpp"

namespace twa::ui {

struct Offers {
    std::vector<std::string> skins{};
    std::vector<Spoken> languages{};
    std::vector<std::string> films{};
    std::vector<std::string> music{};
    std::vector<Stocked> stocked{};
    std::shared_ptr<const Restocks> restocks{};
};

class Preferences : public Hooked<talcite::ui::Dialog> {
public:
    Preferences(const Settings& settings, Offers offers);

    ~Preferences() override;

    [[nodiscard]] std::vector<std::string> sections() const;

    [[nodiscard]] const std::string& shown() const;

    void show(std::string_view section);

    [[nodiscard]] const std::string& found() const;

    void find(std::string text);

    void apply(Settings& into) const;

    void revert();

    [[nodiscard]] bool changed() const;

    [[nodiscard]] const std::optional<std::filesystem::path>& shelved() const;

    [[nodiscard]] const std::optional<std::string>& stocked() const;

    void skinned(std::vector<std::string> skins);

    void voiced(std::vector<Spoken> languages);

    void restated(const std::string& id, shelf::Stock stock);

protected:
    bool handle(talcite::ui::KeyEvent& what) override;

private:
    struct Held;

    void paged();

    void checked();

    void hinted();

    [[nodiscard]] bool readable();

    std::unique_ptr<Held> kept_;
};

}
