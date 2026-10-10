#include "twa/box.hpp"

#include <algorithm>
#include <array>
#include <exception>
#include <utility>

#include "talcite/fs.hpp"
#include "talcite/random.hpp"
#include "twa/friend.hpp"
#include "twa/invitation.hpp"
#include "twa/wire.hpp"

#include "keeping.hpp"

// A mailbox shared with a friend, the core without the network. A mailbox over the network has one
// end with us and the other with the friend; each side remembers its own end and its own direction,
// so my outgoing mailbox is the friend's incoming one (`mirrored`). The mailbox id is shared, so
// both sides speak of the same mailbox.
//
// Course: proposed by us and waiting for consent (`offered`), proposed to us and without our end yet
// (`proposed`), or agreed on both sides (`agreed`). Besides that, a note from the friend that there
// is something new (`news`), and the last trouble.
//
// Writing is always done by the side the files flow to. What comes in waits in a staging folder at
// our end (.twa/boxes/<id>), and the ordinary mailbox delivery puts it into the mailbox, with that
// staging folder as the other end (`mailbox_of`), moving instead of copying, with history and undo.
namespace twa::share {

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Array;
using talcite::json::Member;
using talcite::json::Object;
using talcite::json::Value;

constexpr std::int64_t version = 1;

constexpr std::size_t longest_name = 200;

constexpr std::array<std::pair<Course, std::string_view>, 3> courses{
    {{Course::offered, "offered"}, {Course::proposed, "proposed"}, {Course::agreed, "agreed"}}};

// The enum value whose name in `table` is `said`, or nothing.
template <typename Enum, std::size_t Much>
std::optional<Enum> parsed(const std::array<std::pair<Enum, std::string_view>, Much>& table, std::string_view said) {
    for (const auto& [one, name] : table)
        if (name == said) return one;

    return std::nullopt;
}

// The string held by a JSON value, or empty when it is missing or not a string.
std::string text_of(const Value* one) { return one != nullptr && one->string() != nullptr ? *one->string() : std::string{}; }

// The boolean held by a JSON value; false when it is missing or not a boolean.
bool flag_of(const Value* one) { return one != nullptr && one->boolean() != nullptr && *one->boolean(); }

}

// The name of a course as it is stored and sent.
std::string_view named(Course one) {
    for (const auto& [each, name] : courses)
        if (each == one) return name;

    return "offered";
}

// The direction of the friend's end for the direction of ours: outgoing and incoming swap, two-way
// stays two-way.
mail::Kind mirrored(mail::Kind one) {
    if (one == mail::Kind::sending) return mail::Kind::receiving;

    if (one == mail::Kind::receiving) return mail::Kind::sending;

    return mail::Kind::both;
}

// A new mailbox id: 16 random bytes in hex.
std::string box_id() { return hex_of(talcite::random(16)); }

// The staging folder of the mailbox `id` under the folder `here`.
stdfs::path staging_in(const stdfs::path& here, const std::string& id) { return here / ".twa" / "boxes" / talcite::fs::from_string(id); }

// The staging folder of the mailbox at our end.
stdfs::path staging_of(const Box& one) { return staging_in(one.here, one.id); }

// The mailbox as the delivery sees it: our end, the staging folder as the other end, and moving, so
// that nothing remains in the staging folder.
mail::Mailbox mailbox_of(const Box& one) {
    mail::Mailbox made;

    made.name = one.name;
    made.here = one.here;
    made.there = staging_of(one);
    made.kind = one.kind;
    made.mode = mail::Mode::asking;
    made.media = one.media;
    made.moving = true;

    return made;
}

// The mailbox as JSON, for the record on disk and for talking to twa.
Value described(const Box& one) {
    return Value{Object{{"id", Value{one.id}},
                        {"friend", Value{one.kin}},
                        {"name", Value{one.name}},
                        {"here", Value{talcite::fs::stored(one.here)}},
                        {"kind", Value{std::string{mail::word(one.kind)}}},
                        {"media", Value{media_of(one.media)}},
                        {"course", Value{std::string{named(one.course)}}},
                        {"news", Value{one.news}},
                        {"trouble", Value{one.trouble}}}};
}

// A mailbox from the record or from a conversation with twa. Without an id, without a friend, or with
// an unknown direction or course it is dropped; an agreed one without our end is dropped too, since
// there is nowhere to write.
std::optional<Box> box_of(const Value& one) {
    Box made;

    made.id = text_of(talcite::json::member(one, "id"));
    made.kin = text_of(talcite::json::member(one, "friend"));
    made.name = text_of(talcite::json::member(one, "name")).substr(0, longest_name);

    const std::string here = text_of(talcite::json::member(one, "here"));

    made.here = here.empty() ? stdfs::path{} : talcite::fs::restored(here);

    const std::optional<mail::Kind> kind = mail::kind_named(text_of(talcite::json::member(one, "kind")));
    const std::optional<Course> course = parsed(courses, text_of(talcite::json::member(one, "course")));

    if (!decent_friend_id(made.id) || !decent_friend_id(made.kin) || !kind || !course) return std::nullopt;

    if (*course != Course::proposed && !made.here.is_absolute()) return std::nullopt;

    made.kind = *kind;
    made.course = *course;
    made.media = media_from(text_of(talcite::json::member(one, "media")));
    made.news = flag_of(talcite::json::member(one, "news"));
    made.trouble = text_of(talcite::json::member(one, "trouble"));

    return made;
}

// Reads the mailboxes from boxes.json in `folder`. A missing or unreadable record, or one of another
// version, gives none; invalid entries and repeated ids are skipped.
talcite::Promise<std::vector<Box>> recalled_boxes(stdfs::path folder, codecs::Json json) {
    return read_or_empty(folder / "boxes.json").then([json](const talcite::Bytes& got) {
        std::vector<Box> made;

        Value all;

        try {
            if (!got.empty()) all = json.decoded(got);
        } catch (const std::exception&) {
        }

        const Value* number = talcite::json::member(all, "version");
        const Value* list = talcite::json::member(all, "boxes");

        if (number == nullptr || number->integer() == nullptr || *number->integer() != version || list == nullptr ||
            list->array() == nullptr)
            return made;

        for (const Value& each : *list->array()) {
            std::optional<Box> one = box_of(each);

            if (one && std::none_of(made.begin(), made.end(), [&one](const Box& other) { return other.id == one->id; }))
                made.push_back(std::move(*one));
        }

        return made;
    });
}

// Writes the mailboxes to boxes.json in `folder`, creating the folder if needed.
talcite::Promise<void> kept_boxes(stdfs::path folder, codecs::Json json, std::vector<Box> these) {
    talcite::Bytes open;

    try {
        Array list;

        for (const Box& one : these) list.push_back(described(one));

        open = encoded(json, Value{Object{{"version", Value{version}}, {"boxes", Value{std::move(list)}}}});
    } catch (...) {
        return talcite::Promise<void>{[why = std::current_exception()](auto, auto reject) { reject(why); }};
    }

    return talcite::fs::make_folder(folder).then(
        [folder, open = std::move(open)] { return rewritten(folder / "boxes.json", open, std::nullopt); });
}

}
