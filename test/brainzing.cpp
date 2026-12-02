#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/executor.hpp"
#include "tal/json.hpp"
#include "tal/net.hpp"
#include "tal/path.hpp"
#include "tal/trouble.hpp"

#include "tal/testing.hpp"

#include "albums.hpp"
#include "brainz.hpp"
#include "desk.hpp"
#include "inquiry.hpp"
#include "music.hpp"
#include "sources.hpp"

// W4c: MusicBrainz in the card of properties. A track matched to its release by its recording,
// else by its disc and number; what the release says of it as the tags hold it, and which tags
// agree; the releases kept in musicbrainz.json while they are fresh; a release read with its date,
// label, catalogue number and the ISRCs of its recordings.

namespace {

using namespace std::chrono_literals;
using twa::AlbumRelease;
using twa::Brainz;
using twa::Released;
using twa::Releases;
using twa::Track;
using twa::trial::Desk;

// A release of two discs: the first with two tracks (the second recording twice, as on a release
// with a bonus take), the second with one.
[[nodiscard]] AlbumRelease two_discs() {
    AlbumRelease made;

    made.source = "musicbrainz";
    made.id = "r-1";
    made.group_id = "g-1";
    made.title = "Nokturny";
    made.artist = "Fryderyk Chopin";
    made.artist_id = "a-1";
    made.date = "1996-03-01";
    made.year = 1996;
    made.first_year = 1990;
    made.label = "Deutsche Grammophon";
    made.catalog = "447 096-2";
    made.country = "DE";
    made.medium = "CD";
    made.discs = 2;
    made.tracks = {Released{1, 1, "Nokturn b-moll", "Maria João Pires", 312s, "rec-1", {"DEF069612345", "DEF069600001"}}, Released{1, 2, "Nokturn Es-dur", "Maria João Pires", 270s, "rec-2", {}},
                   Released{2, 1, "Nokturn Es-dur", "Maria João Pires", 271s, "rec-2", {}}};

    return made;
}

// A track of the release r-1 as its tags say it: its recording, disc and number.
[[nodiscard]] Track track_of(std::string recording, std::optional<int> disc, std::optional<int> number) {
    Track made;

    made.release_id = "r-1";
    made.recording_id = std::move(recording);
    made.disc = disc;
    made.number = number;

    return made;
}

}

TRIAL("MusicBrainz: a track matched by its recording, else by its disc and number") {
    const AlbumRelease release = two_discs();

    SAME(twa::matched(release, track_of("rec-1", std::nullopt, std::nullopt)), std::optional<std::size_t>{0});
    SAME(twa::matched(release, track_of("rec-2", 2, 1)), std::optional<std::size_t>{2});
    SAME(twa::matched(release, track_of("rec-2", std::nullopt, 2)), std::optional<std::size_t>{1});
    SAME(twa::matched(release, track_of("rec-2", std::nullopt, std::nullopt)), std::optional<std::size_t>{});
    SAME(twa::matched(release, track_of("rec-merged", 1, 2)), std::optional<std::size_t>{1});
    SAME(twa::matched(release, track_of("", 3, 1)), std::optional<std::size_t>{});
    SAME(twa::matched(release, track_of("rec-9", 1, 7)), std::optional<std::size_t>{});
}

TRIAL("MusicBrainz: what a release says of a track as the tags hold it, and what agrees") {
    const auto release = std::make_shared<const AlbumRelease>(two_discs());
    const Brainz first = twa::brainz_of(release, track_of("rec-1", 1, 1));
    const Brainz bonus = twa::brainz_of(release, track_of("rec-2", 2, 1));
    const Brainz lost = twa::brainz_of(release, track_of("rec-9", 1, 7));

    OUGHT(first.state == Brainz::State::found);
    OUGHT(lost.state == Brainz::State::unmatched);
    SAME(twa::brainz_value(first, "tags.title"), std::string{"Nokturn b-moll"});
    SAME(twa::brainz_value(first, "tags.artist"), std::string{"Maria João Pires"});
    SAME(twa::brainz_value(first, "tags.album"), std::string{"Nokturny"});
    SAME(twa::brainz_value(first, "tags.album_artist"), std::string{"Fryderyk Chopin"});
    SAME(twa::brainz_value(first, "tags.track"), std::string{"1/2"});
    SAME(twa::brainz_value(bonus, "tags.track"), std::string{"1/1"});
    SAME(twa::brainz_value(bonus, "tags.disc"), std::string{"2/2"});
    SAME(twa::brainz_value(first, "tags.date"), std::string{"1996-03-01"});
    SAME(twa::brainz_value(first, "tags.label"), std::string{"Deutsche Grammophon"});
    SAME(twa::brainz_value(first, "tags.catalog"), std::string{"447 096-2"});
    SAME(twa::brainz_value(first, "tags.isrc"), std::string{"DEF069612345"});
    SAME(twa::brainz_value(first, "tags.genre"), std::string{});
    SAME(twa::brainz_value(lost, "tags.title"), std::string{});

    OUGHT(twa::brainz_agrees(first, "tags.title", "Nokturn b-moll"));
    OUGHT(!twa::brainz_agrees(first, "tags.title", "Nokturn B-moll"));
    OUGHT(twa::brainz_agrees(first, "tags.artist", "Maria Joa\u0303o Pires"));
    OUGHT(!twa::brainz_agrees(first, "tags.artist", "Maria Joao Pires"));
    OUGHT(!twa::brainz_agrees(first, "tags.date", "1996"));
    OUGHT(twa::brainz_agrees(first, "tags.isrc", "de-f06-96-00001"));
    OUGHT(!twa::brainz_agrees(first, "tags.isrc", "DEF069699999"));
    OUGHT(!twa::brainz_agrees(first, "tags.disc", ""));
    OUGHT(twa::brainz_agrees(bonus, "tags.isrc", "anything"));
    OUGHT(twa::brainz_agrees(lost, "tags.title", "anything"));

    AlbumRelease single = two_discs();

    single.discs = 1;
    single.tracks.pop_back();

    const Brainz one_disc = twa::brainz_of(std::make_shared<const AlbumRelease>(single), track_of("rec-1", std::nullopt, 1));

    OUGHT(twa::brainz_agrees(one_disc, "tags.disc", ""));
    OUGHT(!twa::brainz_agrees(one_disc, "tags.disc", "2/2"));
    SAME(twa::brainz_address("release-group", "g-1"), std::string{"https://musicbrainz.org/release-group/g-1"});
}

TRIAL("MusicBrainz: releases kept fresh for 30 days, unknown ones for a day, the oldest dropped; written and read back") {
    const tal::Loop loop;
    Releases releases{2};
    const auto start = std::chrono::system_clock::time_point{std::chrono::hours{24 * 365 * 50}};

    releases.put("r-1", two_discs(), start);
    releases.put("r-0", std::nullopt, start);

    OUGHT(releases.find("r-1", start + std::chrono::hours{24 * 30 - 1}) != nullptr);
    OUGHT(releases.find("r-1", start + std::chrono::hours{24 * 30}) == nullptr);
    OUGHT(releases.find("r-0", start + 23h) != nullptr && releases.find("r-0", start + 23h)->release == nullptr);
    OUGHT(releases.find("r-0", start + 24h) == nullptr);
    OUGHT(releases.find("r-9", start) == nullptr);

    Releases again;

    OUGHT(again.read(releases.written()));
    SAME(again.written(), releases.written());
    OUGHT(again.find("r-1", start) != nullptr && *again.find("r-1", start)->release == two_discs());
    OUGHT(!again.read("{\"releases\": [{\"id\": \"r-1\"}]}"));
    OUGHT(!again.read("{\"releases\": [{\"id\": \"r-1\", \"when\": 1, \"release\": {}}]}"));
    OUGHT(!again.read("not json"));
    SAME(again.size(), std::size_t{2});

    releases.put("r-2", std::nullopt, start + 1h);

    SAME(releases.size(), std::size_t{2});
    OUGHT(releases.find("r-1", start + 2h) == nullptr);
    OUGHT(releases.find("r-0", start + 2h) != nullptr);
    OUGHT(releases.find("r-2", start + 2h) != nullptr);

    releases.put("r-2", two_discs(), start + 3h);

    SAME(releases.size(), std::size_t{2});
    OUGHT(releases.find("r-2", start + 4h)->release != nullptr);
}

TRIAL("MusicBrainz: a release read with its date, label, catalogue number and the ISRCs of its recordings") {
    Desk desk;
    using Line = twa::trial::ScriptedWeb::Line;

    desk.web->script = {
        Line{"/ws/2/release/r-1?", 200,
             R"({"id": "r-1", "title": "Nokturny", "date": "1996-03-01", "country": "DE", "artist-credit": [{"name": "Fryderyk Chopin", "artist": {"id": "a-1"}}],
                 "release-group": {"id": "g-1", "first-release-date": "1990"}, "label-info": [{"catalog-number": "447 096-2", "label": {"name": "Deutsche Grammophon"}}, {"catalog-number": "x"}],
                 "media": [{"position": 1, "format": "CD", "tracks": [{"position": 1, "title": "Nokturn b-moll", "length": 312400, "artist-credit": [{"name": "Maria João Pires"}],
                            "recording": {"id": "rec-1", "isrcs": ["DEF069612345", 7]}}]}]})"},
        Line{"/ws/2/release/r-404?", 404, "{}"},
    };

    twa::MusicBrainzSource source;
    const std::optional<AlbumRelease> got = tal::wait(desk.loop, source.released("r-1"));

    OUGHT(got.has_value());
    SAME(got->date, std::string{"1996-03-01"});
    SAME(got->year, std::optional<int>{1996});
    SAME(got->label, std::string{"Deutsche Grammophon"});
    SAME(got->catalog, std::string{"447 096-2"});
    SAME(got->tracks.front().isrcs, std::vector<std::string>{"DEF069612345"});
    OUGHT(desk.web->asked.front().url.text().find("inc=recordings+artist-credits+release-groups+labels+isrcs") != std::string::npos);
    OUGHT(twa::release_read(twa::release_saved(*got)) == got);

    bool unknown = false;

    try {
        (void)tal::wait(desk.loop, source.released("r-404"));
    } catch (const tal::Trouble& why) {
        unknown = why.code() == 404;
    }

    OUGHT(unknown);
}
