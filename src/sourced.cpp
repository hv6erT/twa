#include "sourced.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <utility>

#include "talcite/json.hpp"
#include "twa/plan.hpp"

#include "den.hpp"
#include "journal.hpp"

// What the sources said about the works of a library, and when: `.twa/sourced.json`. A work is
// known by its ids in the sources ("tmdb:949", "imdb:tt0113277"), not by its path, so the record
// survives moving the film around, also outside twa, and one record carries all the ids the work
// had in the details. Tidying up reads it to tell what stays to fill in from what a source was
// asked about lately and could not give (`fresh`), and the execution writes it after the details
// came.
//
// A memory, not the truth: a missing or broken file is an empty memory, and then a source is asked
// again. Nothing here is undone with the history, since asking a source changes nothing on the
// disk.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

constexpr std::int64_t version = 1;

constexpr std::string_view file = "sourced.json";

// Whether two lists of ids share one.
bool shared(const std::vector<std::string>& one, const std::vector<std::string>& two) {
    return std::any_of(one.begin(), one.end(), [&two](const std::string& id) { return std::find(two.begin(), two.end(), id) != two.end(); });
}

// Adds the id once.
void added(std::vector<std::string>& into, const std::string& id) {
    if (!id.empty() && std::find(into.begin(), into.end(), id) == into.end()) into.push_back(id);
}

// The ids of a card as "kind:id", in the order of their kinds.
void carded(std::vector<std::string>& into, const Card& card) {
    if (const auto* ids = card.description.get<std::map<std::string, std::string>>(Trait::ids))
        for (const auto& [kind, id] : *ids) added(into, kind + ":" + id);
}

// One record read from the file; nothing for a record without ids.
std::optional<Sourced> sourced_from(const talcite::json::Value& one) {
    const talcite::json::Value* listed = talcite::json::member(one, "ids");

    if (listed == nullptr || listed->array() == nullptr) return std::nullopt;

    Sourced made;

    for (const talcite::json::Value& each : *listed->array())
        if (const std::string* id = each.string()) added(made.ids, *id);

    if (made.ids.empty()) return std::nullopt;

    if (const std::optional<std::int64_t> when = number_of(one, "checked"))
        made.checked = std::chrono::sys_seconds{std::chrono::seconds{*when}};

    return made;
}

// One record as written to the file.
talcite::json::Value value_of(const Sourced& one) {
    talcite::json::Array ids;

    for (const std::string& id : one.ids) ids.emplace_back(id);

    talcite::json::Object made{{"ids", talcite::json::Value{std::move(ids)}}};

    if (one.checked) made.push_back({"checked", talcite::json::Value{static_cast<std::int64_t>(one.checked->time_since_epoch().count())}});

    return talcite::json::Value{std::move(made)};
}

}

// The memory of the library at `root`, read directly (on the pool); an empty one when there is none
// to read.
Sourcing Sourcing::recalled(const stdfs::path& root, const codecs::Json& codec) {
    Sourcing made;

    const std::optional<talcite::json::Value> all = document(den_of(root) / stdfs::path{file}, codec, version);

    if (!all) return made;

    const talcite::json::Value* items = talcite::json::member(*all, "items");

    if (items == nullptr || items->array() == nullptr) return made;

    for (const talcite::json::Value& one : *items->array())
        if (std::optional<Sourced> read = sourced_from(one)) made.records_.push_back(std::move(*read));

    return made;
}

// The record of a work known by any of the ids, or null.
const Sourced* Sourcing::find(const std::vector<std::string>& ids) const {
    for (const Sourced& one : records_)
        if (shared(one.ids, ids)) return &one;

    return nullptr;
}

// Notes that a source gave the details of the work with the ids at `when`. The records the ids
// reach become one, with all their ids: the same work, learnt by another id meanwhile.
void Sourcing::checked(const std::vector<std::string>& ids, std::chrono::sys_seconds when) {
    if (ids.empty()) return;

    Sourced made;

    made.ids = ids;

    for (auto at = records_.begin(); at != records_.end();) {
        if (!shared(at->ids, made.ids)) {
            ++at;

            continue;
        }

        for (const std::string& id : at->ids) added(made.ids, id);

        at = records_.erase(at);
    }

    made.checked = when;

    records_.push_back(std::move(made));
}

// Writes the memory to `.twa/sourced.json`.
talcite::Promise<void> Sourcing::kept(const stdfs::path& root, const codecs::Json& codec) const {
    talcite::json::Array items;

    for (const Sourced& one : records_) items.push_back(value_of(one));

    return written_document(den_of(root) / stdfs::path{file},
                            talcite::json::Value{talcite::json::Object{{"version", talcite::json::Value{version}},
                                                                       {"items", talcite::json::Value{std::move(items)}}}},
                            codec);
}

// Whether a source said lately what it has about a work: it was asked, and less than `period` ago;
// a period of zero never goes stale by itself, so only asking on request asks again.
bool fresh(const Sourced* one, std::chrono::days period, std::chrono::sys_seconds now) {
    if (one == nullptr || !one->checked) return false;

    return period.count() == 0 || now - *one->checked < period;
}

// The ids an item of a plan is known by in the sources: the approval it follows, the candidate it
// follows with those merged into it, the ids its recognition read from the NFO, and the ids on the
// cards of both.
std::vector<std::string> keys_of(const Placement& one) {
    std::vector<std::string> made;

    if (one.approval && one.approval->way == Approval::Way::follows) {
        if (!one.approval->id.empty()) added(made, one.approval->source + ":" + one.approval->id);
        carded(made, one.approval->card);
    }

    if (one.chosen && *one.chosen < one.candidates.size()) {
        const Candidate& followed = one.candidates[*one.chosen].candidate;

        if (!followed.id.empty()) added(made, followed.source + ":" + followed.id);

        for (const std::string& also : followed.also) added(made, also);

        carded(made, followed.card);
    }

    if (one.recognition)
        for (const auto& [kind, id] : one.recognition->ids) added(made, kind + ":" + id);

    if (one.described) carded(made, *one.described);

    return made;
}

}
