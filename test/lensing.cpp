#include "twa/panels.hpp"
#include "twa/plan.hpp"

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
#include <vector>

#include "talcite/encoding.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/seam.hpp"
#include "twa/codecs.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"

#include "xml.hpp"

#include "proving.hpp"
#include "stage.hpp"

// **Soczewka** (L4): plan bez sieci przy wejściu do korzenia biblioteki — znaczki stanu w kolumnie,
// tytuł kandydata, za którym pozycja pójdzie, i wiersz stanu, który mówi, co zrobi Alt+U. Źródło to
// atrapa pod nazwą TMDB, która liczy pytania: soczewka nie ma prawa jej pytać.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

twa::codecs::Xml xml() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

Library film(const stdfs::path& root) { return Library{root, Layout::jellyfin, Realm::film}; }

void put(const stdfs::path& root, const std::string& relative, const std::string& content = "wideo") {
    const stdfs::path where = root / talcite::fs::from_string(relative);

    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << content;
}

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

    [[nodiscard]] std::string_view name() const override { return "TMDB"; }

    [[nodiscard]] std::string_view id() const override { return "tmdb"; }

    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::movie; }

    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity wanted, Tongue) override {
        calls.fetch_add(1);

        const auto found = answers_.find(wanted.title);
        const std::vector<Candidate> given = found == answers_.end() ? std::vector<Candidate>{} : found->second;

        return talcite::Promise<std::vector<Candidate>>{[given](auto resolve, auto) { resolve(given); }};
    }

    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        return talcite::Promise<Card>{[one](auto resolve, auto) { resolve(one.card); }};
    }

    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::Promise<talcite::Bytes>{[](auto resolve, auto) { resolve(talcite::Bytes{}); }};
    }

    std::atomic<int> calls{0};

private:
    std::map<std::string, std::vector<Candidate>> answers_;
};

std::vector<talcite::Seam<Source>> sourced(const std::shared_ptr<Counted>& one) { return {talcite::Seam<Source>{one}}; }

Search search(const std::shared_ptr<Counted>& one) {
    Search made;

    made.sources = sourced(one);
    made.tongue = Tongue{"pl-PL", "en-US"};

    return made;
}

std::string remembered(const stdfs::path& root) {
    std::ifstream input{root / ".twa" / "matches.json", std::ios::binary};

    return std::string{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

bool turned(talcite::Loop& loop, const twa::ui::Panel& one, const stdfs::path& until) {
    return awaited(loop, [&one, &until] { return one.where() == until && !one.entries().empty(); });
}

bool judged(talcite::Loop& loop, const twa::ui::Panel& one, const stdfs::path& at) {
    return awaited(loop, [&one, &at] { return !one.lens_due() && one.judgment(at) != nullptr; });
}

// Wiersz panelu, który niesie nazwę; pusto, gdy go nie ma.
std::string line_with(const talcite::View& seen, const std::string& said) {
    for (int y = 0; y < seen.size().high; ++y)
        if (const std::string one = read(seen, y); one.find(said) != std::string::npos) return one;

    return {};
}

std::string sign(const twa::ui::Panel& one, const char* state) {
    return talcite::utf8::encode(one.sign(std::string{"twa.state."} + state));
}

void stand(twa::ui::Panels& one, const stdfs::path& at) {
    for (std::size_t row = 0; row < one.left()->entries().size(); ++row)
        if (one.left()->entries()[row].where == at) one.left()->table()->which(row);
}

}

// Z planu na wiersze: stan, ilu kandydatów, dokąd i tożsamość — tylko gdy jest wybrany kandydat, w jego
// języku. Pozycja z kilku miejsc daje wiersz każdemu.
TRIAL("Soczewka: judged — stan, kandydaci, cel, tożsamość wybranego i wiersz dla każdej części") {
    Plan plan;

    Placement doubtful;

    doubtful.from = "solaris.mkv";
    doubtful.standing = Standing::doubtful;
    doubtful.candidates = {Ranked{movie("Solaris", 1972, "593", "Solaris"), 0.85},
                           Ranked{movie("Solaris", 2002, "2103", "Solaris"), 0.85}};

    Placement chosen;

    chosen.from = "heat.mkv";
    chosen.to = "Heat (1995)";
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

    same(made.size(), std::size_t{4});
    same(made[0].from, stdfs::path{"solaris.mkv"});
    same(made[0].standing, Standing::doubtful);
    same(made[0].candidates, std::size_t{2});
    ought(!made[0].identity);
    same(made[1].identity->title, std::string{"Gorączka"});
    same(made[1].to, stdfs::path{"Heat (1995)"});
    same(made[2].from, stdfs::path{"Lost"});
    same(made[3].from, stdfs::path{"Lost.S01E01.mkv"});
    same(made[3].to, stdfs::path{"Lost (2004)"});
    same(made[3].standing, Standing::certain);
}

// Plan bez sieci: pamięć odpowiada, źródło nie słyszy pytania, a pamięć na dysku się nie zmienia —
// także wpis pozycji, której w planie już nie ma, zostaje.
TRIAL("Soczewka: reckoned nie pyta źródeł i nie rusza pamięci na dysku") {
    const stdfs::path root = nooked("twa-soczewka-pamiec");

    put(root, "heat.mkv");
    put(root, "gone.mkv");

    const auto source = std::make_shared<Counted>(std::map<std::string, std::vector<Candidate>>{
        {"heat", {movie("Gorączka", 1995, "949", "Heat")}}, {"gone", {movie("Gone", 2000, "1", "Gone")}}});

    (void)matched(planned(film(root), xml()).await(), search(source), twa::codecs::json()).await();

    same(source->calls.load(), 2);

    std::error_code why;

    stdfs::remove(root / "gone.mkv", why);

    const std::string before = remembered(root);
    const auto written = stdfs::last_write_time(root / ".twa" / "matches.json");

    const Plan made = reckoned(film(root), xml(), search(source), twa::codecs::json()).await();

    same(source->calls.load(), 2);
    same(remembered(root), before);
    ought(stdfs::last_write_time(root / ".twa" / "matches.json") == written);
    ought(before.find("gone.mkv") != std::string::npos);

    same(made.placements.size(), std::size_t{1});
    same(made.placements.front().standing, Standing::certain);
    same(made.placements.front().candidates.front().candidate.card.identity.title, std::string{"Gorączka"});
}

// Panel w korzeniu biblioteki: „…" przy pozycjach, dopóki soczewka liczy, potem znaczki — w porządku,
// pewna, do potwierdzenia — tytuł kandydata z pamięci w języku z ustawień, a wiersz stanu mówi, dokąd
// pewna pójdzie i ilu kandydatów czeka. Źródło nie słyszy pytania.
TRIAL("Soczewka: panel w korzeniu biblioteki — znaczki, tytuł kandydata i wiersz stanu") {
    talcite::Loop loop;

    twa::Settings settings;

    const stdfs::path root = nooked("twa-soczewka-panel");

    put(root, "Heat (1995)/Heat (1995).mkv");
    put(root, "Alien (1979).mkv");
    put(root, "solaris.mkv");
    put(root, "matrix.mkv");

    founded(film(root), twa::codecs::json()).await();

    const auto source = std::make_shared<Counted>(std::map<std::string, std::vector<Candidate>>{
        {"matrix", {movie("Matrix", 1999, "603", "The Matrix")}},
        {"solaris", {movie("Solaris", 1972, "593", "Solaris"), movie("Solaris", 2002, "2103", "Solaris")}}});

    (void)matched(planned(film(root), xml()).await(), search(source), twa::codecs::json()).await();

    const int asked = source->calls.load();

    twa::ui::Panels one{settings, xml(), sourced(source)};

    one.visit(one.left(), root);

    ought(turned(loop, *one.left(), root));
    ought(judged(loop, *one.left(), root / "matrix.mkv"));

    same(source->calls.load(), asked);

    const talcite::View seen = one.render({{0, 0}, {140, 30}});
    const twa::ui::Panel& left = *one.left();

    same(left.judgment(root / "Heat (1995)")->standing, Standing::tidy);
    same(left.judgment(root / "Alien (1979).mkv")->standing, Standing::certain);
    same(left.judgment(root / "solaris.mkv")->standing, Standing::doubtful);
    same(left.judgment(root / "matrix.mkv")->standing, Standing::certain);

    ought(line_with(seen, "/Heat (1995)").find(sign(left, "tidy")) != std::string::npos);
    ought(line_with(seen, "Alien (1979).mkv").find(sign(left, "certain")) != std::string::npos);
    ought(line_with(seen, "solaris.mkv").find(sign(left, "doubtful")) != std::string::npos);
    ought(line_with(seen, "solaris.mkv").find("(2)") != std::string::npos);
    ought(line_with(seen, "matrix.mkv").find("Matrix") != std::string::npos);

    stand(one, root / "Alien (1979).mkv");

    ought(anywhere(one.render({{0, 0}, {140, 30}}), sign(left, "certain") + " → Alien (1979)"));

    stand(one, root / "solaris.mkv");

    ought(anywhere(one.render({{0, 0}, {140, 30}}), sign(left, "doubtful") + " candidates: 2; Alt+T to choose"));

    stand(one, root / "matrix.mkv");

    ought(anywhere(one.render({{0, 0}, {140, 30}}), "→ The Matrix (1999)"));

    // Odświeżenie liczy od nowa, a dawne znaczki stoją, dopóki nie przyjdą nowe.
    put(root, "Obcy.mkv");

    one.revisit(root);

    ought(awaited(loop, [&left, &root] { return left.judgment(root / "Obcy.mkv") != nullptr; }));
    ought(left.judgment(root / "matrix.mkv") != nullptr);
    same(source->calls.load(), asked);

}

// Wynik soczewki w panelu: kilka pozycji pod jednym wierszem daje stan najpilniejszy, pozycja w środku
// wiersza nie daje mu tożsamości ani celu, wpis bez pozycji półki też ma zdanie w wierszu stanu,
// a liczenie w toku znaczy „…" pozycje, o których soczewka jeszcze nic nie wie.
TRIAL("Soczewka: worek bierze stan najpilniejszy, a liczenie w toku ma znak") {
    talcite::Loop loop;

    twa::Settings settings;

    const stdfs::path root = nooked("twa-soczewka-worek");

    put(root, "Worek/a.mkv");
    put(root, "Worek/b.mkv");
    put(root, "solaris.mkv");
    put(root, "notatki.txt", "x");

    founded(film(root), twa::codecs::json()).await();

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), root);

    ought(turned(loop, *one.left(), root));
    ought(judged(loop, *one.left(), root / "solaris.mkv"));

    twa::ui::Panel& left = *one.left();

    const auto judgment = [](const char* from, Standing standing) {
        Judgment made;

        made.from = talcite::fs::from_string(from);
        made.standing = standing;
        made.candidates = 3;
        made.to = "Heat (1995)";

        Identity heat;

        heat.title = "Heat";
        made.identity = heat;

        return made;
    };

    left.judged({judgment("Worek/a.mkv", Standing::certain), judgment("Worek/b.mkv", Standing::clashing),
                 judgment("Worek/c.mkv", Standing::tidy), judgment("notatki.txt", Standing::clashing)});

    const Judgment* worek = left.judgment(root / "Worek");

    ought(worek != nullptr);
    same(worek->standing, Standing::clashing);
    ought(!worek->identity.has_value());
    same(worek->candidates, std::size_t{0});
    same(talcite::fs::to_string(worek->to), std::string{"Worek"});

    // Ścieżka spoza katalogu panelu nie ma wyniku, choćby nazwa się zgadzała.
    ought(left.judgment(root.parent_path() / "notatki.txt") == nullptr);

    // Wpis, którego półka nie poznała, z wynikiem soczewki: zdanie o kolizji.
    stand(one, root / "notatki.txt");

    ought(anywhere(one.render({{0, 0}, {140, 30}}), sign(left, "clashing") + " collides; Alt+T shows the plan"));

    // Pozycja bez wyniku nie ma znaku, dopóki soczewka nie liczy — potem „…".
    ought(line_with(one.render({{0, 0}, {140, 30}}), "solaris.mkv").find(sign(left, "pending")) == std::string::npos);

    left.lensed();

    ought(line_with(one.render({{0, 0}, {140, 30}}), "solaris.mkv").find(sign(left, "pending")) != std::string::npos);
}

// Soczewka jest tylko w korzeniu biblioteki filmów: w jej podkatalogu i poza biblioteką znaczków nie
// ma. Wejście gdzie indziej w trakcie liczenia zrywa je — wynik nie trafia do panelu.
TRIAL("Soczewka: tylko w korzeniu biblioteki, a odejście zrywa liczenie") {
    talcite::Loop loop;

    twa::Settings settings;

    const stdfs::path root = nooked("twa-soczewka-gdzie");

    put(root, "Heat (1995)/Heat (1995).mkv");
    put(root, "solaris.mkv");

    founded(film(root), twa::codecs::json()).await();

    const stdfs::path outside = nooked("twa-soczewka-poza");

    put(outside, "solaris.mkv");

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), root / "Heat (1995)");

    ought(turned(loop, *one.left(), root / "Heat (1995)"));

    settled(loop);

    ought(!one.left()->lens_due());
    ought(one.left()->judgment(root / "Heat (1995)" / "Heat (1995).mkv") == nullptr);
    // Wiersz podkatalogu o nazwie pozycji z korzenia nie bierze jej znaczka.
    ought(one.left()->judgment(root / "Heat (1995)" / "solaris.mkv") == nullptr);

    one.visit(one.left(), outside);

    ought(turned(loop, *one.left(), outside));

    settled(loop);

    ought(!one.left()->lens_due());
    ought(one.left()->judgment(outside / "solaris.mkv") == nullptr);

    // Korzeń, a zaraz potem gdzie indziej: liczenie korzenia nie dochodzi.
    one.visit(one.left(), root);
    one.visit(one.left(), outside);

    ought(turned(loop, *one.left(), outside));

    settled(loop, 200);

    ought(one.left()->judgment(root / "solaris.mkv") == nullptr);
    ought(!one.left()->lens_due());

    // Z powrotem w korzeniu: znaczki są.
    one.visit(one.left(), root);

    ought(turned(loop, *one.left(), root));
    ought(judged(loop, *one.left(), root / "solaris.mkv"));

    // I znów w podkatalogu: znaczki korzenia zostają w korzeniu.
    one.visit(one.left(), root / "Heat (1995)");

    ought(turned(loop, *one.left(), root / "Heat (1995)"));
    ought(one.left()->judgment(root / "Heat (1995)" / "solaris.mkv") == nullptr);

}

// Biblioteka muzyki (L12d) też ma soczewkę: wiersz wykonawcy bierze stan swojego albumu, a ten idzie
// pod nazwę z układu.
TRIAL("Soczewka: biblioteka muzyki ma znaczki, katalog wykonawcy bierze stan albumu") {
    talcite::Loop loop;

    twa::Settings settings;

    const stdfs::path root = nooked("twa-soczewka-muzyka");

    put(root, "Band/Album (1999)/1 - Song.flac");

    founded(Library{root, Layout::jellyfin, Realm::music}, twa::codecs::json()).await();

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), root);

    ought(turned(loop, *one.left(), root));
    ought(judged(loop, *one.left(), root / "Band"));

    const Judgment* band = one.left()->judgment(root / "Band");

    ought(band != nullptr);

    if (band != nullptr) same(band->standing, Standing::certain);
}

// Tani sprawdzian propozycji: trzy rzeczy, które wyglądają na film — wideo albo katalog z rokiem
// 1900–2099 w nazwie, oddzielonym od innych cyfr. Ukryte się nie liczą; inne pliki też nie.
TRIAL("Propozycja: promising — trzy rzeczy, które wyglądają na film") {
    const auto entry = [](const std::string& name, talcite::fs::Kind kind) {
        talcite::fs::Entry made;

        made.where = stdfs::path{"/biblioteka"} / talcite::fs::from_string(name);
        made.kind = kind;

        return made;
    };

    using talcite::fs::Kind;

    ought(promising(std::vector<talcite::fs::Entry>{entry("Heat (1995)", Kind::folder), entry("alien.mkv", Kind::file),
                                                    entry("Lost.2004.S01", Kind::folder)}));
    ought(!promising(std::vector<talcite::fs::Entry>{entry("Heat (1995)", Kind::folder), entry("alien.mkv", Kind::file)}));
    ought(!promising(std::vector<talcite::fs::Entry>{entry("12345", Kind::folder), entry("Zdjęcia 1850", Kind::folder),
                                                     entry("IMG_20190512", Kind::folder),
                                                     entry("notatki.txt", Kind::file), entry("a.mkv", Kind::file),
                                                     entry("b.avi", Kind::file)}));
    ought(!promising(std::vector<talcite::fs::Entry>{entry(".ukryty 1999", Kind::folder), entry(".a.mkv", Kind::file),
                                                     entry("a.mkv", Kind::file), entry("b.mkv", Kind::file)}));
    ought(promising(std::vector<talcite::fs::Entry>{entry("Rok2001", Kind::folder), entry("a.mkv", Kind::file),
                                                    entry("b.mp4", Kind::file)}));
}

// Katalog spoza biblioteki, który wygląda na filmy, dostaje zdanie w wierszu podpowiedzi z liczbą
// pozycji i skrótem; zdanie schodzi przy następnym wejściu panelu. Katalog z dwoma filmami, katalog
// z muzyką i biblioteka — zdania nie dostają. Nic z tego nie pisze na dysk.
TRIAL("Propozycja: katalog z filmami dostaje zdanie, a pozostałe nie") {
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

    // Trzy katalogi z rokiem, a w nich muzyka: sprawdzian tani przechodzi, zajrzenie mówi „nie filmy".
    const stdfs::path albums = nooked("twa-propozycja-albumy");

    put(albums, "Band - First (1999)/01.mp3");
    put(albums, "Band - Second (2003)/01.mp3");
    put(albums, "Band - Third (2008)/01.mp3");

    const stdfs::path library = nooked("twa-propozycja-biblioteka");

    put(library, "alien.mkv");
    put(library, "solaris.avi");
    put(library, "heat.mkv");

    founded(film(library), twa::codecs::json()).await();

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), films);

    ought(turned(loop, *one.left(), films));
    ought(awaited(loop, [&one] { return !one.hint()->text().empty(); }));
    same(one.hint()->text(), std::string{"Looks like films: 3 items.  Alt+T — tidy up"});
    ought(!stdfs::exists(films / ".twa"));

    for (const stdfs::path& where : {pair, music, albums, library}) {
        one.visit(one.left(), where);

        ought(turned(loop, *one.left(), where));

        settled(loop, 50);

        ought(one.hint()->text().empty());
    }

    ought(!stdfs::exists(pair / ".twa"));
    ought(!stdfs::exists(music / ".twa"));
    ought(!stdfs::exists(albums / ".twa"));
}

// `auto`: katalog, który wygląda na filmy, staje się biblioteką przy samym wejściu i dostaje
// soczewkę. `menu`: nic — ani zdania, ani biblioteki.
TRIAL("Propozycja: auto zakłada bibliotekę przy wejściu, menu milczy") {
    talcite::Loop loop;

    twa::Settings settings;

    const stdfs::path quiet = nooked("twa-propozycja-menu");

    put(quiet, "alien.mkv");
    put(quiet, "solaris.avi");
    put(quiet, "heat.mkv");

    const stdfs::path made = nooked("twa-propozycja-auto");

    put(made, "Alien (1979).mkv");
    put(made, "solaris.avi");
    put(made, "heat.mkv");

    twa::ui::Panels one{settings, xml()};

    settings.set("shelf", "recognize", std::string{"menu"});

    one.visit(one.left(), quiet);

    ought(turned(loop, *one.left(), quiet));

    settled(loop, 50);

    ought(one.hint()->text().empty());
    ought(!stdfs::exists(quiet / ".twa"));

    settings.set("shelf", "recognize", std::string{"auto"});

    one.visit(one.left(), made);

    ought(turned(loop, *one.left(), made));
    ought(awaited(loop, [&made] { return stdfs::exists(made / ".twa" / "library.json"); }));
    ought(judged(loop, *one.left(), made / "Alien (1979).mkv"));
    same(one.left()->judgment(made / "Alien (1979).mkv")->standing, Standing::certain);
    ought(one.hint()->text().empty());

    ought(awaited(loop, [&settings] {
        std::ifstream input{settings.where(), std::ios::binary};

        const std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

        return text.find("\"libraries\"") != std::string::npos;
    }));
}

// `auto` na nośniku, na którym `.twa` nie da się założyć (tu w jego miejscu stoi plik): biblioteka
// nie powstaje, wiersz podpowiedzi mówi dlaczego, korzeń nie trafia do spisu znanych bibliotek,
// a odwiedziny innych katalogów idą dalej — dawniej każde następne wejście w obu panelach padało.
TRIAL("Propozycja: auto bez możliwości zapisu mówi to i nie psuje odwiedzin") {
    talcite::Loop loop;

    const stdfs::path home = nooked("twa-propozycja-oporna-ust");

    twa::Settings settings{home / "settings.json"};

    settings.set("shelf", "recognize", std::string{"auto"});

    const stdfs::path stubborn = nooked("twa-propozycja-oporna");

    put(stubborn, "Alien (1979).mkv");
    put(stubborn, "solaris.avi");
    put(stubborn, "heat.mkv");
    put(stubborn, ".twa");

    const stdfs::path other = nooked("twa-propozycja-oporna-obok");

    put(other, "notatka.txt");

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), stubborn);

    ought(turned(loop, *one.left(), stubborn));
    ought(awaited(loop, [&one] { return !one.hint()->text().empty(); }));
    ought(!stdfs::is_directory(stubborn / ".twa"));
    ought(settings.get<std::vector<std::map<std::string, std::string>>>("libraries").empty());

    one.visit(one.left(), other);

    ought(turned(loop, *one.left(), other));
    ought(one.modals()->current() == nullptr);

    one.visit(one.right(), stubborn);

    ought(turned(loop, *one.right(), stubborn));
    settled(loop, 50);
    ought(one.modals()->current() == nullptr);
}
