#include "twa/plan.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/seam.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/nfo.hpp"
#include "twa/shelf.hpp"

#include "image.hpp"
#include "xml.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// NFO for series: tvshow.nfo, season.nfo in layouts with a season directory, and the NFO of every
// episode, added to the plan after the candidate, from the series and episode details gathered by
// readying, with several roots in a file holding several episodes; and the series poster in its
// directory. The source is a fake.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

// A path from its UTF-8 spelling.
stdfs::path pathed(const std::string& one) { return talcite::fs::from_string(one); }

// A path as text with forward slashes, for comparing on every system.
std::string slashed(const stdfs::path& one) {
    std::string made = talcite::fs::to_string(one);

    std::replace(made.begin(), made.end(), '\\', '/');

    return made;
}

// The XML codec the NFO files are read and written with.
twa::codecs::Xml coded() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

// Creates a file under the root with the given content, making its directories; returns its path.
stdfs::path put(const stdfs::path& root, const std::string& relative, const std::string& content = "x") {
    const stdfs::path where = root / pathed(relative);

    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << content;

    return where;
}

// The whole content of a file, or empty when it cannot be read.
std::string inside(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    return {std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

// Whether a path relative to the root exists.
bool there(const stdfs::path& root, const std::string& relative) {
    std::error_code why;

    return stdfs::exists(root / pathed(relative), why);
}

// A film library at the root, in the given layout, writing NFO unless told otherwise.
Library shelf_of(const stdfs::path& root, Layout layout = Layout::jellyfin, bool described = true) {
    return Library{root, layout, Realm::film, described};
}

// The history of the library at the root.
History chronicle(const stdfs::path& root) { return History{root, twa::codecs::json()}; }

// The search candidate for Breaking Bad, with a poster address and its id in the fake source.
Candidate breaking() {
    Candidate made;

    made.source = "atrapa";
    made.id = "1396";
    made.poster = "https://obrazy/breaking.jpg";
    made.card.identity.kind = Kind::series;
    made.card.identity.title = "Breaking Bad";
    made.card.identity.years = Years{2008, 2013};
    made.card.description.set(Trait::ids, Value{std::map<std::string, std::string>{{"atrapa", "1396"}}});

    return made;
}

// The series card from the fake source's details: the candidate's card with a plot, a studio and
// the original language.
Card show_card() {
    Card made = breaking().card;

    made.description.set(Trait::plot, Value{std::string{"Nauczyciel chemii."}});
    made.description.set(Trait::studio, Value{std::vector<std::string>{"AMC"}});
    made.description.set(Trait::language, Value{std::string{"en"}});

    return made;
}

// An episode card from the source: title, original title, outline, as `Source::episodes` returns
// it.
Card episode_card(int season, int number, const std::string& title) {
    Card made;

    made.identity.kind = Kind::episode;
    made.identity.title = title;
    made.identity.number = number;
    made.identity.parent = std::make_shared<const Identity>(Identity{Kind::season, "", "", {}, season, {}, {}});
    made.description.set(Trait::original, Value{title});
    made.description.set(Trait::plot, Value{"Zarys " + std::to_string(season) + "x" + std::to_string(number) + "."});

    return made;
}

// A 20x8 PNG, the same as in the film poster trials.
talcite::Bytes picture() {
    constexpr unsigned char png[] = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x14,
        0x00, 0x00, 0x00, 0x08, 0x08, 0x06, 0x00, 0x00, 0x00, 0xf9, 0x9d, 0xdf, 0xed, 0x00, 0x00, 0x00, 0x16, 0x49, 0x44, 0x41,
        0x54, 0x78, 0xda, 0x63, 0xb0, 0xd9, 0x77, 0xf2, 0x3f, 0x35, 0x31, 0xc3, 0x08, 0x34, 0x70, 0x14, 0x50, 0x0c, 0x00, 0x95,
        0xa6, 0xdc, 0xa1, 0x9f, 0x6d, 0x4f, 0xb7, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};

    talcite::Bytes made;

    for (const unsigned char one : png) made.push_back(std::byte{one});

    return made;
}

// The fake source: series details, the episodes of seasons (or a refusal) and a poster; it counts
// the questions.
class Captioned : public Source {
public:
    // The display name of the fake source.
    [[nodiscard]] std::string_view name() const override { return "Atrapa"; }

    // The id of the fake source.
    [[nodiscard]] std::string_view id() const override { return "atrapa"; }

    // The fake source knows every kind.
    [[nodiscard]] bool suits(Kind) const override { return true; }

    // Every search finds Breaking Bad.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        return talcite::ready(std::vector<Candidate>{breaking()});
    }

    // The series details, counted in `details`.
    [[nodiscard]] talcite::Promise<Card> detail_card(Candidate, Tongue) {
        details.fetch_add(1);

        return talcite::ready(Card(show_card()));
    }

    // The candidate with the card `detail_card` gives.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue tongue) override {
        return detail_card(one, tongue).then([one](Card made) mutable {
            one.card = std::move(made);

            return one;
        });
    }

    // The episodes of a season, recording which seasons and languages were asked for; refuses while
    // `failing` is set.
    [[nodiscard]] talcite::Promise<Episodes> episodes(Candidate show, int season, Tongue) override {
        {
            const std::lock_guard<std::mutex> held{guard_};

            seasons.insert(season);

            const std::string* language = show.card.description.get<std::string>(Trait::language);

            languages.push_back(language != nullptr ? *language : "");
        }

        return talcite::run(talcite::io(), [this, season]() -> Episodes {
            if (failing.load()) {
                throw SourceTrouble{SourceTrouble::Why::broken, "The fake is silent."};
            }

            Episodes made;

            // The source does not know the title of episode 2x1, so the title from the disk stays.
            for (int number = 1; number <= 3; ++number)
                made.cards.push_back(episode_card(season, number,
                                            season == 2 && number == 1 ? std::string{}
                                                                       : "Odcinek " + std::to_string(season) + "x" + std::to_string(number)));

            return made;
        });
    }

    // The poster, counted in `posters`.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        posters.fetch_add(1);

        return talcite::ready(talcite::Bytes(picture()));
    }

    std::atomic<int> details{0};
    std::atomic<int> posters{0};
    std::atomic<bool> failing{false};
    std::set<int> seasons;
    std::vector<std::string> languages;

private:
    std::mutex guard_;
};

// A search in the one given source, in Polish with English as the fallback.
Search searched(const std::shared_ptr<Source>& one) {
    Search made;

    made.sources.push_back(talcite::Seam<Source>{one});
    made.tongue = Tongue{"pl-PL", "en-US"};

    return made;
}

// The image provider that decodes posters.
talcite::Seam<talcite::ImageProvider> images() {
    return talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()};
}

// The library's plan with the candidate chosen for the first series item, by the same road as a
// person's choice, reduced to that series alone, certain, as the plan window returns it.
Plan chose(const Library& on) {
    Plan made = planned(on, coded()).get();

    std::size_t at = 0;

    while (at < made.placements.size() && made.placements[at].parts.empty()) ++at;

    if (at == made.placements.size()) throw std::runtime_error{"The plan has no series."};

    made.placements[at].candidates = {Ranked{breaking(), 1.0}};

    Plan picked = chosen(std::move(made), at, 0).get();

    Placement one = picked.placements[at];

    one.standing = Standing::certain;

    picked.placements = {one};
    picked.clashes.clear();

    return picked;
}

// The NFO steps of an item as one text: `+` for new, `~` for filled in.
std::string notes(const Placement& one) {
    std::string made;

    for (const Step& step : one.steps)
        if (const auto* wrote = std::get_if<Wrote>(&step))
            made += std::string{made.empty() ? "" : " | "} + (wrote->fresh ? "+ " : "~ ") + slashed(wrote->at);

    return made;
}

// An episode from an NFO file: the title and plot of the root with that number.
struct Told {
    std::string title;
    std::string plot;
};

// Reads the episode with the given number from an NFO file.
Told episode_in(const stdfs::path& where, int number) {
    Nfo one{coded()};

    one.bytes(talcite::bytes(inside(where)));
    one.aim(number);

    const Description told = one.description();
    const std::string* plot = told.get<std::string>(Trait::plot);

    return Told{one.title(), plot != nullptr ? *plot : std::string{}};
}

// How many episode roots an NFO file has.
std::size_t roots_in(const stdfs::path& where) {
    const std::string text = inside(where);

    std::size_t made = 0;

    for (std::size_t at = text.find("<episodedetails>"); at != std::string::npos; at = text.find("<episodedetails>", at + 1)) ++made;

    return made;
}

}

// --- NFO steps in the plan ----------------------------------------------------------------------

// After the candidate, a series gets NFO steps at the end: for the series, for each season in its
// directory (Jellyfin) and for every episode beside its video, under the same stem, including an
// episode that already stands in place.
TRIAL("Series: NFO for the series, seasons and episodes after the candidate") {
    const stdfs::path root = nooked("twa-l9b2-kroki");

    put(root, "Breaking.Bad.S01E01.720p.mkv", "e1");
    put(root, "Breaking.Bad.S01E02E03.mkv", "e2");
    put(root, "Breaking Bad (2008-2013)/Season 02/Breaking Bad S02E01 - Grilled.mkv", "e4");

    const Placement one = chose(shelf_of(root)).placements.front();

    SAME(notes(one), std::string{"+ Breaking Bad (2008-2013)/tvshow.nfo | + Breaking Bad (2008-2013)/Season 01/season.nfo | + Breaking Bad (2008-2013)/Season 02/season.nfo | + Breaking Bad (2008-2013)/Season 02/Breaking Bad S02E01 - Grilled.nfo | + Breaking Bad (2008-2013)/Season 01/Breaking Bad S01E01.nfo | + Breaking Bad (2008-2013)/Season 01/Breaking Bad S01E02-E03.nfo"});
}

// Kodi describes seasons in the series NFO, so there is no season.nfo (and it names the series by
// its first year alone); a library without NFO (Plex) gets no step at all, and recognition from the
// disk, without a candidate, has nothing to add.
TRIAL("Series: no season.nfo in Kodi, no NFO in a library without descriptions or without a candidate") {
    const stdfs::path root = nooked("twa-l9b2-uklady");

    put(root, "Breaking.Bad.S01E01.720p.mkv", "e1");

    SAME(notes(chose(shelf_of(root, Layout::kodi)).placements.front()),
         std::string{"+ Breaking Bad (2008)/tvshow.nfo | + Breaking Bad (2008)/Season 01/Breaking Bad S01E01.nfo"});

    OUGHT(notes(chose(shelf_of(root, Layout::jellyfin, false)).placements.front()).empty());

    for (const Placement& each : planned(shelf_of(root), coded()).get().placements) OUGHT(notes(each).empty());
}

// An NFO that already exists is filled in (`~`): tvshow.nfo in a series directory that is being
// renamed (the disk is asked for it under the name from before the move), and an episode NFO that
// travels with its video as a companion file.
TRIAL("Series: NFO filled in, in a renamed directory and travelling with the video") {
    const stdfs::path root = nooked("twa-l9b2-uzupelniane");

    put(root, "Breaking.Bad.2008.1080p/tvshow.nfo", "<tvshow><title>Breaking Bad</title></tvshow>");
    put(root, "Breaking.Bad.2008.1080p/Season 01/Breaking.Bad.S01E01.mkv", "e1");
    put(root, "Breaking.Bad.2008.1080p/Season 01/Breaking.Bad.S01E01.nfo", "<episodedetails/>");

    SAME(notes(chose(shelf_of(root)).placements.front()),
         std::string{"~ Breaking Bad (2008-2013)/tvshow.nfo | + Breaking Bad (2008-2013)/Season 01/season.nfo | ~ Breaking Bad (2008-2013)/Season 01/Breaking Bad S01E01.nfo"});
}

// An episode that stays behind because of a clash (here its subtitles' place is taken) gets no
// NFO, and neither does its season when nothing in it moves. A second file of an episode the
// season holds writes no NFO of its own: the episode's NFO is the one in place, once.
TRIAL("Series: an episode in a clash and its empty season get no NFO") {
    const stdfs::path root = nooked("twa-l9b2-kolizja");

    put(root, "Breaking.Bad.S01E01.mkv", "e1");
    put(root, "Breaking.Bad.S02E01.mkv", "e4");
    put(root, "Breaking.Bad.S02E01.srt", "napisy");
    put(root, "Breaking Bad (2008-2013)/Season 02/Breaking Bad S02E01.srt", "inne");

    SAME(notes(chose(shelf_of(root)).placements.front()),
         std::string{"+ Breaking Bad (2008-2013)/tvshow.nfo | + Breaking Bad (2008-2013)/Season 01/season.nfo | + Breaking Bad (2008-2013)/Season 01/Breaking Bad S01E01.nfo"});

    const stdfs::path twice = nooked("twa-l9b2-dwa-pliki");

    put(twice, "Breaking.Bad.S01E01.mkv", "e1");
    put(twice, "Breaking.Bad.S02E01.720p.mkv", "e4");
    put(twice, "Breaking Bad (2008-2013)/Season 02/Breaking Bad S02E01 - Grilled.mkv", "inny");

    SAME(notes(chose(shelf_of(twice)).placements.front()),
         std::string{"+ Breaking Bad (2008-2013)/tvshow.nfo | + Breaking Bad (2008-2013)/Season 01/season.nfo"
                     " | + Breaking Bad (2008-2013)/Season 02/season.nfo | + Breaking Bad (2008-2013)/Season 02/Breaking Bad S02E01 - Grilled.nfo"
                     " | + Breaking Bad (2008-2013)/Season 01/Breaking Bad S01E01.nfo"});

    // The second file under the episode's very name, once its own: one NFO all the same.
    const stdfs::path same_name = nooked("twa-l9b2-dwa-pliki-nazwa");

    put(same_name, "Breaking.Bad.S01E01.mkv", "e1");
    put(same_name, "Breaking.Bad.S02E01.mkv", "e4");
    put(same_name, "Breaking Bad (2008-2013)/Season 02/Breaking Bad S02E01.mkv", "inny");

    SAME(notes(chose(shelf_of(same_name)).placements.front()),
         std::string{"+ Breaking Bad (2008-2013)/tvshow.nfo | + Breaking Bad (2008-2013)/Season 01/season.nfo"
                     " | + Breaking Bad (2008-2013)/Season 02/season.nfo | + Breaking Bad (2008-2013)/Season 02/Breaking Bad S02E01.nfo"
                     " | + Breaking Bad (2008-2013)/Season 01/Breaking Bad S01E01.nfo"});
}

// A file or film in place of the series directory blocks the whole series, and then there is no NFO
// at all.
TRIAL("Series: a fully blocked series has no NFO steps") {
    const stdfs::path root = nooked("twa-l9b2-zablokowany");

    put(root, "Breaking.Bad.S01E01.mkv", "e1");
    put(root, "Breaking Bad (2008-2013)", "plik w miejscu katalogu");

    Plan made = planned(shelf_of(root), coded()).get();

    std::size_t at = 0;

    while (made.placements[at].parts.empty()) ++at;

    made.placements[at].candidates = {Ranked{breaking(), 1.0}};

    OUGHT(notes(chosen(std::move(made), at, 0).get().placements[at]).empty());
}

// --- Readying and running -----------------------------------------------------------------------

// Readying: the series details, then one question per season (with the series card, which knows the
// original language), and every episode takes its cards: a file with two episodes takes two. The
// run writes tvshow.nfo with the series description, season.nfo with the season's number and title,
// and the episode NFO with the title and outline from the source; a file with two episodes has two
// `<episodedetails>` roots, as in Kodi. Undo removes all the new NFO files.
TRIAL("Series: readying gives episode details, the run writes NFO, undo removes them") {
    const stdfs::path root = nooked("twa-l9b2-wykonanie");

    put(root, "Breaking.Bad.S01E01.720p.mkv", "e1");
    put(root, "Breaking.Bad.S01E02E03.mkv", "e2");

    const auto source = std::make_shared<Captioned>();

    const Plan ready = readied(chose(shelf_of(root)), searched(source), images()).get();
    const Placement& one = ready.placements.front();

    SAME(source->details.load(), 1);
    SAME(source->seasons, (std::set<int>{1}));
    SAME(source->languages, (std::vector<std::string>{"en"}));
    OUGHT(one.described.has_value());
    SAME(one.parts.size(), std::size_t{2});

    for (const Part& part : one.parts) SAME(part.described.size(), std::size_t{part.identity.through ? 2U : 1U});

    History history = chronicle(root);

    const Entry entry = carried(history, ready, {}, coded()).get().value();

    OUGHT(entry.missed.empty());

    const stdfs::path show = root / "Breaking Bad (2008-2013)";

    Nfo series{coded()};

    series.bytes(talcite::bytes(inside(show / "tvshow.nfo")));

    SAME(series.kind(), std::optional{Kind::series});
    SAME(series.title(), std::string{"Breaking Bad"});
    const Description about = series.description();

    SAME(*about.get<std::string>(Trait::plot), std::string{"Nauczyciel chemii."});

    Nfo season{coded()};

    season.bytes(talcite::bytes(inside(show / "Season 01" / "season.nfo")));

    SAME(season.kind(), std::optional{Kind::season});
    SAME(season.title(), std::string{"Season 1"});
    OUGHT(inside(show / "Season 01" / "season.nfo").find("<seasonnumber>1</seasonnumber>") != std::string::npos);

    const Told first = episode_in(show / "Season 01" / "Breaking Bad S01E01.nfo", 1);

    SAME(first.title, std::string{"Odcinek 1x1"});
    SAME(first.plot, std::string{"Zarys 1x1."});

    const stdfs::path double_nfo = show / "Season 01" / "Breaking Bad S01E02-E03.nfo";

    SAME(roots_in(double_nfo), std::size_t{2});
    SAME(episode_in(double_nfo, 2).title, std::string{"Odcinek 1x2"});
    SAME(episode_in(double_nfo, 3).title, std::string{"Odcinek 1x3"});
    SAME(episode_in(double_nfo, 3).plot, std::string{"Zarys 1x3."});

    const Entry undone = carried(history, reversed(history, entry).get()).get().value();

    OUGHT(undone.missed.empty());
    OUGHT(!there(root, "Breaking Bad (2008-2013)"));
    OUGHT(there(root, "Breaking.Bad.S01E02E03.mkv"));
}

// A season that did not arrive leaves its episodes without details; their NFO is written from the
// identity alone (season, number, title from the disk). A second run has nothing to add and touches
// nothing.
TRIAL("Series: episodes without details get NFO from their identity, and a second run changes nothing") {
    const stdfs::path root = nooked("twa-l9b2-bez-szczegolow");

    put(root, "Breaking.Bad.S01E01.Pilot.720p.mkv", "e1");

    const auto source = std::make_shared<Captioned>();

    source->failing = true;

    const Plan ready = readied(chose(shelf_of(root)), searched(source), images()).get();

    OUGHT(ready.placements.front().parts.front().described.empty());

    History history = chronicle(root);

    OUGHT(carried(history, ready, {}, coded()).get().value().missed.empty());

    const stdfs::path nfo = root / "Breaking Bad (2008-2013)" / "Season 01" / "Breaking Bad S01E01 - Pilot.nfo";

    SAME(episode_in(nfo, 1).title, std::string{"Pilot"});
    OUGHT(inside(nfo).find("<season>1</season>") != std::string::npos);
    OUGHT(inside(nfo).find("<episode>1</episode>") != std::string::npos);

    source->failing = false;

    const std::string before = inside(nfo);

    const Plan again = readied(chose(shelf_of(root)), searched(source), images()).get();
    const std::optional<Entry> second = carried(history, again, {}, coded()).get();

    // The details arrived this time, so the outline is added, but the title from the disk stays,
    // because an NFO is only filled in.
    SAME(episode_in(nfo, 1).title, std::string{"Pilot"});
    SAME(episode_in(nfo, 1).plot, std::string{"Zarys 1x1."});
    OUGHT(inside(nfo) != before);

    const std::string after = inside(nfo);

    // A third run has nothing to add: no NFO write in the entry, and the file the same to the byte.
    // Comparing bytes alone is not enough, because the signature carries the time only to the
    // second.
    const std::optional<Entry> third =
        carried(history, readied(chose(shelf_of(root)), searched(source), images()).get(), {}, coded()).get();

    if (third)
        for (const Step& step : third->steps) OUGHT(!std::holds_alternative<Wrote>(step));

    SAME(inside(nfo), after);
    OUGHT(second.has_value());
}

// A file with two episodes whose NFO describes only the first: the second is added as another root,
// and the first is only filled in.
TRIAL("Series: the NFO of a file with two episodes gets a second root") {
    const stdfs::path root = nooked("twa-l9b2-drugi-korzen");

    put(root, "Breaking Bad (2008-2013)/Season 01/Breaking Bad S01E02-E03.mkv", "e2");
    put(root, "Breaking Bad (2008-2013)/Season 01/Breaking Bad S01E02-E03.nfo",
        "<episodedetails><title>Własny</title><season>1</season><episode>2</episode></episodedetails>");

    const auto source = std::make_shared<Captioned>();

    const Plan ready = readied(chose(shelf_of(root)), searched(source), images()).get();

    OUGHT(carried(chronicle(root), ready, {}, coded()).get().value().missed.empty());

    const stdfs::path nfo = root / "Breaking Bad (2008-2013)" / "Season 01" / "Breaking Bad S01E02-E03.nfo";

    SAME(roots_in(nfo), std::size_t{2});
    SAME(episode_in(nfo, 2).title, std::string{"Własny"});
    SAME(episode_in(nfo, 2).plot, std::string{"Zarys 1x2."});
    SAME(episode_in(nfo, 3).title, std::string{"Odcinek 1x3"});
}

// The series poster lies in its directory as "poster". A series that already has a poster, even if
// the item starts as a season pack while the poster lies in the series directory in the library,
// does not download a second one.
TRIAL("Series: the series poster goes in its directory, and an existing one is enough") {
    const stdfs::path root = nooked("twa-l9b2-plakat");

    put(root, "Breaking.Bad.S01.720p/Breaking.Bad.S01E01.mkv", "e1");

    const auto source = std::make_shared<Captioned>();

    Plan plan = chose(shelf_of(root));

    plan.placements.front().pictured = true;

    const Plan ready = readied(plan, searched(source), images()).get();

    SAME(source->posters.load(), 1);

    const auto* moved = std::get_if<Moved>(&ready.placements.front().steps.back());

    OUGHT(moved != nullptr);
    SAME(slashed(moved->to), std::string{"Breaking Bad (2008-2013)/poster.png"});

    OUGHT(carried(chronicle(root), ready, {}, coded()).get().value().missed.empty());
    OUGHT(there(root, "Breaking Bad (2008-2013)/poster.png"));

    put(root, "Breaking.Bad.S02.720p/Breaking.Bad.S02E01.mkv", "e4");

    Plan more = chose(shelf_of(root));

    more.placements.front().pictured = true;

    const Plan second = readied(more, searched(source), images()).get();

    SAME(source->posters.load(), 1);
    OUGHT(!second.placements.front().pictured);
}

// --- NFO with several episodes ------------------------------------------------------------------

// `aim` points at the root of the episode with that number: the title, the description and `drop`
// speak of it, the number read as a number (01 is 1). An episode the file does not describe is
// absent; `describe` appends it at the end, and the signature appears once, before the first root.
// A single root without a number is the episode asked for, and says so (`unnumbered`). Without
// `aim`, the first root.
TRIAL("NFO: aim points at the episode's root, and a missing one is appended at the end") {
    Nfo one{coded()};

    one.bytes(talcite::bytes("<episodedetails><title>A</title><episode>1</episode><plot>Pierwszy.</plot></episodedetails>"
                             "<episodedetails><title>B</title><episode>2</episode><plot>Drugi.</plot></episodedetails>"));

    SAME(one.title(), std::string{"A"});

    one.aim(2);

    SAME(one.title(), std::string{"B"});

    {
        const Description told = one.description();

        SAME(*told.get<std::string>(Trait::plot), std::string{"Drugi."});
    }

    one.drop(Trait::plot);
    one.aim(1);

    {
        const Description told = one.description();

        SAME(*told.get<std::string>(Trait::plot), std::string{"Pierwszy."});
    }

    one.aim(3);

    SAME(one.title(), std::string{});
    OUGHT(one.description().all().empty());

    one.describe(episode_card(1, 3, "C"), Layout::jellyfin);

    SAME(one.title(), std::string{"C"});

    const std::string text = talcite::text(one.bytes());

    std::size_t roots = 0;

    for (std::size_t at = text.find("<episodedetails>"); at != std::string::npos; at = text.find("<episodedetails>", at + 1)) ++roots;

    SAME(roots, std::size_t{3});
    OUGHT(text.find("<plot>Drugi.</plot>") == std::string::npos);
    OUGHT(text.find("Twilight Archivist") < text.find("<episodedetails>"));
    SAME(text.find("Twilight Archivist"), text.rfind("Twilight Archivist"));

    Nfo bare{coded()};

    bare.bytes(talcite::bytes("<episodedetails><title>Bez numeru</title></episodedetails>"));
    bare.aim(5);

    SAME(bare.title(), std::string{"Bez numeru"});
    OUGHT(bare.unnumbered());

    // The number counts as a number: 02 is episode 2, written by hand or by another program.
    Nfo padded{coded()};

    padded.bytes(talcite::bytes("<episodedetails><title>A</title><episode>01</episode></episodedetails>"
                                "<episodedetails><title>B</title><episode> 02 </episode></episodedetails>"));
    padded.aim(2);

    SAME(padded.title(), std::string{"B"});

    padded.aim(1);

    SAME(padded.title(), std::string{"A"});
    OUGHT(!padded.unnumbered());

    padded.aim(3);

    OUGHT(!padded.unnumbered());

    // A root of a kind other than an episode does not accept an appended episode.
    Nfo show{coded()};

    show.bytes(talcite::bytes("<tvshow><title>Serial</title></tvshow>"));
    show.aim(1);

    THREW(show.describe(episode_card(1, 1, "X"), Layout::jellyfin));
}

// An episode whose title the source does not know keeps the title from the disk: an empty title
// from the source does not replace it.
TRIAL("Series: an empty title from the source keeps the title from the disk") {
    const stdfs::path root = nooked("twa-l9b2-pusty-tytul");

    put(root, "Breaking.Bad.S02E01.Grilled.720p.mkv", "e4");

    const auto source = std::make_shared<Captioned>();

    const Plan ready = readied(chose(shelf_of(root)), searched(source), images()).get();

    OUGHT(carried(chronicle(root), ready, {}, coded()).get().value().missed.empty());

    const Told one = episode_in(root / "Breaking Bad (2008-2013)" / "Season 02" / "Breaking Bad S02E01 - Grilled.nfo", 1);

    SAME(one.title, std::string{"Grilled"});
    SAME(one.plot, std::string{"Zarys 2x1."});
}

// An episode the source does not know, which an old reading named after the tags of its release
// ("S01E04 - 720p]", from "E04 [720p]"; Hubert's „Dlaczego nie Evans”): its name reads as having no
// title, so tidying names it by its code alone, its NFO with it, and takes the title of tags out of
// the NFO. An NFO without a title still gets one from the source, and one without the episode or
// its number gets the numbers. Tidying again finds it all in place and writes nothing: an NFO no
// one has named is not written anew for its numbers.
TRIAL("Series: an episode named after the tags of its release is named anew, its NFO without them") {
    const stdfs::path root = nooked("twa-c317-tagi");

    put(root, "Breaking Bad (2008-2013)/Season 01/Breaking Bad S01E04 - 720p].mkv", "e4");
    put(root, "Breaking Bad (2008-2013)/Season 01/Breaking Bad S01E04 - 720p].nfo",
        "<episodedetails><title>720p]</title><season>1</season><episode>4</episode><plot>Czwarty.</plot></episodedetails>");
    put(root, "Breaking Bad (2008-2013)/Season 01/Breaking Bad S01E02 - Odcinek 1x2.mkv", "e2");
    put(root, "Breaking Bad (2008-2013)/Season 01/Breaking Bad S01E02 - Odcinek 1x2.nfo",
        "<episodedetails><season>1</season><episode>2</episode></episodedetails>");
    put(root, "Breaking Bad (2008-2013)/Season 01/Breaking Bad S01E05.mkv", "e5");
    put(root, "Breaking Bad (2008-2013)/Season 01/Breaking Bad S01E06.mkv", "e6");
    put(root, "Breaking Bad (2008-2013)/Season 01/Breaking Bad S01E06.nfo", "<episodedetails><plot>Sz\xC3\xB3sty.</plot></episodedetails>");

    const auto source = std::make_shared<Captioned>();

    const Plan ready = readied(chose(shelf_of(root)), searched(source), images()).get();

    History history = chronicle(root);

    OUGHT(carried(history, ready, {}, coded()).get().value().missed.empty());

    const std::string season = "Breaking Bad (2008-2013)/Season 01/";

    OUGHT(there(root, season + "Breaking Bad S01E04.mkv"));
    OUGHT(there(root, season + "Breaking Bad S01E04.nfo"));
    OUGHT(!there(root, season + "Breaking Bad S01E04 - 720p].mkv"));
    OUGHT(!there(root, season + "Breaking Bad S01E04 - 720p].nfo"));

    const std::string written = inside(root / pathed(season + "Breaking Bad S01E04.nfo"));

    OUGHT(written.find("<title>") == std::string::npos);
    OUGHT(written.find("<episode>4</episode>") != std::string::npos);
    OUGHT(written.find("<plot>Czwarty.</plot>") != std::string::npos);

    // An NFO without a title gets the one the source has; an episode no one has named gets an NFO
    // with its numbers, and so does a hand-written one without them.
    SAME(episode_in(root / pathed(season + "Breaking Bad S01E02 - Odcinek 1x2.nfo"), 2).title, std::string{"Odcinek 1x2"});
    OUGHT(inside(root / pathed(season + "Breaking Bad S01E05.nfo")).find("<episode>5</episode>") != std::string::npos);
    OUGHT(inside(root / pathed(season + "Breaking Bad S01E06.nfo")).find("<episode>6</episode>") != std::string::npos);

    const Plan again = readied(chose(shelf_of(root)), searched(source), images()).get();

    for (const Step& step : again.placements.front().steps) OUGHT(!std::holds_alternative<Moved>(step));

    const std::optional<Entry> second = carried(history, again, {}, coded()).get();

    if (second)
        for (const Step& step : second->steps) OUGHT(!std::holds_alternative<Wrote>(step));

    SAME(inside(root / pathed(season + "Breaking Bad S01E04.nfo")), written);
}
