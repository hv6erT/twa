#include "lookups.hpp"

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "tal/trouble.hpp"

// The releases of MusicBrainz the cards of properties ask for (W4c): each card that read its
// entries (`ReleasesAsked`) gets what MusicBrainz says of the sound tagged with a release, from the
// releases kept while they are fresh, the rest fetched one release at a time at the pace of the
// source. A release is fetched once however many cards wait for it; a release that could not be
// fetched is offline until a card asks again (Ctrl+R).
namespace twa {

// Lookups for the cards of `workspace`, keeping the releases in `releases`, at the time of `clock`.
ReleaseLookups::ReleaseLookups(Workspace& workspace, std::shared_ptr<Releases> releases, tal::Port<tal::Clock> clock)
    : ScreenPart(workspace), releases_(std::move(releases)), clock_(std::move(clock)) {}

// The card `card` read its entries: what MusicBrainz says of each, through `source` (none when the
// options turn MusicBrainz off), the releases it lacks fetched in the background; `again` fetches
// even those kept.
void ReleaseLookups::asked(PropertiesCard& card, std::shared_ptr<Source> source, bool again) {
    std::vector<std::string> wanted;

    if (again)
        for (const std::optional<Track>& one : card.released_tracks())
            if (one) offline_.erase(one->release_id);

    card.take_releases(assembled(card, source != nullptr, again, wanted));

    if (wanted.empty()) return;

    for (const std::string& id : wanted) fetching_.insert(id);

    works_.run(fetched(std::move(source), std::move(wanted)));
}

// What MusicBrainz says of each entry of `card` (`on` when the options turn it on): nothing for one
// without a release, the release kept (unless fetched `again`) matched to its track, offline, or
// asked for; the releases to fetch, not fetched already, added to `wanted`.
std::vector<Brainz> ReleaseLookups::assembled(const PropertiesCard& card, bool on, bool again, std::vector<std::string>& wanted) const {
    const std::vector<std::optional<Track>> tracks = card.released_tracks();
    const auto now = clock_->calendar();
    std::vector<Brainz> made(tracks.size());

    for (std::size_t at = 0; at < tracks.size(); ++at) {
        if (!tracks[at]) continue;

        const std::string& id = tracks[at]->release_id;
        Brainz& one = made[at];
        const Releases::Fetched* kept = again ? nullptr : releases_->find(id, now);

        if (!on) {
            one.state = Brainz::State::off;
        } else if (kept != nullptr && kept->release != nullptr) {
            one = brainz_of(kept->release, *tracks[at]);
        } else if (kept != nullptr) {
            one.state = Brainz::State::missing;
        } else if (offline_.contains(id)) {
            one.state = Brainz::State::offline;
        } else {
            one.state = Brainz::State::asking;

            if (!fetching_.contains(id) && std::find(wanted.begin(), wanted.end(), id) == wanted.end()) wanted.push_back(id);
        }
    }

    return made;
}

// Fetches the releases `ids` from `source`, one after another: each kept (none when MusicBrainz
// does not know it, 404), or offline when it could not be reached; then every card of properties
// that shows it looks again.
tal::Task<void> ReleaseLookups::fetched(std::shared_ptr<Source> source, std::vector<std::string> ids) {
    for (const std::string& id : ids) {
        std::optional<AlbumRelease> got;
        bool answered = true;

        try {
            tal::Task<std::optional<AlbumRelease>> asking = source->released(id);

            got = co_await std::move(asking);
        } catch (const tal::Trouble& why) {
            answered = why.code() == 404;
        }

        fetching_.erase(id);

        if (answered) {
            offline_.erase(id);
            releases_->put(id, std::move(got), clock_->calendar());
        } else {
            offline_.insert(id);
        }

        for (Card* one : workspace_.cards()) {
            auto* shown = dynamic_cast<PropertiesCard*>(one);

            if (shown == nullptr) continue;

            const std::vector<std::optional<Track>> tracks = shown->released_tracks();

            if (std::any_of(tracks.begin(), tracks.end(), [&id](const std::optional<Track>& track) { return track && track->release_id == id; })) asked(*shown, source, false);
        }
    }
}

}
