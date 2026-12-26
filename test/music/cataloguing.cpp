#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "tal/archive.hpp"
#include "tal/bytes.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/scene.hpp"
#include "tal/text.hpp"

#include "tal/testing.hpp"

#include "bookcard.hpp"
#include "books.hpp"
#include "bookshelf.hpp"
#include "booksources.hpp"
#include "decisions.hpp"
#include "desk.hpp"
#include "editions.hpp"
#include "folder.hpp"
#include "inquiry.hpp"
#include "intake.hpp"
#include "itempane.hpp"
#include "library.hpp"
#include "operations.hpp"
#include "options.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "seeking.hpp"
#include "seeksections.hpp"
#include "shelving.hpp"

// Books at their sources: the records of the National Library of Poland as they are (what its
// catalogue answered on 25 December 2026, cut to what is read) and the works of Open Library as its
// documentation describes them; the editions joined and weighed; what comes in named by one, with
// its cover and its description; a name given by hand that stays; the review; the card of a book.

using namespace std::chrono_literals;

using tal::Path;
using twa::Book;
using twa::BookClues;
using twa::BookEdition;
using twa::Holding;
using twa::Server;
using twa::Standing;
using twa::trial::Desk;
using twa::trial::mp3;

namespace {

using Frames = std::vector<std::pair<std::string, std::string>>;

// The field of MARC `tag` with the subfields `parts`, one letter and its value each.
std::string field(const std::string& tag, const std::vector<std::pair<std::string, std::string>>& parts) {
    std::string made = R"({")" + tag + R"(":{"ind1":" ","ind2":" ","subfields":[)";

    for (std::size_t at = 0; at < parts.size(); ++at) made += (at > 0 ? "," : "") + (R"({")" + parts[at].first + R"(":")" + parts[at].second + R"("})");

    return made + "]}}";
}

// A record of the library numbered `id`, of the kind `kind` and the year `year`, with `fields`.
std::string record(int id, const std::string& kind, const std::string& year, const std::vector<std::string>& fields) {
    std::string made = R"({"id":)" + std::to_string(id) + R"(,"kind":")" + kind + R"(","publicationYear":")" + year + R"(","marc":{"leader":"04230nim a2201069 i 4500","fields":[{"001":"b"},{"008":"070608s2007    pl nnn         nn   pol  "})";

    for (const std::string& one : fields) made += "," + one;

    return made + "]}}";
}

// The answer of the library with `records`.
std::string answer(const std::vector<std::string>& records) {
    std::string made = R"({"nextPage":"","bibs":[)";

    for (std::size_t at = 0; at < records.size(); ++at) made += (at > 0 ? "," : "") + records[at];

    return made + "]}";
}

const std::string sienkiewicz = field("100", {{"a", "Sienkiewicz, Henryk"}, {"d", "(1846-1916)"}});

// "Potop" read by Marek Walczak, on three discs; by Michał Białecki, in a series of its publisher,
// without a length; by Mieczysław Voit, saying nothing else.
const std::string walczak = record(1919821, "audiobook", "2007", {field("020", {{"a", "978-83-60313-14-5"}}), field("046", {{"k", "1886"}}), sienkiewicz, field("245", {{"a", "Potop /"}, {"c", "Henryk Sienkiewicz."}}),
                                                                   field("260", {{"a", "[Katowice] :"}, {"b", "Wydawnictwo Aleksandria,"}, {"c", "[2007]."}}), field("306", {{"a", "171400"}, {"a", "193900"}, {"a", "134700"}}),
                                                                   field("511", {{"a", "Czyta Marek Walczak."}}), field("700", {{"a", "Fox, Marta"}, {"e", "Komentarz"}}), field("700", {{"a", "Walczak, Marek"}, {"e", "Wykonanie"}})});
const std::string bialecki = record(2173714, "audiobook", "2007", {sienkiewicz, field("245", {{"a", "Potop /"}, {"c", "Henryk Sienkiewicz."}}), field("300", {{"a", "2 płyty audio (CD) :"}}),
                                                                    field("490", {{"a", "Lektury obowiązkowe Gazety Wyborczej ;"}, {"v", "6"}}), field("511", {{"a", "Czyta Michał Białecki."}}), field("830", {{"a", "Lektury obowiązkowe Gazety Wyborczej"}, {"v", "6"}})});
const std::string voit = record(2266339, "audiobook", "2008", {sienkiewicz, field("245", {{"a", "Potop /"}}), field("511", {{"a", "Czyta Mieczysław Voit."}})});

// The answer of Open Library with "Potop" as the edition of The Deluge.
const std::string deluge = R"({"numFound":1,"docs":[{"key":"/works/OL1W","title":"The Deluge","author_name":["Henryk Sienkiewicz"],"first_publish_year":1886,"cover_i":77,
    "editions":{"numFound":1,"docs":[{"key":"/books/OL9M","title":"Potop","language":["pol"]}]}}]})";

// The edition the record `text` describes.
BookEdition edition(const std::string& text) { return twa::library_edition(tal::json::parsed(text)).value_or(BookEdition{}); }

// A PNG `wide` pixels wide, of which only the head is of use.
std::string png_of(unsigned wide) {
    std::string made{"\x89PNG\r\n\x1a\n", 8};
    const auto number = [&made](unsigned one) {
        for (int shift = 24; shift >= 0; shift -= 8) made += static_cast<char>((one >> shift) & 0xFFU);
    };

    number(13);
    made += "IHDR";
    number(wide);
    number(wide);
    made += std::string{"\x08\x02\x00\x00\x00", 5};
    number(0);

    return made;
}

// The tags of a part of a recording of `book` by Henryk Sienkiewicz, `seconds` long.
std::string part(const std::string& book, const std::string& number, const std::string& narrator, Frames more = {}, int seconds = 1) {
    Frames all{{"TPE1", "Henryk Sienkiewicz"}, {"TALB", book}, {"TIT2", "Rozdział " + number}, {"TRCK", number}};

    if (!narrator.empty()) all.emplace_back("TCOM", narrator);

    all.insert(all.end(), more.begin(), more.end());

    return mp3(all, std::chrono::seconds{seconds});
}

// A frame of ID3 with a front cover, the picture `picture` in it.
std::pair<std::string, std::string> covered(const std::string& picture) { return {"APIC", "image/png" + std::string(1, '\0') + "\x03" + std::string(1, '\0') + picture}; }

// The library of `holding` for `server` founded at /B of the desk.
twa::Library found(Desk& desk, Holding holding, Server server, const std::string& also = {}) {
    twa::Library made;

    made.holding = holding;
    made.server = server;
    desk.make_folder("/B");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/B"}, made));

    if (!also.empty()) desk.make_folder(also);

    return made;
}

// The sources of books.
std::vector<std::shared_ptr<twa::Source>> sources() { return {std::make_shared<twa::NationalLibrarySource>(), std::make_shared<twa::OpenLibrarySource>()}; }

// The text of the file `where` on the desk, or "-" when it is not there.
std::string text_at(Desk& desk, const std::string& where) {
    const std::optional<tal::Bytes> read = tal::wait(desk.loop, desk.memory->read(Path{where}));

    return read ? tal::text::of(*read) : std::string{"-"};
}

// The intake that moves the entries `names` of /P into the library `library` at /B, settled, its
// steps carried by `queue` once it runs.
struct Coming {
    Coming(Desk& on, twa::Library library, const std::vector<std::string>& names) : desk(on) {
        const tal::Port<tal::fs::Files> files{desk.memory};
        std::vector<tal::fs::Entry> entries;

        for (const std::string& name : names) entries.push_back(tal::wait(desk.loop, desk.memory->look(Path{"/P/" + name})).value());

        auto recognition = std::make_shared<twa::Recognition>(files, Path{"/B"}, library);

        recognition->start(Path{"/P"}, entries);
        intake = std::make_shared<twa::Intake>(files, Path{"/B"}, library, twa::Operation::Kind::move, Path{"/P"}, entries, twa::Options{}.vetting(), twa::Furnish{}, recognition, sources());
        carried = intake->on<twa::ShelveAsked>([this](twa::ShelveAsked& what) { operation = queue.shelve(what.kind, what.files, what.shelving); });
        settle();
    }

    // Waits until the sources have answered, each at its pace, and all is weighed.
    void settle() {
        UNTIL(desk.loop, !intake->recognizing());
        QUIETED(desk.loop);
    }

    // The item named `name`.
    [[nodiscard]] std::size_t at(const std::string& name) const {
        const auto one = std::find_if(intake->items().begin(), intake->items().end(), [&name](const twa::Intake::Item& each) { return each.name == name; });

        OUGHT(one != intake->items().end());

        return static_cast<std::size_t>(one - intake->items().begin());
    }

    [[nodiscard]] twa::Intake::Item item(const std::string& name) const { return intake->items()[at(name)]; }

    // Carries in what is chosen.
    void run() {
        intake->run();
        QUIETED(desk.loop);
        OUGHT(operation != nullptr && operation->stage() == twa::Stage::done);
    }

    Desk& desk;
    twa::Operations queue;
    std::shared_ptr<twa::Intake> intake;
    std::shared_ptr<twa::Operation> operation;
    tal::Hook carried;
};

// What `item` is furnished with: "cover.png · from".
std::vector<std::string> added(const twa::Intake::Item& item) {
    std::vector<std::string> made;

    for (const twa::Furnishing& one : item.adds) made.push_back(one.to.text() + " · " + one.from);

    return made;
}

// The review of the library `library` at /B, settled.
std::shared_ptr<twa::Intake> reviewed(Desk& desk, const twa::Library& library) {
    auto made = std::make_shared<twa::Intake>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/B"}, library, twa::Options{}.vetting(), twa::Furnish{}, std::vector<std::shared_ptr<twa::Source>>{}, sources());

    UNTIL(desk.loop, !made->recognizing() && !made->checking());
    QUIETED(desk.loop);

    return made;
}

// The item of `intake` in the folder named `name`.
twa::Intake::Item reviewed_item(const twa::Intake& intake, const std::string& name) {
    const auto one = std::find_if(intake.items().begin(), intake.items().end(), [&name](const twa::Intake::Item& each) { return each.name == name; });

    OUGHT(one != intake.items().end());

    return *one;
}

// The strings `all`, one under another.
std::string joined(const std::vector<std::string>& all) {
    std::string made;

    for (const std::string& one : all) made += one + "\n";

    return made;
}

}

// The records of the catalogues read: who reads a recording and how long, the year the book was
// first published, no series of a publisher for one of the author; what is no record.
TRIAL("Catalogues: records read") {
    const BookEdition one = edition(walczak);

    SAME(one.source + " " + one.id, std::string{"bn 1919821"});
    SAME(one.author + " - " + one.title, std::string{"Henryk Sienkiewicz - Potop"});
    SAME(one.readers, std::vector<std::string>{"Marek Walczak"});
    SAME(one.length, std::optional<std::chrono::seconds>{17h + 14min + 19h + 39min + 13h + 47min});
    SAME(one.year, std::optional<int>{2007});
    SAME(one.first_year, std::optional<int>{1886});
    SAME(one.publisher + "|" + one.language + "|" + one.isbn + "|" + one.series, std::string{"Wydawnictwo Aleksandria|pl|9788360313145|"});
    OUGHT(edition(bialecki).series.empty() && !edition(bialecki).length && !edition(bialecki).first_year);

    const BookEdition many = edition(record(1993755, "audiobook", "2007", {field("046", {{"k", "1883"}, {"l", "1884"}}), field("245", {{"a", "Lalka."}, {"n", "Cz. 2 /"}}), field("300", {{"a", "1 płyta (33 godz. 5 min)"}}),
                                                                            field("511", {{"a", "Czytają: Katarzyna Skoniecka, Tomasz Bielawiec, Jacek Król."}}), field("800", {{"a", "Prus, Bolesław"}, {"t", "Dzieła."}, {"v", "t. 3"}})}));

    SAME(many.title, std::string{"Lalka"});
    SAME(many.part, 2);
    SAME(many.readers, (std::vector<std::string>{"Katarzyna Skoniecka", "Tomasz Bielawiec", "Jacek Król"}));
    SAME(many.length, std::optional<std::chrono::seconds>{33h + 5min});
    SAME(many.first_year, std::optional<int>{1884});
    SAME(many.series, std::string{"Dzieła"});
    SAME(edition(record(7, "audiobook", "2011", {field("100", {{"a", "Le Guin, Ursula K."}}), field("245", {{"a", "Lewa ręka ciemności /"}}), field("700", {{"a", "Nowak, Anna"}, {"e", "Wykonanie"}})})).author, std::string{"Ursula K. Le Guin"});

    for (const char* odd : {"{}", "[]", "null", R"({"id":1})", R"({"id":1,"marc":{"fields":[{"245":7},{},{"100":{"subfields":[{"a":5},3]}}]}})", R"({"id":"x","marc":{"fields":[{"245":{"subfields":[{"a":"A"}]}}]}})"})
        OUGHT(!twa::library_edition(tal::json::parsed(odd)));

    const BookEdition work = twa::open_edition(tal::json::parsed(deluge).find("docs")->at(0)).value_or(BookEdition{});

    SAME(work.title + "|" + work.original + "|" + work.id + "|" + work.language, std::string{"Potop|The Deluge|OL1W|pl"});
    SAME(work.covers, std::vector<std::string>{"olid/OL9M"});
    SAME(twa::open_edition(tal::json::parsed(R"({"key":"/works/OL2W","title":"Potop","cover_i":77})")).value_or(BookEdition{}).covers, std::vector<std::string>{"id/77"});
    OUGHT(!twa::open_edition(tal::json::parsed(R"({"title":"Potop"})")) && !twa::open_edition(tal::json::parsed("[]")));

    for (const BookEdition& each : {one, many, work}) SAME(twa::edition_read(twa::edition_saved(each)), std::optional<BookEdition>{each});

    OUGHT(!twa::edition_read(tal::json::parsed("[]")) && !twa::edition_read(tal::json::parsed(R"({"source":"bn","id":"1"})")));
}

// The editions joined: a recording kept in parts is one, as long as all of them; a work gives its
// covers and its first year to its editions; one that has none stays.
TRIAL("Catalogues: editions joined") {
    const auto part_of = [](int id, int number, const std::string& reader, const std::string& length) {
        return edition(record(id, "audiobook", "2007", {sienkiewicz, field("245", {{"a", "Potop."}, {"n", "Cz. " + std::to_string(number) + " /"}}), field("260", {{"b", "Agora"}}), field("306", {{"a", length}}), field("511", {{"a", "Czyta " + reader + "."}})}));
    };
    const BookEdition work = twa::open_edition(tal::json::parsed(deluge).find("docs")->at(0)).value();
    const std::vector<BookEdition> all = twa::editions_joined({part_of(2, 2, "Anna Nowak", "020000"), part_of(1, 1, "Anna Nowak", "013000"), part_of(3, 1, "Jan Kowalski", "050000"), work});

    SAME(all.size(), std::size_t{2});
    SAME(all[0].id + "/" + all[1].id, std::string{"1+2/3"});
    SAME(all[0].length, std::optional<std::chrono::seconds>{3h + 30min});
    OUGHT(!all[1].length);

    for (const BookEdition& one : all) OUGHT(one.first_year == 1886 && one.covers == std::vector<std::string>{"olid/OL9M"});

    BookEdition other = work;

    other.title = "Krzyżacy";
    other.original.clear();
    SAME(twa::editions_joined({edition(walczak), other}).size(), std::size_t{2});
    SAME(twa::editions_joined({edition(walczak), edition(voit)})[1].first_year, std::optional<int>{1886});
    OUGHT(twa::editions_joined({}).empty());
}

// Which recording it is, by its narrator and by its length; a title and an author alone name the
// book and not the recording; somebody else's reading is none; one much too short.
TRIAL("Catalogues: editions weighed") {
    const std::vector<BookEdition> all = twa::editions_joined({edition(bialecki), edition(voit), edition(walczak)});
    const auto judged = [&all](const std::string& narrator, std::optional<std::chrono::seconds> length, const std::string& author = "Sienkiewicz Henryk", const std::string& title = "potop") {
        return twa::editions_judged(BookClues{Holding::audiobooks, author, title, narrator, length, std::nullopt}, all);
    };

    SAME(judged("Mieczysław Voit", std::nullopt).best, std::size_t{1});
    OUGHT(judged("Mieczysław Voit", std::nullopt).exact);
    SAME(judged("", 50h + 30min).best, std::size_t{2});
    OUGHT(judged("", 50h + 30min).exact);

    const twa::BookJudged plain = judged("", std::nullopt);

    SAME(plain.verdict, twa::Verdict::certain);
    OUGHT(!plain.exact && plain.books.size() == 1);
    SAME(judged("Anna Nowak", std::nullopt).certainty, 0.0);
    SAME(judged("", std::nullopt, "").verdict, twa::Verdict::close);
    SAME(judged("", std::nullopt, "Bolesław Prus").verdict, twa::Verdict::none);
    SAME(judged("", std::nullopt, "Henryk Sienkiewicz", "Lalka").verdict, twa::Verdict::none);
    SAME(judged("", std::nullopt, "H. Sienkiewicz").verdict, twa::Verdict::certain);
    SAME(twa::editions_judged(BookClues{}, {}).verdict, twa::Verdict::none);

    SAME(twa::book_by(Book{"SIENKIEWICZ HENRYK", "potop", 2007, "Trylogia", "2", ""}, all[2], true), (Book{"Henryk Sienkiewicz", "Potop", 1886, "Trylogia", "2", "Marek Walczak"}));
    SAME(twa::book_by(Book{"Henryk Sienkiewicz", "Potop", std::nullopt, "", "", ""}, all[2], false).narrator, std::string{});
    SAME(twa::book_by(Book{"Henryk Sienkiewicz, Jan Kowalski", "Potop"}, all[2], false).author, std::string{"Henryk Sienkiewicz, Jan Kowalski"});

    const auto whole = [&all](std::chrono::seconds length, const std::string& narrator) {
        const BookClues clues{Holding::audiobooks, "Henryk Sienkiewicz", "Potop", narrator, length, std::nullopt};

        return twa::whole_length(clues, all, twa::editions_judged(clues, all));
    };

    SAME(whole(40h, "Marek Walczak"), std::optional<std::chrono::seconds>{50h + 40min});
    OUGHT(!whole(49h, "Marek Walczak") && !whole(40h, "") && !whole(40h, "Mieczysław Voit"));
}

// The sources asked: the library by the author and the title, then by the author alone where the
// title lacks its Polish letters, then the catalogues of others; an answer kept is not asked for
// again; a source that is silent or gives no JSON leaves the other one.
TRIAL("Catalogues: sources asked") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};

    desk.make_folder("/B/.twa");
    desk.web->script = {{"institutions/bibs.json?limit=100&kind=audiobook&author=Henryk", 200, answer({walczak, voit})}, {"openlibrary.org/search.json", 200, deluge}};

    twa::Inquiry inquiry{files, Path{"/B"}, sources()};
    const twa::BookAsked asked{Holding::audiobooks, "Henryk Sienkiewicz", "Potop"};
    const twa::BooksHeard heard = tal::wait(desk.loop, inquiry.books(asked));

    SAME(heard.answered, (std::vector<std::pair<std::string, std::size_t>>{{"bn", 2}, {"openlibrary", 1}}));
    SAME(heard.editions.size(), std::size_t{2});
    SAME(desk.web->asked.size(), std::size_t{2});
    OUGHT(desk.web->asked.front().url.text().find("title=Potop") != std::string::npos);
    tal::wait(desk.loop, inquiry.keep());

    twa::Inquiry later{files, Path{"/B"}, sources()};

    SAME(tal::wait(desk.loop, later.books(asked)), heard);
    SAME(desk.web->asked.size(), std::size_t{2});

    // The title without its letters: all of the author's, those close to it; then others'
    // catalogues.
    const std::string wish = record(5, "audiobook", "2014", {field("100", {{"a", "Sapkowski, Andrzej"}}), field("245", {{"a", "Ostatnie życzenie /"}}), field("800", {{"a", "Sapkowski, Andrzej"}, {"t", "Wiedźmin"}})});

    desk.web->asked.clear();
    desk.web->script = {{"&title=", 200, answer({})}, {"institutions/bibs.json?limit=100&kind=audiobook&author=Andrzej", 200, answer({wish, record(6, "audiobook", "2014", {field("245", {{"a", "Krew elfów /"}})})})}};

    const twa::BooksHeard found_so = tal::wait(desk.loop, later.books(twa::BookAsked{Holding::audiobooks, "Andrzej Sapkowski", "Ostatnie zyczenie"}));

    SAME(found_so.editions.size(), std::size_t{1});
    SAME(found_so.editions.empty() ? std::string{} : found_so.editions.front().title + " / " + found_so.editions.front().series, std::string{"Ostatnie życzenie / Wiedźmin"});

    desk.web->asked.clear();
    desk.web->script = {{"institutions/", 200, answer({})}, {"networks/", 200, answer({voit})}, {"openlibrary.org", 200, "<html>"}};

    const twa::BooksHeard others = tal::wait(desk.loop, later.books(twa::BookAsked{Holding::audiobooks, "", "Potop"}));

    SAME(others.editions.size(), std::size_t{1});
    SAME(others.silent, std::vector<std::string>{"openlibrary"});
    OUGHT(!others.why.empty());

    desk.web->script = {{"data.bn.org.pl", 403, ""}, {"openlibrary.org", 200, deluge}};

    const twa::BooksHeard refused = tal::wait(desk.loop, later.books(twa::BookAsked{Holding::ebooks, "Henryk Sienkiewicz", "Potop"}));

    SAME(refused.silent, std::vector<std::string>{"bn"});
    SAME(refused.editions.size(), std::size_t{1});
    SAME(tal::wait(desk.loop, later.books(twa::BookAsked{})).editions.size(), std::size_t{0});
}

// The description beside a book written and read back, its marks escaped, and told from one of
// another program; an EPUB's says where its cover is.
TRIAL("Catalogues: a description written") {
    twa::BookDescription one;

    one.book = Book{"Henryk Sienkiewicz, Jan <Kowalski>", "Potop & \"inne\"", 1886, "Trylogia", "2", "Anna Nowak, Ewa Lis"};
    one.readers = {"Anna Nowak", "Ewa Lis"};
    one.publisher = "Agora";
    one.language = "pl";
    one.isbn = "9788360313145";
    one.own = true;
    one.creators = one.book.author;
    SAME(twa::opf_read(twa::opf_written(one), 2026), std::optional<twa::BookDescription>{one});

    const twa::BookDescription bare = twa::opf_read(twa::opf_written(twa::BookDescription{Book{"Bolesław Prus", "Lalka"}, {}, {}, {}, {}, {}, false}), 2026).value_or(twa::BookDescription{});

    SAME(bare.book, (Book{"Bolesław Prus", "Lalka"}));

    const std::string inside = R"(<package><metadata><dc:title>A</dc:title><dc:identifier>urn:isbn:978-83-1</dc:identifier><meta name="cover" content="pic"/></metadata><manifest><item id="pic" href="img/c%20a.png"/><item id="x" href="x"/></manifest></package>)";

    SAME(twa::opf_read(inside, 2026).value_or(twa::BookDescription{}).cover, std::string{"img/c%20a.png"});
    SAME(twa::opf_read(inside, 2026).value_or(twa::BookDescription{}).isbn, std::string{"978831"});
    OUGHT(!twa::opf_read(inside, 2026).value_or(twa::BookDescription{}).own);
}

// The parts a recording misses and has twice, by their numbers; numbers of another kind say
// nothing.
TRIAL("Catalogues: the order of parts") {
    const auto order = [](const std::vector<std::pair<int, int>>& numbers) {
        std::vector<twa::Track> parts;

        for (const auto& [disc, number] : numbers) {
            twa::Track one;

            one.disc = disc;

            if (number > 0) one.number = number;

            parts.push_back(one);
        }

        return twa::part_order(parts);
    };
    using Pairs = std::vector<std::pair<int, int>>;

    SAME(order({{1, 1}, {1, 2}, {1, 4}}).missing, (Pairs{{1, 3}}));
    SAME(order({{1, 1}, {1, 2}, {1, 2}, {2, 1}}).repeated, (Pairs{{1, 2}}));
    OUGHT(!order({{1, 1}, {1, 2}, {1, 3}}).uneven());
    OUGHT(!order({{1, 1}, {1, 0}, {1, 4}}).uneven());
    OUGHT(!order({{1, 101}, {1, 102}, {1, 103}}).uneven());
    OUGHT(!order({{1, 1}, {1, 1}, {1, 1}, {1, 2}, {1, 2}, {1, 3}, {1, 3}}).uneven());
    OUGHT(!order({}).uneven());
}

// A recording coming in takes the edition its length tells: its year is that of the book, its
// narrator is named; the cover comes from its tags, the description goes with it, and both are
// carried in and taken back.
TRIAL("Catalogues: a recording named by its edition") {
    Desk desk;
    const twa::Library shelf = found(desk, Holding::audiobooks, Server::audiobookshelf, "/P/potop");

    desk.web->script = {{"bibs.json", 200, answer({walczak, voit})}, {"search.json", 200, deluge}};
    desk.write_file("/P/potop/1.mp3", part("Potop", "1", "", {{"TDRC", "2007"}, covered(png_of(800))}, 90000));
    desk.write_file("/P/potop/2.mp3", part("Potop", "2", "", {{"TDRC", "2007"}}, 92400));

    Coming coming{desk, shelf, {"potop"}};
    const std::string folder = "/B/Henryk Sienkiewicz/1886 - Potop {Marek Walczak}";

    SAME(coming.item("potop").known.target, std::string{"Henryk Sienkiewicz/1886 - Potop {Marek Walczak}"});
    SAME(coming.intake->bound(coming.at("potop")), twa::Bound::coming);
    SAME(joined(added(coming.item("potop"))), joined({folder + "/cover.png · " + twa::said::intake::cover_from_tags(), folder + "/metadata.opf · " + twa::said::intake::book_from(twa::source_named("bn"))}));
    coming.run();
    SAME(text_at(desk, folder + "/cover.png"), png_of(800));

    const twa::BookDescription described = twa::opf_read(text_at(desk, folder + "/metadata.opf"), 2026).value_or(twa::BookDescription{});

    SAME(described.book, (Book{"Henryk Sienkiewicz", "Potop", 1886, "", "", "Marek Walczak"}));
    SAME(described.publisher + "|" + described.isbn, std::string{"Wydawnictwo Aleksandria|9788360313145"});
    OUGHT(described.own);

    // In its place its description names it, not its tags; the review asks nothing of it.
    const std::shared_ptr<twa::Intake> review = reviewed(desk, shelf);
    const twa::Intake::Item there = reviewed_item(*review, "1886 - Potop {Marek Walczak}");

    SAME(there.known.standing, Standing::placed);
    SAME(there.flaws, std::vector<twa::Flaw>{});

    const std::shared_ptr<twa::Operation> undoing = coming.queue.replay(twa::Operation::Kind::undo, tal::Port<tal::fs::Files>{desk.memory}, coming.operation->traces(), "undo");

    QUIETED(desk.loop);
    SAME(undoing->stage(), twa::Stage::done);
    OUGHT(text_at(desk, folder + "/metadata.opf") == "-" && text_at(desk, "/P/potop/1.mp3") != "-");
}

// A cover the files do not hold, or hold too narrow, comes from Open Library; where nothing is
// found and the sources are silent, the book goes in with its description alone; one of another
// program beside it stays as it is.
TRIAL("Catalogues: covers and descriptions") {
    Desk desk;
    const twa::Library shelf = found(desk, Holding::audiobooks, Server::jellyfin, "/P/a");
    const std::string foreign = R"(<package><metadata><dc:title>Hania</dc:title><dc:creator>Henryk Sienkiewicz</dc:creator><dc:date>1886</dc:date></metadata></package>)";

    desk.web->script = {{"title=Potop", 200, answer({voit})}, {"b/olid/OL9M-L.jpg", 200, png_of(700)}, {"bibs.json", 200, answer({})}, {"search.json?limit=20&lang=pl&fields", 200, deluge}};
    desk.web->script.insert(desk.web->script.begin(), {"openlibrary.org/search.json", 200, deluge});
    desk.make_folder("/P/b");
    desk.write_file("/P/a/1.mp3", part("Potop", "1", "Mieczysław Voit", {covered(png_of(200))}));
    desk.write_file("/P/b/1.mp3", part("Quo vadis", "1", "Anna Nowak"));

    Coming coming{desk, shelf, {"a", "b"}};

    SAME(coming.item("a").known.target, std::string{"Henryk Sienkiewicz/Potop (1886)"});
    SAME(joined(added(coming.item("a"))), joined({"/B/Henryk Sienkiewicz/Potop (1886)/cover.png · " + twa::said::intake::cover_from_open_library(),
                                                            "/B/Henryk Sienkiewicz/Potop (1886)/content.opf · " + twa::said::intake::book_from(twa::source_named("bn"))}));
    SAME(joined(added(coming.item("b"))), joined({"/B/Henryk Sienkiewicz/Quo vadis/content.opf · " + twa::said::intake::book_from_files()}));

    desk.web->script.clear();
    desk.make_folder("/P/c");
    desk.write_file("/P/c/1.mp3", part("Hania", "1", "Ewa Lis", {{"TDRC", "2001"}}));
    desk.write_file("/P/c/metadata.opf", foreign);

    Coming silent{desk, shelf, {"c"}};

    SAME(silent.item("c").known.name.year, std::optional<int>{1886});
    SAME(added(silent.item("c")), std::vector<std::string>{});
    OUGHT(!silent.item("c").unfurnished.empty());
}

// An edition chosen by the person names the recording by its readers too; one chosen before the
// sources answered waits for them.
TRIAL("Catalogues: an edition chosen") {
    Desk desk;
    const twa::Library shelf = found(desk, Holding::audiobooks, Server::audiobookshelf, "/P/potop");

    desk.web->script = {{"bibs.json", 200, answer({walczak, voit})}, {"search.json", 200, deluge}};
    desk.write_file("/P/potop/1.mp3", part("Potop", "1", ""));

    Coming coming{desk, shelf, {"potop"}};
    const std::size_t at = coming.at("potop");

    SAME(coming.item("potop").known.target, std::string{"Henryk Sienkiewicz/1886 - Potop"});
    SAME(joined(coming.item("potop").lacking), joined({std::string{twa::lacking_narrator}, "cover.jpg", "metadata.opf"}));
    OUGHT(coming.intake->choose_edition(at, edition(voit)));
    QUIETED(desk.loop);
    SAME(coming.item("potop").known.target, std::string{"Henryk Sienkiewicz/1886 - Potop {Mieczysław Voit}"});
    OUGHT(coming.item("potop").decided.has_value() && coming.item("potop").chosen);

    // Named by hand after, it is no edition any more.
    OUGHT(coming.intake->name(at, "Henryk Sienkiewicz - Potop (1886) {Anna Nowak}"));
    QUIETED(desk.loop);
    OUGHT(!coming.item("potop").book->edition && coming.item("potop").manual);
    SAME(coming.item("potop").known.book->narrator, std::string{"Anna Nowak"});
    OUGHT(!coming.intake->choose_edition(99, edition(voit)));
}

// A name given by hand stays, whatever the tags say: by the description beside the book, or, for a
// server that reads none, by the decision the library keeps; in the folder card and in the review.
TRIAL("Catalogues: a name given by hand stays") {
    for (const Server server : {Server::audiobookshelf, Server::plex}) {
        Desk desk;
        const twa::Library shelf = found(desk, Holding::audiobooks, server, "/P/x");

        desk.write_file("/P/x/1.mp3", part("Potop cz 1 (audiobook)", "1", "Zły Lektor"));
        desk.write_file("/P/x/2.mp3", part("Potop cz 1 (audiobook)", "2", "Zły Lektor"));

        Coming coming{desk, shelf, {"x"}};

        OUGHT(coming.intake->name(coming.at("x"), "Henryk Sienkiewicz - Potop (1886) {Anna Nowak} [Trylogia #2]"));
        QUIETED(desk.loop);
        coming.run();

        const std::string folder = server == Server::plex ? "/B/Henryk Sienkiewicz/Trylogia 2 - Potop (1886)" : "/B/Henryk Sienkiewicz/Trylogia/Vol 2 - 1886 - Potop {Anna Nowak}";

        OUGHT(text_at(desk, folder + "/01 - Rozdział 1.mp3") != "-");
        SAME(text_at(desk, folder + "/metadata.opf") == "-", server == Server::plex);

        const std::shared_ptr<twa::Intake> review = reviewed(desk, shelf);
        const twa::Intake::Item there = reviewed_item(*review, std::string{Path{folder}.name()});

        SAME(there.known.standing, Standing::placed);
        SAME(twa::book_of(there.known), (Book{"Henryk Sienkiewicz", "Potop", 1886, "Trylogia", "2", "Anna Nowak"}));

        // Its parts, seen from inside its folder, are of it too.
        twa::Recognition inside{tal::Port<tal::fs::Files>{desk.memory}, Path{"/B"}, shelf};

        inside.start(Path{folder}, tal::wait(desk.loop, desk.memory->list(Path{folder})));
        QUIETED(desk.loop);

        if (server == Server::audiobookshelf) SAME(inside.of("01 - Rozdział 1.mp3")->standing, Standing::placed);
    }
}

// The review says what a book lacks and what is wrong with it: no cover, no narrator, a part
// missing, a recording much shorter than its edition, the same book in two places; and writes the
// description anew once a book is named otherwise.
TRIAL("Catalogues: a library reviewed") {
    Desk desk;
    const twa::Library shelf = found(desk, Holding::audiobooks, Server::audiobookshelf);
    const std::string potop = "/B/Henryk Sienkiewicz/1886 - Potop {Marek Walczak}";
    const std::string bare = "/B/Henryk Sienkiewicz/Hania";

    desk.web->script = {{"title=Potop", 200, answer({walczak})}, {"bibs.json", 200, answer({})}, {"search.json", 200, R"({"docs":[]})"}};

    for (const std::string& one : {potop, bare, std::string{"/B/Henryk Sienkiewicz/kopia"}}) desk.make_folder(one);

    for (const int number : {1, 2, 4}) desk.write_file(potop + "/0" + std::to_string(number) + " - Rozdział " + std::to_string(number) + ".mp3", part("Potop", std::to_string(number), "Marek Walczak", {{"TDRC", "1886"}}, 36000));

    desk.write_file(bare + "/Hania.mp3", part("Hania", "1", "", {covered(png_of(900))}));
    desk.write_file("/B/Henryk Sienkiewicz/kopia/1.mp3", part("Potop", "1", "Marek Walczak", {{"TDRC", "1886"}}));

    const std::shared_ptr<twa::Intake> review = reviewed(desk, shelf);
    const twa::Intake::Item cut = reviewed_item(*review, "1886 - Potop {Marek Walczak}");
    const twa::Intake::Item other = reviewed_item(*review, "Hania");
    const auto flawed = [](const twa::Intake::Item& one, twa::Flaw flaw) { return std::find(one.flaws.begin(), one.flaws.end(), flaw) != one.flaws.end(); };

    SAME(cut.flaws, (std::vector<twa::Flaw>{twa::Flaw::missing, twa::Flaw::uneven, twa::Flaw::cut, twa::Flaw::twice}));
    SAME(cut.known.order.missing, (std::vector<std::pair<int, int>>{{1, 3}}));
    SAME(cut.whole, std::optional<std::chrono::seconds>{50h + 40min});
    SAME(cut.same_at, std::string{"Henryk Sienkiewicz/kopia"});
    SAME(joined(cut.lacking), joined({"cover.jpg", "metadata.opf"}));
    SAME(added(cut), std::vector<std::string>{potop + "/metadata.opf · " + twa::said::intake::book_from_files()});
    SAME(joined(other.lacking), joined({std::string{twa::lacking_narrator}, "cover.jpg", "metadata.opf"}));
    SAME(added(other).size(), std::size_t{2});
    OUGHT(flawed(other, twa::Flaw::missing) && !flawed(other, twa::Flaw::uneven));

    // Named otherwise by hand, a book takes a new description, the old one into the trash.
    twa::BookDescription old;

    old.book = Book{"Henryk Sienkiewicz", "Hania"};
    old.publisher = "Agora";
    desk.write_file(bare + "/metadata.opf", twa::opf_written(old));
    // The disk of the trials does not stamp a folder when a file comes into it.
    tal::wait(desk.loop, desk.memory->change(Path{bare}, tal::fs::Changing{std::nullopt, std::chrono::system_clock::now() + 1h, std::nullopt}));

    const std::shared_ptr<twa::Intake> again = reviewed(desk, shelf);
    std::size_t at = 0;

    while (at < again->items().size() && again->items()[at].name != "Hania") ++at;

    twa::Operations queue;
    std::shared_ptr<twa::Operation> operation;
    const tal::Hook carried = again->on<twa::ShelveAsked>([&](twa::ShelveAsked& what) { operation = queue.shelve(what.kind, what.files, what.shelving); });

    OUGHT(again->name(at, "Henryk Sienkiewicz - Hania (1876) {Anna Nowak}"));
    QUIETED(desk.loop);
    again->run();
    QUIETED(desk.loop);
    OUGHT(operation != nullptr && operation->stage() == twa::Stage::done);

    const twa::BookDescription now = twa::opf_read(text_at(desk, "/B/Henryk Sienkiewicz/1876 - Hania {Anna Nowak}/metadata.opf"), 2026).value_or(twa::BookDescription{});

    SAME(now.book, (Book{"Henryk Sienkiewicz", "Hania", 1876, "", "", "Anna Nowak"}));
    SAME(now.publisher, std::string{"Agora"});
}

// The pane of a book: its editions with who reads them and how long, the one that names it marked;
// a narrator typed weighs them anew without asking; a digit chooses one.
TRIAL("Catalogues: the pane of a book") {
    Desk desk;
    tal::testing::Scene scene{{.screen = {100, 40}}};
    tal::Document document{scene.time()};
    const twa::Library shelf = found(desk, Holding::audiobooks, Server::audiobookshelf, "/P/potop");

    desk.web->script = {{"bibs.json", 200, answer({walczak, voit})}, {"search.json", 200, deluge}};
    desk.write_file("/P/potop/1.mp3", part("Potop", "1", "", {}, 182400));

    Coming coming{desk, shelf, {"potop"}};
    auto pane = std::make_shared<twa::ItemPane>(coming.intake);
    std::string chosen;
    const tal::Hook picked = pane->on<twa::EditionChosen>([&chosen](twa::EditionChosen& what) { chosen = what.edition.id; });

    (void)document.children().add(pane);
    scene.show(document);
    pane->show(std::size_t{0});
    scene.wait(0ms);

    for (const std::string& one : {std::string{"Marek Walczak"}, std::string{"50:40"}, std::string{"Mieczysław Voit"}, std::string{"BN"}, std::string{"metadata.opf"}, twa::said::search::answered(twa::source_named("bn"), "2")})
        OUGHT(scene.where(one).has_value());

    OUGHT(pane->book() != nullptr && pane->picking() && pane->focus_search());

    if (pane->book() == nullptr) return;

    const std::size_t asked = desk.web->asked.size();

    pane->book_seek().narrator().text = std::string{"Mieczysław Voit"};
    QUIETED(desk.loop);
    SAME(pane->book()->found()[pane->book()->order().front()].id, std::string{"2266339"});
    SAME(desk.web->asked.size(), asked);
    OUGHT(pane->pick(1));
    SAME(chosen, std::string{"1919821"});
    pane->ask_book(twa::book_of(coming.intake->items()[0].known));
    OUGHT(pane->naming() && pane->return_to_search() && !pane->naming());

    std::vector<twa::ItemPane::Part> parts;

    scene.wait(0ms);
    pane->book_seek().author().focus();

    for (bool more = true; more; more = pane->tab(false)) parts.push_back(pane->focused());

    SAME(parts, (std::vector<twa::ItemPane::Part>{twa::ItemPane::Part::seek, twa::ItemPane::Part::seek, twa::ItemPane::Part::seek, twa::ItemPane::Part::results}));
}

// The card of a book beside a folder card: what it is, its editions, its parts and its files; none
// for the folder of an author; an e-book by its formats.
TRIAL("Catalogues: the card of a book") {
    Desk desk;
    tal::testing::Scene scene{{.screen = {100, 40}}};
    tal::Document document{scene.time()};
    const std::string folder = "/B/Henryk Sienkiewicz/1886 - Potop {Marek Walczak}";

    (void)found(desk, Holding::audiobooks, Server::audiobookshelf, folder);
    desk.web->script = {{"bibs.json", 200, answer({walczak, voit})}, {"search.json", 200, deluge}};
    desk.write_file(folder + "/Potop.mp3", part("Potop", "1", "Marek Walczak", {{"TDRC", "1886"}}, 182400));
    desk.write_file(folder + "/cover.jpg", png_of(700));

    const tal::Port<tal::fs::Files> files{desk.memory};
    const auto shelf_card = std::make_shared<twa::FolderCard>(files, Path{"/B/Henryk Sienkiewicz"});
    const auto card = std::make_shared<twa::BookCard>(files, sources());

    QUIETED(desk.loop);
    OUGHT(shelf_card->books() && !shelf_card->music());
    shelf_card->point("1886 - Potop {Marek Walczak}");
    card->follow(*shelf_card);
    UNTIL(desk.loop, card->stage() == twa::BookCard::Stage::ready && !card->asking() && !card->heard().editions.empty());
    OUGHT(card->fits());

    const auto view = std::dynamic_pointer_cast<twa::BookView>(card->viewed());

    (void)document.children().add(view);
    scene.show(document);
    scene.wait(0ms);
    SAME(*view->title().text, std::string{"Henryk Sienkiewicz · Potop"});

    const std::string lines = joined(view->lines());

    for (const std::string& one : {twa::said::books::read_by("Marek Walczak"), std::string{"50:40"}, std::string{"01  Rozdział 1"}, std::string{"100%"}, twa::said::books::cover_there("cover.jpg"), twa::said::album::in_place()})
        OUGHT(lines.find(one) != std::string::npos);

    shelf_card->go(Path{"/B"});
    QUIETED(desk.loop);
    UNTIL(desk.loop, card->stage() == twa::BookCard::Stage::none);
    SAME(*view->standing().text, twa::said::books::none());
    SAME(twa::BookCard::restored(files, card->saved())->kind(), std::string{"book"});
}

// E-books: the year from the printed editions, which are not listed beside an e-book; the cover
// from inside the EPUB; the same book in two places reported; for Kavita nothing written, a name
// given by hand kept by the decisions alone, in the folder of the series too.
TRIAL("Catalogues: e-books") {
    const auto epub = [](Desk& desk, const std::string& where, const std::string& title, bool pictured) {
        desk.make_folder("/T/META-INF");
        desk.make_folder("/T/OEBPS/img");
        desk.write_file("/T/META-INF/container.xml", R"(<container><rootfiles><rootfile full-path="OEBPS/content.opf"/></rootfiles></container>)");
        desk.write_file("/T/OEBPS/content.opf", R"(<package><metadata><dc:title>)" + title + R"(</dc:title><dc:creator>Henryk Sienkiewicz</dc:creator></metadata><manifest>)" +
                                                    (pictured ? std::string{R"(<item id="c" properties="cover-image" href="img/c%20a.png"/>)"} : std::string{}) + "</manifest></package>");
        desk.write_file("/T/OEBPS/img/c a.png", png_of(1000));

        const std::vector<tal::archive::Piece> pieces{{Path{"/T/META-INF/container.xml"}, Path{"META-INF/container.xml"}}, {Path{"/T/OEBPS/content.opf"}, Path{"OEBPS/content.opf"}}, {Path{"/T/OEBPS/img/c a.png"}, Path{"OEBPS/img/c a.png"}}};

        desk.make_folder(Path{where}.parent().text());
        (void)tal::wait(desk.loop, tal::archive::packed(Path{where}, tal::archive::Format::zip, pieces, tal::Port<tal::fs::Files>{desk.memory}));
    };
    const auto readable = [](int id, const std::string& kind, const std::string& year, bool first) {
        std::vector<std::string> fields{sienkiewicz, field("245", {{"a", "Potop /"}}), field("260", {{"b", "Avia Artis,"}})};

        if (first) fields.push_back(field("046", {{"k", "1886"}}));

        return record(id, kind, year, fields);
    };
    const std::vector<twa::trial::ScriptedWeb::Line> script{{"kind=e-book", 200, answer({readable(1, "e-book", "2017", false)})}, {"kind=ksi", 200, answer({readable(2, "książka", "1991", true), readable(3, "książka", "2001", true)})}, {"search.json", 200, R"({"docs":[]})"}};

    {
        Desk desk;
        const twa::Library shelf = found(desk, Holding::ebooks, Server::jellyfin, "/P");

        desk.web->script = script;
        epub(desk, "/P/x.epub", "Potop", true);

        Coming coming{desk, shelf, {"x.epub"}};
        const std::string folder = "/B/Henryk Sienkiewicz/Potop (1886)";

        SAME(coming.item("x.epub").book->heard.editions.size(), std::size_t{1});
        SAME(joined(added(coming.item("x.epub"))), joined({folder + "/cover.png · " + twa::said::intake::cover_from_epub(), folder + "/metadata.opf · " + twa::said::intake::book_from(twa::source_named("bn"))}));
        coming.run();
        SAME(text_at(desk, folder + "/cover.png"), png_of(1000));
        epub(desk, "/B/Henryk Sienkiewicz/Kopia/Potop.epub", "Potop", false);

        const std::shared_ptr<twa::Intake> review = reviewed(desk, shelf);

        SAME(reviewed_item(*review, "Potop (1886)").flaws, std::vector<twa::Flaw>{twa::Flaw::twice});
        SAME(reviewed_item(*review, "Potop (1886)").same_at, std::string{"Henryk Sienkiewicz/Kopia"});
    }

    Desk desk;
    const twa::Library shelf = found(desk, Holding::ebooks, Server::kavita, "/P");

    desk.web->script = script;
    epub(desk, "/P/x.epub", "Potop", true);
    epub(desk, "/P/y.epub", "Potop", true);

    Coming coming{desk, shelf, {"x.epub"}};

    SAME(joined(added(coming.item("x.epub")) ), std::string{});
    OUGHT(coming.intake->name(0, "Henryk Sienkiewicz - Potop, powieść (1886) [Trylogia #2]"));
    coming.settle();
    coming.run();

    twa::Recognition inside{tal::Port<tal::fs::Files>{desk.memory}, Path{"/B"}, shelf};
    const Path folder{"/B/Henryk Sienkiewicz/Trylogia"};

    inside.start(folder, tal::wait(desk.loop, desk.memory->list(folder)));
    QUIETED(desk.loop);
    SAME(inside.all().size(), std::size_t{1});

    for (const auto& [name, one] : inside.all()) SAME(name + "|" + std::to_string(static_cast<int>(one.standing)), "Trylogia - 02 - Potop, powieść.epub|" + std::to_string(static_cast<int>(Standing::placed)));
}
