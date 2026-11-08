#include "twa/recall.hpp"

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <system_error>

#include "talcite/bytes.hpp"
#include "talcite/fs.hpp"
#include "twa/codecs.hpp"
#include "tal/testing.hpp"
#include "stage.hpp"

using namespace twa::shelf;

// The memory of a library on this computer: its file, named after the root, and what comes back
// from it.

namespace {

namespace stdfs = std::filesystem;

// A memory with two folders of rows, a series with its parent among them, and two notes, one of
// them not UTF-8.
Recall sample() {
    Recall made;

    Identity film;

    film.kind = Kind::movie;
    film.title = "Gorączka";
    film.years.from = 1995;

    Identity show;

    show.kind = Kind::series;
    show.title = "Show";
    show.years = {2001, 2004};

    Identity season;

    season.kind = Kind::season;
    season.number = 2;
    season.parent = std::make_shared<const Identity>(show);

    made.rows[stdfs::path{"."}] = {Recalled{"Heat (1995)", std::chrono::sys_seconds{std::chrono::seconds{1'700'000'000}}, 0, film},
                                   Recalled{"Show (2001-2004)", std::chrono::sys_seconds{std::chrono::seconds{1'700'000'100}}, 4096, show}};
    made.rows[talcite::fs::from_string("Show (2001-2004)")] = {
        Recalled{"Season 02", std::chrono::sys_seconds{std::chrono::seconds{1'700'000'200}}, 0, season}};

    made.notes[talcite::fs::from_string("Heat (1995)") / talcite::fs::from_string("Heat (1995).nfo")] =
        Noted{stdfs::path{"."}, 39, 133'000'000'000'000'000, talcite::bytes("<movie><title>Gorączka</title></movie>")};
    made.notes[talcite::fs::from_string("Show (2001-2004)") / "tvshow.nfo"] =
        Noted{stdfs::path{"."}, 3, -5, talcite::Bytes{std::byte{0xff}, std::byte{0x00}, std::byte{0x80}}};

    return made;
}

}

TRIAL("Recall: the memory comes back from its file as it was written") {
    const stdfs::path folder = nooked("recall");
    const stdfs::path file = recall_file(folder, "/nas/Filmy");

    const Recall kept = sample();

    written_recall(file, std::make_shared<const Recall>(kept), twa::codecs::json()).get();

    OUGHT(read_recall(file, twa::codecs::json()) == kept);
}

// The file is named after the root, the same for the same root however it is spelled, another for
// another root; without a folder there is no file, and nothing is read or written.
TRIAL("Recall: the file is named by the root, and there is none without a folder") {
    const stdfs::path folder = nooked("recall-named");

    OUGHT(recall_file(folder, "/nas/Filmy") == recall_file(folder, "/nas/./Filmy"));
    OUGHT(recall_file(folder, "/nas/Filmy") != recall_file(folder, "/nas/Seriale"));
    OUGHT(recall_file(folder, "/nas/Filmy").parent_path() == folder);
    OUGHT(recall_file(folder, "/nas/Filmy").extension() == ".json");
    OUGHT(recall_file({}, "/nas/Filmy").empty());

    written_recall({}, std::make_shared<const Recall>(sample()), twa::codecs::json()).get();

    OUGHT(read_recall({}, twa::codecs::json()) == Recall{});
}

// A file that is missing, not JSON or of another version is an empty memory; a row or a note with
// a part missing or wrong is left out, and the rest stays.
TRIAL("Recall: a missing or damaged file is an empty memory, a damaged row or note is left out") {
    const stdfs::path folder = nooked("recall-damaged");
    const stdfs::path file = folder / "one.json";

    OUGHT(read_recall(file, twa::codecs::json()) == Recall{});

    std::ofstream{file, std::ios::binary} << "{ not json";

    OUGHT(read_recall(file, twa::codecs::json()) == Recall{});

    std::ofstream{file, std::ios::binary | std::ios::trunc} << R"({"version": 2, "folders": [], "notes": []})";

    OUGHT(read_recall(file, twa::codecs::json()) == Recall{});

    std::ofstream{file, std::ios::binary | std::ios::trunc} << R"json({"version": 1, "folders": [{"at": ".", "rows": [
        {"name": "Heat (1995)", "modified": 10, "size": 0, "identity": {"kind": "movie", "title": "Heat"}},
        {"name": "Bad", "modified": 10, "size": 0, "identity": {"kind": "nonsense", "title": "Bad"}},
        {"name": "Worse", "size": 0, "identity": {"kind": "movie", "title": "Worse"}}
    ]}], "notes": [
        {"at": "Heat (1995)/movie.nfo", "folder": ".", "size": 3, "written": 7, "bytes": "YWJj"},
        {"at": "Bad.nfo", "folder": ".", "size": 3, "written": 7, "bytes": "!!"}
    ]})json";

    const Recall read = read_recall(file, twa::codecs::json());

    SAME(read.rows.size(), std::size_t{1});
    SAME(read.rows.at(stdfs::path{"."}).size(), std::size_t{1});
    SAME(read.rows.at(stdfs::path{"."}).front().identity.title, std::string{"Heat"});
    SAME(read.notes.size(), std::size_t{1});
    OUGHT(read.notes.begin()->second.bytes == talcite::bytes("abc"));
}

// A note counts only for the file with the same size and date.
TRIAL("Recall: a note holds for the same size and date only") {
    const Recall kept = sample();
    const stdfs::path nfo = talcite::fs::from_string("Heat (1995)") / talcite::fs::from_string("Heat (1995).nfo");

    OUGHT(noted_in(kept, nfo, 39, 133'000'000'000'000'000) != nullptr);
    OUGHT(noted_in(kept, nfo, 40, 133'000'000'000'000'000) == nullptr);
    OUGHT(noted_in(kept, nfo, 39, 133'000'000'000'000'001) == nullptr);
    OUGHT(noted_in(kept, "elsewhere.nfo", 39, 133'000'000'000'000'000) == nullptr);
}

// The bytes of an NFO come from the memory while the file has the size and date noted, and from the
// disk otherwise; a file that is not there gives nothing.
TRIAL("Recall: the bytes of a file come from the memory while it is unchanged") {
    const stdfs::path root = nooked("recall-bytes");
    const stdfs::path file = root / "movie.nfo";

    OUGHT(!recalled_bytes(file, root, nullptr).has_value());

    std::ofstream{file, std::ios::binary} << "<movie/>";

    SAME(*recalled_bytes(file, root, nullptr), talcite::bytes("<movie/>"));

    std::error_code why;

    Recall kept;

    kept.notes[stdfs::path{"movie.nfo"}] = Noted{stdfs::path{"."}, stdfs::file_size(file, why),
                                                 static_cast<std::int64_t>(stdfs::last_write_time(file, why).time_since_epoch().count()),
                                                 talcite::bytes("<memory/>")};

    SAME(*recalled_bytes(file, root, &kept), talcite::bytes("<memory/>"));

    std::ofstream{file, std::ios::binary | std::ios::trunc} << "<movie>changed</movie>";

    SAME(*recalled_bytes(file, root, &kept), talcite::bytes("<movie>changed</movie>"));
}
