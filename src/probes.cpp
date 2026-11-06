#include "probes.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <set>
#include <tuple>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <span>
#include <system_error>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

#include "talcite/bytes.hpp"
#include "talcite/fs.hpp"
#include "names.hpp"
#include "sequence.hpp"
#include "text.hpp"
#include "titles.hpp"
#include "unicode.hpp"

namespace twa::shelf {

namespace {

// The trouble of a file that cannot be opened or read, by its path.
std::runtime_error unreadable(const std::filesystem::path& where) {
    return std::runtime_error{"Cannot read the file: " + talcite::fs::to_string(where) + "."};
}

#ifdef _WIN32
using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;

// The file opened for reading. The shelf scan and folder recognition run in the pool, so they may
// wait for the disk; `Nfo` itself knows nothing of the disk.
//
// On Windows the file is opened with `FILE_SHARE_DELETE` rather than through `std::ifstream`, which
// shares only reading and writing: a safe write (`Rewrite`, a file beside it renamed over this
// name) or a media server writing beside it, hitting the file we are reading, would be refused.
// Forgetting a library would then fail whenever a visit read library.json at the moment of the
// write. Linux replaces a file being read without asking, so the problem never shows there.
Handle opened(const std::filesystem::path& where) {
    const HANDLE one = CreateFileW(where.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                   nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

    if (one == INVALID_HANDLE_VALUE) throw unreadable(where);

    return Handle{one, &CloseHandle};
}
#endif

}

#ifdef _WIN32
// Reads a whole file (`opened`).
talcite::Bytes slurped(const std::filesystem::path& where) {
    const Handle one = opened(where);

    talcite::Bytes made;
    std::array<std::byte, 65536> part{};

    for (;;) {
        DWORD got = 0;

        if (ReadFile(one.get(), part.data(), static_cast<DWORD>(part.size()), &got, nullptr) == 0) throw unreadable(where);

        if (got == 0) break;

        made.insert(made.end(), part.begin(), part.begin() + got);
    }

    return made;
}

// The bytes of a file from `at`, at most `much` (`opened`).
talcite::Bytes glimpsed(const std::filesystem::path& where, std::uintmax_t at, std::uintmax_t much) {
    const Handle one = opened(where);

    LARGE_INTEGER offset{};
    offset.QuadPart = static_cast<LONGLONG>(at);

    if (SetFilePointerEx(one.get(), offset, nullptr, FILE_BEGIN) == 0) throw unreadable(where);

    talcite::Bytes made(static_cast<std::size_t>(much));
    std::size_t filled = 0;

    while (filled < made.size()) {
        DWORD got = 0;

        const auto wanted = static_cast<DWORD>(std::min<std::size_t>(made.size() - filled, 1U << 20U));

        if (ReadFile(one.get(), made.data() + filled, wanted, &got, nullptr) == 0) throw unreadable(where);

        if (got == 0) break;

        filled += got;
    }

    made.resize(filled);

    return made;
}
#else
// Reads a whole file. On systems other than Windows a file being read can be replaced by a safe
// write without trouble, so a plain stream does.
talcite::Bytes slurped(const std::filesystem::path& where) {
    std::ifstream input{where, std::ios::binary};

    if (!input) throw unreadable(where);

    const std::string held{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

    return talcite::bytes(held);
}

// The bytes of a file from `at`, at most `much`.
talcite::Bytes glimpsed(const std::filesystem::path& where, std::uintmax_t at, std::uintmax_t much) {
    std::ifstream input{where, std::ios::binary};

    if (!input) throw unreadable(where);

    input.seekg(static_cast<std::streamoff>(at));

    talcite::Bytes made(static_cast<std::size_t>(much));

    input.read(reinterpret_cast<char*>(made.data()), static_cast<std::streamsize>(made.size()));

    made.resize(static_cast<std::size_t>(input.gcount()));

    return made;
}
#endif

namespace {

struct Marked {
    std::string_view mark;
    Bonus kind;
};

// Bonus suffixes: those of Plex ("-behindthescenes", "-deleted", "-featurette", "-interview",
// "-scene", "-short", "-trailer", "-other") and of Jellyfin, which knows them all and adds
// "-sample", "-clip", "-deletedscene" and "-extra".
constexpr std::array<Marked, 12> marked{{{"trailer", Bonus::trailer},
                                         {"sample", Bonus::sample},
                                         {"behindthescenes", Bonus::behind},
                                         {"deletedscene", Bonus::deleted},
                                         {"deleted", Bonus::deleted},
                                         {"featurette", Bonus::featurette},
                                         {"interview", Bonus::interview},
                                         {"scene", Bonus::scene},
                                         {"short", Bonus::shorts},
                                         {"clip", Bonus::clip},
                                         {"other", Bonus::other},
                                         {"extra", Bonus::other}}};

// Bonus folders under a film's folder: the part common to Plex, Jellyfin and Emby, "extras" of Kodi
// and Emby, and "specials" of Emby. Jellyfin's "theme-music" and "backdrops" are bonuses too, and
// certainly not films.
constexpr std::array<Marked, 15> folders{{{"trailers", Bonus::trailer},
                                          {"samples", Bonus::sample},
                                          {"behind the scenes", Bonus::behind},
                                          {"deleted scenes", Bonus::deleted},
                                          {"featurettes", Bonus::featurette},
                                          {"interviews", Bonus::interview},
                                          {"scenes", Bonus::scene},
                                          {"shorts", Bonus::shorts},
                                          {"clips", Bonus::clip},
                                          {"other", Bonus::other},
                                          {"extras", Bonus::other},
                                          {"specials", Bonus::other},
                                          {"theme-music", Bonus::other},
                                          {"backdrops", Bonus::other},
                                          {"backdrop", Bonus::other}}};

}

// A film's bonus by its file name (`suffixed` also returns the suffix, the separator and what comes
// before it): a suffix after a hyphen from the Plex and Jellyfin list, and for a trailer and a
// sample also after a dot, an underscore or a space, or as the whole name, which is how Jellyfin
// reads them. Letter case does not matter. A hyphen with a space on each side counts as the hyphen
// ("Heat (1995) - Featurette"), since that is how people write it by hand; otherwise such a file
// would pass for a version of the film. A suffix after a release tag ("x264-SHORT") is the name of
// the group that released the file, not a bonus.
std::optional<Suffix> suffixed(const std::filesystem::path& one) {
    const std::string original = talcite::fs::to_string(one.stem());
    const std::string stem = lowered(original);

    for (const Marked& each : marked) {
        const std::string mark{each.mark};
        const bool loose = each.kind == Bonus::trailer || each.kind == Bonus::sample;

        if (loose && stem == mark) return Suffix{each.kind, mark, 0, {}};

        if (stem.size() <= mark.size() || !stem.ends_with(mark)) continue;

        char before = stem[stem.size() - mark.size() - 1];
        std::size_t gap = 1;

        if (before == ' ' && stem.size() > mark.size() + 3 && stem.compare(stem.size() - mark.size() - 3, 3, " - ") == 0) {
            before = '-';
            gap = 3;
        }

        if (before != '-' && !(loose && (before == '.' || before == '_' || before == ' '))) continue;

        const std::string_view head = std::string_view{stem}.substr(0, stem.size() - mark.size() - gap);
        const std::size_t cut = head.find_last_of(" ._-");
        const std::string_view token = cut == std::string_view::npos ? head : head.substr(cut + 1);

        if (!loose && tag_of(token)) continue;

        return Suffix{each.kind, mark, before, original.substr(0, head.size())};
    }

    return std::nullopt;
}

// The kind of bonus the file is, by its name, or nothing for an ordinary video.
std::optional<Bonus> bonus(const std::filesystem::path& one) {
    const std::optional<Suffix> found = suffixed(one);

    return found ? std::optional{found->kind} : std::nullopt;
}

// A bonus folder by its name, regardless of letter case.
std::optional<Bonus> bonus_folder(std::string_view name) {
    const std::string low = lowered(std::string{name});

    for (const Marked& each : folders)
        if (low == each.mark) return each.kind;

    return std::nullopt;
}

// Whether the file is a bonus. Shared by the scan and the plan: the scan skips a bonus when
// choosing the content, the plan leaves it with the film.
bool extra(const std::filesystem::path& one) { return bonus(one).has_value(); }

namespace {

// Folders and files that the system or a NAS creates in shares by itself: recycle bins, thumbnails,
// snapshots, indexes. They are not library items, and the plan would turn them into unknowns or
// bags. The list comes from the names created by Synology ("#recycle", "@eaDir", "#snapshot"), QNAP
// ("@Recycle", ".@__thumb", "@Recently-Snapshot"), Windows and Linux. The UGREEN (UGOS Pro)
// documentation does not give its names; they are to be added after a test on such a NAS. Case is
// ignored. There is no general rule (everything starting with "@" or "#"), because "#Alive" is a
// film.
constexpr std::array<std::string_view, 10> systemic{"#recycle",     "@eadir",     "#snapshot",
                                                     "@recycle",     "@recently-snapshot", "$recycle.bin",
                                                     "system volume information", "lost+found", "thumbs.db",
                                                     "desktop.ini"};

}

// Things the shelf does not see: hidden ones (with a leading dot) and the system files of a NAS or
// of the operating system. Shared by the scan, the plan and series.
bool unseen(const std::filesystem::path& one) {
    const std::string name = talcite::fs::to_string(one.filename());

    if (name.empty()) return false;

    if (name.front() == '.') return true;

    const std::string low = lowered(name);

    return std::find(systemic.begin(), systemic.end(), low) != systemic.end();
}

// The season a folder inside a series holds: by its name (`season_named`), or else by its videos,
// whatever the folder is called: every one of them, and at least one, an episode of the same
// season by its code ("S02E01 - Powrót.mkv"), and an episode that names its series names the
// series of the folder above. A folder of bonus material ("Extras") is no season, and neither is
// one whose episodes name another series: "TV/Breaking Bad" with Breaking.Bad.S01E01 in it is a
// series in a folder of things, "Mieszane" with Dark and Lost in it holds two series.
std::optional<int> season_of(const std::filesystem::path& folder) {
    const std::string name = talcite::fs::to_string(folder.filename());

    if (const std::optional<int> count = season_named(name)) return count;

    if (bonus_folder(name)) return std::nullopt;

    const std::string above = unicode::caseless(reading(talcite::fs::to_string(folder.parent_path().filename())).title);

    std::error_code why;
    std::optional<int> made;

    for (const std::filesystem::directory_entry& one : std::filesystem::directory_iterator{folder, why}) {
        std::error_code each;

        if (!one.is_regular_file(each) || unseen(one.path()) || media(one.path()) != Media::video || extra(one.path())) continue;

        const std::optional<Episodic> code = episodic(talcite::fs::to_string(one.path().stem()));

        if (!code || (made && *made != code->season)) return std::nullopt;

        if (const std::string named = unicode::caseless(reading(code->before).title); !named.empty() && named != above) return std::nullopt;

        made = code->season;
    }

    return made;
}

// A series is recognized by seasons inside it, by tvshow.nfo, by a video with "S01E05" in its name,
// or by videos whose names make a sequence (`sequenced`): "E01 - Pilot" says nothing alone,
// eighteen such names side by side do. "Specials" counts only with an episode with a code inside:
// Emby keeps a film's extras in a folder of that name, and a film folder with it would pass for a
// series without episodes. Videos are counted as in `season_of`: seen, and not a bonus, so a
// trailer named after an episode makes no series. The one rule for the scan (`seriesish`) and for
// the drop (`serialish`); `files` are the regular files of the folder, `folders` its folders.
bool serieslike(const std::filesystem::path& folder, std::span<const std::filesystem::path> files,
                std::span<const std::filesystem::path> folders) {
    const auto featured = [](const std::filesystem::path& one) { return !unseen(one) && media(one) == Media::video && !extra(one); };
    const auto episode = [&featured](const std::filesystem::path& one) {
        return featured(one) && episodic(talcite::fs::to_string(one.stem())).has_value();
    };

    for (const std::filesystem::path& one : folders) {
        if (!season_of(one)) continue;

        if (lowered(talcite::fs::to_string(one.filename())) != "specials") return true;

        std::error_code why;

        for (const std::filesystem::directory_entry& inner : std::filesystem::directory_iterator{one, why}) {
            std::error_code each;

            if (inner.is_regular_file(each) && episode(inner.path())) return true;
        }
    }

    std::vector<std::filesystem::path> videos;

    for (const std::filesystem::path& one : files) {
        if (lowered(talcite::fs::to_string(one.filename())) == "tvshow.nfo" || episode(one)) return true;

        if (featured(one)) videos.push_back(one);
    }

    std::sort(videos.begin(), videos.end(), [](const std::filesystem::path& left, const std::filesystem::path& right) {
        return talcite::fs::to_string(left) < talcite::fs::to_string(right);
    });

    return !sequenced(videos, talcite::fs::to_string(folder.filename())).empty();
}

// A film on discs in subfolders: "Heat (1995)/CD1/heat-a.avi", "CD2/heat-b.avi", a layout from the
// CD era that no media server joins. The discs are subfolders whose whole name is a part marker
// (`disc_of`), numbered 1 to n without gaps or repeats, n >= 2, each holding exactly one film
// (bonuses do not count). Otherwise nothing: a folder of discs one of which holds two films is not
// one film in parts. We read only when the film's folder itself holds no film, so an ordinary film
// folder does not pay a single read for this.
std::vector<Disc> discs(const std::filesystem::path& folder) {
    std::error_code why;

    std::vector<Disc> made;

    for (const std::filesystem::directory_entry& one : std::filesystem::directory_iterator{folder, why}) {
        if (!one.is_directory(why) || unseen(one.path())) continue;

        const std::optional<int> number = disc_of(talcite::fs::to_string(one.path().filename()));

        if (!number) continue;

        std::vector<std::filesystem::path> films;

        for (const std::filesystem::directory_entry& each : std::filesystem::directory_iterator{one.path(), why})
            if (each.is_regular_file(why) && !unseen(each.path()) && media(each.path()) == Media::video && !extra(each.path()))
                films.push_back(each.path());

        if (films.size() != 1) return {};

        made.push_back(Disc{one.path(), films.front(), *number});
    }

    std::sort(made.begin(), made.end(), [](const Disc& left, const Disc& right) { return left.number < right.number; });

    if (made.size() < 2) return {};

    for (std::size_t at = 0; at < made.size(); ++at)
        if (made[at].number != static_cast<int>(at) + 1) return {};

    return made;
}

// A disc image: a VIDEO_TS folder (DVD), a BDMV folder (Blu-ray) or an .iso file in the film's
// folder; a film whose inside is not looked into. The folder goes whole under the name from the
// layout.
bool disc_image(std::string_view name, bool folder) {
    const std::string low = lowered(std::string{name});

    if (folder) return low == "video_ts" || low == "bdmv";

    return low.size() > 4 && low.ends_with(".iso");
}

namespace {

// Whether a version's label is a number, as twa numbers a version beside one that stands ("2").
bool numeral(std::string_view label) {
    return !label.empty() && std::all_of(label.begin(), label.end(), [](char one) { return one >= '0' && one <= '9'; });
}

// The words a system or a person writes into the name of a copy, in twa's languages.
constexpr std::array<std::string_view, 13> copy_words{
    {"copy", "kopia", "kopie", "copie", "copia", "cópia", "копия", "копія", "コピー", "복사본", "副本", "kopya", "kopi"}};

// What is left of a label once its digits, its separators and the words of a copy go: the words of
// two downloads of one film ("Bajeczki24, oglądaj za darmo_2026-11-01_15-20-58-copy") are the same,
// and so are a file's and its copy's (none at all).
std::string skeleton(std::string_view label) {
    std::vector<std::string> words;
    std::string word;

    const auto ended = [&words, &word] {
        if (word.empty()) return;

        const std::string low = unicode::caseless(word);

        if (std::find(copy_words.begin(), copy_words.end(), low) == copy_words.end()) words.push_back(low);

        word.clear();
    };

    for (const char one : label) {
        const auto byte = static_cast<unsigned char>(one);

        if (byte >= 0x80 || (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z')) word += one;
        else ended();
    }

    ended();

    std::string made;

    for (const std::string& each : words) made += (made.empty() ? "" : " ") + each;

    return made;
}

// The key that groups videos of one film: the base, without regard to case.
std::string keyed(const Sliced& one) { return unicode::caseless(one.base); }

// Whether the part's word is never a piece of a title: a disc ("cd2", "dvd1") or the Polish
// "część" and "cz.". "Part 2", "Teil 2" or "Parte 2" can end a title, these cannot.
bool plainly(const Sliced& one) {
    const std::string word = unicode::caseless(one.piece);

    for (const std::string_view ambiguous : {"part", "pt", "teil", "deel", "díl", "часть", "частина"})
        if (word.starts_with(unicode::caseless(ambiguous))) return false;

    return true;
}

}

// Versions and parts of one film. The videos in a folder are divided by their base (`sliced`): one
// base is one film, however many videos there are. A part is a part only among siblings: within one
// label the numbers must run 1 to n without gaps or repeats, n >= 2, and a tag that names the count
// ("1 z 2") must name n. Otherwise the marker goes back into the name: with an explicit base as a
// label ("cd2"), with a guessed one as part of the base, because a lone "Part 2" is a piece of the
// title. A lone part with a guessed base whose word is never a piece of a title
// ("Potop.1974.CZĘŚĆ.1", `plainly`) stays a part: the guessed base is replaced by the film's name,
// and without its number the part would pass for the whole film, so a second part arriving later
// would find its name taken. Two videos that would end up with the same name (label, part and
// extension) cannot be told apart, so each then goes on its own. A label counts with an explicit
// base or with a Plex edition, which is explicit by itself. The only version of a film keeps its
// label only when the label says what the version is (`descriptive`: "1080p", "Wersja reżyserska"),
// since there is no other version to tell it from; the rest is what a site or a copy left in the
// name ("Bajeczki24, oglądaj za darmo", "copy") and goes. A Plex edition and the word of a part
// that went back into the name ("cd2") stay. Among several versions each label stays, since it
// tells them apart, but versions with an explicit base whose labels name nothing (no number either,
// as twa numbers a version) and are the same once digits and the words of a copy go (`skeleton`),
// in files of one type, are no versions: two downloads of one film, or a file and its copy. The one
// without a label stays, else the first by name, as the film without a label when it is then the
// only version, and each other goes on its own under the same base, so that the plan asks which of
// them the library takes (the clash window).
std::vector<Group> grouped(std::span<const std::filesystem::path> films, std::string_view folder) {
    struct Sorted {
        std::filesystem::path video;
        Sliced sliced;
        bool pieced = false;
    };

    std::vector<Sorted> all;

    for (const std::filesystem::path& one : films) all.push_back({one, sliced(talcite::fs::to_string(one.stem()), folder)});

    const auto sets = [&all] {
        std::map<std::pair<std::string, std::string>, std::vector<std::size_t>> made;

        for (std::size_t at = 0; at < all.size(); ++at)
            made[{keyed(all[at].sliced), unicode::caseless(all[at].sliced.label)}].push_back(at);

        return made;
    };

    for (const auto& [key, which] : sets()) {
        std::vector<int> numbers;
        bool mixed = false;
        bool miscounted = false;

        for (const std::size_t at : which) {
            if (all[at].sliced.part) numbers.push_back(*all[at].sliced.part);
            else mixed = true;
        }

        if (numbers.empty()) continue;

        // A tag that names the count of the parts ("1 z 2") must name the count there is.
        for (const std::size_t at : which)
            if (const std::optional<int> total = all[at].sliced.parts; total && *total != static_cast<int>(numbers.size())) miscounted = true;

        std::sort(numbers.begin(), numbers.end());

        bool row = !mixed && !miscounted && numbers.size() >= 2;

        for (std::size_t at = 0; row && at < numbers.size(); ++at) row = numbers[at] == static_cast<int>(at) + 1;

        if (row) continue;

        const bool alone = !mixed && numbers.size() == 1;

        for (const std::size_t at : which) {
            Sliced& one = all[at].sliced;

            if (!one.part || (alone && !one.told && plainly(one))) continue;

            if (one.told) {
                all[at].pieced = true;
            } else {
                one.base = one.whole;
            }

            one.part.reset();
        }
    }

    std::map<std::string, std::set<std::string>> versions;

    for (const Sorted& one : all) versions[keyed(one.sliced)].insert(unicode::caseless(one.sliced.label));

    const auto label_of = [&versions](const Sorted& one) {
        if (!one.sliced.told && !one.sliced.edition) return std::string{};

        const bool alone = versions[keyed(one.sliced)].size() == 1;
        std::string made = one.sliced.edition || !alone || descriptive(one.sliced.label) ? one.sliced.label : std::string{};

        if (one.pieced) made = made.empty() ? one.sliced.piece : made + " " + one.sliced.piece;

        return made;
    };

    std::map<std::string, Group> found;
    std::vector<std::string> order;
    std::map<std::filesystem::path, std::string> idle;

    for (const Sorted& one : all) {
        if (one.sliced.told && !one.sliced.part && !one.sliced.edition && !one.pieced && !descriptive(one.sliced.label) &&
            !numeral(one.sliced.label))
            idle.emplace(one.video,
                         skeleton(one.sliced.label) + "\x1f" + unicode::caseless(talcite::fs::to_string(one.video.extension())));

        const std::string key = keyed(one.sliced);
        auto [where, fresh] = found.try_emplace(key);

        if (fresh) {
            where->second.base = one.sliced.base;
            where->second.told = one.sliced.told;
            order.push_back(key);
        }

        where->second.told = where->second.told && one.sliced.told;
        where->second.members.push_back(Member{one.video, label_of(one), one.sliced.part});
    }

    std::vector<Group> made;

    for (const std::string& key : order) {
        Group& one = found[key];

        std::map<std::string, std::vector<Member>> twins;

        for (const Member& each : one.members)
            if (const auto idled = idle.find(each.video); idled != idle.end()) twins[idled->second].push_back(each);

        std::vector<Group> alone;

        for (auto& [shape, videos] : twins) {
            if (videos.size() < 2) continue;

            std::sort(videos.begin(), videos.end(), [](const Member& left, const Member& right) {
                return std::tuple{!left.label.empty(), unicode::caseless(talcite::fs::to_string(left.video.filename()))} <
                       std::tuple{!right.label.empty(), unicode::caseless(talcite::fs::to_string(right.video.filename()))};
            });

            std::set<std::filesystem::path> gone;

            for (auto at = videos.begin() + 1; at != videos.end(); ++at) {
                gone.insert(at->video);
                alone.push_back(Group{one.base, one.told, {Member{at->video, {}, std::nullopt}}});
            }

            std::erase_if(one.members, [&gone](const Member& each) { return gone.contains(each.video); });
        }

        if (!alone.empty() && one.members.size() == 1 && idle.contains(one.members.front().video))
            one.members.front().label.clear();

        std::set<std::string> names;
        bool apart = false;

        for (const Member& each : one.members)
            if (!names.insert(unicode::caseless(each.label) + "\x1f" + std::to_string(each.part.value_or(0)) + "\x1f" +
                              unicode::caseless(talcite::fs::to_string(each.video.extension())))
                     .second)
                apart = true;

        if (!apart) {
            std::stable_sort(one.members.begin(), one.members.end(), [](const Member& left, const Member& right) {
                return std::tuple{!left.label.empty(), unicode::caseless(left.label), left.part.value_or(0)} <
                       std::tuple{!right.label.empty(), unicode::caseless(right.label), right.part.value_or(0)};
            });

            made.push_back(std::move(one));
            made.insert(made.end(), std::make_move_iterator(alone.begin()), std::make_move_iterator(alone.end()));

            continue;
        }

        for (const Member& each : one.members)
            made.push_back(Group{talcite::fs::to_string(each.video.stem()), false, {Member{each.video, {}, std::nullopt}}});

        made.insert(made.end(), std::make_move_iterator(alone.begin()), std::make_move_iterator(alone.end()));
    }

    return made;
}

// The film's versions from a group: by label, the main one (without a label) first, parts in order.
std::vector<Cut> cut(const Group& one) {
    std::vector<Cut> made;

    for (const Member& each : one.members) {
        if (made.empty() || unicode::caseless(made.back().label) != unicode::caseless(each.label))
            made.push_back(Cut{each.label, {}});

        made.back().parts.push_back(each.video);
    }

    return made;
}

}
