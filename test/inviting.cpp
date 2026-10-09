#include "twa/invitation.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "talcite/bytes.hpp"
#include "twa/codecs.hpp"

#include "proving.hpp"
#include "stage.hpp"

// **Zaproszenia — rdzeń** (S1b). Kody, stan z faktów, granice i próby liczą się bez dysku;
// zapis i odczyt — na prawdziwym katalogu.

namespace {

namespace stdfs = std::filesystem;

using namespace twa::share;

using Seconds = std::chrono::sys_seconds;

Seconds at(long long seconds) { return Seconds{std::chrono::seconds{seconds}}; }

void written(const stdfs::path& where, const std::string& what) {
    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << what;
}

std::string inside(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    return {std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

bool within(const std::string& text, std::string_view from) {
    return std::all_of(text.begin(), text.end(), [from](char one) { return from.find(one) != std::string_view::npos; });
}

Invitation plain(Limits limits = {}) {
    Invitation made;

    made.id = "0123456789abcdef";
    made.name = "Dla Ani";
    made.scope = {"/filmy/Heat (1995)"};
    made.media = usual_media();
    made.made = at(1000);
    made.limits = limits;
    made.code = Code{"abcd", "abcdefghjk"};

    return made;
}

}

// --- Kody ----------------------------------------------------------------------------------------

TRIAL("Zaproszenie: kod z każdego alfabetu ma swoją długość i tylko swoje znaki") {
    const Code mixed = coined(Alphabet::mixed, {});
    const Code letters = coined(Alphabet::letters, {});
    const Code digits = coined(Alphabet::digits, {});

    same(mixed.label.size(), std::size_t{4});
    same(mixed.word.size(), std::size_t{10});
    ought(within(mixed.label + mixed.word, "23456789abcdefghjkmnpqrstuvwxyz"));

    same(letters.label.size(), std::size_t{4});
    same(letters.word.size(), std::size_t{11});
    ought(within(letters.label + letters.word, "abcdefghjkmnpqrstuvwxyz"));

    same(digits.label.size(), std::size_t{4});
    same(digits.word.size(), std::size_t{15});
    ought(within(digits.label + digits.word, "0123456789"));

    // Dwa kody z rzędu to dwa różne słowa — przy 48 bitach powtórka byłaby cudem.
    ought(coined(Alphabet::mixed, {}).word != coined(Alphabet::mixed, {}).word);
}

TRIAL("Zaproszenie: etykieta omija zajęte, choćby została jedna wolna") {
    std::set<std::string> taken;

    for (int one = 0; one < 10000; ++one) {
        std::string label = std::to_string(one);

        label.insert(0, 4 - label.size(), '0');

        if (label != "4711") taken.insert(label);
    }

    same(coined(Alphabet::digits, taken).label, std::string{"4711"});
}

// Bajt spoza ostatniej pełnej wielokrotności odpada: bez tego cyfry 0–5 wypadałyby z 26 bajtów,
// a 6–9 z 25 — udział pierwszych sześciu rósłby z 0,600 do 0,609. Przy 300 tysiącach znaków to
// dziesięć odchyleń; próg leży pośrodku.
TRIAL("Zaproszenie: znaki losują się równo z całego alfabetu") {
    std::uint64_t low = 0;
    std::uint64_t all = 0;

    for (int one = 0; one < 20000; ++one)
        for (const char each : coined(Alphabet::digits, {}).word) {
            low += each <= '5' ? 1 : 0;
            ++all;
        }

    const double share = static_cast<double>(low) / static_cast<double>(all);

    ought(share > 0.595 && share < 0.6047);
}

TRIAL("Zaproszenie: kod do podyktowania i z powrotem") {
    const Code one{"k7mx", "ab3cd4ef5g"};

    same(spelled(one), std::string{"k7mx-ab3cd-4ef5g"});
    ought(heard(spelled(one)) == one);

    // Wielkość liter, odstępy i dodatkowe kreski w słowie nie mają znaczenia.
    ought(heard(" K7MX - AB3 CD-4EF\t5G ") == one);
    ought(heard("k7mx-ab3cd4ef5g") == one);

    const Code digits{"0815", "123450987654321"};

    same(spelled(digits), std::string{"0815-12345-09876-54321"});
    ought(heard(spelled(digits)) == digits);

    const Code letters{"abcd", "efghjkmnpqr"};

    same(spelled(letters), std::string{"abcd-efghj-kmnpq-r"});
    ought(heard(spelled(letters)) == letters);
}

TRIAL("Zaproszenie: kod nie z tego świata nie jest kodem") {
    ought(!heard(""));
    ought(!heard("k7mxab3cd4ef5g"));          // bez kreski
    ought(!heard("k7m-ab3cd-4ef5g"));         // etykieta za krótka
    ought(!heard("k7mxx-ab3cd-4ef5g"));       // etykieta za długa
    ought(!heard("k7mx-ab3cd-4ef5"));         // słowo za krótkie
    ought(!heard("k7mx-ab3cd-4ef5gh"));       // słowo za długie
    ought(!heard("k7mx-ab0cd-4ef5g"));        // zero myli się z o
    ought(!heard("k7mx-ab1cd-4ef5g"));        // jedynka myli się z l
    ought(!heard("k7mx-abicd-4ef5g"));
    ought(!heard("k7mx-ablcd-4ef5g"));
    ought(!heard("k7mx-abocd-4ef5g"));
    ought(!heard("abcd-012345678901234"));    // cyfrowe słowo przy literowej etykiecie
    ought(!heard("0815-1234567890abcde"));    // litery w słowie cyfrowym
    ought(!heard("ąbcd-ab3cd-4ef5g"));
}

TRIAL("Zaproszenie: nowe ma znak, swoją etykietę i zwykłe rodzaje") {
    std::vector<Invitation> others;

    for (int one = 0; one < 50; ++one)
        others.push_back(fresh(Proposal{"x", {"/x"}, usual_media(), {}, Alphabet::mixed}, others, at(5)));

    std::set<std::string> labels;
    std::set<std::string> ids;

    for (const Invitation& one : others) {
        labels.insert(one.code.label);
        ids.insert(one.id);

        same(one.id.size(), std::size_t{16});
        ought(within(one.id, "0123456789abcdef"));
    }

    same(labels.size(), std::size_t{50});
    same(ids.size(), std::size_t{50});

    Limits limits;

    limits.files = 3;

    const Invitation one = fresh(Proposal{"Dla Ani", {"/filmy/Heat"}, usual_media(), limits, Alphabet::letters}, others, at(77));

    same(one.name, std::string{"Dla Ani"});
    ought(one.scope == std::vector<stdfs::path>{"/filmy/Heat"});
    ought(one.media == usual_media());
    ought(one.made == at(77));
    ought(one.limits == limits);
    ought(one.alphabet == Alphabet::letters);
    same(one.code.word.size(), std::size_t{11});
    ought(!one.paused && !one.revoked && one.log.empty() && one.use == Use{});
}

// --- Stan, wpuszczenie, granice --------------------------------------------------------------------

TRIAL("Zaproszenie: stan z faktów, od najmocniejszego") {
    Limits limits;

    limits.until = at(500);
    limits.files = 2;
    limits.bytes = 100;

    Invitation one = plain(limits);

    ought(state(one, at(499)) == State::active);
    ought(state(one, at(500)) == State::expired);

    one.use.bytes = 100;

    ought(state(one, at(499)) == State::exhausted);
    ought(state(one, at(500)) == State::expired);

    one.use.bytes = 99;
    one.use.files = 2;

    ought(state(one, at(499)) == State::exhausted);

    one.use.files = 1;
    one.use.failures = 5;
    one.use.failed = at(400);

    ought(state(one, at(499)) == State::stalled);

    one.use.bytes = 100;

    ought(state(one, at(499)) == State::exhausted);

    one.paused = true;

    ought(state(one, at(499)) == State::paused);
    ought(state(one, at(600)) == State::paused);

    one.revoked = true;

    ought(state(one, at(499)) == State::revoked);

    // Bez granic czynne zawsze.
    ought(state(plain(), at(1'000'000'000)) == State::active);
}

TRIAL("Zaproszenie: pięć nieudanych prób w dziesięć minut wstrzymuje etykietę") {
    Invitation one = plain();

    for (int each = 0; each < 4; ++each) failed(one, at(1000 + each * 60));

    same(one.use.failures, std::uint32_t{4});
    ought(state(one, at(1200)) == State::active);

    failed(one, at(1300));

    ought(state(one, at(1300)) == State::stalled);
    ought(state(one, at(1899)) == State::stalled);
    ought(state(one, at(1900)) == State::active);
    ought(admitted(one, "ktoś", at(1500)) == Verdict::stalled);

    // Po spokojnych dziesięciu minutach licznik zaczyna od zera.
    Invitation calm = plain();

    for (int each = 0; each < 4; ++each) failed(calm, at(1000 + each));

    failed(calm, at(1003 + 599));

    same(calm.use.failures, std::uint32_t{5});

    Invitation later = plain();

    for (int each = 0; each < 4; ++each) failed(later, at(1000 + each));

    failed(later, at(1003 + 600));

    same(later.use.failures, std::uint32_t{1});
    ought(later.use.failed == at(1603));
}

TRIAL("Zaproszenie: granica osób liczy różne komputery") {
    Invitation one = plain();

    ought(admitted(one, "anna", at(0)) == Verdict::granted);

    charged(one, "anna", 1, 10);

    ought(admitted(one, "anna", at(0)) == Verdict::granted);
    ought(admitted(one, "bartek", at(0)) == Verdict::crowded);

    charged(one, "anna", 2, 5);

    same(one.use.persons.size(), std::size_t{1});
    same(one.use.files, std::uint64_t{3});
    same(one.use.bytes, std::uint64_t{15});

    one.limits.persons = 2;

    ought(admitted(one, "bartek", at(0)) == Verdict::granted);

    charged(one, "bartek", 0, 0);

    ought(admitted(one, "celina", at(0)) == Verdict::crowded);

    one.limits.persons.reset();

    ought(admitted(one, "celina", at(0)) == Verdict::granted);

    // Stan przed osobami: wyczerpane, wygasłe, wstrzymane i odwołane mówią swoje.
    Invitation used = plain();

    used.limits.files = 1;
    used.use.files = 1;

    ought(admitted(used, "anna", at(0)) == Verdict::exhausted);

    used.limits.until = at(0);

    ought(admitted(used, "anna", at(0)) == Verdict::expired);

    used.paused = true;

    ought(admitted(used, "anna", at(0)) == Verdict::paused);

    used.revoked = true;

    ought(admitted(used, "anna", at(0)) == Verdict::revoked);
}

TRIAL("Zaproszenie: zaczęty plik można dokończyć, choć zaproszenie się wyczerpało") {
    Invitation one = plain();

    one.limits.files = 1;
    one.limits.persons = 2;

    const stdfs::path heat = stdfs::path{"Heat (1995)"} / "Heat.mkv";
    const stdfs::path ran = stdfs::path{"Ran (1985)"} / "Ran.mkv";

    ought(!resumed(one, "anna", heat));

    started(one, "anna", heat);

    same(one.use.files, std::uint64_t{1});
    ought(one.use.persons == std::vector<std::string>{"anna"});
    ought(resumed(one, "anna", heat));
    ought(!resumed(one, "anna", ran));
    ought(!resumed(one, "bartek", heat));

    ought(admitted(one, "anna", at(0)) == Verdict::exhausted);
    ought(continued(one, "anna", at(0), nullptr) == Verdict::granted);
    ought(continued(one, "anna", at(0), &heat) == Verdict::granted);
    ought(continued(one, "anna", at(0), &ran) == Verdict::exhausted);
    ought(continued(one, "bartek", at(0), nullptr) == Verdict::exhausted);

    // Wstrzymanie i odwołanie nie mają wyjątków.
    one.paused = true;

    ought(continued(one, "anna", at(0), &heat) == Verdict::paused);

    one.revoked = true;

    ought(continued(one, "anna", at(0), &heat) == Verdict::revoked);

    // Czynne zaproszenie — jak zwykłe wpuszczenie.
    Invitation open = plain();

    ought(continued(open, "anna", at(0), &heat) == Verdict::granted);
    ought(continued(open, "bartek", at(0), nullptr) == Verdict::granted);
}

TRIAL("Zaproszenie: plik mieści się rodzajem i tym, co zostało z granic") {
    Invitation one = plain();

    ought(fits(one, "Heat.mkv", 1'000'000));
    ought(fits(one, "Heat.srt", 10));
    ought(!fits(one, "Heat.flac", 10));
    ought(!fits(one, "notatka.txt", 10));

    one.limits.files = 2;
    one.use.files = 1;

    ought(fits(one, "Heat.mkv", 1));

    one.use.files = 2;

    ought(!fits(one, "Heat.mkv", 1));

    Invitation bytes = plain();

    bytes.limits.bytes = 100;
    bytes.use.bytes = 60;

    ought(fits(bytes, "Heat.mkv", 40));
    ought(!fits(bytes, "Heat.mkv", 41));

    // Rozmiar ponad całą granicę i rozmiar na krawędzi zakresu nie przekręcają licznika.
    bytes.use.bytes = 0;

    ought(fits(bytes, "Heat.mkv", 100));
    ought(!fits(bytes, "Heat.mkv", 101));
    ought(!fits(bytes, "Heat.mkv", std::numeric_limits<std::uint64_t>::max()));

    bytes.use.bytes = 60;

    ought(!fits(bytes, "Heat.mkv", std::numeric_limits<std::uint64_t>::max() - 30));
}

TRIAL("Zaproszenie: dziennik trzyma pięćset ostatnich wpisów") {
    Invitation one = plain();

    for (int each = 0; each < 503; ++each) noted(one, at(each), "anna", "plik " + std::to_string(each));

    same(one.log.size(), std::size_t{500});
    same(one.log.front().what, std::string{"plik 3"});
    ought(one.log.front().when == at(3));
    same(one.log.back().what, std::string{"plik 502"});
    same(one.log.back().who, std::string{"anna"});
}

// --- Zapis -----------------------------------------------------------------------------------------

TRIAL("Zaproszenie: na dysk i z powrotem, słowa osobno i tylko dla właściciela") {
    const stdfs::path root = nooked("twa-zaproszenia");

    Limits limits;

    limits.until = at(9000);
    limits.files = 12;
    limits.bytes = 1'000'000'000'000;
    limits.persons = 3;
    limits.speed = 2'000'000;

    Invitation first = plain(limits);

#ifdef _WIN32
    first.scope = {L"C:\\Filmy\\Amélie", L"D:\\Seriale"};
#else
    first.scope = {stdfs::path{std::string{"/filmy/Am\xE9lie"}}, "/seriale"};
#endif
    first.media = {twa::shelf::Media::video, twa::shelf::Media::audio, twa::shelf::Media::book};
    first.use = Use{4, 4096, {"anna", "bartek"}, 2, at(8000), {Begun{"anna", "Heat (1995)/Heat.mkv"}}};
    first.paused = true;
    first.alphabet = Alphabet::mixed;
    first.code = Code{"k7mx", "ab3cd4ef5g"};
    first.log = {Note{at(8001), "anna", "Heat.mkv"}, Note{at(8002), "bartek", "Heat.srt"}};

    Invitation second = fresh(Proposal{"Bez granic",
                                    {"/muzyka"},
                                    {twa::shelf::Media::audio},
                                    Limits{std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt},
                                    Alphabet::digits},
                              {first}, at(7000));

    second.revoked = true;

    kept(root / "share", twa::codecs::json(), {first, second}).await();

    const std::vector<Invitation> back = recalled(root / "share", twa::codecs::json()).await();

    same(back.size(), std::size_t{2});
    ought(back.size() == 2 && back[0] == first && back[1] == second);

    // Słowo nie trafia do pliku zaproszeń.
    const std::string open = inside(root / "share" / "invitations.json");

    ought(open.find(first.code.word) == std::string::npos);
    ought(open.find(second.code.word) == std::string::npos);
    ought(open.find("\"k7mx\"") != std::string::npos);

#ifndef _WIN32
    const stdfs::perms rights = stdfs::status(root / "share" / "secrets.json").permissions();

    ought((rights & stdfs::perms::all) == (stdfs::perms::owner_read | stdfs::perms::owner_write));
#endif

    // Pusta lista to puste pliki, nie brak plików.
    kept(root / "share", twa::codecs::json(), {}).await();

    ought(recalled(root / "share", twa::codecs::json()).await().empty());
}

TRIAL("Zaproszenie: bez słowa wraca odwołane, zepsuty zapis to brak zaproszeń") {
    const stdfs::path root = nooked("twa-zaproszenia-zgubione");
    const stdfs::path folder = root / "share";

    ought(recalled(folder, twa::codecs::json()).await().empty());

    Invitation one = plain();

    kept(folder, twa::codecs::json(), {one}).await();

    // Zgubiony plik sekretów.
    stdfs::remove(folder / "secrets.json");

    std::vector<Invitation> back = recalled(folder, twa::codecs::json()).await();

    same(back.size(), std::size_t{1});
    ought(!back.empty() && back.front().revoked && back.front().code.word.empty() &&
          back.front().code.label == one.code.label);

    // Zepsuty plik sekretów.
    written(folder / "secrets.json", "{ zepsute");

    back = recalled(folder, twa::codecs::json()).await();

    ought(back.size() == 1 && back.front().revoked && back.front().code.word.empty());

    // Słowo nie w base64 i słowo innego zaproszenia.
    written(folder / "secrets.json", "{\"version\": 1, \"shielded\": false, \"words\": {\"" + one.id + "\": \"!!\"}}");

    back = recalled(folder, twa::codecs::json()).await();

    ought(back.size() == 1 && back.front().revoked);

    written(folder / "secrets.json", "{\"version\": 1, \"shielded\": false, \"words\": {\"inny\": \"YWJj\"}}");

    back = recalled(folder, twa::codecs::json()).await();

    ought(back.size() == 1 && back.front().revoked);

    // Dobre słowo wraca, a zaproszenie znów jest czynne.
    written(folder / "secrets.json", "{\"version\": 1, \"shielded\": false, \"words\": {\"" + one.id + "\": \"YWJj\"}}");

    back = recalled(folder, twa::codecs::json()).await();

    ought(back.size() == 1 && !back.front().revoked && back.front().code.word == "abc");

    // Wpis bez znaku, bez etykiety albo z nieznanym alfabetem wypada; reszta zostaje.
    written(folder / "invitations.json",
            "{\"version\": 1, \"invitations\": [{\"label\": \"aaaa\", \"alphabet\": \"mixed\"},"
            " {\"id\": \"b\", \"alphabet\": \"mixed\"}, {\"id\": \"c\", \"label\": \"cccc\", \"alphabet\": \"runy\"},"
            " {\"id\": \"" +
                one.id + "\", \"label\": \"dddd\", \"alphabet\": \"letters\", \"media\": \"video,klingon,book\"}]}");

    back = recalled(folder, twa::codecs::json()).await();

    same(back.size(), std::size_t{1});
    ought(back.size() == 1 && back.front().code.label == "dddd" && back.front().alphabet == Alphabet::letters &&
          back.front().media == std::vector<twa::shelf::Media>{twa::shelf::Media::video, twa::shelf::Media::book});

    // Inna wersja i zepsuty plik zaproszeń — nic.
    written(folder / "invitations.json",
            "{\"version\": 2, \"invitations\": [{\"id\": \"" + one.id + "\", \"label\": \"dddd\", \"alphabet\": \"mixed\"}]}");

    ought(recalled(folder, twa::codecs::json()).await().empty());

    written(folder / "invitations.json", "{ zepsute");

    ought(recalled(folder, twa::codecs::json()).await().empty());
}

TRIAL("Zaproszenie: zapis tam, gdzie leży plik, to odmowa") {
    const stdfs::path root = nooked("twa-zaproszenia-odmowa");

    written(root / "share", "plik, nie katalog");

    threw(kept(root / "share", twa::codecs::json(), {plain()}).await());
}

TRIAL("Zaproszenie: prośba w rozmowie tam i z powrotem, bez zakresu to nie prośba") {
    Limits limits;

    limits.until = at(9000);
    limits.persons.reset();
    limits.speed = 100;

    const Proposal one{"Dla Ani", {"/filmy/Heat", "/filmy/Ran"}, {twa::shelf::Media::video}, limits, Alphabet::digits};

    ought(proposed(described(one)) == one);

    const twa::codecs::Json json = twa::codecs::json();

    // Bez rodzajów — zwykłe, bez alfabetu — litery i cyfry, bez granic — jedna osoba.
    const std::optional<Proposal> plain_one = proposed(json.decoded(talcite::bytes("{\"scope\": [\"/filmy\"]}")));

    ought(plain_one.has_value());
    ought(plain_one && plain_one->media == usual_media() && plain_one->alphabet == Alphabet::mixed &&
          plain_one->limits == Limits{} && plain_one->name.empty());

    // Puste rodzaje to puste rodzaje — prośba o zaproszenie, które niczego nie odda, ale o to poproszono.
    const std::optional<Proposal> bare = proposed(json.decoded(talcite::bytes("{\"scope\": [\"/filmy\"], \"media\": \"\"}")));

    ought(bare && bare->media.empty());

    ought(!proposed(json.decoded(talcite::bytes("{\"name\": \"x\"}"))));
    ought(!proposed(json.decoded(talcite::bytes("{\"scope\": []}"))));
    ought(!proposed(json.decoded(talcite::bytes("{\"scope\": [\"/a\"], \"alphabet\": \"runy\"}"))));
    ought(!proposed(json.decoded(talcite::bytes("[\"/a\"]"))));

    // Stan po nazwie, do rozmowy z twa.
    same(named(State::active), std::string_view{"active"});
    same(named(State::stalled), std::string_view{"stalled"});
    same(named(State::exhausted), std::string_view{"exhausted"});
}

TRIAL("Zaproszenie: wpis dziennika spoza kształtu wypada, reszta zostaje") {
    const twa::codecs::Json json = twa::codecs::json();

    const std::optional<Invitation> one = understood(json.decoded(talcite::bytes(
        "{\"id\": \"a\", \"label\": \"abcd\", \"alphabet\": \"mixed\", \"log\": [[5, \"anna\"], [\"x\", \"anna\", \"a\"],"
        " [6, \"anna\", \"Heat.mkv\"], [7, \"anna\", \"b\", \"c\"], 8], \"use\": {\"failures\": 99999999999}}")));

    ought(one.has_value());
    ought(one && one->log == std::vector<Note>{Note{at(6), "anna", "Heat.mkv"}});
    ought(one && one->use.failures == 0xffffffffu);
}

TRIAL("Zaproszenie: port demona wraca z zapisu, a zapis spoza kształtu to brak portu") {
    const stdfs::path root = nooked("twa-zaproszenia-port");
    const twa::codecs::Json json = twa::codecs::json();

    ought(!recalled_port(root, json).await().has_value());

    kept_port(root, json, 41234).await();

    const std::optional<std::uint16_t> back = recalled_port(root, json).await();

    ought(back.has_value());

    if (back) same(*back, std::uint16_t{41234});

    for (const std::string_view bad : {R"({"version":1,"port":0})", R"({"version":1,"port":65536})",
                                       R"({"version":1,"port":-5})", R"({"version":2,"port":41234})",
                                       R"({"port":41234})", R"({"version":1,"port":"41234"})", R"({"version":1})",
                                       "nie json"}) {
        written(root / "port.json", std::string{bad});

        ought(!recalled_port(root, json).await().has_value());
    }

    written(root / "port.json", R"({"version":1,"port":65535})");

    ought(recalled_port(root, json).await() == std::optional<std::uint16_t>{65535});

    written(root / "port.json", R"({"version":1,"port":1})");

    ought(recalled_port(root, json).await() == std::optional<std::uint16_t>{1});
}
