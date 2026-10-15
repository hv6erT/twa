#pragma once

#include <memory>
#include <string>
#include <vector>

#include "talcite/node.hpp"
#include "twa/hooked.hpp"
#include "twa/settings.hpp"

namespace twa::ui {

class Knob : public Hooked<talcite::ui::Node> {
public:
    virtual void apply(Settings& into) const = 0;

    virtual void revert(const Settings& from) = 0;

    [[nodiscard]] virtual std::string fallback() const { return {}; }
};

template <typename T>
class Setting : public Knob {
public:
    Setting(const Settings& from, std::string label, std::vector<std::string> road);

    ~Setting() override;

    void options(std::vector<std::string> given);

    void options(std::vector<std::string> given, std::vector<std::string> labels);

    void range(int least, int most);

    void concealed(bool on);

    void flagged(bool on);

    void aside(std::string text);

    [[nodiscard]] const std::string& label() const;

    [[nodiscard]] const std::vector<std::string>& road() const;

    [[nodiscard]] T value() const;

    void value(T given);

    [[nodiscard]] T plain() const;

    [[nodiscard]] bool differs() const;

    [[nodiscard]] std::string fallback() const override;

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
