#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "talcite/diff.hpp"
#include "talcite/table.hpp"
#include "twa/lang.hpp"
#include "twa/plan.hpp"

namespace twa::ui {

struct EntryLine {
    std::size_t item = 0;
    std::optional<std::size_t> file{};

    friend bool operator==(const EntryLine&, const EntryLine&) = default;
};

[[nodiscard]] const char* branch(shelf::Cause cause);

[[nodiscard]] std::vector<talcite::ui::DiffRow> rowed(const shelf::Placement& one, shelf::Cause cause, bool written);

class Recorded;

[[nodiscard]] talcite::ui::TableRow row_of(const Recorded& entry, const std::map<std::size_t, std::vector<talcite::ui::DiffRow>>& files,
                                          const EntryLine& line);

[[nodiscard]] std::string hitched(const std::vector<shelf::Hitch>& all, const Lang& said);

[[nodiscard]] const char* doubt_key(shelf::Doubt one);

[[nodiscard]] const char* evidence_key(shelf::Evidence one);

[[nodiscard]] std::string grounds(const std::vector<shelf::Evidence>& evidence, const Lang& said);

[[nodiscard]] const char* sign_of(shelf::Verdict one);

[[nodiscard]] std::string entitled(const shelf::Candidate& one);

[[nodiscard]] std::string whence_of(const shelf::Candidate& one, const Lang& said);

[[nodiscard]] std::string extras(const shelf::Placement& one, const Lang& said);

[[nodiscard]] std::string video_of(const shelf::Placement& one);

[[nodiscard]] std::string landing(const shelf::Placement& one, const std::vector<talcite::ui::DiffRow>& files);

}
