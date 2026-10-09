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

// **Skrzynka ze znajomym** (S2d, rdzeń bez sieci). Skrzynka przez sieć ma jeden koniec u nas,
// drugi u znajomego; każda strona pamięta swój koniec i swój kierunek — moja nadawcza to odbiorcza
// znajomego (`mirrored`). Znak skrzynki jest wspólny, więc obie strony mówią o tej samej.
//
// **Bieg**: zaproponowana przez nas i czekająca na zgodę (`offered`), zaproponowana nam i bez
// naszego końca (`proposed`) albo zgodzona po obu stronach (`agreed`). Do tego wiadomość od
// znajomego, że ma coś nowego (`news`), i ostatni kłopot.
//
// **Zapis robi zawsze strona, do której płynie.** To, co przychodzi, czeka w poczekalni w naszym
// końcu (`.twa/boxes/<znak>`), a do skrzynki kładzie je zwykła wrzutka skrzynki — z tą poczekalnią
// jako drugim końcem (`mailbox_of`), przeniesieniem zamiast kopii, historią i cofaniem.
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

template <typename Enum, std::size_t Much>
std::optional<Enum> parsed(const std::array<std::pair<Enum, std::string_view>, Much>& table, std::string_view said) {
    for (const auto& [one, name] : table)
        if (name == said) return one;

    return std::nullopt;
}

std::string text_of(const Value* one) { return one != nullptr && one->string() != nullptr ? *one->string() : std::string{}; }

bool flag_of(const Value* one) { return one != nullptr && one->boolean() != nullptr && *one->boolean(); }

}

std::string_view named(Course one) {
    for (const auto& [each, name] : courses)
        if (each == one) return name;

    return "offered";
}

mail::Kind mirrored(mail::Kind one) {
    if (one == mail::Kind::sending) return mail::Kind::receiving;

    if (one == mail::Kind::receiving) return mail::Kind::sending;

    return mail::Kind::both;
}

std::string box_id() { return hex_of(talcite::random(16)); }

stdfs::path staging_in(const stdfs::path& here, const std::string& id) { return here / ".twa" / "boxes" / talcite::fs::from_string(id); }

stdfs::path staging_of(const Box& one) { return staging_in(one.here, one.id); }

// Skrzynka tak, jak ją zna wrzutka: nasz koniec, poczekalnia jako drugi koniec i przeniesienie —
// w poczekalni nic nie zostaje.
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

// Skrzynka z zapisu albo z rozmowy z twa. Bez znaku, bez znajomego albo z nieznanym kierunkiem czy
// biegiem wypada; zgodzona bez naszego końca — też, bo nie ma dokąd pisać.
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
