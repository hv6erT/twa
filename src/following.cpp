#include "following.hpp"

#include <utility>

namespace twa {

// Follows `source`: whatever its cursor stands on is shown, now and whenever it moves or the folder
// is read again, and the kind hears when its marks change (`marked`); the record keeps its id, so
// the link comes back with the layout.
void Following::follow(FolderCard& source) {
    source_ = source.weak_from_this();
    source_id_ = source.id();
    moved_ = source.on<Moved>([this](Moved&) {
        if (FolderCard* from = this->source()) shown(from->current());
    });
    remarked_ = source.on<Remarked>([this](Remarked&) { marked(); });
    shown(source.current());
    retitled();
}

// Follows nothing more: what is shown stays.
void Following::unfollow() {
    moved_ = tal::Hook{};
    remarked_ = tal::Hook{};
    source_.reset();
    source_id_.clear();
    arrow_.reset();
    retitled();
}

// The marks of the card followed changed: nothing, unless the kind shows them.
void Following::marked() {}

// The folder card followed, while it lives; none when nothing is followed.
FolderCard* Following::source() const { return dynamic_cast<FolderCard*>(source_.lock().get()); }

// Shows the number of the pane showing the card followed in the title (none when no pane shows it),
// and the bar and the panes take the new title.
void Following::arrow(std::optional<std::size_t> pane) {
    if (pane == arrow_) return;

    arrow_ = pane;
    retitled();
}

// `base` with an arrow to the pane followed, as in "Preview → 1"; `base` alone when nothing shown
// is followed.
std::string Following::arrowed(std::string base) const { return arrow_ ? base + " → " + std::to_string(*arrow_) : base; }

// Puts the id of the card followed in `record`, when one is followed.
void Following::followed_into(tal::json::Value& record) const {
    if (!source_id_.empty()) record.put("follows", source_id_);
}

// Takes the id of the card to follow from `record`; the link is made once that card is there
// (`follow`).
void Following::followed_from(const tal::json::Value& record) {
    if (record.kind() != tal::json::Kind::object) return;

    if (const tal::json::Value* id = record.find("follows"); id != nullptr && id->kind() == tal::json::Kind::string) source_id_ = id->string();
}

}
