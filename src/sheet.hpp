#pragma once

#include <cstddef>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "tal/fs.hpp"
#include "tal/meta.hpp"

#include "brainz.hpp"
#include "checks.hpp"
#include "item.hpp"
#include "prints.hpp"
#include "sources.hpp"

namespace twa {

enum class RowKind { read, text, flag, choice, number, date, action };

struct SheetChoice {
    std::string raw;
    std::string said;

    friend bool operator==(const SheetChoice&, const SheetChoice&) = default;
};

struct SheetRow {
    std::string key;
    std::string label;
    std::string value;
    std::string aside;
    RowKind kind = RowKind::read;
    std::string raw{};
    std::vector<SheetChoice> choices{};
    std::string locked{};
    std::vector<std::string> values{};
    bool own = false;
    int better = 0;
    bool loading = false;
    std::string hedge{};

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
    bool bad = false;
    std::string lead{};
    bool busy = false;
    bool good = false;

    friend bool operator==(const SheetChip&, const SheetChip&) = default;
};

struct SheetHead {
    std::string title;
    std::string line;
    std::vector<SheetChip> chips;
    std::string standing;
    bool loading = false;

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
    const std::vector<Telecast>* telecasts = nullptr;
    const std::set<int>* open_seasons = nullptr;
    std::string sign{};
    std::string twin{};
    std::string printed{};
    bool printable = false;
    const Print* print = nullptr;
    bool printing = false;
    const Checked* checked = nullptr;
    std::optional<int> checking{};
    const std::vector<Beside>* beside = nullptr;
    std::string compared{};
    bool others_open = false;
    bool album_whole = false;
    const Brainz* brainz = nullptr;
    std::string imdb_rating{};
    std::optional<bool> best{};
    const tal::fs::Binned* binned = nullptr;
};

[[nodiscard]] PropertySheet sheet_of(const SheetSource& source);

[[nodiscard]] PropertySheet sheet_of(const std::vector<SheetSource>& sources);

[[nodiscard]] PropertySheet frozen(PropertySheet sheet);

[[nodiscard]] const SheetRow* row_in(const PropertySheet& sheet, const std::string& key);

[[nodiscard]] std::string episode_key(int season, int number);

[[nodiscard]] std::string differing(const std::vector<std::string>& values);

[[nodiscard]] bool differs(const SheetRow& row);

}
