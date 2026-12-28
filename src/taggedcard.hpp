#pragma once

#include <string>
#include <utility>
#include <vector>

#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "following.hpp"
#include "operations.hpp"

namespace twa {

class TaggedCard : public Following {
public:
    [[nodiscard]] virtual const tal::Port<tal::fs::Files>& files() const = 0;

    [[nodiscard]] virtual std::string tagged_name() const = 0;

    [[nodiscard]] virtual bool showing(const tal::Path& file) const = 0;

    virtual void relook() = 0;
};

struct TaggingOutcome {
    bool begun = true;
    std::string trouble;
};

struct TaggingAsked : tal::Event {
    TaggingAsked(TaggedCard& from, std::vector<Operation::Trace> given) : card(from), steps(std::move(given)) {}

    TaggedCard& card;
    std::vector<Operation::Trace> steps;
    tal::Pending<TaggingOutcome> outcome;
};

}
