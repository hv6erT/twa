#pragma once

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/column.hpp"
#include "talcite/field.hpp"
#include "talcite/list.hpp"
#include "talcite/listitem.hpp"
#include "talcite/node.hpp"
#include "talcite/snapshot.hpp"
#include "talcite/span.hpp"

namespace twa::ui {

class Upright final : public talcite::ui::Node {
public:
    Upright();

    [[nodiscard]] int capacity() const override;

    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size room) const override;

protected:
    void paint(talcite::Canvas& onto) const override;
};

class TopicRow final : public talcite::ui::ListItem {
public:
    explicit TopicRow(std::string text);

    void shown(bool on) {
        if (shown_ == on) return;

        shown_ = on;

        changed();
    }

protected:
    void paint(talcite::Canvas& onto) const override;

private:
    bool shown_ = false;
};

class Contents final : public talcite::ui::Column {
public:
    struct Topic {
        std::string key;
        std::string title;
        std::string group;
    };

    Contents(std::string prompt, const std::vector<std::string>& notes, std::vector<Topic> topics);

    [[nodiscard]] const std::shared_ptr<talcite::ui::Field>& find() const { return find_; }

    [[nodiscard]] const std::shared_ptr<talcite::ui::List>& list() const { return list_; }

    [[nodiscard]] std::optional<std::string> pointed() const;

    void show(const std::string& key);

    void only(std::optional<std::vector<std::string>> keys);

    [[nodiscard]] std::vector<std::string> listed() const;

    void note(const std::string& text);

private:
    struct Row {
        std::optional<std::string> key;
        std::shared_ptr<talcite::ui::ListItem> item;
        std::shared_ptr<TopicRow> topic;
    };

    void filled();

    std::vector<Topic> topics_;
    std::vector<Row> rows_;
    std::vector<Row> shown_rows_;
    std::optional<std::vector<std::string>> only_;
    std::string shown_;
    std::shared_ptr<talcite::ui::Field> find_;
    std::shared_ptr<talcite::ui::Span> note_;
    std::shared_ptr<talcite::ui::List> list_;
};

}
