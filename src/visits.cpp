#include "visits.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

namespace twa {

// The score of `one` at `now`: its score when it was last visited, halved for every `half` since;
// a time before that (a clock set back) takes nothing away.
double Visits::now_of(const Visit& one, Time now) {
    const double weeks = std::chrono::duration<double>(now - one.at) / std::chrono::duration<double>(half);

    return weeks <= 0 ? one.score : one.score * std::exp2(-weeks);
}

// A visit of `folder` at `now`: its score as it stands then, and one more. The folders past `most`
// with the lowest scores now are forgotten.
void Visits::visited(const tal::Path& folder, Time now) {
    const auto found = std::find_if(kept_.begin(), kept_.end(), [&folder](const Visit& one) { return one.folder.same(folder); });

    if (found != kept_.end()) {
        found->score = now_of(*found, now) + 1;
        found->at = now;
    } else {
        kept_.push_back(Visit{folder, 1, now});
    }

    if (kept_.size() <= most) return;

    std::stable_sort(kept_.begin(), kept_.end(), [now](const Visit& one, const Visit& other) { return now_of(one, now) > now_of(other, now); });
    kept_.resize(most);
}

// Forgets `folder`: it has no score until it is visited again.
void Visits::forget(const tal::Path& folder) {
    std::erase_if(kept_, [&folder](const Visit& one) { return one.folder.same(folder); });
}

// The score of `folder` at `now`, 0 for one never visited or forgotten.
double Visits::score(const tal::Path& folder, Time now) const {
    for (const Visit& one : kept_)
        if (one.folder.same(folder)) return now_of(one, now);

    return 0;
}

// The `many` folders with the highest scores at `now`, highest first (the one visited last first
// among equal ones), but those among `apart`.
std::vector<tal::Path> Visits::top(std::size_t many, Time now, const std::vector<tal::Path>& apart) const {
    std::vector<const Visit*> ordered;

    for (const Visit& one : kept_)
        if (std::none_of(apart.begin(), apart.end(), [&one](const tal::Path& other) { return other.same(one.folder); })) ordered.push_back(&one);

    std::stable_sort(ordered.begin(), ordered.end(), [now](const Visit* one, const Visit* other) {
        const double first = now_of(*one, now);
        const double second = now_of(*other, now);

        return first != second ? first > second : one->at > other->at;
    });

    std::vector<tal::Path> made;

    for (std::size_t at = 0; at < ordered.size() && at < many; ++at) made.push_back(ordered[at]->folder);

    return made;
}

// The visits as the settings keep them: for each folder its path, its score and the millisecond of
// its last visit, so that visits in one second keep their order.
tal::json::Value Visits::saved() const {
    tal::json::Value made = tal::json::Value::array();

    for (const Visit& one : kept_) {
        tal::json::Value kept = tal::json::Value::object();

        kept.put("path", std::string{one.folder.stored()});
        kept.put("score", one.score);
        kept.put("at_ms", static_cast<std::int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(one.at.time_since_epoch()).count()));
        made.push(std::move(kept));
    }

    return made;
}

// Takes the visits of `record` as `saved` writes them (the millisecond of the last visit; the second
// of it, as older settings have it), those it cannot read left out, `most` at most.
void Visits::read(const tal::json::Value& record) {
    kept_.clear();

    if (record.kind() != tal::json::Kind::array) return;

    for (std::size_t at = 0; at < record.size() && kept_.size() < most; ++at) {
        const tal::json::Value& one = record.at(at);

        if (one.kind() != tal::json::Kind::object) continue;

        const tal::json::Value* path = one.find("path");
        const tal::json::Value* score = one.find("score");
        const tal::json::Value* millisecond = one.find("at_ms");
        const tal::json::Value* second = one.find("at");
        const bool exact = millisecond != nullptr && millisecond->kind() == tal::json::Kind::integer;

        if (path == nullptr || path->kind() != tal::json::Kind::string || score == nullptr || (!exact && (second == nullptr || second->kind() != tal::json::Kind::integer))) continue;

        const double kept = score->kind() == tal::json::Kind::number ? score->number() : score->kind() == tal::json::Kind::integer ? static_cast<double>(score->integer()) : -1;

        if (!(kept > 0) || !std::isfinite(kept)) continue;

        const Time last = exact ? Time{std::chrono::milliseconds{millisecond->integer()}} : Time{std::chrono::seconds{second->integer()}};

        kept_.push_back(Visit{tal::Path::restored(path->string()), kept, last});
    }
}

}
