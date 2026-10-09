#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "talcite/bytes.hpp"

#include "twa/handbook.hpp"
#include "twa/panels.hpp"

namespace twa::ui {

struct Panels::UserMenu {
    static void open(Panels& panels);

    static void offered(Panels& panels, const std::filesystem::path& where, const talcite::Bytes& bytes);

    static void run(Panels& panels, std::shared_ptr<const Handbook> book, const Handbook::Command& one);

    static void asked(Panels& panels, std::shared_ptr<const Handbook> book, const Handbook::Command& one,
                      std::vector<std::string> left, Answers answers);

    static void ran(Panels& panels, const Handbook::Command& one, const Answers& answers);
};

}
