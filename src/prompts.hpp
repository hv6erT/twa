#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/field.hpp"
#include "talcite/fs.hpp"
#include "talcite/form.hpp"
#include "talcite/historyfield.hpp"
#include "talcite/event.hpp"
#include "talcite/node.hpp"
#include "talcite/span.hpp"
#include "talcite/tick.hpp"
#include "talcite/snapshot.hpp"
#include "twa/hooked.hpp"
#include "twa/order.hpp"

namespace twa::ui {

class Prompted : public talcite::ui::Node {
public:
    Prompted(std::shared_ptr<talcite::ui::Field> field, std::string word);

    [[nodiscard]] const std::string& word() const { return word_; }

    [[nodiscard]] bool prompting() const;

protected:
    void paint(talcite::Canvas& onto) const override;

private:
    std::shared_ptr<talcite::ui::Field> field_;
    std::string word_;
};

class BrowseEvent : public talcite::ui::Event {
public:
    explicit BrowseEvent(std::string typed) : typed_(std::move(typed)) {}

    [[nodiscard]] const std::string& typed() const { return typed_; }

private:
    std::string typed_;
};

class Prompt : public Hooked<talcite::ui::Form> {
public:
    Prompt(std::string title, const std::string& prompt, const std::string& given, bool browsing = false);

    [[nodiscard]] std::string value() const { return value_; }

    [[nodiscard]] bool changed() const { return changed_; }

    void hinted(const std::string& text);

    void browsed(const std::optional<std::string>& place);

    void cursor_at(std::size_t at);

private:
    std::shared_ptr<talcite::ui::Field> field_;
    std::shared_ptr<talcite::ui::Span> hint_;
    std::string value_;
    bool changed_ = false;
};

struct Unpacked {
    std::string to;
    bool apart = false;
};

class UnpackPrompt : public Hooked<talcite::ui::Form> {
public:
    UnpackPrompt(const std::string& archive, std::size_t files, const std::string& apart, const std::string& given, bool split);

    [[nodiscard]] const std::optional<Unpacked>& answer() const { return answer_; }

    void browsed(const std::optional<std::string>& place);

private:
    std::shared_ptr<talcite::ui::Field> field_;
    std::shared_ptr<talcite::ui::Tick> apart_;
    std::optional<Unpacked> answer_;
};

class Destination : public Hooked<talcite::ui::Form> {
public:
    Destination(std::string title, const std::string& prompt, const std::string& given,
                const std::vector<std::filesystem::path>& history, bool browsing = false);

    [[nodiscard]] std::string value() const { return value_; }

    [[nodiscard]] bool changed() const { return changed_; }

    void browsed(const std::optional<std::string>& place);

private:
    std::shared_ptr<talcite::ui::HistoryField> field_;
    std::string value_;
    bool changed_ = false;
};

class Pattern : public Hooked<talcite::ui::Form> {
public:
    Pattern(std::string title, const Filter& given);

    [[nodiscard]] Filter value() const { return value_; }

    [[nodiscard]] bool changed() const { return changed_; }

private:
    std::shared_ptr<talcite::ui::Field> field_;
    std::shared_ptr<talcite::ui::Tick> only_;
    std::shared_ptr<talcite::ui::Tick> exact_;
    Filter value_;
    bool changed_ = false;
};

class Stamp : public Hooked<talcite::ui::Form> {
public:
    Stamp(std::string title, const std::string& prompt, std::chrono::sys_seconds given);

    [[nodiscard]] const std::optional<std::chrono::sys_seconds>& value() const { return value_; }

private:
    std::shared_ptr<talcite::ui::Field> field_;
    std::shared_ptr<talcite::ui::Span> hint_;
    std::optional<std::chrono::sys_seconds> value_;
};

class Rights : public Hooked<talcite::ui::Form> {
public:
    Rights(std::string title, const std::string& prompt, std::filesystem::perms given);

    [[nodiscard]] const std::optional<std::filesystem::perms>& value() const { return value_; }

private:
    void octal();

    std::array<std::shared_ptr<talcite::ui::Tick>, 9> ticks_;
    std::shared_ptr<talcite::ui::Field> field_;
    std::shared_ptr<talcite::ui::Span> hint_;
    std::filesystem::perms given_ = std::filesystem::perms::none;
    std::optional<std::filesystem::perms> value_;
};

class Flags : public Hooked<talcite::ui::Form> {
public:
    Flags(std::string title, const std::string& prompt, talcite::fs::Attributes given);

    [[nodiscard]] const std::optional<talcite::fs::Attributes>& value() const { return value_; }

private:
    std::shared_ptr<talcite::ui::Tick> readonly_;
    std::shared_ptr<talcite::ui::Tick> hidden_;
    talcite::fs::Attributes given_;
    std::optional<talcite::fs::Attributes> value_;
};

class Unshown : public Hooked<talcite::ui::Form> {
public:
    Unshown(std::string title, std::size_t many);

    [[nodiscard]] std::optional<bool> answer() const { return answer_; }

    [[nodiscard]] bool never() const;

private:
    std::shared_ptr<talcite::ui::Tick> never_;
    std::optional<bool> answer_;
};

}
