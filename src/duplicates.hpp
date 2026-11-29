#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"
#include "tal/views.hpp"

#include "card.hpp"
#include "prints.hpp"
#include "view.hpp"

namespace twa {

struct Twins {
    std::uint64_t size = 0;
    std::vector<tal::Path> files{};

    friend bool operator==(const Twins&, const Twins&) = default;
};

[[nodiscard]] tal::Task<std::vector<Twins>> twins_in(tal::Port<tal::fs::Files> files, tal::Path root);

class DuplicatesCard : public Card {
public:
    DuplicatesCard(tal::Port<tal::fs::Files> files, tal::Path root);

    ~DuplicatesCard() override;

    [[nodiscard]] static std::shared_ptr<DuplicatesCard> restored(tal::Port<tal::fs::Files> files, const tal::json::Value& record);

    [[nodiscard]] std::string kind() const override { return "duplicates"; }

    [[nodiscard]] std::string title() const override;

    [[nodiscard]] bool programmed() const override { return false; }

    [[nodiscard]] tal::json::Value saved() const override;

    [[nodiscard]] std::shared_ptr<View> viewed() override;

    [[nodiscard]] const tal::Path& root() const { return root_; }

    [[nodiscard]] bool reading() const { return reading_; }

    [[nodiscard]] const std::vector<Twins>& found() const { return found_; }

    void relook();

private:
    [[nodiscard]] tal::Task<void> read(std::uint64_t generation);

    tal::Port<tal::fs::Files> files_;
    tal::Path root_;
    std::vector<Twins> found_;
    bool reading_ = false;
    std::uint64_t generation_ = 0;
    tal::Scope reads_;
};

class DuplicatesView : public View {
public:
    explicit DuplicatesView(std::shared_ptr<DuplicatesCard> card);

    void focus_in() override;

    [[nodiscard]] std::vector<std::string> lines() const;

private:
    class Lines;

    void shown();

    std::shared_ptr<Lines> lines_;
    tal::Table* table_ = nullptr;
    tal::Hooks hooks_;
};

}
