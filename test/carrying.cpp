#include "twa/plan.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <tuple>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"

#include "xml.hpp"

#include "proving.hpp"
#include "stage.hpp"

// Wykonanie planu i cofnięcie wpisu. Wszystko biegnie na puli i nie wraca na pętlę, więc próby czekają
// na obietnice wprost (`await`). Plany do prób porażek składamy ręcznie — `Plan` to zwykła wartość,
// a porażkę łatwiej postawić na dysku niż wywołać planowaniem.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

stdfs::path pathed(const std::string& one) { return talcite::fs::from_string(one); }

std::string slashed(const stdfs::path& one) {
    std::string made = talcite::fs::to_string(one);

    std::replace(made.begin(), made.end(), '\\', '/');

    return made;
}

twa::codecs::Xml coded() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

stdfs::path put(const stdfs::path& root, const std::string& relative, const std::string& content = "x") {
    const stdfs::path where = root / pathed(relative);

    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << content;

    return where;
}

std::string inside(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    return {std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

bool there(const stdfs::path& root, const std::string& relative) {
    std::error_code why;

    return stdfs::exists(root / pathed(relative), why);
}

Library film(const stdfs::path& root) { return Library{root, Layout::jellyfin, Realm::film}; }

History chronicle(const stdfs::path& root) { return History{root, twa::codecs::json()}; }

std::string told(const std::vector<Step>& steps) {
    std::string made;

    for (const Step& one : steps) {
        if (!made.empty()) made += " | ";

        if (const auto* step = std::get_if<Made>(&one)) made += "made " + slashed(step->at);
        else if (const auto* moved = std::get_if<Moved>(&one)) made += slashed(moved->from) + " -> " + slashed(moved->to);
        else if (const auto* trashed = std::get_if<Trashed>(&one)) made += "trashed " + slashed(trashed->from);
        else made += "?";
    }

    return made;
}

std::string told(const std::vector<Missed>& missed) {
    std::string made;

    for (const Missed& one : missed) {
        if (!made.empty()) made += " | ";

        made += slashed(one.at) + (one.why == Amiss::taken ? " taken" : one.why == Amiss::gone ? " gone" : " refused");
    }

    return made;
}

// Spis drzewa bez `.twa`: ścieżka, czy katalog, rozmiar i czas zmiany pliku. Czas katalogu rusza się
// przy każdej zmianie w środku, więc go nie porównujemy; przeniesienie czasu pliku nie zmienia.
using Survey = std::map<std::string, std::tuple<bool, std::uintmax_t, std::int64_t>>;

Survey surveyed(const stdfs::path& root) {
    Survey made;

    std::error_code why;

    for (auto at = stdfs::recursive_directory_iterator{root, why}; at != stdfs::recursive_directory_iterator{};
         at.increment(why)) {
        const stdfs::path relative = at->path().lexically_relative(root);

        if (*relative.begin() == ".twa") {
            at.disable_recursion_pending();

            continue;
        }

        const bool folder = at->is_directory(why);

        made[slashed(relative)] = {folder, folder ? 0 : at->file_size(why),
                                   folder ? 0 : at->last_write_time(why).time_since_epoch().count()};
    }

    return made;
}

Placement certain(std::string from, std::vector<Step> steps) {
    Placement made;
    made.from = pathed(from);
    made.steps = std::move(steps);
    made.standing = Standing::certain;

    return made;
}

Moved moved(const std::string& from, const std::string& to) { return Moved{pathed(from), pathed(to)}; }

Plan by_hand(const stdfs::path& root, std::vector<Placement> placements) {
    Plan made;
    made.library = film(root);
    made.placements = std::move(placements);

    return made;
}

constexpr const char* heated =
    "<movie><title>Gorączka</title><originaltitle>Heat</originaltitle><year>1995</year></movie>\n";

}

// --- Wykonanie ------------------------------------------------------------------------------------

// Pozycje pewne idą na dysk, wątpliwa zostaje. Wpis zamknięty mówi dokładnie to, co się stało, stoi
// w historii, a nowy spis nie widzi własnych zmian twa jako cudzych.
TRIAL("Wykonanie: pewne idą na dysk, wpis mówi to samo, a spis nie widzi własnych zmian") {
    const stdfs::path root = nooked("twa-wykonanie");

    put(root, "Heat.1995.1080p.mkv", "film");
    put(root, "Heat.1995.1080p.nfo", heated);
    put(root, "Heat.1995.1080p.en.srt", "napisy");
    put(root, "Alien (1979)/alien.mkv", "obcy");
    put(root, "Rocky.1976.mkv", "rocky");

    History history = chronicle(root);

    const Plan plan = planned(film(root), coded()).await();
    const auto tally = std::make_shared<Tally>();

    const Entry entry = carried(history, plan, tally).await().value();

    same(inside(root / "Heat (1995)" / "Heat (1995).mkv"), std::string{"film"});
    same(inside(root / "Heat (1995)" / "Heat (1995).en.srt"), std::string{"napisy"});
    ought(there(root, "Heat (1995)/Heat (1995).nfo"));
    same(inside(root / "Alien (1979)" / "Alien (1979).mkv"), std::string{"obcy"});
    ought(there(root, "Rocky.1976.mkv"));
    ought(!there(root, "Heat.1995.1080p.mkv"));

    same(told(entry.steps), std::string{"Alien (1979)/alien.mkv -> Alien (1979)/Alien (1979).mkv"
                                        " | made Heat (1995)"
                                        " | Heat.1995.1080p.mkv -> Heat (1995)/Heat (1995).mkv"
                                        " | Heat.1995.1080p.en.srt -> Heat (1995)/Heat (1995).en.srt"
                                        " | Heat.1995.1080p.nfo -> Heat (1995)/Heat (1995).nfo"});
    same(entry.starts, (std::vector<std::size_t>{0, 1}));
    ought(entry.missed.empty());
    ought(entry.finished);
    same(entry.cause, Cause::tidy);
    ought(!entry.reverts.has_value());

    same(tally->done.load(), std::size_t{2});
    same(tally->whole.load(), std::size_t{2});

    const std::vector<Entry> all = history.entries().await();

    ought(!all.empty());
    ought(all.back() == entry);
    ought(!history.noticed().await().has_value());
}

// Porażka zatrzymuje swoją pozycję, a następne idą dalej. Powód porażki ma nazwę: cel zajęty, źródła
// nie ma, system odmówił. To, co w zatrzymanej pozycji zdążyło się stać, zostaje we wpisie.
TRIAL("Wykonanie: zajęty cel, zniknięte źródło i odmowa zatrzymują pozycję, a nie wykonanie") {
    const stdfs::path root = nooked("twa-wykonanie-porazki");

    put(root, "a.mkv", "a");
    put(root, "a.srt", "napisy a");
    put(root, "b.mkv", "b");
    put(root, "c.mkv", "c");
    put(root, "d.mkv", "d");
    put(root, "e.mkv", "e");

    const Plan plan = by_hand(root, {
                                        certain("a.mkv", {moved("a.mkv", "b.mkv"), moved("a.srt", "b.srt")}),
                                        certain("gone.mkv", {moved("gone.mkv", "x.mkv")}),
                                        certain("c.mkv", {moved("c.mkv", "nie ma/c.mkv")}),
                                        certain("d.mkv", {Made{pathed("D")}, moved("d.mkv", "D/d.mkv"), moved("d.srt", "D/d.srt")}),
                                        certain("e.mkv", {moved("e.mkv", "E.mkv")}),
                                    });

    const Entry entry = carried(chronicle(root), plan).await().value();

    same(told(entry.steps), std::string{"made D | d.mkv -> D/d.mkv | e.mkv -> E.mkv"});
    same(told(entry.missed), std::string{"a.mkv taken | gone.mkv gone | c.mkv refused | d.srt gone"});
    same(entry.starts, (std::vector<std::size_t>{0, 2}));

    same(inside(root / "a.mkv"), std::string{"a"});
    same(inside(root / "b.mkv"), std::string{"b"});
    ought(there(root, "a.srt"));
    ought(!there(root, "b.srt"));
    ought(there(root, "c.mkv"));
    same(inside(root / "E.mkv"), std::string{"e"});
    ought(entry.finished);
}

// Katalog, który już stoi, nie trafia do wpisu — cofnięcie wyrzuciłoby cudzy katalog. Plik w miejscu
// katalogu zajmuje cel i zatrzymuje pozycję. Katalog, którego system nie założy (pod plikiem), to
// odmowa.
TRIAL("Wykonanie: zastany katalog nie trafia do wpisu, plik w jego miejscu zajmuje cel") {
    const stdfs::path root = nooked("twa-wykonanie-zastane");

    put(root, "f.mkv", "f");
    put(root, "g.mkv", "g");
    put(root, "G", "to nie katalog");
    put(root, "h.mkv", "h");
    put(root, "H", "też nie katalog");

    std::error_code why;

    stdfs::create_directories(root / "F", why);

    const Plan plan = by_hand(root, {
                                        certain("f.mkv", {Made{pathed("F")}, moved("f.mkv", "F/f.mkv")}),
                                        certain("g.mkv", {Made{pathed("G")}, moved("g.mkv", "G/g.mkv")}),
                                        certain("h.mkv", {Made{pathed("H/pod")}, moved("h.mkv", "H/pod/h.mkv")}),
                                    });

    const Entry entry = carried(chronicle(root), plan).await().value();

    same(told(entry.steps), std::string{"f.mkv -> F/f.mkv"});
    same(told(entry.missed), std::string{"G taken | H/pod refused"});
    ought(there(root, "g.mkv"));
    ought(there(root, "h.mkv"));
}

// Zmiana zrobiona poza twa przed wykonaniem staje we własnym wpisie, przed naszym — inaczej nowy
// spis po wykonaniu połknąłby ją bez śladu.
TRIAL("Wykonanie: zmiana spoza twa wchodzi do historii przed naszą") {
    const stdfs::path root = nooked("twa-wykonanie-spoza");

    put(root, "a.mkv");

    History history = chronicle(root);

    ought(!history.noticed().await().has_value());

    put(root, "obcy.txt", "ktoś");

    const Entry entry = carried(history, by_hand(root, {certain("a.mkv", {moved("a.mkv", "A.mkv")})})).await().value();

    const std::vector<Entry> all = history.entries().await();

    same(all.size(), std::size_t{2});
    same(all.front().cause, Cause::outside);
    ought(all.front().steps == std::vector<Step>{Seen{Noticed::appeared, pathed("obcy.txt")}});
    ought(all.front().number < entry.number);
    same(told(entry.steps), std::string{"a.mkv -> A.mkv"});
}

// Wykonują się tylko pozycje pewne — wątpliwe, kolidujące i nieznane podnosi do pewnych człowiek.
// `halted` zatrzymuje przed pierwszą pozycją, a wpis nie powstaje: nic się nie stało. Plan bez
// pozycji pewnych też go nie zakłada.
TRIAL("Wykonanie: tylko pewne, a zatrzymanie przed startem niczego nie rusza ani nie zapisuje") {
    const stdfs::path root = nooked("twa-wykonanie-tylko-pewne");

    put(root, "a.mkv");
    put(root, "b.mkv");
    put(root, "c.mkv");

    Plan plan = by_hand(root, {
                                  certain("a.mkv", {moved("a.mkv", "A.mkv")}),
                                  certain("b.mkv", {moved("b.mkv", "B.mkv")}),
                                  certain("c.mkv", {moved("c.mkv", "C.mkv")}),
                              });

    plan.placements[1].standing = Standing::doubtful;
    plan.placements[2].standing = Standing::clashing;

    const auto stopped = std::make_shared<Tally>();
    stopped->halted.store(true);

    ought(!carried(chronicle(root), plan, stopped).await().has_value());
    same(stopped->done.load(), std::size_t{0});
    same(stopped->whole.load(), std::size_t{1});
    ought(there(root, "a.mkv"));
    ought(chronicle(root).entries().await().empty());

    Plan none = plan;

    none.placements[0].standing = Standing::tidy;

    ought(!carried(chronicle(root), none).await().has_value());
    ought(chronicle(root).entries().await().empty());

    const Entry entry = carried(chronicle(root), plan).await().value();

    same(told(entry.steps), std::string{"a.mkv -> A.mkv"});
    ought(there(root, "b.mkv"));
    ought(there(root, "c.mkv"));
}

// Wpis powstaje, gdy rusza pierwsza pozycja — choćby nic się z niej nie udało: wtedy mówi same
// pominięte i nie ma pozycji do cofnięcia.
TRIAL("Wykonanie: wpis powstaje przy pierwszej pozycji, choćby nic się z niej nie udało") {
    const stdfs::path root = nooked("twa-wykonanie-sama-porazka");

    put(root, "a.mkv", "a");
    put(root, "b.mkv", "b");

    const std::optional<Entry> entry =
        carried(chronicle(root), by_hand(root, {certain("a.mkv", {moved("a.mkv", "b.mkv")})})).await();

    ought(entry.has_value());
    ought(entry->steps.empty());
    ought(entry->starts.empty());
    same(told(entry->missed), std::string{"a.mkv taken"});
    ought(entry->finished);
    same(chronicle(root).entries().await().size(), std::size_t{1});
}

// Postęp czyta się z innego wątku, kiedy pula pracuje — bez wywołań zwrotnych, samym `Tally`.
TRIAL("Wykonanie: postęp czyta się z innego wątku w trakcie") {
    const stdfs::path root = nooked("twa-wykonanie-postep");

    std::vector<Placement> placements;

    for (int at = 0; at < 20; ++at) {
        const std::string name = "film" + std::to_string(at) + ".mkv";

        put(root, name);
        placements.push_back(certain(name, {moved(name, "nowy" + std::to_string(at) + ".mkv")}));
    }

    const auto tally = std::make_shared<Tally>();

    talcite::Promise<std::optional<Entry>> running = carried(chronicle(root), by_hand(root, std::move(placements)), tally);

    running.start();

    std::size_t seen = 0;

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{30};

    while (tally->done.load() < 20 && std::chrono::steady_clock::now() < deadline) {
        seen = std::max(seen, tally->done.load());

        std::this_thread::yield();
    }

    same(running.await().value().steps.size(), std::size_t{20});
    same(tally->whole.load(), std::size_t{20});
    ought(seen <= 20);
}

// Długi plan nie jest jednym łańcuchem obietnic: kroki idą pompą, więc ani czas, ani stos nie rosną
// z liczbą kroków szybciej niż ona sama. Łańcuch z talcite podwaja przy każdym ogniwie koszt kopii
// i przy kilkudziesięciu krokach stawał.
TRIAL("Wykonanie: długi plan idzie pompą") {
    const stdfs::path root = nooked("twa-wykonanie-dlugie");

    std::vector<Placement> placements;

    for (int at = 0; at < 300; ++at) {
        const std::string name = "f" + std::to_string(at);

        put(root, name + ".mkv");
        placements.push_back(certain(name, {Made{pathed(name)}, moved(name + ".mkv", name + "/" + name + ".mkv")}));
    }

    const Entry entry = carried(chronicle(root), by_hand(root, std::move(placements))).await().value();

    same(entry.steps.size(), std::size_t{600});
    ought(entry.missed.empty());
    ought(there(root, "f299/f299.mkv"));
}

// Historia jednej biblioteki i plan drugiej to pomyłka programisty — nic się nie dzieje.
TRIAL("Wykonanie: historia i plan z różnych bibliotek to pomyłka") {
    const stdfs::path root = nooked("twa-wykonanie-cudza");
    const stdfs::path other = nooked("twa-wykonanie-cudza-inna");

    put(root, "a.mkv");

    threw((void)carried(chronicle(other), by_hand(root, {certain("a.mkv", {moved("a.mkv", "A.mkv")})})));

    ought(there(root, "a.mkv"));
}

// --- Cofnięcie ------------------------------------------------------------------------------------

// Cofnięcie przywraca drzewo sprzed wykonania — założone katalogi idą do kosza wpisu, a nie
// w niebyt — a cofnięcie cofnięcia przywraca drzewo po wykonaniu. Wpis cofnięcia wie, który wpis
// cofa.
TRIAL("Cofnięcie: przywraca stan sprzed wykonania, a cofnięcie cofnięcia — stan po nim") {
    const stdfs::path root = nooked("twa-cofniecie");

    put(root, "Heat (1995).mkv", "film");
    put(root, "Heat (1995).pl.srt", "napisy");
    put(root, "alien (1979)/x.mkv", "obcy");
    put(root, "alien (1979)/x.en.srt", "subs");
    put(root, "Worek/Rocky (1976).mkv", "rocky");
    put(root, "Worek/Aliens (1986).mkv", "aliens");

    History history = chronicle(root);

    const Survey before = surveyed(root);

    const Entry entry = carried(history, planned(film(root), coded()).await()).await().value();

    const Survey after = surveyed(root);

    ought(after != before);
    ought(entry.missed.empty());
    ought(there(root, "Rocky (1976)/Rocky (1976).mkv"));

    const Plan back = reversed(history, entry).await();

    ought(back.clashes.empty());
    same(back.cause, Cause::undo);
    same(back.reverts, std::optional<std::uint64_t>{entry.number});

    for (const Placement& one : back.placements) same(one.standing, Standing::certain);

    const Entry undone = carried(history, back).await().value();

    ought(undone.missed.empty());
    same(undone.cause, Cause::undo);
    same(undone.reverts, std::optional<std::uint64_t>{entry.number});
    ought(surveyed(root) == before);
    ought(stdfs::is_directory(history.trash(undone, pathed("Heat (1995)"))));

    const Entry again = carried(history, reversed(history, undone).await()).await().value();

    ought(again.missed.empty());
    same(again.reverts, std::optional<std::uint64_t>{undone.number});
    ought(surveyed(root) == after);
    ought(!history.noticed().await().has_value());
}

// Zmiana samej wielkości liter cofa się jak każda inna. Na systemie bez wielkości liter dawna nazwa
// „stoi", bo to ta sama rzecz — cofnięcie rozpoznaje ją jako wolną, a nie jako kolizję.
TRIAL("Cofnięcie: sama wielkość liter wraca") {
    const stdfs::path root = nooked("twa-cofniecie-wielkosc");

    put(root, "heat (1995)/heat (1995).mkv", "film");
    put(root, "heat (1995)/heat (1995).nfo", "<movie><title>Heat</title><year>1995</year></movie>");

    History history = chronicle(root);

    const Survey before = surveyed(root);

    const Entry entry = carried(history, planned(film(root), coded()).await()).await().value();

    ought(there(root, "Heat (1995)/Heat (1995).mkv"));
    ought(entry.missed.empty());

    const Plan back = reversed(history, entry).await();

    ought(back.clashes.empty());

    const Entry undone = carried(history, back).await().value();

    ought(undone.missed.empty());
    ought(surveyed(root) == before);
}

// Przerwany program zostawia wpis niedokończony z tym, co zdążyło się stać; cofa się go tą samą
// drogą co zamknięty. Pozycja otwarta na końcu, w której nic się jeszcze nie stało, nie daje pozycji
// cofnięcia.
TRIAL("Cofnięcie: przerwane wykonanie cofa się tak samo") {
    const stdfs::path root = nooked("twa-cofniecie-przerwane");

    put(root, "a.mkv", "a");
    put(root, "b.mkv", "b");

    History history = chronicle(root);

    const Survey before = surveyed(root);

    Entry entry = history.begun(Cause::tidy).await();

    std::error_code why;

    stdfs::create_directories(root / "A", why);
    stdfs::rename(root / "a.mkv", root / "A" / "a.mkv", why);

    entry.steps = {Made{pathed("A")}, moved("a.mkv", "A/a.mkv")};
    entry.starts = {0, 2};

    history.noted(entry).await();

    const std::vector<Entry> all = history.entries().await();

    ought(!all.back().finished);

    const Plan back = reversed(history, all.back()).await();

    same(back.placements.size(), std::size_t{1});

    carried(history, back).await();

    ought(surveyed(root) == before);
}

// Cofnięcie niczego nie wymusza. Rzecz, której dawne miejsce ktoś zajął, to kolizja; rzecz, która
// już wróciła, to porządek; rzecz, której nie ma nigdzie, jest nieznana. Katalog, w którym coś
// przybyło, zostaje — wykonanie odnotowuje go jako zajęty.
TRIAL("Cofnięcie: tego, co zmieniło się potem, nie rusza") {
    const stdfs::path root = nooked("twa-cofniecie-potem");

    put(root, "b1.mkv", "przeniesiony");
    put(root, "a1.mkv", "ktoś tu położył");
    put(root, "a2.mkv", "już wrócił");
    put(root, "D/nowy.txt", "przybyło");

    History history = chronicle(root);

    Entry entry = history.begun(Cause::tidy).await();

    entry.steps = {moved("a1.mkv", "b1.mkv"), moved("a2.mkv", "b2.mkv"), moved("a3.mkv", "b3.mkv"), Made{pathed("D")},
                   Made{pathed("E")}};
    entry.finished = true;

    history.noted(entry).await();

    const Plan back = reversed(history, entry).await();

    const auto standing_of = [&back](const std::string& from) {
        for (const Placement& one : back.placements)
            if (slashed(one.from) == from) return one.standing;

        return Standing::tidy;
    };

    same(back.placements.size(), std::size_t{5});
    same(slashed(back.placements.front().from), std::string{"E"});
    same(standing_of("E"), Standing::tidy);
    same(standing_of("D"), Standing::certain);
    same(standing_of("b3.mkv"), Standing::unknown);
    same(standing_of("b2.mkv"), Standing::tidy);
    same(standing_of("b1.mkv"), Standing::clashing);

    same(back.clashes.size(), std::size_t{1});
    same(slashed(back.clashes.front().at), std::string{"a1.mkv"});

    const Entry undone = carried(history, back).await().value();

    ought(undone.steps.empty());
    same(told(undone.missed), std::string{"D taken"});
    same(inside(root / "a1.mkv"), std::string{"ktoś tu położył"});
    same(inside(root / "b1.mkv"), std::string{"przeniesiony"});
    ought(there(root, "D/nowy.txt"));
}

// Pozycja wpisu wraca jedną pozycją planu — katalog filmu razem z plikami w środku — a miejscem pozycji
// jest przeniesienie samej pozycji: w cofnięciu porządkowania pierwsze z jej przeniesień odwrócone,
// w cofnięciu cofnięcia ostatnie. Dzięki temu ponowienie pokazuje pozycję tak jak porządkowanie.
TRIAL("Cofnięcie: pozycja wpisu wraca jedną pozycją planu, a jej miejscem jest przeniesienie pozycji") {
    const stdfs::path root = nooked("twa-cofniecie-pozycje");

    put(root, "stary/a.mkv", "a");
    put(root, "stary/a.srt", "s");
    put(root, "b.mkv", "b");

    History history = chronicle(root);

    const Survey before = surveyed(root);

    const Plan plan = by_hand(root, {
                                        certain("stary", {moved("stary", "Nowy"), moved("Nowy/a.mkv", "Nowy/Nowy.mkv"),
                                                          moved("Nowy/a.srt", "Nowy/Nowy.srt")}),
                                        certain("b.mkv", {Made{pathed("B")}, moved("b.mkv", "B/b.mkv")}),
                                    });

    const Entry entry = carried(history, plan).await().value();

    same(entry.starts, (std::vector<std::size_t>{0, 3}));

    const Survey after = surveyed(root);

    const Plan back = reversed(history, entry).await();

    same(back.placements.size(), std::size_t{2});
    same(slashed(back.placements[0].from), std::string{"B/b.mkv"});
    same(slashed(back.placements[0].to), std::string{"b.mkv"});
    same(told(back.placements[0].steps), std::string{"B/b.mkv -> b.mkv | trashed B"});
    same(slashed(back.placements[1].from), std::string{"Nowy"});
    same(slashed(back.placements[1].to), std::string{"stary"});
    same(told(back.placements[1].steps),
         std::string{"Nowy/Nowy.srt -> Nowy/a.srt | Nowy/Nowy.mkv -> Nowy/a.mkv | Nowy -> stary"});

    const Entry undone = carried(history, back).await().value();

    same(undone.starts, (std::vector<std::size_t>{0, 2}));
    ought(surveyed(root) == before);

    const Plan again = reversed(history, undone).await();

    same(again.placements.size(), std::size_t{2});
    same(slashed(again.placements[0].from), std::string{"stary"});
    same(slashed(again.placements[0].to), std::string{"Nowy"});
    same(slashed(again.placements[1].from), std::string{"b.mkv"});
    same(slashed(again.placements[1].to), std::string{"B/b.mkv"});

    for (const Placement& one : again.placements) same(one.standing, Standing::certain);

    carried(history, again).await();

    ought(surveyed(root) == after);
}

// Kroki pozycji mówią o miejscach z chwili swojego wykonania: po zmianie nazwy katalogu, po zmianie
// nazwy podkatalogu w nim, po wcześniejszym kroku łańcucha. Cofnięcie i ponowienie oceniają dysk tak,
// jak będzie wyglądał w chwili kroku — przeniesienia zaplanowane wcześniej zdejmuje się od ostatniego.
TRIAL("Cofnięcie: zagnieżdżone zmiany nazw i łańcuch wracają w obie strony") {
    const stdfs::path root = nooked("twa-cofniecie-lancuch");

    put(root, "stary/a/x.mkv", "x");
    put(root, "c1.mkv", "c");

    History history = chronicle(root);

    const Survey before = surveyed(root);

    const Plan plan = by_hand(root, {
                                        certain("stary", {moved("stary", "Nowy"), moved("Nowy/a", "Nowy/b"),
                                                          moved("Nowy/b/x.mkv", "Nowy/b/y.mkv")}),
                                        certain("c1.mkv", {moved("c1.mkv", "c2.mkv"), moved("c2.mkv", "c3.mkv")}),
                                    });

    const Entry entry = carried(history, plan).await().value();

    ought(entry.missed.empty());

    const Survey after = surveyed(root);

    const Plan back = reversed(history, entry).await();

    same(told(back.placements[0].steps), std::string{"c3.mkv -> c2.mkv | c2.mkv -> c1.mkv"});

    const Entry undone = carried(history, back).await().value();

    ought(undone.missed.empty());
    ought(surveyed(root) == before);

    const Plan again = reversed(history, undone).await();

    for (const Placement& one : again.placements) same(one.standing, Standing::certain);

    const Entry redone = carried(history, again).await().value();

    ought(redone.missed.empty());
    ought(surveyed(root) == after);
}

// Pozycja, w której jeden krok koliduje, a drugi dałoby się cofnąć, jest kolizją — całość albo nic.
// Pozycja, której nie ma ani tu, ani tam, jest nieznana.
TRIAL("Cofnięcie: kolizja jednego kroku to kolizja całej pozycji") {
    const stdfs::path root = nooked("twa-cofniecie-pozycja-kolizja");

    put(root, "Nowy/Nowy.mkv", "a");
    put(root, "Nowy/Nowy.srt", "s");
    put(root, "a.srt", "ktoś tu położył");

    History history = chronicle(root);

    Entry entry = history.begun(Cause::tidy).await();

    entry.steps = {moved("a.mkv", "Nowy/Nowy.mkv"), moved("a.srt", "Nowy/Nowy.srt"), moved("c.mkv", "C/c.mkv")};
    entry.starts = {0, 2};
    entry.finished = true;

    history.noted(entry).await();

    const Plan back = reversed(history, entry).await();

    same(back.placements.size(), std::size_t{2});
    same(slashed(back.placements[0].from), std::string{"C/c.mkv"});
    same(back.placements[0].standing, Standing::unknown);
    same(slashed(back.placements[1].from), std::string{"Nowy/Nowy.mkv"});
    same(back.placements[1].standing, Standing::clashing);
    same(back.clashes.size(), std::size_t{1});
}

// --- Wpis -----------------------------------------------------------------------------------------

// Pominięte i numer cofniętego wpisu wracają z pliku. Wpis zapisany przed nimi czyta się dalej, a wpis
// z pominiętym nie do odczytania nie jest wpisem — tak jak z krokiem.
TRIAL("Wpis: pominięte i numer cofniętego wracają z pliku, stary wpis czyta się dalej") {
    const stdfs::path root = nooked("twa-wpis-pominiete");

    History history = chronicle(root);

    Entry entry = history.begun(Cause::undo).await();

    entry.steps = {moved("a.mkv", "b.mkv")};
    entry.missed = {Missed{pathed("c.mkv"), Amiss::taken}, Missed{pathed("Gorączka/d.mkv"), Amiss::gone},
                    Missed{pathed("e.mkv"), Amiss::refused}};
    entry.reverts = 7;
    entry.finished = true;

    history.noted(entry).await();

    put(root, ".twa/history/00000100.json",
        "{\"version\":1,\"number\":100,\"when\":0,\"cause\":\"tidy\",\"finished\":true,\"steps\":[]}");
    put(root, ".twa/history/00000101.json",
        "{\"version\":1,\"number\":101,\"when\":0,\"cause\":\"tidy\",\"finished\":true,\"steps\":[],"
        "\"missed\":[{\"at\":\"a\",\"why\":\"lost\"}]}");
    put(root, ".twa/history/00000102.json",
        "{\"version\":1,\"number\":102,\"when\":0,\"cause\":\"tidy\",\"finished\":true,\"steps\":[],\"reverts\":0}");
    put(root, ".twa/history/00000103.json",
        "{\"version\":1,\"number\":103,\"when\":0,\"cause\":\"tidy\",\"finished\":true,\"steps\":[],\"missed\":\"a\"}");
    put(root, ".twa/history/00000104.json",
        "{\"version\":1,\"number\":104,\"when\":0,\"cause\":\"tidy\",\"finished\":true,\"steps\":[],"
        "\"missed\":[{\"at\":\"\",\"why\":\"gone\"}]}");

    const std::vector<Entry> all = history.entries().await();

    same(all.size(), std::size_t{2});
    ought(all.front() == entry);
    same(all.back().number, std::uint64_t{100});
    ought(all.back().missed.empty());
    ought(!all.back().reverts.has_value());
}

// **Katalog, który opustoszał, idzie do kosza** (L12d): worek, z którego wyjechały oba filmy, znika
// razem z miniaturami Windows, które w nim zostały; krok jest we wpisie pozycji, która go opróżniła,
// więc cofnięcie przywraca worek, zanim wrócą do niego filmy. Katalog, w którym coś zostało, stoi.
TRIAL("Wykonanie: katalog, który opustoszał, idzie do kosza ze śmieciami, cofnięcie go przywraca") {
    const stdfs::path root = nooked("twa-wykonanie-pusty");

    put(root, "Worek/Heat.1995.1080p.mkv", "film");
    put(root, "Worek/Alien.1979.1080p.mkv", "obcy");
    put(root, "Worek/Thumbs.db", "miniatury");
    put(root, "Pelny/Rocky.1976.1080p.mkv", "rocky");
    put(root, "Pelny/Jaws.1975.1080p.mkv", "szczeki");
    put(root, "Pelny/notatki.txt", "zostaje");

    History history = chronicle(root);

    Plan plan = planned(film(root), coded()).await();

    for (Placement& one : plan.placements) one.standing = Standing::certain;

    const Entry entry = carried(history, plan).await().value();

    ought(entry.missed.empty());
    ought(there(root, "Heat (1995)/Heat (1995).mkv"));
    ought(there(root, "Alien (1979)/Alien (1979).mkv"));
    ought(there(root, "Rocky (1976)/Rocky (1976).mkv"));
    ought(!there(root, "Worek"));
    ought(there(root, "Pelny/notatki.txt"));

    // Kosz dla worka stoi we wpisie ostatniej pozycji, która z niego wyjechała, po jej przenosinach.
    ought(std::get_if<Trashed>(&entry.steps.back()) != nullptr);

    const Entry undone = carried(history, reversed(history, entry).await()).await().value();

    ought(undone.missed.empty());
    same(inside(root / "Worek" / "Heat.1995.1080p.mkv"), std::string{"film"});
    same(inside(root / "Worek" / "Thumbs.db"), std::string{"miniatury"});
    ought(there(root, "Pelny/Rocky.1976.1080p.mkv"));
}
