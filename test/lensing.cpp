#include "twa/panels.hpp"
#include "twa/plan.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/clock.hpp"
#include "talcite/encoding.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/seam.hpp"
#include "twa/codecs.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"
#include "twa/skins.hpp"

#include "xml.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// The lens: a plan made without the network on entering a library root, shown as state marks in a
// column, the title of the candidate the item will follow, and a status line saying what Alt+U will
// do. The source is a fake named TMDB that counts the questions it gets: the lens must never ask it.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

// The XML codec on pugixml.
twa::codecs::Xml xml() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

// A Jellyfin film library at `root`.
Library film(const stdfs::path& root) { return Library{root, Layout::jellyfin, Realm::film}; }

// Writes a file at a path relative to `root`, creating the folders on the way.
void put(const stdfs::path& root, const std::string& relative, const std::string& content = "wideo") {
    const stdfs::path where = root / talcite::fs::from_string(relative);

    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << content;
}

// A TMDB film candidate with a title, year, number and original title.
Candidate movie(std::string title, int year, std::string id, std::string original) {
    Candidate made;

    made.source = "tmdb";
    made.id = std::move(id);
    made.card.identity.title = std::move(title);
    made.card.identity.years.from = year;
    made.card.description.set(Trait::original, std::move(original));

    return made;
}

class Counted : public Source {
public:
    explicit Counted(std::map<std::string, std::vector<Candidate>> answers) : answers_(std::move(answers)) {}

    // The fake goes by the name TMDB.
    [[nodiscard]] std::string_view name() const override { return "TMDB"; }

    // The fake's id is that of TMDB.
    [[nodiscard]] std::string_view id() const override { return "tmdb"; }

    // Only films are looked up.
    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::movie; }

    // Counts the question and answers with the candidates recorded for the title, or none.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity wanted, Tongue) override {
        calls.fetch_add(1);

        const auto found = answers_.find(wanted.title);
        const std::vector<Candidate> given = found == answers_.end() ? std::vector<Candidate>{} : found->second;

        return talcite::ready(std::vector<Candidate>(given));
    }

    // Gives the candidate's own card as the details.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue) override {
        return talcite::run(talcite::io(), [one]() -> Candidate { return one; });
    }

    // Gives an empty poster.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::ready(talcite::Bytes{});
    }

    std::atomic<int> calls{0};

private:
    std::map<std::string, std::vector<Candidate>> answers_;
};

// The fake as the only source.
std::vector<talcite::Seam<Source>> sourced(const std::shared_ptr<Counted>& one) { return {talcite::Seam<Source>{one}}; }

// A search over the fake, in Polish with English as the fallback.
Search search(const std::shared_ptr<Counted>& one) {
    Search made;

    made.sources = sourced(one);
    made.tongue = Tongue{"pl-PL", "en-US"};

    return made;
}

// The library's match cache as it is on disk, or empty when there is none.
std::string remembered(const stdfs::path& root) {
    std::ifstream input{root / ".twa" / "matches.json", std::ios::binary};

    return std::string{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

// Turns the loop until the panel shows `until` with its entries and shelf items; says whether that
// happened.
bool turned(talcite::Loop& loop, const twa::ui::Panel& one, const stdfs::path& until) {
    return awaited(loop, [&one, &until] { return one.where() == until && !one.entries().empty() && !one.shelving(); });
}

// Turns the loop until the lens has finished and the panel has a judgment for `at`; says whether
// that happened.
bool judged(talcite::Loop& loop, const twa::ui::Panel& one, const stdfs::path& at) {
    return awaited(loop, [&one, &at] { return !one.lens_due() && one.judgment(at) != nullptr; });
}

// The screen row that carries the text, or empty when there is none.
std::string line_with(const talcite::Snapshot& seen, const std::string& said) {
    for (int y = 0; y < seen.size().high; ++y)
        if (const std::string one = read(seen, y); one.find(said) != std::string::npos) return one;

    return {};
}

// The panel's mark for a lens state, as UTF-8.
std::string sign(const twa::ui::Panel& one, const char* state) {
    return talcite::utf8::encode(one.sign(std::string{"twa.state."} + state));
}

// The turning glyph the panel draws at a beat for what the lens has not judged yet, as UTF-8.
std::string turning(const twa::ui::Panel& one, std::size_t beat) {
    return talcite::utf8::encode(one.sign("twa.state.pending." + std::to_string(beat % 10)));
}

// The meter of the lens line as the panel's skin writes it: `lit` segments in the lit glyph, the
// rest of the five in the empty one.
std::string metering(const twa::ui::Panel& one, int lit) {
    std::string made;

    for (int at = 0; at < 5; ++at) made += talcite::utf8::encode(one.sign(at < lit ? "twa.meter.lit" : "twa.meter.empty"));

    return made;
}

// Puts the left panel's cursor on the entry at `at`.
void stand(twa::ui::Panels& one, const stdfs::path& at) {
    for (std::size_t row = 0; row < one.left()->entries().size(); ++row)
        if (one.left()->entries()[row].where == at) one.left()->table()->which(row);
}

}

// From a plan to rows: the verdict, how many candidates, the destination, whether the item moves,
// and the identity and source of the chosen candidate, only when one is chosen, and in its language.
// An item made of several places gives a row to each of them.
TRIAL("Lens: judged gives the verdict, candidates, destination, identity of the chosen one and a row for each part") {
    Plan plan;

    Placement doubtful;

    doubtful.from = "solaris.mkv";
    doubtful.standing = Standing::doubtful;
    doubtful.candidates = {Ranked{movie("Solaris", 1972, "593", "Solaris"), 0.85},
                           Ranked{movie("Solaris", 2002, "2103", "Solaris"), 0.85}};

    Placement chosen;

    chosen.from = "heat.mkv";
    chosen.to = "Heat (1995)";
    chosen.steps = {Made{"Heat (1995)"}};
    chosen.standing = Standing::certain;
    chosen.candidates = {Ranked{movie("Gorączka", 1995, "949", "Heat"), 1.0}};
    chosen.chosen = 0;

    Placement series;

    series.from = "Lost";
    series.to = "Lost (2004)";
    series.standing = Standing::certain;
    series.parts = {Part{"Lost", {}, {}}, Part{"Lost.S01E01.mkv", {}, {}}};

    plan.placements = {doubtful, chosen, series};

    const std::vector<Judgment> made = judged(plan);

    SAME(made.size(), std::size_t{4});
    SAME(made[0].from, stdfs::path{"solaris.mkv"});
    SAME(made[0].verdict, Verdict::choosing);
    SAME(made[0].candidates, std::size_t{2});
    OUGHT(!made[0].identity);
    OUGHT(made[0].source.empty());
    OUGHT(!made[0].moves);
    SAME(made[1].verdict, Verdict::certain);
    SAME(made[1].identity->title, std::string{"Gorączka"});
    SAME(made[1].source, std::string{"tmdb"});
    SAME(made[1].to, stdfs::path{"Heat (1995)"});
    OUGHT(made[1].moves);
    SAME(made[2].from, stdfs::path{"Lost"});
    SAME(made[3].from, stdfs::path{"Lost.S01E01.mkv"});
    SAME(made[3].to, stdfs::path{"Lost (2004)"});
    SAME(made[3].verdict, Verdict::certain);
}

// The candidate an item follows: the chosen one, and none when nothing is chosen or the number
// lies outside the list; through a changeable item it can be changed in place.
TRIAL("Lens: the candidate an item follows is the chosen one, within the list") {
    Placement one;

    one.candidates = {Ranked{movie("Solaris", 1972, "593", "Solaris"), 0.85}, Ranked{movie("Solaris", 2002, "2103", "Solaris"), 0.85}};

    OUGHT(candidate_of(std::as_const(one)) == nullptr);

    one.chosen = 1;

    OUGHT(candidate_of(std::as_const(one)) == &one.candidates[1].candidate);

    candidate_of(one)->poster = "plakat.jpg";

    SAME(one.candidates[1].candidate.poster, std::string{"plakat.jpg"});

    one.chosen = 2;

    OUGHT(candidate_of(std::as_const(one)) == nullptr);
    OUGHT(candidate_of(one) == nullptr);
}

// The verdict says why an item waits: a copy, another version and a doubt before anything else,
// since approving does not settle them; then a candidate the program chose, candidates without a
// choice, and only the name. An item the plan knows nothing about, with candidates, waits for a
// choice too. The settled states pass through.
TRIAL("Lens: the verdict of an item says why it waits") {
    Placement one;

    one.recognition = Recognition{};
    one.standing = Standing::doubtful;

    SAME(verdict(one), Verdict::guessed);

    one.candidates = {Ranked{movie("Solaris", 1972, "593", "Solaris"), 0.85}};

    SAME(verdict(one), Verdict::choosing);

    one.chosen = 0;

    SAME(verdict(one), Verdict::proposed);

    one.doubts = {Doubt::parts_many};

    SAME(verdict(one), Verdict::doubted);

    one.rival = stdfs::path{"Solaris (1972)/Solaris (1972).mkv"};

    SAME(verdict(one), Verdict::version);

    one.twin = stdfs::path{"Solaris (1972)/Solaris (1972).mkv"};

    SAME(verdict(one), Verdict::copy);

    Placement nothing;

    SAME(verdict(nothing), Verdict::unknown);

    nothing.candidates = {Ranked{movie("Solaris", 1972, "593", "Solaris"), 0.5}};

    SAME(verdict(nothing), Verdict::choosing);

    for (const auto& [standing, wanted] : {std::pair{Standing::tidy, Verdict::tidy}, std::pair{Standing::certain, Verdict::certain},
                                           std::pair{Standing::clashing, Verdict::clashing}}) {
        Placement settled;

        settled.standing = standing;

        SAME(verdict(settled), wanted);
    }
}

// A plan without the network: the cache answers, the source hears no question, and the cache on disk
// does not change; even the entry of an item no longer in the plan stays.
TRIAL("Lens: reckoned asks no sources and leaves the cache on disk alone") {
    const stdfs::path root = nooked("twa-soczewka-pamiec");

    put(root, "heat.mkv");
    put(root, "gone.mkv");

    const auto source = std::make_shared<Counted>(std::map<std::string, std::vector<Candidate>>{
        {"heat", {movie("Gorączka", 1995, "949", "Heat")}}, {"gone", {movie("Gone", 2000, "1", "Gone")}}});

    (void)matched(planned(film(root), xml()).get(), search(source), twa::codecs::json()).get();

    SAME(source->calls.load(), 2);

    std::error_code why;

    stdfs::remove(root / "gone.mkv", why);

    const std::string before = remembered(root);
    const auto written = stdfs::last_write_time(root / ".twa" / "matches.json");

    const Plan made = reckoned(film(root), xml(), search(source), twa::codecs::json()).get();

    SAME(source->calls.load(), 2);
    SAME(remembered(root), before);
    OUGHT(stdfs::last_write_time(root / ".twa" / "matches.json") == written);
    OUGHT(before.find("gone.mkv") != std::string::npos);

    SAME(made.placements.size(), std::size_t{1});
    SAME(made.placements.front().chosen, std::optional<std::size_t>{0});
    SAME(made.placements.front().candidates.front().candidate.card.identity.title, std::string{"Gorączka"});
}

// The panel in a library root: "…" next to the items while the lens is working, then the marks (in
// order and certain for what an NFO with database ids approves, a choice for an item with candidates
// and none chosen, proposed for one whose candidate the cache gives), the title of the candidate
// from the cache in the configured language, and a status line saying where a certain item will go,
// how many candidates are waiting, and what proposes the rest, what Alt+T does about it and where it
// would go; the title column does not count the candidates. A candidate from the cache only
// proposes, so its item waits for approval too. The source hears no question.
TRIAL("Lens: the panel in a library root shows marks, the candidate title and the status line") {
    talcite::Loop loop;

    twa::Settings settings;

    const stdfs::path root = nooked("twa-soczewka-panel");

    put(root, "Heat (1995)/Heat (1995).mkv");
    put(root, "Heat (1995)/Heat (1995).nfo", "<movie><title>Heat</title><uniqueid type=\"tmdb\">949</uniqueid></movie>");
    put(root, "Alien (1979).mkv");
    put(root, "Alien (1979).nfo", "<movie><title>Alien</title><uniqueid type=\"tmdb\">348</uniqueid></movie>");
    put(root, "solaris.mkv");
    put(root, "matrix.mkv");

    founded(film(root), twa::codecs::json()).get();

    const auto source = std::make_shared<Counted>(std::map<std::string, std::vector<Candidate>>{
        {"matrix", {movie("Matrix", 1999, "603", "The Matrix")}},
        {"solaris", {movie("Solaris", 1972, "593", "Solaris"), movie("Solaris", 2002, "2103", "Solaris")}}});

    (void)matched(planned(film(root), xml()).get(), search(source), twa::codecs::json()).get();

    const int asked = source->calls.load();

    twa::ui::Panels one{settings, xml(), sourced(source)};

    // In the skin of the marks, so that each state has a sign of its own (without it every mark
    // is "?").
    one.skin(twa::skins::read("mono").get());
    one.unicode(true);

    one.visit(one.left(), root);

    OUGHT(turned(loop, *one.left(), root));
    OUGHT(judged(loop, *one.left(), root / "matrix.mkv"));

    SAME(source->calls.load(), asked);

    const talcite::Snapshot seen = one.render({{0, 0}, {140, 30}});
    const twa::ui::Panel& left = *one.left();

    SAME(left.judgment(root / "Heat (1995)")->verdict, Verdict::tidy);
    SAME(left.judgment(root / "Alien (1979).mkv")->verdict, Verdict::certain);
    SAME(left.judgment(root / "solaris.mkv")->verdict, Verdict::choosing);
    SAME(left.judgment(root / "matrix.mkv")->verdict, Verdict::proposed);

    OUGHT(line_with(seen, "/Heat (1995)").find(sign(left, "tidy")) != std::string::npos);
    OUGHT(line_with(seen, "Alien (1979).mkv").find(sign(left, "certain")) != std::string::npos);
    OUGHT(line_with(seen, "solaris.mkv").find(sign(left, "doubtful")) != std::string::npos);
    OUGHT(line_with(seen, "matrix.mkv").find(sign(left, "proposed")) != std::string::npos);
    // How many candidates wait is the status line's to say; the title cell stays clean.
    OUGHT(line_with(seen, "solaris.mkv").find("(2)") == std::string::npos);
    OUGHT(line_with(seen, "matrix.mkv").find("Matrix") != std::string::npos);

    stand(one, root / "Alien (1979).mkv");

    OUGHT(anywhere(one.render({{0, 0}, {140, 30}}), sign(left, "certain") + " → Alien (1979)"));

    stand(one, root / "solaris.mkv");

    OUGHT(anywhere(one.render({{0, 0}, {140, 30}}), sign(left, "doubtful") + " candidates: 2; Alt+T to choose"));

    stand(one, root / "matrix.mkv");

    const talcite::Snapshot proposing = one.render({{0, 0}, {140, 30}});

    OUGHT(anywhere(proposing, sign(left, "proposed") + " " + metering(left, 4) + " TMDB; Alt+T to approve; → "));

    // A refresh computes everything again, and the old marks stay until the new ones arrive.
    put(root, "Obcy.mkv");

    one.revisit(root);

    OUGHT(awaited(loop, [&left, &root] { return left.judgment(root / "Obcy.mkv") != nullptr; }));
    OUGHT(left.judgment(root / "matrix.mkv") != nullptr);
    SAME(source->calls.load(), asked);

}

// The lens result in the panel: several items under one row give the most urgent verdict, an item
// inside the row gives it neither an identity nor a destination, an entry with no shelf item also
// gets a sentence in the status line, and work in progress marks with the turning glyph the items
// the lens knows nothing about yet.
TRIAL("Lens: a folder of several items takes the most urgent verdict, and work in progress has a mark") {
    talcite::Loop loop;

    twa::Settings settings;

    const stdfs::path root = nooked("twa-soczewka-worek");

    put(root, "Worek/a.mkv");
    put(root, "Worek/b.mkv");
    put(root, "solaris.mkv");
    put(root, "notatki.txt", "x");

    founded(film(root), twa::codecs::json()).get();

    twa::ui::Panels one{settings, xml()};

    one.skin(twa::skins::read("mono").get());
    one.unicode(true);

    one.visit(one.left(), root);

    OUGHT(turned(loop, *one.left(), root));
    OUGHT(judged(loop, *one.left(), root / "solaris.mkv"));

    twa::ui::Panel& left = *one.left();

    const auto judgment = [](const char* from, Verdict verdict) {
        Judgment made;

        made.from = talcite::fs::from_string(from);
        made.verdict = verdict;
        made.candidates = 3;
        made.to = "Heat (1995)";

        Identity heat;

        heat.title = "Heat";
        made.identity = heat;

        return made;
    };

    left.judged({judgment("Worek/a.mkv", Verdict::certain), judgment("Worek/b.mkv", Verdict::clashing),
                 judgment("Worek/c.mkv", Verdict::tidy), judgment("notatki.txt", Verdict::clashing)});

    const Judgment* worek = left.judgment(root / "Worek");

    OUGHT(worek != nullptr);
    SAME(worek->verdict, Verdict::clashing);
    OUGHT(!worek->identity.has_value());
    SAME(worek->candidates, std::size_t{0});
    OUGHT(worek->to.empty());

    // The collision is inside the folder, so the row names no target of its own.
    stand(one, root / "Worek");

    OUGHT(anywhere(one.render({{0, 0}, {140, 30}}), sign(left, "clashing") + " target taken; Alt+T shows the plan"));

    // A path outside the panel's folder has no result, even when the name matches.
    OUGHT(left.judgment(root.parent_path() / "notatki.txt") == nullptr);

    // An entry the shelf did not recognize, with a lens result: a sentence about the collision.
    stand(one, root / "notatki.txt");

    OUGHT(anywhere(one.render({{0, 0}, {140, 30}}), sign(left, "clashing") + " target taken: Heat (1995); Alt+T shows the plan"));

    // An item without a result has no mark until the lens is working, then the turning glyph.
    OUGHT(line_with(one.render({{0, 0}, {140, 30}}), "solaris.mkv").find(turning(left, left.beat())) == std::string::npos);

    left.lensed();

    OUGHT(line_with(one.render({{0, 0}, {140, 30}}), "solaris.mkv").find(turning(left, left.beat())) != std::string::npos);
}

// What the lens has not judged yet turns, as everything being worked on does: a frame further every
// tenth of a second, the rows drawn anew with it. Time is a manual clock, so nothing waits.
TRIAL("Lens: an item not judged yet turns while the lens works") {
    talcite::Loop loop;
    talcite::ManualClock time;

    twa::Settings settings;

    const stdfs::path root = nooked("twa-soczewka-krecenie");

    put(root, "solaris.mkv");

    founded(film(root), twa::codecs::json()).get();

    twa::ui::Panels one{settings, xml(), {}, {}, {}, {}, time};

    // The skin underneath every skin of the program, which has the frames of the glyph.
    one.skin(twa::skins::read("mono").get());
    one.unicode(true);

    one.visit(one.left(), root);

    OUGHT(turned(loop, *one.left(), root));
    OUGHT(judged(loop, *one.left(), root / "solaris.mkv"));

    twa::ui::Panel& left = *one.left();

    // The lens counts again, and knows nothing yet.
    left.judged({});
    left.lensed();

    const std::size_t at = left.beat();

    OUGHT(line_with(one.render({{0, 0}, {140, 30}}), "solaris.mkv").find(turning(left, at)) != std::string::npos);

    time.advance(std::chrono::milliseconds{100});

    OUGHT(one.elapse());
    SAME(left.beat(), at + 1);
    OUGHT(line_with(one.render({{0, 0}, {140, 30}}), "solaris.mkv").find(turning(left, at + 1)) != std::string::npos);
    OUGHT(turning(left, at) != turning(left, at + 1));
}

// The status line says what each verdict rests on, what Alt+T does about it and where the item
// goes: a guess names what it comes from and whether the item is in place already or where it would
// go; a proposal names its source and how sure the plan is; an unknown item, a copy, another version
// and a doubt send to the sources or the plan; an approved item inside a folder says only that, and
// a choice inside one does not count the candidates.
TRIAL("Lens: the status line says what a verdict rests on, what Alt+T does and where the item goes") {
    talcite::Loop loop;

    twa::Settings settings;

    const stdfs::path root = nooked("twa-soczewka-zdania");

    for (const char* name : {"a.mkv", "b.mkv", "c.mkv", "d.mkv", "e.mkv", "f.mkv", "g.mkv", "Worek/x.mkv", "Kosz/y.mkv"}) put(root, name);

    founded(film(root), twa::codecs::json()).get();

    twa::ui::Panels one{settings, xml()};

    one.skin(twa::skins::read("mono").get());
    one.unicode(true);

    one.visit(one.left(), root);

    OUGHT(turned(loop, *one.left(), root));
    OUGHT(judged(loop, *one.left(), root / "a.mkv"));

    twa::ui::Panel& left = *one.left();

    const auto judgment = [](const char* from, Verdict verdict) {
        Judgment made;

        made.from = talcite::fs::from_string(from);
        made.verdict = verdict;

        return made;
    };

    Judgment moving = judgment("a.mkv", Verdict::guessed);

    moving.evidence = {Evidence::name};
    moving.moves = true;
    moving.to = "A (2000)";

    Judgment staying = judgment("b.mkv", Verdict::guessed);

    staying.evidence = {Evidence::name, Evidence::nfo, Evidence::name};

    Judgment proposed = judgment("c.mkv", Verdict::proposed);

    proposed.source = "tmdb";
    proposed.confidence = Confidence::medium;

    Judgment copy = judgment("e.mkv", Verdict::copy);

    copy.twin = stdfs::path{"Heat (1995)"} / "Heat (1995).mkv";

    Judgment doubted = judgment("g.mkv", Verdict::doubted);

    doubted.doubt = Doubt::parts_many;

    Judgment inside = judgment("Worek/x.mkv", Verdict::certain);

    inside.moves = true;
    inside.to = "X (2001)";

    Judgment choosing = judgment("Kosz/y.mkv", Verdict::choosing);

    choosing.candidates = 3;

    left.judged({moving, staying, proposed, judgment("d.mkv", Verdict::unknown), copy, judgment("f.mkv", Verdict::version), doubted, inside,
                 choosing});

    const auto told = [&one, &root](const char* name) {
        stand(one, root / talcite::fs::from_string(name));

        return one.render({{0, 0}, {160, 30}});
    };

    const std::string waits = sign(left, "doubtful");

    OUGHT(anywhere(told("a.mkv"), waits + " from the file name, unchecked; Alt+T to approve; → A (2000)"));
    OUGHT(anywhere(told("b.mkv"), waits + " from the file name, the NFO file, unchecked; Alt+T to approve; in place"));
    const talcite::Snapshot medium = told("c.mkv");

    OUGHT(anywhere(medium, sign(left, "proposed") + " " + metering(left, 3) + " TMDB; Alt+T to approve; in place"));
    OUGHT(anywhere(told("d.mkv"), sign(left, "unknown") + " the name tells nothing; Alt+T asks the sources"));
    OUGHT(anywhere(told("e.mkv"), waits + " identical copy: Heat (1995).mkv; Alt+T shows the plan"));
    OUGHT(anywhere(told("f.mkv"), waits + " another version is in the library; Alt+T shows the plan"));
    OUGHT(anywhere(told("g.mkv"), waits + " Plex plays at most 8 parts; Alt+T shows the plan"));

    const talcite::Snapshot folder = told("Worek");

    OUGHT(anywhere(folder, sign(left, "certain") + " approved"));
    OUGHT(!anywhere(folder, "X (2001)"));

    // The candidates of an item inside a folder are not the folder's, so the row does not count them.
    const talcite::Snapshot bin = told("Kosz");

    OUGHT(anywhere(bin, waits + " Alt+T to choose"));
    OUGHT(!anywhere(bin, "candidates:"));
}

// The lens works only in the root of a film library: in its subfolders and outside the library there
// are no marks. Entering another folder while the lens is working cancels it, and the result never
// reaches the panel.
TRIAL("Lens: only in a library root, and leaving cancels the work") {
    talcite::Loop loop;

    twa::Settings settings;

    const stdfs::path root = nooked("twa-soczewka-gdzie");

    put(root, "Heat (1995)/Heat (1995).mkv");
    put(root, "solaris.mkv");

    founded(film(root), twa::codecs::json()).get();

    const stdfs::path outside = nooked("twa-soczewka-poza");

    put(outside, "solaris.mkv");

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), root / "Heat (1995)");

    OUGHT(turned(loop, *one.left(), root / "Heat (1995)"));

    settled(loop);

    OUGHT(!one.left()->lens_due());
    OUGHT(one.left()->judgment(root / "Heat (1995)" / "Heat (1995).mkv") == nullptr);
    // A subfolder row named like an item in the root does not take that item's mark.
    OUGHT(one.left()->judgment(root / "Heat (1995)" / "solaris.mkv") == nullptr);

    one.visit(one.left(), outside);

    OUGHT(turned(loop, *one.left(), outside));

    settled(loop);

    OUGHT(!one.left()->lens_due());
    OUGHT(one.left()->judgment(outside / "solaris.mkv") == nullptr);

    // The root and right after it somewhere else: the root's computation never arrives.
    one.visit(one.left(), root);
    one.visit(one.left(), outside);

    OUGHT(turned(loop, *one.left(), outside));

    settled(loop, 200);

    OUGHT(one.left()->judgment(root / "solaris.mkv") == nullptr);
    OUGHT(!one.left()->lens_due());

    // Back in the root: the marks are there.
    one.visit(one.left(), root);

    OUGHT(turned(loop, *one.left(), root));
    OUGHT(judged(loop, *one.left(), root / "solaris.mkv"));

    // In the subfolder again: the root's marks stay in the root.
    one.visit(one.left(), root / "Heat (1995)");

    OUGHT(turned(loop, *one.left(), root / "Heat (1995)"));
    OUGHT(one.left()->judgment(root / "Heat (1995)" / "solaris.mkv") == nullptr);

}

// A music library has a lens too: the artist's row takes the verdict of its album, a guess waiting
// for approval, since only its folder names it.
TRIAL("Lens: a music library has marks, and an artist folder takes the state of its album") {
    talcite::Loop loop;

    twa::Settings settings;

    const stdfs::path root = nooked("twa-soczewka-muzyka");

    put(root, "Band/Album (1999)/1 - Song.flac");

    founded(Library{root, Layout::jellyfin, Realm::music}, twa::codecs::json()).get();

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), root);

    OUGHT(turned(loop, *one.left(), root));
    OUGHT(judged(loop, *one.left(), root / "Band"));

    const Judgment* band = one.left()->judgment(root / "Band");

    OUGHT(band != nullptr);

    if (band != nullptr) SAME(band->verdict, Verdict::guessed);
}

// On `..` in a library the status line says where Enter leads, as on This computer, instead of
// UP--DIR: out of the library from its root, to the library from a folder right under the root, and
// deeper to the folder above, whose name is the item's. Outside a library it stays UP--DIR. The
// library lies in a folder of its own, since the trial goes up out of it: the temporary folder
// itself may hold thousands of entries, and listing them could outlast the wait.
TRIAL("Library: the status line on `..` says where Enter leads") {
    talcite::Loop loop;

    twa::Settings settings;

    const stdfs::path root = nooked("twa-nadkat") / "twa-nadkat-biblioteka";

    put(root, "Heat (1995)/Heat (1995).mkv");
    put(root, "Heat (1995)/extras/making of.mkv");

    founded(film(root), twa::codecs::json()).get();

    twa::ui::Panels one{settings, xml()};

    // Whether a screen row holds the text.
    const auto said = [&one](const std::string& text) { return !line_with(one.render({{0, 0}, {160, 30}}), text).empty(); };

    one.visit(one.left(), root);

    OUGHT(turned(loop, *one.left(), root));
    OUGHT(one.left()->shelved());
    OUGHT(said("\u2191 Out of the library: " + talcite::fs::to_string(root.parent_path())));

    one.visit(one.left(), root / "Heat (1995)");

    OUGHT(turned(loop, *one.left(), root / "Heat (1995)"));
    OUGHT(one.left()->shelved());
    OUGHT(said("\u2191 Library: twa-nadkat-biblioteka"));

    one.visit(one.left(), root / "Heat (1995)" / "extras");

    OUGHT(turned(loop, *one.left(), root / "Heat (1995)" / "extras"));
    OUGHT(one.left()->shelved());
    OUGHT(said("\u2191 Heat (1995)"));

    one.visit(one.left(), root.parent_path());

    OUGHT(turned(loop, *one.left(), root.parent_path()));
    OUGHT(!one.left()->shelved());

    one.left()->table()->which(0);

    OUGHT(said("\u2502UP--DIR"));
}

// The cheap test for a proposal: three things that look like a film, either a video or a folder with a
// year 1900–2099 in its name, set apart from other digits. Hidden entries do not count, and neither
// do other files.
TRIAL("Proposal: promising means three things that look like films") {
    const auto entry = [](const std::string& name, talcite::fs::Kind kind) {
        talcite::fs::Entry made;

        made.where = stdfs::path{"/biblioteka"} / talcite::fs::from_string(name);
        made.kind = kind;

        return made;
    };

    using talcite::fs::Kind;

    OUGHT(promising(std::vector<talcite::fs::Entry>{entry("Heat (1995)", Kind::folder), entry("alien.mkv", Kind::file),
                                                    entry("Lost.2004.S01", Kind::folder)}));
    OUGHT(!promising(std::vector<talcite::fs::Entry>{entry("Heat (1995)", Kind::folder), entry("alien.mkv", Kind::file)}));
    OUGHT(!promising(std::vector<talcite::fs::Entry>{entry("12345", Kind::folder), entry("Zdjęcia 1850", Kind::folder),
                                                     entry("IMG_20190512", Kind::folder),
                                                     entry("notatki.txt", Kind::file), entry("a.mkv", Kind::file),
                                                     entry("b.avi", Kind::file)}));
    OUGHT(!promising(std::vector<talcite::fs::Entry>{entry(".ukryty 1999", Kind::folder), entry(".a.mkv", Kind::file),
                                                     entry("a.mkv", Kind::file), entry("b.mkv", Kind::file)}));
    OUGHT(promising(std::vector<talcite::fs::Entry>{entry("Rok2001", Kind::folder), entry("a.mkv", Kind::file),
                                                    entry("b.mp4", Kind::file)}));
}

// A folder outside any library that looks like films gets a sentence in the hint line with the number
// of items and the shortcut; the sentence goes away when the panel next enters a folder. A folder with
// two films, a folder of music and a library get no sentence. None of this writes to disk.
TRIAL("Proposal: a folder of films gets a sentence and the others do not") {
    talcite::Loop loop;

    twa::Settings settings;

    const stdfs::path films = nooked("twa-propozycja-filmy");

    put(films, "Heat (1995)/Heat (1995).mkv");
    put(films, "alien.mkv");
    put(films, "solaris.avi");
    put(films, "notatki.txt", "x");

    const stdfs::path pair = nooked("twa-propozycja-para");

    put(pair, "alien.mkv");
    put(pair, "solaris.avi");

    const stdfs::path music = nooked("twa-propozycja-muzyka");

    put(music, "a.mp3");
    put(music, "b.mp3");
    put(music, "c.mp3");

    // Three folders with a year, holding music: the cheap test passes, and looking inside says "not
    // films".
    const stdfs::path albums = nooked("twa-propozycja-albumy");

    put(albums, "Band - First (1999)/01.mp3");
    put(albums, "Band - Second (2003)/01.mp3");
    put(albums, "Band - Third (2008)/01.mp3");

    const stdfs::path library = nooked("twa-propozycja-biblioteka");

    put(library, "alien.mkv");
    put(library, "solaris.avi");
    put(library, "heat.mkv");

    founded(film(library), twa::codecs::json()).get();

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), films);

    OUGHT(turned(loop, *one.left(), films));
    OUGHT(awaited(loop, [&one] { return !one.hint()->text().empty(); }));
    SAME(one.hint()->text(), std::string{"Looks like films: 3 items.  Alt+T — tidy up"});
    OUGHT(!stdfs::exists(films / ".twa"));

    for (const stdfs::path& where : {pair, music, albums, library}) {
        one.visit(one.left(), where);

        OUGHT(turned(loop, *one.left(), where));

        settled(loop, 50);

        OUGHT(one.hint()->text().empty());
    }

    OUGHT(!stdfs::exists(pair / ".twa"));
    OUGHT(!stdfs::exists(music / ".twa"));
    OUGHT(!stdfs::exists(albums / ".twa"));
}

// The proposal counts the whole folder, as Quick view does: a filter that lets one film through does
// not take the sentence away, and `..` is no item, so a folder above with a year in its name does not
// make two films look like three.
TRIAL("Proposal: the whole folder counts whatever the filter, and `..` does not") {
    talcite::Loop loop;

    twa::Settings settings;

    const stdfs::path films = nooked("twa-propozycja-filtr");

    put(films, "alien.mkv");
    put(films, "solaris.avi");
    put(films, "heat.avi");

    const stdfs::path root = nooked("twa-propozycja-nad");

    put(root, "Kolekcja (1999)/para/alien.mkv");
    put(root, "Kolekcja (1999)/para/solaris.avi");

    const stdfs::path pair = root / "Kolekcja (1999)" / "para";

    twa::ui::Panels one{settings, xml()};

    one.left()->filter(twa::ui::Filter{"*.mkv"});
    one.visit(one.left(), films);

    OUGHT(turned(loop, *one.left(), films));
    OUGHT(awaited(loop, [&one] { return !one.hint()->text().empty(); }));
    SAME(one.hint()->text(), std::string{"Looks like films: 3 items.  Alt+T — tidy up"});

    one.left()->filter(twa::ui::Filter{});
    one.visit(one.left(), pair);

    OUGHT(turned(loop, *one.left(), pair));

    settled(loop, 50);

    OUGHT(one.hint()->text().empty());
}

// The sentence belongs to the panel it is about. After Tab the hint line speaks for the panel the
// keys now go to, whose folder proposes nothing, and Tab back brings the sentence again, because
// Alt+T would tidy up the active panel's folder.
TRIAL("Proposal: the sentence follows the active panel across Tab") {
    talcite::Loop loop;

    twa::Settings settings;

    const stdfs::path films = nooked("twa-propozycja-tab-filmy");

    put(films, "Heat (1995)/Heat (1995).mkv");
    put(films, "alien.mkv");
    put(films, "solaris.avi");

    const stdfs::path plain = nooked("twa-propozycja-tab-zwykly");

    put(plain, "notatki.txt", "x");

    twa::ui::Panels one{settings, xml()};

    one.visit(one.right(), plain);
    one.visit(one.left(), films);

    OUGHT(turned(loop, *one.right(), plain));
    OUGHT(turned(loop, *one.left(), films));

    // The left panel stays the active one while both enter their folders. (On Windows the sentence
    // once did not come here, unlike in the trial above; this line tells the two possible causes
    // apart: another active panel, or no sentence at all.)
    OUGHT(one.active() == one.left());
    OUGHT(awaited(loop, [&one] { return !one.hint()->text().empty(); }));
    SAME(one.hint()->text(), std::string{"Looks like films: 3 items.  Alt+T — tidy up"});

    OUGHT(pressed(one, talcite::ui::Code::tab));
    OUGHT(one.hint()->text().empty());

    OUGHT(pressed(one, talcite::ui::Code::tab));
    SAME(one.hint()->text(), std::string{"Looks like films: 3 items.  Alt+T — tidy up"});
}

// A folder the inactive panel enters may propose too; the sentence waits until that panel is
// active, and a refresh of the folder says it again.
TRIAL("Proposal: the inactive panel's sentence waits for Tab") {
    talcite::Loop loop;

    twa::Settings settings;

    const stdfs::path films = nooked("twa-propozycja-czeka-filmy");

    put(films, "Heat (1995)/Heat (1995).mkv");
    put(films, "alien.mkv");
    put(films, "solaris.avi");

    const stdfs::path plain = nooked("twa-propozycja-czeka-zwykly");

    put(plain, "notatki.txt", "x");

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), plain);
    one.visit(one.right(), films);

    OUGHT(turned(loop, *one.left(), plain));
    OUGHT(turned(loop, *one.right(), films));

    settled(loop, 50);

    OUGHT(one.hint()->text().empty());

    OUGHT(pressed(one, talcite::ui::Code::tab));
    OUGHT(awaited(loop, [&one] { return !one.hint()->text().empty(); }));
    SAME(one.hint()->text(), std::string{"Looks like films: 3 items.  Alt+T — tidy up"});

    // A file of the folder written to refreshes the listing alone; the sentence comes back with it,
    // as on Windows, where the watch reports the files a trial has just made.
    put(films, "alien.mkv", "wideo dłuższe");

    OUGHT(awaited(loop, [&one] {
        const std::vector<talcite::fs::Entry>& seen = one.right()->entries();

        return std::any_of(seen.begin(), seen.end(), [](const talcite::fs::Entry& each) {
            return each.where.filename() == "alien.mkv" && each.size == std::string{"wideo dłuższe"}.size();
        });
    }));
    OUGHT(awaited(loop, [&one] { return one.hint()->text() == "Looks like films: 3 items.  Alt+T — tidy up"; }));
}

// With "menu", a folder that looks like films gets neither a sentence nor a library. A library
// comes into being only through the New library window: "auto" from settings written before, which
// made one on mere entry, now proposes as "ask" does and founds nothing.
TRIAL("Proposal: menu stays silent, and auto from older settings only proposes") {
    talcite::Loop loop;

    twa::Settings settings;

    const stdfs::path quiet = nooked("twa-propozycja-menu");

    put(quiet, "alien.mkv");
    put(quiet, "solaris.avi");
    put(quiet, "heat.mkv");

    const stdfs::path older = nooked("twa-propozycja-auto");

    put(older, "Alien (1979).mkv");
    put(older, "solaris.avi");
    put(older, "heat.mkv");

    twa::ui::Panels one{settings, xml()};

    settings.set("shelf", "recognize", std::string{"menu"});

    one.visit(one.left(), quiet);

    OUGHT(turned(loop, *one.left(), quiet));

    settled(loop, 50);

    OUGHT(one.hint()->text().empty());
    OUGHT(!stdfs::exists(quiet / ".twa"));

    settings.set("shelf", "recognize", std::string{"auto"});

    one.visit(one.left(), older);

    OUGHT(turned(loop, *one.left(), older));
    OUGHT(awaited(loop, [&one] { return !one.hint()->text().empty(); }));
    SAME(one.hint()->text(), std::string{"Looks like films: 3 items.  Alt+T — tidy up"});

    settled(loop, 50);

    OUGHT(!stdfs::exists(older / ".twa"));
    OUGHT(one.libraries().empty());
}

namespace {

// The plan as text: every item with its standing, target, copy and steps, and the clashes, so two
// plans of one library can be compared whole.
std::string shown(const Plan& plan) {
    std::string made;

    for (const Placement& one : plan.placements) {
        made += talcite::fs::to_string(one.from) + " | " + std::to_string(static_cast<int>(one.standing)) + " | " +
                talcite::fs::to_string(one.to) + " | " + (one.twin ? talcite::fs::to_string(*one.twin) : std::string{"-"}) + " |";

        if (one.recognition) made += " " + one.recognition->identity.title;

        for (const Step& step : one.steps)
            made += std::visit(
                [](const auto& each) -> std::string {
                    using T = std::decay_t<decltype(each)>;

                    if constexpr (std::is_same_v<T, Moved>) return " m:" + talcite::fs::to_string(each.from) + ">" + talcite::fs::to_string(each.to);
                    if constexpr (std::is_same_v<T, Made>) return " d:" + talcite::fs::to_string(each.at);
                    if constexpr (std::is_same_v<T, Trashed>) return " t:" + talcite::fs::to_string(each.from);
                    if constexpr (std::is_same_v<T, Wrote>) return " w:" + talcite::fs::to_string(each.at);

                    return " ?";
                },
                step);

        made += "\n";
    }

    for (const Clash& one : plan.clashes) made += "clash " + talcite::fs::to_string(one.at) + "\n";

    return made;
}

// Sets the times of the folders and files under `root` that changed in the last minute to `back`
// minutes before an hour ago, as if the changes were old: the reckoning trusts only times older
// than a moment, and each round of a trial gives the changed ones a time of their own.
void aged(const stdfs::path& root, int back) {
    const auto now = stdfs::file_time_type::clock::now();
    const auto old = now - std::chrono::hours{1} + std::chrono::minutes{back};

    std::error_code why;

    std::vector<stdfs::path> all{root};

    for (const stdfs::directory_entry& one : stdfs::recursive_directory_iterator{root, why}) all.push_back(one.path());

    // The deepest first, since setting a time inside a folder does not touch the folder's own.
    for (auto at = all.rbegin(); at != all.rend(); ++at)
        if (now - stdfs::last_write_time(*at, why) < std::chrono::minutes{1}) stdfs::last_write_time(*at, old, why);
}

// The plan of the library with the reckoning and from scratch are the same.
void agreeing(const stdfs::path& root, const std::shared_ptr<Reckoning>& kept, const std::shared_ptr<Counted>& source) {
    const Plan cached = reckoned(film(root), xml(), search(source), twa::codecs::json(), kept).get();
    const Plan fresh = reckoned(film(root), xml(), search(source), twa::codecs::json()).get();

    SAME(shown(cached), shown(fresh));
}

}

// The lens remembers the drawing of each entry of the root between two visits (`Reckoning`) and
// draws again only what changed. Whatever changes, the plan with the reckoning is the plan from
// scratch: a folder added, renamed and removed, a folder standing where a loose film or a film in a
// bag goes, a file in a film folder, an episode in a season folder, a film in a bag taken away, loose
// films and their companions, a copy of a film elsewhere.
TRIAL("Lens: the reckoning gives the plan the disk gives, whatever changes") {
    const stdfs::path root = nooked("twa-soczewka-rachunek");

    put(root, "Heat (1995)/Heat (1995).mkv");
    put(root, "alien.1979.mkv");
    put(root, "Solaris.2002.1080p/Solaris.2002.1080p.mkv");
    put(root, "The Office (2005)/Season 01/The.Office.S01E01.mkv");
    put(root, "Bag/Ronin.1998.mkv");
    put(root, "Bag/Tron.1982.mkv");

    const auto source = std::make_shared<Counted>(std::map<std::string, std::vector<Candidate>>{});
    const auto kept = reckoning();

    int round = 0;

    const auto changed = [&] {
        aged(root, ++round);
        agreeing(root, kept, source);
        agreeing(root, kept, source);
    };

    changed();

    // The target of a loose film and of a film in a bag comes to stand, then goes: their places
    // depend on it, though their own entries do not change.
    put(root, "Alien (1979)/poster.jpg", "jpg");
    put(root, "Ronin (1998)/poster.jpg", "jpg");
    changed();

    std::error_code why;

    stdfs::remove_all(root / "Alien (1979)", why);
    changed();

    put(root, "Ronin.1998/Ronin.1998.mkv");
    changed();

    stdfs::rename(root / "Solaris.2002.1080p", root / "Solaris (2002)", why);
    OUGHT(!why);
    changed();

    put(root, "The Office (2005)/Season 01/The.Office.S01E02.mkv");
    changed();

    put(root, "Heat (1995)/Heat (1995).pl.srt", "napisy");
    put(root, "Heat (1995)/Extras/Making of.mkv");
    changed();

    stdfs::remove(root / "Bag" / "Tron.1982.mkv", why);
    changed();

    put(root, "tron.1982.mkv");
    put(root, "tron.1982.srt", "napisy");
    changed();

    const std::string bytes(std::size_t{1} << 21, 'x');

    put(root, "Gattaca (1997)/Gattaca (1997).mkv", bytes);
    put(root, "Copy/Gattaca.1997.mkv", bytes);
    changed();

    OUGHT(shown(reckoned(film(root), xml(), search(source), twa::codecs::json(), kept).get())
              .find(talcite::fs::to_string(stdfs::path{"Gattaca (1997)"} / "Gattaca (1997).mkv")) != std::string::npos);

    stdfs::remove_all(root / "Copy", why);
    stdfs::remove_all(root / "Ronin.1998", why);
    stdfs::remove_all(root / "Ronin (1998)", why);
    changed();

    SAME(source->calls.load(), 0);
}

// An entry whose disk did not change keeps its drawing: an NFO rewritten in place to the same size,
// with its time and the folder's put back, is not seen until the entry is forgotten, as the card
// does after it writes. An NFO rewritten in place with a time of its own is seen. Another layout of
// the library starts the reckoning anew.
TRIAL("Lens: the reckoning keeps an entry until it changes or is forgotten") {
    const stdfs::path root = nooked("twa-soczewka-zapomnij");

    put(root, "Heat (1995)/Heat (1995).mkv");
    put(root, "Heat (1995)/Heat (1995).nfo", "<movie><title>Heat</title><year>1995</year></movie>");

    aged(root, 1);

    const auto source = std::make_shared<Counted>(std::map<std::string, std::vector<Candidate>>{});
    const auto kept = reckoning();

    const auto title = [&](const Library& on) {
        return reckoned(on, xml(), search(source), twa::codecs::json(), kept).get().placements.front().recognition->identity.title;
    };

    SAME(title(film(root)), std::string{"Heat"});

    const stdfs::path folder = root / "Heat (1995)";
    const stdfs::path nfo = folder / "Heat (1995).nfo";

    std::error_code why;

    const auto folder_time = stdfs::last_write_time(folder, why);

    // "Żar" takes as many bytes as "Heat". A hidden rewrite puts the file's time back as it was.
    const auto rewritten = [&](const std::string& named, bool hidden) {
        const auto nfo_time = stdfs::last_write_time(nfo, why);

        {
            std::ofstream text{nfo, std::ios::binary | std::ios::trunc};

            text << "<movie><title>" << named << "</title><year>1995</year></movie>";
        }

        if (hidden) stdfs::last_write_time(nfo, nfo_time, why);
        else aged(root, 2);

        stdfs::last_write_time(folder, folder_time, why);
    };

    rewritten("Żar", true);

    SAME(title(film(root)), std::string{"Heat"});

    forget(*kept, nfo);

    SAME(title(film(root)), std::string{"Żar"});

    rewritten("Heat", false);

    SAME(title(film(root)), std::string{"Heat"});

    rewritten("Żar", true);

    SAME(title(film(root)), std::string{"Heat"});

    Library plex = film(root);

    plex.layout = Layout::plex;

    SAME(title(plex), std::string{"Żar"});
}

// A series folder is described by its tvshow.nfo, as a film by its NFO: the title from it beats
// the folder's name, and its ids approve the series, so a series in its place is in order. Without
// ids the NFO still names the series, with the year of its premiere or of its `<year>`, but
// approves nothing.
TRIAL("Lens: a series folder is described by its tvshow.nfo, whose ids approve it") {
    const stdfs::path root = nooked("twa-soczewka-serial-nfo");
    const Library on = film(root);

    put(root, "Breaking Bad (2008)/Season 01/Breaking Bad S01E01.mkv");
    put(root, "Breaking Bad (2008)/tvshow.nfo",
        "<tvshow><title>Breaking Bad</title><year>2008</year><uniqueid type=\"tmdb\">1396</uniqueid></tvshow>");
    put(root, "breaking.bad.2/Season 01/Breaking Bad S01E01.mkv", "inny");
    put(root, "breaking.bad.2/tvshow.nfo", "<tvshow><title>Better Call Saul</title><premiered>2015-02-08</premiered></tvshow>");
    put(root, "zagubieni/Season 01/Lost S01E01.mkv", "trzeci");
    put(root, "zagubieni/tvshow.nfo", "<tvshow><title>Lost</title><year>2004</year></tvshow>");

    const Plan lens = reckoned(on, xml(), Search{}, twa::codecs::json()).get();

    SAME(lens.placements.size(), std::size_t{3});

    const auto at = [&lens](const char* from) {
        return *std::find_if(lens.placements.begin(), lens.placements.end(),
                             [from](const Placement& one) { return one.from == stdfs::path{from}; });
    };

    const Placement told = at("Breaking Bad (2008)");

    OUGHT(approved(told));
    SAME(verdict(told), Verdict::tidy);
    OUGHT(told.recognition->evidence == (std::vector<Evidence>{Evidence::folder, Evidence::nfo, Evidence::ids}));
    SAME(told.recognition->ids, (std::map<std::string, std::string>{{"tmdb", "1396"}}));

    const Placement named = at("breaking.bad.2");

    OUGHT(!approved(named));
    SAME(named.recognition->identity.title, std::string{"Better Call Saul"});
    SAME(named.to, stdfs::path{"Better Call Saul (2015)"});
    SAME(at("zagubieni").to, stdfs::path{"Lost (2004)"});
}

// The ids of a tvshow.nfo make the series certain even when nobody knows its year and no folder
// stands under its name from the layout.
TRIAL("Lens: a series whose tvshow.nfo has ids but no year is certain") {
    const stdfs::path root = nooked("twa-soczewka-serial-id-bez-roku");
    const Library on = film(root);

    put(root, "zagubieni/Season 01/Lost S01E01.mkv");
    put(root, "zagubieni/tvshow.nfo", "<tvshow><title>Lost</title><uniqueid type=\"tvdb\">73739</uniqueid></tvshow>");

    const Plan lens = reckoned(on, xml(), Search{}, twa::codecs::json()).get();

    SAME(lens.placements.size(), std::size_t{1});

    if (lens.placements.empty()) return;

    const Placement& told = lens.placements.front();

    OUGHT(!told.recognition->identity.years.from);
    OUGHT(told.recognition->certainty == Certainty::high);
    OUGHT(approved(told));
}
