#pragma once

#include <cstddef>
#include <filesystem>
#include <memory>

#include "talcite/clipboard.hpp"
#include "talcite/keybar.hpp"
#include "talcite/menubar.hpp"
#include "talcite/modals.hpp"
#include "talcite/windows.hpp"
#include "twa/draft.hpp"
#include "twa/screen.hpp"
#include "twa/finddialog.hpp"
#include "twa/settings.hpp"

namespace twa::ui {

class EditScreen : public Screen {
public:
    explicit EditScreen(const Settings& settings, talcite::Seam<talcite::Clipboard> clipboard = talcite::clipboard());

    ~EditScreen() override;

    void edit(std::filesystem::path where);

    void open();

    void save();

    void close();

    void leave() override;

    void search(FindDialog::Mode mode);

    void repeat();

    void jump();

    void open_help();

    void tune(const talcite::ui::Skin& worn) override;

    void next();

    void previous();

    void list();

    void move();

    void resize();

    void fullscreen();

    [[nodiscard]] bool full() const;

    [[nodiscard]] const std::shared_ptr<Draft>& draft() const;

    [[nodiscard]] const std::shared_ptr<Draft>& draft(std::size_t which) const;

    [[nodiscard]] std::size_t many() const;

    [[nodiscard]] const std::shared_ptr<talcite::ui::Windows>& windows() const;

    [[nodiscard]] const std::shared_ptr<talcite::ui::Menubar>& menubar() const;

    [[nodiscard]] const std::shared_ptr<talcite::ui::KeyBar>& keybar() const;

    [[nodiscard]] const std::shared_ptr<talcite::ui::Modals>& modals() const override;

    [[nodiscard]] const Settings& settings() const;

protected:
    [[nodiscard]] bool foresee(talcite::ui::KeyEvent& what) override;

    bool handle(talcite::ui::KeyEvent& what) override;

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
