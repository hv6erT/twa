#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "tal/archive.hpp"
#include "tal/bytes.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/scene.hpp"

#include "tal/testing.hpp"

#include "comics.hpp"
#include "comicshelf.hpp"
#include "desk.hpp"
#include "folder.hpp"
#include "founding.hpp"
#include "intake.hpp"
#include "library.hpp"
#include "operations.hpp"
#include "options.hpp"
#include "said.hpp"
#include "seen.hpp"
#include "shelving.hpp"
#include "tidying.hpp"

using namespace std::chrono_literals;

using tal::Path;
using twa::Comic;
using twa::ComicForm;
using twa::Holding;
using twa::Server;
using twa::Settling;
using twa::Standing;
using twa::trial::Desk;

namespace {

// A volume `number` of `series`, titled `title`.
Comic volume(const std::string& series, const std::string& number, const std::string& title = {}) {
    Comic made;

    made.series = series;
    made.form = ComicForm::volume;
    made.number = number;
    made.title = title;

    return made;
}

// A page of `wide` by `high` pixels, as the head of a GIF says them.
std::string drawn(int wide, int high) {
    std::string made = "GIF89a";

    for (const int side : {wide, high}) {
        made += static_cast<char>(side & 0xFF);
        made += static_cast<char>((side >> 8) & 0xFF);
    }

    return made + std::string(20, '\0');
}

// What a ComicInfo.xml of `fields` holds.
std::string info(const std::string& fields) { return R"(<?xml version="1.0" encoding="utf-8"?><ComicInfo xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance">)" + fields + "</ComicInfo>"; }

// A comic at `where` of the desk, a zip of `pages` pages `wide` pixels wide, with `told` as its
// ComicInfo.xml when it is given.
void write_comic(Desk& desk, const std::string& where, std::size_t pages, const std::string& told = {}, int wide = 100) {
    const tal::Port<tal::fs::Files> files{desk.memory};
    std::vector<tal::archive::Piece> pieces;

    desk.make_folder("/T");
    desk.make_folder(Path{where}.parent().text());

    for (std::size_t at = 1; at <= pages; ++at) {
        const std::string page = "/T/" + std::to_string(at) + ".gif";

        desk.write_file(page, drawn(wide, wide * 3 / 2));
        pieces.push_back({Path{page}, Path{"strony/" + std::to_string(at) + ".gif"}});
    }

    if (!told.empty()) {
        desk.write_file("/T/ComicInfo.xml", told);
        pieces.push_back({Path{"/T/ComicInfo.xml"}, Path{"ComicInfo.xml"}});
    }

    if (pieces.empty()) {
        desk.write_file("/T/nic.txt", "n");
        pieces.push_back({Path{"/T/nic.txt"}, Path{"nic.txt"}});
    }

    (void)tal::wait(desk.loop, tal::archive::packed(Path{"/T/made.zip"}, tal::archive::Format::zip, pieces, files));
    tal::wait(desk.loop, desk.memory->move(Path{"/T/made.zip"}, Path{where}));
}

// Whether `where` is on the disk of `desk`.
bool on_disk(Desk& desk, const std::string& where) { return tal::wait(desk.loop, desk.memory->look(Path{where})).has_value(); }

// What the library `library` at /K recognizes of the entries of `folder`.
std::map<std::string, twa::Recognized> known_in(Desk& desk, const std::string& folder, const twa::Library& library) {
    twa::Recognition known{tal::Port<tal::fs::Files>{desk.memory}, Path{"/K"}, library};

    known.start(Path{folder}, tal::wait(desk.loop, desk.memory->list(Path{folder})), true);
    QUIETED(desk.loop);

    return known.all();
}

// A library of comics for `server` founded at /K.
twa::Library found(Desk& desk, Server server = Server::kavita) {
    twa::Library made;

    made.holding = Holding::comics;
    made.server = server;
    desk.make_folder("/K");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/K"}, made));

    return made;
}

// The target of `from` in what is recognized as `one`, or "-".
std::string goes(const twa::Recognized& one, const std::string& from) {
    for (const auto& [source, target] : one.inside)
        if (source == from) return target;

    return "-";
}

// The files under `folder` of the desk by their paths there, one under another, the library's own
// left out.
std::string laid(Desk& desk, const std::string& folder) {
    std::vector<std::string> all;
    std::string made;

    for (const tal::fs::Entry& one : tal::wait(desk.loop, desk.memory->walk(Path{folder})))
        if (one.type == tal::fs::Type::file && !one.where.within(Path{folder} / ".twa")) all.push_back(twa::under(Path{folder}, one.where));

    std::sort(all.begin(), all.end());

    for (const std::string& one : all) made += one + "\n";

    return made;
}

// The coming in of everything in /P into the library `library` at /K, weighed.
struct Coming {
    Coming(Desk& desk, const twa::Library& library, twa::Operation::Kind kind = twa::Operation::Kind::move) : files{desk.memory}, recognition(std::make_shared<twa::Recognition>(files, Path{"/K"}, library)) {
        const std::vector<tal::fs::Entry> entries = tal::wait(desk.loop, desk.memory->list(Path{"/P"}));

        recognition->start(Path{"/P"}, entries, true);
        intake = std::make_unique<twa::Intake>(files, Path{"/K"}, library, kind, Path{"/P"}, entries, twa::Options{}.vetting(), twa::Furnish{}, recognition);
        asked = intake->on<twa::ShelveAsked>([this](twa::ShelveAsked& what) { operation = queue.shelve(what.kind, what.files, what.shelving); });
        QUIETED(desk.loop);
    }

    // The item shown as `name`, or none.
    [[nodiscard]] std::optional<std::size_t> item(const std::string& name) const {
        for (std::size_t at = 0; at < intake->items().size(); ++at)
            if (!intake->items()[at].container && twa::comics_titled(intake->items()[at].known) == name) return at;

        return std::nullopt;
    }

    // The names of the items bound as `group`.
    [[nodiscard]] std::vector<std::string> bound(twa::Bound group) const {
        std::vector<std::string> made;

        for (std::size_t at = 0; at < intake->items().size(); ++at)
            if (intake->bound(at) == group) made.push_back(intake->items()[at].known.comics ? twa::comics_titled(intake->items()[at].known) : intake->items()[at].name);

        std::sort(made.begin(), made.end());

        return made;
    }

    tal::Port<tal::fs::Files> files;
    std::shared_ptr<twa::Recognition> recognition;
    std::unique_ptr<twa::Intake> intake;
    twa::Operations queue;
    std::shared_ptr<twa::Operation> operation;
    tal::Hook asked;
};

// The names `all`, one after another.
std::string listed(const std::vector<std::string>& all) {
    std::string made;

    for (const std::string& one : all) made += one + ";";

    return made;
}

// The flaws `all` by their numbers.
std::string said(const std::vector<twa::Flaw>& all) {
    std::string made;

    for (const twa::Flaw one : all) made += std::to_string(static_cast<int>(one)) + ";";

    return made;
}

// The examples of the founding card, one under another.
std::string shown(const twa::FoundingCard& card) {
    std::string made;

    for (const auto& [from, to] : card.examples()) made += from + " → " + to + "\n";

    return made;
}

}

// The names of comics read: volumes, issues, specials, a number that is the name of a series,
// ranges, fractions, what stands in brackets, a volume named only by its number in its folder.
TRIAL("Comics: names read") {
    const auto read = [](const std::string& name, const std::string& folder = {}) { return twa::comic_named(name, folder, 2026); };
    const auto said = [&read](const std::string& name, const std::string& folder = {}) {
        const Comic one = read(name, folder);

        return one.series + "|" + twa::number_said(one) + "|" + one.title;
    };

    SAME(said("Thorgal v03 - Trzech starców z krainy Aran"), std::string{"Thorgal|3|Trzech starców z krainy Aran"});
    SAME(said("Thorgal tom 05"), std::string{"Thorgal|5|"});
    SAME(said("Naruto_01"), std::string{"Naruto|1|"});
    SAME(said("thorgal_03_hq"), std::string{"thorgal|3|"});
    SAME(said("Thorgal 03 Trzech starców"), std::string{"Thorgal|3|Trzech starców"});
    SAME(said("Thorgal 3 Trzech starców", "Thorgal"), std::string{"Thorgal|3|Trzech starców"});
    SAME(said("thorgal5"), std::string{"thorgal|5|"});
    SAME(said("Area51", "Area51"), std::string{"Area51||"});
    SAME(said("Saga #001"), std::string{"Saga|#1|"});
    SAME(said("Saga SP01 - Szkicownik"), std::string{"Saga|SP1|Szkicownik"});
    SAME(said("Saga v02 #012"), std::string{"Saga|v2 #12|"});
    SAME(said("Berserk v07.5"), std::string{"Berserk|7.5|"});
    SAME(said("Bone v01-03"), std::string{"Bone|1-3|"});
    SAME(said("Golgo 13", "Golgo 13"), std::string{"Golgo 13||"});
    SAME(said("Golgo 13 v02", "Golgo 13"), std::string{"Golgo 13|2|"});
    SAME(said("03", "Thorgal"), std::string{"Thorgal|3|"});
    SAME(said("Akira v01 (2020) (Digital) [Grupa]"), std::string{"Akira|1|"});
    SAME(read("Akira v01 (2020)").year, std::optional<int>{2020});
    SAME(read("Daredevil {2019} #001").began, std::optional<int>{2019});
    SAME(said("Przygody małego Dżeka"), std::string{"Przygody małego Dżeka||"});

    // What the person typed or twa keeps comes back whole.
    for (const Comic& one : {volume("Thorgal", "3", "Trzech starców"), read("Saga v02 #012"), read("Golgo 13", "Golgo 13"), read("Daredevil {2019} #001"), read("Saga SP01 - Szkicownik")}) SAME(twa::comic_typed(twa::comic_written(one), 2026), one);

    OUGHT(!twa::comic_typed("", 2026) && !twa::comic_typed("Thorgal | abc | |", 2026) && !twa::comic_typed(" | 3 | |", 2026));
    SAME(twa::comic_typed("Thorgal 3", 2026), volume("Thorgal", "3"));
}

// What a ComicInfo.xml says goes before the name: whole, in part, with a volume that is the year
// its series began; a damaged one says nothing.
TRIAL("Comics: ComicInfo read") {
    const Comic named = twa::comic_named("thorgal_3", {}, 2026);
    const auto agreed = [&named](const std::string& fields) {
        const std::optional<twa::ComicTold> told = twa::comic_told(info(fields), 2026);

        return told ? twa::agreed(named, *told, false) : Comic{};
    };
    const Comic whole = agreed("<Series>Thorgal</Series><Volume>5</Volume><Title>Ponad Krainą Cieni</Title><Year>1990</Year>");

    SAME(whole.series, std::string{"Thorgal"});
    SAME(twa::number_said(whole), std::string{"5"});
    SAME(whole.title, std::string{"Ponad Krainą Cieni"});
    SAME(whole.year, std::optional<int>{1990});

    const Comic issue = agreed("<Series>Daredevil</Series><Number>1</Number><Volume>2019</Volume>");

    SAME(twa::number_said(issue), std::string{"#1"});
    SAME(issue.began, std::optional<int>{2019});
    SAME(twa::number_said(agreed("<Title>Trzech starców</Title>")), std::string{"3"});
    SAME(twa::number_said(agreed("<Series>Saga</Series><Number>1</Number><Format>Special</Format>")), std::string{"SP1"});
    OUGHT(!twa::comic_told("<ComicInfo><Series>Tho", 2026).has_value() && !twa::comic_told("nic", 2026).has_value());
}

// Where comics lie and what a series misses: the marks of volumes, issues and specials, a title
// with a digit left out, one alone, runs of what is missing, what is there twice.
TRIAL("Comics: the layout and the gaps") {
    const auto placed = [](const Comic& one, const std::string& folder) { return twa::comic_placed(one, folder).folder + "/" + twa::comic_placed(one, folder).stem; };

    SAME(placed(volume("Thorgal", "3", "Trzech starców"), "Thorgal"), std::string{"Thorgal/Thorgal v03 - Trzech starców"});
    SAME(placed(volume("Akira", "1", "Rozdział 7"), "Akira"), std::string{"Akira/Akira v01"});
    SAME(placed(twa::comic_named("Saga #1", {}, 2026), "Saga"), std::string{"Saga/Saga #001"});
    SAME(placed(twa::comic_named("Saga SP1 - Szkicownik", {}, 2026), "Saga"), std::string{"Saga/Saga SP01 - Szkicownik"});
    SAME(placed(twa::comic_named("Przygody", {}, 2026), "Przygody"), std::string{"Przygody/Przygody"});
    SAME(twa::comic_folder(twa::comic_named("Daredevil {2019} #1", {}, 2026), true), std::string{"Daredevil {2019}"});

    const twa::ComicGaps gaps = twa::comic_gaps({volume("T", "2"), volume("T", "3"), volume("T", "3"), volume("T", "7.5"), volume("T", "8-9")});

    SAME(gaps.volumes, (std::vector<std::pair<int, int>>{{1, 1}, {4, 7}}));
    SAME(gaps.repeated, std::vector<std::string>{"3"});
    SAME(twa::gaps_said(gaps), twa::said::comics::missing("1, 4–7"));
    SAME(twa::gap_said(ComicForm::volume, 4, 7), twa::said::comics::absent_volumes("4–7"));
    SAME(twa::numbers_said({volume("T", "1"), volume("T", "2"), volume("T", "4")}), twa::said::comics::volumes_of("1–2, 4"));
    OUGHT(twa::comic_gaps({volume("T", "1"), volume("T", "2")}).empty());
}

// Comics recognized: a folder of a series, a zip that is a comic and one that is not, a folder of
// scans, a damaged archive, one without pages, a PDF, a loner beside the volumes of a series, a
// comic named as one of a series the library has.
TRIAL("Comics: recognized") {
    Desk desk;
    const twa::Library shelf = found(desk);

    write_comic(desk, "/K/Thorgal/Thorgal v01.cbz", 2);
    write_comic(desk, "/P/thorgal skany/Thorgal 02.cbr", 3, info("<Series>Thorgal</Series><Volume>2</Volume><Title>Wyspa lodowych mórz</Title><Year>1991</Year>"));
    write_comic(desk, "/P/thorgal skany/Thorgal 03.cbz", 4);
    desk.write_file("/P/thorgal skany/cover.jpg", "c");
    write_comic(desk, "/P/Naruto 01.zip", 3);
    desk.make_folder("/P/program");
    desk.write_file("/T/a.txt", "a");
    write_comic(desk, "/P/program.zip", 0);
    desk.make_folder("/P/skan_017");

    for (const char* one : {"1.jpg", "2.jpg", "3.jpg"}) desk.write_file("/P/skan_017/" + std::string{one}, "j");

    desk.write_file("/P/Popsuty 01.cbz", "PK\x03\x04 nic");
    write_comic(desk, "/P/Pusty 01.cbz", 0);
    desk.write_file("/P/Bez archiwum 01.cbr", "to nie jest archiwum");
    desk.write_file("/P/Zamknięty 01.cbr", "Rar!\x1a\x07 nic");
    write_comic(desk, "/P/Thorgal - Łucznicy.cbz", 2);
    write_comic(desk, "/P/Saga/Saga #001.cbz", 1);
    write_comic(desk, "/P/Saga/Szkicownik.cbz", 1);

    const std::map<std::string, twa::Recognized> known = known_in(desk, "/P", shelf);
    const twa::Recognized& series = known.at("thorgal skany");

    SAME(series.standing, Standing::moving);
    SAME(series.name.title, std::string{"Thorgal"});
    SAME(series.length, twa::said::comics::volumes(2, "2"));
    SAME(series.format, std::string{"CBZ"});
    SAME(goes(series, "/P/thorgal skany/Thorgal 02.cbr"), std::string{"Thorgal/Thorgal v02 - Wyspa lodowych mórz.cbz"});
    SAME(goes(series, "/P/thorgal skany/Thorgal 03.cbz"), std::string{"Thorgal/Thorgal v03.cbz"});
    SAME(goes(series, "/P/thorgal skany/cover.jpg"), std::string{"Thorgal/cover.jpg"});
    SAME(known.at("Naruto 01.zip").target, std::string{"Naruto/Naruto v01.cbz"});
    SAME(known.at("Naruto 01.zip").length, twa::said::comics::pages(3, "3"));
    SAME(known.at("program.zip").standing, Standing::unknown);
    SAME(known.at("program").standing, Standing::unknown);
    SAME(known.at("skan_017").standing, Standing::deciding);
    OUGHT(known.at("skan_017").target.empty());
    SAME(known.at("Popsuty 01.cbz").standing, Standing::deciding);
    OUGHT(known.at("Popsuty 01.cbz").comics->all.front().broken && known.at("Pusty 01.cbz").comics->all.front().broken);
    SAME(known.at("Bez archiwum 01.cbr").standing, Standing::moving);

    // Without libarchive a RAR goes by its name alone.
    SAME(known.at("Zamknięty 01.cbr").target, std::string{"Zamknięty/Zamknięty v01.cbr"});
    SAME(known.at("Thorgal - Łucznicy.cbz").standing, Standing::deciding);
    SAME(known.at("Thorgal - Łucznicy.cbz").comics->all.front().comic.series, std::string{"Thorgal"});
    SAME(known.at("Saga").standing, Standing::deciding);
    SAME(goes(known.at("Saga"), "/P/Saga/Szkicownik.cbz"), std::string{"Saga/Saga.cbz"});

    for (const auto& [name, one] : known)
        if (one.standing != Standing::unknown) SAME(twa::recognized_read(twa::recognized_saved(one)).value_or(twa::Recognized{}), one);
}

// The folder of a series found whatever its case and marks; two series of one name told apart by
// the years they began in, the one there read out of a comic in it when its name does not say.
TRIAL("Comics: the folder of a series") {
    Desk desk;
    const twa::Library shelf = found(desk);

    write_comic(desk, "/K/Żółw/Żółw v01.cbz", 1);
    write_comic(desk, "/K/Daredevil/Daredevil #001.cbz", 1, info("<Series>Daredevil</Series><Number>1</Number><Volume>1998</Volume>"));
    write_comic(desk, "/P/ZOLW 02.cbz", 1);
    write_comic(desk, "/P/zolw 4 pod gore.cbz", 1);
    write_comic(desk, "/P/dd1.cbz", 1, info("<Series>Daredevil</Series><Number>1</Number><Volume>2019</Volume>"));
    write_comic(desk, "/P/dd2.cbz", 1, info("<Series>Daredevil</Series><Number>2</Number><Volume>1998</Volume>"));

    const std::map<std::string, twa::Recognized> known = known_in(desk, "/P", shelf);

    SAME(known.at("ZOLW 02.cbz").target, std::string{"Żółw/Żółw v02.cbz"});
    SAME(known.at("zolw 4 pod gore.cbz").target, std::string{"Żółw/Żółw v04 - pod gore.cbz"});
    SAME(known.at("dd1.cbz").target, std::string{"Daredevil {2019}/Daredevil {2019} #001.cbz"});
    SAME(known.at("dd2.cbz").target, std::string{"Daredevil/Daredevil #002.cbz"});

    for (const auto& [name, one] : known_in(desk, "/K", shelf)) SAME(one.standing, Standing::placed);
}

// Comics carried in: the new ones of a series are one item, from however many files; undone, all is
// where it was; then everything in the library is in its place, for both servers.
TRIAL("Comics: a series carried in and undone") {
    for (const Server server : twa::servers_of(Holding::comics)) {
        Desk desk;
        const twa::Library shelf = found(desk, server);

        write_comic(desk, "/P/Thorgal 1.cbz", 2);
        write_comic(desk, "/P/Thorgal 2.cbz", 2);
        write_comic(desk, "/P/reszta/Thorgal tom 3.cbz", 2);
        desk.write_file("/P/reszta/czytaj.txt", "junk");
        write_comic(desk, "/P/Dżek.zip", 2);

        const std::string before = laid(desk, "/P");
        Coming coming{desk, shelf};
        const std::string series = "Thorgal · " + twa::said::comics::volumes_of("1–3");

        SAME(listed(coming.bound(twa::Bound::coming)), listed({"Dżek", series}));
        SAME(coming.intake->chosen(), std::size_t{2});
        SAME(coming.intake->left(), std::size_t{0});

        coming.intake->run();
        QUIETED(desk.loop);
        OUGHT(coming.operation != nullptr && coming.operation->stage() == twa::Stage::done);
        SAME(laid(desk, "/K"), std::string{"Dżek/Dżek.cbz\nThorgal/Thorgal v01.cbz\nThorgal/Thorgal v02.cbz\nThorgal/Thorgal v03.cbz\n"});
        OUGHT(!on_disk(desk, "/P/reszta"));

        for (const auto& [name, one] : known_in(desk, "/K", shelf)) SAME(one.standing, Standing::placed);

        const std::shared_ptr<twa::Operation> undoing = coming.queue.replay(twa::Operation::Kind::undo, coming.files, coming.operation->traces(), "undo");

        QUIETED(desk.loop);
        SAME(undoing->stage(), twa::Stage::done);
        SAME(laid(desk, "/P"), before);
        OUGHT(!on_disk(desk, "/K/Thorgal") && !on_disk(desk, "/K/Dżek"));
    }
}

// A volume the library has: larger pages are proposed to replace it, smaller ones to be passed, the
// same bytes thrown away; each of the answers does what it says, the new ones of the series going
// in apart.
TRIAL("Comics: a volume that is there") {
    const auto carried = [](std::optional<Settling> settling, int wide, Settling proposed) {
        Desk desk;
        const twa::Library shelf = found(desk);

        write_comic(desk, "/K/Thorgal/Thorgal v01 - Zdradzona.cbr", 2, {}, 100);
        write_comic(desk, "/P/thorgal/Thorgal 1.cbz", 2, {}, wide);
        write_comic(desk, "/P/thorgal/Thorgal 2.cbz", 2);

        Coming coming{desk, shelf};
        const std::string one = "Thorgal · " + twa::said::comics::volume("1") + " – Zdradzona";

        SAME(listed(coming.bound(twa::Bound::clash)), listed({one}));
        SAME(listed(coming.bound(twa::Bound::coming)), listed({"Thorgal · " + twa::said::comics::volume("2")}));

        const std::optional<std::size_t> item = coming.item(one);

        OUGHT(item.has_value());

        if (!item) return std::string{};

        SAME(coming.intake->items()[*item].clash->settling, proposed);

        if (settling) coming.intake->settle(*item, *settling);

        QUIETED(desk.loop);
        coming.intake->run();
        QUIETED(desk.loop);

        return laid(desk, "/K") + "|" + laid(desk, "/P");
    };

    SAME(carried(std::nullopt, 200, Settling::replace), std::string{"Thorgal/Thorgal v01 - Zdradzona.cbz\nThorgal/Thorgal v02.cbz\n|"});
    SAME(carried(Settling::both, 200, Settling::replace), std::string{"Thorgal/Thorgal v01 - Zdradzona (2).cbz\nThorgal/Thorgal v01 - Zdradzona.cbr\nThorgal/Thorgal v02.cbz\n|"});
    SAME(carried(std::nullopt, 50, Settling::skip), std::string{"Thorgal/Thorgal v01 - Zdradzona.cbr\nThorgal/Thorgal v02.cbz\n|thorgal/Thorgal 1.cbz\n"});
    SAME(carried(Settling::discard, 50, Settling::skip), std::string{"Thorgal/Thorgal v01 - Zdradzona.cbr\nThorgal/Thorgal v02.cbz\n|"});
    SAME(carried(std::nullopt, 100, Settling::discard), std::string{"Thorgal/Thorgal v01 - Zdradzona.cbr\nThorgal/Thorgal v02.cbz\n|"});
}

// A comic whose name says nothing is named by hand, one of several keeps its number; copied, what
// it came from stays; its file saying otherwise, the review keeps to the name given.
TRIAL("Comics: named by hand") {
    Desk desk;
    const twa::Library shelf = found(desk);

    write_comic(desk, "/K/Thorgal/Thorgal v01.cbz", 1);
    write_comic(desk, "/P/Thorgal - Łucznicy.cbz", 1, info("<Title>Łucznicy</Title>"));
    write_comic(desk, "/P/a/Naurto 1.cbz", 1);
    write_comic(desk, "/P/a/Naurto 2.cbz", 1);

    Coming coming{desk, shelf, twa::Operation::Kind::copy};
    const std::optional<std::size_t> series = coming.item("Naurto · " + twa::said::comics::volumes_of("1–2"));

    OUGHT(series.has_value() && coming.bound(twa::Bound::deciding).size() == 1);

    if (!series) return;

    for (std::size_t at = 0; at < coming.intake->items().size(); ++at)
        if (coming.intake->bound(at) == twa::Bound::deciding) OUGHT(!coming.intake->name(at, "Thorgal | x | |") && coming.intake->name(at, "Thorgal | 9 | Łucznicy | 1985"));

    OUGHT(coming.intake->name(*series, "Naruto |"));
    QUIETED(desk.loop);
    coming.intake->run();
    QUIETED(desk.loop);
    SAME(laid(desk, "/K"), std::string{"Naruto/Naruto v01.cbz\nNaruto/Naruto v02.cbz\nThorgal/Thorgal v01.cbz\nThorgal/Thorgal v09 - Łucznicy.cbz\n"});
    SAME(laid(desk, "/P"), std::string{"Thorgal - Łucznicy.cbz\na/Naurto 1.cbz\na/Naurto 2.cbz\n"});

    for (const auto& [name, one] : known_in(desk, "/K", shelf)) SAME(one.standing, Standing::placed);
}

// A coming in of comics cut short is finished from the log the library keeps.
TRIAL("Comics: a coming in cut short finished") {
    Desk desk;
    const tal::Port<tal::fs::Files> slow{desk.slow};
    const twa::Library shelf = found(desk);

    for (const char* one : {"1", "2", "3"}) write_comic(desk, "/P/thorgal/Thorgal " + std::string{one} + ".cbz", 1);

    Coming coming{desk, shelf};
    std::optional<twa::Operation::Shelving> steps;
    const tal::Hook heard = coming.intake->on<twa::ShelveAsked>([&steps](twa::ShelveAsked& what) { steps = what.shelving; });

    coming.asked = tal::Hook{};
    coming.intake->run();
    QUIETED(desk.loop);
    OUGHT(steps.has_value());

    if (!steps) return;

    auto queue = std::make_shared<twa::Operations>();

    desk.slow->freeze();
    (void)queue->shelve(twa::Operation::Kind::move, slow, *steps);

    for (int turns = 0; turns < 60 && !on_disk(desk, "/K/Thorgal/Thorgal v01.cbz"); ++turns) {
        desk.slow->thaw();
        desk.slow->freeze();
        QUIETED(desk.loop);
    }

    queue = std::make_shared<twa::Operations>();
    desk.slow->thaw();
    QUIETED(desk.loop);

    const std::optional<twa::TidyLog> log = tal::wait(desk.loop, twa::pending_tidy(slow, Path{"/K"}));

    SAME(laid(desk, "/K"), std::string{"Thorgal/Thorgal v01.cbz\n"});
    OUGHT(log.has_value());

    if (!log) return;

    (void)queue->finish(twa::Operation::Kind::finish, slow, Path{"/K"}, std::make_shared<twa::TidyLog>(*log));
    QUIETED(desk.loop);
    SAME(laid(desk, "/K"), std::string{"Thorgal/Thorgal v01.cbz\nThorgal/Thorgal v02.cbz\nThorgal/Thorgal v03.cbz\n"});
    OUGHT(!on_disk(desk, "/P/thorgal"));
}

// The review of a library of comics: what a series misses and holds twice, a damaged archive, a
// name out of the layout, put right; each only as far as it is reported.
TRIAL("Comics: a library of them reviewed") {
    Desk desk;
    twa::Library shelf = found(desk);
    const tal::Port<tal::fs::Files> files{desk.memory};

    write_comic(desk, "/K/Thorgal/Thorgal v02.cbz", 1);
    write_comic(desk, "/K/Thorgal/thorgal5.cbz", 1);
    write_comic(desk, "/K/Naruto/Naruto v01.cbz", 1);
    write_comic(desk, "/K/Naruto/Naruto v01 (2).cbz", 1);
    write_comic(desk, "/K/Akira/Akira v01.cbz", 1);
    desk.make_folder("/K/Bone");
    desk.write_file("/K/Bone/Bone v01.cbz", "PK\x03\x04 nic");
    write_comic(desk, "/K/luzem 3.cbz", 1);

    const auto flaws = [&](const twa::Intake& review, const std::string& name) {
        for (const twa::Intake::Item& one : review.items())
            if (one.name == name) return said(one.flaws);

        return std::string{"-"};
    };

    twa::Intake review{files, Path{"/K"}, shelf, twa::Options{}.vetting(), {}, {}, {}};

    QUIETED(desk.loop);
    SAME(flaws(review, "Thorgal"), said({twa::Flaw::misplaced, twa::Flaw::uneven}));
    SAME(flaws(review, "Naruto"), said({twa::Flaw::uneven}));
    SAME(flaws(review, "Bone"), said({twa::Flaw::broken}));
    SAME(flaws(review, "Akira"), said({}));
    SAME(review.chosen(), std::size_t{2});

    twa::Operations queue;
    const tal::Hook asked = review.on<twa::ShelveAsked>([&](twa::ShelveAsked& what) { (void)queue.shelve(what.kind, what.files, what.shelving); });

    review.run();
    QUIETED(desk.loop);
    OUGHT(on_disk(desk, "/K/Thorgal/Thorgal v05.cbz") && on_disk(desk, "/K/Thorgal/Thorgal v02.cbz") && on_disk(desk, "/K/luzem/luzem v03.cbz") && on_disk(desk, "/K/Naruto/Naruto v01 (2).cbz"));

    shelf.reports.albums = false;
    shelf.reports.broken = false;

    // The disk in memory keeps the days of folders, by which what was seen is known to have
    // changed.
    tal::wait(desk.loop, desk.memory->remove(Path{"/K/.twa/seen.json"}));

    twa::Intake quiet{files, Path{"/K"}, shelf, twa::Options{}.vetting(), {}, {}, {}};

    QUIETED(desk.loop);

    for (std::size_t at = 0; at < quiet.items().size(); ++at) OUGHT(quiet.bound(at) == twa::Bound::fine);
}

// The folder card of a library of comics: the series with what they miss, then in the folder of one
// a row for the volumes it misses, passed by the cursor, not counted nor marked, gone in another
// order and under a filter.
TRIAL("Comics: the folder card of a library") {
    Desk desk;
    tal::testing::Scene scene{{.screen = {150, 20}}};
    tal::Document document{scene.time()};

    (void)found(desk);
    write_comic(desk, "/K/Thorgal/Thorgal v02 - Wyspa.cbz", 2);
    write_comic(desk, "/K/Thorgal/Thorgal v03.cbz", 2);
    write_comic(desk, "/K/Thorgal/Thorgal v06.cbz", 2);
    write_comic(desk, "/K/Akira/Akira.cbz", 2);

    const auto card = std::make_shared<twa::FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/K"});

    (void)document.children().add(card->viewed());
    scene.show(document);
    QUIETED(desk.loop);
    scene.wait(0ms);


    for (const std::string& one : {twa::said::comics::column(), twa::said::comics::number(), std::string{"!"}, twa::said::comics::volumes(3, "3") + " · "}) OUGHT(scene.where(one).has_value());

    card->go(Path{"/K/Thorgal"});
    QUIETED(desk.loop);
    scene.wait(0ms);
    OUGHT(scene.where(twa::said::comics::absent_volume("1")).has_value() && scene.where(twa::said::comics::absent_volumes("4–5")).has_value());
    SAME(listed(card->names()), listed({"..", "", "Thorgal v02 - Wyspa.cbz", "Thorgal v03.cbz", "", "Thorgal v06.cbz"}));
    SAME(card->count(), std::size_t{3});

    card->set_cursor(0);
    card->set_cursor(1);
    SAME(card->cursor(), std::size_t{2});
    card->set_cursor(1);
    SAME(card->cursor(), std::size_t{0});
    card->set_cursor(3);
    card->set_cursor(4);
    SAME(card->cursor(), std::size_t{5});
    card->select_all(true);
    SAME(card->marked().size(), std::size_t{3});

    card->sort(twa::Sorting{twa::Order::series, true});
    QUIETED(desk.loop);
    SAME(listed(card->names()), listed({"..", "Thorgal v06.cbz", "", "Thorgal v03.cbz", "Thorgal v02 - Wyspa.cbz", ""}));

    card->sort(twa::Sorting{twa::Order::size, false});
    QUIETED(desk.loop);
    SAME(card->names().size(), std::size_t{4});
}

// The card that founds a library guesses comics where they prevail, offers their servers, Kavita
// first, says to keep `.twa` out, and shows how names will look.
TRIAL("Comics: a library founded") {
    Desk desk;

    write_comic(desk, "/K/thorgal5.cbr", 1);
    write_comic(desk, "/K/thorgal6.cbr", 1);

    const auto card = std::make_shared<twa::FoundingCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/K"});

    QUIETED(desk.loop);
    SAME(card->library().holding, Holding::comics);
    SAME(card->library().server, Server::kavita);
    SAME(shown(*card), std::string{"thorgal5.cbr → thorgal/thorgal v05.cbz\nthorgal6.cbr → thorgal/thorgal v06.cbz\n"});

    tal::testing::Scene scene{{.screen = {120, 50}}};
    tal::Document document{scene.time()};

    (void)document.children().add(card->viewed());
    scene.show(document);
    scene.wait(0ms);

    for (const std::string& one : {twa::said::library::comics(), std::string{"Kavita"}, std::string{"Komga"}, twa::said::library::layout_komga(), twa::said::library::report_broken()}) OUGHT(scene.where(one).has_value());

    OUGHT(!scene.where("Jellyfin").has_value() && !scene.where(twa::said::library::choosing()).has_value());
    card->found_as_chosen();
    QUIETED(desk.loop);

    const twa::Shelf shelf = tal::wait(desk.loop, twa::shelf_at(tal::Port<tal::fs::Files>{desk.memory}, Path{"/K"}));

    SAME(shelf.found, twa::Found::library);
    SAME(shelf.library.holding, Holding::comics);
}
