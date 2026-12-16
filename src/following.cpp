#include "following.hpp"

#include <utility>

namespace twa {

// Follows `source`: whatever its cursor stands on (the folder itself on "..", `subject`) is shown,
// now and whenever it moves, the folder is read again or, on "..", the folder is looked up
// (`Situated`), and the kind hears when its marks change (`follow_marks`); whenever what the folder is
// changes (`Restated`, as when it leaves a library of music), the card asks for one of another kind
// when it no longer fits (`ask_refit`). The record keeps its id, so the link comes back with the
// layout.
void Following::follow(FolderCard& source) {
    source_ = source.weak_from_this();
    source_id_ = source.id();
    moved_ = source.on<Moved>([this](Moved&) {
        if (FolderCard* from = this->source()) show(from->subject());
    });
    remarked_ = source.on<Remarked>([this](Remarked&) { follow_marks(); });
    restated_ = source.on<Restated>([this](Restated&) { ask_refit(); });
    situated_ = source.on<Situated>([this](Situated&) {
        if (FolderCard* from = this->source(); from != nullptr && !from->current()) show(from->subject());
    });
    show(source.subject());
    tell_retitled();
    ask_refit();
}

// Follows nothing more: what is shown stays.
void Following::unfollow() {
    moved_ = tal::Hook{};
    remarked_ = tal::Hook{};
    restated_ = tal::Hook{};
    situated_ = tal::Hook{};
    source_.reset();
    source_id_.clear();
    set_arrow(std::nullopt);
    tell_retitled();
}

// The marks of the card followed changed: nothing, unless the kind shows them.
void Following::follow_marks() {}

// Whether the kind fits the folder card `source` it follows: any kind fits any folder, unless it
// says otherwise.
bool Following::fitting(const FolderCard& source) const {
    (void)source;

    return true;
}

// Whether the card fits the folder card it follows (`fitting`); one that follows none fits.
bool Following::fits() const {
    const FolderCard* from = source();

    return from == nullptr || fitting(*from);
}

// Asks for a card of another kind in the place of this one (`RefitAsked`), while it does not fit
// the folder card it follows (`fits`); nothing otherwise.
void Following::ask_refit() {
    if (fits()) return;

    RefitAsked asked{*this};

    tell(asked);
}

// The folder card followed, while it lives; none when nothing is followed.
FolderCard* Following::source() const { return dynamic_cast<FolderCard*>(source_.lock().get()); }

// Puts the id of the card followed in `record`, when one is followed.
void Following::put_followed(tal::json::Value& record) const {
    if (!source_id_.empty()) record.put("follows", source_id_);
}

// Takes the id of the card to follow from `record`; the link is made once that card is there
// (`follow`).
void Following::take_followed(const tal::json::Value& record) {
    if (record.kind() != tal::json::Kind::object) return;

    if (const tal::json::Value* id = record.find("follows"); id != nullptr && id->kind() == tal::json::Kind::string) source_id_ = id->string();
}

}
