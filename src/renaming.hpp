#pragma once

#include <array>
#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"

#include "facts.hpp"
#include "forms.hpp"
#include "operations.hpp"
#include "sending.hpp"

namespace twa {

enum class Casing { kept, lower, upper, first, words };

struct RenameRules {
    std::string mask = "[N][E]";
    std::string find{};
    std::string replacement{};
    bool pattern = false;
    bool cased = false;
    Casing name = Casing::kept;
    Casing extension = Casing::kept;
    std::string start = "1";
    std::string step = "1";
    std::string digits = "1";

    friend bool operator==(const RenameRules&, const RenameRules&) = default;
};

struct NewName {
    std::string name;
    std::string flaw{};
    bool changed = false;
    bool awaited = false;

    friend bool operator==(const NewName&, const NewName&) = default;
};

struct RenameKeys {
    std::optional<tal::Key> pattern{};
    std::optional<tal::Key> cased{};
    std::optional<tal::Key> rules{};
};

struct Renaming {
    tal::Port<tal::fs::Files> files{};
    std::vector<tal::fs::Entry> entries{};
    RenameRules rules{};
    bool ruled = false;
    RenameKeys keys{};
    std::vector<std::string> recent{};
    std::map<std::string, std::vector<std::string>> held{};
    bool reading = false;
    bool archived = false;
    std::vector<std::optional<Facts>> facts{};
    tal::Path under{};
};

struct RenamingChanged : tal::Event {};

struct RenamingGiven : tal::Event {
    RenamingGiven(Renaming given, std::vector<NewName> made) : renaming(std::move(given)), names(std::move(made)) {}

    Renaming renaming;
    std::vector<NewName> names;
};

[[nodiscard]] std::string rules_fault(const RenameRules& rules);

[[nodiscard]] std::string renaming_fault(const Renaming& one);

[[nodiscard]] std::set<Fact> facts_wanted(const RenameRules& rules);

[[nodiscard]] std::vector<NewName> new_names(const Renaming& one, bool windows = windows_names);

[[nodiscard]] bool renamable(const Renaming& one, const std::vector<NewName>& names);

[[nodiscard]] std::string renaming_summed(const Renaming& one, const std::vector<NewName>& names);

[[nodiscard]] std::vector<Outcome> renaming_outcomes(const std::vector<NewName>& names);

[[nodiscard]] std::vector<RenameStep> rename_steps(const Renaming& one, const std::vector<NewName>& names, bool windows = windows_names);

[[nodiscard]] bool passing_name(std::string_view name);

[[nodiscard]] std::string first_digits(std::size_t many);

[[nodiscard]] std::vector<std::string> casings_said(bool extension);

struct MaskField {
    std::string text;
    std::string said;
};

struct MaskGroup {
    std::string said;
    std::vector<MaskField> fields;
};

[[nodiscard]] std::vector<MaskField> mask_fields();

[[nodiscard]] std::vector<MaskGroup> mask_groups();

}
