#pragma once

#include <exception>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/form.hpp"
#include "talcite/historyfield.hpp"
#include "talcite/message.hpp"
#include "talcite/modal.hpp"
#include "talcite/modals.hpp"
#include "talcite/tick.hpp"
#include "twa/hooked.hpp"
#include "twa/lang.hpp"
#include "twa/order.hpp"
#include "twa/plan.hpp"
#include "twa/sharelogin.hpp"

namespace twa::ui {

void spare(talcite::ui::Modal& one);

inline constexpr talcite::ui::MessageShape unboxed{talcite::ui::Border::twin, false, true};

[[nodiscard]] talcite::ui::Hook escapable(talcite::ui::Modal& one);

[[nodiscard]] talcite::ui::Hook helpful(talcite::ui::Modal& one, std::string section);

[[nodiscard]] talcite::ui::Modals* layered(talcite::ui::Node& one);

[[nodiscard]] std::string troubled(const std::exception& why, const Lang& said);

[[nodiscard]] std::string handshaken(talcite::net::TlsTrouble::Why why, const std::string& host, const Lang& said);

[[nodiscard]] std::string explained(const std::exception& why, const Lang& said);

[[nodiscard]] std::string credited(const std::vector<shelf::Origin>& from, const Lang& said);


[[nodiscard]] const char* confident(shelf::Confidence level);

[[nodiscard]] std::optional<shelf::Years> years_in(std::string_view text);

[[nodiscard]] std::shared_ptr<Hooked<talcite::ui::Message>> note(const std::string& title, const std::string& said,
                                                                const char* role);

std::shared_ptr<Hooked<talcite::ui::Message>> noted(talcite::ui::Modals& modals, const std::string& title,
                                                    const std::string& said, const char* role);

[[nodiscard]] std::shared_ptr<Hooked<talcite::ui::Message>> failure(const std::string& said);

std::shared_ptr<Hooked<talcite::ui::Message>> failed(talcite::ui::Modals& modals, const std::string& said);

[[nodiscard]] std::shared_ptr<talcite::ui::Button> buttoned(talcite::ui::Message& one, const char* key);

template <typename Window>
std::shared_ptr<talcite::ui::Button> buttoned_as(Window& one, const char* section, const char* key) {
    const Lang& said = Lang::instance();

    const std::shared_ptr<talcite::ui::Button> made = one.buttons().add(said.get(section, key, "text"));

    std::size_t at = 0;

    const std::string& letter = said.get(section, key, "key");

    if (!letter.empty()) made->keys().add(talcite::ui::Key{talcite::utf8::decode(letter, at)});

    return made;
}

struct Boxed {
    std::shared_ptr<Hooked<talcite::ui::Form>> form;
    std::shared_ptr<talcite::ui::Button> ok;
    std::shared_ptr<talcite::ui::Button> cancel;
};

struct Okayed {
    std::shared_ptr<talcite::ui::Button> ok;
    std::shared_ptr<talcite::ui::Button> cancel;
    Hooks heard;
};

[[nodiscard]] Okayed okayed(talcite::ui::Form& form, const Lang& said);

[[nodiscard]] Boxed boxed(const Lang& said, const std::string& title);

[[nodiscard]] std::shared_ptr<talcite::ui::Tick> ticked(const Lang& said, const char* section, const char* key,
                                                        bool on);

class Centered : public talcite::ui::Node {
protected:
    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override;
};

class Prompted : public talcite::ui::Node {
public:
    Prompted(std::shared_ptr<talcite::ui::Field> field, std::string word);

    [[nodiscard]] const std::string& word() const { return word_; }

    [[nodiscard]] bool prompting() const;

protected:
    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override;

private:
    std::shared_ptr<talcite::ui::Field> field_;
    std::string word_;
};

class Question : public Hooked<talcite::ui::Message> {
public:
    Question(std::string title, std::string said, bool alarming, const std::vector<const char*>& keys);

    [[nodiscard]] std::string value() const { return value_; }

    [[nodiscard]] bool changed() const { return changed_; }

private:
    std::string value_;
    bool changed_ = false;
};

class Prompt : public Hooked<talcite::ui::Form> {
public:
    Prompt(std::string title, const std::string& prompt, const std::string& given);

    [[nodiscard]] std::string value() const { return value_; }

    [[nodiscard]] bool changed() const { return changed_; }

    void hinted(const std::string& text);

private:
    std::shared_ptr<talcite::ui::Field> field_;
    std::string value_;
    bool changed_ = false;
};

class Destination : public Hooked<talcite::ui::Form> {
public:
    Destination(std::string title, const std::string& prompt, const std::string& given,
                const std::vector<std::filesystem::path>& history);

    [[nodiscard]] std::string value() const { return value_; }

    [[nodiscard]] bool changed() const { return changed_; }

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
