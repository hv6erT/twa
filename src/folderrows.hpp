#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "tal/archive.hpp"
#include "tal/fs.hpp"
#include "tal/model.hpp"
#include "tal/path.hpp"

#include "boxed.hpp"
#include "filter.hpp"
#include "foldercomparison.hpp"
#include "folder.hpp"
#include "operations.hpp"
#include "shelving.hpp"

namespace twa {

[[nodiscard]] bool keep_folder_cards(const tal::fs::Entry& one);

[[nodiscard]] std::string compared(const tal::Path& one);

class FolderCard::Rows : public tal::Model {
public:
    struct Row {
        tal::fs::Entry entry;
        bool up = false;
        bool pending = false;
        bool aged = false;
        Boxed<tal::fs::Volume> volume{};
        Boxed<Place> place{};
        Boxed<tal::fs::Binned> binned{};
        Boxed<tal::archive::Member> member{};
        std::optional<std::optional<std::uint64_t>> weight{};
        std::string origin{};
        Boxed<Hit> hit{};
        Boxed<Outcome> outcome{};
        std::shared_ptr<const Difference> difference{};
    };

    void reset(std::vector<Row> made, Filter filter, Columns columns, bool bytes);

    void take_recognition(std::shared_ptr<const Recognition> one);

    void tell_all_changed();

    [[nodiscard]] std::string named(std::size_t row) const;

    void cut(std::set<std::string> paths);

    void set_carried(std::set<std::string> paths);

    void set_occupied(std::vector<Occupied> taken);

    [[nodiscard]] std::optional<Stage> occupied_at(std::size_t row) const;

    [[nodiscard]] bool occupies(const tal::Path& one) const;

    [[nodiscard]] bool encloses(const tal::Path& one) const;

    [[nodiscard]] bool restate(const tal::fs::Entry& one);

    void reweigh(std::size_t row, std::optional<std::optional<std::uint64_t>> weight);

    void recall(bool on) { recalled_ = on; }

    void pend(std::optional<std::size_t> at, tal::fs::Type type = tal::fs::Type::folder);

    static void add_gaps(std::vector<Row>& made, const Recognition& known, bool down);

    [[nodiscard]] const Row& at(std::size_t row) const;

    [[nodiscard]] std::size_t rows() const override;

    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override;

private:
    [[nodiscard]] tal::Entry entry_as_read(std::size_t row, std::size_t column) const;

    enum class Column { origin, hit, outcome, thrown, size, packed, modified, created, attributes, note };

    [[nodiscard]] static tal::Entry placed(const Place& one, std::size_t column);

    [[nodiscard]] tal::Entry differing(const Difference& one, std::size_t column) const;

    [[nodiscard]] Column column_at(std::size_t column) const;

    [[nodiscard]] tal::Entry shelved(const Row& one, std::size_t column) const;

    void mark_occupied();

    std::vector<Row> rows_;
    std::shared_ptr<const Recognition> recognition_;
    Columns columns_;
    bool bytes_ = false;
    std::set<std::string> cut_;
    std::set<std::string> carried_;
    std::vector<Occupied> occupied_;
    std::vector<std::optional<Stage>> occupied_rows_;
    Filter filter_;
    std::optional<std::size_t> pending_;
    bool recalled_ = false;
};

}
