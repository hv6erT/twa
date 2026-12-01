#pragma once

#include <cstddef>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "tal/controls.hpp"

#include "sheet.hpp"

namespace twa {

struct Sieving {
    bool editable = false;
    bool changed = false;
    bool filled = false;
    bool differing = false;

    friend bool operator==(const Sieving&, const Sieving&) = default;
};

class PropertyFilter {
public:
    PropertyFilter() = default;

    explicit PropertyFilter(std::string text);

    [[nodiscard]] const std::string& text() const { return text_; }

    [[nodiscard]] bool empty() const { return terms_.empty(); }

    [[nodiscard]] bool admits(const std::vector<std::string_view>& context, const SheetRow& row) const;

    [[nodiscard]] std::vector<tal::Mark> found(std::string_view text) const;

private:
    struct Term {
        enum class Kind { word, excluded, keyed };

        Kind kind = Kind::word;
        std::wstring wanted;
        std::wstring key;
    };

    std::string text_;
    std::vector<Term> terms_;
};

struct SievedRow {
    SheetRow row;
    std::vector<tal::Mark> label_marks;
    std::vector<tal::Mark> value_marks;
    std::vector<tal::Mark> aside_marks;
};

struct SievedGroup {
    std::string title;
    std::vector<SievedRow> rows;
};

struct FoldedGroup {
    std::string title;
    std::size_t total = 0;
};

struct SievedSection {
    std::string id;
    std::string name;
    std::vector<SievedGroup> groups;
    std::vector<FoldedGroup> folded;
    std::size_t hits = 0;
    std::size_t total = 0;
};

struct SievedSheet {
    std::vector<SievedSection> sections;
    std::size_t shown = 0;
    std::size_t total = 0;
};

[[nodiscard]] SievedSheet sieved(const PropertySheet& sheet, const PropertyFilter& filter, const Sieving& how, const std::set<std::string>& changed);

}
