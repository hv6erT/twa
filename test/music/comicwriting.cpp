#include <algorithm>
#include <chrono>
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
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/scene.hpp"
#include "tal/text.hpp"

#include "tal/testing.hpp"

#include "comiccard.hpp"
#include "comiceditions.hpp"
#include "comicfiles.hpp"
#include "comics.hpp"
#include "comicshelf.hpp"
#include "desk.hpp"
#include "folder.hpp"
#include "founding.hpp"
#include "intake.hpp"
#include "item.hpp"
#include "itempane.hpp"
#include "library.hpp"
#include "operations.hpp"
#include "options.hpp"
#include "said.hpp"
#include "samples.hpp"
#include "stepping.hpp"

// What twa writes of comics: their ComicInfo.xml by the name they have in a library and by what the
// sources know, archives of other kinds and folders of scans turned into CBZ, as they come in, are
// reviewed or shown by their card; what they were made from kept in the library's trash and taken
// back from there byte for byte.

using namespace std::chrono_literals;

using tal::Path;
using tal::archive::Format;
using twa::Comic;
using twa::ComicChange;
using twa::ComicEdition;
using twa::ComicField;
using twa::ComicForm;
using twa::ComicTold;
using twa::ComicVolume;
using twa::Holding;
using twa::Operation;
using twa::Server;
using twa::Standing;
using twa::trial::Desk;
using twa::trial::info;
using twa::trial::members_of;
using twa::trial::write_comic;

namespace {

// A comic of `series`, of the form `form` and the number `number`, titled `title`.
Comic comic_of(const std::string& series, ComicForm form, const std::string& number, const std::string& title = {}) {
    Comic made;

    made.series = series;
    made.form = form;
    made.number = number;
    made.title = title;

    return made;
}

// `told` a field a word: "series=Thorgal volume=3".
std::string said(const ComicTold& told) {
    std::string made;

    for (const ComicChange& one : twa::comic_changes(ComicTold{}, told)) made += (made.empty() ? "" : " ") + std::to_string(static_cast<int>(one.field)) + "=" + one.as;

    return made;
}

// The text of the file `where` on the desk, or "-" when it is not there.
std::string text_at(Desk& desk, const std::string& where) {
    const std::optional<tal::Bytes> read = tal::wait(desk.loop, desk.memory->read(Path{where}));

    return read ? tal::text::of(*read) : std::string{"-"};
}

// Whether `where` is on the disk of `desk`.
bool on_disk(Desk& desk, const std::string& where) { return tal::wait(desk.loop, desk.memory->look(Path{where})).has_value(); }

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

// The files of the library at /K kept in its trash under a name that ends with `ending`.
std::vector<Path> trashed(Desk& desk, const std::string& ending) {
    std::vector<Path> made;

    try {
        for (const tal::fs::Entry& one : tal::wait(desk.loop, desk.memory->list(twa::library_trash(Path{"/K"}))))
            if (std::string{one.where.name()}.ends_with("-was-" + ending)) made.push_back(one.where);
    } catch (const tal::Trouble&) {
    }

    return made;
}

// What the ComicInfo.xml of the comic at `where` says.
ComicTold told_at(Desk& desk, const std::string& where) { return tal::wait(desk.loop, twa::comic_info(tal::Port<tal::fs::Files>{desk.memory}, Path{where}, 2026)).value_or(ComicTold{}); }

// `members` (`members_of`) without the line of ComicInfo.xml.
std::string pages_in(const std::string& members) { return members.starts_with("ComicInfo.xml ") ? members.substr(members.find('\n') + 1) : members; }

// A library of comics for `server` founded at /K, that writes descriptions (`writing`) and turns
// other archives into CBZ (`converting`).
twa::Library found(Desk& desk, Server server, bool writing, bool converting) {
    twa::Library made;

    made.holding = Holding::comics;
    made.server = server;
    made.retag = writing;
    made.convert = converting;
    desk.make_folder("/K");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/K"}, made));

    return made;
}

// The coming in of everything in /P into the library `library` at /K, weighed.
struct Coming {
    Coming(Desk& on, const twa::Library& library, Operation::Kind kind) : desk(on), files{desk.memory}, recognition(std::make_shared<twa::Recognition>(files, Path{"/K"}, library)) {
        const std::vector<tal::fs::Entry> entries = tal::wait(desk.loop, desk.memory->list(Path{"/P"}));

        recognition->start(Path{"/P"}, entries, true);
        intake = std::make_shared<twa::Intake>(files, Path{"/K"}, library, kind, Path{"/P"}, entries, twa::Options{}.vetting(), twa::Furnish{}, recognition);
        asked = intake->on<twa::ShelveAsked>([this](twa::ShelveAsked& what) {
            steps = what.shelving;
            operation = queue.shelve(what.kind, what.files, what.shelving);
        });
        QUIETED(desk.loop);
    }

    // Carries in what is chosen.
    void run() {
        intake->run();
        QUIETED(desk.loop);
        OUGHT(operation != nullptr && operation->stage() == twa::Stage::done);
    }

    // Takes back what was carried in.
    void undo() {
        const std::shared_ptr<Operation> made = queue.replay(Operation::Kind::undo, files, operation->traces(), "");

        QUIETED(desk.loop);
        SAME(made->stage(), twa::Stage::done);
    }

    Desk& desk;
    tal::Port<tal::fs::Files> files;
    std::shared_ptr<twa::Recognition> recognition;
    std::shared_ptr<twa::Intake> intake;
    twa::Operations queue;
    std::shared_ptr<Operation> operation;
    Operation::Shelving steps;
    tal::Hook asked;
};

// The lines `all`, one under another.
std::string joined(const std::vector<std::string>& all) {
    std::string made;

    for (const std::string& one : all) made += one + "\n";

    return made;
}

}

// ComicInfo.xml written anew: a whole one where there was none or a broken one, each field where
// the schema wants it, one emptied taken out, what twa does not know left as it was.
TRIAL("Comics written: ComicInfo.xml") {
    const std::vector<ComicChange> changes{{ComicField::series, "", "Thorgal"}, {ComicField::volume, "", "3"}, {ComicField::title, "", "Wilk & owca"}};
    const std::string fresh = twa::comic_info_written({}, changes);

    OUGHT(fresh.find("<Title>Wilk &amp; owca</Title>") < fresh.find("<Series>Thorgal</Series>") && fresh.find("<Series>") < fresh.find("<Volume>3</Volume>"));
    SAME(said(twa::comic_told(fresh, 2026).value_or(ComicTold{})), std::string{"0=Wilk & owca 1=Thorgal 3=3"});
    SAME(twa::comic_info_written("<ComicInfo><Series>x", changes), fresh);

    const std::string held = info("<Series>Thorgal</Series><Number>3</Number><Summary>Coś</Summary><Genre>Fantasy</Genre><Pages><Page Image=\"0\" Type=\"FrontCover\"/></Pages>");
    const std::string after = twa::comic_info_written(held, {{ComicField::number, "3", ""}, {ComicField::volume, "", "3"}, {ComicField::writer, "", "Van Hamme"}, {ComicField::translator, "", "W. Birek"}, {ComicField::format, "", "special"}});

    for (const std::string& one : {std::string{"<Summary>Coś</Summary>"}, std::string{"<Page Image=\"0\" Type=\"FrontCover\""}, std::string{"<Format>Special</Format>"}, std::string{"xmlns:xsi"}}) OUGHT(after.find(one) != std::string::npos);

    OUGHT(after.find("<Number>") == std::string::npos);
    OUGHT(after.find("<Volume>") < after.find("<Summary>") && after.find("<Summary>") < after.find("<Writer>") && after.find("<Writer>") < after.find("<Translator>") && after.find("<Translator>") < after.find("<Genre>") &&
          after.find("<Format>") < after.find("<Pages>"));

    const std::vector<ComicChange> kept{{ComicField::year, "", "1985"}, {ComicField::reading, "No", "YesAndRightToLeft"}};

    SAME(twa::changes_kept(twa::changes_saved(kept)), kept);
    SAME(twa::told_kept(twa::told_saved(twa::comic_told(after, 2026).value())), twa::comic_told(after, 2026).value());
}

// The number by the server: a volume of its own for Kavita, a number for Komga, which would put a
// volume after the name of the series; and what is written so is read back as the same comic.
TRIAL("Comics written: the number for each server") {
    const Comic volume = comic_of("Thorgal", ComicForm::volume, "3", "Trzech starców");
    Comic issue = comic_of("Daredevil", ComicForm::issue, "12");
    const Comic special = comic_of("Saga", ComicForm::special, "1");
    ComicTold numbered;

    numbered.number = "03";
    issue.began = 2019;

    SAME(said(twa::told_as(volume, {}, Server::kavita)), std::string{"0=Trzech starców 1=Thorgal 3=3"});
    SAME(said(twa::told_as(volume, {}, Server::komga)), std::string{"0=Trzech starców 1=Thorgal 2=3"});
    SAME(said(twa::told_as(volume, numbered, Server::komga)), std::string{"0=Trzech starców 1=Thorgal 2=03"});
    SAME(said(twa::told_as(volume, numbered, Server::kavita)), std::string{"0=Trzech starców 1=Thorgal 3=3"});
    SAME(said(twa::told_as(issue, {}, Server::kavita)), std::string{"1=Daredevil 2=12 3=2019"});
    SAME(said(twa::told_as(special, {}, Server::komga)), std::string{"1=Saga 2=1 4=special"});
    SAME(said(twa::told_as(comic_of("Dżek", ComicForm::alone, ""), {}, Server::kavita)), std::string{"1=Dżek"});

    for (const Server server : {Server::kavita, Server::komga})
        for (const Comic& one : {volume, issue, special, comic_of("Dżek", ComicForm::alone, ""), comic_of("Naruto", ComicForm::volume, "10")}) {
            const twa::ComicPlace place = twa::comic_placed(one, twa::comic_folder(one, one.began.has_value()));
            const Comic named = twa::comic_named(place.stem, place.folder, 2026);
            const Comic back = twa::agreed(named, twa::told_as(one, {}, server), twa::volume_marked(place.stem));

            SAME(twa::comic_placed(back, twa::comic_folder(back, back.began.has_value())), place);
            SAME(back.title, one.title);
        }
}

// What the sources add: only what the file does not say; the publisher, the translator, the year
// and the language of one edition, where the file has its title or the person chose it; nothing
// that Comic Vine alone knows.
TRIAL("Comics written: what the sources add") {
    ComicEdition polish;

    polish.source = "bn-comics";
    polish.title = "Thorgal";
    polish.language = "pl";
    polish.people.writers = {"Jean Van Hamme"};
    polish.people.artists = {"Grzegorz Rosiński"};
    polish.volumes = {ComicVolume{ComicForm::volume, "3", "Trzech starców", 1989, "Orbita", {}}, ComicVolume{ComicForm::volume, "3", "Trzech starców", 2008, "Egmont", {}}, ComicVolume{ComicForm::volume, "4", "Czarna galera", 1989, "Orbita", {}}};

    ComicEdition vine;

    vine.source = "comicvine";
    vine.title = "Thorgal";
    vine.volumes = {ComicVolume{ComicForm::issue, "9", "The Archers", 1985, "Le Lombard", {}}};

    const std::vector<const ComicEdition*> known{&polish, &vine};
    ComicTold told;

    told.title = "Czarna galera";
    told.writer = "J. V. H.";

    const auto made = [&](const Comic& one, const ComicTold& says, bool chosen) { return said(twa::comic_described(one, says, Server::komga, known, chosen)); };

    SAME(made(comic_of("Thorgal", ComicForm::volume, "4", "Czarna galera"), told, false), std::string{"0=Czarna galera 1=Thorgal 2=4 5=1989 6=J. V. H. 7=Grzegorz Rosiński 9=Orbita 10=pl"});
    SAME(made(comic_of("Thorgal", ComicForm::volume, "4", "Czarna galera"), {}, false), std::string{"0=Czarna galera 1=Thorgal 2=4 6=Jean Van Hamme 7=Grzegorz Rosiński"});
    SAME(made(comic_of("Thorgal", ComicForm::volume, "3", "Trzech starców"), {}, true), std::string{"0=Trzech starców 1=Thorgal 2=3 6=Jean Van Hamme 7=Grzegorz Rosiński 10=pl"});
    SAME(made(comic_of("Thorgal", ComicForm::volume, "9", "The Archers"), {}, true), std::string{"1=Thorgal 2=9 6=Jean Van Hamme 7=Grzegorz Rosiński"});

    told = ComicTold{};
    told.title = "The Archers";
    SAME(made(comic_of("Thorgal", ComicForm::volume, "9", "The Archers"), told, false), std::string{"0=The Archers 1=Thorgal 2=9 6=Jean Van Hamme 7=Grzegorz Rosiński"});

    ComicEdition drawn;

    drawn.source = "anilist-manga";
    drawn.manga = true;
    drawn.country = "JP";
    drawn.people.authors = {"Masashi Kishimoto"};
    SAME(said(twa::comic_described(comic_of("Naruto", ComicForm::volume, "1"), {}, Server::kavita, {&drawn}, false)), std::string{"1=Naruto 3=1 6=Masashi Kishimoto 11=YesAndRightToLeft"});
    drawn.country = "KR";
    SAME(said(twa::comic_described(comic_of("Naruto", ComicForm::volume, "1"), {}, Server::kavita, {&drawn}, false)), std::string{"1=Naruto 3=1 6=Masashi Kishimoto"});
}

// A CBZ written: the pages of any archive as they were, in their order, the description first and
// in place of the one there was, the comment of a zip kept; scans in the order they are read, under
// their folders. What is damaged leaves nothing behind.
TRIAL("Comics written: a CBZ") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};
    const auto wrote = [&](const std::string& from, const std::string& to, std::vector<ComicChange> says) {
        try {
            tal::wait(desk.loop, twa::write_cbz(files, Path{from}, Path{to}, std::move(says)));
        } catch (const tal::Trouble&) {
            return false;
        }

        return true;
    };
    const std::vector<ComicChange> says{{ComicField::series, "", "Thorgal"}};

    write_comic(desk, "/P/a.cbt", 12, info("<Series>x</Series><Summary>s</Summary>"), 100, Format::tar);
    desk.make_folder("/W");
    OUGHT(wrote("/P/a.cbt", "/W/a.cbz", says));
    SAME(text_at(desk, "/W/a.cbz").substr(0, 4), std::string{"PK\x03\x04"});
    OUGHT(members_of(desk, "/W/a.cbz").starts_with("ComicInfo.xml "));

    std::string was = members_of(desk, "/P/a.cbt");

    was.erase(was.find("ComicInfo.xml "));
    SAME(pages_in(members_of(desk, "/W/a.cbz")), was);
    SAME(said(told_at(desk, "/W/a.cbz")), std::string{"1=Thorgal"});

    OUGHT(wrote("/P/a.cbt", "/W/b.cbz", {}));
    SAME(members_of(desk, "/W/b.cbz"), members_of(desk, "/P/a.cbt"));

    // The comment some programs keep what they know in.
    std::string commented = text_at(desk, "/W/b.cbz");

    commented[commented.size() - 2] = 5;
    desk.write_file("/W/c.cbz", commented + "uwaga");
    OUGHT(wrote("/W/c.cbz", "/W/d.cbz", says));
    OUGHT(text_at(desk, "/W/d.cbz").ends_with(std::string{"\x05\x00", 2} + "uwaga"));
    SAME(pages_in(members_of(desk, "/W/d.cbz")), was);

    std::string broken = commented;

    broken[broken.find("GIF89a") + 3] = 'X';
    desk.write_file("/W/e.cbz", broken);
    OUGHT(!wrote("/W/e.cbz", "/W/f.cbz", says) && !wrote("/W/brak.cbz", "/W/f.cbz", says) && !wrote("/W/a.cbz", "/W/b.cbz", says));

    desk.make_folder("/P/skan");

    for (const char* one : {"10", "2", "1"}) desk.write_file("/P/skan/" + std::string{one} + ".jpg", one);

    desk.make_folder("/P/skan/dodatki");
    desk.write_file("/P/skan/dodatki/okladka.png", "o");
    desk.write_file("/P/skan/opis.txt", "t");
    OUGHT(wrote("/P/skan", "/W/s.cbz", {}));

    std::string names = members_of(desk, "/W/s.cbz");

    OUGHT(names.starts_with("1.jpg ") && names.find("\n2.jpg ") < names.find("\n10.jpg ") && names.find("\ndodatki/okladka.png ") != std::string::npos && names.find("opis") == std::string::npos);
    SAME(laid(desk, "/W"), std::string{"a.cbz\nb.cbz\nc.cbz\nd.cbz\ne.cbz\ns.cbz\n"});
}

// Comics coming into a library that writes descriptions and turns other archives into CBZ: copied,
// what they came from stays and the trash gets nothing; moved, it goes into the library's trash.
// Undone, all is as it was byte for byte; done again, it is written again. A PDF goes as it is.
TRIAL("Comics written: carried in and taken back") {
    for (const Operation::Kind kind : {Operation::Kind::copy, Operation::Kind::move}) {
        Desk desk;
        const twa::Library shelf = found(desk, Server::kavita, true, true);

        write_comic(desk, "/P/Thorgal 1.cbt", 3, {}, 100, Format::tar);
        write_comic(desk, "/P/Thorgal 2.cbz", 2, info("<Series>Thorgal</Series><Volume>2</Volume>"));
        write_comic(desk, "/P/Thorgal 3.cbz", 2);
        desk.write_file("/P/Thorgal 4.pdf", "%PDF-1.4 nic");

        const std::string before = laid(desk, "/P");
        const std::string first = text_at(desk, "/P/Thorgal 1.cbt");
        const std::string third = text_at(desk, "/P/Thorgal 3.cbz");
        const std::string pages = members_of(desk, "/P/Thorgal 1.cbt");
        const std::string plain = text_at(desk, "/P/Thorgal 2.cbz");

        Coming coming{desk, shelf, kind};

        SAME(coming.intake->items().empty() ? std::uint64_t{0} : coming.intake->kept_bytes() > 0 ? std::uint64_t{1} : std::uint64_t{0}, std::uint64_t{kind == Operation::Kind::move ? 1U : 0U});
        coming.run();
        SAME(laid(desk, "/K"), std::string{"Thorgal/Thorgal v01.cbz\nThorgal/Thorgal v02.cbz\nThorgal/Thorgal v03.cbz\nThorgal/Thorgal v04.pdf\n"});
        SAME(said(told_at(desk, "/K/Thorgal/Thorgal v01.cbz")), std::string{"1=Thorgal 3=1"});
        SAME(pages_in(members_of(desk, "/K/Thorgal/Thorgal v01.cbz")), pages);
        SAME(text_at(desk, "/K/Thorgal/Thorgal v02.cbz"), plain);
        SAME(laid(desk, "/P"), kind == Operation::Kind::copy ? before : std::string{});
        SAME(trashed(desk, "Thorgal 1.cbt").size() + trashed(desk, "Thorgal 3.cbz").size(), std::size_t{kind == Operation::Kind::copy ? 0U : 2U});
        OUGHT(!on_disk(desk, twa::shelve_log(Path{"/K"}).text()));

        coming.undo();
        SAME(laid(desk, "/K"), std::string{});
        SAME(laid(desk, "/P"), before);
        SAME(text_at(desk, "/P/Thorgal 1.cbt"), first);
        SAME(text_at(desk, "/P/Thorgal 3.cbz"), third);

        const std::shared_ptr<Operation> again = coming.queue.replay(Operation::Kind::redo, coming.files, coming.operation->traces(), "");

        QUIETED(desk.loop);
        SAME(again->stage(), twa::Stage::done);
        SAME(said(told_at(desk, "/K/Thorgal/Thorgal v03.cbz")), std::string{"1=Thorgal 3=3"});
    }
}

// A folder of scans waits until the person names it, then goes in as one CBZ, whatever the library
// is set to; what else lies in it stays there. Undone, its pages come back among it.
TRIAL("Comics written: a folder of scans") {
    for (const bool other : {true, false}) {
        Desk desk;
        const twa::Library shelf = found(desk, Server::komga, false, false);

        desk.make_folder("/P/skan_017");

        for (int page = 1; page <= 11; ++page) desk.write_file("/P/skan_017/" + std::to_string(page) + ".jpg", "strona " + std::to_string(page));

        if (other) desk.write_file("/P/skan_017/opis.txt", "t");

        const std::string before = laid(desk, "/P");
        Coming coming{desk, shelf, Operation::Kind::move};

        SAME(coming.intake->items().size(), std::size_t{1});
        SAME(twa::comics_titled(coming.intake->items().front().known), std::string{"skan_017"});
        OUGHT(coming.intake->bound(0) == twa::Bound::deciding && coming.intake->chosen() == 0);
        coming.intake->toggle(0);
        SAME(coming.intake->chosen(), std::size_t{0});
        OUGHT(coming.intake->name(0, "Przygody małego Dżeka | | | 1995"));
        QUIETED(desk.loop);
        coming.run();
        SAME(laid(desk, "/K"), std::string{"Przygody małego Dżeka/Przygody małego Dżeka.cbz\n"});
        SAME(laid(desk, "/P"), other ? std::string{"skan_017/opis.txt\n"} : std::string{});
        SAME(on_disk(desk, "/P/skan_017"), other);

        const std::string members = members_of(desk, "/K/Przygody małego Dżeka/Przygody małego Dżeka.cbz");

        OUGHT(members.starts_with("1.jpg ") && members.find("\n2.jpg ") < members.find("\n10.jpg "));
        coming.undo();
        SAME(laid(desk, "/P"), before);
        SAME(laid(desk, "/K"), std::string{});
        OUGHT(trashed(desk, "skan_017").empty());
    }
}

// A coming in cut short while a comic is written anew is finished, or taken back, from the log the
// library keeps.
TRIAL("Comics written: cut short") {
    for (const Operation::Kind kind : {Operation::Kind::finish, Operation::Kind::take_back}) {
        Desk desk;
        const tal::Port<tal::fs::Files> slow{desk.slow};
        const twa::Library shelf = found(desk, Server::kavita, true, true);

        for (const char* one : {"1", "2", "3"}) write_comic(desk, "/P/Thorgal " + std::string{one} + ".cbt", 2, {}, 100, Format::tar);

        const std::string before = laid(desk, "/P");
        const std::string first = text_at(desk, "/P/Thorgal 1.cbt");

        {
            Coming coming{desk, shelf, Operation::Kind::move};
            std::optional<Operation::Shelving> steps;

            coming.asked = coming.intake->on<twa::ShelveAsked>([&steps](twa::ShelveAsked& what) { steps = what.shelving; });
            coming.intake->run();
            QUIETED(desk.loop);
            OUGHT(steps.has_value());

            if (!steps) return;

            auto queue = std::make_shared<twa::Operations>();

            desk.slow->freeze();
            (void)queue->shelve(Operation::Kind::move, slow, *steps);

            for (int turns = 0; turns < 400 && !on_disk(desk, "/K/Thorgal/Thorgal v02.cbz"); ++turns) {
                desk.slow->thaw();
                desk.slow->freeze();
                QUIETED(desk.loop);
            }

            queue.reset();
            desk.slow->thaw();
            QUIETED(desk.loop);
        }

        const std::optional<twa::TidyLog> log = tal::wait(desk.loop, twa::pending_tidy(slow, Path{"/K"}));

        OUGHT(log.has_value() && !on_disk(desk, "/K/Thorgal/Thorgal v03.cbz"));

        if (!log) return;

        twa::Operations queue;
        const std::shared_ptr<Operation> made = queue.finish(kind, slow, Path{"/K"}, std::make_shared<twa::TidyLog>(*log));

        QUIETED(desk.loop);
        SAME(made->stage(), twa::Stage::done);
        SAME(laid(desk, "/K"), kind == Operation::Kind::finish ? std::string{"Thorgal/Thorgal v01.cbz\nThorgal/Thorgal v02.cbz\nThorgal/Thorgal v03.cbz\n"} : std::string{});
        SAME(laid(desk, "/P"), kind == Operation::Kind::finish ? std::string{} : before);

        if (kind == Operation::Kind::take_back) SAME(text_at(desk, "/P/Thorgal 1.cbt"), first);
    }
}

// The review of a library: files that say nothing reported, and written only where the library
// writes; a CBT becomes a CBZ where it turns them; a file that says all it should stays. After it
// nothing is left to be done. For another server the same files are to say another thing.
TRIAL("Comics written: a library reviewed") {
    Desk desk;
    twa::Library shelf = found(desk, Server::kavita, false, false);
    const tal::Port<tal::fs::Files> files{desk.memory};
    const auto reviewed = [&] {
        // The disk in memory keeps the days of folders, by which what was seen is known to have
        // changed.
        if (on_disk(desk, "/K/.twa/seen.json")) tal::wait(desk.loop, desk.memory->remove(Path{"/K/.twa/seen.json"}));

        auto made = std::make_unique<twa::Intake>(files, Path{"/K"}, shelf, twa::Options{}.vetting(), twa::Furnish{}, std::vector<std::shared_ptr<twa::Source>>{}, std::vector<std::shared_ptr<twa::Source>>{});

        QUIETED(desk.loop);

        return made;
    };
    const auto flawed = [](const twa::Intake& review, twa::Flaw flaw) {
        return std::count_if(review.items().begin(), review.items().end(), [flaw](const twa::Intake::Item& one) { return std::find(one.flaws.begin(), one.flaws.end(), flaw) != one.flaws.end(); });
    };

    write_comic(desk, "/K/Thorgal/Thorgal v01 - Zdradzona czarodziejka.cbz", 2);
    write_comic(desk, "/K/Thorgal/Thorgal v02.cbt", 2, {}, 100, Format::tar);
    write_comic(desk, "/K/Akira/Akira v01.cbz", 1, info("<Series>Akira</Series><Volume>1</Volume>"));

    const std::string first = text_at(desk, "/K/Thorgal/Thorgal v01 - Zdradzona czarodziejka.cbz");
    std::unique_ptr<twa::Intake> review = reviewed();

    SAME(flawed(*review, twa::Flaw::missing), std::ptrdiff_t{1});
    SAME(flawed(*review, twa::Flaw::tags) + flawed(*review, twa::Flaw::misplaced), std::ptrdiff_t{0});
    SAME(review->chosen(), std::size_t{0});

    shelf.retag = true;
    shelf.convert = true;
    review = reviewed();
    SAME(flawed(*review, twa::Flaw::tags), std::ptrdiff_t{1});
    SAME(review->chosen(), std::size_t{1});

    twa::Operations queue;
    std::shared_ptr<Operation> operation;
    const tal::Hook asked = review->on<twa::ShelveAsked>([&](twa::ShelveAsked& what) { operation = queue.shelve(what.kind, what.files, what.shelving); });

    review->run();
    QUIETED(desk.loop);
    OUGHT(operation != nullptr && operation->stage() == twa::Stage::done);
    SAME(laid(desk, "/K"), std::string{"Akira/Akira v01.cbz\nThorgal/Thorgal v01 - Zdradzona czarodziejka.cbz\nThorgal/Thorgal v02.cbz\n"});
    SAME(said(told_at(desk, "/K/Thorgal/Thorgal v01 - Zdradzona czarodziejka.cbz")), std::string{"0=Zdradzona czarodziejka 1=Thorgal 3=1"});
    SAME(said(told_at(desk, "/K/Thorgal/Thorgal v02.cbz")), std::string{"1=Thorgal 3=2"});
    SAME(trashed(desk, "Thorgal v02.cbt").size(), std::size_t{1});

    const std::unique_ptr<twa::Intake> quiet = reviewed();

    for (std::size_t at = 0; at < quiet->items().size(); ++at) OUGHT(quiet->bound(at) == twa::Bound::fine);

    shelf.server = Server::komga;

    const std::unique_ptr<twa::Intake> moved = reviewed();

    SAME(flawed(*moved, twa::Flaw::tags), std::ptrdiff_t{2});

    const std::shared_ptr<Operation> undone = queue.replay(Operation::Kind::undo, files, operation->traces(), "");

    QUIETED(desk.loop);
    SAME(undone->stage(), twa::Stage::done);
    SAME(text_at(desk, "/K/Thorgal/Thorgal v01 - Zdradzona czarodziejka.cbz"), first);
    OUGHT(on_disk(desk, "/K/Thorgal/Thorgal v02.cbt") && !on_disk(desk, "/K/Thorgal/Thorgal v02.cbz"));
}

// The pane of comics to be written: what their files say and are to say, a file that cannot be
// written told, what is turned into a CBZ and how much comes into the trash.
TRIAL("Comics written: the pane") {
    Desk desk;
    tal::testing::Scene scene{{.screen = {110, 40}}};
    tal::Document document{scene.time()};
    const twa::Library shelf = found(desk, Server::kavita, true, true);

    write_comic(desk, "/P/Thorgal 1.cbt", 2, {}, 100, Format::tar);
    write_comic(desk, "/P/Thorgal 2.cbz", 2, info("<Series>Torgal</Series><Number>2</Number>"));
    write_comic(desk, "/K/Thorgal/Thorgal v09.cbz", 2);

    Coming coming{desk, shelf, Operation::Kind::move};
    auto pane = std::make_shared<twa::ItemPane>(coming.intake);

    (void)document.children().add(pane);
    scene.show(document);
    pane->show(std::size_t{0});
    scene.wait(0ms);

    for (const std::string& one : {twa::said::comics::describing(), twa::said::comics::turning_row(), std::string{"1 × CBT → CBZ"}}) OUGHT(scene.where(one).has_value());
}

// The card of a comic: a field typed, wrong ones refused, the direction turned; Ctrl+S writes a CBZ
// at once, asks before a CBT becomes one, and before the files of a series are written; what cannot
// be written says so.
TRIAL("Comics written: the card") {
    Desk desk;
    tal::testing::Scene scene{{.screen = {110, 44}}};
    tal::Document document{scene.time()};
    const tal::Port<tal::fs::Files> files{desk.memory};

    (void)found(desk, Server::komga, false, false);
    write_comic(desk, "/K/Thorgal/Thorgal v01.cbz", 2, info("<Series>Thorgal</Series><Number>1</Number>"));
    write_comic(desk, "/K/Thorgal/Thorgal v02.cbt", 2, {}, 100, Format::tar);
    write_comic(desk, "/K/Thorgal/Thorgal v03.cbz", 2);
    desk.write_file("/K/Thorgal/Thorgal v04.pdf", "%PDF-1.4 nic");

    const auto shelf_card = std::make_shared<twa::FolderCard>(files, Path{"/K/Thorgal"});
    const auto card = std::make_shared<twa::ComicCard>(files);
    bool shown = false;
    const auto settled = [&] {
        UNTIL(desk.loop, card->stage() == twa::ComicCard::Stage::ready);
        QUIETED(desk.loop);

        if (shown) scene.wait(0ms);
    };

    QUIETED(desk.loop);
    shelf_card->point("Thorgal v01.cbz");
    card->follow(*shelf_card);
    settled();

    const auto view = std::dynamic_pointer_cast<twa::ComicView>(card->viewed());
    std::vector<Operation::Trace> steps;
    tal::Pending<twa::TaggingOutcome> outcome;
    const tal::Hook asked = card->on<twa::TaggingAsked>([&steps, &outcome](twa::TaggingAsked& what) {
        steps = what.steps;
        outcome = what.outcome;
    });
    twa::Operations queue;
    const auto carried = [&] {
        const std::shared_ptr<Operation> made = queue.replay(Operation::Kind::alter, files, std::exchange(steps, {}), "Thorgal");

        QUIETED(desk.loop);
        outcome.settle(twa::TaggingOutcome{});
        settled();

        return made->stage() == twa::Stage::done;
    };

    (void)document.children().add(view);
    scene.show(document);
    shown = true;
    view->focus_in();
    scene.wait(0ms);
    OUGHT(!scene.where(twa::said::comics::write()).has_value());

    // The title is typed in its line, the year refused until it is one.
    const std::vector<std::string> lines = view->lines();
    const auto row = [&lines](const std::string& word) { return static_cast<std::size_t>(std::find_if(lines.begin(), lines.end(), [&word](const std::string& one) { return one.starts_with("  " + word); }) - lines.begin()); };
    const auto typed = [&](const std::string& word, const std::string& text) {
        view->sheet().current = row(word);
        scene.press(*tal::Key::from_string("Enter"));
        scene.wait(0ms);
        OUGHT(view->sheet().editor() != nullptr);

        if (view->sheet().editor() != nullptr) view->sheet().editor()->text = text;

        // The name of the field stays beside what is typed.
        scene.wait(0ms);
        OUGHT(scene.where("  " + word + " ✎").has_value());

        scene.press(*tal::Key::from_string("Enter"));
        scene.wait(0ms);
    };

    typed(twa::said::comics::title_field(), "Zdradzona czarodziejka");
    typed(twa::said::comics::year_field(), "19x");
    OUGHT(view->sheet().editor() != nullptr);
    scene.press(*tal::Key::from_string("Esc"));
    scene.wait(0ms);
    OUGHT(!card->type(ComicField::series, " ") && !card->type(ComicField::number, "x#y") && card->type(ComicField::year, "1988") && card->type(ComicField::writer, "Van Hamme"));
    view->sheet().current = row(twa::said::comics::reading_field());
    scene.press(*tal::Key::from_string("Enter"));
    scene.wait(0ms);
    OUGHT(joined(view->lines()).find("→ " + twa::said::comics::right_to_left()) != std::string::npos);
    OUGHT(scene.where(twa::said::comics::write()).has_value());

    scene.press(*tal::Key::from_string("Ctrl+S"));
    QUIETED(desk.loop);
    SAME(steps.size(), std::size_t{1});
    SAME(card->writing(), twa::ComicCard::Writing::going);

    // Not even begun, what was typed stays, and why is said.
    outcome.settle(twa::TaggingOutcome{false, twa::said::operations::occupied()});
    settled();
    SAME(card->writing(), twa::ComicCard::Writing::none);
    SAME(card->trouble(), twa::said::operations::occupied());
    OUGHT(joined(view->lines()).find("Zdradzona czarodziejka") != std::string::npos);
    steps.clear();
    scene.press(*tal::Key::from_string("Ctrl+S"));
    QUIETED(desk.loop);
    SAME(steps.size(), std::size_t{1});

    // Another comic shown meanwhile leaves the writing to its end.
    shelf_card->point("Thorgal v02.cbt");
    settled();
    SAME(card->writing(), twa::ComicCard::Writing::going);
    shelf_card->point("Thorgal v01.cbz");
    settled();
    SAME(card->writing(), twa::ComicCard::Writing::going);
    OUGHT(carried());
    SAME(said(told_at(desk, "/K/Thorgal/Thorgal v01.cbz")), std::string{"0=Zdradzona czarodziejka 1=Thorgal 2=1 5=1988 6=Van Hamme 11=YesAndRightToLeft"});
    SAME(card->there().known.standing, Standing::moving);

    // A CBT is asked about, let go, then turned.
    shelf_card->point("Thorgal v02.cbt");
    settled();
    scene.press(*tal::Key::from_string("Ctrl+S"));
    QUIETED(desk.loop);
    scene.wait(0ms);
    SAME(card->writing(), twa::ComicCard::Writing::asking);
    OUGHT(scene.where(twa::said::comics::turn_and_write()).has_value() && steps.empty());
    scene.press(*tal::Key::from_string("Esc"));
    SAME(card->writing(), twa::ComicCard::Writing::none);
    card->write();
    QUIETED(desk.loop);
    card->answer(true);
    SAME(steps.size(), std::size_t{1});
    (void)queue.replay(Operation::Kind::alter, files, std::exchange(steps, {}), "Thorgal");
    QUIETED(desk.loop);
    outcome.settle(twa::TaggingOutcome{});
    SAME(said(told_at(desk, "/K/Thorgal/Thorgal v02.cbz")), std::string{"1=Thorgal 2=2"});
    OUGHT(!on_disk(desk, "/K/Thorgal/Thorgal v02.cbt") && trashed(desk, "Thorgal v02.cbt").size() == 1);

    shelf_card->point("Thorgal v04.pdf");
    settled();
    SAME(view->hint(), twa::said::comics::unwritten());
    card->write();
    SAME(card->writing(), twa::ComicCard::Writing::none);

    // The folder of the series: the files that say less than they should, after a question.
    shelf_card->go(Path{"/K"});
    QUIETED(desk.loop);
    shelf_card->point("Thorgal");
    settled();
    card->write();
    QUIETED(desk.loop);
    SAME(card->gathered(), std::size_t{1});
    card->answer(true);
    OUGHT(carried());
    SAME(said(told_at(desk, "/K/Thorgal/Thorgal v03.cbz")), std::string{"1=Thorgal 2=3"});
    card->write();
    QUIETED(desk.loop);
    SAME(card->trouble(), twa::said::comics::described_already());
}

// The switches of a library of comics: shown, kept in its file, off at first.
TRIAL("Comics written: the switches") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};

    OUGHT(!twa::Library{}.convert && !twa::Library{}.retag);
    (void)found(desk, Server::komga, true, true);

    const twa::Shelf shelf = tal::wait(desk.loop, twa::shelf_at(files, Path{"/K"}));

    OUGHT(shelf.library.convert && shelf.library.retag);
    write_comic(desk, "/L/thorgal5.cbz", 1);

    const auto card = std::make_shared<twa::FoundingCard>(files, Path{"/L"});
    tal::testing::Scene scene{{.screen = {120, 60}}};
    tal::Document document{scene.time()};

    QUIETED(desk.loop);
    (void)document.children().add(card->viewed());
    scene.show(document);
    scene.wait(0ms);

    for (const std::string& one : {twa::said::library::retag_comics(), twa::said::library::convert(), twa::said::library::report_missing_comics()}) OUGHT(scene.where(one).has_value());
}
