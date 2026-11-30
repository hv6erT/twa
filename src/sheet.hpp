#pragma once

#include <string>
#include <vector>

#include "tal/fs.hpp"
#include "tal/meta.hpp"

#include "item.hpp"
#include "sources.hpp"

namespace twa {

enum class RowKind { read, text, flag };

struct SheetRow {
    std::string key;
    std::string label;
    std::string value;
    std::string aside;
    RowKind kind = RowKind::read;

    friend bool operator==(const SheetRow&, const SheetRow&) = default;
};

struct SheetGroup {
    std::string title;
    std::vector<SheetRow> rows;

    friend bool operator==(const SheetGroup&, const SheetGroup&) = default;
};

struct SheetSection {
    std::string id;
    std::string name;
    std::vector<SheetGroup> groups;

    friend bool operator==(const SheetSection&, const SheetSection&) = default;
};

struct SheetChip {
    std::string text;
    bool lit = false;

    friend bool operator==(const SheetChip&, const SheetChip&) = default;
};

struct SheetHead {
    std::string title;
    std::string line;
    std::vector<SheetChip> chips;
    std::string standing;

    friend bool operator==(const SheetHead&, const SheetHead&) = default;
};

struct PropertySheet {
    SheetHead head;
    std::vector<SheetSection> sections;

    friend bool operator==(const PropertySheet&, const PropertySheet&) = default;
};

struct SheetSource {
    tal::fs::Entry entry;
    const tal::meta::Description* described = nullptr;
    const Item* item = nullptr;
    std::vector<Identity> identities;
    std::string standing;
    bool placed = false;
};

[[nodiscard]] PropertySheet sheet_of(const SheetSource& source);

}
