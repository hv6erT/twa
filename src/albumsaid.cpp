#include "albumsaid.hpp"

#include <chrono>

#include "mediasaid.hpp"
#include "said.hpp"

// What speaks for an album the sources give, in words: its edition in a line and each piece of
// evidence (`AlbumWeighing`) with how much it weighs, as the window of what comes in shows them.
namespace twa {

namespace {

// The weights of a piece of evidence from which it speaks strongly or at all, for or against.
constexpr double strongly_for = 10.0;
constexpr double for_it = 1.4;
constexpr double against_it = 0.7;
constexpr double strongly_against = 0.1;

// The weights of the titles of the album (`album_weighed`): the same, its main part the same,
// alike; less than even is another.
constexpr double title_same = 10.0;
constexpr double title_main = 5.0;
constexpr double title_alike = 3.0;

// The weights of the artist: the same, alike.
constexpr double artist_same = 5.0;
constexpr double artist_alike = 1.5;

}

// How much `factor` (a likelihood ratio) speaks: 2 strongly for, 1 for, 0 neither, -1 against, -2
// strongly against.
int weight_of(double factor) {
    if (factor >= strongly_for) return 2;

    if (factor > for_it) return 1;

    if (factor <= strongly_against) return -2;

    return factor < against_it ? -1 : 0;
}

// `weight` (`weight_of`) as an arrow: "▲ mocno", "▲", "—", "▼", "▼ mocno".
std::string weight_said(int weight) {
    switch (weight) {
        case 2: return said::intake::ev_strong_up();
        case 1: return said::intake::ev_up();
        case -1: return said::intake::ev_down();
        case -2: return said::intake::ev_strong_down();
        default: return said::intake::ev_even();
    }
}

// The album `group` as a line: "Artist – Title (Year)".
std::string group_said(const AlbumGroup& group) {
    return (group.artist.empty() ? std::string{} : group.artist + " – ") + group.title + (group.year ? " (" + std::to_string(*group.year) + ")" : std::string{});
}

// The edition `one` in a line: its medium (and discs), its country and year, its tracks and their
// length together, and how many lengths of the files `weighing` found near, with the tracks it
// has more and the files it has not: "CD · GB 1997 · 12 utworów · 53:21 · długości 12 z 12".
std::string edition_said(const AlbumRelease& one, const AlbumWeighing& weighing) {
    std::vector<std::string> parts;
    std::chrono::milliseconds length{};
    bool timed = !one.tracks.empty();

    if (!one.medium.empty()) parts.push_back(one.medium + (one.discs > 1 ? " ×" + std::to_string(one.discs) : std::string{}));

    const std::string when = one.country + (one.country.empty() || !one.year ? "" : " ") + (one.year ? std::to_string(*one.year) : std::string{});

    if (!when.empty()) parts.push_back(when);

    parts.push_back(said::shelf::tracks(one.tracks.size(), std::to_string(one.tracks.size())));

    for (const Released& track : one.tracks) {
        if (!track.length) timed = false;
        else length += *track.length;
    }

    if (timed) parts.push_back(clocked(length));

    if (weighing.timed > 0) {
        std::string lengths = said::intake::edition_lengths(std::to_string(weighing.near), std::to_string(weighing.timed));

        if (weighing.missing > 0) lengths += ", " + said::intake::edition_surplus(std::to_string(weighing.missing));

        if (weighing.extra > 0) lengths += ", " + said::intake::edition_alien(std::to_string(weighing.extra));

        parts.push_back(lengths);
    }

    std::string made;

    for (const std::string& part : parts) made += (made.empty() ? "" : " · ") + part;

    return made;
}

// What speaks for `one` and against it in words, by its weighing `weighing` against the album on
// the disk (`clues`): the numbers in the tags, the table of the disc, AcoustID, the lengths, the
// count, the titles of the tracks, the title of the album, the artist, the year, the discs, the
// marks of the edition and the status; the title and the year said even when the disk has none,
// the rest only when they weigh anything.
std::vector<Evidence> album_evidence(const AlbumClues& clues, const AlbumRelease& one, const AlbumWeighing& weighing) {
    std::vector<Evidence> made;
    const auto add = [&made](std::string what, std::string text, double factor) { made.push_back(Evidence{std::move(what), std::move(text), weight_of(factor)}); };

    if (weighing.by_ids != 1.0) add(said::intake::ev_tags(), weighing.tagged ? said::intake::ev_tags_release() : weighing.by_ids > 1.0 ? said::intake::ev_tags_in() : said::intake::ev_tags_out(), weighing.by_ids);

    if (weighing.by_disc != 1.0) add(said::intake::ev_disc(), weighing.read ? said::intake::ev_disc_in() : said::intake::ev_disc_out(), weighing.by_disc);

    if (clues.printed > 0) add(said::intake::ev_heard(), said::intake::ev_heard_said(std::to_string(weighing.heard), std::to_string(clues.printed)), weighing.by_heard);

    if (weighing.timed > 0) {
        std::string text = said::intake::ev_lengths_said(std::to_string(weighing.near), std::to_string(weighing.timed));

        if (weighing.missing > 0) text += ", " + said::intake::edition_surplus(std::to_string(weighing.missing));

        if (weighing.extra > 0) text += ", " + said::intake::edition_alien(std::to_string(weighing.extra));

        add(said::intake::ev_lengths(), std::move(text), weighing.by_lengths);
    }

    if (!clues.tracks.empty()) {
        const std::string mine = std::to_string(clues.tracks.size());

        add(said::intake::ev_count(), weighing.count_fit == CountFit::same ? said::intake::ev_count_same(mine) : said::intake::ev_count_other(mine, std::to_string(one.tracks.size())), weighing.by_count);
    }

    if (weighing.titled > 0) add(said::intake::ev_titles(), said::intake::ev_titles_said(std::to_string(weighing.alike), std::to_string(weighing.titled)), weighing.by_tracks);

    {
        std::string text = said::intake::ev_none();

        if (!clues.album.empty()) {
            if (weighing.by_title >= title_same) text = said::intake::ev_same();
            else if (weighing.by_title >= title_main) text = said::intake::ev_main();
            else if (weighing.by_title >= title_alike) text = said::intake::ev_alike();
            else if (weighing.by_title >= 1.0) text = said::intake::ev_neutral();
            else text = said::intake::ev_other();
        }

        add(said::intake::ev_album(), std::move(text), weighing.by_title);
    }

    if (weighing.by_artist != 1.0) {
        const std::string text = weighing.by_artist >= artist_same ? said::intake::ev_same() : weighing.by_artist >= artist_alike ? said::intake::ev_alike() : said::intake::ev_other();

        add(said::intake::ev_artist(), text, weighing.by_artist);
    }

    {
        std::string text = said::intake::ev_none();
        const std::string theirs = one.year ? std::to_string(*one.year) : std::string{};

        if (clues.year) {
            const std::string mine = std::to_string(*clues.year);

            switch (weighing.year_fit) {
                case ReleaseYearFit::same: text = said::intake::ev_year_same(mine); break;
                case ReleaseYearFit::first: text = said::intake::ev_year_first(mine); break;
                case ReleaseYearFit::near: text = said::intake::ev_year_near(mine); break;
                case ReleaseYearFit::other: text = said::intake::ev_year_other(mine, theirs); break;
                case ReleaseYearFit::none: text = mine; break;
            }
        }

        add(said::intake::ev_year(), std::move(text), weighing.by_year);
    }

    if (weighing.by_discs != 1.0) {
        const std::string mine = std::to_string(clues.discs);

        add(said::intake::ev_discs(), weighing.by_discs > 1.0 ? said::intake::ev_count_same(mine) : said::intake::ev_count_other(mine, std::to_string(one.discs)), weighing.by_discs);
    }

    if (weighing.by_edition != 1.0) {
        const std::string text = weighing.by_edition > 1.0 ? said::intake::ev_edition_same() : clues.marks.empty() ? said::intake::ev_edition_marked() : said::intake::ev_edition_other();

        add(said::intake::ev_edition(), text, weighing.by_edition);
    }

    if (weighing.by_status != 1.0) add(said::intake::ev_status(), one.status, weighing.by_status);

    return made;
}

}
