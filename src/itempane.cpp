#include "itempane.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <initializer_list>
#include <utility>

#include "tal/clock.hpp"
#include "tal/document.hpp"
#include "tal/key.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"
#include "tal/window.hpp"

#include "albumsaid.hpp"
#include "countrynames.hpp"
#include "episodes.hpp"
#include "bookshelf.hpp"
#include "comics.hpp"
#include "comicshelf.hpp"
#include "evidence.hpp"
#include "forms.hpp"
#include "mediasaid.hpp"
#include "options.hpp"
#include "said.hpp"
#include "seeking.hpp"
#include "seeksections.hpp"
#include "shelving.hpp"
#include "spinner.hpp"
#include "suggestions.hpp"
#include "tidying.hpp"
#include "web.hpp"

// The right part of the window of what comes into a library (`IntakeForm`): the item under the
// cursor in a view that scrolls, its head at the top (`PaneHead`), standing above the view in one
// line once it is scrolled away (`PaneBar`), then its sections one under another, each a column of
// lines under a heading (`Section`), its files last but what it is furnished with (`FilesSection`).
namespace twa {

namespace {

// Whether the item `one` is a whole series coming in: a folder of seasons with their episodes,
// recognized by its first episode (`Recognition::foldered`).
bool whole_series(const Intake::Item& one) { return one.kept == Kept::none && one.foldered && one.known.episodes > 0; }

// The names of `relative`, a path under a root parted by "/".
std::vector<std::string> parts_of(const std::string& relative) {
    std::vector<std::string> made;
    std::size_t at = 0;

    while (at <= relative.size()) {
        const std::size_t end = std::min(relative.find('/', at), relative.size());

        if (end > at) made.push_back(relative.substr(at, end - at));

        at = end + 1;
    }

    return made;
}

// `text` in capital letters, of the Latin ones.
std::string upper(std::string text) {
    for (char& one : text)
        if (one >= 'a' && one <= 'z') one = static_cast<char>(one - 'a' + 'A');

    return text;
}

// `text` at most `wide` cells wide: as it is, or its start and its end with "…" between them.
std::string fitted(const std::string& text, int wide) {
    if (tal::text::width(text) <= wide || wide < 3) return text;

    std::vector<std::string> letters;

    for (std::size_t at = 0; at < text.size();) {
        const std::size_t from = at;

        if (!tal::text::decoded(text, at)) break;

        letters.push_back(text.substr(from, at - from));
    }

    const std::size_t head = static_cast<std::size_t>(wide - 1) / 2;
    const std::size_t tail = static_cast<std::size_t>(wide - 1) - head;
    std::string made;

    for (std::size_t at = 0; at < head && at < letters.size(); ++at) made += letters[at];

    made += "…";

    for (std::size_t at = letters.size() > tail ? letters.size() - tail : 0; at < letters.size(); ++at) made += letters[at];

    return made;
}

// `text` and spaces after it, `wide` cells in all.
std::string padded(std::string text, int wide) {
    const int now = tal::text::width(text);

    if (now < wide) text.append(static_cast<std::size_t>(wide - now), ' ');

    return text;
}

// The share of the candidate `which` of what the sources said, in hundredths: "84%".
std::string share_said(const Consulted& said, std::size_t which) {
    const double share = which < said.judged.certainties.size() ? said.judged.certainties[which] : 0.0;

    return std::to_string(std::lround(share * 100.0)) + "%";
}

// How wide the names of files go in the detail, at most.
constexpr int most_named = 28;

// How many files the detail lists, at most; and how high the picture of its head goes.
constexpr std::size_t most_files = 8;
constexpr int head_high = 8;

// The endings of pictures shown as an item's own.
constexpr std::array<std::string_view, 4> picture_endings{"jpg", "jpeg", "png", "webp"};

// The name of the library of the other kind: of music for one of films, and back.
std::string other_library(Holding holding) { return holding == Holding::films ? said::intake::music_library() : said::intake::films_library(); }

// What the file named `name` an item lacks says as a chip: "brak plakatu", "brak opisu".
std::string lacking_said(const std::string& name) {
    if (name == "poster.jpg") return said::review::lacks_poster();

    if (name == "fanart.jpg") return said::review::lacks_fanart();

    if (name == "cover.jpg") return said::review::lacks_cover();

    if (name == "album.nfo") return said::review::lacks_album();

    if (name == "artist.nfo") return said::review::lacks_artist();

    if (name == lacking_narrator) return said::review::lacks_narrator();

    if (name.ends_with(".opf")) return said::review::lacks_opf(name);

    return said::review::lacks_description();
}

// The folders of the item `one` that are not needed, as "Subs/", each once: those that go whole and
// those its subtitles leave, under the item's folder.
std::vector<std::string> nested_folders(const Intake::Item& one) {
    std::vector<std::string> made;

    const auto named = [&made, &one](const tal::Path& folder) {
        const std::string name = under(one.entry.where, folder) + "/";

        if (std::find(made.begin(), made.end(), name) == made.end()) made.push_back(name);
    };

    for (const tal::Path& folder : one.nested.aside) named(folder);

    for (const auto& [from, to] : one.nested.subtitles) named(from.parent());

    return made;
}

// The numbers of tracks `missing` or held twice as a chip says them: "3", "3, 5", a track of an
// album of many discs with its disc ("2-3"); at most `most_said` of them, then "…".
std::string numbers_said(const std::vector<std::pair<int, int>>& numbers, bool discs) {
    constexpr std::size_t most_said = 3;
    std::string made;

    for (std::size_t at = 0; at < numbers.size() && at < most_said; ++at)
        made += (made.empty() ? "" : ", ") + (discs ? std::to_string(numbers[at].first) + "-" : std::string{}) + std::to_string(numbers[at].second);

    return made + (numbers.size() > most_said ? ", …" : "");
}

// The chips of an album whose tracks do not keep their order (W10e): "nr 3 dwa razy" (its gaps the
// suggestions tell, W12c).
std::vector<std::string> order_said(const AlbumOrder& order) {
    std::vector<std::string> made;
    const bool discs = order.discs > 1;

    if (!order.repeated.empty()) made.push_back(said::review::repeated(numbers_said(order.repeated, discs)));

    return made;
}

// The chips of a recording whose parts do not keep their order: those it misses, those it has
// twice.
std::vector<std::string> parts_said(const AlbumOrder& order) {
    std::vector<std::string> made;
    const bool discs = order.discs > 1;

    if (!order.missing.empty()) made.push_back(said::review::missing_parts(numbers_said(order.missing, discs)));

    if (!order.repeated.empty()) made.push_back(said::review::repeated_parts(numbers_said(order.repeated, discs)));

    return made;
}

// The format of a track at `place` as a chip says it: its ending in capitals ("FLAC").
std::string format_said(const std::string& place) {
    const std::size_t dot = place.rfind('.');

    return dot == std::string::npos ? std::string{} : upper(place.substr(dot + 1));
}

// The chips of the tracks of an album in two formats (W10e): one for each of at most two ("Wódka
// w FLAC i MP3"), else how many there are.
std::vector<std::string> twins_said(const AlbumOrder& order) {
    constexpr std::size_t most_named_twins = 2;

    if (order.twins.size() > most_named_twins) return {said::review::twins(order.twins.size(), std::to_string(order.twins.size()))};

    std::vector<std::string> made;

    for (const TrackTwin& twin : order.twins) made.push_back(said::review::twin(twin.title, format_said(twin.better), format_said(twin.worse)));

    return made;
}

// The chips of the item `one` (at `item` of `intake`, where it stands `bound`), in place of a
// sentence of where it stands: first what it is out of the rules by under review (`Flaw`, each
// saying what is wrong); then what it is (a film, a series with how many episodes, an album); then
// what it waits for, standing out: that it is being recognized (busy, after the spinner's `frame`),
// why it stays out (and no more chips then), that it meets what is there, that it is unknown or the
// sources are unsure, how many files of its series have no number, that it goes where another
// goes, that it is named by hand; then of a film its picture (the tier and the codec), HDR (lit),
// its sound and subtitles by language and its length (not of a whole series); of an album its
// format, its tracks, their length and the source of the edition chosen with its share; last the
// source that named it with its share.
std::vector<SheetChip> chips_of(const Intake& intake, std::size_t item, Bound bound, std::string_view frame) {
    const Intake::Item& one = intake.items()[item];
    const Holding holding = intake.library().holding;
    std::vector<SheetChip> made;

    if (one.flaws.empty() && !one.known.misdescribed.empty()) made.push_back({said::review::misdescribed(), false, true});

    for (const Flaw flaw : one.flaws) {
        switch (flaw) {
            case Flaw::misplaced: made.push_back({said::review::misplaced(), false, true}); break;
            case Flaw::misdescribed: made.push_back({said::review::misdescribed(), false, true}); break;
            case Flaw::junk:
                if (one.kept == Kept::none) made.push_back({said::review::junk(), false, true});
                break;
            case Flaw::nested:
                for (const std::string& folder : nested_folders(one)) made.push_back({said::review::nested(folder), false, true});
                break;
            case Flaw::narrow:
                made.push_back({holding == Holding::films ? said::review::small_poster(std::to_string(one.narrowest)) : said::review::small_cover(std::to_string(one.narrowest)), false, true});
                break;
            case Flaw::missing:
                for (const std::string& name : one.lacking) made.push_back({lacking_said(name), false, true});

                if (one.known.comics) made.push_back({one.known.comics->all.size() > 1 ? said::comics::bare_files(std::to_string(one.describing.bare)) : said::comics::bare_file(), false, true});
                break;
            case Flaw::uneven:
                if (one.known.comics) {
                    for (std::string chip : unevenness_said(comic_gaps(comics_of(one.known)))) made.push_back({std::move(chip), false, true});

                    break;
                }

                for (std::string chip : of_books(holding) ? parts_said(one.known.order) : order_said(one.known.order)) made.push_back({std::move(chip), false, true});
                break;
            case Flaw::broken: break;
            case Flaw::cut:
                if (one.whole) made.push_back({said::review::cut_short(one.known.length, clock_of(*one.whole)), false, true});
                break;
            case Flaw::twice: made.push_back({said::review::same_book(one.same_at), false, true}); break;
            case Flaw::tags:
                // Files without a description are told by the chip of what they lack.
                if (one.known.comics && std::find(one.flaws.begin(), one.flaws.end(), Flaw::missing) != one.flaws.end() && one.describing.says.size() <= one.describing.bare) break;

                made.push_back({holding == Holding::audiobooks ? said::review::other_tags() : holding == Holding::comics ? said::comics::other_told() : said::review::other_package(), false, true});
                break;
            case Flaw::twin:
                for (std::string chip : twins_said(one.known.order)) made.push_back({std::move(chip), false, true});
                break;
        }
    }

    switch (one.kept) {
        case Kept::blocked:
        case Kept::junk: made.push_back({ground_said(one.vetted.ground), true}); return made;
        case Kept::kind: made.push_back({holding == Holding::comics ? said::comics::not_comic() : of_books(holding) ? said::intake::not_book() : holding == Holding::films ? said::intake::not_film() : said::intake::not_album(), true}); return made;
        case Kept::loose: made.push_back({ground_said(one.vetted.ground)}); return made;
        case Kept::none: break;
    }

    if (holding == Holding::films) made.push_back({one.known.form() == twa::Form::series ? said::intake::series_chip() : said::intake::film_chip()});
    else if (one.known.book && one.known.albums == 0) made.push_back({holding == Holding::audiobooks ? said::intake::audiobook_chip() : said::intake::ebook_chip()});
    else if (one.known.comics && one.known.albums == 0) made.push_back({said::comics::chip()});
    else if (one.album) made.push_back({said::intake::album_chip()});

    if (whole_series(one)) made.push_back({said::shelf::episodes(one.known.episodes, std::to_string(one.known.episodes))});

    const std::size_t unnumbered = intake.unnumbered(item).size();

    if (intake.waiting(item)) made.push_back({std::string{frame} + " " + said::intake::waiting_chip(), false, false, {}, true});
    else if (bound == Bound::clash) made.push_back({said::intake::clash_chip(), false, true});
    else if (bound == Bound::deciding && !one.picked && !one.manual && one.known.target.empty()) made.push_back({said::intake::unknown_chip(), false, true});
    else if (bound == Bound::deciding) made.push_back({said::intake::uncertain_chip(), false, true});

    if (unnumbered > 0) made.push_back({said::intake::unnumbered_chip(unnumbered, std::to_string(unnumbered)), false, true});

    if (intake.twin(item)) made.push_back({said::intake::twin_chip(), false, true});

    if (one.manual) made.push_back({said::intake::manual_chip()});

    if (one.alone) made.push_back({said::intake::alone_chip(std::to_string(*one.alone)), false, false, {}, false, true});

    if (one.remembered) made.push_back({said::intake::remembered_chip(), false, false, {}, false, true});

    if (one.release && !one.known.comics) {
        const Release& release = *one.release;
        const std::string tier = resolution_tier(release) >= 0 ? resolution_said(release) : std::string{};
        const std::string codec = upper(release.codec);
        const auto languages = [](const std::vector<std::string>& all) {
            std::string joined;

            for (const std::string& language : all)
                if (!language.empty()) joined += (joined.empty() ? "" : ", ") + upper(language);

            return joined;
        };

        if (!tier.empty() || !codec.empty()) made.push_back({tier + (tier.empty() || codec.empty() ? "" : " ") + codec});

        if (release.hdr) made.push_back({"HDR", true});

        if (const std::string sounds = languages(release.sounds); !sounds.empty()) made.push_back({said::intake::sound_chip(sounds)});

        if (const std::string subtitles = languages(release.subtitles); !subtitles.empty()) made.push_back({said::intake::subtitles_chip(subtitles)});

        if (release.length && !whole_series(one)) made.push_back({clock_of(*release.length)});
    }

    if (!one.known.format.empty()) made.push_back({one.known.format});

    if (one.known.comics) {
        const std::vector<ShelvedVolume>& all = one.known.comics->all;
        const auto broken = static_cast<std::size_t>(std::count_if(all.begin(), all.end(), [](const ShelvedVolume& volume) { return volume.broken; }));

        if (!one.known.length.empty()) made.push_back({one.known.length});

        if (broken > 0) made.push_back({all.size() == 1 ? said::comics::broken() : said::comics::broken_many(broken, std::to_string(broken)), false, true});

        if (one.comic && one.comic->edition && *one.comic->edition < one.comic->heard.editions.size())
            made.push_back({source_named(one.comic->heard.editions[*one.comic->edition].source) + " " + std::to_string(std::lround(one.comic->judged.certainties[*one.comic->edition] * 100.0)) + "%"});

        if (!intake.reviewing() && one.known.albums == 0)
            for (std::string chip : unevenness_said(ComicGaps{{}, {}, comic_gaps(comics_of(one.known)).repeated})) made.push_back({std::move(chip), false, true});

        return made;
    }

    const std::size_t sounds = static_cast<std::size_t>(std::count_if(one.known.inside.begin(), one.known.inside.end(), [](const auto& pair) { return sound(pair.first); }));
    const std::size_t of_release = one.album && one.album->release ? one.album->releases[*one.album->release].tracks.size() : one.release_tracks;

    if (of_books(holding)) {
        const std::size_t parts = static_cast<std::size_t>(std::count_if(one.known.inside.begin(), one.known.inside.end(), [](const auto& pair) { return spoken(pair.first); }));

        if (one.known.albums > 0) made.push_back({said::books::books(one.known.albums, std::to_string(one.known.albums))});
        else if (holding == Holding::audiobooks && parts > 0) made.push_back({said::intake::parts_chip(parts, std::to_string(parts))});

        if (one.known.albums == 0 && !one.known.length.empty()) made.push_back({one.known.length});

        return made;
    }

    if (sounds > 0 && of_release > sounds) made.push_back({said::review::release_tracks(std::to_string(sounds), std::to_string(of_release))});
    else if (sounds > 0) made.push_back({said::shelf::tracks(sounds, std::to_string(sounds))});

    // Under review the suggestions tell what is missing; coming in, its playlist does.
    if (!intake.reviewing() && of_release == 0 && one.known.order.absent > 0) made.push_back({said::review::missing_chip(std::to_string(one.known.order.absent)), false, true});

    if (one.album && !one.album->clues.tracks.empty()) {
        const std::vector<Track>& tracks = one.album->clues.tracks;
        std::chrono::milliseconds length{};

        for (const Track& track : tracks) length += track.length.value_or(std::chrono::milliseconds{});

        if (std::all_of(tracks.begin(), tracks.end(), [](const Track& track) { return track.length.has_value(); })) made.push_back({clocked(length)});

        if (std::all_of(tracks.begin(), tracks.end(), [](const Track& track) { return track.album.empty(); })) made.push_back({said::intake::untagged(), false, true});

        if (one.album->release) {
            for (const AlbumGroup& group : one.album->judged.groups)
                if (std::find(group.editions.begin(), group.editions.end(), *one.album->release) != group.editions.end())
                    made.push_back({source_named(one.album->releases[*one.album->release].source) + " " + std::to_string(std::lround(group.share * 100.0)) + "%"});
        }
    }

    if (one.found.consulted) {
        const std::size_t which = one.picked.value_or(one.found.consulted->judged.best);

        if (which < one.found.consulted->candidates.size()) {
            const Candidate& candidate = one.found.consulted->candidates[which];

            made.push_back({source_named(candidate.source) + " " + share_said(*one.found.consulted, which)});
        }
    }

    return made;
}

// Where the item `one` of `intake` lies, for the line "z …": under the folder it comes from, or
// under the library under review; a folder ends with "/"; of comics lying apart the first and how
// many more.
std::string whence_of(const Intake& intake, const Intake::Item& one) {
    const tal::Path& root = intake.reviewing() ? intake.root() : intake.from();
    const std::string made = under(root, one.entry.where);
    const std::size_t more = !one.foldered && one.known.comics && one.known.comics->all.size() > 1 ? one.known.comics->all.size() - 1 : 0;

    if (more > 0) return one.name + " " + said::comics::and_more(std::to_string(more));

    return (made.empty() ? one.name : made) + (one.foldered ? "/" : "");
}

// Where the item `one` of `intake` (where it stands, `bound`) goes, for the line "do …": its target
// under the library (of a whole series the folder of the series), "bez zmian" for one under review
// that lies in its place, "pod własną nazwą" for one without a target, "—" for one that stays out,
// is being recognized or is a folder of scans not named yet; "✎ " before what is named by hand.
std::string whither_of(const Intake& intake, const Intake::Item& one, Bound bound) {
    if (one.kept != Kept::none || one.found.standing == Standing::waiting || unnamed_scans(one.known)) return "—";

    if (intake.reviewing() && bound != Bound::deciding && one.known.standing == Standing::placed) return said::review::unchanged();

    if (bound == Bound::deciding && !one.picked && !one.manual && one.known.target.empty()) return "—";

    if (one.known.target.empty() || one.known.standing == Standing::unknown) return said::intake::own_name();

    std::string made = one.known.target;

    if (whole_series(one)) made = parts_of(made).front() + "/";
    else if (one.known.comics && made.find('/') == std::string::npos) made += "/";

    return (one.manual ? "✎ " : "") + made;
}

// The facts the head says of the item `one`: of a book its series, when it is of one, and of a
// recording who reads it; of comics who wrote and drew them and their publisher, by the series they
// are named by, of one comic those of its volume, and the numbers its editions give it where they
// differ.
std::vector<HeadFact> facts_of(const Intake::Item& one) {
    std::vector<HeadFact> made;

    if (one.kept != Kept::none || one.known.albums > 0) return made;

    if (one.known.book) {
        const ShelvedBook& book = *one.known.book;

        if (!book.series.empty()) made.push_back({said::intake::series_row(), book.volume.empty() ? book.series : said::intake::series_said(book.series, book.volume), false});

        if (std::any_of(one.known.inside.begin(), one.known.inside.end(), [](const auto& pair) { return spoken(pair.first); }))
            made.push_back({said::intake::narrator_row(), book.narrator.empty() ? said::intake::narrator_none() : book.narrator, book.narrator.empty()});

        return made;
    }

    if (one.known.comics && one.known.albums == 0) {
        std::map<std::string, std::size_t> turned;
        std::string formats;

        for (const ShelvedVolume& volume : one.known.comics->all) {
            if (volume.scans) made.push_back({said::comics::as_row(), said::comics::one_cbz(volume.pages, std::to_string(volume.pages)), false});

            if (volume.cbz) ++turned[volume.format];
        }

        for (const auto& [format, many] : turned) formats += (formats.empty() ? "" : ", ") + std::to_string(many) + " × " + format;

        if (!formats.empty()) made.push_back({said::comics::turning_row(), formats + " → CBZ", false});
    }

    if (!one.known.comics || one.known.comics->all.empty() || !one.comic || !one.comic->edition || *one.comic->edition >= one.comic->heard.editions.size()) return made;

    const ComicEdition& edition = one.comic->heard.editions[*one.comic->edition];
    const ComicVolume* volume = one.known.comics->all.size() == 1 ? volume_of(edition, one.known.comics->all.front().comic) : nullptr;
    const ComicPeople& people = volume != nullptr && !volume->people.empty() ? volume->people : edition.people;
    const std::string& publisher = volume != nullptr && !volume->publisher.empty() ? volume->publisher : edition.publisher;

    for (const auto& [word, names] : {std::pair{said::comics::writer_row(), &people.writers}, std::pair{said::comics::artist_row(), &people.artists}, std::pair{said::comics::authors_row(), &people.authors}})
        if (!names->empty()) made.push_back({word, people_joined(*names), false});

    if (!publisher.empty()) made.push_back({said::comics::publisher_row(), publisher, false});

    if (one.known.comics->all.size() == 1 && one.known.comics->all.front().comic.form == ComicForm::alone) {
        std::string numbers;

        for (const std::string& number : numbers_titled(edition, one.known.comics->all.front().comic)) numbers += (numbers.empty() ? "" : ", ") + number;

        if (!numbers.empty()) made.push_back({said::comics::number_field(), said::comics::numbered_apart(numbers), true});
    }

    return made;
}

// The picture that the head keeps room for the item `one` of a library holding `holding`: a poster
// for a film, a square cover for an album or a track (also of the other library's kind); none for
// what is neither.
Cover cover_of(const Intake::Item& one, Holding holding) {
    switch (one.kept) {
        case Kept::none: return holding == Holding::films || holding == Holding::ebooks || holding == Holding::comics ? Cover::poster : Cover::square;
        case Kept::kind: return holding == Holding::films ? Cover::square : Cover::poster;
        case Kept::blocked:
        case Kept::junk:
        case Kept::loose: break;
    }

    return Cover::none;
}

// The settlings offered to the item `one` that meets what is there: replace, keep both (of a
// series, add what it misses), throw the one coming away (only for a film moved in), skip; all
// four to an album under review with a track in two formats (`Flaw::twin`), for its twins.
std::vector<Settling> settlings_of(const Intake::Item& one, bool moving) {
    if (!one.clash && std::find(one.flaws.begin(), one.flaws.end(), Flaw::twin) != one.flaws.end()) return {Settling::replace, Settling::both, Settling::discard, Settling::skip};

    if (!one.clash) return {};

    if (one.clash->series) return {Settling::replace, Settling::both, Settling::skip};

    if (moving) return {Settling::replace, Settling::both, Settling::discard, Settling::skip};

    return {Settling::replace, Settling::both, Settling::skip};
}

// The words of the answer `how` to a clash, of a film or a `series` (its button says its key before
// them: "Z  Replace").
std::string answer_said(Settling how, bool series) {
    switch (how) {
        case Settling::replace: return series ? said::incoming::answer_replace_series() : said::incoming::answer_replace();
        case Settling::both: return series ? said::incoming::answer_add() : said::intake::answer_both();
        case Settling::discard: return said::incoming::answer_discard();
        case Settling::skip: return said::incoming::answer_skip();
    }

    return {};
}

// The letter that answers a clash `how`, as the language has them (`said::intake::letters`, in the
// order replace, keep both, throw away, skip: "zokp" in Polish).
char32_t answer_letter(Settling how) {
    const std::string letters = said::intake::letters();
    std::size_t at = 0;

    for (std::size_t place = 0; at < letters.size(); ++place) {
        const std::optional<char32_t> one = tal::text::decoded(letters, at);

        if (!one) break;

        if (place == static_cast<std::size_t>(how)) return *one;
    }

    return U'?';
}

}

// "Title (Year)" of `name`, or the title alone.
std::string titled_of(const Named& name) { return name.title + (name.year ? " (" + std::to_string(*name.year) + ")" : std::string{}); }

// The name of the item `one` in the list (over its detail, `show_details`): the title and the year
// it is known by, a whole series by them alone, an episode with its code ("S01E05"; over the detail
// its title too), comics by their series and numbers; an episode without both its numbers, and what
// is kept out or has no title, by its own name, which tells it from the others.
std::string named_of(const Intake::Item& one, bool detailed) {
    const Named& name = one.known.name;

    if (one.kept != Kept::none || name.title.empty() || (name.serial() && !name.numbered())) return one.name;

    if (one.known.comics && one.known.albums == 0 && !one.known.comics->all.empty()) return detailed && one.known.comics->all.size() > 1 ? one.known.name.title : comics_titled(one.known);

    if (!name.numbered() || whole_series(one)) return titled_of(name);

    const std::string code = episode_code(*name.season, *name.episode);

    return titled_of(name) + " · " + code + (detailed && !name.episode_title.empty() ? " · " + name.episode_title : std::string{});
}

// The letter of the key of a suggestion at `place` of the letters of the language
// (`said::review::letters`, in the order best, keep, skip, shown in the panel: "nzpf" in Polish).
char32_t review_letter(std::size_t place) {
    const std::string letters = said::review::letters();
    std::size_t at = 0;

    for (std::size_t one = 0; at < letters.size(); ++one) {
        const std::optional<char32_t> letter = tal::text::decoded(letters, at);

        if (!letter) break;

        if (one == place) return *letter;
    }

    return U'?';
}

// A part of the pane, in the class "section": its lines under its heading, as they are also kept in
// words (`lines`). The lines it leaves stay alive till it is arranged again, as one of them may be
// what was clicked.
Section::Section() {
    add_class("section-part");
    arranged_ = on<tal::Arranged>([this](tal::Arranged&) { retired_.clear(); });
}

// Without any line.
void Section::clear() {
    while (!children().empty()) retired_.push_back(children().remove(*children().begin()));

    lines_.clear();
}

// Starts the section with the heading `name`, a line apart from what is above it: "── Pliki " in
// the class "section" and a rule of that class across the rest of the row; the label of the name.
tal::Label& Section::start_section(const std::string& name) {
    (void)children().add<tal::Label>();

    tal::Row& row = children().add<tal::Row>();
    const std::string text = "── " + name;
    tal::Label& named = row.children().add<tal::Label>(text + " ");

    named.add_class("section");

    tal::Rule& rule = row.children().add<tal::Rule>();

    rule.add_class("section");
    rule.set_share(tal::Share{1, 0});
    lines_.push_back(text);

    return named;
}

// Adds a line `text` in the class `kind`; the line made.
tal::Label& Section::line(std::string text, std::string kind) {
    lines_.push_back(text);

    tal::Label& made = children().add<tal::Label>(std::move(text));

    made.elide = tal::Elide::end;

    if (!kind.empty()) made.add_class(kind);

    return made;
}

// Keeps `text` among the words of the section, shown by a part of it that is not a line.
void Section::keep_words(std::string text) { lines_.push_back(std::move(text)); }

// The files of the item `item` of `intake`, each with its sign (✔ goes in, – stays or goes to the
// trash, ✗ blocked) and where it goes, or why it does not; at most `most_files`, then how many
// more. Of an album under review with a track in two formats, the one that goes into the trash and
// why the one that stays stays, as its twins are settled, and the keys that settle them. Of an item
// of the other library's kind one line of where it belongs; under review the folders in it that are
// not needed.
void FilesSection::show(const Intake& intake, std::size_t item) {
    const Intake::Item& one = intake.items()[item];
    const std::string from = intake.from().name().empty() ? intake.from().text() : std::string{intake.from().name()};

    clear();
    start_section(said::intake::files());

    const bool sweeping = intake.reviewing() && intake.reports().junk;

    if (one.kept == Kept::kind) {
        const std::string start = "– " + one.name + (one.foldered ? "/" : "") + "  ";
        const std::string where = said::intake::belongs(from, other_library(intake.library().holding));
        const std::size_t sign = std::string{"– "}.size();

        line(start + where).marks = std::vector<tal::Mark>{tal::Mark{0, sign - 1, "junk", {}}, tal::Mark{sign, start.size() - 2, "junkname", {}}, tal::Mark{start.size(), start.size() + where.size(), "why", {}}};

        return;
    }

    if (one.kept == Kept::none && unnamed_scans(one.known)) {
        line(said::comics::name_first(), "hint");

        return;
    }

    if (one.files.empty()) {
        line(intake.recognizing() ? said::intake::sifting() : said::intake::no_files(), "hint");

        return;
    }

    const Settling settling = one.clash ? one.clash->settling : Settling::both;
    const bool discarding = intake.discarding(one);
    const bool twinning = !one.clash && std::find(one.flaws.begin(), one.flaws.end(), Flaw::twin) != one.flaws.end();
    int widest = 0;

    for (const Sifted& file : one.files) widest = std::max(widest, tal::text::width(file.place));

    widest = std::min(widest, most_named);

    std::size_t listed = 0;

    for (const Sifted& file : one.files) {
        if (listed++ == most_files) {
            line(said::intake::more_files(std::to_string(one.files.size() - most_files)), "hint");

            break;
        }

        std::string sign;
        std::string where;
        std::string part;

        const bool replaced = std::any_of(one.adds.begin(), one.adds.end(), [&file](const Furnishing& add) { return add.aside.same(file.from) || add.replacing.same(file.from); });
        const std::string placed_as = under(intake.root(), file.from);
        const auto twin = std::find_if(one.known.order.twins.begin(), one.known.order.twins.end(), [&placed_as](const TrackTwin& each) { return each.better == placed_as || each.worse == placed_as; });
        const bool twinned = twin != one.known.order.twins.end() && twinning && (one.twinning == Settling::discard || one.twinning == Settling::replace);
        const bool going = twinned && (one.twinning == Settling::discard) == (twin->worse == placed_as);

        if (going) {
            sign = "–";
            where = said::review::to_trash(said::review::copy());
            part = "junk";
        } else if (twinned && !file.to.empty() && file.to.same(file.from)) {
            sign = "✔";
            where = said::review::kept_junk(twin->lossless && twin->better == placed_as ? said::review::better_lossless() : said::review::better());
            part = "keep";
        } else if (replaced) {
            sign = "–";
            where = intake.reviewing() || intake.kind() == Operation::Kind::move ? said::review::to_trash(said::review::misdescribed_said()) : said::intake::stays(from, said::review::misdescribed_said());
            part = "junk";
        } else if (intake.reviewing() && file.said.lot != Lot::kept) {
            sign = file.said.lot == Lot::blocked ? "✗" : "–";
            where = sweeping ? said::review::to_trash(ground_said(file.said.ground)) : said::review::kept_junk(ground_said(file.said.ground));
            part = file.said.lot == Lot::blocked ? "bad" : "junk";
        } else if (intake.reviewing() && one.kept == Kept::none && !file.to.empty() && file.to.same(file.from)) {
            sign = "✔";
            where = said::review::unchanged();
            part = "keep";
        } else if (file.said.lot != Lot::kept && discarding) {
            sign = file.said.lot == Lot::blocked ? "✗" : "–";
            where = said::review::to_trash(ground_said(file.said.ground));
            part = file.said.lot == Lot::blocked ? "bad" : "junk";
        } else if (file.said.lot == Lot::blocked) {
            sign = "✗";
            where = said::intake::blocked_file(from, ground_said(file.said.ground));
            part = "bad";
        } else if (file.said.lot == Lot::junk) {
            sign = "–";
            where = said::intake::stays(from, ground_said(file.said.ground));
            part = "junk";
        } else if (one.kept != Kept::none || file.to.empty()) {
            sign = "–";
            where = said::intake::stays(from, ground_said(file.said.ground));
            part = "junk";
        } else if (one.clash && settling == Settling::skip) {
            sign = "–";
            where = said::intake::stays(from, said::incoming::settle_skip());
            part = "junk";
        } else if (one.clash && settling == Settling::discard) {
            sign = "–";
            where = said::incoming::settle_discard();
            part = "junk";
        } else {
            std::vector<std::string> parts = parts_of(under(intake.root(), file.to));
            std::string shown_as;

            if (parts.size() > 1) parts.erase(parts.begin());

            for (const std::string& part_of : parts) shown_as += (shown_as.empty() ? "" : "/") + part_of;

            // The head says the folder of a book, long as it is; here go the names within.
            if (one.known.book)
                if (const std::string whole = under(intake.root(), file.to); whole.starts_with(one.known.book->folder + "/")) shown_as = whole.substr(one.known.book->folder.size() + 1);

            sign = "✔";
            where = "→ " + shown_as;
            part = "keep";
        }

        const std::string start = sign + " " + padded(fitted(file.place, widest), widest) + "  ";

        tal::Label& made = line(start + where);

        std::vector<tal::Mark> marks{tal::Mark{0, sign.size(), part, {}}};

        if (part == "junk") marks.push_back(tal::Mark{sign.size() + 1, sign.size() + 1 + fitted(file.place, widest).size(), "junkname", {}});

        if (part != "keep") marks.push_back(tal::Mark{start.size(), start.size() + where.size(), "why", {}});

        made.marks = std::move(marks);
    }

    if (twinning) {
        const std::vector<std::string> named = twins_said(one.known.order);
        std::string keys = (one.known.order.twins.size() == 1 ? one.known.order.twins.front().title : named.front()) + ":";

        for (const Settling how : {Settling::replace, Settling::both, Settling::discard, Settling::skip}) {
            std::string letter;

            tal::text::append_utf8(letter, answer_letter(how));
            keys += (how == Settling::replace ? " " : " · ") + upper(letter) + " " + tal::text::lowered(answer_said(how, false));
        }

        line(keys, "hint");
    }

    if (intake.reviewing()) list_folders(one, widest);
}

// Under the files of the item `one` under review, the folders in it that are not needed
// (`Intake::Item::nested`, found only when junk is reported): each that goes whole into the
// library's trash, and each that goes once its subtitles are beside the film.
void FilesSection::list_folders(const Intake::Item& one, int widest) {
    const auto listed = [this, &one, widest](const tal::Path& folder, const std::string& where) {
        const std::string place = fitted(under(one.entry.where, folder) + "/", widest);
        const std::string start = "– " + padded(place, widest) + "  ";
        tal::Label& made = line(start + where);

        made.marks = std::vector<tal::Mark>{tal::Mark{0, std::string_view{"–"}.size(), "junk", {}}, tal::Mark{std::string_view{"– "}.size(), std::string_view{"– "}.size() + place.size(), "junkname", {}},
                                            tal::Mark{start.size(), start.size() + where.size(), "why", {}}};
    };

    for (const tal::Path& folder : one.nested.aside) listed(folder, said::review::to_trash(said::review::nested_folder()));

    for (const tal::Path& folder : one.nested.emptied) listed(folder, said::review::emptied());
}

// The files of the batch `pairing` gives episodes to, each with where it goes as its episode (✔),
// or, without one yet, that it waits for its number (?), in the place of the files of the item.
void FilesSection::show_pairing(const Intake& intake, const EpisodesPairing& pairing) {
    clear();
    start_section(said::intake::files());

    int widest = 0;

    for (const EpisodeFile& file : pairing.files()) widest = std::max(widest, tal::text::width(file.name));

    widest = std::min(widest, most_named);

    for (std::size_t file = 0; file < pairing.files().size(); ++file) {
        const std::size_t at = pairing.files()[file].item;

        if (at >= intake.items().size()) continue;

        const Intake::Item& one = intake.items()[at];
        const bool given = pairing.episode(file).has_value() && one.known.name.numbered() && !one.known.target.empty();
        const std::string sign = given ? "✔" : "?";
        const std::string where = given ? "→ " + one.known.target : said::episodes::waiting();
        const std::string start = sign + " " + padded(fitted(pairing.files()[file].name, widest), widest) + "  ";

        line(start + where).marks = given ? std::vector<tal::Mark>{tal::Mark{0, sign.size(), "keep", {}}}
                                          : std::vector<tal::Mark>{tal::Mark{0, sign.size(), "decide", {}}, tal::Mark{start.size(), start.size() + where.size(), "why", {}}};
    }
}

// The head of the pane, in the class "pane-head": the picture of the item at the left, beside it
// its title (in the class "title"), its chips, and two lines: "z" where it lies and "do" where it
// goes (the words faint, in the class "hint", as wide as the wider and a space, shown with a place
// only), the place cut in the middle when it is too long.
PaneHead::PaneHead() : Row(1) {
    add_class("pane-head");
    picture_ = &children().add<HeadPicture>();
    picture_->tallest = head_high;

    tal::Column& words = children().add<tal::Column>();

    words.set_share(tal::Share{1, 10});
    title_ = &words.children().add<tal::Label>();
    title_->add_class("title");
    title_->elide = tal::Elide::end;
    chips_ = &words.children().add<ChipFlow>();

    wide_ = std::max(tal::text::width(said::intake::whence()), tal::text::width(said::intake::whither())) + 1;

    words_ = &words;

    const auto placed = [&words](tal::Label*& word) -> tal::Label& {
        tal::Row& row = words.children().add<tal::Row>();

        word = &row.children().add<tal::Label>();
        word->add_class("hint");

        tal::Label& place = row.children().add<tal::Label>();

        place.elide = tal::Elide::middle;
        place.set_share(tal::Share{1, 4});

        return place;
    };

    whence_ = &placed(whence_word_);
    whither_ = &placed(whither_word_);
}

// Shows `title`, `chips`, the facts of the item (`facts`: the word and what it says, one missing in
// the part "warn"), where it lies (`whence`) and where it goes (`whither`); the words "z" and "do"
// only before a place, so that a head of no item says nothing.
void PaneHead::show(const std::string& title, const std::vector<SheetChip>& chips, const std::string& whence, const std::string& whither, const std::vector<HeadFact>& facts) {
    while (facts_.size() < facts.size()) {
        Fact made;

        made.row = std::make_shared<tal::Row>();
        made.word = &made.row->children().add<tal::Label>();
        made.word->add_class("hint");
        made.text = &made.row->children().add<tal::Label>();
        made.text->elide = tal::Elide::end;
        made.text->set_share(tal::Share{1, 4});
        facts_.push_back(std::move(made));
    }

    int wide = wide_;

    for (const HeadFact& one : facts) wide = std::max(wide, tal::text::width(one.word) + 1);

    for (std::size_t at = 0; at < facts_.size(); ++at) {
        const Fact& one = facts_[at];
        const bool shown = one.row->parent() == words_;
        const bool wanted = at < facts.size();

        if (shown && !wanted) (void)words_->children().remove(*one.row);
        else if (!shown && wanted) (void)words_->children().insert(2 + at, one.row);

        if (!wanted) continue;

        one.word->text = padded(facts[at].word, wide);
        one.text->text = facts[at].text;
        one.text->marks = facts[at].missing ? std::vector<tal::Mark>{tal::Mark{0, facts[at].text.size(), "warn", {}}} : std::vector<tal::Mark>{};
    }

    title_->text = title;
    chips_->set(chips);
    whence_->text = whence;
    whither_->text = whither;
    whence_word_->text = whence.empty() ? std::string{} : padded(said::intake::whence(), wide);
    whither_word_->text = whither.empty() ? std::string{} : padded(said::intake::whither(), wide);
}

// The head in one line over the view, in the class "pane-bar": the title and the chips, a rule of
// the class "section" under them; of no height till it is raised, once the view is scrolled from
// its top.
PaneBar::PaneBar() {
    add_class("pane-bar");

    tal::Row& row = children().add<tal::Row>(1);

    title_ = &row.children().add<tal::Label>();
    title_->add_class("title");
    chips_ = &row.children().add<ChipFlow>();
    chips_->set_share(tal::Share{1, 0});
    children().add<tal::Rule>().add_class("section");
}

// Raised (`on`) or not.
void PaneBar::raise(bool on) {
    if (on == raised_) return;

    raised_ = on;
    relayout();
}

// Shows `title` and `chips`.
void PaneBar::show(const std::string& title, const std::vector<SheetChip>& chips) {
    title_->text = title;
    chips_->set(chips);
}

// As a column while raised, of no height otherwise.
tal::Size PaneBar::measure(tal::Limits room) const {
    if (raised_) return Column::measure(room);

    return tal::Size{room.least.wide, room.least.high};
}

// The bar of `view`, drawn only while the view has more rows than it shows.
PaneScroll::PaneScroll(Viewport& view) : Scroll(view), view_(&view) {}

// The track and the thumb while the view scrolls, nothing otherwise.
void PaneScroll::paint(tal::Canvas& onto) const {
    if (view_->extent() > view_->window()) Scroll::paint(onto);
}

// The pane of the item under the cursor of the window of `intake`, in the class "item-pane": the
// bar of its head (`PaneBar`), the view of its head and sections (`Viewport`), a scroll bar at the
// right. It owns the answers to a clash (`settles`, the window binds their letters), and tells
// `PaneScrolled` as the view moves. In the search Tab and Shift+Tab go between its parts and out of
// them, Esc out of them (`PaneLeft`), PgUp and PgDn in its fields scroll the pane, the focus on one
// of them telling `PaneFocused`; a result chosen tells the item named by it (`WorkChosen`).
ItemPane::ItemPane(std::shared_ptr<Intake> intake) : intake_(std::move(intake)) {
    add_class("item-pane");

    tal::Column& column = children().add<tal::Column>();

    column.set_share(tal::Share{1, 10});
    bar_ = &column.children().add<PaneBar>();
    view_ = &column.children().add<Viewport>();
    view_->set_share(tal::Share{1, 0});

    content_ = &view_->children().add<tal::Column>();
    head_ = &content_->children().add<PaneHead>();
    sections_ = &content_->children().add<Section>();
    files_ = &content_->children().add<FilesSection>();
    adds_ = &content_->children().add<Section>();
    seek_ = std::make_shared<SeekSection>();
    results_ = std::make_shared<ResultsSection>();
    result_ = std::make_shared<DetailSection>();
    episodes_ = std::make_shared<EpisodesSection>();
    doubles_ = std::make_shared<DoublesSection>();
    album_seek_ = std::make_shared<AlbumSeekSection>();
    releases_ = std::make_shared<ReleasesSection>();
    book_seek_ = std::make_shared<BookSeekSection>();
    editions_ = std::make_shared<EditionsSection>();
    comic_seek_ = std::make_shared<ComicSeekSection>();
    series_ = std::make_shared<SeriesSection>();
    tracks_ = std::make_shared<TracksSection>();
    manual_ = std::make_shared<ManualSection>();
    (void)children().add<PaneScroll>(*view_);

    tal::Table& table = results_->results();
    tal::Table& listed = releases_->results();

    for (tal::Node* one : std::initializer_list<tal::Node*>{&seek_->title(), &seek_->year(), &table, &episodes_->files(), &doubles_->tracks(), &album_seek_->artist(), &album_seek_->album(), &listed,
                                                                  &book_seek_->author(), &book_seek_->title(), &book_seek_->narrator(), &editions_->results(), &comic_seek_->series(), &comic_seek_->began(), &series_->results()}) {
        view_->watch(*one);
        heard_.add(one->on<tal::Focused>([this](tal::Focused&) {
            PaneFocused told;

            notify(told);
        }));
        heard_.add(one->on<tal::KeyEvent>([this, one](tal::KeyEvent& what) {
            const bool back = what.key == *tal::Key::from_string("Shift+Tab");

            if (dynamic_cast<tal::Field*>(one) != nullptr && (what.key == tal::Key{tal::Code::pageup} || what.key == tal::Key{tal::Code::pagedown})) {
                what.take();
                page(what.key == tal::Key{tal::Code::pageup} ? -1 : 1);

                return;
            }

            if (what.key != tal::Key{tal::Code::escape} && what.key != tal::Key{tal::Code::tab} && !back) return;

            what.take();

            if (what.key != tal::Key{tal::Code::escape} && tab(back)) return;

            PaneLeft left;

            notify(left);
        }));
    }

    for (tal::Field* field : manual_->fields()) {
        tal::Field& named = *field;

        view_->watch(named);
        heard_.add(named.on<tal::Focused>([this](tal::Focused&) {
            PaneFocused told;

            notify(told);
        }));
        heard_.add(named.on<tal::KeyEvent>([this, &named](tal::KeyEvent& what) {
            if (what.key == tal::Key{tal::Code::enter}) {
                what.take();

                NameGiven given{manual_->typed()};

                if (given.text.empty()) {
                    if (manual_->parted()) name_refused(manual_->of_book() ? said::search::manual_unparsed_book() : said::comics::manual_unparsed());

                    return;
                }

                notify(given);
            } else if (what.key == tal::Key{tal::Code::escape}) {
                what.take();

                if (return_to_search()) {
                    refocus_search();

                    return;
                }

                PaneLeft left;

                notify(left);
            } else if (const bool back = what.key == *tal::Key::from_string("Shift+Tab"); back || what.key == tal::Key{tal::Code::tab}) {
                what.take();

                if (tal::Field* next = manual_->after(named, back)) next->focus();
            } else if (what.key == tal::Key{tal::Code::pageup} || what.key == tal::Key{tal::Code::pagedown}) {
                what.take();
                page(what.key == tal::Key{tal::Code::pageup} ? -1 : 1);
            }
        }));
    }

    heard_.add(table.on<tal::Changed>([this, &table](tal::Changed& what) {
        if (what.of(table.current)) show_details();
    }));
    heard_.add(results_->on<ResultPicked>([this](ResultPicked& what) {
        if (seeking_ == nullptr) return;

        WorkChosen chosen_one{seeking_->chosen(what.candidate), what.next};

        notify(chosen_one);
    }));
    heard_.add(listed.on<tal::Changed>([this, &listed](tal::Changed& what) {
        if (what.of(listed.current)) show_release_tracks();
    }));
    heard_.add(releases_->on<ResultPicked>([this](ResultPicked& what) {
        if (album_ == nullptr || what.candidate >= album_->found().size()) return;

        ReleaseChosen chosen_one{album_->found()[what.candidate], what.next};

        notify(chosen_one);
    }));

    heard_.add(editions_->on<ResultPicked>([this](ResultPicked& what) {
        if (book_ == nullptr || what.candidate >= book_->found().size()) return;

        EditionChosen chosen_one{book_->found()[what.candidate], what.next};

        notify(chosen_one);
    }));

    heard_.add(series_->on<ResultPicked>([this](ResultPicked& what) {
        if (comic_ == nullptr || what.candidate >= comic_->found().size()) return;

        SeriesChosen chosen_one{comic_->found()[what.candidate], what.next};

        notify(chosen_one);
    }));

    for (const Settling one : {Settling::replace, Settling::both, Settling::discard, Settling::skip}) {
        auto made = std::make_shared<tal::Action>(answer_said(one, false), answer_letter(one));

        heard_.add(made->on<tal::Run>([this, one](tal::Run&) {
            if (item_) intake_->settle(*item_, one);
        }));
        settles_.emplace_back(one, std::move(made));
    }

    for (const Mark one : {Mark::best, Mark::keep, Mark::skip})
        marks_.emplace_back(one, std::make_shared<tal::Action>(one == Mark::keep ? said::review::button_keep() : one == Mark::skip ? said::review::button_skip() : said::review::button_best(),
                                                               review_letter(static_cast<std::size_t>(one))));

    heard_.add(view_->on<tal::Arranged>([this](tal::Arranged& what) {
        if (&what.target() == view_) lay_out_anew();
    }));
}

ItemPane::~ItemPane() = default;

// The view laid out anew, once the frame is laid out (the view tells `Scrolled` while it is laid
// out, when nothing may change yet; moving it lays it out anew too): when it moved, or its room or
// its extent changed, the bar raised once the title of the head is out of sight, and
// `PaneScrolled` told.
void ItemPane::lay_out_anew() {
    const std::array<std::size_t, 3> now{view_->top(), view_->extent(), view_->window()};

    if (now == seen_) return;

    seen_ = now;
    bar_->raise(view_->top() > 0);

    PaneScrolled told;

    notify(told);
}

// What the pane shows changed by itself (a search, an album or episodes answered): `PaneRestated`
// told, so that its spinners turn.
void ItemPane::tell_restated() {
    PaneRestated told;

    notify(told);
}

// Moves the view by `pages` of its rows (up when negative), a row of each kept for context; a page
// counts the rows of the bar over it too, so that PgUp goes back where PgDn came from.
void ItemPane::page(int pages) {
    const long long whole = static_cast<long long>(view_->window()) + (bar_->raised() ? bar_->area().size.high : 0);
    const long long step = std::max<long long>(whole - 1, 1);
    const long long made = static_cast<long long>(view_->top()) + step * pages;

    view_->set_top(made < 0 ? 0 : static_cast<std::size_t>(made));
}

// The seeking of the item `one` in the pane (none for no item): a film or a series that can go in,
// of a library of films whose sources are known, is sought at them (`WorkSeeking`, kept by the
// place of the item so that going back to it finds it as it was left, made anew while it was not
// searched yet and what the sources said of the item changed, or it was made before the item was
// recognized), its parts shown under the head (`SeekSection`, `ResultsSection`, `DetailSection`);
// for anything else they are not there. A work found by a link typed in the search takes the focus
// to the results, for Enter to choose it.
void ItemPane::seek_item(const Intake::Item* one) {
    const Intake& intake = *intake_;
    const Recognition* recognition = intake.recognition().get();
    const std::shared_ptr<Inquiry> inquiry = recognition != nullptr ? recognition->inquiry() : nullptr;
    WorkSeeking* wanted = nullptr;

    if (one != nullptr && one->kept == Kept::none && intake.library().holding == Holding::films && inquiry != nullptr) {
        std::unique_ptr<WorkSeeking>& held = seekings_[one->entry.where.text()];
        const Recognized& known = one->undecided ? one->found : one->known;
        const bool stale = held != nullptr && held->searches() == 0 && !held->searching() && (held->known().consulted != known.consulted || (held->title().empty() && !known.name.title.empty()));

        if (held == nullptr || stale) {
            if (held.get() == seeking_) {
                seeking_heard_ = tal::Hook{};
                seeking_ = nullptr;
            }

            held = std::make_unique<WorkSeeking>(known, intake.library().server, intake.library().titling, inquiry);
        }

        wanted = held.get();
    }

    if (wanted != seeking_) {
        seeking_ = wanted;
        seeking_heard_ = tal::Hook{};
        seek_->bind(seeking_);
        results_->bind(seeking_);

        if (seeking_ != nullptr)
            seeking_heard_ = seeking_->on<SeekingChanged>([this](SeekingChanged& what) {
                if (what.part != SeekingChanged::Part::details) {
                    seek_->show();
                    results_->show(chosen());
                    picking_ = !seeking_->order().empty();
                }

                if (what.part == SeekingChanged::Part::results && seeking_->by_link() && !seeking_->order().empty() && (linked_ || focused() == Part::seek)) focus_soon(results_->results());

                if (what.part == SeekingChanged::Part::results) linked_ = false;

                show_details();
                tell_restated();
            });
    }

    const bool there = results_->parent() == content_;

    if (seeking_ != nullptr && !there) {
        (void)content_->children().insert(1, results_);
        (void)content_->children().insert(2, result_);

        if (!naming()) (void)content_->children().insert(1, seek_);
    } else if (seeking_ == nullptr && there) {
        for (const std::shared_ptr<tal::Node>& part : std::initializer_list<std::shared_ptr<tal::Node>>{seek_, results_, result_})
            if (part->parent() == content_) (void)content_->children().remove(*part);
    }

    if (seeking_ == nullptr) return;

    results_->show(chosen());
    picking_ = !seeking_->order().empty();
    show_details();
}

// The seeking of the album `one` in the pane (none for no item): an album or a track that can go
// in, of a library of music with its sources, is sought at MusicBrainz (`AlbumSeeking`, by the
// clues its recognition asked by, else by its artist and title, weighed by its tracks; kept by the
// place of the item, made anew while it was not searched yet and the releases its recognition found
// changed, or it was made before the item was recognized, with nothing to ask by), its parts shown
// under the head (`AlbumSeekSection`, `ReleasesSection`, `TracksSection`); for anything else they
// are not there.
void ItemPane::seek_album(const Intake::Item* one) {
    Intake& intake = *intake_;
    const bool wanted_here = one != nullptr && one->kept == Kept::none && intake.library().holding == Holding::music && one->known.albums == 0;
    const std::shared_ptr<Inquiry> inquiry = wanted_here ? intake.item_inquiry() : nullptr;
    AlbumSeeking* wanted = nullptr;

    album_asking_ = false;

    if (inquiry != nullptr) {
        std::unique_ptr<AlbumSeeking>& held = albums_[one->entry.where.text()];
        const bool done = one->album && one->album->done;
        const std::size_t releases = done ? one->album->releases.size() : 0;
        const bool named_now = held != nullptr && held->artist().empty() && held->album().empty() && !(one->album ? one->album->clues.album : one->known.name.title).empty();
        const bool stale = held != nullptr && held->searches() == 0 && !held->searching() && (held->answered() != done || held->found().size() != releases || named_now);

        album_asking_ = one->album && !done;

        if (held == nullptr || stale) {
            if (held.get() == album_) {
                album_heard_ = tal::Hook{};
                album_ = nullptr;
            }

            AlbumClues clues;

            if (one->album) {
                clues = one->album->clues;
            } else {
                clues.artist = one->known.artist;
                clues.album = one->known.name.title;
                clues.year = one->known.name.year;
            }

            const bool untracked = clues.tracks.empty() && one->foldered;

            held = std::make_unique<AlbumSeeking>(std::move(clues), inquiry, done ? std::optional<std::vector<AlbumRelease>>{one->album->releases} : std::nullopt);

            if (untracked) fetches_.run(read_album_tracks(one->entry.where));
        }

        wanted = held.get();
    }

    if (wanted != album_) {
        album_ = wanted;
        album_heard_ = tal::Hook{};
        album_seek_->bind(album_);
        releases_->bind(album_);

        if (album_ != nullptr)
            album_heard_ = album_->on<SeekingChanged>([this](SeekingChanged& what) {
                if (what.part == SeekingChanged::Part::results) {
                    releases_->say_refused({});
                    releases_->bind(album_);
                }

                album_seek_->show();
                releases_->show(chosen_release(), album_asking_);
                picking_ = !album_->order().empty();

                if (what.part == SeekingChanged::Part::results && !album_->order().empty() && (linked_ || focused() == Part::seek) && !album_->linked().empty()) focus_soon(releases_->results());

                if (what.part == SeekingChanged::Part::results) linked_ = false;

                show_release_tracks();
                tell_restated();
            });
    }

    const bool there = releases_->parent() == content_;

    if (album_ != nullptr && !there) {
        (void)content_->children().insert(1, releases_);

        if (!naming()) (void)content_->children().insert(1, album_seek_);
    } else if (album_ == nullptr && there) {
        for (const std::shared_ptr<tal::Node>& part : std::initializer_list<std::shared_ptr<tal::Node>>{album_seek_, releases_})
            if (part->parent() == content_) (void)content_->children().remove(*part);
    }

    album_seek_->show();
    releases_->show(chosen_release(), album_asking_);
    picking_ = album_ != nullptr && !album_->order().empty();
    show_release_tracks();
}

// The seeking of the book `one` in the pane (none for no item): a single book that can go in, of a
// library of books with its sources, is sought at them (`BookSeeking`, by what the disk says of it,
// with what they said already; kept by the place of the item, made anew while it was not searched
// yet and more was said of it), its parts shown under the head (`BookSeekSection`,
// `EditionsSection`); for anything else they are not there.
void ItemPane::seek_book(const Intake::Item* one) {
    Intake& intake = *intake_;
    const bool wanted_here = one != nullptr && one->kept == Kept::none && of_books(intake.library().holding) && one->found.book && one->found.albums == 0;
    const std::shared_ptr<Inquiry> inquiry = wanted_here ? intake.item_inquiry() : nullptr;
    BookSeeking* wanted = nullptr;

    book_asking_ = false;

    if (inquiry != nullptr && !inquiry->sources().empty()) {
        std::unique_ptr<BookSeeking>& held = books_[one->entry.where.text()];
        const bool done = one->book && one->book->done;
        const bool untitled = held != nullptr && held->clues().title.empty() && !one->found.name.title.empty();
        const bool stale = held != nullptr && held->searches() == 0 && !held->searching() && (held->answered() != done || (done && held->heard() != one->book->heard) || untitled);

        book_asking_ = one->book && !done;

        if (held == nullptr || stale) {
            if (held.get() == book_) {
                book_heard_ = tal::Hook{};
                book_ = nullptr;
            }

            const Book book = book_of(one->found);
            BookClues clues{intake.library().holding, book.author, book.title, book.narrator, one->found.duration, book.year};

            held = std::make_unique<BookSeeking>(std::move(clues), inquiry, done ? std::optional<BooksHeard>{one->book->heard} : std::nullopt);
        }

        wanted = held.get();
    }

    if (wanted != book_) {
        book_ = wanted;
        book_heard_ = tal::Hook{};
        book_seek_->bind(book_);
        editions_->bind(book_);

        if (book_ != nullptr)
            book_heard_ = book_->on<SeekingChanged>([this](SeekingChanged& what) {
                if (what.part == SeekingChanged::Part::results) editions_->bind(book_);

                book_seek_->show();
                editions_->show(chosen_edition(), book_asking_);
                picking_ = !book_->order().empty();
                tell_restated();
            });
    }

    const bool there = editions_->parent() == content_;

    if (book_ != nullptr && !there) {
        (void)content_->children().insert(1, editions_);

        if (!naming()) (void)content_->children().insert(1, book_seek_);
    } else if (book_ == nullptr && there) {
        for (const std::shared_ptr<tal::Node>& part : std::initializer_list<std::shared_ptr<tal::Node>>{book_seek_, editions_})
            if (part->parent() == content_) (void)content_->children().remove(*part);
    }

    if (book_ == nullptr) return;

    book_seek_->show();
    editions_->show(chosen_edition(), book_asking_);
    picking_ = !book_->order().empty();
}

// The seeking of the comics `one` in the pane (none for no item): those of one series that can go
// in, sought at the sources of comics (`ComicSeeking`), kept and shown as the seeking of a book is
// (`seek_book`).
void ItemPane::seek_comic(const Intake::Item* one) {
    Intake& intake = *intake_;
    const bool wanted_here = one != nullptr && one->kept == Kept::none && one->found.comics && !one->found.comics->all.empty() && one->found.albums == 0;
    const std::shared_ptr<Inquiry> inquiry = wanted_here ? intake.item_inquiry() : nullptr;
    ComicSeeking* wanted = nullptr;

    comic_asking_ = false;

    if (inquiry != nullptr && !inquiry->sources().empty()) {
        std::unique_ptr<ComicSeeking>& held = comics_[one->found.comics->all.front().from];
        const bool done = one->comic && one->comic->done;
        const bool stale = held != nullptr && held->searches() == 0 && !held->searching() && (held->answered() != done || (done && held->heard() != one->comic->heard));

        comic_asking_ = one->comic && !done;

        if (held == nullptr || stale) {
            if (held.get() == comic_) {
                comic_heard_ = tal::Hook{};
                comic_ = nullptr;
            }

            held = std::make_unique<ComicSeeking>(comic_clues(one->found), inquiry, done ? std::optional<ComicsHeard>{one->comic->heard} : std::nullopt);
        }

        wanted = held.get();
    }

    if (wanted != comic_) {
        comic_ = wanted;
        comic_heard_ = tal::Hook{};
        comic_seek_->bind(comic_);
        series_->bind(comic_);

        if (comic_ != nullptr)
            comic_heard_ = comic_->on<SeekingChanged>([this](SeekingChanged& what) {
                if (what.part == SeekingChanged::Part::results) series_->bind(comic_);

                comic_seek_->show();
                series_->show(chosen_series(), comic_asking_);
                picking_ = !comic_->order().empty();
                tell_restated();
            });
    }

    const bool there = series_->parent() == content_;

    if (comic_ != nullptr && !there) {
        (void)content_->children().insert(1, series_);

        if (!naming()) (void)content_->children().insert(1, comic_seek_);
    } else if (comic_ == nullptr && there) {
        for (const std::shared_ptr<tal::Node>& part : std::initializer_list<std::shared_ptr<tal::Node>>{comic_seek_, series_})
            if (part->parent() == content_) (void)content_->children().remove(*part);
    }

    if (comic_ == nullptr) return;

    comic_seek_->show();
    series_->show(chosen_series(), comic_asking_);
    picking_ = !comic_->order().empty();
}

// The section of what to search for that the item in the pane has: of a work, an album, a book or
// comics;
// none for one that is not sought.
std::shared_ptr<tal::Node> ItemPane::seek_section() const {
    if (seeking_ != nullptr) return seek_;

    if (album_ != nullptr) return album_seek_;

    if (comic_ != nullptr) return comic_seek_;

    return book_ != nullptr ? std::shared_ptr<tal::Node>{book_seek_} : nullptr;
}

// The tracks of the release under the cursor, with what speaks for it, after the releases; not
// there while there is none.
void ItemPane::show_release_tracks() {
    const bool wanted = album_ != nullptr && releases_->candidate().has_value();
    const bool there = tracks_->parent() == content_;

    if (wanted && !there) {
        std::size_t at = 0;

        for (const tal::Node& one : content_->children()) {
            ++at;

            if (&one == releases_.get()) break;
        }

        (void)content_->children().insert(at, tracks_);
    } else if (!wanted && there) {
        (void)content_->children().remove(*tracks_);
    }

    if (wanted) tracks_->show(*album_, releases_->candidate(), releases_->place());
}

// The release at `place` among the releases chosen (`ReleaseChosen`), or the edition there among
// those of a book (`EditionChosen`) or the series there (`SeriesChosen`), the cursor there; false
// when the pane lists none.
bool ItemPane::pick(std::size_t place) {
    if (comic_ != nullptr) {
        if (place >= comic_->order().size()) return true;

        series_->results().current = place;

        SeriesChosen series{comic_->found()[comic_->order()[place]], false};

        notify(series);

        return true;
    }

    if (book_ != nullptr) {
        if (place >= book_->order().size()) return true;

        editions_->results().current = place;

        EditionChosen edition{book_->found()[book_->order()[place]], false};

        notify(edition);

        return true;
    }

    if (album_ == nullptr) return false;

    if (place >= album_->order().size()) return true;

    releases_->results().current = place;

    ReleaseChosen chosen_one{album_->found()[album_->order()[place]], false};

    notify(chosen_one);

    return true;
}

// Says under the releases why the one chosen was not taken (`why`).
void ItemPane::say_refused(std::string why) {
    if (album_ == nullptr) return;

    releases_->say_refused(std::move(why));
    releases_->show(chosen_release(), album_asking_);
}

// Whether the name of the item in the pane is asked by hand (`naming`).
bool ItemPane::naming() const { return manual_->parent() == content_; }

// The name of the item in the pane asked by hand, holding `typed`: the field of the name in place
// of what to search for (`ManualSection`), the results staying under it; the focus there. Enter in
// it tells `NameGiven`, Esc goes back (`return_to_search`).
void ItemPane::ask_name(std::string typed) {
    if (!item_) return;

    manual_->show(std::move(typed), intake_->library().holding == Holding::music);
    open_naming();
}

// The name of the book in the pane asked by hand, each part of it in its field, from what is
// `known` of it (`ManualSection::show_book`); then as for any name (`ask_name`).
void ItemPane::ask_book(const Book& known) {
    if (!item_) return;

    manual_->show_book(known);
    open_naming();
}

// The name of the comic in the pane asked by hand, each part of it in its field, from what is
// `known` of it, or only the series of `several` (`ManualSection::show_comic`); then as for any
// name (`ask_name`).
void ItemPane::ask_comic(const Comic& known, bool several) {
    if (!item_) return;

    manual_->show_comic(known, several);
    open_naming();
}

// The section of the name by hand in place of what to search for, the focus in it.
void ItemPane::open_naming() {
    if (!naming()) {
        for (const std::shared_ptr<tal::Node>& part : std::initializer_list<std::shared_ptr<tal::Node>>{seek_, album_seek_, book_seek_, comic_seek_})
            if (part->parent() == content_) (void)content_->children().remove(*part);

        (void)content_->children().insert(1, manual_);
    }

    focus_soon(manual_->field());
}

// Back from the name asked by hand to what to search for; false, and nothing in place of the name,
// for an item the pane does not search.
bool ItemPane::return_to_search() {
    if (naming()) (void)content_->children().remove(*manual_);

    const std::shared_ptr<tal::Node> sought = seek_section();

    if (sought != nullptr && sought->parent() != content_) (void)content_->children().insert(1, sought);

    return sought != nullptr;
}

// The focus back on the search: on the results (the releases) while there are any, else on the
// title (the album).
void ItemPane::refocus_search() {
    if (seeking_ != nullptr) focus_soon(seeking_->order().empty() ? static_cast<tal::Node&>(seek_->title()) : results_->results());
    else if (album_ != nullptr) focus_soon(album_->order().empty() ? static_cast<tal::Node&>(album_seek_->album()) : releases_->results());
    else if (comic_ != nullptr) focus_soon(comic_->order().empty() ? static_cast<tal::Node&>(comic_seek_->series()) : series_->results());
    else if (book_ != nullptr) focus_soon(book_->order().empty() ? static_cast<tal::Node&>(book_seek_->title()) : editions_->results());
}

// Says under the field of the name why what was typed was refused (`why`).
void ItemPane::name_refused(std::string why) { manual_->say_refused(std::move(why)); }

// The pairing that holds the item in the pane, its episodes shown before the sections of the clash
// and the files (`EpisodesSection`); none, and no such part, for an item that no pairing holds.
void ItemPane::show_episodes_pairing() {
    EpisodesPairing* wanted = nullptr;

    for (const std::unique_ptr<EpisodesPairing>& one : pairings_)
        if (item_ && one->place_of(*item_)) wanted = one.get();

    if (wanted != pairing_) {
        pairing_ = wanted;
        pairing_heard_ = tal::Hook{};
        episodes_->bind(pairing_);

        if (pairing_ != nullptr)
            pairing_heard_ = pairing_->on<PairingChanged>([this](PairingChanged&) {
                episodes_->show();
                show_files();
                tell_restated();
            });
    }

    const bool there = episodes_->parent() == content_;

    if (pairing_ != nullptr && !there) {
        std::size_t at = 0;

        for (const tal::Node& one : content_->children()) {
            if (&one == sections_) break;

            ++at;
        }

        (void)content_->children().insert(at, episodes_);
    } else if (pairing_ == nullptr && there) {
        (void)content_->children().remove(*episodes_);
    }

    if (pairing_ != nullptr) episodes_->show();
}

// The files in the pane: of the batch of the pairing that holds the item, else of the item.
void ItemPane::show_files() {
    if (!item_) return;

    if (pairing_ != nullptr) files_->show_pairing(*intake_, *pairing_);
    else files_->show(*intake_, *item_);

    detail_ = sections_->lines();
    detail_.insert(detail_.end(), files_->lines().begin(), files_->lines().end());
    detail_.insert(detail_.end(), adds_->lines().begin(), adds_->lines().end());
}

// The files of the batch the item in the pane is one of paired with the episodes of `series`
// (`EpisodesPairing`), in place of any pairing that held the item; the focus goes to them.
void ItemPane::pair_episodes(Recognized series) {
    if (!item_) return;

    const std::size_t item = *item_;

    std::erase_if(pairings_, [item, this](const std::unique_ptr<EpisodesPairing>& one) {
        if (!one->place_of(item)) return false;

        if (one.get() == pairing_) {
            pairing_heard_ = tal::Hook{};
            pairing_ = nullptr;
            episodes_->bind(nullptr);
        }

        return true;
    });
    pairings_.push_back(std::make_unique<EpisodesPairing>(intake_, item, std::move(series)));
    show_episodes_pairing();
    show_files();
    focus_soon(episodes_->files());
}

// The details of the result under the cursor, which the seeking is told to point at.
void ItemPane::show_details() {
    if (seeking_ == nullptr) return;

    seeking_->point(results_->candidate());
    result_->show(*seeking_, results_->candidate(), results_->place());
}

// The work the item in the pane is named by, by its number at its source: the candidate it was
// picked by or the best its sources gave, once it is not undecided; none otherwise.
std::optional<Identity> ItemPane::chosen() const {
    if (!item_) return std::nullopt;

    const Intake::Item& one = intake_->items()[*item_];

    if (one.undecided && !one.picked) return std::nullopt;

    const Candidate* best = one.known.consulted ? one.known.consulted->best() : nullptr;

    return best == nullptr ? std::nullopt : std::optional<Identity>{Identity{best->source, best->id}};
}

// The release the album in the pane is named by, by its number at its source; none while none is.
std::optional<Identity> ItemPane::chosen_release() const {
    if (!item_) return std::nullopt;

    const Intake::Item& one = intake_->items()[*item_];

    if (!one.album || !one.album->release || *one.album->release >= one.album->releases.size()) return std::nullopt;

    const AlbumRelease& release = one.album->releases[*one.album->release];

    return Identity{release.source, release.id};
}

// The edition the book in the pane is named by, by its number at its source; none while none is.
std::optional<Identity> ItemPane::chosen_edition() const {
    if (!item_) return std::nullopt;

    const Intake::Item& one = intake_->items()[*item_];

    if (!one.book || !one.book->edition || *one.book->edition >= one.book->heard.editions.size()) return std::nullopt;

    const BookEdition& edition = one.book->heard.editions[*one.book->edition];

    return Identity{edition.source, edition.id};
}

// The series the comics in the pane are named by, by its number at its source; none while none is.
std::optional<Identity> ItemPane::chosen_series() const {
    if (!item_) return std::nullopt;

    const Intake::Item& one = intake_->items()[*item_];

    if (!one.comic || !one.comic->edition || *one.comic->edition >= one.comic->heard.editions.size()) return std::nullopt;

    const ComicEdition& edition = one.comic->heard.editions[*one.comic->edition];

    return Identity{edition.source, edition.id};
}

// The part of the pane that has the focus: the fields of the search, the results (or the releases),
// or another.
ItemPane::Part ItemPane::focused() const {
    const tal::Document* in = document();
    const tal::Node* at = in != nullptr ? in->focused() : nullptr;

    if (at == &seek_->title() || at == &seek_->year() || at == &album_seek_->artist() || at == &album_seek_->album() || at == &comic_seek_->series() || at == &comic_seek_->began()) return Part::seek;

    if (const std::vector<tal::Field*> sought = book_seek_->fields(); std::find(sought.begin(), sought.end(), at) != sought.end()) return Part::seek;

    if (at == &results_->results() || at == &releases_->results() || at == &editions_->results() || at == &series_->results()) return Part::results;

    if (at == &episodes_->files()) return Part::episodes;

    if (at == &doubles_->tracks()) return Part::doubles;

    if (const std::vector<tal::Field*> named = manual_->fields(); std::find(named.begin(), named.end(), at) != named.end()) return Part::manual;

    return Part::other;
}

// The focus to the title of the search (the album of an album); false when the item in the pane
// is not sought.
bool ItemPane::focus_search() {
    if (album_ != nullptr) {
        focus_soon(album_seek_->album());

        return true;
    }

    if (book_ != nullptr) {
        focus_soon(book_seek_->title());

        return true;
    }

    if (comic_ != nullptr) {
        focus_soon(comic_seek_->series());

        return true;
    }

    if (seeking_ == nullptr) return false;

    focus_soon(seek_->title());

    return true;
}

// The address or the title `typed` searched at once for the item in the pane, the focus on its
// title, and on the results once a work is found by it as a link; nothing when it is not sought.
void ItemPane::seek_typed(std::string typed) {
    if (album_ != nullptr) {
        linked_ = true;
        album_->search_for(std::move(typed));
        album_seek_->show();
        focus_soon(album_seek_->album());

        return;
    }

    if (book_ != nullptr) {
        book_->search_for(std::move(typed));
        book_seek_->show();
        focus_soon(book_seek_->title());

        return;
    }

    if (comic_ != nullptr) {
        comic_->search_for(std::move(typed));
        comic_seek_->show();
        focus_soon(comic_seek_->series());

        return;
    }

    if (seeking_ == nullptr) return;

    linked_ = true;
    seeking_->search_for(std::move(typed));
    seek_->show();
    focus_soon(seek_->title());
}

// The focus to `one` at once, or, while it has no place yet (a part of the pane just put in it),
// once the window is laid out with it: after the window, opening, has put the focus where it
// puts it, which a request on `one` itself would come before.
void ItemPane::focus_soon(tal::Node& one) {
    focusing_ = tal::Hook{};

    if (one.focusable()) {
        one.focus();

        return;
    }

    tal::Window* window = nullptr;

    for (tal::Node* at = parent(); at != nullptr && window == nullptr; at = at->parent()) window = dynamic_cast<tal::Window*>(at);

    if (window == nullptr) return;

    auto done = std::make_shared<bool>(false);
    const std::weak_ptr<tal::Node> wanted = one.weak_from_this();

    focusing_ = window->on<tal::Arranged>([done, wanted](tal::Arranged&) {
        const std::shared_ptr<tal::Node> held = wanted.lock();

        if (*done || held == nullptr || !held->focusable()) return;

        *done = true;
        held->focus();
    });
}

// The focus on the next part of the search (`back`: the one before): the title, the year, the
// results while there are any. False when it goes out of them, the focus where it was.
bool ItemPane::tab(bool back) {
    std::vector<tal::Node*> order;

    if (album_ != nullptr) {
        order = {&album_seek_->artist(), &album_seek_->album()};

        if (!album_->order().empty()) order.push_back(&releases_->results());
    } else if (book_ != nullptr) {
        for (tal::Field* one : book_seek_->fields()) order.push_back(one);

        if (!book_->order().empty()) order.push_back(&editions_->results());
    } else if (comic_ != nullptr) {
        order = {&comic_seek_->series(), &comic_seek_->began()};

        if (!comic_->order().empty()) order.push_back(&series_->results());
    } else if (seeking_ != nullptr) {
        order = {&seek_->title(), &seek_->year()};

        if (!seeking_->order().empty()) order.push_back(&results_->results());
    } else {
        return false;
    }

    if (pairing_ != nullptr) order.push_back(&episodes_->files());

    const tal::Document* in = document();
    const tal::Node* at = in != nullptr ? in->focused() : nullptr;
    const auto here = std::find(order.begin(), order.end(), at);

    if (here == order.end()) return false;

    const auto place = static_cast<std::size_t>(here - order.begin());

    if (back ? place == 0 : place + 1 == order.size()) return false;

    order[back ? place - 1 : place + 1]->focus();

    return true;
}

// The item `item` of the intake in the pane, or nothing: its head, then its search (of a work or of
// an album), the clash, another description, the files, what it is furnished with; the answers to a
// clash enabled only for one that has it; whether a digit picks a candidate (`picking`). Another
// item than before is shown from the top. The doubles of an album go, held in mind when they had
// the focus, which they take back as they are shown again (`show_sound`).
void ItemPane::show(std::optional<std::size_t> item) {
    const Intake& intake = *intake_;
    const bool moving = intake.kind() == Operation::Kind::move;

    if (item != item_) {
        view_->set_top(0);

        if (naming()) {
            (void)content_->children().remove(*manual_);

            if (const std::shared_ptr<tal::Node> sought = seek_section(); sought != nullptr) (void)content_->children().insert(1, sought);
        }
    }

    item_ = item;
    picking_ = false;

    if (doubles_->parent() == content_) {
        doubles_held_ = document() != nullptr && document()->focused() == &doubles_->tracks();
        (void)content_->children().remove(*doubles_);
    }

    if (item) doubles_held_ = false;

    sections_->clear();
    files_->clear();
    adds_->clear();

    const Intake::Item* one = item ? &intake.items()[*item] : nullptr;
    const std::vector<Settling> offered = one != nullptr && one->kept == Kept::none ? settlings_of(*one, moving) : std::vector<Settling>{};

    for (auto& [how, action] : settles_) {
        action->enable(std::find(offered.begin(), offered.end(), how) != offered.end());
        std::string key;

        tal::text::append_utf8(key, answer_letter(how));
        action->set_text(upper(key) + "  " + answer_said(how, one != nullptr && one->clash && one->clash->series));
    }

    if (one == nullptr) {
        seek_item(nullptr);
        seek_album(nullptr);
        seek_book(nullptr);
        seek_comic(nullptr);
        show_episodes_pairing();
        heading_.clear();
        detail_.clear();
        head_->show({}, {}, {}, {});
        bar_->show({}, {});
        head_->picture().clear();
        head_->picture().set_loading(false);
        head_->picture().vacant = Cover::none;
        picture_key_.clear();

        return;
    }

    const Bound bound = intake.bound(*item);

    heading_ = named_of(*one, true);

    if (one->kept == Kept::none && (intake.library().holding == Holding::music || of_books(intake.library().holding)) && one->known.albums == 0 && !one->known.name.title.empty() && !one->known.artist.empty() && one->known.artist != various_artists)
        heading_ = one->known.artist + " – " + heading_;

    const std::vector<SheetChip> chips = chips_of(intake, *item, bound, spinner_now(*this));

    head_->show(heading_, chips, whence_of(intake, *one), whither_of(intake, *one, bound), facts_of(*one));
    bar_->show(heading_, chips);
    show_picture(*one);
    head_->picture().vacant = cover_of(*one, intake.library().holding);
    seek_item(one);
    seek_album(one);
    seek_book(one);
    seek_comic(one);
    show_episodes_pairing();

    if (one->kept == Kept::none && one->clash) show_clash(*one, offered);

    show_other_description(*one);
    show_files();
    show_adds(*one);
    show_tags(*one);

    detail_ = sections_->lines();
    detail_.insert(detail_.end(), files_->lines().begin(), files_->lines().end());
    detail_.insert(detail_.end(), adds_->lines().begin(), adds_->lines().end());
}

// The suggestion `one` in the pane in place of an item (`show_suggestion_body`), the buttons of its
// marks under it (`show_marks`).
void ItemPane::show_suggestion(const Suggestion& one) {
    show_suggestion_body(one);
    show_marks(one);
}

// The marks the suggestion `one` takes as buttons, each running as its letter does: the best
// possible of one to replace (of an album to complete: complete as it can be), keep of one to
// remove, skip of each; under them what they do, faint. None of the crew wanted.
void ItemPane::show_marks(const Suggestion& one) {
    if (one.key == crew_wanted_key) return;

    const bool best = one.group == Suggested::upgrade || one.album.has_value();
    const bool keep = one.group == Suggested::remove;
    (void)sections_->children().add<tal::Label>();

    tal::Row& row = sections_->children().add<tal::Row>(1);

    for (auto& [how, action] : marks_) {
        if ((how == Mark::best && !best) || (how == Mark::keep && !keep)) continue;

        if (how == Mark::best) action->set_text(one.group == Suggested::complete ? said::review::button_complete() : said::review::button_best());

        (void)row.children().add<tal::Button>(action);
    }

    (void)sections_->children().add<tal::Label>();

    if (keep && one.assessed) sections_->line(said::review::lessons_hint(), "hint");
    else if (best && one.group == Suggested::upgrade) sections_->line(said::review::best_hint(), "hint");

    detail_ = sections_->lines();
}

// The suggestion `one` in the pane in place of an item: what it is about with how many are missing
// and its rating; of the gaps of a series, each of its seasons with a bar of what of it is owned,
// what is missing (the episodes by code and title, or a season whole), how it was weighed (when
// the library has ratings) and how much of the series is owned; the seasons owned whole faint.
void ItemPane::show_suggestion_body(const Suggestion& one) {
    show(std::nullopt);

    if (!one.sounded) doubles_held_ = false;

    if (one.assessed) {
        show_assessment(one);

        return;
    }

    if (one.album) {
        show_gaps(one);

        return;
    }

    if (one.collection) {
        show_collection(one);

        return;
    }

    if (one.adding) {
        show_addition(one);

        return;
    }

    if (one.key == crew_wanted_key) {
        show_crew_wanted();

        return;
    }

    if (one.discography) {
        show_discography(one);

        return;
    }

    if (one.sounded) {
        show_sound(one);
        doubles_held_ = false;

        return;
    }

    if (!one.series) return;

    const SeriesGaps& series = *one.series;
    const auto season = std::find_if(series.seasons.begin(), series.seasons.end(), [&one](const SeasonGaps& each) { return each.season == one.season; });
    std::vector<SheetChip> chips;

    if (season != series.seasons.end()) chips.push_back(SheetChip{said::review::lacking_chip(std::to_string(season->missing.size()), std::to_string(season->expected)), false, true});

    if (series.rated) {
        const std::uint32_t votes = series.rated->votes;
        std::string counted;

        if (votes >= 1'000'000) counted = said::sheet::votes_millions(tal::text::number(static_cast<double>(votes) / 1'000'000.0, 1));
        else if (votes >= 1'000) counted = said::sheet::votes_thousands(std::to_string(votes / 1'000));
        else counted = std::to_string(votes);

        chips.push_back(SheetChip{"IMDb " + said::sheet::imdb_rating(votes >= 1'000 ? 5 : votes, tal::text::number(series.rated->rating, 1), counted)});
    }

    heading_ = one.name;
    head_->show(heading_, chips, one.place, {});
    bar_->show(heading_, chips);
    sections_->start_section(said::review::seasons());

    for (const SeasonGaps& each : series.seasons) {
        constexpr std::size_t bar = 10;
        const std::size_t full = (each.owned * bar + each.expected / 2) / each.expected;
        std::string drawn;

        for (std::size_t at = 0; at < bar; ++at) drawn += at < full ? "█" : "░";

        const std::string code = season_code(each.season);

        sections_->line(code + "  " + drawn + "  " + said::review::season_owned(std::to_string(each.owned), std::to_string(each.expected)), each.owned == each.expected && each.season != one.season ? "hint" : std::string{});
    }

    sections_->start_section(said::review::lacking());

    if (season != series.seasons.end()) {
        if (season->whole) sections_->line(season_code(season->season) + "  " + said::review::whole_season(std::to_string(season->expected)));
        else
            for (const Telecast& episode : season->missing) sections_->line(episode_code(episode.season, episode.number) + (episode.title.empty() ? std::string{} : "  " + episode.title));
    }

    (void)sections_->children().add<tal::Label>();

    if (series.rated || series.prior.mean > 0.0)
        sections_->line(said::review::weighed(tal::text::number(series.weighted, 1), tal::text::number(series.prior.mean, 1), std::to_string(static_cast<long long>(series.prior.votes))), "hint");

    sections_->line(said::review::covered(std::to_string(static_cast<int>(series.covered() * 100.0 + 0.5))), "hint");
    detail_ = sections_->lines();
}

// The suggestion `one` of the parts a collection of films misses in the pane: its name with how
// many are missing and the place of the first part owned; each part out by its year, title,
// rating and votes at the source and its rating weighed against the library (✔ owned, ◌ missing,
// · a weaker one not counted as missing, faint); then why, and how the ratings were weighed.
void ItemPane::show_collection(const Suggestion& one) {
    const CollectionGaps& collection = *one.collection;
    const auto missing = static_cast<std::size_t>(std::count_if(collection.parts.begin(), collection.parts.end(), [](const PartOwned& part) { return part.missing; }));
    const std::vector<SheetChip> chips{SheetChip{said::review::lacking_chip(std::to_string(missing), std::to_string(collection.parts.size())), false, true}};
    const auto votes_said = [](std::uint32_t votes) {
        if (votes >= 1'000'000) return said::sheet::votes_millions(tal::text::number(static_cast<double>(votes) / 1'000'000.0, 1));

        if (votes >= 1'000) return said::sheet::votes_thousands(std::to_string(votes / 1'000));

        return std::to_string(votes);
    };
    int title_wide = 0;
    int votes_wide = 0;

    for (const PartOwned& part : collection.parts) {
        title_wide = std::max(title_wide, std::min(tal::text::width(part.part.title), 34));
        votes_wide = std::max(votes_wide, tal::text::width(votes_said(part.part.votes)));
    }

    heading_ = one.name;
    head_->show(heading_, chips, one.place + "/", {});
    bar_->show(heading_, chips);
    sections_->start_section(said::review::parts_heading());

    for (const PartOwned& part : collection.parts) {
        const std::string sign = !part.place.empty() ? "✔" : part.missing ? "◌" : "·";
        const std::string year = part.part.released ? std::to_string(static_cast<int>(std::chrono::year_month_day{*part.part.released}.year())) : std::string{"————"};
        const std::string text = sign + " " + year + "  " + padded(part.part.title, title_wide + 2) + tal::text::number(part.part.rating, 1) + "  " + padded(votes_said(part.part.votes), votes_wide + 2) +
                                 said::review::weighed_short(tal::text::number(part.weighted, 2));

        sections_->line(text, part.place.empty() && !part.missing ? "hint" : std::string{});
    }

    sections_->start_section(said::review::verdict());
    sections_->line(said::review::parts_verdict(std::to_string(collection.owned()), std::to_string(collection.parts.size()), tal::text::number(collection.owned_mean, 2)));
    sections_->line(said::review::parts_rule(), "hint");
    sections_->line(said::review::parts_weighed(tal::text::number(collection.prior.mean, 1), std::to_string(static_cast<long long>(collection.prior.votes))), "hint");
    detail_ = sections_->lines();
}

// The suggestion `one` of a film worth adding in the pane: its title and year with its rating at
// IMDb and its score, its genres and length; each creator of it the library likes, with their
// roles, how many of their films it owns, their mean and affinity, and those films; its rating
// weighed against the library and what its genres add; then how it was scored and IMDb's notice (in
// two lines, as it is).
void ItemPane::show_addition(const Suggestion& one) {
    constexpr std::size_t owned_shown = 3;
    const WorthAdding& adding = *one.adding;
    const std::uint32_t votes = adding.title.votes;
    std::string counted;
    std::vector<SheetChip> chips;

    if (votes >= 1'000'000) counted = said::sheet::votes_millions(tal::text::number(static_cast<double>(votes) / 1'000'000.0, 1));
    else if (votes >= 1'000) counted = said::sheet::votes_thousands(std::to_string(votes / 1'000));
    else counted = std::to_string(votes);

    if (adding.title.rating) chips.push_back(SheetChip{"IMDb " + said::sheet::imdb_rating(votes >= 1'000 ? 5 : votes, tal::text::number(*adding.title.rating, 1), counted)});

    chips.push_back(SheetChip{said::review::score_chip(tal::text::number(adding.score, 1)), true});

    std::string about = adding.title.id;

    if (adding.title.runtime) about += " · " + said::review::minutes(std::to_string(adding.title.runtime->count()));

    heading_ = one.name;
    head_->show(heading_, chips, {}, {});
    bar_->show(heading_, chips);
    sections_->line(about, "hint");
    sections_->start_section(said::review::creators_heading());

    double lifted = 0.0;

    for (const CreatorShare& share : adding.creators) {
        const std::string roles = share.directed && share.wrote ? said::review::role_both() : share.directed ? said::review::role_directed() : said::review::role_wrote();
        std::string owned;

        lifted += share.affinity;

        for (std::size_t at = 0; at < share.owned.size() && at < owned_shown; ++at) owned += (owned.empty() ? "" : " · ") + share.owned[at];

        if (share.owned.size() > owned_shown) owned += " · …";

        sections_->line((share.name.empty() ? person_id(share.person) : share.name) + " · " + roles);
        sections_->line("   " + said::review::creator_owned(std::to_string(share.owned.size()), tal::text::number(share.mean, 2), tal::text::number(share.affinity, 2)));
        sections_->line("   " + owned, "hint");
    }

    sections_->start_section(said::review::rating_heading());
    sections_->line(said::review::weighed(tal::text::number(adding.weighted, 2), tal::text::number(adding.prior.mean, 1), std::to_string(static_cast<long long>(adding.prior.votes))));

    if (adding.lift > 0.0) sections_->line(said::review::genres_lift(tal::text::number(adding.lift, 2)), "hint");

    sections_->start_section(said::review::verdict());
    sections_->line(said::review::adding_score(tal::text::number(adding.weighted, 2), tal::text::number(lifted, 2), tal::text::number(adding.lift, 2), tal::text::number(adding.score, 1)));
    sections_->line(said::review::adding_rule(), "hint");
    const std::string notice = said::about_card::imdb_notice();
    const std::size_t parted = notice.find(". ");

    sections_->line(parted == std::string::npos ? notice : notice.substr(0, parted + 1), "hint");

    if (parted != std::string::npos) sections_->line(notice.substr(parted + 2), "hint");

    detail_ = sections_->lines();
}

// The suggestion `one` of an album worth adding in the pane: its artist, title and year with how
// many releases it has and its rating at MusicBrainz; the artist's studio albums by year (✔ owned,
// ◌ missing, with its score; one not among those suggested faint), what was left out; then why and
// how it was scored.
void ItemPane::show_discography(const Suggestion& one) {
    const Discography& discography = *one.discography;
    const auto chosen = std::find_if(discography.albums.begin(), discography.albums.end(), [&discography](const AlbumOwned& album) { return album.album.id == discography.chosen; });
    std::vector<SheetChip> chips;
    int title_wide = 0;
    std::size_t owned = 0;
    std::size_t missing = 0;

    if (chosen != discography.albums.end()) {
        chips.push_back(SheetChip{said::review::album_releases(std::to_string(chosen->album.releases))});

        if (chosen->album.votes > 0) chips.push_back(SheetChip{said::review::album_rated(tal::text::number(chosen->album.rating, 1), std::to_string(chosen->album.votes))});
    }

    for (const AlbumOwned& album : discography.albums) {
        title_wide = std::max(title_wide, std::min(tal::text::width(album.album.title), 30));
        owned += album.owned ? 1 : 0;
        missing += !album.owned && album.score > 0.0 ? 1 : 0;
    }

    heading_ = one.name;
    head_->show(heading_, chips, {}, {});
    bar_->show(heading_, chips);
    sections_->start_section(said::review::discography_heading(discography.artist, std::to_string(owned), std::to_string(discography.albums.size())));

    for (const AlbumOwned& album : discography.albums) {
        const std::string sign = album.owned ? "✔" : "◌";
        const std::string year = album.album.year ? std::to_string(*album.album.year) : std::string{"————"};
        std::string text = sign + " " + year + "  " + padded(album.album.title, title_wide + 2) + padded(said::review::releases_count(std::to_string(album.album.releases)), 12) +
                           (album.album.votes > 0 ? "★ " + tal::text::number(album.album.rating, 1) : std::string{"     "});

        if (!album.owned) text += "   " + said::review::score_chip(tal::text::number(album.score, 1));

        tal::Label& made = sections_->line(text, !album.owned && !album.suggested ? "hint" : std::string{});

        if (album.album.id == discography.chosen) made.add_class("title");
    }

    sections_->line(said::review::discography_rule(), "hint");
    sections_->start_section(said::review::verdict());
    sections_->line(said::review::discography_verdict(std::to_string(discography.owned), std::to_string(missing)));
    sections_->line(said::review::discography_score(std::to_string(discography.owned)), "hint");
    sections_->line(said::review::discography_unrated(), "hint");
    detail_ = sections_->lines();
}

// The heading of a group of the review in the pane: its name, how many it holds, and the keys that
// fold and unfold the groups.
void ItemPane::show_group(const std::string& name, std::size_t count) {
    show(std::nullopt);

    const std::vector<SheetChip> chips{SheetChip{said::review::group_count(count, std::to_string(count))}};

    heading_ = name;
    head_->show(heading_, chips, {}, {});
    bar_->show(heading_, chips);
    sections_->line(said::review::fold_one(), "hint");
    sections_->line(said::review::fold_all(), "hint");
    sections_->line(said::review::fold_click(), "hint");
    sections_->line(said::review::fold_kept(), "hint");
    detail_ = sections_->lines();
}

// The suggestion asking for the crew of IMDb's films in the pane: what it is for and how to get it.
void ItemPane::show_crew_wanted() {
    heading_ = said::review::crew_wanted();
    head_->show(heading_, {}, {}, {});
    bar_->show(heading_, {});
    sections_->line(said::review::crew_why());
    sections_->line(said::review::crew_how(), "hint");
    detail_ = sections_->lines();
}

// The tracks `rows` an album should have, by a release or by its playlist, against those it has,
// `local`: each ✔ there, with its file's number and length; ✕ missing; ✂ cut short; coded by discs
// when it has many (`discs`), its length after.
void ItemPane::show_track_rows(const std::vector<ListedTrack>& rows, const std::vector<Track>& local, bool discs) {
    int title_wide = 0;

    for (const ListedTrack& track : rows) title_wide = std::max(title_wide, tal::text::width(track.title));

    title_wide = std::min(title_wide, 34);

    for (const ListedTrack& track : rows) {
        const std::string sign = !track.local ? "✕" : track.cut ? "✂" : "✔";
        const std::string start = sign + " " + padded(track_code(track.disc, track.number, discs), discs ? 6 : 4);
        const std::string title = padded(track.title, title_wide + 2);
        std::string own = "—";

        if (track.local && *track.local < local.size()) {
            const Track& mine = local[*track.local];

            own = mine.number ? track_code(mine.disc.value_or(1), *mine.number, discs) : std::string{"·"};

            if (mine.length) own += " · " + clocked(*mine.length);
        }

        const std::string middle = padded(own, discs ? 14 : 12);
        const std::string text = start + title + middle + (track.length ? clocked(*track.length) : std::string{});
        tal::Label& made = sections_->line(text);
        std::vector<tal::Mark> marks;

        marks.push_back(tal::Mark{0, sign.size(), !track.local ? "bad" : track.cut ? "warn" : "ok", {}});

        if (!track.local) marks.push_back(tal::Mark{start.size(), start.size() + track.title.size(), "bad", {}});

        marks.push_back(tal::Mark{start.size() + title.size(), text.size(), "faint", {}});
        made.marks = std::move(marks);
    }
}

// The suggestion `one` of an album that misses tracks in the pane: its name with chips (how many
// editions its group has, how many tracks it misses and how many are cut short, or that its gaps
// are by its tags) and its place with its tracks and their length. Fitted to an edition: each
// edition by its score (at most `most_editions`, the best marked), then the tracks of the best (✔
// owned, with its file's number and length; ✕ missing; ✂ cut short; `show_track_rows`). Not fitted:
// the tracks of its playlist the same way, then the numbers its tags skip. Then how much of it is
// owned.
void ItemPane::show_gaps(const Suggestion& one) {
    constexpr std::size_t most_editions = 5;
    const AlbumGaps& album = *one.album;
    const AlbumRelease* release = album.fit.recognized ? album.release() : nullptr;
    std::vector<SheetChip> chips;
    std::size_t missing = 0;
    std::size_t cut = 0;
    const bool listed = release == nullptr && album.listing.missing() + album.listing.cut() > 0;

    if (release != nullptr)
        for (const PairedTrack& track : album.fit.best->tracks) {
            if (!track.local) ++missing;

            if (track.cut) ++cut;
        }
    else {
        missing = album.tagged.size() + album.listing.missing();
        cut = album.listing.cut();
    }

    if (!album.editions.empty()) chips.push_back(SheetChip{said::review::editions_chip(std::to_string(album.editions.size()))});

    if (missing > 0) chips.push_back(SheetChip{said::review::missing_chip(std::to_string(missing)), false, true});

    if (cut > 0) chips.push_back(SheetChip{said::review::cut_chip(std::to_string(cut)), false, true});

    if (listed) chips.push_back(SheetChip{said::review::playlist_chip()});

    if (release == nullptr && !album.tagged.empty()) chips.push_back(SheetChip{said::review::tagged_chip()});

    std::chrono::milliseconds length{0};

    for (const Track& track : album.local) length += track.length.value_or(std::chrono::milliseconds{0});

    heading_ = one.name;
    head_->show(heading_, chips, one.place + "/ · " + said::review::album_tracks(std::to_string(album.local.size()), clocked(length)), {});
    bar_->show(heading_, chips);

    const auto edition_said = [](const AlbumRelease& edition) {
        std::string made = edition.year ? std::to_string(*edition.year) : std::string{"—"};

        for (const std::string& part : {edition.medium, edition.country.empty() ? std::string{} : country_named(edition.country), edition.disambiguation})
            if (!part.empty()) made += " · " + part;

        return made;
    };

    if (release != nullptr) {
        std::vector<EditionFit> ranked = album.fit.editions;

        std::stable_sort(ranked.begin(), ranked.end(), [](const EditionFit& a, const EditionFit& b) { return a.score > b.score; });

        if (ranked.size() > most_editions) ranked.resize(most_editions);

        if (std::none_of(ranked.begin(), ranked.end(), [&album](const EditionFit& fit) { return fit.release == album.fit.best->fit.release; })) ranked.back() = album.fit.best->fit;

        int wide = tal::text::width(said::review::fit_edition());

        for (const EditionFit& fit : ranked) wide = std::max(wide, std::min(tal::text::width(edition_said(album.editions[fit.release])), 34));

        const int tracks_wide = std::max(tal::text::width(said::review::fit_tracks()), 3) + 2;
        const int matched_wide = std::max(tal::text::width(said::review::fit_matched()), 3) + 2;

        sections_->start_section(said::review::fit_heading());
        sections_->line(padded(said::review::fit_edition(), wide + 2) + padded(said::review::fit_tracks(), tracks_wide) + padded(said::review::fit_matched(), matched_wide) + said::review::fit_score(), "hint");

        for (const EditionFit& fit : ranked) {
            const bool best = fit.release == album.fit.best->fit.release;
            tal::Label& made = sections_->line(padded(edition_said(album.editions[fit.release]), wide + 2) + padded(std::to_string(fit.tracks), tracks_wide) + padded(std::to_string(fit.matched), matched_wide) +
                                                   tal::text::number(fit.score, 2) + (best ? "  " + said::review::fit_best() : std::string{}),
                                               best ? std::string{} : "hint");

            if (best) made.add_class("title");
        }

        sections_->start_section(said::review::edition_tracks(edition_said(*release)));

        const bool discs = release->discs > 1;
        std::vector<ListedTrack> rows;

        for (const PairedTrack& track : album.fit.best->tracks) {
            const Released& released = release->tracks[track.released];

            rows.push_back(ListedTrack{released.disc, released.number, released.title, released.length, track.local, track.cut});
        }

        show_track_rows(rows, album.local, discs);
    } else {
        if (listed) {
            const bool discs = std::any_of(album.listing.tracks.begin(), album.listing.tracks.end(), [](const ListedTrack& track) { return track.disc > 1; });

            sections_->start_section(said::review::playlist_heading(album.listing.name));
            show_track_rows(album.listing.tracks, album.local, discs);
            sections_->line(said::review::playlist_note(), "hint");
        }

        if (!album.tagged.empty()) {
            std::string numbers;
            const bool discs = std::any_of(album.tagged.begin(), album.tagged.end(), [](const std::pair<int, int>& gap) { return gap.first > 1; });

            for (const auto& [disc, number] : album.tagged) numbers += (numbers.empty() ? "" : ", ") + track_code(disc, number, discs);

            sections_->start_section(said::review::tagged_heading());
            sections_->line(said::review::tagged_missing(numbers));
            sections_->line(said::review::tagged_note(), "hint");
        }
    }

    (void)sections_->children().add<tal::Label>();
    sections_->line(said::review::album_covered(std::to_string(static_cast<int>(one.priority * 100.0 + 0.5))), "hint");
    detail_ = sections_->lines();
}

// The focus to the tracks of an album partly doubled in the pane; false when the pane shows none.
bool ItemPane::focus_doubles() {
    if (doubles_->parent() != content_) return false;

    focus_soon(doubles_->tracks());

    return true;
}

// The suggestion `one` of the sound of an album in the pane. To replace: its name with chips (how
// many sources it is mixed of, its q and spread), its place with its tracks, their length and its
// editions; each track's q with its source (a letter when there are more), codec, bitrate, the
// lowpass its encoder wrote and a bar, the weakest of a mixed album marked; the album's q against
// the library's and its value (its editions, z); the verdict and its priority. To remove: how many
// of its tracks other albums hold and its size; each such track with where the other is and the q
// of both; of an album held whole the verdict and what removing it frees, else its doubles to mark
// one by one (`DoublesSection`).
void ItemPane::show_sound(const Suggestion& one) {
    const AlbumSounded& weighed = *one.sounded;
    const AlbumSound& sound = weighed.sound;
    const auto q_said = [](const std::optional<double>& q) { return q ? tal::text::number(*q, 2) : std::string{"—"}; };
    const bool discs = std::any_of(weighed.local.begin(), weighed.local.end(), [](const Track& track) { return track.disc.value_or(1) > 1; });
    const auto track_said = [&](std::size_t at) {
        const Track& track = weighed.local[at];

        return (track.number ? track_code(track.disc.value_or(1), *track.number, discs) : std::string{"··"}) + "  " + track.title;
    };
    std::vector<SheetChip> chips;
    std::chrono::milliseconds length{0};

    for (const Track& track : weighed.local) length += track.length.value_or(std::chrono::milliseconds{0});

    std::string place = one.place + "/ · " + said::review::album_tracks(std::to_string(weighed.local.size()), clocked(length));

    if (weighed.editions) place += " · " + said::review::editions_chip(std::to_string(*weighed.editions));

    const bool once_lossy = weighed.lossy && *weighed.lossy >= lossy_from;

    if (one.group == Suggested::upgrade && (once_lossy || weighed.reclaim > 0) && !weighed.heard.empty()) {
        show_spectrum(one);

        return;
    }

    if (one.group == Suggested::remove) {
        chips.push_back(SheetChip{said::review::doubled_chip(std::to_string(weighed.doubled.size()), std::to_string(weighed.local.size())), false, true});
        chips.push_back(SheetChip{tal::text::size(weighed.bytes())});
    } else {
        if (sound.mixed) chips.push_back(SheetChip{said::review::sources(sound.sources.size(), std::to_string(sound.sources.size())), false, true});

        chips.push_back(SheetChip{said::review::q_chip(q_said(sound.q), tal::text::number(sound.spread, 2))});
    }

    heading_ = one.name;
    head_->show(heading_, chips, place, {});
    bar_->show(heading_, chips);

    int wide = 0;

    for (std::size_t at = 0; at < weighed.local.size(); ++at) wide = std::max(wide, std::min(tal::text::width(track_said(at)), 34));

    if (one.group == Suggested::remove) {
        const bool whole = weighed.doubled.size() == weighed.local.size();

        if (whole) {
            int there = 0;

            sections_->start_section(said::review::doubles_heading());

            for (const DoubledTrack& doubled : weighed.doubled) there = std::max(there, std::min(tal::text::width(doubled.album), 24) + 5);

            sections_->line(padded({}, wide + 2) + padded(said::review::doubles_there(), there + 2) + padded(said::review::doubles_here(), 6) + said::review::doubles_q(), "hint");

            for (const DoubledTrack& doubled : weighed.doubled) {
                const std::optional<double> here = doubled.track < sound.tracks.size() ? sound.tracks[doubled.track] : std::nullopt;
                const std::string where = doubled.album + (doubled.other.number ? " · " + track_code(doubled.other.disc.value_or(1), *doubled.other.number, false) : std::string{});

                sections_->line(padded(fitted(track_said(doubled.track), wide), wide + 2) + padded(fitted(where, there), there + 2) + padded(q_said(here), 6) + q_said(doubled.other_q));
            }

            sections_->start_section(said::review::verdict());
            sections_->line(said::review::whole_doubled());
            sections_->line(said::review::reclaim_item(tal::text::size(weighed.bytes())), "title");
            sections_->line(said::review::doubles_rule(), "hint");
            detail_ = sections_->lines();

            return;
        }

        sections_->start_section(said::review::verdict());
        sections_->line(said::review::partly_doubled(std::to_string(weighed.doubled.size()), tal::text::size(weighed.doubled_bytes())));
        sections_->line(said::review::doubles_rule(), "hint");

        std::vector<DoubledRow> rows;

        for (const DoubledTrack& doubled : weighed.doubled) {
            const std::string where = doubled.album + (doubled.other.number ? " · " + track_code(doubled.other.disc.value_or(1), *doubled.other.number, false) : std::string{});

            rows.push_back(DoubledRow{doubled.track < weighed.local.size() ? under(intake_->root(), weighed.local[doubled.track].where) : std::string{}, track_said(doubled.track), where,
                                      q_said(doubled.other_q), tal::text::size(doubled.bytes)});
        }

        doubles_->bind(intake_, one.item, std::move(rows));

        std::size_t at = 0;

        for (const tal::Node& node : content_->children()) {
            if (&node == sections_) break;

            ++at;
        }

        (void)content_->children().insert(at, doubles_);

        if (doubles_held_) focus_soon(doubles_->tracks());

        detail_ = sections_->lines();

        return;
    }

    sections_->start_section(said::review::q_heading());

    const bool lettered = sound.sources.size() > 1;
    const bool filtered = std::any_of(weighed.local.begin(), weighed.local.end(), [](const Track& track) { return track.lowpass.has_value(); });

    for (std::size_t at = 0; at < weighed.local.size(); ++at) {
        const Track& track = weighed.local[at];
        const std::optional<double> q = at < sound.tracks.size() ? sound.tracks[at] : std::nullopt;
        const std::size_t source = at < sound.source_of.size() ? sound.source_of[at] : 0;
        const std::string letter = lettered ? std::string(1, static_cast<char>('A' + std::min<std::size_t>(source, 25))) : std::string{};
        const std::string bits = track.bitrate ? std::to_string((*track.bitrate + 500) / 1000) : std::string{};
        const std::string lowpass = track.lowpass ? said::review::lowpass(tal::text::number(static_cast<double>(*track.lowpass) / 1000.0, 1)) : std::string{};
        constexpr std::size_t bar = 8;
        const auto full = static_cast<std::size_t>(std::clamp(q.value_or(0.0), 0.0, 1.0) * static_cast<double>(bar) + 0.5);
        std::string drawn;

        for (std::size_t cell = 0; cell < bar; ++cell) drawn += cell < full ? "█" : "░";

        const bool weakest = std::find(sound.weakest.begin(), sound.weakest.end(), at) != sound.weakest.end();
        const std::string start = padded(track_said(at), wide + 2) + padded(letter, lettered ? 3 : 0) + padded(codec_short(tal::text::lowered(track.codec)), 6) + padded(bits, 6) + padded(lowpass, filtered ? 11 : 0);
        const std::string text = start + drawn + " " + q_said(q) + (weakest ? "  " + said::review::weakest() : std::string{});
        tal::Label& made = sections_->line(text);

        if (weakest) made.marks = {tal::Mark{text.size() - said::review::weakest().size(), text.size(), "worse", {}}};
    }

    if (lettered || filtered) sections_->line(said::review::sound_note(), "hint");

    sections_->start_section(said::review::album_heading());
    sections_->line(said::review::album_q(q_said(sound.q), tal::text::number(sound.spread, 2)) + (sound.mixed ? "  " + said::review::album_mixed() : std::string{}));

    if (weighed.library_q) sections_->line(said::review::library_q(q_said(weighed.library_q)), "hint");

    if (weighed.editions) sections_->line(said::review::album_value(std::to_string(*weighed.editions), tal::text::number(weighed.value_z, 1)));
    else sections_->line(said::review::album_value_none(), "hint");

    sections_->start_section(said::review::verdict());
    sections_->line(sound.mixed ? said::review::mixed_verdict(std::to_string(sound.sources.size())) : said::review::weak_verdict(q_said(sound.q)));
    sections_->line(said::review::upgrade_priority(tal::text::number(one.priority, 1)), "title");
    sections_->line(said::review::upgrade_hint(), "hint");
    detail_ = sections_->lines();
}

// The suggestion `one` of an album whose FLAC was lossy once or whose hi-res is not in the pane, as
// its spectra tell (`SpectrumJudged`): its name with chips (its format, where the spectrum is cut),
// its place with how many tracks were heard; the mean spectrum of the tracks heard in 48 columns
// from 0 to half the rate (the bands of each together) and a row 11 dB, the loudest band on top (█
// the upper half of a row, ▄ the lower), the kilohertz under it; the evidence (the cutoff and the
// encoder it is typical of, the slope, the holes over 16 kHz, the tracks heard that tell it; or
// that it is resampled up, or its bits); and the verdict with what replacing it would free.
void ItemPane::show_spectrum(const Suggestion& one) {
    constexpr int rows = 9;
    constexpr std::size_t spectrum_columns = 48;
    constexpr double row_db = 11.0;
    const AlbumSounded& weighed = *one.sounded;
    const SpectrumJudged& first = weighed.heard.front();
    const bool once_lossy = weighed.lossy && *weighed.lossy >= lossy_from;
    std::vector<double> cutoffs;

    for (const SpectrumJudged& spectrum : weighed.heard)
        if (spectrum.cutoff) cutoffs.push_back(*spectrum.cutoff);

    const std::optional<double> cutoff = cutoffs.empty() ? std::nullopt : std::optional<double>{median_of(cutoffs)};
    const std::string kilohertz = cutoff ? tal::text::number(*cutoff / 1000.0, 1) : std::string{};
    std::vector<SheetChip> chips{SheetChip{"FLAC " + std::to_string(first.depth) + "/" + tal::text::number(static_cast<double>(first.rate) / 1000.0, 1)}};

    if (once_lossy && cutoff) chips.push_back(SheetChip{said::review::spectrum_chip(kilohertz), false, true});

    heading_ = one.name;
    head_->show(heading_, chips, one.place + "/ · " + said::review::spectrum_place(std::to_string(weighed.heard.size())), {});
    bar_->show(heading_, chips);

    const std::vector<float> together = bands_together(weighed.heard);
    std::vector<double> bands;

    for (std::size_t column = 0; column < spectrum_columns && !together.empty(); ++column) {
        const std::size_t from = column * together.size() / spectrum_columns;
        const std::size_t to = std::max(from + 1, (column + 1) * together.size() / spectrum_columns);
        double power = 0;

        for (std::size_t band = from; band < to; ++band) power += std::pow(10.0, static_cast<double>(together[band]) / 10.0);

        bands.push_back(10.0 * std::log10(power / static_cast<double>(to - from)));
    }

    if (!bands.empty()) {
        const double top = *std::max_element(bands.begin(), bands.end());

        sections_->start_section(said::review::spectrum_heading());

        for (int row = 0; row < rows; ++row) {
            const double upper = top - row_db * row;
            std::string drawn;

            for (const double band : bands) drawn += band >= upper - row_db / 2 ? "█" : band >= upper - row_db ? "▄" : " ";

            sections_->line(padded(std::to_string(static_cast<int>(-row_db * row)) + " dB", 8) + drawn, row < rows - 3 ? std::string{} : "hint");
        }

        const double nyquist = static_cast<double>(first.rate) / 2000.0;
        std::string axis(bands.size(), ' ');

        for (int mark = 0; mark <= static_cast<int>(nyquist); mark += nyquist > 30.0 ? 8 : 4) {
            const std::string label = std::to_string(mark);
            const auto column = static_cast<std::size_t>(static_cast<double>(mark) / nyquist * static_cast<double>(bands.size()));

            if (column + label.size() <= axis.size()) axis.replace(column, label.size(), label);
        }

        sections_->line(padded({}, 8) + axis + " kHz", "hint");
    }

    sections_->start_section(said::review::evidence_heading());

    const auto evidence = [this](const std::string& name, const std::string& value, const std::string& why) {
        const std::string start = padded(name, 14) + padded(value, 18);
        tal::Label& made = sections_->line(start + why);

        made.marks = {tal::Mark{0, name.size(), "faint", {}}, tal::Mark{start.size(), start.size() + why.size(), "faint", {}}};
    };

    if (once_lossy) {
        double slope = 0;
        double holes = 0;

        for (const SpectrumJudged& spectrum : weighed.heard) {
            slope += spectrum.slope;
            holes += spectrum.holes;
        }

        slope /= static_cast<double>(weighed.heard.size());
        holes /= static_cast<double>(weighed.heard.size());

        const auto telling = std::count_if(weighed.heard.begin(), weighed.heard.end(), [](const SpectrumJudged& spectrum) { return spectrum.lossy >= lossy_from; });

        if (cutoff) evidence(said::review::evidence_cutoff(), kilohertz + " kHz", said::review::evidence_cutoff_why(std::to_string(static_cast<int>(lowpass_kilobits(static_cast<std::uint32_t>(*cutoff)) + 0.5))));
        else evidence(said::review::evidence_cutoff(), said::review::evidence_whole(), {});

        evidence(said::review::evidence_slope(), said::review::evidence_slope_value(std::to_string(static_cast<int>(slope + 0.5))), said::review::evidence_slope_why());
        evidence(said::review::evidence_holes(), said::review::evidence_holes_value(std::to_string(static_cast<int>(holes * 100.0 + 0.5))), said::review::evidence_holes_why());
        evidence(said::review::evidence_tracks(), said::review::evidence_tracks_value(std::to_string(telling), std::to_string(weighed.heard.size())), {});
        sections_->line(said::review::lossy_verdict(tal::text::number(*weighed.lossy, 2)), "title");
        sections_->line(said::review::lossy_hint(), "hint");
    } else {
        if (weighed.upsampled) evidence(said::review::evidence_upsampled(), tal::text::number(static_cast<double>(first.rate) / 1000.0, 1) + " kHz", said::review::evidence_upsampled_why());

        if (weighed.padded) evidence(said::review::evidence_padded(), said::review::evidence_padded_value(std::to_string(first.used), std::to_string(first.depth)), said::review::evidence_padded_why());

        sections_->line(said::review::hires_verdict(), "title");
        sections_->line(said::review::hires_reclaim(tal::text::size(weighed.reclaim)), "hint");
    }

    detail_ = sections_->lines();
}

// The suggestion `one` to remove or to replace a title in the pane: its name with chips (a copy,
// recorded in a cinema, a classic, its IMDb rating) and its place; the six factors of its quality,
// each its value, a bar of its factor, ▲ or ▼ by its share against what is usual in the library
// (unknown ones said so, taken as usual); its value (the rating weighed, the genres); and the
// verdict: the chance it is kept and what removing it frees, the better copy; the ceiling and the
// gain; of an episode, how it stands against its season.
void ItemPane::show_assessment(const Suggestion& one) {
    const Assessed& weighed = *one.assessed;
    std::vector<SheetChip> chips;

    if (weighed.copy) chips.push_back(SheetChip{said::review::reason_copy(), false, true});

    if (weighed.release && weighed.release->bootleg) chips.push_back(SheetChip{said::review::bootleg(), false, true});

    if (weighed.classic) chips.push_back(SheetChip{said::review::classic(), false, false, {}, false, true});

    if (weighed.rated) {
        const std::uint32_t votes = weighed.rated->votes;
        std::string counted;

        if (votes >= 1'000'000) counted = said::sheet::votes_millions(tal::text::number(static_cast<double>(votes) / 1'000'000.0, 1));
        else if (votes >= 1'000) counted = said::sheet::votes_thousands(std::to_string(votes / 1'000));
        else counted = std::to_string(votes);

        chips.push_back(SheetChip{"IMDb " + said::sheet::imdb_rating(votes >= 1'000 ? 5 : votes, tal::text::number(weighed.rated->rating, 1), counted)});
    }

    heading_ = one.name;
    head_->show(heading_, chips, weighed.episode.empty() ? one.place : weighed.episode, {});
    bar_->show(heading_, chips);

    const int score = static_cast<int>(weighed.quality.score + 0.5);

    sections_->start_section(said::review::quality_heading() + " · " + said::review::quality_this(std::to_string(score)));

    const std::array<std::string, factors> names{said::review::factor_picture(), said::review::factor_bits(), said::review::factor_origin(),
                                                 said::review::factor_sound(), said::review::factor_whole(), said::review::factor_range()};
    int wide = 0;

    for (const std::string& name : names) wide = std::max(wide, tal::text::width(name));

    for (std::size_t at = 0; at < factors; ++at) {
        std::string value = said::review::unknown();

        if (weighed.release && weighed.quality.known[at]) {
            const Release& release = *weighed.release;

            switch (static_cast<Factor>(at)) {
                case Factor::picture: value = std::to_string(release.wide) + "×" + std::to_string(release.high) + (release.codec.empty() ? "" : " · " + upper(release.codec)); break;
                case Factor::bits: {
                    const double frames = release.frames > 0.0 ? release.frames : 24000.0 / 1001.0;
                    const double per_pixel = static_cast<double>(release.picture_bitrate) / (static_cast<double>(release.wide) * static_cast<double>(release.high) * frames);
                    const std::string megabits = tal::text::number(static_cast<double>(release.picture_bitrate) / 1e6, 1);

                    value = release.picture_guessed ? said::review::bits_guessed(tal::text::number(per_pixel, 3), megabits) : said::review::bits_value(tal::text::number(per_pixel, 3), megabits);

                    break;
                }
                case Factor::origin: value = release.bootleg ? said::review::bootleg() : release.origin ? std::string{origin_named(*release.origin)} : said::review::unknown(); break;
                case Factor::sound:
                    if (release.sound) {
                        const std::uint16_t channels = release.sound->channels;
                        const std::string layout = channels >= 8 ? "7.1" : channels >= 6 ? "5.1" : channels == 1 ? "1.0" : "2.0";

                        value = upper(release.sound->codec) + " " + layout + (release.sound->bitrate > 0 ? " · " + std::to_string(release.sound->bitrate / 1000) + " kb/s" : std::string{});
                    }
                    break;
                case Factor::whole: value = release.length ? said::review::whole_alone(std::to_string(release.length->count() / 60)) : said::review::unknown(); break;
                case Factor::range: value = release.hdr ? std::string{"HDR"} : std::to_string(release.depth > 0 ? release.depth : 8) + " bit"; break;
            }
        }

        constexpr std::size_t bar = 10;
        const double part = weighed.quality.parts[at];
        const auto full = static_cast<std::size_t>(std::clamp(part, 0.0, 1.0) * static_cast<double>(bar) + 0.5);
        std::string drawn;

        for (std::size_t cell = 0; cell < bar; ++cell) drawn += cell < full ? "█" : "░";

        const double usual = weighed.usual[at];
        const double share = usual > 0.0 && part > 0.0 ? factor_weights[at] * std::log(part / usual) : 0.0;
        const std::string sign = !weighed.quality.known[at] ? "·" : share > 0.01 ? "▲" : share < -0.01 ? "▼" : "·";

        sections_->line(padded(names[at], wide + 2) + padded(value, 30) + drawn + " " + sign, weighed.quality.known[at] ? std::string{} : "hint");
    }

    if (std::find(weighed.quality.known.begin(), weighed.quality.known.end(), false) != weighed.quality.known.end()) sections_->line(said::review::unknown_note(), "hint");

    sections_->start_section(said::review::value_heading());

    if (weighed.rated)
        sections_->line(said::review::rating_line(tal::text::number(weighed.rated->rating, 1), tal::text::number(weighed.value - weighed.lift, 2), tal::text::number(weighed.prior.mean, 1),
                                                  std::to_string(static_cast<long long>(weighed.prior.votes))));
    else sections_->line(weighed.prior.mean > 0.0 ? said::review::unrated(tal::text::number(weighed.prior.mean, 1)) : said::review::unrated_alone(), "hint");

    if (weighed.genres_known) sections_->line(said::review::genres_lift(tal::text::number(weighed.lift, 2)));
    else sections_->line(said::review::genres_none(), "hint");

    sections_->start_section(said::review::verdict());

    if (one.group == Suggested::remove) {
        if (weighed.copy && weighed.copy_quality) sections_->line(said::review::copy_better(weighed.copy_of + "/", std::to_string(static_cast<int>(*weighed.copy_quality + 0.5))));

        const std::string chance = std::to_string(static_cast<int>(weighed.keep * 100.0 + 0.5));

        sections_->line(weighed.taught > 0 ? said::review::keep_chance_taught(weighed.taught, chance, std::to_string(weighed.taught)) : said::review::keep_chance(chance));
        sections_->line(said::review::reclaim_item(tal::text::size(weighed.bytes)), "hint");
    } else if (!weighed.episode.empty() && weighed.season_quality) {
        sections_->line(said::review::outlier(std::to_string(score), std::to_string(static_cast<int>(*weighed.season_quality + 0.5))));
    } else if (weighed.ceiling) {
        sections_->line(said::review::ceiling(std::to_string(static_cast<int>(*weighed.ceiling + 0.5)), std::to_string(static_cast<int>(*weighed.ceiling - weighed.quality.score + 0.5))));
    }

    detail_ = sections_->lines();
}

// What is there already beside the item `one` that comes: of a film its picture, sound, subtitles,
// length and size side by side, the better standing out, and what is proposed; of a series how many
// episodes are there and come. Then the answers `offered`, the one chosen marked.
void ItemPane::show_clash(const Intake::Item& one, const std::vector<Settling>& offered) {
    const Clash& clash = *one.clash;

    sections_->start_section(said::intake::there_already());

    if (!clash.series) {
        const auto picture = [](const Release& release) {
            const std::string tier = resolution_tier(release) >= 0 ? resolution_said(release) : std::string{};
            const std::string codec = upper(release.codec);

            const std::string made = tier + (tier.empty() || codec.empty() ? "" : " ") + codec + (release.hdr ? " HDR" : "");

            return made.empty() ? std::string{"—"} : made;
        };
        const auto languages = [](const std::vector<std::string>& all) {
            std::string joined;

            for (const std::string& language : all) joined += (joined.empty() ? "" : ", ") + (language.empty() ? std::string{"?"} : language);

            return joined.empty() ? std::string{"—"} : joined;
        };
        const auto has = [&clash](std::initializer_list<Merit> merits, bool better) {
            const std::vector<Merit>& all = better ? clash.comparison.better : clash.comparison.worse;

            return std::any_of(merits.begin(), merits.end(), [&all](Merit one_merit) { return std::find(all.begin(), all.end(), one_merit) != all.end(); });
        };
        struct Compared {
            std::string what;
            std::string there;
            std::string coming;
            std::initializer_list<Merit> merits;
        };
        const auto bitrate = [](const Release& release) { return release.bitrate > 0 ? bitrate_said(release.bitrate) : std::string{"—"}; };
        std::vector<Compared> rows{
            {said::intake::picture_row(), picture(clash.there), picture(clash.coming), {Merit::resolution, Merit::hdr, Merit::depth, Merit::codec, Merit::bitrate}},
            {said::intake::sound_row(), languages(clash.there.sounds), languages(clash.coming.sounds), {Merit::polish_sound, Merit::sounds}},
            {said::intake::subtitles_row(), languages(clash.there.subtitles), languages(clash.coming.subtitles), {Merit::polish_subtitles}},
            {said::intake::length_row(), clash.there.length ? clock_of(*clash.there.length) : std::string{"—"}, clash.coming.length ? clock_of(*clash.coming.length) : std::string{"—"}, {}},
            {said::intake::size_row(), tal::text::size(clash.there.size), tal::text::size(clash.coming.size), {}},
        };

        if (one.known.comics) {
            const auto sized = [](const Release& release) { return release.wide > 0 ? std::to_string(release.wide) + " × " + std::to_string(release.high) : std::string{"—"}; };
            const auto paged = [](const Release& release) { return release.pages > 0 ? std::to_string(release.pages) : std::string{"—"}; };

            rows.erase(rows.begin(), rows.begin() + 4);
            rows.insert(rows.begin(), Compared{said::comics::pages_row(), paged(clash.there), paged(clash.coming), {Merit::pages}});
            rows.insert(rows.begin(), Compared{said::comics::sized_row(), sized(clash.there), sized(clash.coming), {Merit::resolution}});
            rows.insert(rows.begin(), Compared{said::intake::format_row(), clash.there.codec, clash.coming.codec, {}});
        }

        if (one.known.book) {
            rows.erase(rows.begin(), rows.begin() + 3);
            rows.insert(rows.begin(), Compared{said::intake::format_row(), upper(clash.there.codec), upper(clash.coming.codec), {}});

            if (intake_->library().holding == Holding::audiobooks) rows.insert(rows.begin() + 1, Compared{said::intake::bitrate_row(), bitrate(clash.there), bitrate(clash.coming), {Merit::bitrate}});
            else rows.erase(rows.begin() + 1);
        }

        const std::string there_column = said::intake::there_column();
        const std::string coming_column = said::intake::coming_column();
        int first = 0;
        int second = tal::text::width(there_column);

        for (const Compared& row : rows) {
            first = std::max(first, tal::text::width(row.what));
            second = std::max(second, tal::text::width(row.there));
        }

        sections_->line(padded({}, first + 2) + padded(there_column, second + 2) + coming_column, "hint");

        for (const Compared& row : rows) {
            const std::string start = padded(row.what, first + 2);
            const std::string middle = padded(row.there, second + 2);
            std::string text = start + middle + row.coming;

            tal::Label& made = sections_->line(text);
            std::vector<tal::Mark> marks;

            if (has(row.merits, true)) {
                marks.push_back(tal::Mark{start.size(), start.size() + row.there.size(), "worse", {}});
                marks.push_back(tal::Mark{start.size() + middle.size(), text.size(), "better", {}});
            } else if (has(row.merits, false)) {
                marks.push_back(tal::Mark{start.size(), start.size() + row.there.size(), "better", {}});
                marks.push_back(tal::Mark{start.size() + middle.size(), text.size(), "worse", {}});
            }

            made.marks = std::move(marks);
        }

        sections_->line(said::intake::proposed(compared_said(clash), settling_said(clash.comparison.proposed, false)), "hint");
    } else {
        sections_->line(said::incoming::series_counts(std::to_string(clash.episodes_there), std::to_string(clash.episodes_coming), std::to_string(clash.episodes_both)));
    }

    tal::Row& answers = sections_->children().add<tal::Row>(1);

    for (auto& [how, action] : settles_) {
        if (std::find(offered.begin(), offered.end(), how) == offered.end()) continue;

        tal::Button& made = answers.children().add<tal::Button>(action);

        if (clash.settling == how) made.add_class("chosen");
    }

    sections_->keep_words(said::intake::now_settled(settling_said(clash.settling, clash.series)));
}

// The section of the description of another film beside the item `one`
// (`Intake::Item::redescribed`): each field as it says it and as the source does, the first faint,
// those that differ standing out.
void ItemPane::show_other_description(const Intake::Item& one) {
    if (one.redescribed.empty()) return;

    sections_->start_section(said::review::redescribed(one.known.misdescribed));

    int widest = 0;
    int was_widest = 0;

    for (const Redescribed& row : one.redescribed) {
        widest = std::max(widest, tal::text::width(row.field));
        was_widest = std::max(was_widest, tal::text::width(row.was));
    }

    for (const Redescribed& row : one.redescribed) {
        const std::string start = padded(row.field, widest) + "  ";
        const std::string was = padded(row.was, was_widest);
        const std::string text = start + was + "  → " + row.now;
        tal::Label& made = sections_->line(text);
        std::vector<tal::Mark> marks{tal::Mark{0, row.field.size(), "why", {}}};

        if (row.was != row.now) {
            marks.push_back(tal::Mark{start.size(), start.size() + row.was.size(), "bad", {}});
            marks.push_back(tal::Mark{text.size() - row.now.size(), text.size(), "add", {}});
        }

        made.marks = std::move(marks);
    }
}

// The section of what the item `one` is furnished with (`Intake::Item::adds`): each file, where it
// goes and where it comes from; while it is being fetched, that it is; what could not be had.
void ItemPane::show_adds(const Intake::Item& one) {
    if (one.kept != Kept::none || (one.adds.empty() && one.unfurnished.empty() && !intake_->recognizing())) return;

    adds_->start_section(said::intake::adds());

    int widest = 0;

    for (const Furnishing& add : one.adds) widest = std::max(widest, tal::text::width(std::string{add.to.name()}));

    for (const Furnishing& add : one.adds) {
        const std::string start = "+ " + padded(std::string{add.to.name()}, widest) + "  ";

        adds_->line(start + add.from).marks = std::vector<tal::Mark>{tal::Mark{0, 1, "add", {}}, tal::Mark{start.size(), start.size() + add.from.size(), "why", {}}};
    }

    if (!one.unfurnished.empty()) adds_->line(said::intake::unfurnished(one.unfurnished), "hint");
    else if (one.adds.empty()) adds_->line(said::intake::furnishing(), "hint");
}

// The section of what the files of the book `one` are to say otherwise of it
// (`Intake::tags_changed`): each field as they say it, the first faint, and as they will, with how
// many files change; EPUB files that are protected are told, for they stay as they are.
void ItemPane::show_tags(const Intake::Item& one) {
    if (one.known.comics) {
        show_describing(one);

        return;
    }

    const BookChanges changes = intake_->tags_changed(one);

    if (changes.files == 0 && changes.sealed == 0) return;

    const std::string name = intake_->library().holding == Holding::audiobooks ? said::books::tags() : said::books::package();

    adds_->start_section(changes.files > 0 ? name + " · " + said::books::files(changes.files, std::to_string(changes.files)) : name);

    list_changes(changes_said(changes));

    if (changes.sealed > 0) adds_->line(said::books::sealed(changes.sealed, std::to_string(changes.sealed)), "hint");
}

// The lines `rows` of what files are to say otherwise, the field faint, what it says and what it is
// to say marked.
void ItemPane::list_changes(const std::vector<ChangeSaid>& rows) {
    for (const ChangeSaid& row : rows) {
        std::vector<tal::Mark> marks{tal::Mark{0, row.field_end, "why", {}}, tal::Mark{row.was, row.was_end, "bad", {}}, tal::Mark{row.as, row.text.size(), "add", {}}};

        adds_->line(row.text).marks = std::move(marks);
    }
}

// The section of what the files of the comics `one` are to say otherwise of them
// (`Intake::Item::describing`), with how many change, and how many nothing can be written into.
void ItemPane::show_describing(const Intake::Item& one) {
    const std::size_t files = one.describing.says.size();
    const std::size_t sealed = one.describing.sealed;

    if (files == 0 && sealed == 0) return;

    std::vector<FieldChange> rows;

    for (const ComicChange& change : changes_together(one.describing.says)) rows.push_back(FieldChange{comic_field_said(change.field), field_value_said(change.field, change.was), field_value_said(change.field, change.as)});

    adds_->start_section(said::comics::describing() + (files > 0 ? " · " + said::books::files(files, std::to_string(files)) : std::string{}));
    list_changes(changes_laid(rows));

    if (sealed > 0) adds_->line(said::comics::sealed(sealed, std::to_string(sealed)), "hint");
}

// The picture of the item `one` in its head: its own artwork (a picture of its files that goes in),
// else the poster or cover it is furnished with, else the thumbnail of the candidate it is named
// by, else the first page of its first comic; none without any. Each fetched once
// (`fetch_picture`).
void ItemPane::show_picture(const Intake::Item& one) {
    HeadPicture& picture = head_->picture();
    std::string key;
    bool disk = false;

    for (const Sifted& file : one.files) {
        const std::string ending = tal::text::lowered(file.from.extension());

        if (file.said.lot == Lot::kept && !file.to.empty() && std::find(picture_endings.begin(), picture_endings.end(), ending) != picture_endings.end()) {
            key = file.from.text();
            disk = true;

            break;
        }
    }

    for (const Furnishing& add : one.adds) {
        const std::string name = tal::text::lowered(add.to.name());

        if (!key.empty() || (name != "poster.jpg" && name != "cover.jpg" && name != "cover.png")) continue;

        key = "add:" + add.to.text();

        if (!pictures_.contains(key)) pictures_.emplace(key, add.content);
    }

    if (key.empty() && one.kept == Kept::none && one.found.consulted) {
        const std::size_t which = one.picked.value_or(one.found.consulted->judged.best);

        if (which < one.found.consulted->candidates.size()) key = one.found.consulted->candidates[which].thumbnail;
    }

    if (key.empty() && one.kept == Kept::none && one.known.comics && !one.known.comics->all.empty() && !one.known.comics->all.front().broken) {
        const tal::Path first{one.known.comics->all.front().from};

        key = (first.absolute() ? first : intake_->root() / one.known.comics->all.front().from).text();
        disk = true;
    }

    if (key == picture_key_) return;

    picture_key_ = key;

    const auto held = pictures_.find(key);

    if (key.empty() || held == pictures_.end() || held->second.empty()) picture.clear();
    else picture.hold(held->second);

    if (!key.empty() && held == pictures_.end()) {
        pictures_.emplace(key, tal::Bytes{});
        fetching_.insert(key);
        fetches_.run(fetch_picture(key, disk));
    }

    picture.set_loading(fetching_.contains(key));
}

// The picture `key` (a file of the disk, when `disk`, or the first page of a comic there, else an
// address on the web) fetched and kept; shown when it is still the one wanted, which loads till
// then. One that fails stays blank.
tal::Task<void> ItemPane::fetch_picture(std::string key, bool disk) {
    tal::Bytes picture;

    try {
        const std::string ending = tal::text::lowered(tal::Path{key}.extension());
        const bool drawn = std::find(picture_endings.begin(), picture_endings.end(), ending) != picture_endings.end();

        if (disk && !drawn) picture = co_await comic_cover(intake_->files(), tal::Path{key});
        else if (disk) picture = (co_await intake_->files()->read(tal::Path{key})).value_or(tal::Bytes{});
        else picture = co_await picture_from(tal::Port<Web>{}, key);
    } catch (const tal::Trouble&) {
        picture.clear();
    }

    fetching_.erase(key);
    pictures_[key] = picture;

    if (key != picture_key_) co_return;

    head_->picture().set_loading(false);

    if (!picture.empty()) head_->picture().hold(std::move(picture));
}


// The tracks of the album in `folder` read (`album_tracks`) for its seeking, which began without
// them (an album in its place, sure of its tags, was not asked about): it weighs its releases by
// them too (`AlbumSeeking::take_tracks`), while it is still the seeking of that place.
tal::Task<void> ItemPane::read_album_tracks(tal::Path folder) {
    std::vector<Track> tracks = co_await album_tracks(intake_->files(), folder, this_year(tal::Port<tal::Clock>{}));
    const auto found = albums_.find(folder.text());

    if (tracks.empty() || found == albums_.end() || found->second == nullptr || !found->second->clues().tracks.empty()) co_return;

    found->second->take_tracks(std::move(tracks));
}
}
