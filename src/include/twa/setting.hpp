#pragma once

#include <memory>
#include <string>
#include <vector>

#include "talcite/node.hpp"
#include "talcite/snapshot.hpp"
#include "twa/hooked.hpp"
#include "twa/settings.hpp"

namespace twa::ui {

inline constexpr int labels_wide = 22;
inline constexpr int controls_gap = 2;
inline constexpr int controls_wide = 24;
inline constexpr int numbers_wide = 8;
inline constexpr int settings_wide = 1 + labels_wide + controls_gap + controls_wide;

class Knob : public Hooked<talcite::ui::Node> {
public:
    virtual void apply(Settings& into) const = 0;

    virtual void revert(const Settings& from) = 0;

    [[nodiscard]] virtual std::string fallback() const { return {}; }

    [[nodiscard]] virtual std::string scope() const { return {}; }

    [[nodiscard]] virtual std::string hint() const { return {}; }

    virtual void lit(bool on) { (void)on; }
};

class Heading final : public Knob {
public:
    explicit Heading(std::string text);

    [[nodiscard]] const std::string& text() const { return text_; }

    void apply(Settings& into) const override;

    void revert(const Settings& from) override;

    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size room) const override;

    [[nodiscard]] int capacity() const override;

protected:
    void paint(talcite::Canvas& onto) const override;

private:
    std::string text_;
};

class Remark final : public Knob {
public:
    explicit Remark(std::string text);

    void shown(bool on);

    [[nodiscard]] bool shown() const { return shown_; }

    void apply(Settings& into) const override;

    void revert(const Settings& from) override;

    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size room) const override;

    [[nodiscard]] int capacity() const override;

protected:
    void layout(talcite::ui::Size given) override;

private:
    bool shown_ = false;
};

template <typename T>
class Setting : public Knob {
public:
    Setting(const Settings& from, std::string label, std::vector<std::string> road);

    ~Setting() override;

    void options(std::vector<std::string> given);

    void options(std::vector<std::string> given, std::vector<std::string> labels);

    void range(int least, int most);

    void unit(std::string key);

    void zero(std::string meaning);

    void concealed(bool on);

    void recordable(bool on);

    [[nodiscard]] bool recordable() const;

    void flagged(bool on);

    void aside(std::string text);

    [[nodiscard]] const std::string& label() const;

    [[nodiscard]] const std::vector<std::string>& road() const;

    [[nodiscard]] T value() const;

    void value(T given);

    [[nodiscard]] T plain() const;

    [[nodiscard]] bool differs() const;

    [[nodiscard]] std::string fallback() const override;

    [[nodiscard]] std::string scope() const override;

    void lit(bool on) override;

    void restore();

    void apply(Settings& into) const override;

    void revert(const Settings& from) override;

    void focus() override;

private:
    struct Held;

    void hinted();

    void noted();

    void stated();

    std::unique_ptr<Held> kept_;
};

}
