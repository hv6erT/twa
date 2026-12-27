#include "item.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <exception>
#include <utility>

#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "trashledger.hpp"

namespace twa {

namespace {

// The folder of `.twa` that keeps what a library put aside: the versions of files replaced.
constexpr std::string_view trash_folder = "trash";

// The extensions of subtitles.
constexpr std::array<std::string_view, 7> subtitle_extensions{"srt", "ass", "ssa", "sub", "idx", "vtt", "sup"};

// The extensions of pictures beside a film.
constexpr std::array<std::string_view, 5> picture_extensions{"jpg", "jpeg", "png", "webp", "tbn"};

// The words in the name of a picture that make it a background rather than a poster.
constexpr std::array<std::string_view, 4> background_words{"fanart", "backdrop", "background", "landscape"};

// The folders of extras beside a film, as the servers name them.
constexpr std::array<std::string_view, 9> extra_folders{"extras", "trailers", "featurettes", "behind the scenes", "deleted scenes", "interviews", "scenes", "shorts", "other"};

// Whether `one` is a folder or a link to one.
bool folder_like(const tal::fs::Entry& one) { return one.type == tal::fs::Type::folder || (one.type == tal::fs::Type::link && one.reach == tal::fs::Type::folder); }

// Whether `text` is one of `among`.
template <std::size_t N>
bool among(std::string_view text, const std::array<std::string_view, N>& all) {
    return std::find(all.begin(), all.end(), text) != all.end();
}

// Whether `where` is on `files`.
tal::Task<bool> there(tal::Port<tal::fs::Files> files, tal::Path where) {
    try {
        const std::optional<tal::fs::Entry> found = co_await files->look(where);

        co_return found.has_value();
    } catch (const tal::Trouble&) {
        co_return false;
    }
}

// The moment of `clock` as the start of the name of a version put aside: "20261128-153012-417".
std::string stamp_of(const tal::Port<tal::Clock>& clock) {
    const auto now = clock->calendar();
    const auto days = std::chrono::floor<std::chrono::days>(now);
    const std::chrono::year_month_day day{days};
    const std::chrono::hh_mm_ss<std::chrono::milliseconds> time{std::chrono::duration_cast<std::chrono::milliseconds>(now - days)};
    char made[32];

    (void)std::snprintf(made, sizeof made, "%04d%02u%02u-%02d%02d%02d-%03d", static_cast<int>(day.year()), static_cast<unsigned>(day.month()), static_cast<unsigned>(day.day()),
                        static_cast<int>(time.hours().count()), static_cast<int>(time.minutes().count()), static_cast<int>(time.seconds().count()), static_cast<int>(time.subseconds().count()));

    return made;
}

// The episodes of a series lying in `folder` of `files`: the films in it whose names say a season
// and an episode.
tal::Task<std::vector<DiskEpisode>> episodes_in(tal::Port<tal::fs::Files> files, tal::Path folder, int now) {
    std::vector<DiskEpisode> made;
    std::vector<tal::fs::Entry> inside;

    try {
        inside = co_await files->list(folder);
    } catch (const tal::Trouble&) {
        co_return made;
    }

    for (const tal::fs::Entry& one : inside) {
        if (folder_like(one) || !video(one.where.name())) continue;

        const Named name = named(one.where, now);

        if (name.season && name.episode) made.push_back(DiskEpisode{*name.season, *name.episode, name.episode_title, one.where});
    }

    co_return made;
}

}

// The folder where the library at `root` puts the versions of files it replaced, in its `.twa`
// (which the servers pass over).
tal::Path library_trash(const tal::Path& root) { return root / den / trash_folder; }

// Where the library at `root` puts the version of `name` there was, aside in its trash, at the
// moment of `clock`: "<stamp>-was-<name>".
tal::Path put_aside(const tal::Path& root, std::string_view name, const tal::Port<tal::Clock>& clock) { return library_trash(root) / (stamp_of(clock) + "-was-" + std::string{name}); }

// The place of `name` in the trash of the library at `root` (`put_aside`), "name (2)" and on when
// another put aside by the same steps took that name (`taken`), taken from now on.
tal::Path free_aside(const tal::Path& root, std::string_view name, const tal::Port<tal::Clock>& clock, std::set<std::string>& taken) {
    const tal::Path plain{std::string{name}};
    const std::string stem{plain.stem()};
    const std::string extension{plain.extension()};
    tal::Path made = put_aside(root, name, clock);

    for (int number = 2; !taken.insert(made.text()).second; ++number)
        made = put_aside(root, stem + " (" + std::to_string(number) + ")" + (extension.empty() ? std::string{} : "." + extension), clock);

    return made;
}

// The root of the library whose trash `folder` is (`library_trash`), or none for any other folder.
std::optional<tal::Path> library_of_trash(const tal::Path& folder) {
    const tal::Path den_folder = folder.parent();
    const tal::Path root = den_folder.parent();

    if (folder.name() != trash_folder || den_folder.name() != den || root.empty() || root.same(den_folder)) return std::nullopt;

    return root;
}

// The root of the library in whose trash `kept` lies, or none for a place anywhere else.
std::optional<tal::Path> library_of_aside(const tal::Path& kept) { return kept.empty() ? std::nullopt : library_of_trash(kept.parent()); }

// The moment the name `name` of a thing in a library's trash says it went there, to the
// millisecond ("20261129-153012-417-was-…", `put_aside`), or none for a name of another shape.
std::optional<std::chrono::system_clock::time_point> stamped_at(std::string_view name) {
    constexpr std::size_t stamp = 19;

    if (name.size() < stamp || name[8] != '-' || name[15] != '-') return std::nullopt;

    for (std::size_t at = 0; at < stamp; ++at)
        if (at != 8 && at != 15 && (name[at] < '0' || name[at] > '9')) return std::nullopt;

    const auto number = [name](std::size_t from, std::size_t digits) {
        int made = 0;

        for (std::size_t at = from; at < from + digits; ++at) made = made * 10 + (name[at] - '0');

        return made;
    };
    const std::chrono::year_month_day day{std::chrono::year{number(0, 4)}, std::chrono::month{static_cast<unsigned>(number(4, 2))}, std::chrono::day{static_cast<unsigned>(number(6, 2))}};
    const int hours = number(9, 2);
    const int minutes = number(11, 2);
    const int seconds = number(13, 2);

    if (!day.ok() || hours > 23 || minutes > 59 || seconds > 59) return std::nullopt;

    return std::chrono::sys_days{day} + std::chrono::hours{hours} + std::chrono::minutes{minutes} + std::chrono::seconds{seconds} + std::chrono::milliseconds{number(16, 3)};
}

// The name a thing in a library's trash had before it was put aside: "Heat (1995).nfo" for
// "20261129-153012-417-was-Heat (1995).nfo" (`put_aside`); the name `kept` itself for one of
// another shape.
std::string named_before(std::string_view kept) {
    constexpr std::string_view was = "-was-";
    constexpr std::size_t stamp = 19;

    if (!stamped_at(kept) || kept.size() <= stamp + was.size() || kept.substr(stamp, was.size()) != was) return std::string{kept};

    return std::string{kept.substr(stamp + was.size())};
}

// The day the name `name` of a thing in a library's trash says it went there ("20261129-…-was-…",
// `put_aside`), or none for a name of another shape.
std::optional<std::chrono::sys_days> stamped_day(std::string_view name) {
    if (name.size() < 9 || name[8] != '-') return std::nullopt;

    int year = 0;
    unsigned month = 0;
    unsigned day = 0;

    for (std::size_t at = 0; at < 8; ++at)
        if (name[at] < '0' || name[at] > '9') return std::nullopt;

    year = (name[0] - '0') * 1000 + (name[1] - '0') * 100 + (name[2] - '0') * 10 + (name[3] - '0');
    month = static_cast<unsigned>((name[4] - '0') * 10 + (name[5] - '0'));
    day = static_cast<unsigned>((name[6] - '0') * 10 + (name[7] - '0'));

    const std::chrono::year_month_day made{std::chrono::year{year}, std::chrono::month{month}, std::chrono::day{day}};

    if (!made.ok()) return std::nullopt;

    return std::chrono::sys_days{made};
}

// What lies in the trash of the library at `root` of `files` longer than `days` days by the clock
// `clock` (by the day in its name, `stamped_day`), with the bytes of all of it (a folder by what is
// in it) and those days; nothing for `days` nought (never asked) or without a trash.
tal::Task<Aged> aged_in_trash(tal::Port<tal::fs::Files> files, tal::Path root, int days, tal::Port<tal::Clock> clock) {
    Aged made;

    made.days = days;

    if (days <= 0) co_return made;

    std::vector<tal::fs::Entry> inside;

    try {
        const std::optional<tal::fs::Entry> there = co_await files->look(library_trash(root));

        if (!there) co_return made;

        inside = co_await files->list(library_trash(root));
    } catch (const tal::Trouble&) {
        co_return made;
    }

    const auto today = std::chrono::floor<std::chrono::days>(clock->calendar());

    for (const tal::fs::Entry& one : inside) {
        const std::optional<std::chrono::sys_days> day = stamped_day(one.where.name());

        if (!day || today - *day <= std::chrono::days{days}) continue;

        if (folder_like(one)) {
            try {
                const std::vector<tal::fs::Entry> all = co_await files->walk(one.where);

                for (const tal::fs::Entry& part : all) made.bytes += folder_like(part) ? 0 : part.size;
            } catch (const tal::Trouble&) {
            }
        } else {
            made.bytes += one.size;
        }

        made.entries.push_back(one);
    }

    co_return made;
}

// Erases for good what `aged` holds (`aged_in_trash`), one by one, what cannot be erased passed;
// how many went.
tal::Task<std::size_t> trash_emptied(tal::Port<tal::fs::Files> files, Aged aged) {
    std::size_t made = 0;

    for (const tal::fs::Entry& one : aged.entries) {
        try {
            co_await files->remove(one.where, tal::fs::Removing{false, true});
            ++made;
        } catch (const tal::Trouble&) {
        }
    }

    co_return made;
}

// The episodes of the series in the folder `folder` of `files`: those lying in it and those of the
// folders in it (its seasons), in the order of their seasons and numbers. The year `now` bounds the
// years of names.
tal::Task<std::vector<DiskEpisode>> episodes_of(tal::Port<tal::fs::Files> files, tal::Path folder, int now) {
    std::vector<DiskEpisode> made = co_await episodes_in(files, folder, now);
    std::vector<tal::fs::Entry> inside;

    try {
        inside = co_await files->list(folder);
    } catch (const tal::Trouble&) {
        co_return made;
    }

    for (const tal::fs::Entry& one : inside) {
        if (!folder_like(one)) continue;

        std::vector<DiskEpisode> some = co_await episodes_in(files, one.where, now);

        made.insert(made.end(), some.begin(), some.end());
    }

    std::sort(made.begin(), made.end(), [](const DiskEpisode& one, const DiskEpisode& other) { return one.season != other.season ? one.season < other.season : one.number < other.number; });

    co_return made;
}

// Replaces the file `file` of the library at `root` with `content`, so that the journal can take it
// back: the version there was moves into the library's trash (noted in its ledger, `note_aside`),
// the new one is written there first and then moved onto the file. The two moves are the steps, as
// the journal keeps them (undone, they go back the other way). A move that fails puts the version
// there was back and throws its trouble.
tal::Task<std::vector<Operation::Trace>> replaced(tal::Port<tal::fs::Files> files, tal::Path root, tal::Path file, tal::Bytes content, tal::Port<tal::Clock> clock) {
    const tal::Path trash = library_trash(root);
    const std::string name{file.name()};
    const tal::Path old = put_aside(root, name, clock);
    const tal::Path fresh = trash / (stamp_of(clock) + "-now-" + name);
    std::vector<Operation::Trace> made;

    co_await files->make(trash);

    const bool was = co_await there(files, file);

    co_await files->write(fresh, std::move(content));

    if (was) {
        co_await note_aside(files, file, old);
        co_await files->move(file, old);
        made.push_back(Operation::Trace{Operation::Deed::moved, file, old, {}, {}, {}});
    }

    std::exception_ptr failed;

    try {
        co_await files->move(fresh, file);
    } catch (...) {
        failed = std::current_exception();
    }

    if (failed) {
        if (was) {
            try {
                co_await files->move(old, file);
            } catch (const tal::Trouble&) {
            }
        }

        std::rethrow_exception(failed);
    }

    made.push_back(Operation::Trace{Operation::Deed::moved, fresh, file, {}, {}, {}});

    co_return made;
}

// What a file beside a film is by its name: its subtitles, its description, its poster or its
// background, another film (a trailer, a sample: an extra), or something else.
Belonging belonging_of(std::string_view name) {
    const std::string lowered = tal::text::lowered(name);
    const std::size_t dot = lowered.rfind('.');
    const std::string extension = dot == std::string::npos ? std::string{} : lowered.substr(dot + 1);

    if (among(extension, subtitle_extensions)) return Belonging::subtitles;

    if (extension == "nfo") return Belonging::nfo;

    if (among(extension, picture_extensions)) {
        for (const std::string_view word : background_words)
            if (lowered.find(word) != std::string::npos) return Belonging::fanart;

        return Belonging::poster;
    }

    if (video(name)) return Belonging::extra;

    return Belonging::other;
}

// The files that go with the film `video`: in its own folder (`foldered`), every other file of
// `beside` (what lies there) and the folders of extras; loose among others, those whose names begin
// with its own and go on with a dot, a dash or a space ("Heat (1995).pl.srt", "Heat
// (1995)-poster.jpg"). The film first.
std::vector<Companion> companions(const tal::Path& video_file, const std::vector<tal::fs::Entry>& beside, bool foldered) {
    std::vector<Companion> made{Companion{video_file, Belonging::video}};
    const std::string stem{video_file.stem()};

    for (const tal::fs::Entry& one : beside) {
        if (one.where.same(video_file)) continue;

        const std::string name{one.where.name()};

        if (folder_like(one)) {
            if (foldered && among(std::string_view{tal::text::lowered(name)}, extra_folders)) made.push_back(Companion{one.where, Belonging::extra});

            continue;
        }

        const bool own = name.size() > stem.size() && name.compare(0, stem.size(), stem) == 0 && (name[stem.size()] == '.' || name[stem.size()] == '-' || name[stem.size()] == ' ');

        if (foldered || own) made.push_back(Companion{one.where, belonging_of(name)});
    }

    return made;
}

// Where the servers look for the poster of the film `video`: poster.jpg in its own folder
// (`foldered`), else beside it as "<name>-poster.jpg".
tal::Path poster_of(const tal::Path& video_file, bool foldered) {
    if (foldered) return video_file.parent() / "poster.jpg";

    return video_file.parent() / (std::string{video_file.stem()} + "-poster.jpg");
}

// The item of a library of films that `entry` of `files` is: a film (a file loose in the library,
// or the folder of one, its largest film), a series (a folder of seasons of episodes) or an
// episode; with its description (NFO: the one of the film's name, else movie.nfo; tvshow.nfo for
// a series), the numbers of its film at the sources, the files that go with it, its poster and,
// for a series, the episodes on the disk. None outside a library of films, for the library's root
// and for what is no film. The year `now` bounds the years of names.
tal::Task<std::optional<Item>> item_of(tal::Port<tal::fs::Files> files, tal::fs::Entry entry, int now) {
    const bool folder = folder_like(entry);
    std::optional<std::pair<tal::Path, Shelf>> found;

    try {
        found = co_await shelf_of(files, folder ? entry.where : entry.where.parent());
    } catch (const tal::Trouble&) {
    }

    if (!found || found->second.found != Found::library || found->second.library.holding != Holding::films) co_return std::nullopt;

    if (entry.where.same(found->first) || entry.where.name() == den) co_return std::nullopt;

    Item made;

    made.root = found->first;
    made.library = found->second.library;
    made.where = entry.where;

    std::vector<tal::fs::Entry> beside;

    try {
        beside = co_await files->list(folder ? entry.where : entry.where.parent());
    } catch (const tal::Trouble&) {
        co_return std::nullopt;
    }

    if (folder) {
        std::optional<tal::fs::Entry> largest;

        for (const tal::fs::Entry& one : beside)
            if (!folder_like(one) && video(one.where.name()) && (!largest || one.size > largest->size)) largest = one;

        if (largest) {
            made.foldered = true;
            made.video = largest->where;
            made.files = companions(made.video, beside, true);
        } else {
            made.kind = NfoKind::tvshow;
            made.foldered = true;

            for (const tal::fs::Entry& one : beside)
                if (!folder_like(one)) made.files.push_back(Companion{one.where, belonging_of(one.where.name())});

            made.episodes = co_await episodes_of(files, entry.where, now);

            if (made.episodes.empty()) co_return std::nullopt;
        }
    } else {
        if (!video(entry.where.name())) co_return std::nullopt;

        const Named name = named(entry.where, now);

        made.video = entry.where;
        made.foldered = !entry.where.parent().same(made.root) && !(name.season && name.episode);
        made.kind = name.season && name.episode ? NfoKind::episode : NfoKind::movie;
        made.files = companions(made.video, beside, made.foldered);
    }

    if (made.kind == NfoKind::tvshow) {
        made.nfo = made.where / "tvshow.nfo";
        made.poster = made.where / "poster.jpg";
    } else {
        const tal::Path own = made.video.parent() / (std::string{made.video.stem()} + ".nfo");
        const tal::Path common = made.video.parent() / "movie.nfo";

        const bool own_there = co_await there(files, own);
        const bool common_there = co_await there(files, common);

        made.nfo = made.kind == NfoKind::movie && made.foldered && !own_there && common_there ? common : own;

        if (made.kind == NfoKind::movie) made.poster = poster_of(made.video, made.foldered);
    }

    std::string text;

    try {
        const std::optional<tal::Bytes> bytes = co_await files->read(made.nfo);

        if (bytes) text = tal::text::of(*bytes);

        made.nfo_there = bytes.has_value();
    } catch (const tal::Trouble&) {
    }

    if (made.nfo_there) {
        made.described = Nfo::read(text);
        made.known = identities_of(text);
    }

    if (!made.poster.empty()) {
        const bool poster_found = co_await there(files, made.poster);

        made.poster_there = poster_found;
    }

    co_return made;
}

}
