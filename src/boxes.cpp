#include "boxes.hpp"

#include <algorithm>
#include <exception>
#include <utility>

#include "talcite/fs.hpp"
#include "twa/invitation.hpp"
#include "twa/visit.hpp"
#include "twa/wire.hpp"

// **Skrzynki ze znajomymi w demonie** (S2d). Pytania twa:
//
// - `boxes` — wykaz;
// - `offer-box` — propozycja znajomemu: nasz koniec, nazwa, kierunek z naszej strony i rodzaje
//   plików; odpowiedź dopiero, gdy propozycja do niego doszła — inaczej skrzynki nie ma;
// - `accept-box` — zgoda na propozycję od znajomego z naszym końcem; tak samo dopiero, gdy zgoda doszła;
// - `close-box` — zamknięcie u nas od razu, a znajomemu w miarę możliwości;
// - `news-box` — „mam coś nowego": znajomy, do którego płynie, przejrzy skrzynkę przy następnej okazji;
// - `survey-box` — las skrzynki u znajomego, do porównania po stronie twa; wiadomość o nowym schodzi.
//
// Pobranie wybranych plików (`pull-box`) zleca demon, bo zlecenia należą do pobierania.
namespace twa::share {

namespace {

using talcite::json::Array;
using talcite::json::Member;
using talcite::json::Object;
using talcite::json::Value;

constexpr std::size_t longest_name = 200;

std::string text_of(const Value* one) { return one != nullptr && one->string() != nullptr ? *one->string() : std::string{}; }

std::string reason_of(const std::exception& why) {
    if (const auto* refusal = dynamic_cast<const Refused*>(&why)) return refusal->reason();

    return why.what();
}

Reply now(Handled one) { return Reply{std::move(one)}; }

}

Boxes::Boxes(Herald& herald, Friendships& friends, talcite::Loop& loop) : herald_(herald), friends_(friends), loop_(loop) {}

void Boxes::recalled(std::vector<Box> all) { boxes_ = std::move(all); }

Box* Boxes::box(const std::string& id) {
    const auto found = std::find_if(boxes_.begin(), boxes_.end(), [&id](const Box& one) { return one.id == id; });

    return found == boxes_.end() ? nullptr : &*found;
}

void Boxes::boxed() {
    herald_.stored();
    herald_.told(Value{Object{{"event", Value{"boxes"}}, {"boxes", listing()}}});
}

// Propozycja od znajomego; znak, który już znamy, odrzuca rozmowa wcześniej.
void Boxes::proposed(Box made) {
    boxes_.push_back(std::move(made));
    boxed();
}

void Boxes::unboxed(const std::string& id) {
    if (box(id) == nullptr) return;

    std::erase_if(boxes_, [&id](const Box& one) { return one.id == id; });
    boxed();
}

void Boxes::forgotten(const std::string& kin) {
    const auto before = boxes_.size();

    std::erase_if(boxes_, [&kin](const Box& one) { return one.kin == kin; });

    if (boxes_.size() != before) boxed();
}

Value Boxes::listing() const {
    Array made;

    for (const Box& one : boxes_) made.push_back(described(one));

    return Value{std::move(made)};
}

// Wiadomość do znajomego, a odpowiedź twa dopiero po niej — z wynikiem albo z powodem kłopotu.
Reply Boxes::told(const std::string& kin, Object head, Value reply) {
    std::optional<talcite::Promise<void>> telling = friends_.told(kin, std::move(head));

    if (!telling) return now(Handled{std::nullopt, "unknown-friend"});

    return Reply{telling->on(loop_).then([reply = std::move(reply)] { return Handled{reply, {}}; })};
}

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

        // Propozycja, która nie doszła, to nie skrzynka — znika i twa dostaje powód.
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

        // Zamknięcie u nas już jest; znajomy, do którego nie doszło, dowie się przy następnej rozmowie.
        return Reply{talcite::Promise<void>::all_settled(*telling).then([] { return Handled{Value{Object{}}, {}}; })};
    }

    if (ask == "accept-box") {
        const std::string here = text_of(talcite::json::member(asked, "here"));
        const std::filesystem::path end = here.empty() ? std::filesystem::path{} : talcite::fs::restored(here);

        if (one->course != Course::proposed) return now(Handled{std::nullopt, "bad"});

        if (!end.is_absolute()) return now(Handled{std::nullopt, "bad"});

        std::optional<talcite::Promise<void>> telling = friends_.told(kin, Object{{"ask", Value{"box-agreed"}}, {"id", Value{id}}});

        if (!telling) return now(Handled{std::nullopt, "unknown-friend"});

        // Zgoda, która nie doszła, zostawia propozycję jak była — twa dostaje powód i może spróbować znowu.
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

    // `survey-box`: las skrzynki u znajomego; wiadomość o nowym schodzi, gdy las przyszedł.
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
