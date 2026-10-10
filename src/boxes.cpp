#include "boxes.hpp"

#include <algorithm>
#include <exception>
#include <utility>

#include "talcite/fs.hpp"
#include "twa/invitation.hpp"
#include "twa/visit.hpp"
#include "twa/wire.hpp"

// Boxes shared with friends, in the daemon. The asks from twa:
//
// - `boxes`: the list;
// - `offer-box`: a proposal to a friend: our end, a name, the direction from our side and the
//   kinds of files; the answer comes only once the proposal has reached the friend, otherwise
//   there is no box;
// - `accept-box`: agreeing to a friend's proposal with our end; likewise answered only once the
//   agreement has reached the friend;
// - `close-box`: closes the box here at once, and at the friend's whenever possible;
// - `news-box`: "I have something new": the friend the box flows to will look through it at the
//   next opportunity;
// - `survey-box`: the forest of the box at the friend's, for twa to compare; the news flag clears.
//
// Pulling the chosen files (`pull-box`) is ordered by the daemon, because orders belong to
// downloading.
namespace twa::share {

namespace {

using talcite::json::Array;
using talcite::json::Member;
using talcite::json::Object;
using talcite::json::Value;

constexpr std::size_t longest_name = 200;

// The text of a JSON member, or empty when it is missing or not a string.
std::string text_of(const Value* one) { return one != nullptr && one->string() != nullptr ? *one->string() : std::string{}; }

// The reason to hand to twa: a friend's refusal gives its own reason word, anything else its
// message.
std::string reason_of(const std::exception& why) {
    if (const auto* refusal = dynamic_cast<const Refused*>(&why)) return refusal->reason();

    return why.what();
}

// An answer ready right away. A `Reply` is either that or a promise of one, when a friend has to
// be asked first.
Reply now(Handled one) { return Reply{std::move(one)}; }

}

// The boxes shared with friends, as the daemon keeps them: the list with its saving, the asks of
// twa about boxes, and what friends send through the server (a proposal, an agreement, a closing,
// news). Conversations with a friend go through `Circle` by way of the friends (`Friendships`),
// and downloading through `Fetcher`.
Boxes::Boxes(Herald& herald, Friendships& friends, talcite::Loop& loop) : herald_(herald), friends_(friends), loop_(loop) {}

// Takes the list of boxes read back from the saved state.
void Boxes::recalled(std::vector<Box> all) { boxes_ = std::move(all); }

// The box with the given id, or `nullptr`.
Box* Boxes::box(const std::string& id) {
    const auto found = std::find_if(boxes_.begin(), boxes_.end(), [&id](const Box& one) { return one.id == id; });

    return found == boxes_.end() ? nullptr : &*found;
}

// After any change: saves the state and tells every twa the new list of boxes.
void Boxes::boxed() {
    herald_.stored();
    herald_.told(Value{Object{{"event", Value{"boxes"}}, {"boxes", listing()}}});
}

// A proposal from a friend; an id we already know has been turned away earlier by the
// conversation.
void Boxes::proposed(Box made) {
    boxes_.push_back(std::move(made));
    boxed();
}

// Drops the box with the given id, if there is one, and announces the change.
void Boxes::unboxed(const std::string& id) {
    if (box(id) == nullptr) return;

    std::erase_if(boxes_, [&id](const Box& one) { return one.id == id; });
    boxed();
}

// A friend is gone: their boxes go with them.
void Boxes::forgotten(const std::string& kin) {
    const auto before = boxes_.size();

    std::erase_if(boxes_, [&kin](const Box& one) { return one.kin == kin; });

    if (boxes_.size() != before) boxed();
}

// The list of boxes as a JSON array, for the asks and the events.
Value Boxes::listing() const {
    Array made;

    for (const Box& one : boxes_) made.push_back(described(one));

    return Value{std::move(made)};
}

// Sends a message to a friend and answers twa only after it, with the result or with the reason
// for the trouble.
Reply Boxes::told(const std::string& kin, Object head, Value reply) {
    std::optional<talcite::Promise<void>> telling = friends_.told(kin, std::move(head));

    if (!telling) return now(Handled{std::nullopt, "unknown-friend"});

    return Reply{telling->on(loop_).then([reply = std::move(reply)] { return Handled{reply, {}}; })};
}

// Answers one ask of twa about boxes (see the list at the top of this file), or nothing when the
// ask is not about boxes.
std::optional<Reply> Boxes::handled(const std::string& ask, const Value& asked) {
    if (ask == "boxes") return now(Handled{Value{Object{{"boxes", listing()}}}, {}});

    if (ask == "offer-box") {
        Box made;

        made.id = box_id();
        made.kin = text_of(talcite::json::member(asked, "friend"));
        made.name = text_of(talcite::json::member(asked, "name"));
        made.media = media_from(text_of(talcite::json::member(asked, "media")));
        made.course = Course::offered;

        const std::string here = text_of(talcite::json::member(asked, "here"));
        const std::optional<mail::Kind> kind = mail::kind_named(text_of(talcite::json::member(asked, "kind")));

        made.here = here.empty() ? std::filesystem::path{} : talcite::fs::restored(here);

        if (!kind || made.name.empty() || made.name.size() > longest_name || !made.here.is_absolute() || made.media.empty())
            return now(Handled{std::nullopt, "bad"});

        made.kind = *kind;

        const std::string id = made.id;
        const std::string kin = made.kin;
        Object head{{"ask", Value{"box"}},
                    {"id", Value{made.id}},
                    {"name", Value{made.name}},
                    {"kind", Value{std::string{mail::word(made.kind)}}},
                    {"media", Value{media_of(made.media)}}};

        std::optional<talcite::Promise<void>> telling = friends_.told(kin, std::move(head));

        if (!telling) return now(Handled{std::nullopt, "unknown-friend"});

        boxes_.push_back(std::move(made));
        boxed();

        // A proposal that did not get through is not a box: it disappears and twa gets the reason.
        return Reply{talcite::Promise<void>::all_settled(*telling).on(loop_).then([this, id, telling = *telling]() mutable {
            try {
                telling.await();
            } catch (const std::exception& why) {
                unboxed(id);

                return Handled{std::nullopt, reason_of(why)};
            }

            const Box* sent = box(id);

            return sent != nullptr ? Handled{Value{Object{{"box", described(*sent)}}}, {}} : Handled{std::nullopt, "unknown"};
        })};
    }

    if (ask != "accept-box" && ask != "close-box" && ask != "news-box" && ask != "survey-box") return std::nullopt;

    Box* one = box(text_of(talcite::json::member(asked, "box")));

    if (one == nullptr) return now(Handled{std::nullopt, "unknown"});

    const std::string id = one->id;
    const std::string kin = one->kin;

    if (ask == "close-box") {
        unboxed(id);

        std::optional<talcite::Promise<void>> telling = friends_.told(kin, Object{{"ask", Value{"box-closed"}}, {"id", Value{id}}});

        if (!telling) return now(Handled{Value{Object{}}, {}});

        // The box is already closed here; a friend the message did not reach learns of it at the
        // next conversation.
        return Reply{talcite::Promise<void>::all_settled(*telling).then([] { return Handled{Value{Object{}}, {}}; })};
    }

    if (ask == "accept-box") {
        const std::string here = text_of(talcite::json::member(asked, "here"));
        const std::filesystem::path end = here.empty() ? std::filesystem::path{} : talcite::fs::restored(here);

        if (one->course != Course::proposed) return now(Handled{std::nullopt, "bad"});

        if (!end.is_absolute()) return now(Handled{std::nullopt, "bad"});

        std::optional<talcite::Promise<void>> telling = friends_.told(kin, Object{{"ask", Value{"box-agreed"}}, {"id", Value{id}}});

        if (!telling) return now(Handled{std::nullopt, "unknown-friend"});

        // An agreement that did not get through leaves the proposal as it was: twa gets the reason
        // and can try again.
        return Reply{talcite::Promise<void>::all_settled(*telling).on(loop_).then([this, id, end, telling = *telling]() mutable {
            try {
                telling.await();
            } catch (const std::exception& why) {
                return Handled{std::nullopt, reason_of(why)};
            }

            Box* agreed = box(id);

            if (agreed == nullptr) return Handled{std::nullopt, "unknown"};

            agreed->here = end;
            agreed->course = Course::agreed;
            boxed();

            return Handled{Value{Object{{"box", described(*agreed)}}}, {}};
        })};
    }

    if (one->course != Course::agreed) return now(Handled{std::nullopt, "bad"});

    if (ask == "news-box") return told(kin, Object{{"ask", Value{"news"}}, {"id", Value{id}}}, Value{Object{}});

    // `survey-box`: the forest of the box at the friend's; the news flag clears once the forest
    // has arrived.
    std::optional<talcite::Promise<std::vector<Shared>>> looking = friends_.surveyed(kin, id);

    if (!looking) return now(Handled{std::nullopt, "unknown-friend"});

    return Reply{talcite::Promise<void>::all_settled(*looking).on(loop_).then([this, id, looking = *looking]() mutable {
        std::vector<Shared> forest;

        try {
            forest = looking.await();
        } catch (const std::exception& why) {
            if (Box* troubled = box(id)) {
                troubled->trouble = reason_of(why);
                boxed();
            }

            return Handled{std::nullopt, reason_of(why)};
        }

        if (Box* seen = box(id)) {
            seen->news = false;
            seen->trouble.clear();
            boxed();
        }

        return Handled{Value{Object{{"forest", described(forest)}}}, {}};
    })};
}

}
