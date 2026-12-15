#pragma once

#include <memory>
#include <set>
#include <string>
#include <vector>

#include "tal/clock.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "brainz.hpp"
#include "properties.hpp"
#include "screenpart.hpp"
#include "sources.hpp"

namespace twa {

class ReleaseLookups : public ScreenPart {
public:
    ReleaseLookups(Workspace& workspace, std::shared_ptr<Releases> releases, tal::Port<tal::Clock> clock = {});

    void look_up(PropertiesCard& card, std::shared_ptr<Source> source, bool again);

private:
    [[nodiscard]] std::vector<Brainz> assembled(const PropertiesCard& card, bool on, bool again, std::vector<std::string>& wanted) const;

    [[nodiscard]] tal::Task<void> fetch(std::shared_ptr<Source> source, std::vector<std::string> ids);

    std::shared_ptr<Releases> releases_;
    tal::Port<tal::Clock> clock_;
    std::set<std::string> fetching_;
    std::set<std::string> offline_;
};

}
