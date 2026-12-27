#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/scene.hpp"
#include "tal/secrets.hpp"

#include "tal/testing.hpp"

#include "comiccard.hpp"
#include "comiceditions.hpp"
#include "comics.hpp"
#include "comicshelf.hpp"
#include "comicsources.hpp"
#include "desk.hpp"
#include "folder.hpp"
#include "inquiry.hpp"
#include "intake.hpp"
#include "itempane.hpp"
#include "library.hpp"
#include "operations.hpp"
#include "options.hpp"
#include "said.hpp"
#include "samples.hpp"
#include "seeking.hpp"
#include "seeksections.hpp"

// Comics at their sources: the records of the National Library of Poland as they are (what its
// catalogue answered on 26 December 2026, cut to what is read), manga of AniList and series of
// Comic Vine as their documentation describes them; what comes in completed by them, chosen by the
// person, and what stays as the disk has it; the review; the card of a comic.

using namespace std::chrono_literals;

using tal::Path;
using twa::Comic;
using twa::ComicClues;
using twa::ComicEdition;
using twa::ComicForm;
using twa::Holding;
using twa::Standing;
using twa::Verdict;
using twa::trial::answer;
using twa::trial::Desk;
using twa::trial::field_of;
using twa::trial::info;
using twa::trial::record;
using twa::trial::write_comic;

namespace {

const std::string rosinski = field_of("700", {{"a", "Rosiński, Grzegorz"}, {"d", "(1941- )"}});
const std::string van_hamme = field_of("100", {{"a", "Van Hamme, Jean"}, {"d", "(1939- )"}});

// A record of an album of "Thorgal" of Egmont, `title`, the volume `number` of it, empty for one
// whose record does not say it.
std::string thorgal(int id, const std::string& title, const std::string& number, const std::string& publisher = "Egmont Polska,") {
    std::vector<std::string> fields{van_hamme, field_of("245", {{"a", title + " /"}, {"c", "[rys. Grzegorz] Rosiński, [scen. Jean] Van Hamme."}}), field_of("260", {{"a", "Warszawa :"}, {"b", publisher}, {"c", "2008."}}), rosinski};

    if (number.empty()) fields.push_back(field_of("490", {{"a", "Thorgal"}}));
    else fields.push_back(field_of("490", {{"a", "Thorgal ;"}, {"v", number}}));

    return record(id, "książka", "2008", fields);
}

// A record of the volume `number` of "Naruto", `title`, as those of manga are laid out.
std::string naruto(int id, const std::string& number, const std::string& title) {
    return record(id, "książka", "2003",
                  {field_of("100", {{"a", "Kishimoto, Masashi"}, {"d", "(1974- )"}}), field_of("245", {{"a", "Naruto."}, {"n", "T. " + number + ","}, {"p", title + " /"}, {"c", "Masashi Kishimoto ; [tł. Rafał Rzepka]."}}),
                   field_of("264", {{"a", "Warszawa :"}, {"b", "Japonica Polonica Fantastica,"}}), field_of("700", {{"a", "Rzepka, Rafał"}, {"e", "Tłumaczenie"}})});
}

const std::vector<std::string> thorgals{thorgal(11, "Zdradzona czarodziejka", "t. 1"), thorgal(12, "Wyspa Lodowych Mórz", "t. 2"), thorgal(13, "Łucznicy", "t. 9"), thorgal(14, "Łucznicy", "", "Orbita,")};

// The answer of AniList with the manga Naruto, and one with nothing.
const std::string manga = R"({"data":{"Page":{"media":[{"id":30011,"title":{"romaji":"NARUTO","english":"Naruto","native":"NARUTO -ナルト-"},"synonyms":["นารูโตะ"],"volumes":72,"startDate":{"year":1999},
    "countryOfOrigin":"JP","siteUrl":"https://anilist.co/manga/30011","staff":{"edges":[{"role":"Story & Art","node":{"name":{"full":"Masashi Kishimoto"}}},{"role":"Assistant","node":{"name":{"full":"Mikio Ikemoto"}}}]}}]}}})";
const std::string no_manga = R"({"data":{"Page":{"media":[]}}})";

// What Comic Vine finds by "Hulk": two series of one name.
const std::string hulks = R"({"error":"OK","status_code":1,"results":[{"id":100,"name":"Hulk","start_year":"1999","publisher":{"name":"Marvel"},"count_of_issues":11,"site_detail_url":"https://comicvine.gamespot.com/hulk/4050-100/"},
    {"id":200,"name":"Hulk","start_year":"2008","publisher":{"name":"Marvel"},"count_of_issues":57,"site_detail_url":"https://comicvine.gamespot.com/hulk/4050-200/"}]})";
const std::string hulk_issues = R"({"error":"OK","status_code":1,"results":[{"issue_number":"1","name":"Who Is the Hulk?","cover_date":"2008-03-01"},{"issue_number":"2","name":null,"cover_date":"2008-04-01"}]})";
const std::string no_key = R"({"error":"Invalid API Key","status_code":100,"results":[]})";

// The series the records `texts` describe, asked for `asked`.
std::vector<ComicEdition> read_as(const std::vector<std::string>& texts, const std::string& asked) {
    std::vector<tal::json::Value> records;

    for (const std::string& one : texts) records.push_back(tal::json::parsed(one));

    return twa::catalogue_comics(records, asked);
}

// The volumes of `one`, one under another: "2 Wyspa · 2008".
std::string volumes_of(const ComicEdition& one) {
    std::string made;

    for (const twa::ComicVolume& volume : one.volumes) made += (volume.number.empty() ? "?" : volume.number) + " " + volume.title + " · " + std::to_string(volume.year.value_or(0)) + "\n";

    return made;
}

// A comic of `series`, the volume `number` of it, titled `title`; alone without a number.
Comic comic_of(const std::string& series, const std::string& number, const std::string& title = {}) {
    Comic made;

    made.series = series;
    made.form = number.empty() ? ComicForm::alone : ComicForm::volume;
    made.number = number;
    made.title = title;

    return made;
}

// The comics `all`, one under another.
std::string written(const std::vector<Comic>& all) {
    std::string made;

    for (const Comic& one : all) made += twa::comic_written(one) + "\n";

    return made;
}

// The sources of comics that ask without a key.
std::vector<std::shared_ptr<twa::Source>> sources() { return {std::make_shared<twa::NationalComicsSource>(), std::make_shared<twa::AnilistMangaSource>()}; }

// A library of comics founded at /K, choosing alone from `choosing`.
twa::Library found(Desk& desk, int choosing = 0) {
    twa::Library made;

    made.holding = Holding::comics;
    made.server = twa::Server::kavita;
    made.choosing = choosing;
    desk.make_folder("/K");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/K"}, made));

    return made;
}

// The coming in of everything in /P into the library `library` at /K, asked of the sources and
// weighed.
struct Coming {
    Coming(Desk& on, const twa::Library& library) : desk(on) {
        const tal::Port<tal::fs::Files> files{desk.memory};
        const std::vector<tal::fs::Entry> entries = tal::wait(desk.loop, desk.memory->list(Path{"/P"}));
        auto recognition = std::make_shared<twa::Recognition>(files, Path{"/K"}, library);

        recognition->start(Path{"/P"}, entries, true);
        intake = std::make_shared<twa::Intake>(files, Path{"/K"}, library, twa::Operation::Kind::move, Path{"/P"}, entries, twa::Options{}.vetting(), twa::Furnish{}, recognition, sources());
        carried = intake->on<twa::ShelveAsked>([this](twa::ShelveAsked& what) { operation = queue.shelve(what.kind, what.files, what.shelving); });
        UNTIL(desk.loop, !intake->recognizing());
        QUIETED(desk.loop);
    }

    // The item of the comics of `series`.
    [[nodiscard]] std::size_t at(const std::string& series) const {
        const auto one = std::find_if(intake->items().begin(), intake->items().end(), [&series](const twa::Intake::Item& each) { return !each.container && each.known.comics && !each.known.comics->all.empty() && each.known.comics->all.front().comic.series == series; });

        OUGHT(one != intake->items().end());

        return static_cast<std::size_t>(one - intake->items().begin());
    }

    // Where the files of the item `item` go, one under another.
    [[nodiscard]] std::string going(std::size_t item) const {
        std::string made;

        for (const auto& [from, to] : intake->items()[item].known.inside) made += to + "\n";

        return made;
    }

    Desk& desk;
    twa::Operations queue;
    std::shared_ptr<twa::Intake> intake;
    std::shared_ptr<twa::Operation> operation;
    tal::Hook carried;
};

// The lines `all`, one under another.
std::string joined(const std::vector<std::string>& all) {
    std::string made;

    for (const std::string& one : all) made += one + "\n";

    return made;
}

}

// The records of the National Library in both layouts: albums under the series they are said to be
// of, one without a number numbered by another edition of its title, the number a publisher gives
// its own series left alone; volumes of a manga by their numbers. Who wrote, who drew, who
// translated.
TRIAL("Sources of comics: records read") {
    std::vector<std::string> texts = thorgals;

    texts.push_back(record(15, "książka", "2015", {van_hamme, field_of("245", {{"a", "Kriss de Valnor /"}}), field_of("490", {{"a", "Klasyka Komiksu ;"}, {"v", "album 208"}}), field_of("490", {{"a", "Thorgal ;"}, {"v", "t. 28"}})}));
    texts.push_back(record(16, "książka", "2016", {field_of("245", {{"a", "Świat Thorgala /"}})}));

    const std::vector<ComicEdition> albums = read_as(texts, "thorgal");

    SAME(albums.size(), std::size_t{2});
    SAME(albums.front().title, std::string{"Thorgal"});
    SAME(volumes_of(albums.front()), std::string{"1 Zdradzona czarodziejka · 2008\n2 Wyspa Lodowych Mórz · 2008\n9 Łucznicy · 2008\n9 Łucznicy · 2008\n28 Kriss de Valnor · 2015\n"});
    SAME(albums.front().publisher, std::string{"Egmont Polska"});
    SAME(albums.front().people.writers, std::vector<std::string>{"Jean Van Hamme"});
    SAME(albums.front().people.artists, std::vector<std::string>{"Grzegorz Rosiński"});
    SAME(twa::last_volume(albums.front()), std::optional<int>{28});

    const std::vector<ComicEdition> volumes = read_as({naruto(21, "1", "Naruto Uzumaki"), naruto(22, "2", "Najgorszy klient")}, "Naruto");

    SAME(volumes.size(), std::size_t{1});
    SAME(volumes_of(volumes.front()), std::string{"1 Naruto Uzumaki · 2003\n2 Najgorszy klient · 2003\n"});
    SAME(volumes.front().people.authors, std::vector<std::string>{"Masashi Kishimoto"});
    SAME(volumes.front().people.translators, std::vector<std::string>{"Rafał Rzepka"});
    SAME(volumes.front().language, std::string{"pl"});
    SAME(twa::comic_edition_read(twa::comic_edition_saved(albums.front())), std::optional<ComicEdition>{albums.front()});
    OUGHT(!twa::comic_edition_read(tal::json::parsed("{}")).has_value());
}

// Comics completed by a series: the title by the number, the number by the title, what the file
// says kept; editions that number otherwise decide nothing, unless those of the publisher of two of
// the comics do; the name of the series over theirs only when asked.
TRIAL("Sources of comics: comics completed") {
    const ComicEdition known = read_as(thorgals, "Thorgal").front();

    SAME(written(twa::comics_by({comic_of("thorgal", "2"), comic_of("thorgal", "1", "Zdradzona"), comic_of("thorgal", "7")}, known, false)), std::string{"thorgal | 2 | Wyspa Lodowych Mórz | \nthorgal | 1 | Zdradzona | \nthorgal | 7 |  | \n"});

    Comic alone = comic_of("Thorgal", "", "Lucznicy");

    SAME(written(twa::comics_by({alone, comic_of("Wyspa lodowych mórz", "")}, known, false)), std::string{"Thorgal | 9 | Łucznicy | \nThorgal | 2 | Wyspa Lodowych Mórz | \n"});
    SAME(written(twa::comics_by({comic_of("Torgal", "2", "Wyspa")}, known, true)), std::string{"Thorgal | 2 | Wyspa | \n"});

    std::vector<std::string> torn = thorgals;

    torn.push_back(thorgal(17, "Upadek Brek Zaritha", "t. 6", "Egmont Polska,"));
    torn.push_back(thorgal(18, "Upadek Brek Zaritha", "t. 5", "Orbita,"));

    const ComicEdition split = read_as(torn, "Thorgal").front();

    SAME(written(twa::comics_by({comic_of("Thorgal", "", "Upadek Brek Zaritha")}, split, false)), written({comic_of("Thorgal", "", "Upadek Brek Zaritha")}));
    SAME(written(twa::comics_by({comic_of("Thorgal", "", "Upadek Brek Zaritha"), comic_of("Thorgal", "1", "Zdradzona czarodziejka"), comic_of("Thorgal", "2", "Wyspa Lodowych Mórz")}, split, false)).substr(0, 35), std::string{"Thorgal | 6 | Upadek Brek Zaritha |"});
}

// The series weighed: the name with a volume known is certain, the name alone close, another name
// nothing; the year tells two of one name apart; the same series at two sources does not contend.
TRIAL("Sources of comics: series weighed") {
    const ComicEdition known = read_as(thorgals, "Thorgal").front();
    const auto judged = [](const Comic& held, const std::vector<ComicEdition>& all) { return twa::comics_judged(ComicClues{held.series, held.began, false, {held}}, all); };

    SAME(judged(comic_of("Thorgal", "2", "Wyspa Lodowych Mórz"), {known}).verdict, Verdict::certain);
    SAME(judged(comic_of("Thorgal", "", "Wyspa Lodowych Mórz"), {known}).verdict, Verdict::certain);
    SAME(judged(comic_of("Thorgal", "33"), {known}).verdict, Verdict::close);
    SAME(judged(comic_of("Bone", "2"), {known}).verdict, Verdict::none);

    std::vector<ComicEdition> two;
    const tal::json::Value answered = tal::json::parsed(hulks);

    for (std::size_t at = 0; at < 2; ++at) two.push_back(twa::vine_edition(answered.find("results")->at(at)).value());

    Comic hulk = comic_of("Hulk", "1");

    SAME(judged(hulk, two).verdict, Verdict::close);
    hulk.began = 2008;
    SAME(judged(hulk, two).best, std::size_t{1});
    SAME(judged(hulk, two).verdict, Verdict::certain);

    const ComicEdition drawn = twa::manga_edition(tal::json::parsed(manga).find("data")->find("Page")->find("media")->at(0)).value();
    const ComicEdition printed = read_as({naruto(21, "1", "Naruto Uzumaki")}, "Naruto").front();
    const twa::ComicsJudged both = judged(comic_of("Naruto", "1"), {printed, drawn});

    SAME(drawn.people.writers, std::vector<std::string>{"Masashi Kishimoto"});
    SAME(twa::last_volume(drawn), std::optional<int>{72});
    SAME(both.groups, (std::vector<std::size_t>{0, 0}));
    SAME(both.verdict, Verdict::certain);
    SAME(judged(comic_of("Naruto", "1"), {}).verdict, Verdict::none);
}

// The sources asked: only the name goes to them; the answers kept in the library; the catalogues of
// other libraries when its own knows nothing; one that cannot be reached is said to be silent.
TRIAL("Sources of comics: asked") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};

    desk.make_folder("/K/.twa");
    desk.web->script = {{"institutions/bibs.json", 200, answer({})}, {"networks/bibs.json", 200, answer({naruto(21, "1", "Naruto Uzumaki")})}, {"graphql.anilist.co", 200, manga}};

    twa::Inquiry inquiry{files, Path{"/K"}, sources()};
    const twa::ComicsHeard heard = tal::wait(desk.loop, inquiry.comics("Naruto"));

    SAME(heard.answered, (std::vector<std::pair<std::string, std::size_t>>{{"bn-comics", 1}, {"anilist-manga", 1}}));
    SAME(desk.web->asked.size(), std::size_t{3});
    OUGHT(desk.web->asked.front().url.text().find("title=Naruto") != std::string::npos);
    tal::wait(desk.loop, inquiry.keep());

    twa::Inquiry later{files, Path{"/K"}, sources()};

    SAME(tal::wait(desk.loop, later.comics("naruto")), heard);
    SAME(desk.web->asked.size(), std::size_t{3});

    desk.web->script = {{"data.bn.org.pl", 403, ""}, {"graphql.anilist.co", 200, no_manga}};

    const twa::ComicsHeard refused = tal::wait(desk.loop, later.comics("Bone"));

    SAME(refused.silent, std::vector<std::string>{"bn-comics"});
    SAME(refused.answered, (std::vector<std::pair<std::string, std::size_t>>{{"anilist-manga", 0}}));
    OUGHT(!refused.why.empty() && refused.editions.empty());
}

// Comic Vine: nothing without a key; with one, the series and the issues of those of the very name;
// a key it does not know and too many questions said so; the key checked before it is kept.
TRIAL("Sources of comics: Comic Vine") {
    Desk desk;
    const auto secrets = std::make_shared<tal::MemorySecrets>();
    twa::ComicVineSource source{tal::Port<twa::Web>{}, tal::Port<tal::Secrets>{secrets}};
    const auto trouble = [&]() -> std::optional<tal::Kind> {
        try {
            (void)tal::wait(desk.loop, source.comics("Hulk"));
        } catch (const tal::Trouble& why) {
            return why.kind();
        }

        return std::nullopt;
    };

    SAME(trouble(), std::optional<tal::Kind>{tal::Kind::refused});
    SAME(desk.web->asked.size(), std::size_t{0});
    tal::wait(desk.loop, secrets->write(std::string{twa::comicvine_secret}, "k"));
    desk.web->script = {{"api/search/", 200, hulks}, {"volume:100", 200, R"({"status_code":1,"results":[]})"}, {"volume:200", 200, hulk_issues}};

    const std::vector<ComicEdition> all = tal::wait(desk.loop, source.comics("Hulk"));

    SAME(all.size(), std::size_t{2});
    SAME(volumes_of(all.back()), std::string{"1 Who Is the Hulk? · 2008\n2  · 2008\n"});
    SAME(all.back().address, std::string{"https://comicvine.gamespot.com/hulk/4050-200/"});

    desk.web->script = {{"comicvine", 200, no_key}};
    SAME(trouble(), std::optional<tal::Kind>{tal::Kind::refused});
    desk.web->script = {{"comicvine", 429, "", {{"Retry-After", "3600"}}}};
    SAME(trouble(), std::optional<tal::Kind>{tal::Kind::busy});

    const auto said = [](int status, const std::string& body) {
        tal::net::Response got;

        got.status = status;
        got.body = tal::bytes(body);

        return twa::ComicVineSource::accepted(got);
    };

    SAME(said(200, hulks), std::optional<bool>{true});
    SAME(said(200, no_key), std::optional<bool>{false});
    SAME(said(200, "<html>"), std::optional<bool>{});
    SAME(said(401, ""), std::optional<bool>{false});
}

// Comics coming in: the title of a volume by its number, the number by the title, the name of the
// series as the National Library writes it; the file goes first where it says something; one the
// editions number otherwise waits; the series is asked once.
TRIAL("Sources of comics: coming in completed") {
    Desk desk;
    const twa::Library shelf = found(desk);
    std::vector<std::string> texts = thorgals;

    texts.push_back(thorgal(17, "Upadek", "t. 6"));
    texts.push_back(thorgal(18, "Upadek", "t. 5"));
    desk.web->script = {{"title=Thorgal", 200, answer(texts)}, {"title=thorgal", 200, answer(texts)}, {"bibs.json", 200, answer({})}, {"graphql", 200, no_manga}};
    write_comic(desk, "/P/thorgal 2.cbz", 1);
    write_comic(desk, "/P/thorgal 1.cbz", 1, info("<Series>thorgal</Series><Number>1</Number><Title>Zdrada</Title>"));
    write_comic(desk, "/P/x.cbz", 1, info("<Series>Thorgal</Series><Title>Łucznicy</Title>"));
    write_comic(desk, "/P/y.cbz", 1, info("<Series>Thorgal</Series><Title>Upadek</Title>"));

    Coming coming{desk, shelf};
    std::string all;

    for (std::size_t at = 0; at < coming.intake->items().size(); ++at)
        if (!coming.intake->items()[at].container) all += coming.going(at);

    std::vector<std::string> lines;

    for (std::size_t from = 0, to = 0; (to = all.find('\n', from)) != std::string::npos; from = to + 1) lines.push_back(all.substr(from, to - from));

    std::sort(lines.begin(), lines.end());

    for (const std::string& one : {std::string{"Thorgal/Thorgal v01 - Zdrada.cbz"}, std::string{"Thorgal/Thorgal v02 - Wyspa Lodowych Mórz.cbz"}, std::string{"Thorgal/Thorgal v09 - Łucznicy.cbz"}}) OUGHT(std::find(lines.begin(), lines.end(), one) != lines.end());

    SAME(std::count_if(desk.web->asked.begin(), desk.web->asked.end(), [](const tal::net::Request& one) { return one.url.text().find("data.bn.org.pl") != std::string::npos; }), std::ptrdiff_t{1});

    std::size_t deciding = 0;

    for (std::size_t at = 0; at < coming.intake->items().size(); ++at)
        if (coming.intake->bound(at) == twa::Bound::deciding) ++deciding;

    SAME(deciding, std::size_t{1});
    SAME(twa::numbers_titled(read_as(texts, "Thorgal").front(), comic_of("Thorgal", "", "Upadek")), (std::vector<std::string>{"5", "6"}));
    coming.intake->run();
    QUIETED(desk.loop);
    OUGHT(coming.operation != nullptr && coming.operation->stage() == twa::Stage::done);
    OUGHT(tal::wait(desk.loop, desk.memory->look(Path{"/K/Thorgal/Thorgal v09 - Łucznicy.cbz"})).has_value());
}

// A series chosen in the pane names every volume of the item; one named by hand after is of no
// series, and what the sources say does not go over it.
TRIAL("Sources of comics: a series chosen") {
    Desk desk;
    const twa::Library shelf = found(desk);

    desk.web->script = {{"bibs.json", 200, answer({})}, {"graphql", 200, manga}};
    write_comic(desk, "/P/a/naruto 1.cbz", 1);
    write_comic(desk, "/P/a/naruto 2.cbz", 1);

    Coming coming{desk, shelf};
    const std::size_t at = coming.at("naruto");

    SAME(coming.going(at), std::string{"naruto/naruto v01.cbz\nnaruto/naruto v02.cbz\n"});
    OUGHT(coming.intake->items()[at].comic && coming.intake->items()[at].comic->done && !coming.intake->items()[at].comic->heard.editions.empty());

    const ComicEdition series = coming.intake->items()[at].comic->heard.editions.front();

    OUGHT(coming.intake->choose_series(at, series));
    QUIETED(desk.loop);
    SAME(coming.going(at), std::string{"NARUTO/NARUTO v01.cbz\nNARUTO/NARUTO v02.cbz\n"});
    OUGHT(coming.intake->items()[at].chosen && coming.intake->items()[at].decided.has_value());

    OUGHT(coming.intake->name(at, "Naruto Uzumaki |"));
    QUIETED(desk.loop);
    SAME(coming.going(at), std::string{"Naruto Uzumaki/Naruto Uzumaki v01.cbz\nNaruto Uzumaki/Naruto Uzumaki v02.cbz\n"});
    OUGHT(!coming.intake->choose_series(99, series));
}

// The review asks nothing of a series in its place, whatever its files lack.
TRIAL("Sources of comics: a library reviewed") {
    Desk desk;
    const twa::Library shelf = found(desk);

    desk.web->script = {{"bibs.json", 200, answer(thorgals)}, {"graphql", 200, no_manga}};
    write_comic(desk, "/K/Thorgal/Thorgal v02.cbz", 1);
    write_comic(desk, "/K/Bone/Bone v01.cbz", 1);

    twa::Intake review{tal::Port<tal::fs::Files>{desk.memory}, Path{"/K"}, shelf, twa::Options{}.vetting(), twa::Furnish{}, std::vector<std::shared_ptr<twa::Source>>{}, sources()};

    UNTIL(desk.loop, !review.recognizing() && !review.checking());
    QUIETED(desk.loop);
    SAME(desk.web->asked.size(), std::size_t{0});
    SAME(review.chosen(), std::size_t{0});
}

// The pane of comics: the series found with who made them, up to which volume, the source; a year
// typed weighs them anew without asking; a digit chooses one; the focus goes through the fields to
// the list.
TRIAL("Sources of comics: the pane") {
    Desk desk;
    tal::testing::Scene scene{{.screen = {110, 40}}};
    tal::Document document{scene.time()};
    const twa::Library shelf = found(desk);

    desk.web->script = {{"bibs.json", 200, answer({naruto(21, "1", "Naruto Uzumaki"), naruto(22, "2", "Najgorszy klient")})}, {"graphql", 200, manga}};
    write_comic(desk, "/P/naruto 2.cbz", 1);

    Coming coming{desk, shelf};
    auto pane = std::make_shared<twa::ItemPane>(coming.intake);
    std::string chosen;
    const tal::Hook picked = pane->on<twa::SeriesChosen>([&chosen](twa::SeriesChosen& what) { chosen = what.edition.source; });

    (void)document.children().add(pane);
    scene.show(document);
    pane->show(coming.at("Naruto"));
    scene.wait(0ms);

    for (const std::string& one : {std::string{"Masashi Kishimoto"}, std::string{"Japonica"}, std::string{"72"}, std::string{"BN"}, std::string{"AL"}, twa::said::comics::authors_row(), twa::said::search::answered(twa::source_named("bn-comics"), "1")})
        OUGHT(scene.where(one).has_value());

    OUGHT(pane->comic() != nullptr && pane->picking() && pane->focus_search());

    if (pane->comic() == nullptr) return;

    const std::size_t asked = desk.web->asked.size();

    pane->comic_seek().began().text = std::string{"1999"};
    QUIETED(desk.loop);
    SAME(pane->comic()->clues().began, std::optional<int>{1999});
    SAME(desk.web->asked.size(), asked);
    OUGHT(pane->pick(1));
    OUGHT(!chosen.empty());

    std::vector<twa::ItemPane::Part> parts;

    scene.wait(0ms);
    pane->comic_seek().series().focus();

    for (bool more = true; more; more = pane->tab(false)) parts.push_back(pane->focused());

    SAME(parts, (std::vector<twa::ItemPane::Part>{twa::ItemPane::Part::seek, twa::ItemPane::Part::seek, twa::ItemPane::Part::results}));

    pane->comic_seek().series().text = std::string{"Bone"};
    UNTIL(desk.loop, pane->comic()->searches() == 1);
    OUGHT(desk.web->asked.size() > asked);
}

// The card of a comic beside a folder card: a file by what it says and what the sources know, one
// without a description, a broken one, a PDF; the folder of a series with what it misses, titled;
// none for the library itself and for what is no comic.
TRIAL("Sources of comics: the card") {
    Desk desk;
    tal::testing::Scene scene{{.screen = {100, 40}}};
    tal::Document document{scene.time()};

    (void)found(desk);
    desk.web->script = {{"bibs.json", 200, answer(thorgals)}, {"graphql", 200, no_manga}};
    write_comic(desk, "/K/Thorgal/Thorgal v01.cbz", 3, info("<Series>Thorgal</Series><Volume>1</Volume><Title>Zdrada</Title><Writer>Van Hamme</Writer><LanguageISO>pl</LanguageISO>"));
    write_comic(desk, "/K/Thorgal/Thorgal v09.cbz", 2);
    desk.write_file("/K/Thorgal/Thorgal v10.cbz", "PK\x03\x04 nic");
    desk.write_file("/K/Thorgal/Thorgal v11.pdf", "%PDF-1.4 nic");
    desk.write_file("/K/Thorgal/opis.txt", "x");

    const tal::Port<tal::fs::Files> files{desk.memory};
    const auto shelf_card = std::make_shared<twa::FolderCard>(files, Path{"/K/Thorgal"});
    const auto card = std::make_shared<twa::ComicCard>(files, sources());
    const auto settled = [&] { UNTIL(desk.loop, card->stage() == twa::ComicCard::Stage::ready && !card->asking() && !card->heard().editions.empty()); };

    QUIETED(desk.loop);
    OUGHT(shelf_card->comics());
    shelf_card->point("Thorgal v01.cbz");
    card->follow(*shelf_card);
    settled();
    OUGHT(card->fits());

    const auto view = std::dynamic_pointer_cast<twa::ComicView>(card->viewed());

    (void)document.children().add(view);
    scene.show(document);
    scene.wait(0ms);
    SAME(*view->title().text, std::string{"Zdrada"});
    OUGHT(!card->cover().empty());

    std::string lines = joined(view->lines());

    for (const std::string& one : {"Zdrada  · " + twa::said::comics::at_source("Zdradzona czarodziejka"), "Van Hamme  · " + twa::said::comics::at_source("Jean Van Hamme"), std::string{"Grzegorz Rosiński"}, std::string{"Egmont Polska"}, twa::said::comics::now_and_then()}) OUGHT(lines.find(one) != std::string::npos);

    shelf_card->point("Thorgal v09.cbz");
    settled();
    lines = joined(view->lines());
    OUGHT(lines.find(twa::said::comics::no_info()) != std::string::npos && lines.find("—  · " + twa::said::comics::at_source("Łucznicy")) != std::string::npos);

    for (const std::string& name : {std::string{"Thorgal v10.cbz"}, std::string{"Thorgal v11.pdf"}}) {
        shelf_card->point(name);
        settled();
        OUGHT(card->cover().empty());
        SAME(*view->title().text, std::string{"Thorgal"});
    }

    shelf_card->point("opis.txt");
    UNTIL(desk.loop, card->stage() == twa::ComicCard::Stage::none);
    SAME(*view->standing().text, twa::said::comics::card_none());

    shelf_card->go(Path{"/K"});
    QUIETED(desk.loop);
    shelf_card->point("Thorgal");
    settled();
    lines = joined(view->lines());

    for (const std::string& one : {twa::said::comics::missing_group(), std::string{"Wyspa Lodowych Mórz"}, twa::said::comics::known_up_to("9"), std::string{"Jean Van Hamme"}}) OUGHT(lines.find(one) != std::string::npos);

    SAME(twa::ComicCard::restored(files, card->saved())->kind(), std::string{"comic"});
}
