#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>

#include "talcite/clipboard.hpp"
#include "talcite/event.hpp"
#include "talcite/frame.hpp"
#include "talcite/modal.hpp"
#include "talcite/modals.hpp"
#include "talcite/promise.hpp"
#include "talcite/window.hpp"
#include "talcite/windows.hpp"
#include "twa/draft.hpp"
#include "twa/hooked.hpp"
#include "twa/rewrite.hpp"

namespace twa::ui {

class FlipEvent : public talcite::ui::Event {};

class ShutEvent : public talcite::ui::Event {};

class LostEvent : public talcite::ui::Event {};

class UnsavedEvent : public talcite::ui::Event {};

[[nodiscard]] bool held(const Draft& editor);

class Grip : public Hooked<talcite::ui::Modal> {
public:
    enum class How : std::uint8_t { move, resize };

    Grip(const std::shared_ptr<talcite::ui::Window>& window, How how);

protected:
    bool handle(talcite::ui::KeyEvent& what) override;

    bool handle(talcite::ui::ClickEvent& what) override;

private:
    std::weak_ptr<talcite::ui::Window> window_;
    How how_;
};

class FileWindow : public Hooked<talcite::ui::Window> {
public:
    FileWindow(std::shared_ptr<talcite::ui::Modals> modals, talcite::Seam<talcite::Clipboard> clipboard);

    [[nodiscard]] const std::shared_ptr<Draft>& draft() const { return draft_; }

    void read(std::filesystem::path where);

    void unread();

    void write(Rewrite::Way way);

    [[nodiscard]] bool gripped() const { return gripped_; }

    void gripped(bool given) {
        if (gripped_ == given) return;

        gripped_ = given;

        changed();
    }

protected:
    void layout(talcite::ui::Size given) override;

    void paint(talcite::Canvas& onto) const override;

    bool handle(talcite::ui::MouseEvent& what) override;

    bool handle(talcite::ui::ClickEvent& what) override;

    bool handle(talcite::ui::DoubleClickEvent& what) override;

private:
    enum class Icon : std::uint8_t { none, full, close };

    [[nodiscard]] Icon iconed(talcite::ui::Spot where) const;

    bool acted(Icon which);

    [[nodiscard]] std::weak_ptr<FileWindow> weak();

    std::weak_ptr<talcite::ui::Modals> modals_;
    std::shared_ptr<talcite::ui::Frame> frame_;
    std::shared_ptr<Draft> draft_;
    std::optional<talcite::Promise<void>> reading_;
    std::optional<talcite::Promise<void>> saving_;
    bool gripped_ = false;
};

class WindowIcons : public talcite::ui::Node {
public:
    explicit WindowIcons(std::shared_ptr<talcite::ui::Windows> windows);

    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size room) const override;

protected:
    void layout(talcite::ui::Size given) override;

    void paint(talcite::Canvas& onto) const override;

    bool handle(talcite::ui::ClickEvent& what) override;

    bool handle(talcite::ui::DoubleClickEvent& what) override;

private:
    [[nodiscard]] talcite::ui::Window* shown() const;

    bool acted(talcite::ui::Spot where, talcite::ui::Mouse button);

    std::shared_ptr<talcite::ui::Windows> windows_;
    bool on_ = false;
};

}
