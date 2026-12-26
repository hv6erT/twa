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
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/scene.hpp"
#include "tal/text.hpp"

#include "tal/testing.hpp"

#include "books.hpp"
#include "bookshelf.hpp"
#include "desk.hpp"
#include "folder.hpp"
#include "founding.hpp"
#include "incoming.hpp"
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
using twa::Book;
using twa::Holding;
using twa::Server;
using twa::Standing;
using twa::trial::Desk;
using twa::trial::mp3;

namespace {

using Frames = std::vector<std::pair<std::string, std::string>>;

// The field `name` of its own of a tag holding `value`.
std::pair<std::string, std::string> own_field(const std::string& name, const std::string& value) { return {"TXXX", name + std::string(1, '\0') + value}; }

// The tags of the part `number` titled `title` of a book.
std::string part(const std::string& author, const std::string& book, const std::string& title, const std::string& number, const std::string& narrator, Frames more = {}, int seconds = 1) {
    Frames all{{"TPE1", author}, {"TALB", book}, {"TIT2", title}, {"TRCK", number}};

    if (!narrator.empty()) all.emplace_back("TCOM", narrator);

    all.insert(all.end(), more.begin(), more.end());

    return mp3(all, std::chrono::seconds{seconds});
}

// A package of an e-book: its title, author, and what stands in its metadata besides (`more`).
std::string package(const std::string& title, const std::string& author, const std::string& more = {}) {
    return R"(<?xml version="1.0"?><package xmlns="http://www.idpf.org/2007/opf" xmlns:dc="http://purl.org/dc/elements/1.1/" xmlns:opf="http://www.idpf.org/2007/opf"><metadata><dc:title>)" + title +
           R"(</dc:title><dc:creator opf:role="aut">)" + author + "</dc:creator>" + more + "</metadata></package>";
}

// An EPUB at `where` of the desk whose package is `opf`, with a page of `size` letters.
void write_epub(Desk& desk, const std::string& where, const std::string& opf, std::size_t size = 100) {
    desk.make_folder("/T/META-INF");
    desk.make_folder("/T/OEBPS");
    desk.write_file("/T/META-INF/container.xml", R"(<?xml version="1.0"?><container><rootfiles><rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/></rootfiles></container>)");
    desk.write_file("/T/OEBPS/content.opf", opf);
    desk.write_file("/T/OEBPS/page.xhtml", std::string(size, 'x'));
    desk.make_folder(Path{where}.parent().text());

    const tal::Port<tal::fs::Files> files{desk.memory};
    std::vector<tal::archive::Piece> pieces{{Path{"/T/META-INF/container.xml"}, Path{"META-INF/container.xml"}}, {Path{"/T/OEBPS/content.opf"}, Path{"OEBPS/content.opf"}}, {Path{"/T/OEBPS/page.xhtml"}, Path{"OEBPS/page.xhtml"}}};

    (void)tal::wait(desk.loop, tal::archive::packed(Path{where}, tal::archive::Format::zip, pieces, files));
}

// The bytes of `value`, the highest first.
std::string big(std::uint32_t value) {
    std::string made;

    for (int shift = 24; shift >= 0; shift -= 8) made += static_cast<char>((value >> shift) & 0xFFU);

    return made;
}

// A MOBI titled `title` by `author`: the database of Palm with one record, the header of the book
// in UTF-8 and its EXTH records.
std::string mobi(const std::string& title, const std::string& author) {
    const auto extra = [](std::uint32_t kind, const std::string& value) { return big(kind) + big(static_cast<std::uint32_t>(value.size() + 8)) + value; };
    const std::string records = extra(100, author) + extra(503, title) + extra(106, "1886-01-01");
    std::string header = "MOBI" + big(232) + big(2) + big(65001) + std::string(52, '\0') + big(0) + big(0);

    header.resize(232, '\0');

    return std::string(78, '\0') + big(100) + std::string(18, '\0') + std::string(16, '\0') + header + "EXTH" + big(static_cast<std::uint32_t>(records.size() + 12)) + big(3) + records;
}

// Whether `where` is on the disk of `desk`.
bool on_disk(Desk& desk, const std::string& where) { return tal::wait(desk.loop, desk.memory->look(Path{where})).has_value(); }

// What a library of `library` at `root` recognizes of the entries of `folder` on the disk of
// `desk`.
std::map<std::string, twa::Recognized> known_in(Desk& desk, const std::string& folder, const std::string& root, const twa::Library& library) {
    twa::Recognition known{tal::Port<tal::fs::Files>{desk.memory}, Path{root}, library};

    known.start(Path{folder}, tal::wait(desk.loop, desk.memory->list(Path{folder})), true);
    QUIETED(desk.loop);

    return known.all();
}

// The library of `holding` for `server` founded at `root` of the desk.
twa::Library found(Desk& desk, const std::string& root, Holding holding, Server server) {
    twa::Library made;

    made.holding = holding;
    made.server = server;
    desk.make_folder(root);
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{root}, made));

    return made;
}

// The target of `from` in what is recognized as `one`, or "-".
std::string goes(const twa::Recognized& one, const std::string& from) {
    for (const auto& [source, target] : one.inside)
        if (source == from) return target;

    return "-";
}

}

// The people and the numbers of books as names give them.
TRIAL("Books: people and volumes") {
    SAME(twa::author_tidied("Sienkiewicz, Henryk"), std::string{"Henryk Sienkiewicz"});
    SAME(twa::author_tidied("Tolkien, J.R.R."), std::string{"J.R.R. Tolkien"});
    SAME(twa::author_tidied("Adam Nowak, Jan Kowal"), std::string{"Adam Nowak, Jan Kowal"});
    SAME(twa::author_tidied("Strugacki, Arkadij & Strugacki, Borys"), std::string{"Arkadij Strugacki, Borys Strugacki"});
    SAME(twa::author_key("Sienkiewicz Henryk"), twa::author_key("henryk  SIENKIEWICZ"));
    SAME(twa::author_key("J.R.R. Tolkien"), twa::author_key("J. R. R. Tolkien"));
    OUGHT(twa::author_key("Bolesław Prus") != twa::author_key("Henryk Sienkiewicz"));
    SAME(twa::narrator_tidied("Anna Nowak; Jan Kowal"), std::string{"Anna Nowak, Jan Kowal"});
    SAME(twa::narrator_tidied("A B, C D, E F"), twa::said::books::ensemble());
    SAME(twa::volume_tidied("02"), std::string{"2"});
    SAME(twa::volume_tidied("1,5"), std::string{"1.5"});
    SAME(twa::volume_tidied("2.0"), std::string{"2"});
    SAME(twa::volume_tidied("2/3"), std::string{"2"});
    SAME(twa::volume_tidied("two"), std::string{});
    OUGHT(twa::person_like("Henryk Sienkiewicz") && twa::person_like("Ludwig van Beethoven") && twa::person_like("Łukasz Orbitowski"));
    OUGHT(!twa::person_like("Potop") && !twa::person_like("Ogniem i mieczem") && !twa::person_like("Audiobooki 2024"));
}

// The names of folders and of files read: those the servers want, those of releases, those Calibre
// gives; the author and the series from the folders above.
TRIAL("Books: names read") {
    const auto named = [](const std::string& name, std::vector<std::string> above = {}) { return twa::book_named(name, above, 2026); };

    SAME(named("Vol 2 - 1886 - Potop {Anna Nowak}", {"Henryk Sienkiewicz", "Trylogia"}), (Book{"Henryk Sienkiewicz", "Potop", 1886, "Trylogia", "2", "Anna Nowak"}));
    SAME(named("1890 - Lalka {Jan Kowalski}", {"Bolesław Prus"}), (Book{"Bolesław Prus", "Lalka", 1890, "", "", "Jan Kowalski"}));
    SAME(named("Trylogia 2 - Potop (1886)", {"Henryk Sienkiewicz"}), (Book{"Henryk Sienkiewicz", "Potop", 1886, "Trylogia", "2", ""}));
    SAME(named("Trylogia - 02 - Potop", {"Henryk Sienkiewicz", "Trylogia"}), (Book{"Henryk Sienkiewicz", "Potop", std::nullopt, "Trylogia", "2", ""}));
    SAME(named("Henryk Sienkiewicz - Potop (czyta Anna Nowak) [audiobook PL]"), (Book{"Henryk Sienkiewicz", "Potop", std::nullopt, "", "", "Anna Nowak"}));
    SAME(named("Henryk_Sienkiewicz_-_Potop_czyta_Anna_Nowak_mp3"), (Book{"Henryk Sienkiewicz", "Potop", std::nullopt, "", "", "Anna Nowak"}));
    SAME(named("Potop - Henryk Sienkiewicz"), (Book{"Henryk Sienkiewicz", "Potop"}));
    SAME(named("Henryk Sienkiewicz - Trylogia 2 - Potop"), (Book{"Henryk Sienkiewicz", "Potop", std::nullopt, "Trylogia", "2", ""}));
    SAME(named("Potop (Trylogia #2)", {"Henryk Sienkiewicz"}), (Book{"Henryk Sienkiewicz", "Potop", std::nullopt, "Trylogia", "2", ""}));
    SAME(named("Potop (Trylogia, tom 1.5)", {"Henryk Sienkiewicz"}).volume, std::string{"1.5"});
    SAME(named("Potop (123)", {"Henryk Sienkiewicz"}), (Book{"Henryk Sienkiewicz", "Potop"}));
    SAME(named("1984", {"George Orwell"}).title, std::string{"1984"});
    SAME(named("Kto czyta książki", {"Jan Nowak"}).title, std::string{"Kto czyta książki"});
    SAME(named("Potop - Henryk Sienkiewicz", {"Henryk Sienkiewicz"}).title, std::string{"Potop"});
}

// Where each server wants a book; a name typed by hand written and read back whole.
TRIAL("Books: the layout of each server, a name typed by hand") {
    const Book potop{"Henryk Sienkiewicz", "Potop", 1886, "Trylogia", "2", "Anna Nowak"};
    const Book lalka{"Bolesław Prus", "Lalka", 1890, "", "", "Jan Kowalski"};
    const auto folder = [](const Book& one, Holding holding, Server server, bool narrated = false) { return twa::book_placed(one, holding, server, narrated).folder; };

    SAME(folder(potop, Holding::audiobooks, Server::audiobookshelf), std::string{"Henryk Sienkiewicz/Trylogia/Vol 2 - 1886 - Potop {Anna Nowak}"});
    SAME(folder(lalka, Holding::audiobooks, Server::audiobookshelf), std::string{"Bolesław Prus/1890 - Lalka {Jan Kowalski}"});
    SAME(folder(potop, Holding::ebooks, Server::audiobookshelf), std::string{"Henryk Sienkiewicz/Trylogia/Vol 2 - 1886 - Potop"});
    SAME(folder(potop, Holding::audiobooks, Server::jellyfin), std::string{"Henryk Sienkiewicz/Trylogia 2 - Potop (1886)"});
    SAME(folder(potop, Holding::audiobooks, Server::plex, true), std::string{"Henryk Sienkiewicz/Trylogia 2 - Potop (1886) {Anna Nowak}"});
    SAME(twa::book_placed(potop, Holding::ebooks, Server::kavita, false), (twa::BookPlace{"Henryk Sienkiewicz/Trylogia", "Trylogia - 02 - Potop", true}));
    SAME(twa::book_placed(lalka, Holding::ebooks, Server::kavita, false), (twa::BookPlace{"Bolesław Prus/Lalka", "Lalka", false}));
    SAME(twa::servers_of(Holding::ebooks), (std::vector<Server>{Server::audiobookshelf, Server::jellyfin, Server::kavita}));

    for (const Book& one : {potop, lalka, Book{"A B", "C - D"}, Book{"A B", "C", std::nullopt, "E", "", ""}}) SAME(twa::book_typed(twa::book_written(one), 2026).value_or(Book{}), one);

    OUGHT(!twa::book_typed("Potop (1886)", 2026) && !twa::book_typed(" - Potop", 2026));
}

// What stands inside e-books: the packages of EPUB 2 (as Calibre writes the series) and of EPUB 3,
// a narrator, a date without a year; the header of MOBI; what is none of them.
TRIAL("Books: the metadata of e-books") {
    SAME(twa::opf_read(package("Potop", "Sienkiewicz, Henryk", R"(<dc:date>1886-05-01</dc:date><meta name="calibre:series" content="Trylogia"/><meta name="calibre:series_index" content="2.0"/>)"), 2026).value_or(twa::BookDescription{}).book,
         (Book{"Henryk Sienkiewicz", "Potop", 1886, "Trylogia", "2", ""}));
    SAME(twa::opf_read(R"(<package><metadata><dc:title>Potop</dc:title><dc:creator id="a">Henryk Sienkiewicz</dc:creator><meta refines="#a" property="role">aut</meta><dc:creator id="n">Anna Nowak</dc:creator><meta refines="#n" property="role">nrt</meta><dc:date>0101-01-01</dc:date><meta property="belongs-to-collection" id="c">Trylogia</meta><meta refines="#c" property="collection-type">series</meta><meta refines="#c" property="group-position">2</meta></metadata></package>)", 2026)
             .value_or(twa::BookDescription{}).book,
         (Book{"Henryk Sienkiewicz", "Potop", std::nullopt, "Trylogia", "2", "Anna Nowak"}));
    OUGHT(!twa::opf_read("<package><metadata", 2026) && !twa::opf_read("<html/>", 2026) && !twa::opf_read("", 2026));
    SAME(twa::mobi_read(tal::bytes(mobi("Potop", "Sienkiewicz, Henryk")), 2026).value_or(Book{}), (Book{"Henryk Sienkiewicz", "Potop", 1886}));
    OUGHT(!twa::mobi_read(tal::bytes(std::string(50, 'x')), 2026) && !twa::mobi_read(tal::bytes(std::string(500, 'x')), 2026));

    // What files hold may be of any length: it is cut, whole letters left, before patterns are
    // sought.
    const std::string endless(1 << 19, '1');
    std::string letters;

    while (letters.size() < 100000) letters += "ż";

    SAME(twa::opf_read(package(letters, endless, "<meta name=\"calibre:series\" content=\"" + letters + "\"/><meta name=\"calibre:series_index\" content=\"" + endless + "\"/>"), 2026).value_or(twa::BookDescription{}).book.volume, std::string{});
    SAME(twa::book_named(letters, {letters, endless}, 2026).title.size(), std::size_t{500});
    SAME(twa::package_named("<container><rootfiles><rootfile full-path='" + endless + "'/></rootfiles></container>"), endless);
    OUGHT(twa::narrator_tidied(endless + ", " + letters).size() <= 600 && twa::volume_tidied(endless).empty());

    const std::string whole = mobi("Potop", "Henryk Sienkiewicz");

    for (std::size_t size = 0; size < whole.size(); size += 7) (void)twa::mobi_read(tal::bytes(whole.substr(0, size)), 2026);
}

// Recordings recognized: by their tags, by the folder alone, with discs whose files are numbered
// anew, in one file with chapters; an author written the other way goes into the folder he has; one
// whose parts name two books waits, and so does one without an author.
TRIAL("Books: recordings recognized") {
    Desk desk;
    const twa::Library shelf = found(desk, "/A", Holding::audiobooks, Server::audiobookshelf);

    for (const char* one : {"/A/Sienkiewicz Henryk", "/P/potop_mp3", "/P/Bolesław Prus - Lalka (1890) czyta Jan Kowalski", "/P/faraon/CD1", "/P/faraon/CD2", "/P/dwie", "/P/nieznane"}) desk.make_folder(one);


    desk.write_file("/P/potop_mp3/1.mp3", part("Henryk Sienkiewicz", "Potop cz. 1", "Rozdział 1", "1", "Anna Nowak", {{"TDRC", "1886"}, own_field("SERIES", "Trylogia"), own_field("SERIES-PART", "2")}, 90));
    desk.write_file("/P/potop_mp3/2.mp3", part("Henryk Sienkiewicz", "Potop cz. 2", "Rozdział 2", "2", "Anna Nowak", {{"TDRC", "1886"}, own_field("SERIES", "Trylogia"), own_field("SERIES-PART", "2")}, 90));
    desk.write_file("/P/potop_mp3/cover.jpg", "c");
    desk.write_file("/P/potop_mp3/potop.epub", "e");
    desk.write_file("/P/Bolesław Prus - Lalka (1890) czyta Jan Kowalski/01.mp3", mp3({}));
    desk.write_file("/P/Bolesław Prus - Lalka (1890) czyta Jan Kowalski/02.mp3", mp3({}));
    desk.write_file("/P/faraon/CD1/01.mp3", part("Bolesław Prus", "Faraon", "Track 1", "1", ""));
    desk.write_file("/P/faraon/CD1/cover.jpg", "1");
    desk.write_file("/P/faraon/CD2/01.mp3", part("Bolesław Prus", "Faraon", "Track 1", "1", ""));
    desk.write_file("/P/faraon/reader.txt", "Jan Kowalski\nreszta");
    desk.write_file("/P/dwie/1.mp3", part("Bolesław Prus", "Lalka", "a", "1", ""));
    desk.write_file("/P/dwie/2.mp3", part("Bolesław Prus", "Faraon", "b", "2", ""));
    desk.write_file("/P/nieznane/a.mp3", mp3({}));
    desk.write_file("/P/Bolesław Prus - Kamizelka.m4b", "m");
    desk.write_file("/P/notatki.txt", "t");

    const std::map<std::string, twa::Recognized> known = known_in(desk, "/P", "/A", shelf);
    const twa::Recognized& potop = known.at("potop_mp3");

    SAME(potop.standing, Standing::moving);
    SAME(potop.target, std::string{"Sienkiewicz Henryk/Trylogia/Vol 2 - 1886 - Potop {Anna Nowak}"});
    SAME(goes(potop, "/P/potop_mp3/1.mp3"), potop.target + "/01 - Rozdział 1.mp3");
    SAME(goes(potop, "/P/potop_mp3/cover.jpg"), potop.target + "/cover.jpg");
    SAME(goes(potop, "/P/potop_mp3/potop.epub"), potop.target + "/Potop.epub");
    SAME(potop.length, std::string{"0:03"});
    SAME(potop.format, std::string{"MP3"});

    const twa::Recognized& lalka = known.at("Bolesław Prus - Lalka (1890) czyta Jan Kowalski");

    SAME(lalka.standing, Standing::moving);
    SAME(goes(lalka, "/P/Bolesław Prus - Lalka (1890) czyta Jan Kowalski/02.mp3"), std::string{"Bolesław Prus/1890 - Lalka {Jan Kowalski}/02.mp3"});

    const twa::Recognized& faraon = known.at("faraon");

    SAME(goes(faraon, "/P/faraon/CD2/01.mp3"), std::string{"Bolesław Prus/Faraon {Jan Kowalski}/Disc 2/01.mp3"});
    SAME(goes(faraon, "/P/faraon/CD1/cover.jpg"), std::string{"Bolesław Prus/Faraon {Jan Kowalski}/Disc 1/cover.jpg"});
    SAME(goes(faraon, "/P/faraon/reader.txt"), std::string{"Bolesław Prus/Faraon {Jan Kowalski}/reader.txt"});
    SAME(known.at("dwie").standing, Standing::deciding);
    SAME(known.at("nieznane").standing, Standing::deciding);
    SAME(known.at("nieznane").target, std::string{});
    SAME(known.at("Bolesław Prus - Kamizelka.m4b").target, std::string{"Bolesław Prus/Kamizelka/Kamizelka.m4b"});
    OUGHT(!known.contains("notatki.txt"));

    // What is kept of it in seen.json comes back whole.
    SAME(twa::recognized_read(twa::recognized_saved(potop)).value_or(twa::Recognized{}), potop);
}

namespace {

// Carries the entries `names` of /P into the library of `library` at /B of the desk, copied or
// moved (`kind`), what meets a book there settled as `settling` says; gives the operation, done.
std::shared_ptr<twa::Operation> carry(Desk& desk, twa::Operations& queue, const twa::Library& library, twa::Operation::Kind kind, const std::vector<std::string>& names,
                                      std::optional<twa::Settling> settling = std::nullopt) {
    const tal::Port<tal::fs::Files> files{desk.memory};
    const std::map<std::string, twa::Recognized> known = known_in(desk, "/P", "/B", library);
    std::vector<twa::Arrival> all;

    for (const std::string& name : names) {
        twa::Arrival one;

        one.entry = tal::wait(desk.loop, desk.memory->look(Path{"/P/" + name})).value();
        one.known = known.at(name);
        one.clash = tal::wait(desk.loop, twa::clash_of(files, Path{"/B"}, one.entry, one.known, kind == twa::Operation::Kind::move, 2026));

        if (one.clash && settling) one.clash->settling = *settling;

        all.push_back(std::move(one));
    }

    const std::shared_ptr<twa::Operation> made =
        queue.shelve(kind, files, tal::wait(desk.loop, twa::shelving_of(files, Path{"/B"}, library, kind, all, twa::Options{}.vetting(), std::make_shared<twa::SieveMemory>(), 2026)));

    QUIETED(desk.loop);

    return made;
}

// The files under `folder` of the desk by their paths there, the library's own left out.
std::vector<std::string> laid(Desk& desk, const std::string& folder) {
    std::vector<std::string> made;

    for (const tal::fs::Entry& one : tal::wait(desk.loop, desk.memory->walk(Path{folder})))
        if (one.type == tal::fs::Type::file && !one.where.within(Path{folder} / ".twa")) made.push_back(twa::under(Path{folder}, one.where));

    std::sort(made.begin(), made.end());

    return made;
}

// The lines `all`, one under another.
std::string joined(const std::vector<std::string>& all) {
    std::string made;

    for (const std::string& one : all) made += one + "\n";

    return made;
}

// Whether everything at the root of the library of `library` at /B lies in its place.
bool all_placed(Desk& desk, const twa::Library& library) {
    const std::map<std::string, twa::Recognized> known = known_in(desk, "/B", "/B", library);

    return !known.empty() && std::all_of(known.begin(), known.end(), [](const auto& one) { return one.second.standing == Standing::placed; });
}

const std::vector<std::pair<std::string, std::string>> potop_tags{{"TDRC", "1886"}, own_field("SERIES", "Trylogia"), own_field("SERIES-PART", "2")};

}

// E-books recognized: a folder of one book in two formats with what lies beside it, a file alone, a
// pack of two books, one that only its name tells, a damaged EPUB, a PDF; the folder of an author
// with a series and a book in place, for each server.
TRIAL("Books: e-books recognized") {
    Desk desk;
    const twa::Library shelf = found(desk, "/B", Holding::ebooks, Server::audiobookshelf);
    const std::string series = R"(<meta name="calibre:series" content="Trylogia"/><meta name="calibre:series_index" content="2"/>)";

    write_epub(desk, "/P/potop/abc.epub", package("Potop", "Sienkiewicz, Henryk", series));
    desk.write_file("/P/potop/abc.mobi", mobi("Potop", "Henryk Sienkiewicz"));
    desk.write_file("/P/potop/cover.jpg", "c");
    write_epub(desk, "/P/paczka/1.epub", package("Lalka", "Bolesław Prus"));
    write_epub(desk, "/P/paczka/2.epub", package("Faraon", "Bolesław Prus"));
    desk.write_file("/P/paczka/1.jpg", "1");
    desk.write_file("/P/Bolesław Prus - Kamizelka.epub", "damaged");
    desk.write_file("/P/skan0032.pdf", "%PDF-1.4 damaged");
    write_epub(desk, "/P/lalka.epub", package("Lalka", "Bolesław Prus", "<dc:date>1890</dc:date>"));

    const std::map<std::string, twa::Recognized> known = known_in(desk, "/P", "/B", shelf);
    const twa::Recognized& potop = known.at("potop");

    SAME(potop.target, std::string{"Henryk Sienkiewicz/Trylogia/Vol 2 - 1886 - Potop"});
    SAME(goes(potop, "/P/potop/abc.epub"), potop.target + "/Potop.epub");
    SAME(goes(potop, "/P/potop/abc.mobi"), potop.target + "/Potop.mobi");
    SAME(potop.format, std::string{"EPUB, MOBI"});
    SAME(potop.length, twa::said::books::files(2, "2"));

    const twa::Recognized& pack = known.at("paczka");

    SAME(pack.albums, std::size_t{2});
    SAME(pack.standing, Standing::moving);
    SAME(goes(pack, "/P/paczka/2.epub"), std::string{"Bolesław Prus/Faraon/Faraon.epub"});
    SAME(goes(pack, "/P/paczka/1.jpg"), std::string{"Bolesław Prus/Lalka/1.jpg"});
    SAME(known.at("Bolesław Prus - Kamizelka.epub").target, std::string{"Bolesław Prus/Kamizelka/Kamizelka.epub"});
    SAME(known.at("skan0032.pdf").standing, Standing::deciding);
    SAME(known.at("lalka.epub").target, std::string{"Bolesław Prus/1890 - Lalka/Lalka.epub"});

    // For Kavita the books of a series share a folder; two of them go to two places.
    twa::Library kavita = shelf;

    kavita.server = Server::kavita;
    SAME(goes(known_in(desk, "/P", "/B", kavita).at("potop"), "/P/potop/cover.jpg"), std::string{"Henryk Sienkiewicz/Trylogia/Trylogia - 02 - Potop-cover.jpg"});
}

// What came in lies in its place for every server, told by its files again and by its names alone:
// a recording with a series, one without, an e-book in a series and one without.
TRIAL("Books: carried in and in their place for every server") {
    for (const Holding holding : {Holding::audiobooks, Holding::ebooks})
        for (const Server server : twa::servers_of(holding)) {
            Desk desk;
            twa::Operations queue;
            const twa::Library shelf = found(desk, "/B", holding, server);

            if (holding == Holding::audiobooks) {
                desk.make_folder("/P/potop/CD1");
                desk.make_folder("/P/potop/CD2");
                desk.write_file("/P/potop/CD1/1.mp3", part("Henryk Sienkiewicz", "Potop", "Rozdział 1", "1", "Anna Nowak", potop_tags));
                desk.write_file("/P/potop/CD2/1.mp3", part("Henryk Sienkiewicz", "Potop", "Rozdział 2", "1", "Anna Nowak", potop_tags));
                desk.write_file("/P/potop/cover.jpg", "c");
                desk.write_file("/P/potop/info.txt", "junk");
                desk.write_file("/P/lalka.mp3", part("Bolesław Prus", "Lalka", "Lalka", "1", "Jan Kowalski"));
            } else {
                write_epub(desk, "/P/potop/a.epub", package("Potop", "Henryk Sienkiewicz", R"(<dc:date>1886</dc:date><meta name="calibre:series" content="Trylogia"/><meta name="calibre:series_index" content="2"/>)"));
                desk.write_file("/P/potop/a.mobi", mobi("Potop", "Henryk Sienkiewicz"));
                desk.write_file("/P/potop/metadata.opf", package("Potop", "Henryk Sienkiewicz"));
                write_epub(desk, "/P/lalka.mp3", package("Lalka", "Bolesław Prus"));
                tal::wait(desk.loop, desk.memory->move(Path{"/P/lalka.mp3"}, Path{"/P/lalka.epub"}));
            }

            const std::vector<std::string> before = laid(desk, "/P");
            const std::string lalka = holding == Holding::audiobooks ? "lalka.mp3" : "lalka.epub";
            const std::shared_ptr<twa::Operation> moving = carry(desk, queue, shelf, twa::Operation::Kind::move, {"potop", lalka});

            SAME(moving->stage(), twa::Stage::done);
            SAME(laid(desk, "/P"), std::vector<std::string>{});
            OUGHT(all_placed(desk, shelf));

            for (const auto& [name, one] : known_in(desk, "/B/Henryk Sienkiewicz", "/B", shelf)) SAME(one.standing, Standing::placed);

            // Undone, all is where it was, the author's folders gone.
            const std::shared_ptr<twa::Operation> undoing = queue.replay(twa::Operation::Kind::undo, tal::Port<tal::fs::Files>{desk.memory}, moving->traces(), "undo");

            QUIETED(desk.loop);
            SAME(undoing->stage(), twa::Stage::done);
            SAME(laid(desk, "/P"), before);
            OUGHT(!on_disk(desk, "/B/Henryk Sienkiewicz") && !on_disk(desk, "/B/Bolesław Prus"));
        }
}

// Two recordings of one book by two narrators: apart on Audiobookshelf by its layout, on Plex only
// once they would meet, the one there staying where it is.
TRIAL("Books: two narrators of one book") {
    for (const Server server : {Server::audiobookshelf, Server::plex}) {
        Desk desk;
        twa::Operations queue;
        const twa::Library shelf = found(desk, "/B", Holding::audiobooks, server);

        for (const char* one : {"/P/a", "/P/b"}) desk.make_folder(one);

        desk.write_file("/P/a/1.mp3", part("Bolesław Prus", "Lalka", "Rozdział 1", "1", "Jan Kowalski"));
        desk.write_file("/P/b/1.mp3", part("Bolesław Prus", "Lalka", "Rozdział 1", "1", "Anna Nowak"));
        (void)carry(desk, queue, shelf, twa::Operation::Kind::move, {"a"});
        (void)carry(desk, queue, shelf, twa::Operation::Kind::copy, {"b"});

        const std::string first = server == Server::plex ? "Bolesław Prus/Lalka/Lalka.mp3" : "Bolesław Prus/Lalka {Jan Kowalski}/Lalka.mp3";

        SAME(joined(laid(desk, "/B")), joined({"Bolesław Prus/Lalka {Anna Nowak}/Lalka.mp3", first}));
        OUGHT(on_disk(desk, "/P/b/1.mp3") && all_placed(desk, shelf));
    }
}

// A recording that meets the same book by the same narrator: the same files are thrown away when
// moved in, a better bitrate replaces, the one there into the library's trash, or both stay, the
// one coming under a name of its own; one that only completes the one there meets nothing.
TRIAL("Books: a recording that is there already") {
    const auto recording = [](const std::string& title, const std::string& number, int seconds) { return part("Bolesław Prus", "Lalka", title, number, "Jan Kowalski", {}, seconds); };
    const std::string there = "/B/Bolesław Prus/Lalka {Jan Kowalski}";

    for (const std::optional<twa::Settling> settling : {std::optional<twa::Settling>{}, std::optional{twa::Settling::replace}, std::optional{twa::Settling::both}, std::optional{twa::Settling::skip}}) {
        Desk desk;
        twa::Operations queue;
        const twa::Library shelf = found(desk, "/B", Holding::audiobooks, Server::audiobookshelf);

        for (const char* one : {"/P/a", "/P/b"}) desk.make_folder(one);

        desk.write_file("/P/a/1.mp3", recording("Rozdział 1", "1", 60));
        desk.write_file("/P/a/2.mp3", recording("Rozdział 2", "2", 60));
        desk.write_file("/P/b/1.mp3", recording("Rozdział 1", "1", 60));
        desk.write_file("/P/b/2.mp3", recording("Rozdział 2", "2", 60) + (settling ? std::string(5000, 'x') : std::string{}));
        (void)carry(desk, queue, shelf, twa::Operation::Kind::move, {"a"});

        const std::vector<std::string> before = laid(desk, "/B");
        const std::shared_ptr<twa::Operation> second = carry(desk, queue, shelf, twa::Operation::Kind::move, {"b"}, settling);
        const std::vector<std::string> after = laid(desk, "/B");

        SAME(second->stage(), twa::Stage::done);

        if (!settling) {
            SAME(after, before);
            OUGHT(!on_disk(desk, "/P/b"));
        } else if (settling == twa::Settling::replace) {
            SAME(after, before);
            SAME(tal::wait(desk.loop, desk.memory->look(Path{there + "/02 - Rozdział 2.mp3"}))->size, std::uint64_t{recording("Rozdział 2", "2", 60).size() + 5000});

            const std::shared_ptr<twa::Operation> undoing = queue.replay(twa::Operation::Kind::undo, tal::Port<tal::fs::Files>{desk.memory}, second->traces(), "undo");

            QUIETED(desk.loop);
            SAME(undoing->stage(), twa::Stage::done);
            SAME(tal::wait(desk.loop, desk.memory->look(Path{there + "/02 - Rozdział 2.mp3"}))->size, std::uint64_t{recording("Rozdział 2", "2", 60).size()});
            OUGHT(on_disk(desk, "/P/b/2.mp3"));
        } else if (settling == twa::Settling::both) {
            SAME(after.size(), before.size() * 2);
            OUGHT(on_disk(desk, there + " (2)/01 - Rozdział 1.mp3"));
        } else {
            SAME(after, before);
            OUGHT(on_disk(desk, "/P/b/1.mp3"));
        }
    }

    Desk desk;
    twa::Operations queue;
    const twa::Library shelf = found(desk, "/B", Holding::audiobooks, Server::audiobookshelf);

    desk.make_folder("/P/a");
    desk.write_file("/P/a/1.mp3", recording("Rozdział 1", "1/2", 60));
    (void)carry(desk, queue, shelf, twa::Operation::Kind::copy, {"a"});
    desk.write_file("/P/a/2.mp3", recording("Rozdział 2", "2/2", 60));
    (void)carry(desk, queue, shelf, twa::Operation::Kind::move, {"a"});
    SAME(joined(laid(desk, "/B")), joined({"Bolesław Prus/Lalka {Jan Kowalski}/01 - Rozdział 1.mp3", "Bolesław Prus/Lalka {Jan Kowalski}/02 - Rozdział 2.mp3"}));
}

// An e-book that meets its book: another format goes beside it with nothing asked; the same format
// is asked about, and stays beside it under a name of its own.
TRIAL("Books: an e-book that is there already") {
    Desk desk;
    twa::Operations queue;
    const twa::Library shelf = found(desk, "/B", Holding::ebooks, Server::audiobookshelf);
    const std::string folder = "Bolesław Prus/Lalka/";

    write_epub(desk, "/P/a.epub", package("Lalka", "Bolesław Prus"));
    write_epub(desk, "/P/b.epub", package("Lalka", "Bolesław Prus"), 5000);
    desk.write_file("/P/c.mobi", mobi("Lalka", "Bolesław Prus"));
    (void)carry(desk, queue, shelf, twa::Operation::Kind::move, {"a.epub"});

    const std::map<std::string, twa::Recognized> known = known_in(desk, "/P", "/B", shelf);
    const auto meets = [&](const std::string& name) {
        return tal::wait(desk.loop, twa::clash_of(tal::Port<tal::fs::Files>{desk.memory}, Path{"/B"}, tal::wait(desk.loop, desk.memory->look(Path{"/P/" + name})).value(), known.at(name), true, 2026));
    };

    OUGHT(!meets("c.mobi").has_value());

    const std::optional<twa::Clash> clash = meets("b.epub");

    OUGHT(clash.has_value() && !clash->comparison.same && clash->settling == twa::Settling::both);
    (void)carry(desk, queue, shelf, twa::Operation::Kind::move, {"b.epub"});
    (void)carry(desk, queue, shelf, twa::Operation::Kind::move, {"c.mobi"});

    SAME(joined(laid(desk, "/B")), joined({folder + "Lalka (2).epub", folder + "Lalka.epub", folder + "Lalka.mobi"}));
}

// A book named by hand goes where that name lays it, its parts under the names they had; one
// without an author waits for that.
TRIAL("Books: named by hand") {
    Desk desk;
    const twa::Library shelf = found(desk, "/B", Holding::audiobooks, Server::audiobookshelf);

    desk.make_folder("/P/x");
    desk.write_file("/P/x/1.mp3", mp3({{"TALB", "Potop"}, {"TIT2", "Rozdział 1"}, {"TRCK", "1/9"}}));
    desk.write_file("/P/x/cover.jpg", "c");
    desk.write_file("/P/y.m4b", "m");

    const std::map<std::string, twa::Recognized> known = known_in(desk, "/P", "/B", shelf);
    const std::optional<twa::Recognized> named = twa::retitled(Path{"/B"}, shelf, Path{"/P/x"}, true, known.at("x"), "Henryk Sienkiewicz - Potop (1886) {Anna Nowak} [Trylogia #2]", 2026);

    OUGHT(named.has_value() && known.at("x").target.empty());

    if (!named) return;

    SAME(named->standing, Standing::moving);
    SAME(named->target, std::string{"Henryk Sienkiewicz/Trylogia/Vol 2 - 1886 - Potop {Anna Nowak}"});
    SAME(goes(*named, "/P/x/1.mp3"), named->target + "/01 - Rozdział 1.mp3");
    SAME(goes(*named, "/P/x/cover.jpg"), named->target + "/cover.jpg");
    SAME(twa::book_of(*named), (Book{"Henryk Sienkiewicz", "Potop", 1886, "Trylogia", "2", "Anna Nowak"}));

    const std::optional<twa::Recognized> again = twa::retitled(Path{"/B"}, shelf, Path{"/P/x"}, true, *named, "Bolesław Prus - Lalka", 2026);

    OUGHT(again.has_value() && goes(*again, "/P/x/1.mp3") == "Bolesław Prus/Lalka/01 - Rozdział 1.mp3");
    OUGHT(!twa::retitled(Path{"/B"}, shelf, Path{"/P/x"}, true, known.at("x"), "Potop", 2026));

    const std::optional<twa::Recognized> file = twa::retitled(Path{"/B"}, shelf, Path{"/P/y.m4b"}, false, known.at("y.m4b"), "Bolesław Prus - Lalka", 2026);

    OUGHT(file.has_value() && file->target == "Bolesław Prus/Lalka/Lalka.m4b");
}

// The card that founds a library: what it holds guessed from recordings with chapters, long ones,
// and e-books; the servers of its kind, the default first; examples of names as the server wants
// them.
TRIAL("Books: a library founded") {
    using twa::Census;

    const auto guessed = [](std::size_t videos, std::size_t sounds, std::size_t chaptered, std::size_t photos, std::size_t readable, std::size_t printed) {
        Census made;

        made.videos = videos;
        made.sounds = sounds;
        made.chaptered = chaptered;
        made.photos = photos;
        made.readable = readable;
        made.printed = printed;

        return twa::guessed(made);
    };

    SAME(guessed(0, 2, 5, 0, 0, 0), Holding::audiobooks);
    SAME(guessed(0, 9, 1, 0, 0, 0), Holding::music);
    SAME(guessed(0, 1, 0, 4, 8, 2), Holding::ebooks);
    SAME(guessed(1, 0, 0, 0, 8, 8), Holding::films);

    Desk desk;

    desk.make_folder("/K/potop");
    desk.write_file("/K/potop/1.mp3", part("Henryk Sienkiewicz", "Potop", "Rozdział 1", "1", "Anna Nowak", potop_tags, 1800));

    const auto card = std::make_shared<twa::FoundingCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/K"});

    QUIETED(desk.loop);
    SAME(card->library().holding, Holding::audiobooks);
    SAME(card->library().server, Server::audiobookshelf);
    SAME(card->examples(), (std::vector<std::pair<std::string, std::string>>{{"potop/1.mp3", "Henryk Sienkiewicz/Trylogia/Vol 2 - 1886 - Potop {Anna Nowak}/Potop.mp3"}}));

    tal::testing::Scene scene{{.screen = {120, 44}}};
    tal::Document document{scene.time()};

    (void)document.children().add(card->viewed());
    scene.show(document);
    scene.wait(0ms);

    for (const std::string& one : {twa::said::library::audiobooks(), twa::said::library::ebooks(), std::string{"Audiobookshelf"}, std::string{"Plex"}}) OUGHT(scene.where(one).has_value());

    OUGHT(!scene.where("Kodi").has_value() && !scene.where("Kavita").has_value() && !scene.where(twa::said::library::nfo()).has_value());

    card->found_as_chosen();
    QUIETED(desk.loop);

    const twa::Shelf shelf = tal::wait(desk.loop, twa::shelf_at(tal::Port<tal::fs::Files>{desk.memory}, Path{"/K"}));

    SAME(shelf.found, twa::Found::library);
    SAME(shelf.library.holding, Holding::audiobooks);
    SAME(shelf.library.server, Server::audiobookshelf);
    SAME(twa::read_shelf(R"({"version": 2, "kind": "ebooks", "server": "plex", "nfo": true, "certain": false})").found, twa::Found::broken);
}

// The folder card of a library of books: its columns, an author with his books, a recording to be
// moved with its series and narrator.
TRIAL("Books: the folder card of a library") {
    Desk desk;
    tal::testing::Scene scene{{.screen = {150, 20}}};
    tal::Document document{scene.time()};

    (void)found(desk, "/B", Holding::audiobooks, Server::audiobookshelf);
    desk.make_folder("/B/Bolesław Prus/1890 - Lalka");
    desk.make_folder("/B/potop");
    desk.write_file("/B/Bolesław Prus/1890 - Lalka/Lalka.mp3", mp3({}));
    desk.write_file("/B/potop/1.mp3", part("Henryk Sienkiewicz", "Potop", "Rozdział 1", "1", "Anna Nowak", potop_tags, 7200));

    const auto card = std::make_shared<twa::FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/B"});

    (void)document.children().add(card->viewed());
    scene.show(document);
    QUIETED(desk.loop);
    scene.wait(0ms);

    for (const std::string& one : {twa::said::shelf::book(), twa::said::shelf::series(), twa::said::shelf::narrator(), std::string{"Henryk Sienkiewicz – Potop"}, std::string{"Trylogia 2"}, std::string{"Anna Nowak"}, std::string{"2:00"},
                                   twa::said::books::books(1, "1")})
        OUGHT(scene.where(one).has_value());

    card->sort(twa::Sorting{twa::Order::narrator, false});
    QUIETED(desk.loop);
    SAME(card->sorting().by, twa::Order::narrator);
}

// The review of a library of books goes into the folders of authors and of series, says what lies
// out of its place, what is junk, and puts it right; nothing is suggested of a book in its place.
TRIAL("Books: a library of them reviewed") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};
    twa::Library shelf = found(desk, "/B", Holding::audiobooks, Server::audiobookshelf);
    const std::string placed = "/B/Henryk Sienkiewicz/Trylogia/Vol 2 - 1886 - Potop {Anna Nowak}";

    // Covers and descriptions are of other trials.
    shelf.nfo = false;
    desk.make_folder(placed);
    desk.make_folder("/B/Henryk Sienkiewicz/ogniem");
    desk.write_file(placed + "/Potop.mp3", part("Henryk Sienkiewicz", "Potop", "Potop", "1", "Anna Nowak", potop_tags));
    desk.write_file(placed + "/strona.url", "junk");
    desk.write_file("/B/Henryk Sienkiewicz/ogniem/1.mp3", part("Henryk Sienkiewicz", "Ogniem i mieczem", "Rozdział 1", "1/2", "Anna Nowak", {{"TDRC", "1884"}, own_field("SERIES", "Trylogia"), own_field("SERIES-PART", "1")}));

    twa::Intake review{files, Path{"/B"}, shelf, twa::Options{}.vetting(), {}, {}, {}};

    QUIETED(desk.loop);

    const auto item = [&review](const std::string& name) {
        const auto one = std::find_if(review.items().begin(), review.items().end(), [&name](const twa::Intake::Item& each) { return each.name == name; });

        OUGHT(one != review.items().end());

        return static_cast<std::size_t>(one - review.items().begin());
    };

    SAME(review.bound(item("Henryk Sienkiewicz")), twa::Bound::fine);
    SAME(review.items()[item("ogniem")].flaws, std::vector<twa::Flaw>{twa::Flaw::misplaced});
    SAME(review.items()[item("Vol 2 - 1886 - Potop {Anna Nowak}")].flaws, std::vector<twa::Flaw>{twa::Flaw::junk});

    twa::Operations queue;
    const tal::Hook asked = review.on<twa::ShelveAsked>([&](twa::ShelveAsked& what) { (void)queue.shelve(what.kind, what.files, what.shelving); });

    review.run();
    QUIETED(desk.loop);
    SAME(joined(laid(desk, "/B")), joined({"Henryk Sienkiewicz/Trylogia/Vol 1 - 1884 - Ogniem i mieczem {Anna Nowak}/01 - Rozdział 1.mp3", "Henryk Sienkiewicz/Trylogia/Vol 2 - 1886 - Potop {Anna Nowak}/Potop.mp3"}));
    OUGHT(!on_disk(desk, "/B/Henryk Sienkiewicz/ogniem"));
}

// A coming in of a book cut short in the middle is finished from the log the library keeps.
TRIAL("Books: a coming in cut short finished") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};
    const tal::Port<tal::fs::Files> slow{desk.slow};
    const twa::Library shelf = found(desk, "/B", Holding::audiobooks, Server::audiobookshelf);
    const std::string there = "/B/Bolesław Prus/Lalka {Jan Kowalski}/";

    desk.make_folder("/P/a");

    for (const char* one : {"1", "2", "3"}) desk.write_file("/P/a/" + std::string{one} + ".mp3", part("Bolesław Prus", "Lalka", "Rozdział " + std::string{one}, one, "Jan Kowalski"));

    twa::Arrival coming;

    coming.entry = tal::wait(desk.loop, desk.memory->look(Path{"/P/a"})).value();
    coming.known = known_in(desk, "/P", "/B", shelf).at("a");

    const twa::Operation::Shelving steps =
        tal::wait(desk.loop, twa::shelving_of(files, Path{"/B"}, shelf, twa::Operation::Kind::move, {coming}, twa::Options{}.vetting(), std::make_shared<twa::SieveMemory>(), 2026));
    auto queue = std::make_shared<twa::Operations>();

    desk.slow->freeze();
    (void)queue->shelve(twa::Operation::Kind::move, slow, steps);

    for (int turns = 0; turns < 60 && !on_disk(desk, there + "01 - Rozdział 1.mp3"); ++turns) {
        desk.slow->thaw();
        desk.slow->freeze();
        QUIETED(desk.loop);
    }

    queue = std::make_shared<twa::Operations>();
    desk.slow->thaw();
    QUIETED(desk.loop);

    const std::optional<twa::TidyLog> log = tal::wait(desk.loop, twa::pending_tidy(slow, Path{"/B"}));

    OUGHT(log.has_value() && !on_disk(desk, there + "03 - Rozdział 3.mp3"));

    if (!log) return;

    (void)queue->finish(twa::Operation::Kind::finish, slow, Path{"/B"}, std::make_shared<twa::TidyLog>(*log));
    QUIETED(desk.loop);
    SAME(laid(desk, "/B").size(), std::size_t{3});
    OUGHT(!on_disk(desk, "/P/a") && all_placed(desk, shelf));
}

// The folders of an author brought in with his series in them: the one that names him with the
// series says both; one that only looks like a name leaves the book to be decided.
TRIAL("Books: folders of an author brought in") {
    Desk desk;
    const twa::Library shelf = found(desk, "/B", Holding::audiobooks, Server::audiobookshelf);

    for (const char* one : {"/P/Henryk Sienkiewicz - Trylogia/1. Ogniem i mieczem", "/P/Henryk Sienkiewicz - Trylogia/2. Potop", "/P/Bolesław Prus/Lalka"}) desk.make_folder(one);

    desk.write_file("/P/Henryk Sienkiewicz - Trylogia/1. Ogniem i mieczem/01.mp3", mp3({}));
    desk.write_file("/P/Henryk Sienkiewicz - Trylogia/2. Potop/01.mp3", mp3({}));
    desk.write_file("/P/Bolesław Prus/Lalka/01.mp3", mp3({}));
    desk.write_file("/P/audiobook 7.mp3", mp3({}));

    const std::map<std::string, twa::Recognized> known = known_in(desk, "/P", "/B", shelf);
    const twa::Recognized& trilogy = known.at("Henryk Sienkiewicz - Trylogia");

    SAME(trilogy.albums, std::size_t{2});
    SAME(goes(trilogy, "/P/Henryk Sienkiewicz - Trylogia/2. Potop/01.mp3"), std::string{"Henryk Sienkiewicz/Trylogia/Vol 2 - Potop/Potop.mp3"});
    SAME(known.at("Bolesław Prus").standing, Standing::deciding);
    SAME(known.at("audiobook 7.mp3").name.title, std::string{"audiobook 7"});
}
