#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/clipboard.hpp"
#include "tal/desktop.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/key.hpp"
#include "tal/meta.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/scene.hpp"
#include "tal/window.hpp"
#include "tal/testing.hpp"

#include "desk.hpp"
#include "folder.hpp"
#include "library.hpp"
#include "media.hpp"
#include "memories.hpp"
#include "memoryform.hpp"
#include "memoryintake.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "shelving.hpp"

// The memories of a library: photos and recordings of one's own, the moment each was taken from its
// name, its metadata or Google Takeout, the name it gets from that moment and the folder its layout
// puts it in.

namespace {

using namespace std::chrono_literals;
using tal::Path;
using tal::testing::Scene;
using twa::MemoryLayout;
using twa::Moment;
using twa::Recognized;
using twa::Standing;
using twa::trial::Desk;

// What an intake asked the queue to carry (`ShelveAsked`).
struct Carried {
    twa::Operation::Kind kind;
    twa::Operation::Shelving shelving;
    std::size_t items;
};

// The moment the name `stem` says, written as metadata write it; "none" where it says none.
std::string named(std::string_view stem) {
    const std::optional<Moment> found = twa::moment_named(stem);

    return found ? twa::moment_text(*found) : std::string{"none"};
}

// The moment `text` writes, written back; "none" where it writes none.
std::string written(std::string_view text) {
    const std::optional<Moment> found = twa::moment_written(text);

    return found ? twa::moment_text(*found) : std::string{"none"};
}

}

// Photos and recordings by their endings, case aside; films, sound and documents are neither.
TRIAL("Memories: photos and recordings by their endings") {
    for (const std::string_view one : {"a.jpg", "a.JPEG", "a.heic", "a.png", "a.webp", "a.dng", "a.CR3", "a.avif"}) OUGHT(twa::photo(one));

    for (const std::string_view one : {"a.mp4", "a.MOV", "a.3gp", "a.mts"}) OUGHT(twa::recording(one));

    for (const std::string_view one : {"a.mkv", "a.flac", "a.pdf", "a.svg", "a"}) OUGHT(!twa::photo(one) && !twa::recording(one));
}

// The moment names say: the patterns of phones, cameras, messengers and of twa's own names, with the
// time or a day alone (a time that is not one makes the whole none); a run of digits that is no
// day, a number of a camera and a year alone say none.
TRIAL("Memories: the moment a name says") {
    SAME(named("IMG_20240714_183205"), std::string{"2024-07-14T18:32:05"});
    SAME(named("VID_20240714_190000"), std::string{"2024-07-14T19:00:00"});
    SAME(named("PXL_20240714_183205123"), std::string{"2024-07-14T18:32:05"});
    SAME(named("PXL_20240714_183205123.MP"), std::string{"2024-07-14T18:32:05"});
    SAME(named("20240714_183205"), std::string{"2024-07-14T18:32:05"});
    SAME(named("Screenshot_20240714-183205"), std::string{"2024-07-14T18:32:05"});
    SAME(named("20240714183205"), std::string{"2024-07-14T18:32:05"});
    SAME(named("Screenshot_2024-07-14-18-32-05"), std::string{"2024-07-14T18:32:05"});
    SAME(named("2024-07-14 18.32.05"), std::string{"2024-07-14T18:32:05"});
    SAME(named("2024-07-14 18.32.05-2"), std::string{"2024-07-14T18:32:05"});
    SAME(named("WhatsApp Image 2024-07-14 at 18.32.05"), std::string{"2024-07-14T18:32:05"});
    SAME(named("IMG-20240715-WA0003"), std::string{"2024-07-15"});
    SAME(named("2024_07_15"), std::string{"2024-07-15"});
    SAME(named("wakacje 2024.07.15 plaża"), std::string{"2024-07-15"});
    SAME(named("IMG_20240714_1"), std::string{"2024-07-14"});
    SAME(named("2024-02-29 10.00.00"), std::string{"2024-02-29T10:00:00"});
    SAME(named("2024-07-14-18-32"), std::string{"2024-07-14"});

    for (const std::string_view one : {"DSC00012", "IMG_4821", "babcia 1985", "12345678", "20241399", "2023-02-29", "IMG_20240714_256000", "x2024-07-1"}) {
        SAME(named(one), std::string{"none"});
    }
}

// The moment metadata write, with "T" or a space, ":" in the day as EXIF has it, a fraction of a
// second, "Z" or an offset; a day alone; anything else, or a day that is none, none.
TRIAL("Memories: the moment metadata write") {
    SAME(written("2024-07-14T18:32:05"), std::string{"2024-07-14T18:32:05"});
    SAME(written("2024:07:14 18:32:05"), std::string{"2024-07-14T18:32:05"});
    SAME(written("2024-07-14T18:32:05.123+02:00"), std::string{"2024-07-14T18:32:05+02:00"});
    SAME(written("2024-07-14T18:32:05-0530"), std::string{"2024-07-14T18:32:05-05:30"});
    SAME(written("2024-07-14T16:32:05Z"), std::string{"2024-07-14T16:32:05+00:00"});
    SAME(written("2024-07-14"), std::string{"2024-07-14"});

    for (const std::string_view one : {"", "2024-07", "2024/07/14", "2024-07-14T18:32", "2024-13-01", "2024-07-14T25:00:00", "2024-07-14T18:32:05+2", "0000:00:00 00:00:00"}) {
        SAME(written(one), std::string{"none"});
    }

    const std::optional<Moment> earlier = twa::moment_written("2024-07-14T09:00:00");
    const std::optional<Moment> later = twa::moment_written("2024-07-14T18:00:00");

    OUGHT(earlier && later && *earlier < *later);
}

// A moment in UTC on a clock east or west of it, across midnight and the end of February.
TRIAL("Memories: a moment in UTC on a clock") {
    using std::chrono::sys_days;

    const auto at = sys_days{std::chrono::year{2024} / 7 / 14} + std::chrono::hours{22} + std::chrono::minutes{30} + std::chrono::seconds{5};

    SAME(twa::moment_text(twa::moment_at(at, 120)), std::string{"2024-07-15T00:30:05+02:00"});
    SAME(twa::moment_text(twa::moment_at(at, -300)), std::string{"2024-07-14T17:30:05-05:00"});
    SAME(twa::moment_text(twa::moment_at(at, 0)), std::string{"2024-07-14T22:30:05+00:00"});

    const auto leap = sys_days{std::chrono::year{2024} / 2 / 28} + std::chrono::hours{23} + std::chrono::milliseconds{900};

    SAME(twa::moment_text(twa::moment_at(leap, 60)), std::string{"2024-02-29T00:00:00+01:00"});
}

// The moment Google Takeout writes beside a photo: `photoTakenTime.timestamp`; none for other JSON,
// for a timestamp that is no number, and for what is not JSON.
TRIAL("Memories: the moment Google Takeout writes") {
    const std::optional<std::int64_t> taken = twa::takeout_taken(R"({"title": "IMG_1.jpg", "photoTakenTime": {"timestamp": "1720974725", "formatted": "14 Jul 2024"}})");

    OUGHT(taken.has_value());
    SAME(taken.value_or(0), std::int64_t{1720974725});

    for (const std::string_view one : {R"({"photoTakenTime": {"timestamp": 1720974725}})", R"({"photoTakenTime": {"timestamp": "17x"}})", R"({"creationTime": {"timestamp": "1"}})", "[1]", "{"})
        OUGHT(!twa::takeout_taken(one).has_value());
}

// The names of memories: the day and the time; a day alone keeps what the name says besides it,
// without the words of cameras; the ending in lower case; a name twa gave stays as it is.
TRIAL("Memories: the name of a memory") {
    const Moment timed = *twa::moment_written("2024-07-14T18:32:05+02:00");
    const Moment day = *twa::moment_written("2024-07-15");

    SAME(twa::memory_named("IMG_20240714_183205", "jpg", timed), std::string{"2024-07-14 18.32.05.jpg"});
    SAME(twa::memory_named("DSC00012", "JPG", timed), std::string{"2024-07-14 18.32.05.jpg"});
    SAME(twa::memory_named("2024-07-14 18.32.05", "jpg", timed), std::string{"2024-07-14 18.32.05.jpg"});
    SAME(twa::memory_named("IMG-20240715-WA0003", "jpg", day), std::string{"2024-07-15 WA0003.jpg"});
    SAME(twa::memory_named("2024-07-15 WA0003", "jpg", day), std::string{"2024-07-15 WA0003.jpg"});
    SAME(twa::memory_named("wakacje 2024.07.15 plaża", "jpeg", day), std::string{"2024-07-15 wakacje plaża.jpeg"});
    SAME(twa::memory_named("IMG_20240715", "jpg", day), std::string{"2024-07-15.jpg"});
    SAME(twa::memory_named("skan", "png", day), std::string{"2024-07-15.png"});
}

// The folders of memories in each layout: by days, with the event after the day; by months; by
// events, by the day without one; in place, none. An event is made fit for a name.
TRIAL("Memories: the folder of a memory in each layout") {
    const Moment at = *twa::moment_written("2024-07-04T08:00:00");

    SAME(twa::memory_folder(at, MemoryLayout::days, ""), std::string{"2024/2024-07-04"});
    SAME(twa::memory_folder(at, MemoryLayout::days, "Hel"), std::string{"2024/2024-07-04 Hel"});
    SAME(twa::memory_folder(at, MemoryLayout::months, "Hel"), std::string{"2024/07"});
    SAME(twa::memory_folder(at, MemoryLayout::events, "Hel: wakacje"), std::string{"2024/Hel - wakacje"});
    SAME(twa::memory_folder(at, MemoryLayout::events, " "), std::string{"2024/2024-07-04"});
    SAME(twa::memory_folder(at, MemoryLayout::kept, "Hel"), std::string{});
}

// When a memory was taken: by the metadata of a photo, with its offset; by the time a recording was
// made, in UTC on the clock given (none before 1971, a clock never set); else by its name; none
// where nothing says it.
TRIAL("Memories: when a memory was taken, and what says it") {
    tal::meta::Description photo;

    photo.photo = tal::meta::Photo{};
    photo.photo->taken = "2024-07-14T18:32:05+02:00";

    const std::optional<twa::Taken> shot = twa::taken_of(photo, "IMG_20200101_000000", 0);

    OUGHT(shot && shot->whence == twa::Whence::metadata);
    SAME(twa::moment_text(shot->at), std::string{"2024-07-14T18:32:05+02:00"});

    tal::meta::Description clip;

    clip.container = tal::meta::Container{};
    clip.container->made = std::chrono::sys_days{std::chrono::year{2024} / 7 / 14} + std::chrono::hours{17};

    const std::optional<twa::Taken> recorded = twa::taken_of(clip, "VID_20240714_190000", 120);

    OUGHT(recorded && recorded->whence == twa::Whence::recording);
    SAME(twa::moment_text(recorded->at), std::string{"2024-07-14T19:00:00+02:00"});

    clip.container->made = std::chrono::sys_days{std::chrono::year{1904} / 1 / 1};

    const std::optional<twa::Taken> unset = twa::taken_of(clip, "VID_20240714_190000", 120);

    OUGHT(unset && unset->whence == twa::Whence::name);
    SAME(twa::moment_text(unset->at), std::string{"2024-07-14T19:00:00"});

    photo.photo->taken = "nieznana";
    OUGHT(!twa::taken_of(photo, "babcia 1985", 0).has_value());
    OUGHT(!twa::taken_of(tal::meta::Description{}, "skan", 0).has_value());
}

// Where a memory goes in each layout, named by when it was taken or by its own name: a folder of
// its day keeps the event after the day, another day's does not; by events a folder of its year
// keeps it, another year's does not; in place it stays in its folder.
TRIAL("Memories: where a memory goes") {
    const Moment at = *twa::moment_written("2024-07-14T18:32:05");

    SAME(twa::memory_placed("DCIM/Camera/IMG_20240714_183205.jpg", at, MemoryLayout::days, true), std::string{"2024/2024-07-14/2024-07-14 18.32.05.jpg"});
    SAME(twa::memory_placed("2024/2024-07-14 Hel/IMG_20240714_183205.jpg", at, MemoryLayout::days, true), std::string{"2024/2024-07-14 Hel/2024-07-14 18.32.05.jpg"});
    SAME(twa::memory_placed("Telefon/2024-07-14 Hel/x.JPG", at, MemoryLayout::days, true), std::string{"2024/2024-07-14 Hel/2024-07-14 18.32.05.jpg"});
    SAME(twa::memory_placed("2024/2024-07-13 Hel/x.jpg", at, MemoryLayout::days, true), std::string{"2024/2024-07-14/2024-07-14 18.32.05.jpg"});
    SAME(twa::memory_placed("2024/2024-07-140/x.jpg", at, MemoryLayout::days, true), std::string{"2024/2024-07-14/2024-07-14 18.32.05.jpg"});
    SAME(twa::memory_placed("x.jpg", at, MemoryLayout::months, true), std::string{"2024/07/2024-07-14 18.32.05.jpg"});
    SAME(twa::memory_placed("2024/Hel - wakacje/x.jpg", at, MemoryLayout::events, true), std::string{"2024/Hel - wakacje/2024-07-14 18.32.05.jpg"});
    SAME(twa::memory_placed("2023/Hel - wakacje/x.jpg", at, MemoryLayout::events, true), std::string{"2024/2024-07-14/2024-07-14 18.32.05.jpg"});
    SAME(twa::memory_placed("Telefon/x.jpg", at, MemoryLayout::kept, true), std::string{"Telefon/2024-07-14 18.32.05.jpg"});
    SAME(twa::memory_placed("x.jpg", at, MemoryLayout::kept, true), std::string{"2024-07-14 18.32.05.jpg"});
    SAME(twa::memory_placed("Telefon/x.JPG", at, MemoryLayout::months, false), std::string{"2024/07/x.JPG"});
    SAME(twa::memory_placed("Telefon/x.JPG", at, MemoryLayout::kept, false), std::string{"Telefon/x.JPG"});
}

// A library of memories recognized from the disk, one memory read at a time: a photo by its name
// goes to the folder of its day that has an event, a number after its name where that name is
// taken already or by another memory (the one first in line gets "-2"); a recording beside it keeps
// its own ending; photos of days alone move, not taken for numbered episodes; a photo by its EXIF
// goes to its own day; one in place stays; a folder holds every
// memory in it and in its folders with where each goes, its days, how many it holds and their
// formats, what says no date staying out; a memory nothing dates is unknown; neither what is
// hidden nor other files are recognized.
TRIAL("Memories: a library of them recognized from the disk") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};

    desk.folder("/Z/.twa");
    desk.folder("/Z/2024/2024-07-14 Hel");
    desk.folder("/Z/2024/inne");
    desk.file("/Z/IMG_20240714_183205.jpg", "");
    desk.file("/Z/IMG_20240714_183205(1).jpg", "");
    desk.file("/Z/VID_20240714_183205.mp4", "");
    desk.file("/Z/IMG-20240715-WA0003.jpg", "");
    desk.file("/Z/IMG-20240716-WA0004.jpg", "");
    desk.file("/Z/skan bez daty.jpg", "");
    desk.file("/Z/notatki.txt", "");
    desk.file("/Z/2024/2024-07-14 Hel/2024-07-14 18.32.05.jpg", "");
    desk.file("/Z/2024/2024-07-14 Hel/IMG_20240714_190000.jpg", "");
    desk.file("/Z/2024/inne/DSC00012.JPG", std::string{twa::media::jpeg});
    desk.file("/Z/2024/skan.png", "");
    desk.file("/Z/2024/notatki.txt", "");

    tal::meta::Edit dated;

    dated.taken = "2024-07-15T10:00:00";
    tal::wait(desk.loop, tal::meta::written(Path{"/Z/2024/inne/DSC00012.JPG"}, dated, {}, files));

    twa::Recognition known{files, Path{"/Z"}, twa::Library{twa::Holding::memories}};

    known.reads(twa::Reads{1, 1});
    known.start(Path{"/Z"}, tal::wait(desk.loop, desk.memory->list(Path{"/Z"})));
    QUIETED(desk.loop);

    const Recognized* first = known.of("IMG_20240714_183205(1).jpg");
    const Recognized* second = known.of("IMG_20240714_183205.jpg");

    OUGHT(first != nullptr && second != nullptr);
    SAME(first->standing, Standing::moving);
    SAME(first->target, std::string{"2024/2024-07-14 Hel/2024-07-14 18.32.05-2.jpg"});
    SAME(first->name.title, std::string{"2024-07-14 18:32:05"});
    SAME(first->format, std::string{"JPG"});
    SAME(second->target, std::string{"2024/2024-07-14 Hel/2024-07-14 18.32.05-3.jpg"});
    SAME(known.of("VID_20240714_183205.mp4")->target, std::string{"2024/2024-07-14 Hel/2024-07-14 18.32.05.mp4"});
    SAME(known.of("IMG-20240715-WA0003.jpg")->standing, Standing::moving);
    SAME(known.of("IMG-20240715-WA0003.jpg")->name.title, std::string{"2024-07-15"});
    SAME(known.of("IMG-20240716-WA0004.jpg")->target, std::string{"2024/2024-07-16/2024-07-16 WA0004.jpg"});
    SAME(known.of("skan bez daty.jpg")->standing, Standing::unknown);
    OUGHT(known.of("skan bez daty.jpg")->target.empty());
    OUGHT(known.of("notatki.txt") == nullptr);
    OUGHT(known.of(".twa") == nullptr);

    const Recognized* year = known.of("2024");

    OUGHT(year != nullptr);
    SAME(year->standing, Standing::moving);
    SAME(year->name.title, std::string{"2024-07-14 – 2024-07-15"});
    SAME(year->length, twa::said::shelf::memories(4, "4"));
    SAME(year->format, std::string{"PNG+JPG"});
    SAME(year->inside, (std::vector<std::pair<std::string, std::string>>{{"2024/2024-07-14 Hel/2024-07-14 18.32.05.jpg", "2024/2024-07-14 Hel/2024-07-14 18.32.05.jpg"},
                                                                        {"2024/2024-07-14 Hel/IMG_20240714_190000.jpg", "2024/2024-07-14 Hel/2024-07-14 19.00.00.jpg"},
                                                                        {"2024/inne/DSC00012.JPG", "2024/2024-07-15/2024-07-15 10.00.00.jpg"}}));
}

// A folder of memories all in place is in place; with none that says when it was taken, unknown.
// By months, the event of a day's folder is no more, and every memory moves.
TRIAL("Memories: folders in place, undated, and laid out by months") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};

    desk.folder("/Z/2024/2024-07-14 Hel");
    desk.folder("/Z/Skany");
    desk.file("/Z/2024/2024-07-14 Hel/2024-07-14 18.32.05.jpg", "");
    desk.file("/Z/2024/2024-07-14 Hel/2024-07-14 19.00.00.mp4", "");
    desk.file("/Z/Skany/babcia.jpg", "");

    twa::Recognition days{files, Path{"/Z"}, twa::Library{twa::Holding::memories}};

    days.start(Path{"/Z"}, tal::wait(desk.loop, desk.memory->list(Path{"/Z"})));
    QUIETED(desk.loop);

    SAME(days.of("2024")->standing, Standing::placed);
    SAME(days.of("2024")->name.title, std::string{"2024-07-14"});
    SAME(days.of("Skany")->standing, Standing::unknown);

    twa::Library monthly{twa::Holding::memories};

    monthly.layout = MemoryLayout::months;

    twa::Recognition months{files, Path{"/Z"}, monthly};

    months.start(Path{"/Z"}, tal::wait(desk.loop, desk.memory->list(Path{"/Z"})));
    QUIETED(desk.loop);

    SAME(months.of("2024")->standing, Standing::moving);
    SAME(months.of("2024")->inside, (std::vector<std::pair<std::string, std::string>>{{"2024/2024-07-14 Hel/2024-07-14 18.32.05.jpg", "2024/07/2024-07-14 18.32.05.jpg"},
                                                                                     {"2024/2024-07-14 Hel/2024-07-14 19.00.00.mp4", "2024/07/2024-07-14 19.00.00.mp4"}}));
}

// The companions of a memory beside it, named after its whole name or its stem, case aside: its XMP,
// AAE and what Google Takeout writes; under the memory's new name they keep what follows it.
TRIAL("Memories: the companions of a memory") {
    OUGHT(twa::companion_of("IMG_1.jpg.xmp", "IMG_1.jpg"));
    OUGHT(twa::companion_of("img_1.XMP", "IMG_1.jpg"));
    OUGHT(twa::companion_of("IMG_1.AAE", "IMG_1.HEIC"));
    OUGHT(twa::companion_of("IMG_1.jpg.json", "IMG_1.jpg"));
    OUGHT(twa::companion_of("IMG_1.jpg.supplemental-metadata.json", "IMG_1.jpg"));
    OUGHT(!twa::companion_of("IMG_1.json", "IMG_1.jpg"));
    OUGHT(!twa::companion_of("IMG_12.xmp", "IMG_1.jpg"));
    OUGHT(!twa::companion_of("IMG_1.txt", "IMG_1.jpg"));

    SAME(twa::companion_named("IMG_1.jpg.xmp", "IMG_1.jpg", "2024-07-14 18.32.05.jpg"), std::string{"2024-07-14 18.32.05.jpg.xmp"});
    SAME(twa::companion_named("img_1.XMP", "IMG_1.jpg", "2024-07-14 18.32.05.jpg"), std::string{"2024-07-14 18.32.05.XMP"});
    SAME(twa::companion_named("IMG_1.jpg.supplemental-metadata.json", "IMG_1.jpg", "2024-07-14 18.32.05-2.jpg"), std::string{"2024-07-14 18.32.05-2.jpg.supplemental-metadata.json"});
}

// Memories coming into a library by days: each day's memories go into one folder, of the event a
// folder of theirs names, else of the folder of that day the library has with an event; a name
// taken there gets "-2", a companion goes beside its memory under its new name; what nothing dates
// waits aside, other files stay, what is hidden is not met. The event named by hand moves a day's
// memories to a folder of that name; a day turned out stays out. Carried in, the steps make the new
// folder and copy every memory chosen with its companion.
TRIAL("Memories: coming into a library by days") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};

    for (const char* one : {"/T/DCIM", "/T/2024-07-14 Hel", "/Z/.twa", "/Z/2024/2024-07-14 Hel", "/Z/2024/2024-07-15 Plaża"}) desk.folder(one);

    desk.file("/T/DCIM/IMG_20240714_183205.jpg", "");
    desk.file("/T/DCIM/IMG_20240714_183205.jpg.xmp", "");
    desk.file("/T/DCIM/VID_20240714_190000.mp4", "");
    desk.file("/T/DCIM/IMG-20240715-WA0003.jpg", "");
    desk.file("/T/2024-07-14 Hel/IMG_20240714_200000.jpg", "");
    desk.file("/T/skan.jpg", "");
    desk.file("/T/Thumbs.db", "");
    desk.file("/T/.nomedia", "");
    desk.file("/Z/2024/2024-07-14 Hel/2024-07-14 18.32.05.jpg", "");

    twa::MemoryIntake intake{files, Path{"/Z"}, twa::Library{twa::Holding::memories}, twa::Operation::Kind::copy, Path{"/T"}, tal::wait(desk.loop, desk.memory->list(Path{"/T"}))};
    std::optional<Carried> asked;
    const tal::Hook heard = intake.on<twa::ShelveAsked>([&asked](twa::ShelveAsked& what) { asked = Carried{what.kind, what.shelving, what.items}; });

    QUIETED(desk.loop);

    OUGHT(!intake.gathering());
    SAME(intake.days().size(), std::size_t{2});
    SAME(intake.days()[0].event, std::string{"Hel"});
    SAME(intake.days()[1].event, std::string{"Plaża"});

    const auto targets = [&intake](std::size_t day) {
        std::vector<std::string> made;

        for (const std::size_t at : intake.days()[day].memories) made.push_back(intake.memories()[at].target);

        return made;
    };

    SAME(targets(0), (std::vector<std::string>{"2024/2024-07-14 Hel/2024-07-14 18.32.05-2.jpg", "2024/2024-07-14 Hel/2024-07-14 19.00.00.mp4", "2024/2024-07-14 Hel/2024-07-14 20.00.00.jpg"}));
    SAME(targets(1), (std::vector<std::string>{"2024/2024-07-15 Plaża/2024-07-15 WA0003.jpg"}));
    SAME(intake.memories()[intake.days()[0].memories[0]].companions.size(), std::size_t{1});
    SAME(intake.undated().size(), std::size_t{1});
    SAME(intake.memories()[intake.undated()[0]].now, std::string{"skan.jpg"});
    SAME(intake.staying().size(), std::size_t{1});
    SAME(intake.staying()[0].where.name(), std::string_view{"Thumbs.db"});
    SAME(intake.chosen(), std::size_t{4});

    intake.name(0, "Hel: Jastarnia");
    intake.toggle(1);
    QUIETED(desk.loop);

    SAME(intake.days()[0].event, std::string{"Hel - Jastarnia"});
    SAME(targets(0).front(), std::string{"2024/2024-07-14 Hel - Jastarnia/2024-07-14 18.32.05.jpg"});
    SAME(intake.chosen(), std::size_t{3});

    intake.run();
    QUIETED(desk.loop);

    OUGHT(asked.has_value());
    SAME(asked->items, std::size_t{3});
    OUGHT(asked->kind == twa::Operation::Kind::copy);
    SAME(asked->shelving.placings.size(), std::size_t{4});
    SAME(asked->shelving.placings[1].to.text(), std::string{"/Z/2024/2024-07-14 Hel - Jastarnia/2024-07-14 18.32.05.jpg.xmp"});
    SAME(asked->shelving.before.size(), std::size_t{1});
    SAME(asked->shelving.before[0].to.text(), std::string{"/Z/2024/2024-07-14 Hel - Jastarnia"});
    OUGHT(asked->shelving.emptied.empty());
}

// A library of memories reviewed whole: a day all in place stays in place; a day out of it moves,
// its memories into the folder of the day, the folders they leave taken away when empty; moved
// from the library's own folders, the review does not take away folders it did not leave.
TRIAL("Memories: a library of them reviewed by days") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};

    for (const char* one : {"/Z/.twa", "/Z/2024/2024-07-14 Hel", "/Z/Telefon/DCIM", "/Z/Puste"}) desk.folder(one);

    desk.file("/Z/2024/2024-07-14 Hel/2024-07-14 18.32.05.jpg", "");
    desk.file("/Z/Telefon/DCIM/IMG_20240716_090000.jpg", "");
    desk.file("/Z/Telefon/notatka.txt", "");

    twa::MemoryIntake intake{files, Path{"/Z"}, twa::Library{twa::Holding::memories}};
    std::optional<Carried> asked;
    const tal::Hook heard = intake.on<twa::ShelveAsked>([&asked](twa::ShelveAsked& what) { asked = Carried{what.kind, what.shelving, what.items}; });

    QUIETED(desk.loop);

    OUGHT(intake.reviewing());
    SAME(intake.days().size(), std::size_t{2});
    OUGHT(intake.in_place(0));
    OUGHT(!intake.in_place(1));
    SAME(intake.memories()[intake.days()[1].memories[0]].target, std::string{"2024/2024-07-16/2024-07-16 09.00.00.jpg"});
    SAME(intake.chosen(), std::size_t{1});

    intake.run();
    QUIETED(desk.loop);

    OUGHT(asked.has_value());
    OUGHT(asked->kind == twa::Operation::Kind::move);
    SAME(asked->shelving.placings.size(), std::size_t{1});

    std::vector<std::string> emptied;

    for (const Path& one : asked->shelving.emptied) emptied.push_back(one.text());

    SAME(emptied, (std::vector<std::string>{"/Z/Telefon/DCIM", "/Z/Telefon"}));
}

namespace {

// A screen over the disk of `desk` in two columns, home at /Telefon, the second at the library of
// memories /Zdjęcia, shown on `scene`.
struct Shown {
    Shown(Desk& desk, Scene& scene) : document(scene.time()), desk_(desk), scene_(scene) {
        const tal::Port<tal::fs::Files> files{desk.memory};

        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<twa::Screen>(files, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes}, tal::Port<tal::Desktop>{desk.desktop}, Path{"/Telefon"}, std::nullopt,
                                               twa::trial::settings_of(desk));
        (void)layers->open(screen);
        scene.show(document);
        screen->begun();
        settled();
        screen->workspace().lay("cols2");

        for (twa::Pane* one : screen->workspace().panes())
            if (one->cards().empty()) (void)screen->workspace().add(std::make_shared<twa::FolderCard>(files, Path{"/Zdjęcia"}), *one);

        settled();
    }

    // Settles the loop of the desk and then the scene, twice.
    void settled() const {
        QUIETED(desk_.loop);
        scene_.wait(0ms);
        QUIETED(desk_.loop);
        scene_.wait(0ms);
    }

    // The window of memories on top, or none.
    [[nodiscard]] twa::MemoryForm* window() const { return dynamic_cast<twa::MemoryForm*>(layers->top()); }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<twa::Screen> screen;

private:
    Desk& desk_;
    Scene& scene_;
};

// Whether `where` is on the disk of `desk`.
bool on_disk(Desk& desk, const char* where) { return tal::wait(desk.loop, desk.memory->look(Path{where})).has_value(); }

}

// Photos of a phone copied into a library of memories: the window of memories by days, the days in
// "Coming in" with how many memories each holds, those without a date to be decided and the other
// files not going in; the pane shows the day, its chips, where its memories lie and go, the name of
// its event and its files. "Carry in 2" copies them with their companions into their folders and
// Ctrl+Z takes it back. The review of the library (Alt+U) then has the days in their place; a
// memory moved out of place is put right under the event named by hand.
TRIAL("Memories: copied in by days in their window, taken back, then reviewed") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};

    desk.folder("/Telefon/DCIM");
    desk.folder("/Zdjęcia");
    desk.file("/Telefon/DCIM/IMG_20240714_183205.jpg", "a");
    desk.file("/Telefon/DCIM/IMG_20240714_183205.jpg.xmp", "x");
    desk.file("/Telefon/DCIM/VID_20240715_090000.mp4", "b");
    desk.file("/Telefon/DCIM/skan.jpg", "c");
    desk.file("/Telefon/DCIM/Thumbs.db", "t");
    tal::wait(desk.loop, twa::founded(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Zdjęcia"}, twa::Library{twa::Holding::memories}));

    Shown shown{desk, scene};
    tal::Handed held;

    held.paths.push_back(Path{"/Telefon/DCIM"});
    held.how = tal::Handing::copy;
    desk.clipboard->files = held;
    shown.screen->workspace().activate(*shown.screen->workspace().panes()[1]);
    scene.press(tal::Key{U'v', tal::Mods{.ctrl = true}});
    shown.settled();

    twa::MemoryForm* window = shown.window();

    OUGHT(window != nullptr);
    OUGHT(scene.where(twa::said::intake::title("Zdjęcia")).has_value());
    OUGHT(scene.where(twa::said::intake::coming()).has_value());
    OUGHT(scene.where(twa::said::intake::deciding()).has_value());
    OUGHT(scene.where(twa::said::intake::out()).has_value());
    SAME(window->rows().size(), std::size_t{7});
    SAME(*window->list().current, std::size_t{1});
    OUGHT(window->picked() == (twa::Gathered{twa::Gathered::Lot::day, 0}));
    SAME(window->pane().head().title(), std::string{"2024-07-14"});
    OUGHT(scene.where(twa::said::memories::photos(1, "1")).has_value());
    OUGHT(scene.where(twa::said::memories::dated(twa::said::memories::by_name("1"))).has_value());
    SAME(window->pane().head().whither(), std::string{"2024/2024-07-14/"});
    OUGHT(window->pane().eventful());
    OUGHT(scene.where("+ IMG_20240714_183205.jpg.xmp").has_value());
    SAME(window->summary(), twa::said::memories::summary("2", "1", "Telefon", "1"));
    SAME(window->go().text(), twa::said::intake::go("2"));

    scene.press(*tal::Key::from_string("Ctrl+Enter"));
    shown.settled();

    OUGHT(shown.window() == nullptr);
    OUGHT(on_disk(desk, "/Zdjęcia/2024/2024-07-14/2024-07-14 18.32.05.jpg"));
    OUGHT(on_disk(desk, "/Zdjęcia/2024/2024-07-14/2024-07-14 18.32.05.jpg.xmp"));
    OUGHT(on_disk(desk, "/Zdjęcia/2024/2024-07-15/2024-07-15 09.00.00.mp4"));
    OUGHT(on_disk(desk, "/Telefon/DCIM/IMG_20240714_183205.jpg"));
    OUGHT(!on_disk(desk, "/Zdjęcia/skan.jpg"));

    scene.press(tal::Key{U'z', tal::Mods{.ctrl = true}});
    shown.settled();

    OUGHT(!on_disk(desk, "/Zdjęcia/2024"));
    OUGHT(on_disk(desk, "/Telefon/DCIM/IMG_20240714_183205.jpg"));

    desk.folder("/Zdjęcia/2024/2024-07-14 Hel");
    desk.folder("/Zdjęcia/Inne");
    desk.file("/Zdjęcia/2024/2024-07-14 Hel/2024-07-14 18.32.05.jpg", "a");
    desk.file("/Zdjęcia/Inne/IMG_20240716_090000.jpg", "d");
    scene.press(*tal::Key::from_string("Alt+U"));
    shown.settled();
    window = shown.window();

    OUGHT(window != nullptr);
    OUGHT(scene.where(twa::said::review::title("Zdjęcia")).has_value());
    OUGHT(scene.where(twa::said::review::fix()).has_value());
    OUGHT(scene.where(twa::said::review::fine()).has_value());
    SAME(window->pane().head().title(), std::string{"2024-07-16"});

    scene.press(tal::Key{tal::Code::enter});
    shown.settled();

    OUGHT(window->pane().event().focused());
    SAME(window->keys(), twa::said::intake::keys_name() + " · " + twa::said::intake::keys_back());

    scene.type("Sopot");
    scene.press(tal::Key{tal::Code::enter});
    shown.settled();

    SAME(window->pane().head().title(), std::string{"2024-07-16 · Sopot"});
    SAME(window->pane().head().whither(), std::string{"2024/2024-07-16 Sopot/"});
    OUGHT(window->list().focused());

    scene.press(*tal::Key::from_string("Ctrl+Enter"));
    shown.settled();

    OUGHT(on_disk(desk, "/Zdjęcia/2024/2024-07-16 Sopot/2024-07-16 09.00.00.jpg"));
    OUGHT(!on_disk(desk, "/Zdjęcia/Inne"));
    OUGHT(on_disk(desk, "/Zdjęcia/2024/2024-07-14 Hel/2024-07-14 18.32.05.jpg"));
}
