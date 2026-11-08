#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <system_error>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/plan.hpp"
#include "twa/shelf.hpp"

#include "sequence.hpp"
#include "xml.hpp"

#include "assent.hpp"
#include "tal/testing.hpp"
#include "stage.hpp"

// Episodes without a code: the names of one folder's videos read together (`sequenced`), the
// series they make in the scan, and its item in the plan, tidying up and dropping in, with the
// season guessed when no code and no season folder gives it.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

// A path from a UTF-8 string.
stdfs::path pathed(const std::string& one) { return talcite::fs::from_string(one); }

// A path as UTF-8 with forward slashes, so that expectations read the same on every system.
std::string slashed(const stdfs::path& one) {
    std::string made = talcite::fs::to_string(one);

    std::replace(made.begin(), made.end(), '\\', '/');

    return made;
}

// Writes a file under the root, creating its directories, and returns its path.
stdfs::path put(const stdfs::path& root, const std::string& relative, const std::string& content = "x") {
    const stdfs::path where = root / pathed(relative);

    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << content;

    return where;
}

// The XML codec the planner reads NFO files with.
twa::codecs::Xml coded() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

// A film library at the root, in the Jellyfin layout.
Library film(const stdfs::path& root) { return Library{root, Layout::jellyfin, Realm::film}; }

// The sequence of the names in a folder of that name.
std::vector<std::optional<Sequenced>> read(const std::vector<std::string>& stems, std::string_view folder = "Serial") {
    return sequenced(std::span<const std::string>{stems}, folder);
}

// The episode numbers of the sequence, -1 for a name outside it.
std::vector<int> numbers(const std::vector<std::optional<Sequenced>>& found) {
    std::vector<int> made;

    for (const std::optional<Sequenced>& one : found) made.push_back(one ? one->number : -1);

    return made;
}

// The seasons of the sequence, 0 for a name without one and -1 for a name outside it.
std::vector<int> seasons(const std::vector<std::optional<Sequenced>>& found) {
    std::vector<int> made;

    for (const std::optional<Sequenced>& one : found) made.push_back(one ? one->season.value_or(0) : -1);

    return made;
}

// Whether no name of the sequence is in it.
bool none(const std::vector<std::optional<Sequenced>>& found) {
    return std::none_of(found.begin(), found.end(), [](const std::optional<Sequenced>& one) { return one.has_value(); });
}

// The steps as one line, separated by " | ", for comparison; a brought file's origin relative to
// `outside` behind "@/".
std::string told(const std::vector<Step>& steps, const stdfs::path& outside = {}) {
    std::string made;

    for (const Step& one : steps) {
        if (!made.empty()) made += " | ";

        if (const auto* step = std::get_if<Made>(&one)) made += "made " + slashed(step->at);
        else if (const auto* moved = std::get_if<Moved>(&one)) made += slashed(moved->from) + " -> " + slashed(moved->to);
        else if (const auto* brought = std::get_if<Brought>(&one))
            made += "@/" + slashed(brought->origin.lexically_relative(outside)) + " => " + slashed(brought->at);
        else made += "?";
    }

    return made;
}

}

// Eighteen files "E01 - „Title”": the number is the episode, there is no season in the names, and
// the title loses its separator and its quotation marks, straight ones too.
TRIAL("Sequence: numbered names make a sequence, the title without separators and quotes") {
    std::vector<std::string> stems;

    for (int one = 1; one <= 18; ++one) stems.push_back("E" + std::string(one < 10 ? "0" : "") + std::to_string(one) + " - \"Odcinek " + std::to_string(one) + "\"");

    const std::vector<std::optional<Sequenced>> found = read(stems, "Stawka większa niż życie");

    for (std::size_t at = 0; at < found.size(); ++at) {
        OUGHT(found[at].has_value());

        if (!found[at]) continue;

        SAME(found[at]->number, static_cast<int>(at) + 1);
        OUGHT(!found[at]->season.has_value());
        SAME(found[at]->title, "Odcinek " + std::to_string(at + 1));
    }

    const std::vector<std::optional<Sequenced>> typographic = read({"E01 – „Rozkaz”", "E02 – „Hasło”", "E03 – «Mosty»"});

    SAME(typographic[0]->title, std::string{"Rozkaz"});
    SAME(typographic[1]->title, std::string{"Hasło"});
    SAME(typographic[2]->title, std::string{"Mosty"});
}

// Tags of a release in brackets after the number ("E04 [720p]", Hubert's „Dlaczego nie Evans”) are
// no title: the bracket is not a separator to skip, so the tags go with it, and the episode has no
// title of its own. A title before the brackets stays, and so does one after them.
TRIAL("Sequence: tags in brackets after the number are no title") {
    const std::vector<std::optional<Sequenced>> found = read({"E01 [720p]", "E02 [720p]", "E03 [720p]", "E04 [720p]"},
                                                             "Dlaczego nie Evans (2022, miniserial)");

    for (std::size_t at = 0; at < found.size(); ++at) {
        OUGHT(found[at].has_value());

        if (!found[at]) continue;

        SAME(found[at]->number, static_cast<int>(at) + 1);
        SAME(found[at]->title, std::string{});
    }

    const std::vector<std::optional<Sequenced>> titled = read({"01 - Wesele [720p]", "02 - Chrzciny [1080p x264]", "03 - Stypa"});

    SAME(titled[0]->title, std::string{"Wesele"});
    SAME(titled[1]->title, std::string{"Chrzciny"});
    SAME(titled[2]->title, std::string{"Stypa"});

    const std::vector<std::optional<Sequenced>> tagged = read({"01 [720p] Wesele", "02 [720p] Chrzciny", "03 [720p] Stypa"});

    SAME(tagged[0]->title, std::string{"Wesele"});
    SAME(tagged[2]->title, std::string{"Stypa"});
}

// The method needs no words: whatever stands before the number, alike in every name, makes the
// sequence, in any case and with any marks and separators.
TRIAL("Sequence: any words before the number, alike in every name") {
    SAME(numbers(read({"Odcinek 5 - Most", "Odcinek 6 - Rzeka", "odcinek 7 - Las"})), (std::vector<int>{5, 6, 7}));
    SAME(numbers(read({"05 – Most", "06 – Rzeka", "07 – Las"})), (std::vector<int>{5, 6, 7}));
    SAME(numbers(read({"Folge 1", "Folge 2", "Folge 3"})), (std::vector<int>{1, 2, 3}));
    SAME(numbers(read({"Épisode 1", "Episode 2", "EPISODE 3"})), (std::vector<int>{1, 2, 3}));
    SAME(numbers(read({"第1集", "第2集", "第3集"})), (std::vector<int>{1, 2, 3}));

    const std::vector<std::optional<Sequenced>> scene = read({"Show.E01.Pilot.720p.HDTV.x264", "Show.E02.The.Bridge.720p.HDTV.x264",
                                                              "Show.E03.720p.HDTV.x264"});

    SAME(numbers(scene), (std::vector<int>{1, 2, 3}));
    SAME(scene[0]->title, std::string{"Pilot"});
    SAME(scene[1]->title, std::string{"The Bridge"});
    SAME(scene[2]->title, std::string{});
}

// A number before the episode, the same in every name or not, is the season; a folder may hold
// several seasons that way. A number that stands in the folder's name is the series' own.
TRIAL("Sequence: a number before the episode is the season, unless the series' name has it") {
    const std::vector<std::optional<Sequenced>> one = read({"Seria 2 - 03 - Most", "Seria 2 - 04 - Rzeka", "Seria 2 - 05 - Las"});

    SAME(seasons(one), (std::vector<int>{2, 2, 2}));
    SAME(numbers(one), (std::vector<int>{3, 4, 5}));
    SAME(one[0]->title, std::string{"Most"});

    const std::vector<std::optional<Sequenced>> two =
        read({"Seria 1 - 01", "Seria 1 - 02", "Seria 1 - 03", "Seria 2 - 01", "Seria 2 - 02", "Seria 2 - 03"});

    SAME(seasons(two), (std::vector<int>{1, 1, 1, 2, 2, 2}));
    SAME(numbers(two), (std::vector<int>{1, 2, 3, 1, 2, 3}));

    const std::vector<std::optional<Sequenced>> own = read({"24 - 01", "24 - 02", "24 - 03"}, "24");

    SAME(seasons(own), (std::vector<int>{0, 0, 0}));
    SAME(numbers(own), (std::vector<int>{1, 2, 3}));
}

// A file holding several episodes names the last right after the first: "E01-E02", "01-02".
TRIAL("Sequence: a file with several episodes has the last in through") {
    const std::vector<std::optional<Sequenced>> found = read({"E01-E02 - Początek", "E03 - Dalej", "E04-05 - Koniec"});

    SAME(numbers(found), (std::vector<int>{1, 3, 4}));
    SAME(found[0]->through, std::optional<int>{2});
    OUGHT(!found[1]->through.has_value());
    SAME(found[2]->through, std::optional<int>{5});
    SAME(found[0]->title, std::string{"Początek"});
    SAME(found[2]->title, std::string{"Koniec"});
}

// No sequence: two names, which are as often two parts of a film; films with their own years; the
// parts of one film after a word of a part; numbers far apart; numbered names among more others;
// numbers that do not change; numbers glued to a letter (release tags).
TRIAL("Sequence: what does not make one") {
    OUGHT(none(read({"E01 - Most", "E02 - Rzeka"})));
    OUGHT(none(read({"Rambo 1 (1982)", "Rambo 2 (1985)", "Rambo 3 (1988)"})));
    OUGHT(none(read({"Rambo.1.1982.1080p", "Rambo.2.1985.1080p", "Rambo.3.1988.1080p"})));
    OUGHT(none(read({"Film cz. 1", "Film cz. 2", "Film cz. 3"})));
    OUGHT(none(read({"Film CD1", "Film CD2", "Film CD3"})));
    OUGHT(none(read({"Film - Part 1", "Film - Part 2", "Film - Part 3"})));
    OUGHT(none(read({"E01", "E10", "E20"})));
    OUGHT(none(read({"E01 - Most", "E02 - Rzeka", "E03 - Las", "Heat", "Alien", "Zodiac", "Gladiator"})));
    OUGHT(none(read({"Heat 2 - A", "Heat 2 - B", "Heat 2 - C"})));
    OUGHT(none(read({"Heat.720p", "Alien.720p", "Zodiac.720p"})));
    OUGHT(none(read({"Heat (1995)", "Alien (1979)", "Zodiac (2007)"})));
}

// Most of the names make the sequence, and a name outside it stays outside: the extras of a
// season, a film kept with the series.
TRIAL("Sequence: a name outside the sequence stays outside it") {
    SAME(numbers(read({"E01 - Most", "E02 - Rzeka", "E03 - Las", "Kulisy"})), (std::vector<int>{1, 2, 3, -1}));
}

// By path, a video with an episode code places itself, and the sequence is made of the others.
TRIAL("Sequence: videos with a code take no part in the sequence") {
    const std::vector<stdfs::path> videos{pathed("Serial/Serial S01E01.mkv"), pathed("Serial/E02 - B.mkv"), pathed("Serial/E03 - C.mkv"),
                                          pathed("Serial/E04 - D.mkv")};

    const auto found = sequenced(std::span<const stdfs::path>{videos}, "Serial");

    SAME(found.size(), std::size_t{3});
    OUGHT(!found.contains(videos[0]));
    SAME(found.at(videos[1]).number, 2);
    SAME(found.at(videos[3]).title, std::string{"D"});
}

// In a library, a folder whose videos make a sequence is a series, and each video in the sequence
// an episode under the first season, since the names give none; in a season folder, its season.
TRIAL("Sequence: the scan takes a sequence for a series and its episodes") {
    const stdfs::path root = nooked("twa-sekwencja-skan");

    put(root, "Stawka większa niż życie/E01 - „Wróg”.mkv");
    put(root, "Stawka większa niż życie/E02 - „Hasło”.mkv");
    put(root, "Stawka większa niż życie/E03 - „Mosty”.mkv");
    put(root, "Stawka większa niż życie/E03 - „Mosty”.srt");
    put(root, "Stawka większa niż życie/Kulisy.mkv");
    put(root, "Czterej pancerni (1966)/Season 2/Odcinek 1.mkv");
    put(root, "Czterej pancerni (1966)/Season 2/Odcinek 2.mkv");
    put(root, "Czterej pancerni (1966)/Season 2/Odcinek 3.mkv");

    const Library on = film(root);

    const std::optional<Identity> show = guessed(root / pathed("Stawka większa niż życie"), on);

    OUGHT(show && show->kind == Kind::series);
    SAME(show->title, std::string{"Stawka większa niż życie"});

    const std::optional<Identity> episode = guessed(root / pathed("Stawka większa niż życie/E02 - „Hasło”.mkv"), on);

    OUGHT(episode && episode->kind == Kind::episode);
    SAME(episode->number, std::optional<int>{2});
    SAME(episode->title, std::string{"Hasło"});
    SAME(episode->parent->number, std::optional<int>{1});

    OUGHT(!guessed(root / pathed("Stawka większa niż życie/Kulisy.mkv"), on).has_value());

    const std::optional<Identity> seasoned = guessed(root / pathed("Czterej pancerni (1966)/Season 2/Odcinek 3.mkv"), on);

    OUGHT(seasoned && seasoned->kind == Kind::episode);
    SAME(seasoned->number, std::optional<int>{3});
    SAME(seasoned->parent->number, std::optional<int>{2});

    std::size_t episodes = 0;

    for (const Item& one : scanned(root / pathed("Stawka większa niż życie"), on, {}))
        if (one.card.identity.kind == Kind::episode) ++episodes;

    SAME(episodes, std::size_t{3});
}

// Tidying up a folder of a sequence: one series item with its episodes in the season folder under
// names with a code, the subtitles with them. The season is a guess, so the item waits for
// confirmation and says why; in a season folder the season is the folder's, and no guess.
TRIAL("Sequence: the plan arranges a sequence as a series, with the guessed season a doubt") {
    const stdfs::path root = nooked("twa-sekwencja-plan");

    put(root, "Stawka większa niż życie/E01 - „Wróg”.mkv");
    put(root, "Stawka większa niż życie/E02 - „Hasło”.mkv");
    put(root, "Stawka większa niż życie/E03 - „Mosty”.mkv");
    put(root, "Stawka większa niż życie/E03 - „Mosty”.srt");
    put(root, "Czterej pancerni (1966)/Season 02/Odcinek 1.mkv");
    put(root, "Czterej pancerni (1966)/Season 02/Odcinek 2.mkv");
    put(root, "Czterej pancerni (1966)/Season 02/Odcinek 3.mkv");

    const Plan made = planned(film(root), coded()).get();

    SAME(made.placements.size(), std::size_t{2});

    const auto at = [&made](const std::string& relative) -> const Placement* {
        for (const Placement& one : made.placements)
            if (slashed(one.from) == relative) return &one;

        return nullptr;
    };

    const Placement* stawka = at("Stawka większa niż życie");

    OUGHT(stawka != nullptr);

    if (stawka == nullptr) return;

    SAME(stawka->recognition->identity.kind, Kind::series);
    SAME(stawka->parts.size(), std::size_t{3});
    OUGHT(stawka->doubts == std::vector<Doubt>{Doubt::season_guessed});
    SAME(stawka->standing, Standing::doubtful);
    SAME(told(stawka->steps),
         std::string{"made Stawka większa niż życie/Season 01"
                     " | Stawka większa niż życie/E01 - „Wróg”.mkv -> Stawka większa niż życie/Season 01/Stawka większa niż życie S01E01 - Wróg.mkv"
                     " | Stawka większa niż życie/E02 - „Hasło”.mkv -> Stawka większa niż życie/Season 01/Stawka większa niż życie S01E02 - Hasło.mkv"
                     " | Stawka większa niż życie/E03 - „Mosty”.mkv -> Stawka większa niż życie/Season 01/Stawka większa niż życie S01E03 - Mosty.mkv"
                     " | Stawka większa niż życie/E03 - „Mosty”.srt -> Stawka większa niż życie/Season 01/Stawka większa niż życie S01E03 - Mosty.srt"});

    const Placement* pancerni = at("Czterej pancerni (1966)");

    OUGHT(pancerni != nullptr);

    if (pancerni == nullptr) return;

    SAME(pancerni->parts.size(), std::size_t{3});
    OUGHT(pancerni->doubts.empty());
    SAME(pancerni->parts.front().identity.parent->number, std::optional<int>{2});
}

// A folder of films with their years stays a folder of films, each its own item, though the
// names are numbered: a series of films is not a series.
TRIAL("Sequence: films with their own years stay films") {
    const stdfs::path root = nooked("twa-sekwencja-filmy");

    put(root, "Rambo/Rambo 1 (1982).mkv");
    put(root, "Rambo/Rambo 2 (1985).mkv");
    put(root, "Rambo/Rambo 3 (1988).mkv");

    const Plan made = planned(film(root), coded()).get();

    SAME(made.placements.size(), std::size_t{3});

    for (const Placement& one : made.placements) {
        OUGHT(one.recognition.has_value());

        if (one.recognition) SAME(one.recognition->identity.kind, Kind::movie);
    }
}

// Dropping in a folder of a sequence brings one series, with the season guessed and said so; the
// titles in the names wait for the source, so the episodes come in under their codes.
TRIAL("Sequence: a dropped folder of a sequence is one series") {
    const stdfs::path root = nooked("twa-sekwencja-wrzut-lib");
    const stdfs::path down = nooked("twa-sekwencja-wrzut-dl");

    Library on{root, Layout::jellyfin, Realm::film, false};

    founded(on, twa::codecs::json()).get();

    const stdfs::path home = down / pathed("Stawka większa niż życie");

    put(home, "E01 - „Wróg”.mkv", "pierwszy");
    put(home, "E02 - „Hasło”.mkv", "drugi");
    put(home, "E03 - „Mosty”.mkv", "trzeci");

    const Plan made = dropped(on, {home}, root, true, coded()).get();

    SAME(made.placements.size(), std::size_t{1});

    const Placement& one = made.placements.front();

    SAME(one.recognition->identity.kind, Kind::series);
    SAME(one.parts.size(), std::size_t{3});
    OUGHT(one.doubts == std::vector<Doubt>{Doubt::season_guessed});

    const Plan approved = approving(made);

    SAME(told(approved.placements.front().steps, down),
         std::string{"made Stawka większa niż życie"
                     " | made Stawka większa niż życie/Season 01"
                     " | @/Stawka większa niż życie/E01 - „Wróg”.mkv => Stawka większa niż życie/Season 01/Stawka większa niż życie S01E01.mkv"
                     " | @/Stawka większa niż życie/E02 - „Hasło”.mkv => Stawka większa niż życie/Season 01/Stawka większa niż życie S01E02.mkv"
                     " | @/Stawka większa niż życie/E03 - „Mosty”.mkv => Stawka większa niż życie/Season 01/Stawka większa niż życie S01E03.mkv"});
}
