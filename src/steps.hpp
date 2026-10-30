#pragma once

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/promise.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/plan.hpp"

#include "journal.hpp"

namespace twa::shelf {

struct Context {
    History history;
    Entry entry;
    std::shared_ptr<Tally> tally;
    codecs::Xml codec;
    Layout layout = Layout::jellyfin;
};

class Cards {
public:
    Cards(const Plan& plan, const Placement& placement);

    [[nodiscard]] std::optional<std::vector<Card>> of(const std::filesystem::path& at) const;

private:
    std::optional<Card> card_;
    std::optional<std::map<std::filesystem::path, std::vector<Card>>> captions_;
};

[[nodiscard]] talcite::Promise<Outcome> performed(Context on, Step step, std::optional<std::vector<Card>> cards,
                                                  std::map<std::string, std::vector<Trait>> replaced = {});

[[nodiscard]] std::vector<Step> reversal(const History& history, const Entry& entry, const Step& done);

[[nodiscard]] std::optional<std::vector<std::filesystem::path>> clutter(const std::filesystem::path& root,
                                                                         const std::filesystem::path& folder);

}
