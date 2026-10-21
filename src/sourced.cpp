#include "sourced.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/digest.hpp"
#include "talcite/json.hpp"
#include "twa/nfo.hpp"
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
// It also keeps what twa itself wrote from the sources (`Learnt`): for every field of an NFO, the
// digests of the last few values that stood in the file as the source gave them, and of the posters
// twa put, with the address each came from. A series keeps its seasons and episodes in its own
// record, each under its scope (`scope_of`: "s1" for a season, "s1e5" for an episode), so that a
// field reads "s1e5/plot" and a season's poster address stands under "s1"; the work itself has the
// empty scope. A value whose digest is there is the source's and may give way to a newer one from
// it; any other value someone wrote, and it stays (`ours`). A few digests per field, not one, so
// that a value an undo brought back is still known as the source's. Comparing digests, not trusting
// marks in the NFO, makes it hold whoever edits the file and with whatever tool.
//
// A memory, not the truth: a missing or broken file is an empty memory, and then a source is asked
// again and every value counts as someone's, which only fills in and never replaces. Nothing here
// is undone with the history, since asking a source changes nothing on the disk.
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

    if (const talcite::json::Value* fields = talcite::json::member(one, "written"); fields != nullptr && fields->object() != nullptr)
        for (const talcite::json::Member& field : *fields->object())
            if (const talcite::json::Array* digests = field.value.array())
                for (const talcite::json::Value& each : *digests)
                    if (const std::string* digest = each.string()) added(made.written[field.name], *digest);

    if (const talcite::json::Value* posters = talcite::json::member(one, "posters"); posters != nullptr && posters->array() != nullptr)
        for (const talcite::json::Value& each : *posters->array())
            if (const std::string* digest = each.string()) added(made.posters, *digest);

    if (const talcite::json::Value* addresses = talcite::json::member(one, "addresses"); addresses != nullptr && addresses->object() != nullptr)
        for (const talcite::json::Member& each : *addresses->object())
            if (const std::string* address = each.value.string()) made.addresses[each.name] = *address;

    return made;
}

// The name a field of a scope is kept under: the trait's name, after the scope and a slash when
// there is one.
std::string field_of(std::string_view scope, Trait trait) {
    const std::string name{rule(trait).name};

    return scope.empty() ? name : std::string{scope} + "/" + name;
}

// Adds the digest as the newest of a list, which keeps the last `digests_kept`.
void kept_last(std::vector<std::string>& into, const std::string& digest) {
    if (digest.empty()) return;

    std::erase(into, digest);

    into.push_back(digest);

    if (into.size() > digests_kept) into.erase(into.begin(), into.end() - static_cast<std::ptrdiff_t>(digests_kept));
}

// What one record holds, laid into another: its ids, the later moment of asking, and its digests,
// those of `from` as the newer.
void merged(Sourced& into, const Sourced& from) {
    for (const std::string& id : from.ids) added(into.ids, id);

    if (from.checked && (!into.checked || *into.checked < *from.checked)) into.checked = from.checked;

    for (const auto& [field, digests] : from.written)
        for (const std::string& digest : digests) kept_last(into.written[field], digest);

    for (const std::string& digest : from.posters) kept_last(into.posters, digest);

    for (const auto& [scope, address] : from.addresses) into.addresses[scope] = address;
}

// The text a value is digested from: its kind and every part of it, apart from one another, so
// that different values never read the same.
std::string canonical(const Value& one) {
    constexpr char unit = '\x1f';
    constexpr char part = '\x1e';

    return std::visit(
        [](const auto& held) -> std::string {
            using Held = std::decay_t<decltype(held)>;

            std::string made;

            if constexpr (std::is_same_v<Held, std::string>) {
                made = "s" + held;
            } else if constexpr (std::is_same_v<Held, bool>) {
                made = held ? "b1" : "b0";
            } else if constexpr (std::is_same_v<Held, std::chrono::minutes>) {
                made = "m" + std::to_string(held.count());
            } else if constexpr (std::is_same_v<Held, std::chrono::year_month_day>) {
                made = "d" + std::to_string(static_cast<int>(held.year())) + "-" + std::to_string(static_cast<unsigned>(held.month())) + "-" +
                       std::to_string(static_cast<unsigned>(held.day()));
            } else if constexpr (std::is_same_v<Held, std::vector<std::string>>) {
                made = "l";

                for (const std::string& each : held) made += each + unit;
            } else if constexpr (std::is_same_v<Held, std::vector<Actor>>) {
                made = "a";

                for (const Actor& each : held) made += each.name + part + each.role + part + each.thumb + unit;
            } else {
                made = "i";

                for (const auto& [key, value] : held) made += key + part + value + unit;
            }

            return made;
        },
        one);
}

// The value of a trait in a description, or null.
const Value* value_in(const Description& told, Trait trait) {
    for (const auto& [each, value] : told.all())
        if (each == trait) return &value;

    return nullptr;
}

// One record as written to the file.
talcite::json::Value value_of(const Sourced& one) {
    talcite::json::Array ids;

    for (const std::string& id : one.ids) ids.emplace_back(id);

    talcite::json::Object made{{"ids", talcite::json::Value{std::move(ids)}}};

    if (one.checked) made.push_back({"checked", talcite::json::Value{static_cast<std::int64_t>(one.checked->time_since_epoch().count())}});

    if (!one.written.empty()) {
        talcite::json::Object fields;

        for (const auto& [field, digests] : one.written) {
            talcite::json::Array listed;

            for (const std::string& digest : digests) listed.emplace_back(digest);

            fields.push_back({field, talcite::json::Value{std::move(listed)}});
        }

        made.push_back({"written", talcite::json::Value{std::move(fields)}});
    }

    if (!one.posters.empty()) {
        talcite::json::Array listed;

        for (const std::string& digest : one.posters) listed.emplace_back(digest);

        made.push_back({"posters", talcite::json::Value{std::move(listed)}});
    }

    if (!one.addresses.empty()) {
        talcite::json::Object listed;

        for (const auto& [scope, address] : one.addresses) listed.push_back({scope, talcite::json::Value{address}});

        made.push_back({"addresses", talcite::json::Value{std::move(listed)}});
    }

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

// The record of the work with the ids, made when there is none. The records the ids reach become
// one, with all their ids and digests: the same work, learnt by another id meanwhile.
Sourced& Sourcing::record(const std::vector<std::string>& ids) {
    Sourced made;

    for (const std::string& id : ids) added(made.ids, id);

    for (auto at = records_.begin(); at != records_.end();) {
        if (!shared(at->ids, made.ids)) {
            ++at;

            continue;
        }

        Sourced older = std::move(*at);

        at = records_.erase(at);

        merged(older, made);

        made = std::move(older);
    }

    records_.push_back(std::move(made));

    return records_.back();
}

// Notes that a source gave the details of the work with the ids at `when`.
void Sourcing::checked(const std::vector<std::string>& ids, std::chrono::sys_seconds when) {
    if (ids.empty()) return;

    record(ids).checked = when;
}

// Notes what twa wrote of the work with the ids just now from a source: the digests of its fields,
// and of its posters with the addresses they came from, by scope.
void Sourcing::learnt(const std::vector<std::string>& ids, const Learnt& what) {
    if (ids.empty() || (what.fields.empty() && what.posters.empty())) return;

    Sourced& made = record(ids);

    for (const auto& [field, digest] : what.fields) kept_last(made.written[field], digest);

    for (const std::string& digest : what.posters) kept_last(made.posters, digest);

    for (const auto& [scope, address] : what.addresses)
        if (!address.empty()) made.addresses[scope] = address;
}

// The scope of a part of a work in its record: "s1" for a season, "s1e5" for an episode (by the
// season above it), empty for the work itself.
std::string scope_of(const Identity& one) {
    if (one.kind == Kind::season && one.number) return scope_of(one.number);

    if (one.kind == Kind::episode && one.number && one.parent && one.parent->number)
        return scope_of(one.parent->number) + "e" + std::to_string(*one.number);

    return {};
}

// The scope of a season, or of the work itself without one.
std::string scope_of(std::optional<int> season) { return season ? "s" + std::to_string(*season) : std::string{}; }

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

// The digest of a value, the same on every computer and in every run: SHA-256 of its canonical
// text, in hexadecimal.
std::string digest_of(const Value& one) { return digest_of(talcite::bytes(canonical(one))); }

// The digest of bytes, as the other.
std::string digest_of(const talcite::Bytes& one) {
    static constexpr std::string_view digits = "0123456789abcdef";

    std::string made;

    for (const std::byte each : talcite::summed(talcite::Sum::sha256, one)) {
        const auto value = static_cast<unsigned>(each);

        made += digits[value >> 4U];
        made += digits[value & 0x0FU];
    }

    return made;
}

namespace {

// The roots of an NFO (`nfo`) and of the same cards written into an NFO of their own the same way
// and read back, card by card: an episode's card is aimed at its root, so a file with several
// episodes is compared root by root. Both sides went through the same writing, so a value reads
// alike on both when it is the same. An NFO that cannot be read throws.
std::vector<std::pair<Description, Description>> compared(const talcite::Bytes& nfo, const std::vector<Card>& cards, Layout layout,
                                                          const codecs::Xml& codec) {
    Nfo there{codec};

    there.bytes(nfo);

    std::vector<std::pair<Description, Description>> made;

    for (const Card& card : cards) {
        Nfo shaped{codec};

        if (card.identity.kind == Kind::episode && card.identity.number) {
            there.aim(*card.identity.number);
            shaped.aim(*card.identity.number);
        }

        shaped.describe(card, layout);

        made.emplace_back(there.description(), shaped.description());
    }

    return made;
}

}

// Which fields of an NFO (`nfo`) stand as the source's cards say them, each under its scope
// (`field_of`) with the digest of its value as it reads from the file (`compared`). The ids are
// left out: they always merge. An NFO that cannot be read gives nothing.
std::map<std::string, std::string> sourced_in(const talcite::Bytes& nfo, const std::vector<Card>& cards, Layout layout,
                                              const codecs::Xml& codec) {
    std::map<std::string, std::string> made;

    try {
        const std::vector<std::pair<Description, Description>> roots = compared(nfo, cards, layout, codec);

        for (std::size_t at = 0; at < roots.size(); ++at) {
            const std::string scope = scope_of(cards[at].identity);
            const auto& [now, said] = roots[at];

            for (const auto& [trait, value] : said.all()) {
                if (trait == Trait::ids) continue;

                const Value* standing = value_in(now, trait);

                if (standing == nullptr) continue;

                if (const std::string digest = digest_of(*standing); digest == digest_of(value)) made.emplace(field_of(scope, trait), digest);
            }
        }
    } catch (const std::exception&) {
        made.clear();
    }

    return made;
}

// Whether the value of a field of a scope stands as twa once wrote it from a source: then a newer
// value from the source may take its place.
bool ours(const Sourced* one, std::string_view scope, Trait trait, const Value& value) {
    if (one == nullptr) return false;

    const auto found = one->written.find(field_of(scope, trait));

    if (found == one->written.end()) return false;

    return std::find(found->second.begin(), found->second.end(), digest_of(value)) != found->second.end();
}

// What the source's cards would change in an NFO now: whether they add what the file lacks (a
// field, an id of a kind it does not have, or a whole episode's root), and which fields they would
// replace, by scope: those that differ from the card and still stand as twa wrote them from the
// source (`ours`). A field someone else wrote stays, however it differs. Both sides go through the
// same writing first (`compared`). An NFO that cannot be read changes nothing.
Changed changed_in(const talcite::Bytes& nfo, const std::vector<Card>& cards, const Sourced* record, Layout layout, const codecs::Xml& codec) {
    using Ids = std::map<std::string, std::string>;

    Changed made;

    try {
        const std::vector<std::pair<Description, Description>> roots = compared(nfo, cards, layout, codec);

        for (std::size_t at = 0; at < roots.size(); ++at) {
            const std::string scope = scope_of(cards[at].identity);
            const auto& [now, said] = roots[at];

            for (const auto& [trait, value] : said.all()) {
                const Value* standing = value_in(now, trait);

                if (trait == Trait::ids) {
                    const Ids* had = standing != nullptr ? std::get_if<Ids>(standing) : nullptr;

                    for (const auto& [kind, id] : std::get<Ids>(value))
                        if (had == nullptr || !had->contains(kind)) made.adds = true;

                    continue;
                }

                if (standing == nullptr) made.adds = true;
                else if (digest_of(*standing) != digest_of(value) && ours(record, scope, trait, *standing)) made.replaced[scope].push_back(trait);
            }
        }
    } catch (const std::exception&) {
        return Changed{};
    }

    return made;
}

// Whether a poster is one twa once put from a source.
bool ours(const Sourced* one, const talcite::Bytes& poster) {
    return one != nullptr && std::find(one->posters.begin(), one->posters.end(), digest_of(poster)) != one->posters.end();
}

}
