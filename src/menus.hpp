#pragma once

#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <vector>

#include "talcite/menu.hpp"
#include "twa/order.hpp"
#include "twa/panels.hpp"
#include "batch.hpp"

namespace twa::ui {

[[nodiscard]] Sort settled(const Settings& settings);

struct Panels::Menus {
    static void penned(Panels& panels);

    static void labelled(Panels& one);

    static void governed(Panels& one);

    static void did(Panels& one, Act act);

    static void acted(Panels& one, Act act);

    static void taught(Panels& one, Act act, std::size_t said);

    static void stored(Panels& panels);

    static void sorting(Panels& panels, const std::shared_ptr<Panel>& panel);

    static void filtering(Panels& panels, const std::shared_ptr<Panel>& panel, const std::optional<Filter>& before = std::nullopt);

    static void selecting(Panels& panels, bool on);

    static void command_menu(talcite::ui::Menu& one, Panels& panels);

    static void options_menu(talcite::ui::Menu& one, Panels& panels);

    static void panel_menu(talcite::ui::Menu& one, Panels& panels, const std::shared_ptr<Panel>& panel);

    static void library_menu(talcite::ui::Menu& one, Panels& panels, const std::shared_ptr<Panel>& panel);

    static void file_menu(talcite::ui::Menu& one, Panels& panels);

    static void making(Panels& panels);

    static void making(Panels& panels, const std::filesystem::path& base, std::weak_ptr<TreeView> tree = {});

    static void erasing(Panels& panels);

    static void erasing(Panels& panels, const std::vector<const talcite::fs::Entry*>& targets, bool asking);

    static void erasing_binned(Panels& panels, const std::vector<const talcite::fs::Entry*>& targets);

    static void carrying(Panels& panels, Operation action);

    static void unpacking(Panels& panels, const Inside& in, const std::vector<const talcite::fs::Entry*>& targets, const std::filesystem::path& to);

    static void carrying(Panels& panels, Operation action, const std::vector<const talcite::fs::Entry*>& targets,
                         const std::filesystem::path& here, const std::filesystem::path& to);

    static void viewing(Panels& panels);

    static void editing(Panels& panels);
};

}
