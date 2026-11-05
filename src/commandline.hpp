#pragma once

#include <filesystem>
#include <string>
#include <string_view>

#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/snapshot.hpp"
#include "talcite/span.hpp"
#include "twa/panels.hpp"

namespace twa::ui {

class CommandField : public talcite::ui::Field {
public:
    explicit CommandField(Panels& owner);

protected:
    bool handle(talcite::ui::KeyEvent& what) override;

private:
    Panels& owner_;
};

class CommandPrompt : public talcite::ui::Span {
public:
    explicit CommandPrompt(const Panels& owner);

    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size room) const override;

protected:
    void layout(talcite::ui::Size given) override;

private:
    [[nodiscard]] std::string said() const;

    const Panels& owner_;
    std::filesystem::path folder_;
    std::string homed_;
};

struct Panels::Commands {
    static bool typed(Panels& panels, const talcite::ui::KeyEvent& what);

    static bool steered(Panels& panels, const talcite::ui::KeyEvent& what);

    static void submitted(Panels& panels);

    static void recalled(Panels& panels, bool older);

    static void inserted(Panels& panels, const std::string& text);

    static void named(Panels& panels);

    static void pathed(Panels& panels);

    static void changed(Panels& panels, std::string_view where);

    static void ran(Panels& panels, const std::string& line);

    static void handed(Panels& panels, const std::string& line, const std::filesystem::path& where);
};

}
