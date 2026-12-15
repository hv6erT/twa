#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>

#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

namespace twa {

class MemoryPlaces {
public:
    MemoryPlaces(tal::Port<tal::fs::Files> files, tal::Path root);

    [[nodiscard]] tal::Task<std::string> evented(std::string wanted);

    [[nodiscard]] tal::Task<std::string> reserve_place(std::string own, std::string wanted);

    void claim(const std::string& place);

    void release(const std::string& place);

    void forget();

private:
    [[nodiscard]] tal::Task<void> list_folder(std::string folder);

    tal::Port<tal::fs::Files> files_;
    tal::Path root_;
    std::set<std::string> claimed_;
    std::map<std::string, std::set<std::string>> occupied_;
    std::map<std::string, std::vector<tal::fs::Entry>> listed_;
};

}
