#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "tal/action.hpp"
#include "tal/clipboard.hpp"
#include "tal/controls.hpp"
#include "tal/fs.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"
#include "tal/views.hpp"

#include "card.hpp"
#include "report.hpp"
#include "view.hpp"

namespace twa {

class ReportCard : public Card {
public:
    enum class Outcome { none, copied, uncopied, saved, unsaved, asking };

    ReportCard(std::vector<Report> reports, std::vector<tal::fs::Entry> entries, tal::Port<tal::fs::Files> files, tal::Port<tal::Clipboard> clipboard);

    [[nodiscard]] std::string kind() const override { return "report"; }

    [[nodiscard]] std::string title() const override;

    [[nodiscard]] bool programmed() const override { return true; }

    [[nodiscard]] bool lasting() const override { return false; }

    [[nodiscard]] tal::json::Value saved() const override { return recorded(); }

    [[nodiscard]] std::shared_ptr<View> viewed() override;

    [[nodiscard]] const std::vector<Report>& reports() const { return reports_; }

    [[nodiscard]] bool json() const { return json_; }

    void json(bool on);

    [[nodiscard]] bool own() const { return own_; }

    void own(bool on);

    [[nodiscard]] const std::string& filter() const { return filter_; }

    void filter(std::string words);

    [[nodiscard]] const std::vector<ReportLine>& lines() const { return lines_; }

    [[nodiscard]] const std::set<std::size_t>& picked() const { return picked_; }

    void pick(std::size_t line);

    [[nodiscard]] std::string copied() const;

    void copy();

    [[nodiscard]] tal::Path destination() const;

    void save();

    void back();

    [[nodiscard]] Outcome outcome() const { return outcome_; }

    [[nodiscard]] std::size_t counted() const { return counted_; }

private:
    void shown();

    void settled(Outcome outcome);

    [[nodiscard]] tal::Task<void> copying(std::string text, std::size_t lines);

    [[nodiscard]] tal::Task<void> saving(tal::Path where, std::string text, bool over);

    std::vector<Report> reports_;
    std::vector<tal::fs::Entry> entries_;
    tal::Port<tal::fs::Files> files_;
    tal::Port<tal::Clipboard> clipboard_;
    bool json_ = false;
    bool own_ = false;
    std::string filter_;
    std::vector<ReportLine> lines_;
    std::set<std::size_t> picked_;
    Outcome outcome_ = Outcome::none;
    std::size_t counted_ = 0;
    tal::Scope works_;
};

class ReportView : public View {
public:
    explicit ReportView(std::shared_ptr<ReportCard> card);

    void focus_in() override;

    void filtering();

    [[nodiscard]] tal::Table& table() const { return *table_; }

    [[nodiscard]] tal::Field& field() const { return *field_; }

    [[nodiscard]] const tal::Label& hint() const { return *hint_; }

private:
    class Lines;

    [[nodiscard]] ReportCard& report() const;

    void shown();

    void keyed(tal::KeyEvent& what);

    std::shared_ptr<Lines> lines_;
    std::shared_ptr<tal::Action> form_;
    std::shared_ptr<tal::Action> names_;
    tal::Field* field_ = nullptr;
    tal::Table* table_ = nullptr;
    tal::Label* hint_ = nullptr;
    bool focusing_ = false;
    tal::Hooks hooks_;
};

}
