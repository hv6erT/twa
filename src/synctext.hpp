#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "tal/fs.hpp"

#include "foldercomparison.hpp"
#include "sending.hpp"

namespace twa {

enum class FolderSide { here, there };

struct SideText {
    std::string when;
    std::string size;
    std::string part;
};

[[nodiscard]] std::string course_sign(const Difference& one);

[[nodiscard]] std::string_view course_part(const Difference& one);

[[nodiscard]] std::string place_text(const Difference& one);

[[nodiscard]] SideText side_text(const Difference& one, FolderSide side);

[[nodiscard]] std::string there_text(const Difference& one);

[[nodiscard]] std::string sum_text(const FolderComparison& one);

[[nodiscard]] std::string question_text(const SyncSum& sum, bool trashless);

[[nodiscard]] std::string unfit_text(Sending::There there);

[[nodiscard]] std::vector<std::string> directions_said();

[[nodiscard]] std::vector<std::string> likenesses_said();

[[nodiscard]] std::string course_said(Course one);

}
