#include "recall.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>

#include "tal/bytes.hpp"
#include "tal/crypto.hpp"
#include "tal/json.hpp"
#include "tal/trouble.hpp"

// The memory of the lists of folders on shares (`ListingRecall`): what a folder held when it was
// read last, shown while the share wakes, one file of JSON for each folder in the cache of twa's
// settings.
namespace twa {

namespace {

constexpr std::int64_t recalled_version = 1;

// The letters of the kinds of entries, as the memory keeps them.
constexpr std::array<std::pair<tal::fs::Type, char>, 5> type_letters{
    std::pair{tal::fs::Type::file, 'f'}, std::pair{tal::fs::Type::folder, 'd'}, std::pair{tal::fs::Type::link, 'l'}, std::pair{tal::fs::Type::device, 'v'}, std::pair{tal::fs::Type::other, 'o'}};

// The letter of the kind `one`.
std::string type_letter(tal::fs::Type one) {
    for (const auto& [type, letter] : type_letters)
        if (type == one) return std::string(1, letter);

    return "o";
}

// The kind the letter `text` stands for; other for what is none.
tal::fs::Type lettered_type(std::string_view text) {
    for (const auto& [type, letter] : type_letters)
        if (text.size() == 1 && text.front() == letter) return type;

    return tal::fs::Type::other;
}

// Milliseconds since the epoch of `when`.
std::int64_t millis_of(std::chrono::system_clock::time_point when) { return std::chrono::duration_cast<std::chrono::milliseconds>(when.time_since_epoch()).count(); }

// The time `millis` milliseconds after the epoch.
std::chrono::system_clock::time_point time_of(std::int64_t millis) { return std::chrono::system_clock::time_point{std::chrono::duration_cast<std::chrono::system_clock::duration>(std::chrono::milliseconds{millis})}; }

// The attributes `one` as letters: h hidden, r read-only, s system, x executable.
std::string attribute_letters(const tal::fs::Attributes& one) {
    std::string made;

    if (one.hidden) made += 'h';

    if (one.readonly) made += 'r';

    if (one.system) made += 's';

    if (one.executable) made += 'x';

    return made;
}

// The attributes the letters `text` stand for (`attribute_letters`).
tal::fs::Attributes lettered_attributes(std::string_view text) {
    return tal::fs::Attributes{text.find('h') != std::string_view::npos, text.find('r') != std::string_view::npos, text.find('s') != std::string_view::npos,
                               text.find('x') != std::string_view::npos};
}

// The text under `name` in `one`, if it is text.
std::optional<std::string> text_under(const tal::json::Value& one, std::string_view name) {
    const tal::json::Value* found = one.find(name);

    return found != nullptr && found->kind() == tal::json::Kind::string ? std::optional<std::string>{found->string()} : std::nullopt;
}

// The whole number under `name` in `one`, if it is one.
std::optional<std::int64_t> number_under(const tal::json::Value& one, std::string_view name) {
    const tal::json::Value* found = one.find(name);

    return found != nullptr && found->kind() == tal::json::Kind::integer ? std::optional<std::int64_t>{found->integer()} : std::nullopt;
}

// The entry `one` as the memory keeps it: its name alone (the folder is the file's), its kind and
// where a link reaches, its target, size, times, attributes and rights.
tal::json::Value entry_saved(const tal::fs::Entry& one) {
    tal::json::Value made = tal::json::Value::object();

    made.put("n", std::string{one.where.name()});
    made.put("t", type_letter(one.type));

    if (one.type == tal::fs::Type::link) made.put("r", type_letter(one.reach));

    if (one.target) made.put("g", one.target->text());

    made.put("s", static_cast<std::int64_t>(one.size));
    made.put("m", millis_of(one.modified));

    if (one.created) made.put("c", millis_of(*one.created));

    if (const std::string letters = attribute_letters(one.attributes); !letters.empty()) made.put("a", letters);

    if (one.rights) made.put("p", static_cast<std::int64_t>(*one.rights));

    return made;
}

// The entry of `folder` that `record` keeps (`entry_saved`), or none for what is not one.
std::optional<tal::fs::Entry> entry_read(const tal::json::Value& record, const tal::Path& folder) {
    if (record.kind() != tal::json::Kind::object) return std::nullopt;

    const std::optional<std::string> name = text_under(record, "n");
    const std::optional<std::string> type = text_under(record, "t");
    const std::optional<std::int64_t> size = number_under(record, "s");
    const std::optional<std::int64_t> modified = number_under(record, "m");

    if (!name || name->empty() || !type || !size || *size < 0 || !modified) return std::nullopt;

    tal::fs::Entry made;

    made.where = folder / *name;
    made.type = lettered_type(*type);

    if (const std::optional<std::string> reach = text_under(record, "r")) made.reach = lettered_type(*reach);

    if (const std::optional<std::string> target = text_under(record, "g")) made.target = tal::Path::restored(*target);

    made.size = static_cast<std::uint64_t>(*size);
    made.modified = time_of(*modified);

    if (const std::optional<std::int64_t> created = number_under(record, "c")) made.created = time_of(*created);

    if (const std::optional<std::string> letters = text_under(record, "a")) made.attributes = lettered_attributes(*letters);

    if (const std::optional<std::int64_t> rights = number_under(record, "p"); rights && *rights >= 0 && *rights <= 0xFFFF) made.rights = static_cast<std::uint16_t>(*rights);

    return made;
}

}

// What `folder` held, `one`, as the memory keeps it: its version, the folder, when it was read,
// the name under the cursor and at most `recalled_entries_most` entries, in their order.
std::string recalled_written(const tal::Path& folder, const Recalled& one) {
    tal::json::Value made = tal::json::Value::object();
    tal::json::Value entries = tal::json::Value::array();

    for (std::size_t at = 0; at < one.entries.size() && at < recalled_entries_most; ++at) entries.push(entry_saved(one.entries[at]));

    made.put("version", recalled_version);
    made.put("folder", folder.text());
    made.put("taken", millis_of(one.taken));

    if (one.cursor) made.put("cursor", *one.cursor);

    made.put("entries", std::move(entries));

    return tal::json::written(made);
}

// What `text` keeps of `folder` (`recalled_written`), or none when it is broken, of another
// version or of another folder; an entry that is not one is left out.
std::optional<Recalled> recalled_read(std::string_view text, const tal::Path& folder) {
    tal::json::Value whole;

    try {
        whole = tal::json::parsed(text);
    } catch (const tal::Trouble&) {
        return std::nullopt;
    }

    if (whole.kind() != tal::json::Kind::object || number_under(whole, "version") != recalled_version || text_under(whole, "folder") != folder.text()) return std::nullopt;

    const std::optional<std::int64_t> taken = number_under(whole, "taken");
    const tal::json::Value* entries = whole.find("entries");

    if (!taken || entries == nullptr || entries->kind() != tal::json::Kind::array) return std::nullopt;

    Recalled made;

    made.taken = time_of(*taken);
    made.cursor = text_under(whole, "cursor");

    for (std::size_t at = 0; at < entries->size() && made.entries.size() < recalled_entries_most; ++at)
        if (std::optional<tal::fs::Entry> one = entry_read(entries->at(at), folder)) made.entries.push_back(std::move(*one));

    return made;
}

// The name of the file that keeps `folder`: the SHA-256 of its path, in hex, with ".json".
std::string recalled_name(const tal::Path& folder) {
    tal::crypto::Summing summing{tal::crypto::Sum::sha256};

    summing.feed(tal::bytes(folder.text()));

    const tal::Bytes sum = summing.done();
    constexpr std::string_view digits = "0123456789abcdef";
    std::string made;

    for (const std::byte one : sum) {
        made += digits[static_cast<std::size_t>(one) >> 4U];
        made += digits[static_cast<std::size_t>(one) & 0xFU];
    }

    return made + ".json";
}

// The memory kept from now on in the folder `place` of `files`; without it nothing is kept.
void ListingRecall::kept_in(tal::Port<tal::fs::Files> files, tal::Path place) {
    files_ = std::move(files);
    place_ = std::move(place);
}

// What the memory keeps of `folder`, read in the background; none when it keeps nothing of it or
// what it keeps cannot be read.
tal::Task<std::optional<Recalled>> ListingRecall::recalled(tal::Path folder) const {
    if (!place_) co_return std::nullopt;

    std::optional<tal::Bytes> read;

    try {
        tal::Task<std::optional<tal::Bytes>> reading = files_->read(*place_ / recalled_name(folder));

        read = co_await std::move(reading);
    } catch (const tal::Trouble&) {
    }

    if (!read) co_return std::nullopt;

    co_return recalled_read(std::string_view{reinterpret_cast<const char*>(read->data()), read->size()}, folder);
}

// Keeps `one` as what `folder` holds, written whole or not at all; then, past
// `recalled_folders_most` files, the ones written longest ago go. What fails is let be: the memory
// only spares a wait.
tal::Task<void> ListingRecall::remembered(tal::Path folder, Recalled one) const {
    if (!place_) co_return;

    try {
        tal::Task<void> making = files_->make(*place_);

        co_await std::move(making);
    } catch (const tal::Trouble&) {
    }

    try {
        tal::Task<void> writing = files_->write(*place_ / recalled_name(folder), tal::bytes(recalled_written(folder, one)), tal::fs::Writing{tal::fs::Conflict::replace, true});

        co_await std::move(writing);

        tal::Task<std::vector<tal::fs::Entry>> listing = files_->list(*place_);
        std::vector<tal::fs::Entry> kept = co_await std::move(listing);

        std::erase_if(kept, [](const tal::fs::Entry& entry) { return entry.type != tal::fs::Type::file || !entry.where.name().ends_with(".json"); });

        if (kept.size() <= recalled_folders_most) co_return;

        std::sort(kept.begin(), kept.end(), [](const tal::fs::Entry& first, const tal::fs::Entry& second) { return first.modified > second.modified; });

        for (std::size_t at = recalled_folders_most; at < kept.size(); ++at) {
            tal::Task<void> removing = files_->remove(kept[at].where);

            co_await std::move(removing);
        }
    } catch (const tal::Trouble&) {
    }
}

}
