#include "brainz.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/json.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "inquiry.hpp"
#include "moments.hpp"
#include "soundtags.hpp"

// MusicBrainz in the card of properties (W4c): a file of sound tagged with the number of its
// release in MusicBrainz is matched to its track on that release (by the recording, else by its
// disc and number), and its tags are compared with what MusicBrainz says of that track.
//
// The releases are kept in musicbrainz.json beside state.json, by their numbers, with the time
// they were fetched: a release for 30 days, a number MusicBrainz does not know for a day. The
// oldest go once there are more than so many.
namespace twa {

namespace {

constexpr std::int64_t releases_version = 1;
constexpr std::chrono::hours fresh_found{24 * 30};
constexpr std::chrono::hours fresh_missing{24};

// `when` in milliseconds since the epoch.
std::int64_t millis(std::chrono::system_clock::time_point when) { return std::chrono::duration_cast<std::chrono::milliseconds>(when.time_since_epoch()).count(); }

// The track `one` of `release` as the tag of `key` would hold it: the track and the disc with
// their counts ("3/21", "1/2"), the first ISRC; empty for what MusicBrainz does not say.
std::string value_of(const AlbumRelease& release, const Released& one, std::string_view key) {
    if (key == "tags.title") return one.title;
    if (key == "tags.artist") return one.artist;
    if (key == "tags.album") return release.title;
    if (key == "tags.album_artist") return release.artist;
    if (key == "tags.date") return release.date;
    if (key == "tags.label") return release.label;
    if (key == "tags.catalog") return release.catalog;
    if (key == "tags.isrc") return one.isrcs.empty() ? std::string{} : one.isrcs.front();
    if (key == "tags.disc") return std::to_string(one.disc) + "/" + std::to_string(release.discs);

    if (key == "tags.track") {
        const auto count = std::count_if(release.tracks.begin(), release.tracks.end(), [&one](const Released& other) { return other.disc == one.disc; });

        return std::to_string(one.number) + "/" + std::to_string(count);
    }

    return {};
}

}

// The track of `release` that `track` is: the one of its recording when the release has it once,
// else the one of its disc (the first without one) and number; none when neither fits.
std::optional<std::size_t> matched(const AlbumRelease& release, const Track& track) {
    std::vector<std::size_t> recorded;

    if (!track.recording_id.empty())
        for (std::size_t at = 0; at < release.tracks.size(); ++at)
            if (release.tracks[at].recording_id == track.recording_id) recorded.push_back(at);

    if (recorded.size() == 1) return recorded.front();

    if (!track.number) return std::nullopt;

    const int disc = track.disc.value_or(1);

    for (std::size_t at = 0; at < release.tracks.size(); ++at)
        if (release.tracks[at].disc == disc && release.tracks[at].number == *track.number) return at;

    return std::nullopt;
}

// What MusicBrainz says of `track` on `release`: found with its track (`matched`), or unmatched.
Brainz brainz_of(std::shared_ptr<const AlbumRelease> release, const Track& track) {
    Brainz made;

    made.track = matched(*release, track);
    made.state = made.track ? Brainz::State::found : Brainz::State::unmatched;
    made.release = std::move(release);

    return made;
}

// What MusicBrainz says `one` should hold in the tag of `key` (one of `brainz_keys`); empty when it
// was not found or says nothing of it.
std::string brainz_value(const Brainz& one, std::string_view key) {
    if (one.state != Brainz::State::found || one.release == nullptr || !one.track || *one.track >= one.release->tracks.size()) return {};

    return value_of(*one.release, one.release->tracks[*one.track], key);
}

// Whether `value` of the tag of `key` agrees with MusicBrainz for `one`: it is what MusicBrainz
// says, both in the normal form NFC (`tal::text::composed`), so that "é" written as e and its
// accent is "é"; an ISRC is any of its recording's (written in any of its forms); a disc left empty
// agrees with a release of one disc. Where MusicBrainz says nothing, all agrees.
bool brainz_agrees(const Brainz& one, std::string_view key, std::string_view value) {
    const std::string said = brainz_value(one, key);

    if (said.empty()) return true;

    if (key == "tags.isrc") {
        const std::vector<std::string>& codes = one.release->tracks[*one.track].isrcs;

        return std::find(codes.begin(), codes.end(), isrc_plain(value)) != codes.end();
    }

    if (key == "tags.disc" && value.empty()) return one.release->discs == 1;

    return tal::text::composed(value) == tal::text::composed(said);
}

// The page of MusicBrainz of the `kind` ("recording", "release", "release-group", "artist")
// numbered `id`.
std::string brainz_address(std::string_view kind, std::string_view id) { return "https://musicbrainz.org/" + std::string{kind} + "/" + std::string{id}; }

// A keeper of at most `most` releases.
Releases::Releases(std::size_t most) : most_(most) {}

// The releases of `text` in place of those kept; false, keeping them, when it is not
// musicbrainz.json.
bool Releases::read(std::string_view text) {
    std::vector<Kept> made;

    try {
        const tal::json::Value whole = tal::json::parsed(text);
        const tal::json::Value* list = whole.kind() == tal::json::Kind::object ? whole.find("releases") : nullptr;

        if (list == nullptr || list->kind() != tal::json::Kind::array) return false;

        for (std::size_t at = 0; at < list->size(); ++at) {
            const tal::json::Value& one = list->at(at);
            const tal::json::Value* id = one.kind() == tal::json::Kind::object ? one.find("id") : nullptr;
            const tal::json::Value* when = one.kind() == tal::json::Kind::object ? one.find("when") : nullptr;

            if (id == nullptr || id->kind() != tal::json::Kind::string || id->string().empty() || when == nullptr || when->kind() != tal::json::Kind::integer) return false;

            const std::optional<std::chrono::system_clock::time_point> moment = moment_of(std::chrono::milliseconds{when->integer()});

            if (!moment) return false;

            Kept kept{id->string(), Fetched{nullptr, *moment}};

            if (const tal::json::Value* release = one.find("release")) {
                std::optional<AlbumRelease> read = release_read(*release);

                if (!read) return false;

                kept.fetched.release = std::make_shared<const AlbumRelease>(std::move(*read));
            }

            made.push_back(std::move(kept));
        }
    } catch (const tal::Trouble&) {
        return false;
    }

    kept_ = std::move(made);

    return true;
}

// The releases kept, as musicbrainz.json: each number with the time it was fetched and its
// release, none for a number MusicBrainz did not know.
std::string Releases::written() const {
    tal::json::Value made = tal::json::Value::object();
    tal::json::Value list = tal::json::Value::array();

    for (const Kept& one : kept_) {
        tal::json::Value each = tal::json::Value::object();

        each.put("id", one.id);
        each.put("when", millis(one.fetched.when));

        if (one.fetched.release != nullptr) each.put("release", release_saved(*one.fetched.release));

        list.push(std::move(each));
    }

    made.put("version", releases_version);
    made.put("releases", std::move(list));

    return tal::json::written(made, true);
}

// Keeps the releases in `file` through `files` from now on, written after every change.
void Releases::keep(tal::Port<tal::fs::Files> files, tal::Path file) {
    files_ = std::move(files);
    file_ = std::move(file);
    keeping_ = true;
}

// The release kept for `id` while it is fresh at `now`: fetched within 30 days, or within a day
// when MusicBrainz did not know it; none else.
const Releases::Fetched* Releases::find(const std::string& id, std::chrono::system_clock::time_point now) const {
    for (const Kept& one : kept_) {
        if (one.id != id) continue;

        const auto fresh = one.fetched.release != nullptr ? std::chrono::duration_cast<std::chrono::system_clock::duration>(fresh_found) : std::chrono::duration_cast<std::chrono::system_clock::duration>(fresh_missing);

        return now - one.fetched.when < fresh ? &one.fetched : nullptr;
    }

    return nullptr;
}

// Keeps `release` (none when MusicBrainz does not know `id`) as fetched at `now`, in place of what
// was kept of `id`; the oldest go past the most.
void Releases::put(const std::string& id, std::optional<AlbumRelease> release, std::chrono::system_clock::time_point now) {
    std::erase_if(kept_, [&id](const Kept& one) { return one.id == id; });
    kept_.push_back(Kept{id, Fetched{release ? std::make_shared<const AlbumRelease>(std::move(*release)) : nullptr, now}});

    if (kept_.size() > most_) {
        std::stable_sort(kept_.begin(), kept_.end(), [](const Kept& one, const Kept& other) { return one.fetched.when < other.fetched.when; });
        kept_.erase(kept_.begin(), kept_.begin() + static_cast<std::ptrdiff_t>(kept_.size() - most_));
    }

    save();
}

// Writes the releases to their file, if kept, one write at a time.
void Releases::save() {
    if (!keeping_) return;

    if (saving_) {
        again_ = true;

        return;
    }

    saving_ = true;
    scope_.run(write_releases());
}

// Writes the releases to their file, in a folder made when missing, again for as long as they
// changed meanwhile; a write that fails waits for the next change.
tal::Task<void> Releases::write_releases() {
    do {
        again_ = false;

        const std::string text = written();

        try {
            try {
                const tal::Path folder = file_.parent();
                tal::Task<void> making = files_->make(folder);

                co_await std::move(making);
            } catch (const tal::Trouble&) {
            }

            tal::Task<void> writing = files_->write(file_, tal::bytes(text));

            co_await std::move(writing);
        } catch (const tal::Trouble&) {
        }
    } while (again_);

    saving_ = false;
}

}
