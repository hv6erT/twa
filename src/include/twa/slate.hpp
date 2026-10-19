#pragma once

#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

#include "talcite/box.hpp"
#include "talcite/bytes.hpp"
#include "talcite/frame.hpp"
#include "talcite/node.hpp"
#include "talcite/span.hpp"
#include "talcite/timer.hpp"
#include "talcite/view.hpp"
#include "twa/hooked.hpp"

namespace twa::ui {

struct Head {
    talcite::Bytes bytes;
    std::size_t whole = 0;
};

class Slate : public Hooked<talcite::ui::Node> {
public:
    [[nodiscard]] const std::filesystem::path& where() const { return where_; }

    [[nodiscard]] const std::string& title() const { return title_; }

    void await(std::filesystem::path where, Head head = {});

    void announce(std::string title, Head head = {});

    virtual void show(std::filesystem::path where, talcite::Bytes what) = 0;

    [[nodiscard]] bool awaiting() const;

    void clear();

    void tip(std::string text);

    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size room) const override;

    [[nodiscard]] bool focusable() const override;

    void focus() override;

protected:
    explicit Slate(const std::shared_ptr<talcite::ui::Node>& inside);

    [[nodiscard]] const std::shared_ptr<talcite::ui::Span>& status() const { return status_; }

    void stands(std::filesystem::path given);

    void content(const std::shared_ptr<talcite::ui::Node>& inside);

    [[nodiscard]] talcite::ui::Node* content() const;

    [[nodiscard]] bool expects(const std::filesystem::path& where) const;

    [[nodiscard]] virtual std::string foretold(const Head& head) const;

    [[nodiscard]] const std::optional<std::string>& tipped() const { return tip_; }

    [[nodiscard]] virtual std::string says(int wide) const = 0;

    virtual void emptied() = 0;

    virtual void entered() = 0;

    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override;

private:
    void awaited(std::filesystem::path where, std::string title, Head head);

    void inscribed(std::string what);

    std::filesystem::path where_;
    std::string title_;
    std::shared_ptr<talcite::ui::Span> status_;
    std::shared_ptr<talcite::ui::Box> holder_;
    std::shared_ptr<talcite::ui::Frame> frame_;
    std::shared_ptr<talcite::ui::Node> inside_;
    std::optional<std::string> tip_;
    talcite::ui::Timer tipping_;
};

}
