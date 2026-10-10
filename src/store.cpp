#include "talcite/bytes.hpp"
#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "twa/rewrite.hpp"
#include "twa/store.hpp"

#include <algorithm>
#include <exception>
#include <cstddef>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace twa {

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Value;

// A path with no parts or with an empty part is not a path. An empty part would be the key "",
// which JSON allows, but in the dotted listing it cannot be told from a mistake, so we reject it
// where it comes in, not where it hurts.
bool proper(Store::Road road) {
    if (road.empty()) return false;

    for (const std::string_view one : road)
        if (one.empty()) return false;

    return true;
}

// The path with its parts joined by dots, for messages.
std::string spelled(Store::Road road) {
    std::string made;

    for (const std::string_view one : road) {
        if (!made.empty()) made += '.';

        made.append(one);
    }

    return made;
}

// Walks down the path. Null means "absent", not "empty"; the caller has to tell them apart.
// `talcite::json::member` itself returns nullptr on a non-object, so the walk does not check types
// on the way.
const Value* walked(const Value& from, Store::Road road) {
    if (!proper(road)) return nullptr;

    const Value* here = &from;

    for (const std::string_view one : road) {
        here = talcite::json::member(*here, one);

        if (here == nullptr) return nullptr;
    }

    return here;
}

// Removes a key together with the branches that became empty because of it. Returns true when
// `here` itself became an empty object; the caller then knows that its own entry has nothing left
// to hold. Without this, reset("log", "level") would leave "log": {} in the file, and the key
// listing would show log as a setting, which it is not.
bool cleared(Value& here, Store::Road road, std::size_t which) {
    Value* found = talcite::json::member(here, road[which]);

    if (found == nullptr) return false;

    if (which + 1 == road.size()) talcite::json::erase(here, road[which]);
    else if (cleared(*found, road, which + 1)) talcite::json::erase(here, road[which]);
    else return false;

    return here.object()->empty();
}

// Walks the document depth first, collecting the dotted paths of the leaves. A branch is not a
// setting, so it is not collected; an empty object is, because otherwise it would vanish from the
// listing although it stands in the file.
void gathered(const Value& here, std::string road, std::vector<std::string>& into) {
    const talcite::json::Object* object = here.object();

    if (object == nullptr || object->empty()) {
        if (!road.empty()) into.push_back(std::move(road));

        return;
    }

    for (const talcite::json::Member& one : *object)
        gathered(one.value, road.empty() ? one.name : road + '.' + one.name, into);
}

// Overlays rather than replaces, and in depth, so a file with one key does not erase the rest of
// the branch the key stands in. An object over an object goes one level down; any other pair of
// shapes is won by what is in the file. A person writes the file, and an object where the program
// keeps a string must not break the startup. A key new to the document goes at the end of the
// object, so the order of the file stays: our value keeps it, and that is why
// `talcite::json::Object` is not a map.
void overlaid(Value& into, const Value& given) {
    for (const talcite::json::Member& one : *given.object()) {
        Value& ours = talcite::json::insert(into, one.name);

        if (ours.object() != nullptr && one.value.object() != nullptr) overlaid(ours, one.value);
        else ours = one.value;
    }
}

// Conversion from a JSON value to the type `get` asks for, and back. std::nullopt means "not this
// shape": for the upper layer it means giving way to the lower one, for the lower one a programmer's
// error. An integer from a real number is truncated; a vector of strings comes from an array of
// strings only, a vector of maps from an array of objects holding only strings. One foreign
// element spoils the whole, because half a list is not a list.
template <typename Wanted>
std::optional<Wanted> read(const Value& from);

// A JSON boolean.
template <>
std::optional<bool> read<bool>(const Value& from) {
    if (const bool* one = from.boolean(); one != nullptr) return *one;

    return std::nullopt;
}

// A JSON number within the range of int, truncated toward zero.
template <>
std::optional<int> read<int>(const Value& from) {
    // A number outside int is a wrong shape, not a number to truncate: casting it would be
    // undefined behavior, and a person writes the file, so 1e10 is enough to get there.
    constexpr double lowest = static_cast<double>(std::numeric_limits<int>::min());
    constexpr double beyond = static_cast<double>(std::numeric_limits<int>::max()) + 1.0;

    if (const std::optional<double> one = from.number(); one.has_value()) {
        if (!(*one >= lowest && *one < beyond)) return std::nullopt;

        return static_cast<int>(*one);
    }

    return std::nullopt;
}

// Any JSON number.
template <>
std::optional<double> read<double>(const Value& from) {
    return from.number();
}

// A JSON string.
template <>
std::optional<std::string> read<std::string>(const Value& from) {
    if (const std::string* one = from.string(); one != nullptr) return *one;

    return std::nullopt;
}

// A JSON array of strings only.
template <>
std::optional<std::vector<std::string>> read<std::vector<std::string>>(const Value& from) {
    const talcite::json::Array* array = from.array();

    if (array == nullptr) return std::nullopt;

    std::vector<std::string> made;

    for (const Value& one : *array) {
        const std::string* text = one.string();

        if (text == nullptr) return std::nullopt;

        made.push_back(*text);
    }

    return made;
}

// A JSON array of objects whose members are all strings.
template <>
std::optional<std::vector<std::map<std::string, std::string>>>
read<std::vector<std::map<std::string, std::string>>>(const Value& from) {
    const talcite::json::Array* array = from.array();

    if (array == nullptr) return std::nullopt;

    std::vector<std::map<std::string, std::string>> made;

    for (const Value& one : *array) {
        const talcite::json::Object* object = one.object();

        if (object == nullptr) return std::nullopt;

        std::map<std::string, std::string> row;

        for (const talcite::json::Member& each : *object) {
            const std::string* text = each.value.string();

            if (text == nullptr) return std::nullopt;

            row[each.name] = *text;
        }

        made.push_back(std::move(row));
    }

    return made;
}

// A boolean as a JSON value.
Value written(bool given) { return Value{given}; }

// An integer as a JSON number.
Value written(int given) { return Value{given}; }

// A real number as a JSON number.
Value written(double given) { return Value{given}; }

// A string as a JSON string.
Value written(const std::string& given) { return Value{given}; }

// A vector of strings as a JSON array of strings.
Value written(const std::vector<std::string>& given) {
    talcite::json::Array made;

    for (const std::string& one : given) made.emplace_back(one);

    return Value{std::move(made)};
}

// A vector of maps as a JSON array of objects, members in the map's (alphabetical) order.
Value written(const std::vector<std::map<std::string, std::string>>& given) {
    talcite::json::Array made;

    for (const std::map<std::string, std::string>& row : given) {
        talcite::json::Object object;

        for (const auto& [name, text] : row) object.push_back(talcite::json::Member{name, Value{text}});

        made.emplace_back(std::move(object));
    }

    return Value{std::move(made)};
}

}

// `Store` is the machinery under `Settings` and `Lang`: two JSON documents and one file. The lower
// one holds what the program brings with it, the upper one what a person added, and the two never
// merge. Only a read looks first into the upper one, then into the lower.
//
// Keeping the layers apart is not a convenience but the condition of one rule: the file holds only
// the deviations. If the layers were merged, there would be no telling whether 9418 in the
// document was put there by the program or by a person, and then a save would have to write
// everything, so a changed default in a new version of the program would never reach anyone who
// had saved their settings once. Hence `changed()`, and hence `reset()` as "remove the deviation",
// not "write the default".
//
// The lower layer has no file: it comes in as text through `lay()`, because it is compiled in
// (`Settings`) or read by the caller from a file shipped with the program (`Lang`). That is why
// there is one `Store::Disk`, and it targets only the user's layer.
//
// A path is a list of parts, not a dotted string: splitting a string would be guessing, since key
// names would then have a forbidden character nobody knew about. `Store::Road` is a view of the
// parts, not their owner; the caller keeps the array on its stack and we only walk it. Dots appear
// in two places, both meant for reading, not for feeding back: in `keys()` and in messages.
//
// The documents live in `Store`, the file in `Store::Disk`. Everything that touches the disk sits
// in that subobject, and nothing else sits there. The split is sharp on purpose: on one side the
// things that always succeed, on the other those that depend on the world and therefore throw.
//
// The documents are `talcite::json` values, and the bytes to and from disk go through a seam:
// `Store` receives a `codecs::Json` in its constructor and does not know who parses. Without a
// provider, `read`, `write` and `lay` throw `talcite::Unbound`, as `Nfo` does. The header knows no
// foreign library, because the program has none: the nlohmann adapter is linked by codecs.cpp,
// the only place where twa chooses it. Typed values are handled by out-of-line templates with
// explicit instantiations at the bottom of the file, so the list of types `get` and `set` know is
// here, in one place.
struct Store::Held {
    codecs::Json codec;
    Value plain{talcite::json::Object{}};
    Value mine{talcite::json::Object{}};
    Store::Disk disk;
    std::optional<talcite::Promise<void>> written;

    explicit Held(codecs::Json given) : codec(std::move(given)), disk(*this) {}
};

Store::Disk::Disk(Held& held) : held_(held) {}

// Points the store at another file. `Lang` does this when the language changes: the document
// stays, only the source of the next read changes. The content is not touched; `reset()` is
// there for clearing.
void Store::Disk::where(stdfs::path given) { where_ = std::move(given); }

// A read returns the value and changes nothing. The pool reads and decodes the file; the finished
// layer is applied only by `take`, called where the store is read. Swapping it in on the pool
// would be a race: `Lang::get` returns references into the store, and the loop might be painting
// with one in hand. So the caller does read().here().then(... take ...), as `Settings::read` and
// `Lang::read` do.
//
// It rejects when there is nothing to read or when the file cannot be made into a document. A
// missing file is not an answer: whoever wants to know whether the file exists asks
// `talcite::fs::kind` (as `Settings::read` does); whoever does not ask learns it loudly. A broken
// file rejects too: the caller must decide whether to tell the user, instead of getting a false
// that may be ignored, since "no file" and "a file to throw away" would then look the same.
//
// Content that is not an object is breakage, not content: a store without an object at the top has
// nothing to walk, and `overlaid` requires an object. A broken file gives `Refused` with
// the adapter's sentence, including the place of the error; a non-object file gives our sentence.
talcite::Promise<Value> Store::Disk::read() const {
    const stdfs::path where = where_;
    const codecs::Json codec = held_.codec;

    return talcite::fs::read(where).then([where, codec](talcite::Bytes given) {
        Value made = codec.decoded(given);

        if (made.object() == nullptr)
            throw std::runtime_error{"The file is not a JSON object: " + talcite::fs::to_string(where) + "."};

        return made;
    });
}

// The layer from the file is overlaid on the upper one; a caller who wants a clean start calls
// `reset()` first. Throws when the layer is not an object.
void Store::Disk::take(const Value& layer) {
    if (layer.object() == nullptr) throw std::invalid_argument{"Store::Disk::take: the layer is not an object"};

    overlaid(held_.mine, layer);
}

// The save goes through `Rewrite`, the same way as the editor's save: beside and rename, and in
// place only when the rename would break a second name of the file or change the owner; a symbolic
// link is followed to its target. The new file's permissions are narrowed to the owner before the
// first byte, because the settings hold keys to services, and neither the file beside nor the file
// under the right name may lie open to everyone even for a moment.
//
// The content is encoded at once, on the caller's thread: it is a snapshot of the layer at the
// moment of the call, and later changes go to the next save. The disk work (folder, file, rename)
// is done by the pool; an error comes as a rejection, and the file beside disappears.
//
// Only the user's layer goes to disk. There is no point in saving the lower one; it is in the
// program.
//
// Saves run one after another: each waits for the previous one, successful or not
// (`all_settled`), like the writes of a library description in `Panels::after_library_writes`.
// Two windows closed in quick succession would otherwise rename onto the same file at once; Linux
// tolerates that, but Windows refuses the second ("Cannot rename"), and an error about saving the
// settings would appear on screen. The order of saves is the order of calls, so the latest
// snapshot stays on disk.
//
// A refusal of the encoder (a string the adapter does not accept, an unbound encoder) is a
// rejection of the promise, not an exception from the call: a caller from a window waits for the
// promise and shows the saving trouble.
talcite::Promise<void> Store::Disk::write() const {
    talcite::Bytes made;

    try {
        made = held_.codec.encoded(held_.mine);
    } catch (...) {
        return talcite::Promise<void>{[why = std::current_exception()](auto, auto reject) { reject(why); }};
    }

    made.push_back(std::byte{'\n'});

    const Rewrite one{where_, Rewrite::Way::automatic, stdfs::perms::owner_read | stdfs::perms::owner_write};

    const stdfs::path folder = where_.parent_path();

    talcite::Promise<void> prior = held_.written.has_value()
                                       ? talcite::Promise<void>::all_settled(talcite::Promise<void>{*held_.written})
                                       : talcite::Promise<void>{[](auto resolve, auto) { resolve(); }};

    talcite::Promise<void> done = prior
                                      .then([folder] {
                                          return folder.empty()
                                                     ? talcite::Promise<void>{[](auto resolve, auto) { resolve(); }}
                                                     : talcite::fs::make_folder(folder);
                                      })
                                      .then([one] { return one.open(); })
                                      .then([one, made = std::move(made)] { return one.write(made); })
                                      .then([one] { return one.seal(); })
                                      .fail([one](const std::exception&) { one.drop(); });

    held_.written.emplace(done);

    return done;
}

// A store with empty layers whose user layer lives at `where`, encoded and decoded by `codec`.
Store::Store(stdfs::path where, codecs::Json codec)
    : kept_(std::make_unique<Held>(std::move(codec))) {
    kept_->disk.where(std::move(where));
}

Store::~Store() = default;

// The part of the store that touches the disk.
Store::Disk& Store::disk() { return kept_->disk; }

// The part of the store that touches the disk, read-only.
const Store::Disk& Store::disk() const { return kept_->disk; }

// Sets the lower layer. It is text, not a file, because the program supplies it: `Settings` from a
// compiled-in string, `Lang` from a shipped file it has read itself. Broken text is a programmer's
// mistake or a sign that the shipped file did not arrive, and either must hurt at once. It throws
// without touching the current layer, so a caller who wants to clear it first calls lay("{}")
// separately and knows what it does.
//
// Malformed text gives the adapter's `Refused`, text that is not an object gives
// std::invalid_argument; both are programmer's errors and both hurt at once.
void Store::lay(std::string_view given) {
    Value made = kept_->codec.decoded(talcite::bytes(given));

    if (made.object() == nullptr) throw std::invalid_argument{"A store holds an object."};

    kept_->plain = std::move(made);
}

// A typed read. The upper layer comes first, but only when what was asked for can be taken from
// it: a person writes the file, so a string may stand where a number belongs. Such an entry must
// not break the program at startup; it gives way to the lower value as if it were not there. This
// is silent, because the settings window, not the read, decides how serious the error is.
//
// A key missing from the lower layer is missing from the program. That is a programmer's mistake,
// not the user's, and it must hurt at once (std::out_of_range) rather than return zero and pretend
// all is well. The message names the key, so it can be added without guessing.
//
// A lower value of the wrong shape is a programmer's mistake too: std::invalid_argument with the
// path, not a silent zero.
template <typename Wanted>
Wanted Store::taken(Road road, Reach reach) const {
    if (reach == Reach::whole)
        if (const Value* one = walked(kept_->mine, road); one != nullptr)
            if (std::optional<Wanted> made = read<Wanted>(*one); made.has_value()) return *std::move(made);

    const Value* one = walked(kept_->plain, road);

    if (one == nullptr) throw std::out_of_range{"No such entry: " + spelled(road) + "."};

    std::optional<Wanted> made = read<Wanted>(*one);

    if (!made.has_value()) throw std::invalid_argument{"Wrong shape of the entry: " + spelled(road) + "."};

    return *std::move(made);
}

// The same, but without a copy. `Lang` reaches for strings every time a screen is built, and
// returning them by value would copy all the program's labels on every window opening. A value that
// is not a string counts as absent here, and in the lower layer as breakage, which throws.
const std::string& Store::text(Road road, Reach reach) const {
    if (reach == Reach::whole)
        if (const Value* one = walked(kept_->mine, road); one != nullptr && one->string() != nullptr)
            return *one->string();

    const Value* one = walked(kept_->plain, road);

    if (one == nullptr || one->string() == nullptr)
        throw std::out_of_range{"No such text: " + spelled(road) + "."};

    return *one->string();
}

// A write always goes to the upper layer; the lower one cannot be touched, and that is the point.
// Throws on an empty path or a path with an empty part.
template <typename Given>
void Store::keep(Road road, const Given& given) {
    if (!proper(road)) throw std::invalid_argument{"The path is empty or has an empty part."};

    Value* here = &kept_->mine;

    for (const std::string_view one : road) {
        // A value rather than a branch may stand on the way; then the new shape wins, because it
        // knows what it wants. Otherwise set("panel", "columns", ...) after someone put a number
        // under panel would have nowhere to go. The conversion to an object is here, explicitly;
        // `talcite::json::insert` does not do it itself, because in the library it would be
        // guessing.
        if (here->object() == nullptr) *here = Value{talcite::json::Object{}};

        here = &talcite::json::insert(*here, std::string{one});
    }

    *here = written(given);
}

// The path as a view rather than as separate parts, for callers that hold the path in data: a
// setting node gets it as a vector and does not know the number of parts when the code is
// written. These overloads use the same private internals as the versions with keys. This one
// removes the user's deviation at the path.
void Store::reset(Road road) { shed(road); }

// Whether either layer has an entry at the path.
bool Store::has(Road road) const { return known(road); }

// Whether the user's layer deviates at the path.
bool Store::changed(Road road) const { return stirred(road); }

// Removes the entry from the user's layer, with the branches left empty by it; an improper path
// does nothing.
void Store::shed(Road road) {
    if (!proper(road)) return;

    cleared(kept_->mine, road, 0);
}

// Drops all of the user's deviations.
void Store::reset() { kept_->mine = Value{talcite::json::Object{}}; }

// Whether either layer has an entry at the path.
bool Store::known(Road road) const {
    return walked(kept_->plain, road) != nullptr || walked(kept_->mine, road) != nullptr;
}

// Whether the user's layer has an entry at the path.
bool Store::stirred(Road road) const { return walked(kept_->mine, road) != nullptr; }

// All keys that stand in either layer, sorted, in depth, with dots. The listing is for showing to
// a person and for a dump, not for feeding back into `get`. Only leaves come back, because only
// they have a value: the branch panel is not a setting, while panel.columns is. An empty object
// counts as a leaf, so that it does not vanish without a trace.
//
// Foreign keys stay. A key the file has and the program does not know is most likely a setting of
// a newer version of twa, and erasing it is not our business.
std::vector<std::string> Store::keys() const {
    std::vector<std::string> made;

    gathered(kept_->plain, {}, made);
    gathered(kept_->mine, {}, made);

    std::sort(made.begin(), made.end());

    made.erase(std::unique(made.begin(), made.end()), made.end());

    return made;
}

template bool Store::taken<bool>(Road, Reach) const;
template int Store::taken<int>(Road, Reach) const;
template double Store::taken<double>(Road, Reach) const;
template std::string Store::taken<std::string>(Road, Reach) const;
template std::vector<std::string> Store::taken<std::vector<std::string>>(Road, Reach) const;
template std::vector<std::map<std::string, std::string>>
Store::taken<std::vector<std::map<std::string, std::string>>>(Road, Reach) const;

template void Store::keep<bool>(Road, const bool&);
template void Store::keep<int>(Road, const int&);
template void Store::keep<double>(Road, const double&);
template void Store::keep<std::string>(Road, const std::string&);
template void Store::keep<std::vector<std::string>>(Road, const std::vector<std::string>&);
template void Store::keep<std::vector<std::map<std::string, std::string>>>(
    Road, const std::vector<std::map<std::string, std::string>>&);

}
