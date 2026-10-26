#pragma once

#include <memory>
#include <string>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/message.hpp"
#include "talcite/modals.hpp"
#include "talcite/shape.hpp"
#include "twa/hooked.hpp"

namespace twa::ui {

inline constexpr talcite::ui::MessageShape unboxed{talcite::ui::Border::twin, false, true};

[[nodiscard]] std::shared_ptr<Hooked<talcite::ui::Message>> note(const std::string& title, const std::string& said,
                                                                const char* role);

std::shared_ptr<Hooked<talcite::ui::Message>> noted(talcite::ui::Modals& modals, const std::string& title,
                                                    const std::string& said, const char* role);

[[nodiscard]] std::shared_ptr<Hooked<talcite::ui::Message>> failure(const std::string& said);

std::shared_ptr<Hooked<talcite::ui::Message>> failed(talcite::ui::Modals& modals, const std::string& said);

class Question : public Hooked<talcite::ui::Message> {
public:
    Question(std::string title, std::string said, bool alarming, const std::vector<const char*>& keys);

    [[nodiscard]] std::string value() const { return value_; }

    [[nodiscard]] bool changed() const { return changed_; }

private:
    std::string value_;
    bool changed_ = false;
};

class Confirm : public Hooked<talcite::ui::Message> {
public:
    Confirm(std::string title, std::string said, const char* section, const char* key);

    [[nodiscard]] bool agreed() const { return agreed_; }

    void cautious();

private:
    std::shared_ptr<talcite::ui::Button> cancel_;
    bool agreed_ = false;
};

std::shared_ptr<Confirm> confirmed(talcite::ui::Modals& modals, std::string title, std::string said, const char* section,
                                   const char* key);

}
