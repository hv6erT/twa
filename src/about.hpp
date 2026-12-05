#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tal/clipboard.hpp"
#include "tal/controls.hpp"
#include "tal/event.hpp"
#include "tal/image.hpp"
#include "tal/json.hpp"
#include "tal/layout.hpp"
#include "tal/model.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"
#include "tal/views.hpp"

#include "card.hpp"
#include "view.hpp"

namespace twa {

enum class Licence { twa, tal, pdfium, chromaprint, ffmpeg, skins };

struct AboutAsked : tal::Event {
    enum class What { licence, settings };

    explicit AboutAsked(Licence which) : what(What::licence), licence(which) {}

    explicit AboutAsked(tal::Path file) : what(What::settings), settings(std::move(file)) {}

    What what;
    Licence licence = Licence::twa;
    tal::Path settings;
};

[[nodiscard]] std::string_view licence_text(Licence which);

[[nodiscard]] std::string licence_named(Licence which);

[[nodiscard]] std::vector<Licence> licences_built(bool heard = false);

[[nodiscard]] bool hearing_built();

[[nodiscard]] std::string system_named();

// The address of the page of the project.
inline constexpr std::string_view project_site = "https://github.com/hv6erT/twa";

class AboutCard : public Card {
public:
    AboutCard(tal::Port<tal::Clipboard> clipboard, tal::Path settings);

    [[nodiscard]] std::string kind() const override { return "about"; }

    [[nodiscard]] std::string title() const override;

    [[nodiscard]] bool programmed() const override { return true; }

    [[nodiscard]] bool lasting() const override { return false; }

    [[nodiscard]] tal::json::Value saved() const override { return recorded(); }

    [[nodiscard]] std::shared_ptr<View> viewed() override;

    [[nodiscard]] const tal::Path& settings() const { return settings_; }

    [[nodiscard]] std::string copy_text() const;

    void ask_licence(Licence which);

    void ask_settings();

    void copy();

    [[nodiscard]] std::optional<bool> copied() const { return copied_; }

private:
    [[nodiscard]] tal::Task<void> copying(std::string text);

    tal::Port<tal::Clipboard> clipboard_;
    tal::Path settings_;
    std::optional<bool> copied_;
    tal::Scope works_;
};

class AboutView : public View {
public:
    explicit AboutView(std::shared_ptr<AboutCard> card);

    void focus_in() override;

    [[nodiscard]] tal::Table& places() const { return *places_; }

    [[nodiscard]] tal::Table& licences() const { return *licences_; }

    [[nodiscard]] tal::Button& copying() const { return *copying_; }

    [[nodiscard]] tal::Image& logo() const { return *logo_; }

    [[nodiscard]] tal::Image& icon() const { return *icon_; }

    static constexpr int sided = 90;

private:
    class Rows;

    class Sides;

    [[nodiscard]] AboutCard& about_card() const;

    void shown();

    [[nodiscard]] tal::Task<void> heard();

    void stepped(tal::KeyEvent& what, tal::Node& from);

    std::shared_ptr<Rows> place_rows_;
    std::shared_ptr<Rows> licence_rows_;
    std::vector<Licence> listed_;
    tal::Image* icon_ = nullptr;
    tal::Table* places_ = nullptr;
    tal::Table* licences_ = nullptr;
    tal::Button* copying_ = nullptr;
    std::shared_ptr<tal::Action> copy_;
    tal::Image* logo_ = nullptr;
    tal::Label* hint_ = nullptr;
    tal::Hooks hooks_;
    tal::Scope looks_;
};

class LicenceCard : public Card {
public:
    explicit LicenceCard(Licence which);

    [[nodiscard]] std::string kind() const override { return "licence"; }

    [[nodiscard]] std::string title() const override;

    [[nodiscard]] bool programmed() const override { return true; }

    [[nodiscard]] bool lasting() const override { return false; }

    [[nodiscard]] tal::json::Value saved() const override { return recorded(); }

    [[nodiscard]] std::shared_ptr<View> viewed() override;

    [[nodiscard]] Licence licence() const { return licence_; }

private:
    Licence licence_;
};

class LicenceView : public View {
public:
    explicit LicenceView(std::shared_ptr<LicenceCard> card);

    void focus_in() override;

    [[nodiscard]] tal::Table& table() const { return *table_; }

private:
    class Lines;

    tal::Table* table_ = nullptr;
};

}
