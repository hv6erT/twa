#include "twa/recall.hpp"

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "talcite/base64.hpp"
#include "talcite/digest.hpp"
#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "talcite/executor.hpp"
#include "den.hpp"
#include "journal.hpp"
#include "probes.hpp"

// What a panel remembers of a library between visits, on this computer: the rows of every folder
// of the library it has read (`rows`, by the folder relative to the root) as the panel showed them,
// each with the stamp of its entry in the listing (its date and size), and the NFO files the shelf
// scan has read (`notes`, by their path relative to the root), each with its size, its date as the
// file system keeps it (`written`, in the ticks of `file_time_type`) and its bytes. A row whose
// entry has the same stamp gives its title at once, before the disk is read; a note whose file has
// the same size and date is not read again. It is a cache, kept beside the program's other
// caches and never on the library's disk: a visit writes nothing to a share, and two computers do
// not get in each other's way. A missing, damaged or foreign file is an empty memory.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

using JsonValue = talcite::json::Value;
using JsonMember = talcite::json::Member;
using JsonObject = talcite::json::Object;
using JsonArray = talcite::json::Array;

constexpr std::int64_t version = 1;

// The text of bytes as lowercase hexadecimal digits.
std::string hexed(const talcite::Bytes& bytes) {
    constexpr std::string_view digits = "0123456789abcdef";

    std::string made;

    for (const std::byte one : bytes) {
        const auto value = static_cast<unsigned>(one);

        made += digits[value >> 4U];
        made += digits[value & 0xfU];
    }

    return made;
}

// The kind named as in `nature`; nothing for an unknown name.
std::optional<Kind> kind_named(std::string_view named) {
    for (int at = 0; at <= static_cast<int>(Kind::cycle); ++at) {
        const auto one = static_cast<Kind>(at);

        if (nature(one).name == named) return one;
    }

    return std::nullopt;
}

// An identity as JSON: the kind and the title, then only what it has, its parent included.
JsonValue identity_value(const Identity& one) {
    JsonObject made{{"kind", JsonValue{std::string{nature(one.kind).name}}}, {"title", JsonValue{one.title}}};

    if (!one.by.empty()) made.push_back(JsonMember{"by", JsonValue{one.by}});

    if (one.years.from) made.push_back(JsonMember{"from", JsonValue{*one.years.from}});

    if (one.years.to) made.push_back(JsonMember{"to", JsonValue{*one.years.to}});

    if (one.number) made.push_back(JsonMember{"number", JsonValue{*one.number}});

    if (one.through) made.push_back(JsonMember{"through", JsonValue{*one.through}});

    if (one.disc) made.push_back(JsonMember{"disc", JsonValue{*one.disc}});

    if (one.parent != nullptr) made.push_back(JsonMember{"parent", identity_value(*one.parent)});

    return JsonValue{std::move(made)};
}

// An identity read back; nothing without a known kind or a title, or with a parent like that.
std::optional<Identity> identity_from(const JsonValue& one) {
    const std::string* kind = text_of(one, "kind");
    const std::string* title = text_of(one, "title");

    if (kind == nullptr || title == nullptr) return std::nullopt;

    const std::optional<Kind> known = kind_named(*kind);

    if (!known) return std::nullopt;

    Identity made;

    made.kind = *known;
    made.title = *title;

    if (const std::string* by = text_of(one, "by")) made.by = *by;

    if (const std::optional<std::int64_t> from = number_of(one, "from")) made.years.from = static_cast<int>(*from);

    if (const std::optional<std::int64_t> to = number_of(one, "to")) made.years.to = static_cast<int>(*to);

    if (const std::optional<std::int64_t> number = number_of(one, "number")) made.number = static_cast<int>(*number);

    if (const std::optional<std::int64_t> through = number_of(one, "through")) made.through = static_cast<int>(*through);

    if (const std::optional<std::int64_t> disc = number_of(one, "disc")) made.disc = static_cast<int>(*disc);

    if (const JsonValue* parent = talcite::json::member(one, "parent")) {
        std::optional<Identity> above = identity_from(*parent);

        if (!above) return std::nullopt;

        made.parent = std::make_shared<const Identity>(std::move(*above));
    }

    return made;
}

// A row read back; nothing when a part is missing.
std::optional<Recalled> row_from(const JsonValue& one) {
    const std::string* name = text_of(one, "name");
    const std::optional<std::int64_t> modified = number_of(one, "modified");
    const std::optional<std::int64_t> size = number_of(one, "size");
    const JsonValue* identity = talcite::json::member(one, "identity");

    if (name == nullptr || !modified || !size || *size < 0 || identity == nullptr) return std::nullopt;

    std::optional<Identity> who = identity_from(*identity);

    if (!who) return std::nullopt;

    return Recalled{*name, std::chrono::sys_seconds{std::chrono::seconds{*modified}}, static_cast<std::uintmax_t>(*size),
                    std::move(*who)};
}

// The memory as the bytes of its file.
talcite::Bytes encoded(const Recall& kept, const codecs::Json& codec) {
    JsonArray folders;

    for (const auto& [at, rows] : kept.rows) {
        JsonArray listed;

        for (const Recalled& one : rows)
            listed.push_back(JsonValue{JsonObject{{"name", JsonValue{one.name}},
                                                  {"modified", JsonValue{one.modified.time_since_epoch().count()}},
                                                  {"size", JsonValue{static_cast<std::int64_t>(one.size)}},
                                                  {"identity", identity_value(one.identity)}}});

        folders.push_back(JsonValue{JsonObject{{"at", JsonValue{spelled(at)}}, {"rows", JsonValue{std::move(listed)}}}});
    }

    JsonArray notes;

    for (const auto& [at, one] : kept.notes)
        notes.push_back(JsonValue{JsonObject{{"at", JsonValue{spelled(at)}},
                                             {"folder", JsonValue{spelled(one.folder)}},
                                             {"size", JsonValue{static_cast<std::int64_t>(one.size)}},
                                             {"written", JsonValue{one.written}},
                                             {"bytes", JsonValue{talcite::base64(one.bytes)}}}});

    talcite::Bytes made = codec.encoded(
        JsonValue{JsonObject{{"version", JsonValue{version}}, {"folders", JsonValue{std::move(folders)}}, {"notes", JsonValue{std::move(notes)}}}});

    made.push_back(std::byte{'\n'});

    return made;
}

}

// The file of the memory of the library with this root in the given folder: named after the root's
// SHA-256, so that any path makes a valid name of the same length. Empty without a folder, and
// without a digest provider, when there is no memory.
stdfs::path recall_file(const stdfs::path& folder, const stdfs::path& root) {
    if (folder.empty() || !talcite::summing()) return {};

    const std::string named = talcite::fs::to_string(root.lexically_normal());

    return folder / talcite::fs::from_string(hexed(talcite::summed(talcite::Sum::sha256, talcite::bytes(named))) + ".json");
}

// The memory read from its file, directly (on the pool); empty when the file is missing, damaged or
// of another version. A damaged row or note is left out, the rest stays.
Recall read_recall(const stdfs::path& file, const codecs::Json& codec) {
    Recall made;

    if (file.empty()) return made;

    const std::optional<JsonValue> read = document(file, codec, version);

    if (!read) return made;

    if (const JsonValue* folders = talcite::json::member(*read, "folders"); folders != nullptr && folders->array() != nullptr)
        for (const JsonValue& folder : *folders->array()) {
            const std::string* at = text_of(folder, "at");
            const JsonValue* rows = talcite::json::member(folder, "rows");

            if (at == nullptr || rows == nullptr || rows->array() == nullptr) continue;

            std::vector<Recalled> kept;

            for (const JsonValue& row : *rows->array())
                if (std::optional<Recalled> one = row_from(row)) kept.push_back(std::move(*one));

            made.rows[unspelled(*at)] = std::move(kept);
        }

    if (const JsonValue* notes = talcite::json::member(*read, "notes"); notes != nullptr && notes->array() != nullptr)
        for (const JsonValue& note : *notes->array()) {
            const std::string* at = text_of(note, "at");
            const std::string* folder = text_of(note, "folder");
            const std::optional<std::int64_t> size = number_of(note, "size");
            const std::optional<std::int64_t> written = number_of(note, "written");
            const std::string* bytes = text_of(note, "bytes");

            if (at == nullptr || folder == nullptr || !size || *size < 0 || !written || bytes == nullptr) continue;

            std::optional<talcite::Bytes> content = talcite::unbase64(*bytes);

            if (!content) continue;

            made.notes[unspelled(*at)] = Noted{unspelled(*folder), static_cast<std::uintmax_t>(*size), *written, std::move(*content)};
        }

    return made;
}

// Writes the memory into its file, beside it first and then over it (`put`), so that a reader never
// finds half of it. The memory is encoded on the pool, because the bytes of the NFOs make it large.
// Nothing without a file.
talcite::Promise<void> written_recall(stdfs::path file, std::shared_ptr<const Recall> kept, codecs::Json codec) {
    if (file.empty() || kept == nullptr) return talcite::ready();

    return talcite::run(talcite::cpu(), [kept = std::move(kept), codec = std::move(codec)] { return encoded(*kept, codec); })
        .then([file = std::move(file)](talcite::Bytes made) { return put(file, std::move(made)); });
}

// The note of the file at this path (relative to the root) when the file still has its size and
// date; null when there is none, or the file has changed since.
const Noted* noted_in(const Recall& kept, const stdfs::path& file, std::uintmax_t size, std::int64_t written) {
    const auto found = kept.notes.find(file);

    if (found == kept.notes.end() || found->second.size != size || found->second.written != written) return nullptr;

    return &found->second;
}

// The bytes of an NFO file: from the memory (`kept`) when it holds them for the size and date the
// file has now, otherwise from the disk; nothing when the file is not there. The size and date come
// with one question to the disk (and on Windows with the same one that says whether the file is
// there), so a file the memory knows costs no reading.
std::optional<talcite::Bytes> recalled_bytes(const stdfs::path& file, const stdfs::path& root, const Recall* kept) {
    std::error_code why;

    const stdfs::directory_entry entry{file, why};

    if (why || !entry.is_regular_file(why)) return std::nullopt;

    if (kept != nullptr)
        if (const stdfs::path relative = relative_to(root, file); !relative.empty()) {
            const std::uintmax_t size = entry.file_size(why);
            const stdfs::file_time_type written = entry.last_write_time(why);

            if (!why)
                if (const Noted* had = noted_in(*kept, relative, size, static_cast<std::int64_t>(written.time_since_epoch().count())))
                    return had->bytes;
        }

    return slurped(file);
}

}
