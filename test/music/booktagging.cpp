#include <algorithm>
#include <atomic>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include "tal/archive.hpp"
#include "tal/bytes.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/key.hpp"
#include "tal/meta.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/scene.hpp"
#include "tal/text.hpp"

#include "tal/testing.hpp"

#include "altering.hpp"
#include "bookcard.hpp"
#include "books.hpp"
#include "bookshelf.hpp"
#include "booktags.hpp"
#include "desk.hpp"
#include "epubs.hpp"
#include "folder.hpp"
#include "incoming.hpp"
#include "intake.hpp"
#include "itempane.hpp"
#include "journal.hpp"
#include "library.hpp"
#include "operations.hpp"
#include "options.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "stepping.hpp"

// What the files of books say of them, written: the tags of recordings in each format and the
// packages of EPUB files, as a book comes in, is reviewed or is shown by its card; taken back to
// what they were; what they came from left alone; a coming in cut short finished or taken back.

using namespace std::chrono_literals;

using tal::Path;
using twa::Book;
using twa::Holding;
using twa::Operation;
using twa::Server;
using twa::trial::Desk;
using twa::trial::mp3;

namespace {

using Frames = std::vector<std::pair<std::string, std::string>>;

const Book potop{"Henryk Sienkiewicz", "Potop", 1886, "Trylogia", "2", "Anna Nowak"};

// The bytes of `value`, the highest first, or the lowest first.
std::string number(std::uint32_t value, bool lowest = false) {
    std::string made;

    for (int shift = 24; shift >= 0; shift -= 8) made += static_cast<char>((value >> (lowest ? 24 - shift : shift)) & 0xFFU);

    return made;
}

// A FLAC without sound whose comments are `entries`.
std::string flac(const std::vector<std::string>& entries) {
    std::string comments = number(3, true) + "tal" + number(static_cast<std::uint32_t>(entries.size()), true);

    for (const std::string& one : entries) comments += number(static_cast<std::uint32_t>(one.size()), true) + one;

    return "fLaC" + number(34) + std::string("\x10\x00\x10\x00\x00\x00\x00\x00\x00\x00\x0A\xC4\x42\xF0\x00\x00\x00\x00", 18) + std::string(16, '\0') + '\x84' + number(static_cast<std::uint32_t>(comments.size())).substr(1) + comments;
}

// An atom of MP4 of the type `type` with `content`.
std::string atom(const std::string& type, const std::string& content) { return number(static_cast<std::uint32_t>(content.size() + 8)) + type + content; }

// An M4B without sound whose items of iTunes are `items`, a type and its text each.
std::string m4b(const Frames& items) {
    std::string list;

    for (const auto& [type, text] : items) list += atom(type, atom("data", number(1) + number(0) + text));

    const std::string handler = atom("hdlr", std::string(8, '\0') + "mdirappl" + std::string(9, '\0'));

    return atom("ftyp", "M4B " + number(0)) + atom("moov", atom("mvhd", std::string(100, '\0')) + atom("udta", atom("meta", number(0) + handler + atom("ilst", list)))) + atom("mdat", "sound");
}

// What the tags of the file `where` on the desk say, "key=value" each, in the order of their keys.
std::vector<std::string> told(Desk& desk, const std::string& where) {
    const tal::meta::Description one = tal::wait(desk.loop, tal::meta::described(Path{where}, tal::Port<tal::fs::Files>{desk.memory}));
    std::vector<std::string> made;

    for (const tal::meta::Field& field : one.fields) made.push_back(field.key + "=" + (std::holds_alternative<std::string>(field.value) ? std::get<std::string>(field.value) : std::to_string(std::get<std::int64_t>(field.value))));

    std::sort(made.begin(), made.end());

    return made;
}

// The strings `all`, one under another.
std::string joined(const std::vector<std::string>& all) {
    std::string made;

    for (const std::string& one : all) made += one + "\n";

    return made;
}

// The bytes of the file `where` on the desk as text, or "-" when it is not there.
std::string text_at(Desk& desk, const std::string& where) {
    const std::optional<tal::Bytes> read = tal::wait(desk.loop, desk.memory->read(Path{where}));

    return read ? tal::text::of(*read) : std::string{"-"};
}

// Whether `where` is on the disk of `desk`.
bool on_disk(Desk& desk, const std::string& where) { return tal::wait(desk.loop, desk.memory->look(Path{where})).has_value(); }

// The package of an EPUB of the version `version` titled `title` by `author`, with `more`.
std::string package(const std::string& title, const std::string& author, const std::string& more = {}, const std::string& version = "2.0") {
    return R"(<?xml version="1.0" encoding="utf-8"?><package xmlns="http://www.idpf.org/2007/opf" version=")" + version + R"(" unique-identifier="id"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:identifier id="id">urn:x</dc:identifier><dc:title>)" + title +
           R"(</dc:title><dc:creator id="a">)" + author + "</dc:creator><dc:language>pl</dc:language>" + more + R"(</metadata><manifest><item id="p" href="page.xhtml" media-type="application/xhtml+xml"/></manifest><spine><itemref idref="p"/></spine></package>)";
}

// Writes an EPUB with the package `opf` to `where` on the disk of `desk`, sealed by its rights when
// `sealed`.
void epub_there(Desk& desk, const std::string& where, const std::string& opf, bool sealed = false) {
    const tal::Port<tal::fs::Files> files{desk.memory};
    std::vector<tal::archive::Piece> pieces;
    const auto add = [&](const std::string& name, const std::string& text) {
        const Path at{"/T/" + name};

        desk.make_folder(at.parent().text());
        desk.write_file(at.text(), text);
        pieces.push_back(tal::archive::Piece{at, Path{name}});
    };

    add("mimetype", "application/epub+zip");
    add("META-INF/container.xml", R"(<?xml version="1.0"?><container><rootfiles><rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/></rootfiles></container>)");
    add("OEBPS/content.opf", opf);
    add("OEBPS/page.xhtml", std::string(500, 'x'));

    if (sealed) add("META-INF/rights.xml", "<rights/>");

    desk.make_folder(Path{where}.parent().text());
    (void)tal::wait(desk.loop, tal::archive::packed(Path{where}, tal::archive::Format::zip, pieces, files));
}

// The book the EPUB `where` on the disk of `desk` says it is.
Book epub_told(Desk& desk, const std::string& where) {
    const std::optional<twa::Epub> one = tal::wait(desk.loop, twa::epub_opened(tal::Port<tal::fs::Files>{desk.memory}, Path{where}, 2026));

    return one ? one->described.book : Book{};
}

// The library of `holding` for `server` that corrects tags, founded at /B of the desk.
twa::Library found(Desk& desk, Holding holding, Server server) {
    twa::Library made;

    made.holding = holding;
    made.server = server;
    made.retag = true;
    made.nfo = false;
    desk.make_folder("/B");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/B"}, made));

    return made;
}

// The steps that carry the entry `where` of the desk into `library` at /B, as `kind` does, its tags
// written.
Operation::Shelving carrying(Desk& desk, const twa::Library& library, Operation::Kind kind, const std::string& where, std::optional<twa::Settling> settling = std::nullopt) {
    const tal::Port<tal::fs::Files> files{desk.memory};
    const Path at{where};
    twa::Recognition known{files, Path{"/B"}, library};
    twa::Arrival coming;

    known.start(at.parent(), tal::wait(desk.loop, desk.memory->list(at.parent())), true);
    QUIETED(desk.loop);
    coming.entry = tal::wait(desk.loop, desk.memory->look(at)).value();
    coming.known = *known.of(std::string{at.name()});
    coming.tagging = twa::book_of(coming.known);

    if (settling) {
        coming.clash = twa::Clash{};
        coming.clash->settling = *settling;
    }

    return tal::wait(desk.loop, twa::shelving_of(files, Path{"/B"}, library, kind, {coming}, twa::Options{}.vetting(), std::make_shared<twa::SieveMemory>(), 2026));
}

// The entries of the trash of the library at /B whose names end with `ending`.
std::vector<Path> trashed(Desk& desk, std::string_view ending) {
    std::vector<Path> made;

    if (!on_disk(desk, twa::library_trash(Path{"/B"}).text())) return made;

    for (const tal::fs::Entry& one : tal::wait(desk.loop, desk.memory->list(twa::library_trash(Path{"/B"}))))
        if (one.where.name().ends_with(ending)) made.push_back(one.where);

    return made;
}

}

// The tags of a book in each format of sound: its fields under the keys servers read, the others as
// they were; what a file says rightly is not written; taken back, each file says what it said.
TRIAL("Tagging: a book in the tags of each format, and taken back") {
    struct Case {
        std::string name;
        std::string bytes;
        std::vector<std::string> after;
    };

    const std::vector<Case> cases{
        {"/a/01.mp3", mp3({{"TPE1", "Sienkiewicz Henryk"}, {"TALB", "potop cz 1"}, {"TIT2", "Rozdział 1"}, {"TXXX", std::string{"NARRATOR\0Zły", 13}}, {"TCON", "Audiobook"}}),
         {"TALB=Potop", "TCOM=Anna Nowak", "TCON=Audiobook", "TDRC=1886", "TIT2=Rozdział 1", "TPE1=Henryk Sienkiewicz", "TPE2=Henryk Sienkiewicz", "TRCK=1", "TXXX:NARRATOR=Anna Nowak", "TXXX:SERIES-PART=2", "TXXX:SERIES=Trylogia"}},
        {"/a/01.flac", flac({"ALBUM=Potop", "ALBUM ARTIST=H. S.", "COMPOSER=Jeden", "COMPOSER=Drugi", "DATE=1886-05-01", "SERIES=trylogia", "TRACKNUMBER=7", "MOOD=x"}),
         {"ALBUM=Potop", "ALBUMARTIST=Henryk Sienkiewicz", "ARTIST=Henryk Sienkiewicz", "COMPOSER=Anna Nowak", "DATE=1886-05-01", "MOOD=x", "SERIES-PART=2", "SERIES=Trylogia", "TRACKNUMBER=7"}},
        {"/a/01.m4b", m4b({{"\xA9" "alb", "Potop"}, {"aART", "Henryk Sienkiewicz"}, {"\xA9" "ART", "Obsada"}, {"\xA9nrt", "Anna Nowak"}, {"\xA9" "cmt", "uwaga"}}),
         {"----:com.apple.iTunes:SERIES-PART=2", "----:com.apple.iTunes:SERIES=Trylogia", "aART=Henryk Sienkiewicz", "trkn=1", "\u00A9ART=Obsada", "\u00A9alb=Potop", "\u00A9cmt=uwaga", "\u00A9day=1886", "\u00A9nrt=Anna Nowak", "\u00A9wrt=Anna Nowak"}},
    };

    for (const Case& one : cases) {
        Desk desk;
        const tal::Port<tal::fs::Files> files{desk.memory};

        desk.make_folder("/a");
        desk.write_file(one.name, one.bytes);

        const std::vector<std::string> before = told(desk, one.name);
        const tal::meta::Description held = tal::wait(desk.loop, tal::meta::described(Path{one.name}, files));
        const std::optional<Operation::Trace> step = twa::tagging_of(Path{one.name}, held, potop, twa::Numbered{1, std::nullopt}, 2026);

        OUGHT(step.has_value());

        if (!step) return;

        tal::wait(desk.loop, twa::alter_entry(files, files, step->from, step->before, step->after));
        SAME(joined(told(desk, one.name)), joined(one.after));
        OUGHT(!twa::tagging_of(Path{one.name}, tal::wait(desk.loop, tal::meta::described(Path{one.name}, files)), potop, twa::Numbered{1, std::nullopt}, 2026).has_value());

        // Kept by the journal and read again, the step takes the tags back.
        const twa::Alteration kept = twa::alteration_read(&static_cast<const tal::json::Value&>(twa::alteration_saved(step->before)));

        SAME(kept == step->before, true);
        tal::wait(desk.loop, twa::restore_entry(files, files, step->from, kept, step->after));
        SAME(joined(told(desk, one.name)), joined(before));
    }
}

// What is written and what is not: an artist other than the author stays, a whole cast is no name,
// a field the book does not know stays; the numbers of parts from their places; how the changes of
// many files are told.
TRIAL("Tagging: what changes and what stays") {
    twa::BookTags held{"Potop", "Henryk Sienkiewicz", "Anna Nowak", "Anna Nowak", "", "Trylogia", "02", 1886};

    OUGHT(twa::changes_of(held, potop).empty());

    Book cast = potop;

    cast.narrator = twa::said::books::ensemble();
    held.narrator.clear();
    OUGHT(twa::changes_of(held, cast).empty());
    SAME(twa::changes_of(held, potop), (std::vector<twa::BookChange>{{twa::BookField::narrator, "", "Anna Nowak"}}));

    // A book that knows no series keeps the one of the file; one of another series drops its
    // volume.
    SAME(twa::changes_of(held, Book{"Henryk Sienkiewicz", "Potop"}).size(), std::size_t{0});
    SAME(twa::changes_of(held, Book{"Henryk Sienkiewicz", "Potop", std::nullopt, "Dzieła"}), (std::vector<twa::BookChange>{{twa::BookField::series, "Trylogia", "Dzieła"}, {twa::BookField::volume, "02", ""}}));

    const auto numbers = [](const std::string& place) {
        const twa::Numbered made = twa::numbered_so(place);

        return std::to_string(made.number.value_or(0)) + "/" + std::to_string(made.disc.value_or(0));
    };

    SAME(numbers("A/B/07 - Rozdział 7.mp3"), std::string{"7/0"});
    SAME(numbers("A/B/Disc 2/012.mp3"), std::string{"12/2"});
    SAME(numbers("A/B/Potop.mp3"), std::string{"0/0"});

    twa::BookTags other = held;

    other.title = "Potop cz 1";
    other.numbered = false;

    const std::vector<twa::BookTags> all = twa::counted_tags({held, other, other, held, held});

    SAME(all.size(), std::size_t{2});

    const twa::BookChanges changes = twa::book_changes(all, potop);

    SAME(changes.files, std::size_t{5});
    SAME(changes.fields.size(), std::size_t{3});

    const std::vector<twa::ChangeSaid> said = twa::changes_said(changes);

    OUGHT(said.size() == 3 && said[0].text.substr(said[0].was, said[0].was_end - said[0].was) == "Potop cz 1" && said[0].text.substr(said[0].as) == "Potop");
    SAME(said[2].text.substr(said[2].as), twa::said::books::numbers());
}

// The package of an EPUB written anew: of the version 2 and 3, the authors with what refines them,
// the series in both forms, the rest of the package as it was; what says it rightly is as it was.
TRIAL("Tagging: the package of an EPUB written anew") {
    const auto rewritten = [](const std::string& text, const twa::BookPackage& as) { return twa::opf_rewritten(text, as).value_or("-"); };
    const auto book = [](const std::string& text) { return twa::opf_read(text, 2026).value_or(twa::BookDescription{}).book; };
    const twa::BookPackage as{"Potop", "Henryk Sienkiewicz", "Trylogia", "2", {}};
    const Book wanted{"Henryk Sienkiewicz", "Potop", std::nullopt, "Trylogia", "2", ""};

    const std::string second = rewritten(package("potop.epub", "H. Sienkiewicz", "<dc:publisher>PIW</dc:publisher><!--uwaga-->"), as);

    SAME(book(second), wanted);
    OUGHT(second.find("belongs-to-collection") == std::string::npos && second.find("<dc:publisher>PIW</dc:publisher>") != std::string::npos && second.find("<!--uwaga-->") != std::string::npos);
    OUGHT(second.find(R"(href="page.xhtml")") != std::string::npos && second.find("urn:x") != std::string::npos);
    SAME(rewritten(second, as), second);

    const std::string refined = R"(<meta refines="#a" property="role">aut</meta><meta refines="#a" property="file-as">Zły, Autor</meta><dc:creator id="b">Drugi</dc:creator><meta refines="#b" property="role">aut</meta><dc:creator id="n">Lektor</dc:creator><meta refines="#n" property="role">nrt</meta><meta property="belongs-to-collection" id="s">Seria</meta><meta refines="#s" property="collection-type">set</meta>)";
    const std::string third = rewritten(package("Potop", "Zły Autor", refined, "3.0"), as);

    SAME(book(third), (Book{"Henryk Sienkiewicz", "Potop", std::nullopt, "Trylogia", "2", "Lektor"}));
    OUGHT(third.find("Zły") == std::string::npos && third.find("Drugi") == std::string::npos && third.find("#b") == std::string::npos);
    OUGHT(third.find("Seria") != std::string::npos && third.find(R"(property="group-position">2<)") != std::string::npos && third.find(R"(name="calibre:series_index" content="2")") != std::string::npos);

    // The collection alone, without what Calibre writes, as EPUB 3 says it.
    std::string bare = third;

    for (const std::string& name : {std::string{"calibre:series"}, std::string{"calibre:series_index"}})
        for (std::size_t at = bare.find("\"" + name + "\""); at != std::string::npos; at = bare.find("\"" + name + "\"")) bare.replace(at, name.size() + 2, "\"other\"");

    SAME(book(bare).series + " " + book(bare).volume, std::string{"Trylogia 2"});

    // More authors than there were; a package without a title or an author, its prefix unknown.
    SAME(book(rewritten(package("Potop", "Jeden"), twa::BookPackage{"", "Adam Nowak, Jan Kowal", "", "", {}})).author, std::string{"Adam Nowak, Jan Kowal"});
    SAME(book(rewritten("<opf:package xmlns:opf=\"http://www.idpf.org/2007/opf\"><opf:metadata/></opf:package>", as)), wanted);
    SAME(rewritten("<html/>", as), std::string{"-"});
    OUGHT(rewritten(package("Potop", "Sienkiewicz, Henryk"), as).find(">Henryk Sienkiewicz<") != std::string::npos);
}

// An e-book copied into a library that corrects metadata: the file it came from as it was, that in
// the library with the package it is to have, `mimetype` still first and stored; undone it goes,
// and moved in and undone it comes back byte for byte. One protected goes in as it is.
TRIAL("Tagging: an EPUB carried in, its package written, and taken back") {
    for (const Operation::Kind kind : {Operation::Kind::copy, Operation::Kind::move}) {
        Desk desk;
        const tal::Port<tal::fs::Files> files{desk.memory};
        const twa::Library shelf = found(desk, Holding::ebooks, Server::kavita);
        const std::string from = "/P/Henryk Sienkiewicz - Trylogia 2 - Potop.epub";
        const std::string to = "/B/Henryk Sienkiewicz/Trylogia/Trylogia - 02 - Potop.epub";

        epub_there(desk, from, package("Potop", "Sienkiewicz, Henryk"));

        const std::string was = text_at(desk, from);
        twa::Operations queue;
        const std::shared_ptr<Operation> made = queue.shelve(kind, files, carrying(desk, shelf, kind, from));

        QUIETED(desk.loop);
        SAME(made->stage(), twa::Stage::done);
        SAME(made->done(), made->total());
        SAME(text_at(desk, from), kind == Operation::Kind::copy ? was : std::string{"-"});
        SAME(epub_told(desk, to), (Book{"Henryk Sienkiewicz", "Potop", std::nullopt, "Trylogia", "2", ""}));

        const std::string now = text_at(desk, to);

        SAME(now.substr(0, 4) + now.substr(8, 2) + now.substr(26, 4) + now.substr(30, 28), "PK\x03\x04" + std::string(2, '\0') + std::string("\x08\x00\x00\x00", 4) + "mimetypeapplication/epub+zip");
        SAME(trashed(desk, "Potop.epub").size(), std::size_t{1});
        SAME(text_at(desk, trashed(desk, "Potop.epub").front().text()), was);
        OUGHT(!on_disk(desk, twa::shelve_log(Path{"/B"}).text()) && !on_disk(desk, "/B/.twa/shelve-marks.json"));

        const std::shared_ptr<Operation> undone = queue.replay(Operation::Kind::undo, files, made->traces(), "");

        QUIETED(desk.loop);
        SAME(undone->stage(), twa::Stage::done);
        SAME(text_at(desk, from), was);
        OUGHT(!on_disk(desk, to));

        const std::shared_ptr<Operation> again = queue.replay(Operation::Kind::redo, files, made->traces(), "");

        QUIETED(desk.loop);
        SAME(again->stage(), twa::Stage::done);
        SAME(epub_told(desk, to).series, std::string{"Trylogia"});
    }

    Desk desk;
    const twa::Library shelf = found(desk, Holding::ebooks, Server::kavita);

    epub_there(desk, "/P/Henryk Sienkiewicz - Potop.epub", package("potop", "H. S."), true);
    OUGHT(carrying(desk, shelf, Operation::Kind::copy, "/P/Henryk Sienkiewicz - Potop.epub").after.empty());
}

// An EPUB written anew, stopped before it stands whole in its place: nothing of it is left, even
// when the program ends right after.
TRIAL("Tagging: an EPUB stopped while it is written leaves nothing") {
    struct Halting final : tal::fs::Memory {
        std::atomic<bool> halted{false};

        tal::Task<void> move(const Path&, const Path&, tal::fs::Moving) override {
            return [](std::atomic<bool>& reached) -> tal::Task<void> {
                const tal::Pending<void> never;

                reached = true;
                co_await never.task();
            }(halted);
        }
    };

    Desk desk;
    const auto memory = std::make_shared<Halting>();
    const tal::Port<tal::fs::Files> files{memory};

    epub_there(desk, "/P/a.epub", package("Potop", "Henryk Sienkiewicz"));
    tal::wait(desk.loop, memory->make(Path{"/B"}));
    tal::wait(desk.loop, memory->write(Path{"/a.epub"}, tal::bytes(text_at(desk, "/P/a.epub"))));

    {
        tal::Loop loop;
        tal::Scope scope{loop};

        scope.run(twa::write_epub(files, Path{"/a.epub"}, Path{"/B/b.epub"}, twa::BookPackage{"Potop", "Henryk Sienkiewicz", "Trylogia", "2", {}}));

        UNTIL(loop, memory->halted.load());
        SAME(tal::wait(loop, memory->list(Path{"/B"})).size(), std::size_t{1});

        scope.cancel();
    }

    UNTIL(desk.loop, tal::wait(desk.loop, memory->list(Path{"/B"})).empty());
}

// A recording copied into a library: its tags written there, its parts where they came from as they
// were. One of its files that meets another there leaves that one alone, whether it is passed over
// or goes in beside it: then its tags go into it under its name there.
TRIAL("Tagging: a recording copied in leaves what it came from alone") {
    for (const twa::Answer answer : {twa::Answer::skip, twa::Answer::both}) {
        Desk desk;
        const tal::Port<tal::fs::Files> files{desk.memory};
        const twa::Library shelf = found(desk, Holding::audiobooks, Server::jellyfin);
        const std::string source = "/P/Henryk Sienkiewicz - Potop (czyta Anna Nowak)";
        const std::string folder = "/B/Henryk Sienkiewicz/Potop";
        std::vector<std::string> was;

        desk.make_folder(source);

        for (const char* one : {"1", "2"}) {
            const std::string where = source + "/" + one + ".mp3";

            desk.write_file(where, mp3({{"TIT2", "Rozdział " + std::string{one}}}));
            was.push_back(text_at(desk, where));
        }

        const Operation::Shelving steps = carrying(desk, shelf, Operation::Kind::copy, source);

        SAME(steps.after.size(), std::size_t{2});
        SAME(steps.after.front().from.text(), folder + "/01 - Rozdział 1.mp3");

        // Another file comes into the place of the second meanwhile.
        desk.make_folder(folder);
        desk.write_file(folder + "/02 - Rozdział 2.mp3", "inny");

        twa::Operations queue;
        const std::shared_ptr<Operation> made = queue.shelve(Operation::Kind::copy, files, steps);

        QUIETED(desk.loop);
        SAME(made->stage(), twa::Stage::asking);

        // Cut short at the question, nothing of what stands there is taken for its own.
        const std::optional<twa::TidyLog> log = tal::wait(desk.loop, twa::pending_tidy(files, Path{"/B"}));

        OUGHT(log.has_value() && std::none_of(log->steps.begin(), log->steps.end(), [&folder](const twa::TidyStep& one) { return one.doing && one.to.same(Path{folder + "/02 - Rozdział 2.mp3"}); }));
        made->answer(answer);
        QUIETED(desk.loop);
        SAME(made->stage(), twa::Stage::done);
        SAME(made->done(), made->total());
        SAME(text_at(desk, folder + "/02 - Rozdział 2.mp3"), std::string{"inny"});
        SAME(text_at(desk, source + "/1.mp3") + text_at(desk, source + "/2.mp3"), was[0] + was[1]);

        const std::string tags = joined(told(desk, folder + "/01 - Rozdział 1.mp3"));

        for (const std::string one : {"TALB=Potop", "TPE2=Henryk Sienkiewicz", "TCOM=Anna Nowak", "TRCK=1"}) OUGHT(tags.find(one) != std::string::npos);

        // The journal calls it by the folder of the book, not by a film it has not.
        twa::Journal::Record record;

        record.act = twa::Journal::Act::shelve;

        for (const Operation::Trace& one : made->traces()) record.steps.push_back(twa::Journal::Step{one, false});

        SAME(twa::described(record), twa::said::journal::shelve_named("Potop"));

        const Path last = made->traces().back().from;

        SAME(made->traces().back().deed, Operation::Deed::altered);
        SAME(joined(told(desk, last.text())).find(answer == twa::Answer::skip ? "TRCK=1" : "TRCK=2") != std::string::npos, true);
        OUGHT(!last.same(Path{folder + "/02 - Rozdział 2.mp3"}));
    }
}

// The log of a coming in: its plan written once and the marks of its steps apart, read together;
// marks of another plan are passed. A step passed over is not taken back: what stands where it
// would have gone is not its own.
TRIAL("Tagging: the log of a coming in, its marks, and a step passed over") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};

    (void)found(desk, Holding::audiobooks, Server::jellyfin);

    twa::TidyLog log;
    Operation::Trace tag{Operation::Deed::altered, Path{"/B/a.mp3"}, Path{"/B/a.mp3"}, {}, {}, {}};

    tag.before.tags = tal::meta::Edit{};
    tag.before.tags->album = "stary";
    tag.after.tags = tal::meta::Edit{};
    tag.after.tags->album = "Potop";
    log.shelving = true;
    log.when = std::chrono::system_clock::time_point{1000s};
    log.steps = {twa::TidyStep{twa::TidyStep::Deed::copy, Path{"/P/a.mp3"}, Path{"/B/a.mp3"}}, twa::TidyStep{twa::TidyStep::Deed::copy, Path{"/P/b.mp3"}, Path{"/B/b.mp3"}}, twa::tag_step(tag)};
    desk.make_folder("/P");
    desk.write_file("/P/a.mp3", mp3({{"TALB", "stary"}}));
    desk.write_file("/P/b.mp3", "b");
    desk.write_file("/B/b.mp3", "inny");
    tal::wait(desk.loop, twa::write_log(files, Path{"/B"}, log));

    const std::string plan = text_at(desk, twa::shelve_log(Path{"/B"}).text());

    // The first copied, the second passed over, the tags written.
    tal::wait(desk.loop, desk.memory->copy(Path{"/P/a.mp3"}, Path{"/B/a.mp3"}));
    log.steps[0].done = true;
    log.steps[1].done = true;
    log.steps[1].skipped = true;
    tal::wait(desk.loop, twa::write_log(files, Path{"/B"}, log));
    SAME(text_at(desk, twa::shelve_log(Path{"/B"}).text()), plan);

    const std::optional<twa::TidyLog> read = tal::wait(desk.loop, twa::pending_tidy(files, Path{"/B"}));

    OUGHT(read.has_value() && read->steps == log.steps);

    if (!read) return;

    const std::vector<Operation::Trace> traces = tal::wait(desk.loop, twa::carried_out(files, Path{"/B"}, std::make_shared<twa::TidyLog>(*read)));

    SAME(traces.size(), std::size_t{2});
    SAME(traces.back() == tag, true);
    SAME(joined(told(desk, "/B/a.mp3")), std::string{"TALB=Potop\n"});
    SAME(text_at(desk, "/B/b.mp3"), std::string{"inny"});
    OUGHT(!on_disk(desk, "/B/.twa/shelve-marks.json"));

    // Marks left behind by another coming in say nothing of the next.
    log.replanned = true;
    tal::wait(desk.loop, twa::write_log(files, Path{"/B"}, log));
    tal::wait(desk.loop, twa::write_log(files, Path{"/B"}, log));
    OUGHT(on_disk(desk, "/B/.twa/shelve-marks.json"));

    for (twa::TidyStep& one : log.steps) one.done = one.skipped = false;

    log.when += 1s;
    tal::wait(desk.loop, desk.memory->write(twa::shelve_log(Path{"/B"}), tal::bytes(tal::json::written(log.saved(), true))));
    SAME(tal::wait(desk.loop, twa::pending_tidy(files, Path{"/B"})).value_or(twa::TidyLog{}).done(), std::size_t{0});

    // Taken back: the copy goes, what stood in the place of the one passed over stays.
    log.steps[0].done = log.steps[1].done = log.steps[1].skipped = log.steps[2].done = true;
    tal::wait(desk.loop, twa::take_back_steps(files, Path{"/B"}, std::make_shared<twa::TidyLog>(log)));
    OUGHT(!on_disk(desk, "/B/a.mp3"));
    SAME(text_at(desk, "/B/b.mp3"), std::string{"inny"});
}

// A coming in cut short while the tags are written: finished from its log, all is as if it went
// whole; taken back, all is as it was.
TRIAL("Tagging: a coming in cut short finished, or taken back") {
    for (const bool finishing : {true, false}) {
        Desk desk;
        const tal::Port<tal::fs::Files> files{desk.memory};
        const tal::Port<tal::fs::Files> slow{desk.slow};
        const twa::Library shelf = found(desk, Holding::ebooks, Server::kavita);
        const std::string from = "/P/Henryk Sienkiewicz - Trylogia 2 - Potop.epub";
        const std::string to = "/B/Henryk Sienkiewicz/Trylogia/Trylogia - 02 - Potop.epub";

        epub_there(desk, from, package("Potop", "Sienkiewicz, Henryk"));

        const std::string was = text_at(desk, from);
        const Operation::Shelving steps = carrying(desk, shelf, Operation::Kind::move, from);
        auto queue = std::make_shared<twa::Operations>();

        desk.slow->freeze();
        (void)queue->shelve(Operation::Kind::move, slow, steps);

        // Stopped once the file it was is in the trash and the new one not yet in its place.
        for (int turns = 0; turns < 400 && (trashed(desk, "was-Trylogia - 02 - Potop.epub").empty() || on_disk(desk, to)); ++turns) {
            desk.slow->thaw();
            desk.slow->freeze();
            QUIETED(desk.loop);
        }

        OUGHT(!on_disk(desk, to) && !on_disk(desk, from));
        queue = std::make_shared<twa::Operations>();
        desk.slow->thaw();
        QUIETED(desk.loop);

        const std::optional<twa::TidyLog> log = tal::wait(desk.loop, twa::pending_tidy(slow, Path{"/B"}));

        OUGHT(log.has_value());

        if (!log) return;

        const std::shared_ptr<Operation> going = queue->finish(finishing ? Operation::Kind::finish : Operation::Kind::take_back, slow, Path{"/B"}, std::make_shared<twa::TidyLog>(*log));

        QUIETED(desk.loop);
        SAME(going->stage(), twa::Stage::done);

        if (finishing) {
            SAME(epub_told(desk, to).series, std::string{"Trylogia"});
            SAME(going->traces().back().deed, Operation::Deed::altered);
        } else {
            SAME(text_at(desk, from), was);
            OUGHT(!on_disk(desk, to));
        }
    }
}

// A library that corrects tags under review: a book in its place whose files say it otherwise is
// told ("other tags"), with what changes in its pane, and put right at once; then nothing is told.
// One that does not correct them tells nothing.
TRIAL("Tagging: a library reviewed") {
    for (const bool retag : {true, false}) {
        Desk desk;
        tal::testing::Scene scene{{.screen = {100, 40}}};
        tal::Document document{scene.time()};
        const tal::Port<tal::fs::Files> files{desk.memory};
        twa::Library shelf = found(desk, Holding::audiobooks, Server::jellyfin);
        const std::string folder = "/B/Henryk Sienkiewicz/Trylogia 2 - Potop (1886)";

        shelf.retag = retag;
        desk.make_folder(folder);

        for (const char* one : {"1", "2"}) desk.write_file(folder + "/0" + one + " - Rozdział " + one + ".mp3", mp3({{"TPE1", "Henryk Sienkiewicz"}, {"TALB", "Potop"}, {"TIT2", "Rozdział " + std::string{one}}, {"TCOM", "Anna Nowak"}, {"TDRC", "1886"}}));

        const auto review = [&] {
            auto made = std::make_shared<twa::Intake>(files, Path{"/B"}, shelf, twa::Options{}.vetting(), twa::Furnish{}, std::vector<std::shared_ptr<twa::Source>>{}, std::vector<std::shared_ptr<twa::Source>>{});

            UNTIL(desk.loop, !made->recognizing() && !made->checking());
            QUIETED(desk.loop);

            return made;
        };
        const auto place = [](const twa::Intake& one) {
            std::size_t at = 0;

            while (at < one.items().size() && one.items()[at].name != "Trylogia 2 - Potop (1886)") ++at;

            return at;
        };
        const auto flawed = [](const twa::Intake::Item& one) { return std::find(one.flaws.begin(), one.flaws.end(), twa::Flaw::tags) != one.flaws.end(); };

        const std::shared_ptr<twa::Intake> first = review();
        const std::size_t at = place(*first);

        OUGHT(at < first->items().size());

        if (at >= first->items().size()) return;

        SAME(flawed(first->items()[at]), retag);
        SAME(first->items()[at].chosen, retag);

        if (!retag) continue;

        auto pane = std::make_shared<twa::ItemPane>(first);

        (void)document.children().add(pane);
        scene.show(document);
        pane->show(at);
        scene.wait(0ms);

        for (const std::string& one : {twa::said::review::other_tags(), twa::said::books::tags() + " · " + twa::said::books::files(2, "2"), twa::said::books::field::series(), std::string{"→ Trylogia"}}) OUGHT(scene.where(one).has_value());

        twa::Operations queue;
        std::shared_ptr<Operation> operation;
        const tal::Hook asked = first->on<twa::ShelveAsked>([&](twa::ShelveAsked& what) { operation = queue.shelve(what.kind, what.files, what.shelving); });

        first->run();
        QUIETED(desk.loop);
        OUGHT(operation != nullptr && operation->stage() == twa::Stage::done);
        OUGHT(joined(told(desk, folder + "/02 - Rozdział 2.mp3")).find("TXXX:SERIES=Trylogia") != std::string::npos);
        OUGHT(joined(told(desk, folder + "/02 - Rozdział 2.mp3")).find("TRCK=2") != std::string::npos);

        // The disk of the trials does not stamp a folder when a file in it is written anew.
        tal::wait(desk.loop, desk.memory->change(Path{folder}, tal::fs::Changing{std::nullopt, std::chrono::system_clock::now() + 1h, std::nullopt}));

        const std::shared_ptr<twa::Intake> again = review();

        OUGHT(!flawed(again->items()[place(*again)]));
    }
}

// The card of a book shows what its tags are to say otherwise and writes them on Ctrl+S, whatever
// the library corrects by itself: the steps are asked of the queue, and once done the card says the
// tags agree.
TRIAL("Tagging: the card of a book writes its tags") {
    Desk desk;
    tal::testing::Scene scene{{.screen = {100, 40}}};
    tal::Document document{scene.time()};
    const tal::Port<tal::fs::Files> files{desk.memory};
    const std::string folder = "/B/Henryk Sienkiewicz/Potop";

    (void)found(desk, Holding::audiobooks, Server::jellyfin);
    desk.make_folder(folder);
    desk.write_file(folder + "/Potop.mp3", mp3({{"TPE1", "Henryk Sienkiewicz"}, {"TALB", "Potop"}}));

    const auto shelf_card = std::make_shared<twa::FolderCard>(files, Path{"/B/Henryk Sienkiewicz"});
    const auto card = std::make_shared<twa::BookCard>(files);

    QUIETED(desk.loop);
    shelf_card->point("Potop");
    card->follow(*shelf_card);
    UNTIL(desk.loop, card->stage() == twa::BookCard::Stage::ready);
    QUIETED(desk.loop);
    SAME(card->changes().files, std::size_t{1});

    const auto view = std::dynamic_pointer_cast<twa::BookView>(card->viewed());
    std::vector<Operation::Trace> steps;
    tal::Pending<twa::TaggingOutcome> outcome;
    const tal::Hook asked = card->on<twa::TaggingAsked>([&steps, &outcome](twa::TaggingAsked& what) {
        steps = what.steps;
        outcome = what.outcome;
    });

    (void)document.children().add(view);
    scene.show(document);
    scene.wait(0ms);

    for (const std::string& one : {twa::said::books::tags_group(), std::string{"→ Henryk Sienkiewicz"}, twa::said::books::save_tags(1, "1"), twa::said::books::write_tags()}) OUGHT(scene.where(one).has_value());

    view->focus_in();
    scene.press(*tal::Key::from_string("Ctrl+S"));
    QUIETED(desk.loop);
    SAME(steps.size(), std::size_t{1});
    SAME(card->writing(), twa::BookCard::Writing::going);

    twa::Operations queue;
    const std::shared_ptr<Operation> made = queue.replay(Operation::Kind::alter, files, steps, "Potop");

    QUIETED(desk.loop);
    SAME(made->stage(), twa::Stage::done);
    outcome.settle(twa::TaggingOutcome{});
    QUIETED(desk.loop);
    UNTIL(desk.loop, card->stage() == twa::BookCard::Stage::ready);
    QUIETED(desk.loop);
    SAME(card->changes().files, std::size_t{0});
    scene.wait(0ms);
    OUGHT(!scene.where(twa::said::books::write_tags()).has_value());
    OUGHT(joined(told(desk, folder + "/Potop.mp3")).find("TPE2=Henryk Sienkiewicz") != std::string::npos);
}

// The card of a book in the screen: while the queue works on its file the tags are not written and
// the card says why; once the queue is done they are, as one operation of it.
TRIAL("Tagging: the card of a book in the screen, its file worked on by the queue") {
    Desk desk;
    tal::testing::Scene scene{{.screen = {140, 40}}};
    tal::Document document{scene.time()};
    const tal::Port<tal::fs::Files> files{desk.slow};
    const std::string folder = "/B/Henryk Sienkiewicz/Potop";

    (void)found(desk, Holding::audiobooks, Server::jellyfin);
    desk.make_folder(folder);
    desk.make_folder("/out");
    desk.write_file(folder + "/Potop.mp3", mp3({{"TPE1", "Henryk Sienkiewicz"}, {"TALB", "Potop"}}));

    const auto screen = std::make_shared<twa::Screen>(files, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes}, tal::Port<tal::Desktop>{desk.desktop}, Path{"/B/Henryk Sienkiewicz"});
    tal::Layers& layers = document.children().add<tal::Layers>();

    (void)layers.open(screen);
    scene.show(document);
    screen->begin();
    QUIETED(desk.loop);

    auto& shelf_card = dynamic_cast<twa::FolderCard&>(*screen->workspace().panes().front()->card());
    const auto card = std::make_shared<twa::BookCard>(files);

    shelf_card.point("Potop");
    (void)screen->workspace().add(card, *screen->workspace().panes().front());
    card->follow(shelf_card);
    UNTIL(desk.loop, card->stage() == twa::BookCard::Stage::ready);
    QUIETED(desk.loop);

    desk.slow->freeze();

    const std::shared_ptr<Operation> going = screen->operations().add(Operation::Kind::copy, files, {tal::wait(desk.loop, desk.memory->look(Path{folder + "/Potop.mp3"})).value()}, Path{"/out"});

    card->write();
    QUIETED(desk.loop);
    OUGHT(!going->finished());
    SAME(card->writing(), twa::BookCard::Writing::none);
    SAME(card->trouble(), twa::said::operations::occupied());
    SAME(card->changes().files, std::size_t{1});

    desk.slow->thaw();
    UNTIL(desk.loop, going->finished());
    card->write();
    UNTIL(desk.loop, card->writing() == twa::BookCard::Writing::none && card->stage() == twa::BookCard::Stage::ready);
    QUIETED(desk.loop);
    SAME(card->trouble(), std::string{});
    SAME(card->changes().files, std::size_t{0});
    OUGHT(joined(told(desk, folder + "/Potop.mp3")).find("TPE2=Henryk Sienkiewicz") != std::string::npos);
}

// The exchange of an EPUB for one written anew goes on from wherever it was cut short: nothing done
// yet, the new one written, the old one away in the trash too (the new one written or not), all of
// it done. One there already is not written again. Without any of them it says so.
TRIAL("Tagging: an EPUB exchanged, cut short anywhere") {
    const std::string where = "/B/Potop.epub";
    const std::string kept = "/B/.twa/trash/Potop.epub";
    const std::string fresh = "/B/.twa/trash/rewritten-Potop.epub";
    twa::BookPackage was;
    twa::BookPackage as{"Potop", "Henryk Sienkiewicz", "", "", {}};

    was.kept = Path{kept};
    as.kept = Path{fresh};

    for (const auto& [standing, original, written] : {std::tuple{true, false, false}, std::tuple{true, false, true}, std::tuple{false, true, true}, std::tuple{false, true, false}, std::tuple{true, true, false}}) {
        Desk desk;
        const tal::Port<tal::fs::Files> files{desk.memory};

        (void)found(desk, Holding::ebooks, Server::kavita);

        for (const char* one : {"/B/.twa", "/B/.twa/trash"})
            if (!on_disk(desk, one)) desk.make_folder(one);

        epub_there(desk, "/old.epub", package("potop", "H. S."));

        const std::string old = text_at(desk, "/old.epub");
        const bool done = standing && original;

        if (standing) desk.write_file(where, done ? "new" : old);

        if (original) desk.write_file(kept, old);

        if (written) desk.write_file(fresh, "new");

        tal::wait(desk.loop, twa::exchange_epub(files, files, Path{where}, was, as));
        SAME(text_at(desk, kept), old);
        OUGHT(!on_disk(desk, fresh));

        if (written || done) SAME(text_at(desk, where), std::string{"new"});
        else SAME(epub_told(desk, where).title, std::string{"Potop"});
    }

    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};
    std::optional<tal::Kind> met;

    (void)found(desk, Holding::ebooks, Server::kavita);

    try {
        tal::wait(desk.loop, twa::exchange_epub(files, files, Path{where}, was, as));
    } catch (const tal::Trouble& why) {
        met = why.kind();
    }

    SAME(met, std::optional<tal::Kind>{tal::Kind::missing});
}
