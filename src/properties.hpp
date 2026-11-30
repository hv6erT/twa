#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/controls.hpp"
#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/image.hpp"
#include "tal/json.hpp"
#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/meta.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"
#include "tal/views.hpp"

#include "folder.hpp"
#include "following.hpp"
#include "info.hpp"
#include "sheet.hpp"
#include "sieve.hpp"
#include "view.hpp"

namespace twa {

struct ReturnAsked : tal::Event {
    explicit ReturnAsked(Card& from) : card(from) {}

    Card& card;
};

class PropertiesCard : public Following {
public:
    explicit PropertiesCard(tal::Port<tal::fs::Files> files, std::optional<tal::fs::Entry> entry = std::nullopt);

    ~PropertiesCard() override;

    [[nodiscard]] static std::shared_ptr<PropertiesCard> restored(tal::Port<tal::fs::Files> files, const tal::json::Value& record);

    [[nodiscard]] std::string kind() const override { return "properties"; }

    [[nodiscard]] std::string title() const override;

    [[nodiscard]] tal::json::Value saved() const override;

    [[nodiscard]] std::shared_ptr<View> viewed() override;

    [[nodiscard]] const std::optional<tal::fs::Entry>& entry() const { return entry_; }

    [[nodiscard]] const std::optional<tal::meta::Description>& described() const { return described_; }

    [[nodiscard]] const std::optional<Item>& item() const { return item_; }

    [[nodiscard]] bool reading() const { return reading_; }

    [[nodiscard]] const PropertySheet& sheet() const { return sheet_; }

    [[nodiscard]] SievedSheet sifted() const;

    [[nodiscard]] const PropertyFilter& filter() const { return filter_; }

    void filter(PropertyFilter one);

    [[nodiscard]] const Sieving& sieving() const { return sieving_; }

    void sieving(Sieving how);

    [[nodiscard]] bool pinned() const { return pinned_; }

    void pin(bool on);

    [[nodiscard]] const std::set<std::string>& changed() const { return changed_; }

    [[nodiscard]] const tal::Bytes& poster_picture() const { return poster_picture_; }

    [[nodiscard]] std::uint64_t pictured() const { return pictured_; }

    [[nodiscard]] std::vector<std::string> lines() const;

    void back();

protected:
    void shown(std::optional<tal::fs::Entry> entry) override;

private:
    void held(std::optional<tal::fs::Entry> entry);

    [[nodiscard]] tal::Task<void> looked(tal::Path where, std::uint64_t generation);

    [[nodiscard]] tal::Task<void> read(tal::fs::Entry entry, std::uint64_t generation);

    void sheeted();

    tal::Port<tal::fs::Files> files_;
    std::optional<tal::fs::Entry> entry_;
    std::optional<tal::meta::Description> described_;
    std::optional<Item> item_;
    bool reading_ = false;
    PropertySheet sheet_;
    PropertyFilter filter_;
    Sieving sieving_;
    bool pinned_ = false;
    std::set<std::string> changed_;
    tal::Bytes poster_picture_;
    std::uint64_t pictured_ = 0;
    std::uint64_t generation_ = 0;
    tal::Scope looks_;
};

class ChipFlow : public tal::Node {
public:
    ChipFlow();

    void set(const std::vector<SheetChip>& chips);

    [[nodiscard]] std::vector<std::string> texts() const;

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override;

    void arrange(tal::Area inside) override;

private:
    [[nodiscard]] std::vector<tal::Area> spread(int wide) const;

    std::vector<std::shared_ptr<tal::Node>> gone_;
};

class PropertiesView : public View {
public:
    explicit PropertiesView(std::shared_ptr<PropertiesCard> card);

    [[nodiscard]] PropertiesCard& properties() const;

    void focus_in() override;

    void filtering();

    [[nodiscard]] tal::Table& table() const;

    [[nodiscard]] tal::Table& sections() const;

    [[nodiscard]] tal::Field& field() const { return *field_; }

    [[nodiscard]] const std::vector<FilterSwitch*>& switches() const { return switches_; }

    [[nodiscard]] const ChipFlow& chips() const { return *chips_; }

    [[nodiscard]] const tal::Label& standing() const { return *standing_; }

    [[nodiscard]] std::size_t section() const { return section_; }

    [[nodiscard]] std::string count() const;

    [[nodiscard]] std::vector<std::string> head() const;

    [[nodiscard]] std::vector<std::string> lines() const;

private:
    class Rows;
    class Parts;

    void reshown();

    void standing_shown(const std::string& said);

    void switched(std::size_t which);

    void stepped(bool forward);

    void reached(std::size_t section, bool focusing);

    void keyed(tal::KeyEvent& what);

    [[nodiscard]] bool narrowed() const;

    std::shared_ptr<Rows> rows_;
    std::shared_ptr<Parts> parts_;
    tal::Table* table_ = nullptr;
    tal::Table* sections_ = nullptr;
    tal::Image* poster_ = nullptr;
    tal::Label* title_ = nullptr;
    tal::Label* line_ = nullptr;
    ChipFlow* chips_ = nullptr;
    tal::Label* standing_ = nullptr;
    tal::Column* head_ = nullptr;
    std::shared_ptr<tal::Node> standing_kept_;
    tal::Field* field_ = nullptr;
    tal::Label* count_ = nullptr;
    std::vector<FilterSwitch*> switches_;
    std::size_t section_ = 0;
    std::uint64_t pictured_ = 0;
    bool focusing_ = false;
    bool reshowing_ = false;
    tal::Hooks hooks_;
};
}
