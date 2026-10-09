#include "friendships.hpp"

#include <algorithm>
#include <chrono>
#include <utility>

#include "twa/fetch.hpp"
#include "twa/invitation.hpp"

// **Znajomi w demonie** (S2c). Pytania twa:
//
// - `friends` — wykaz, każdy z więzią (`asking`, `agreed`, `refused`) i odciskiem, gdy jest klucz;
// - `befriend` — prośba o znajomość: kod zaproszenia, adresy jak w pobraniu (puste — majak w tej
//   sieci) i nazwa, pod którą znajomy będzie u nas; prośbę zanosi `Circle`, gdy tylko może;
// - `friend` — nowa nazwa albo znak „to mój komputer";
// - `call` — zawołaj teraz: gdzie jest, czy wciąż nas zna;
// - `unfriend` — usuń od razu, z kluczem; drugiej stronie pożegnanie idzie w tle, na kopii.
//
// Każda zmiana to zapis całego stanu demona i zdarzenie `friends` do wszystkich rozmówców.
namespace twa::share {

namespace {

using talcite::json::Array;
using talcite::json::Member;
using talcite::json::Object;
using talcite::json::Value;

constexpr std::size_t longest_name = 200;

std::string text_of(const Value* one) { return one != nullptr && one->string() != nullptr ? *one->string() : std::string{}; }

std::chrono::sys_seconds now() { return std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()); }

void wiped(std::string& one) {
    one.assign(one.size(), '\0');
    one.clear();
}

void wiped(talcite::Bytes& one) {
    std::fill(one.begin(), one.end(), std::byte{0});
    one.clear();
}

}

Value shown(const Friend& one) {
    Value made = described(one);

    made.object()->push_back(Member{"bond", Value{std::string{named(bond(one))}}});

    // Odcisk pokazuje się, gdy jest klucz; sam klucz nigdy nie wychodzi z demona.
    if (bond(one) == Bond::agreed) made.object()->push_back(Member{"print", Value{fingerprint(one.key)}});

    return made;
}

Friendships::Friendships(Herald& herald, std::optional<Taking> how, codecs::Json json, Pace pace, talcite::Loop& loop)
    : herald_(herald) {
    if (how) circle_.emplace(*this, std::move(*how), std::move(json), pace, loop);
}

void Friendships::recalled(std::vector<Friend> all) { friends_ = std::move(all); }

Friend* Friendships::kin(const std::string& id) {
    const auto found = std::find_if(friends_.begin(), friends_.end(), [&id](const Friend& one) { return one.id == id; });

    return found == friends_.end() ? nullptr : &*found;
}

void Friendships::friended() {
    herald_.stored();
    herald_.told(Value{Object{{"event", Value{"friends"}}, {"friends", listing()}}});
}

// Nowy znajomy z prośby na naszym zaproszeniu; znak, który już znamy, odrzuca rozmowa wcześniej.
void Friendships::befriended(Friend made) {
    friends_.push_back(std::move(made));
    friended();
}

// Druga strona skończyła znajomość: znajomy znika u nas tak samo, jak przy usunięciu.
void Friendships::unfriended(const std::string& id) {
    Friend* one = kin(id);

    if (one == nullptr) return;

    wiped(one->key);
    std::erase_if(friends_, [&id](const Friend& each) { return each.id == id; });
    friended();
    herald_.parted(id);
}

bool Friendships::busy() const {
    return circle_ && std::any_of(friends_.begin(), friends_.end(),
                                  [](const Friend& one) { return bond(one) == Bond::asking; });
}

std::set<std::string> Friendships::labels() const {
    std::set<std::string> made;

    for (const Friend& one : friends_)
        if (bond(one) == Bond::agreed) made.insert(friend_label(one.id));

    return made;
}

std::optional<talcite::Promise<std::vector<Shared>>> Friendships::surveyed(const std::string& kin, std::string box) {
    const Friend* one = kin_of(kin);

    if (!circle_ || one == nullptr) return std::nullopt;

    return circle_->surveyed(*one, std::move(box));
}

std::optional<talcite::Promise<void>> Friendships::told(const std::string& kin, Object head) {
    const Friend* one = kin_of(kin);

    if (!circle_ || one == nullptr) return std::nullopt;

    return circle_->told(*one, std::move(head));
}

const Friend* Friendships::kin_of(const std::string& id) const {
    const auto found = std::find_if(friends_.begin(), friends_.end(),
                                    [&id](const Friend& one) { return one.id == id && bond(one) == Bond::agreed; });

    return found == friends_.end() ? nullptr : &*found;
}

void Friendships::synced() {
    if (circle_) circle_->synced(friends_);
}

void Friendships::close() {
    if (circle_) circle_->close();
}

Value Friendships::listing() const {
    Array made;

    for (const Friend& one : friends_) made.push_back(shown(one));

    return Value{std::move(made)};
}

std::optional<Handled> Friendships::handled(const std::string& ask, const Value& asked) {
    if (ask == "friends") return Handled{Value{Object{{"friends", listing()}}}, {}};

    if (ask == "befriend") {
        if (!circle_) return Handled{std::nullopt, "not-taking"};

        const std::optional<Code> code = heard(text_of(talcite::json::member(asked, "code")));
        const std::optional<std::vector<std::string>> reaches = reaches_of(text_of(talcite::json::member(asked, "reaches")));
        const std::string name = text_of(talcite::json::member(asked, "name"));

        if (!code || !reaches || name.empty() || name.size() > longest_name) return Handled{std::nullopt, "bad"};

        friends_.push_back(asked_for(*code, *reaches, name, now()));

        Value reply{Object{{"friend", shown(friends_.back())}}};

        friended();

        return Handled{std::move(reply), {}};
    }

    if (ask != "friend" && ask != "call" && ask != "unfriend") return std::nullopt;

    Friend* one = kin(text_of(talcite::json::member(asked, "friend")));

    if (one == nullptr) return Handled{std::nullopt, "unknown"};

    if (ask == "unfriend") {
        Friend gone = *one;
        const std::string id = one->id;

        wiped(one->key);
        wiped(one->code.word);
        std::erase_if(friends_, [&id](const Friend& each) { return each.id == id; });
        friended();
        herald_.parted(id);

        if (circle_) circle_->farewell(std::move(gone));

        return Handled{Value{Object{}}, {}};
    }

    if (ask == "call") {
        if (!circle_) return Handled{std::nullopt, "not-taking"};

        if (bond(*one) != Bond::agreed) return Handled{std::nullopt, "unknown"};

        circle_->called(one->id);

        return Handled{Value{Object{{"friend", shown(*one)}}}, {}};
    }

    const Value* name = talcite::json::member(asked, "name");
    const Value* mine = talcite::json::member(asked, "mine");

    if ((name != nullptr && (name->string() == nullptr || name->string()->empty() || name->string()->size() > longest_name)) ||
        (mine != nullptr && mine->boolean() == nullptr))
        return Handled{std::nullopt, "bad"};

    if (name != nullptr) one->name = *name->string();

    if (mine != nullptr) one->mine = *mine->boolean();

    Value reply{Object{{"friend", shown(*one)}}};

    friended();

    return Handled{std::move(reply), {}};
}

}
