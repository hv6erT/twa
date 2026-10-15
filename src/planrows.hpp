#pragma once

#include <cstddef>
#include <map>
#include <string>
#include <vector>

#include "talcite/diff.hpp"
#include "talcite/table.hpp"
#include "twa/lang.hpp"
#include "twa/plan.hpp"

#include "decisions.hpp"
#include "planlines.hpp"

namespace twa::ui {

struct Looks {
    const Decisions& decisions;
    const Lines& lines;
    const std::vector<Choice>& choices;
    const std::map<std::size_t, std::vector<talcite::ui::DiffRow>>& files;
    const std::map<std::string, shelf::Candidate>& details;
    bool matching = false;
};

[[nodiscard]] const char* branch(shelf::Cause cause);

[[nodiscard]] std::vector<talcite::ui::DiffRow> rowed(const shelf::Placement& one, shelf::Cause cause);

[[nodiscard]] talcite::ui::TableRow row_of(const Looks& looks, const Line& line);

[[nodiscard]] std::string about_of(const Looks& looks, const Line& line);

[[nodiscard]] std::string outcome_of(const Looks& looks, const Line& line);

class Recorded;

[[nodiscard]] talcite::ui::TableRow row_of(const Recorded& entry, const std::map<std::size_t, std::vector<talcite::ui::DiffRow>>& files,
                                          const Line& line);

[[nodiscard]] std::string hitched(const std::vector<shelf::Hitch>& all, const Lang& said);

[[nodiscard]] const char* doubt_key(shelf::Doubt one);

[[nodiscard]] const char* evidence_key(shelf::Evidence one);

[[nodiscard]] std::string entitled(const shelf::Candidate& one);

[[nodiscard]] std::string whence_of(const shelf::Candidate& one, const Lang& said);

[[nodiscard]] std::string extras(const shelf::Placement& one, const Lang& said);

[[nodiscard]] std::string video_of(const shelf::Placement& one);

[[nodiscard]] std::string landing(const shelf::Placement& one, const std::vector<talcite::ui::DiffRow>& files);

}
