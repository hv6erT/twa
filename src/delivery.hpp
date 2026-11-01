#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "twa/mailbox.hpp"
#include "twa/plan.hpp"
#include "batch.hpp"

namespace twa::ui {

class Panels::Delivery : public Panels::Job, public std::enable_shared_from_this<Panels::Delivery> {
public:
    Delivery(Panels& panels, mail::Post post, mail::Survey survey, std::vector<mail::Choice> choices,
             std::optional<mail::Listing> remote = {});

    void begin(std::shared_ptr<Meter> meter) override;

    void aborted() override;

    [[nodiscard]] const std::vector<std::filesystem::path>& entries() const override { return none_; }

    void withdrawn(const std::filesystem::path&) override {}

    void released() override {}

    [[nodiscard]] std::filesystem::path library() const override { return {}; }

    [[nodiscard]] std::string described() const override;

protected:
    virtual void arrived(const mail::Delivery& made) = 0;

    virtual void broken(const std::string& why) = 0;

    [[nodiscard]] const shelf::Tally& tally() const { return *tally_; }

    Panels& panels_;

private:
    mail::Post post_;
    mail::Survey survey_;
    std::vector<mail::Choice> choices_;
    std::optional<mail::Listing> remote_;
    std::string box_;
    std::shared_ptr<shelf::Tally> tally_ = std::make_shared<shelf::Tally>();
    std::vector<std::filesystem::path> none_;
};

}
