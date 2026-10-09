#include "twa/fetch.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "twa/codecs.hpp"
#include "twa/daemon.hpp"
#include "twa/link.hpp"
#include "twa/invitation.hpp"
#include "twa/wire.hpp"

#include "giving.hpp"
#include "proving.hpp"
#include "stage.hpp"

// **Pobieranie z zaproszenia** (S1b, strona biorącego): zlecenie w demonie biorącego, które ściąga
// całe zaproszenie od demona udostępniającego — dwa demony na pętli zwrotnej, prawdziwe TCP, CPace
// i szyfry systemu. Do tego rdzeń bez sieci: adresy z okna, zapis z wznowieniem, stan z faktów.

namespace {

namespace stdfs = std::filesystem;

using namespace twa::share;
using namespace sharing;
using namespace std::chrono_literals;

using talcite::json::Object;
using talcite::json::Value;

std::string inside(const stdfs::path& where) {
    std::ifstream in{where, std::ios::binary};

    return {std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

std::uint64_t number_of(const std::optional<Value>& one, std::string_view name) {
    const Value* got = one ? talcite::json::member(*one, name) : nullptr;

    return got != nullptr && got->integer() != nullptr ? static_cast<std::uint64_t>(*got->integer()) : 0;
}

// Czy plik słów trzyma słowo zlecenia — pod jego znakiem, jakkolwiek zapisane (Base64, klucz konta).
bool word_kept(const stdfs::path& state, const std::string& id) {
    try {
        const Value all = twa::codecs::json().decoded(talcite::bytes(inside(state / "fetch-secrets.json")));
        const Value* words = talcite::json::member(all, "words");

        return words != nullptr && talcite::json::member(*words, id) != nullptr;
    } catch (const std::exception&) {
        return false;
    }
}

stdfs::path fetched_into(const stdfs::path& library, const std::string& id) {
    return library / ".twa" / "fetched" / id / "Heat (1995)";
}

Shared shared(std::uint64_t index, std::string shown, std::uint64_t size) {
    return Shared{index, stdfs::path{shown}, size, std::chrono::sys_seconds{std::chrono::seconds{1'700'000'000}},
                  shown.ends_with(".srt") ? twa::shelf::Media::subtitle : twa::shelf::Media::video};
}

}

// --- Rdzeń bez sieci ------------------------------------------------------------------------------

TRIAL("Pobieranie: adresy z okna — po przecinkach i odstępach, z portem, w jednej postaci") {
    const std::optional<std::vector<std::string>> made =
        reaches_of(" 203.0.113.7:50000, [2001:DB8::7]:4321;Moj-Komputer.lan:9000\n203.0.113.7:50000 ");

    ought(made.has_value());

    if (made) same(*made, (std::vector<std::string>{"203.0.113.7:50000", "[2001:db8::7]:4321", "moj-komputer.lan:9000"}));

    ought(reaches_of("").has_value() && reaches_of("")->empty());
    ought(reaches_of(" , ").has_value() && reaches_of(" , ")->empty());

    for (const std::string_view bad : {"203.0.113.7", "203.0.113.7:0", "203.0.113.7:65536", "203.0.113.7:12a",
                                       "2001:db8::7:4321", "[2001:db8::7]4321", "[2001:db8::7]", "[nie-adres]:80",
                                       "-zly.lan:80", "zly-.lan:80", "a..b:80", "pod_kreska:80", ":80", "host:"})
        ought(!reaches_of(bad).has_value());

    // Nazwa: najwyżej 63 znaki w części i 253 w całości.
    const std::string part63(63, 'a');

    ought(reaches_of(part63 + ".lan:80").has_value());
    ought(!reaches_of(part63 + "a.lan:80").has_value());

    const std::string longest = part63 + "." + part63 + "." + part63 + "." + std::string(61, 'b');

    same(longest.size(), std::size_t{253});
    ought(reaches_of(longest + ":80").has_value());
    ought(!reaches_of(longest + "b:80").has_value());

    std::string many;

    for (int each = 1; each <= 17; ++each) many += "10.0.0." + std::to_string(each) + ":80 ";

    ought(!reaches_of(many).has_value());
}

TRIAL("Pobieranie: stan z faktów, od najmocniejszego, i odmowy na stałe") {
    Fetch one = ordered(Code{"k7mx", "abcdefghjk"}, {}, nooked("twa-pobieranie-stan"), std::chrono::sys_seconds{});

    same(std::string{named(stage(one))}, std::string{"waiting"});

    one.paused = true;
    same(std::string{named(stage(one))}, std::string{"paused"});

    one.refusal = "denied";
    same(std::string{named(stage(one))}, std::string{"failed"});

    one.done = true;
    same(std::string{named(stage(one))}, std::string{"done"});

    one.cancelled = true;
    same(std::string{named(stage(one))}, std::string{"cancelled"});

    for (const std::string_view each : {"unknown", "revoked", "expired", "exhausted", "denied", "version", "bad"})
        ought(lasting(each));

    for (const std::string_view each : {"paused", "stalled", "crowded", "changed", "nowhere", ""}) ought(!lasting(each));
}

TRIAL("Pobieranie: las na nowo zachowuje to, co sprawdzone, tylko dla tego samego pliku") {
    Fetch one = ordered(Code{"k7mx", "abcdefghjk"}, {}, nooked("twa-pobieranie-las"), std::chrono::sys_seconds{});

    relisted(one, {shared(0, "Heat (1995)/Heat.mkv", 100), shared(1, "Heat (1995)/Heat.srt", 10)});

    ought(one.listed);
    one.files[0].verified = 60;
    one.files[1].verified = 10;

    same(fetched_bytes(one), std::uint64_t{70});
    same(wanted_bytes(one), std::uint64_t{110});

    relisted(one, {shared(0, "Heat (1995)/Heat.mkv", 100), shared(1, "Heat (1995)/Heat.srt", 12)});

    same(one.files[0].verified, std::uint64_t{60});
    same(one.files[1].verified, std::uint64_t{0});

    one.trouble = "paused";

    finished(one);

    ought(one.done && one.code.word.empty() && one.trouble.empty());
    same(fetching_in(one), one.library / ".twa" / "fetched" / one.id);
}

TRIAL("Pobieranie: zapis i z powrotem, słowo osobno, bez słowa — odmowa, znak komputera stały") {
    const stdfs::path root = nooked("twa-pobieranie-zapis");
    const twa::codecs::Json json = twa::codecs::json();

    const Fetches empty = recalled_fetches(root, json).await();

    ought(empty.all.empty());
    same(empty.person.size(), std::size_t{16});

    Fetches these{empty.person, {}};

    Fetch one = ordered(Code{"k7mx", "abcdefghjk"}, {"203.0.113.7:50000"}, root / "biblioteka", std::chrono::sys_seconds{std::chrono::seconds{1'700'000'000}});

    relisted(one, {shared(0, "Heat (1995)/Heat.mkv", 100)});
    one.files[0].verified = 42;
    one.trouble = "paused";

    Fetch two = ordered(Code{"p3qr", "mnpqrstuvw"}, {}, root / "biblioteka", std::chrono::sys_seconds{});

    finished(two);

    these.all = {one, two};

    kept_fetches(root, json, these).await();

    ought(inside(root / "fetches.json").find("abcdefghjk") == std::string::npos);
    ought(inside(root / "fetch-secrets.json").find(one.id) != std::string::npos);
    ought(inside(root / "fetch-secrets.json").find(two.id) == std::string::npos);

#ifndef _WIN32
    same(stdfs::status(root / "fetch-secrets.json").permissions() & stdfs::perms::all,
         stdfs::perms::owner_read | stdfs::perms::owner_write);
#endif

    const Fetches back = recalled_fetches(root, json).await();

    same(back.person, these.person);
    same(back.all.size(), std::size_t{2});

    if (back.all.size() == 2) {
        ought(back.all[0] == one);
        ought(back.all[1] == two);
    }

    // Bez pliku słów: niegotowe zlecenie nie ma jak dokończyć.
    stdfs::remove(root / "fetch-secrets.json");

    const Fetches lost = recalled_fetches(root, json).await();

    ought(lost.all.size() == 2 && lost.all[0].refusal == "forgotten" && lost.all[1].refusal.empty());

    // Plik słów spoza kształtu (słowa nie jako słownik): jakby słów nie było.
    kept_fetches(root, json, these).await();
    written(root / "fetch-secrets.json", R"({"version":1,"shielded":false,"words":["abcdefghjk"]})");

    const Fetches odd_words = recalled_fetches(root, json).await();

    ought(odd_words.all.size() == 2 && odd_words.all[0].refusal == "forgotten");

    // Wpis spoza kształtu wypada, reszta zostaje; zły znak komputera — nowy.
    written(root / "fetches.json",
            R"({"version":1,"person":"ZLY","fetches":[{"id":"x"},)" + text(json.encoded(described(one))) + "]}");

    const Fetches odd = recalled_fetches(root, json).await();

    same(odd.all.size(), std::size_t{1});
    ought(odd.person != "ZLY" && odd.person.size() == 16);
}

// Każda wada wpisu z osobna: bez znaku, bez etykiety, bez biblioteki, krzywy adres, inna liczba
// sprawdzonych niż plików, sprawdzone ponad rozmiar — wpis wypada w całości.
TRIAL("Pobieranie: wpis zapisu z jedną wadą wypada w całości") {
    Fetch one = ordered(Code{"k7mx", "abcdefghjk"}, {"203.0.113.7:50000"}, nooked("twa-pobieranie-wady"), std::chrono::sys_seconds{});

    relisted(one, {shared(0, "Heat (1995)/Heat.mkv", 100), shared(1, "Heat (1995)/Heat.srt", 10)});
    one.files[0].verified = 50;

    const Value good = described(one);

    ought(fetch_of(good) == std::optional<Fetch>{[&] {
              Fetch made = one;

              made.code.word.clear();

              return made;
          }()});

    const auto spoiled = [&good](auto how) {
        Value made = good;

        how(made);

        return fetch_of(made);
    };

    ought(!spoiled([](Value& v) { *talcite::json::member(v, "id") = Value{""}; }));
    ought(!spoiled([](Value& v) { *talcite::json::member(v, "label") = Value{""}; }));
    ought(!spoiled([](Value& v) { *talcite::json::member(v, "library") = Value{""}; }));
    ought(!spoiled([](Value& v) { *talcite::json::member(v, "reaches") = Value{talcite::json::Array{Value{"bez-portu"}}}; }));
    ought(!spoiled([](Value& v) {
        *talcite::json::member(*talcite::json::member(v, "files"), "verified") = Value{talcite::json::Array{Value{50}}};
    }));
    ought(!spoiled([](Value& v) {
        *talcite::json::member(*talcite::json::member(v, "files"), "verified") =
            Value{talcite::json::Array{Value{101}, Value{0}}};
    }));
    ought(spoiled([](Value& v) {
        *talcite::json::member(*talcite::json::member(v, "files"), "verified") =
            Value{talcite::json::Array{Value{100}, Value{10}}};
    }));
}

// --- Dwa demony -------------------------------------------------------------------------------------

TRIAL("Pobieranie: całe zaproszenie przychodzi co do bajtu, a słowo znika") {
    const Film film = filmed("twa-pobieranie-cale");

    written(film.folder / "Heat.en.srt", "");

    const Giving giving{film.root};
    const auto [invitation, code] = giving.invited(proposed_for(film));

    const stdfs::path library = nooked("twa-pobieranie-cale-u-biorcy") / "Filmy";
    const stdfs::path taker_root = nooked("twa-pobieranie-cale-biorca");

    std::string id;

    {
        const Taker taker{taker_root, std::nullopt};

        id = taker.fetched(code, giving.address().spelled(), library);

        ought(taker.reached(id, "done"));

        const std::optional<Value> done = taker.fetch(id);

        same(number_of(done, "fetched"), number_of(done, "wanted"));
        same(number_of(done, "wanted"), std::uint64_t{film.video.size() + film.subtitles.size()});
    }

    same(inside(fetched_into(library, id) / "Heat.mkv"), film.video);
    same(inside(fetched_into(library, id) / "Heat.srt"), film.subtitles);

    // Pusty plik z lasu też przychodzi — bez kawałków, ale na dysk.
    ought(stdfs::exists(fetched_into(library, id) / "Heat.en.srt"));
    ought(stdfs::exists(fetched_into(library, id) / "Heat.en.srt") && stdfs::file_size(fetched_into(library, id) / "Heat.en.srt") == 0);
    ought(!stdfs::exists(fetched_into(library, id) / "notatka.txt"));

    ought(!word_kept(taker_root / "stan", id));

    const std::optional<Invitation> after = giving.invitation(invitation);

    // Pusty plik nie idzie kawałkiem, więc granicy plików nie liczy — nic nie kosztuje.
    ought(after && after->use.files == 2 && after->use.persons.size() == 1);
}

TRIAL("Pobieranie: bez adresu — majak w tej sieci") {
    const Film film = filmed("twa-pobieranie-majak");
    const Giving giving{film.root, Arranged{0, std::uint16_t{0}, nullptr}};
    const auto [invitation, code] = giving.invited(proposed_for(film));

    const stdfs::path library = nooked("twa-pobieranie-majak-u-biorcy") / "Filmy";
    const Taker taker{nooked("twa-pobieranie-majak-biorca"), giving.beacon()};

    const std::string id = taker.fetched(code, "", library);

    ought(taker.reached(id, "done"));
    same(inside(fetched_into(library, id) / "Heat.srt"), film.subtitles);
}

TRIAL("Pobieranie: złe słowo to odmowa na stałe, a wznowienie próbuje znowu") {
    const Film film = filmed("twa-pobieranie-slowo");
    const Giving giving{film.root};
    const auto [invitation, code] = giving.invited(proposed_for(film));

    Code wrong = code;

    wrong.word = wrong.word == "2222222222" ? "3333333333" : "2222222222";

    const Taker taker{nooked("twa-pobieranie-slowo-biorca"), std::nullopt};
    const std::string id = taker.fetched(wrong, giving.address().spelled(), nooked("twa-pobieranie-slowo-u-biorcy"));

    ought(taker.reached(id, "failed"));
    same(text_of(talcite::json::member(*taker.fetch(id), "refusal")), std::string{"denied"});

    const Answer again = taker.asked("resume-fetch", Object{{"fetch", Value{id}}});
    const Value* back = again.ok ? talcite::json::member(*again.ok, "fetch") : nullptr;

    ought(back != nullptr && text_of(talcite::json::member(*back, "stage")) == "waiting");
    ought(taker.reached(id, "failed"));
}

TRIAL("Pobieranie: wstrzymane u udostępniającego to kłopot, a po wznowieniu przychodzi") {
    const Film film = filmed("twa-pobieranie-wstrzymane");
    const Giving giving{film.root};
    const auto [invitation, code] = giving.invited(proposed_for(film));

    same(giving.state("pause", invitation), std::string{"paused"});

    // Przerwa po kłopocie długa: bez prośby człowieka nowej próby nie będzie.
    const Taker taker{nooked("twa-pobieranie-wstrzymane-biorca"), std::nullopt, std::chrono::milliseconds{60'000}};
    const stdfs::path library = nooked("twa-pobieranie-wstrzymane-u-biorcy");
    const std::string id = taker.fetched(code, giving.address().spelled(), library);

    bool troubled = false;

    for (int each = 0; each < 200 && !troubled; ++each) {
        troubled = text_of(talcite::json::member(*taker.fetch(id), "trouble")) == "paused";

        std::this_thread::sleep_for(20ms);
    }

    ought(troubled);
    same(taker.stage(id), std::string{"waiting"});

    same(giving.state("resume", invitation), std::string{"active"});

    std::this_thread::sleep_for(500ms);

    same(taker.stage(id), std::string{"waiting"});

    ought(taker.asked("resume-fetch", Object{{"fetch", Value{id}}}).ok.has_value());
    ought(taker.reached(id, "done"));
    same(inside(fetched_into(library, id) / "Heat.mkv"), film.video);
}

// Przerwa w połowie: demon biorącego kończy się w trakcie, wstaje znowu i bierze tylko resztę.
TRIAL("Pobieranie: wznowienie po końcu demona od pierwszego niesprawdzonego bajtu") {
    const Film film = filmed("twa-pobieranie-wznowienie");
    const std::string big = ladder(24u << 20);

    written(film.folder / "Heat.mkv", big);

    const Giving giving{film.root};
    const auto [invitation, code] =
        giving.invited(proposed_for(film, Limits{std::nullopt, std::nullopt, std::nullopt, 1, 8u << 20}));

    const stdfs::path library = nooked("twa-pobieranie-wznowienie-u-biorcy");
    const stdfs::path taker_root = nooked("twa-pobieranie-wznowienie-biorca");

    std::string id;
    std::uint64_t before = 0;

    {
        const Taker taker{taker_root, std::nullopt};

        id = taker.fetched(code, giving.address().spelled(), library);

        for (int each = 0; each < 500 && before == 0; ++each) {
            before = number_of(taker.fetch(id), "fetched");

            std::this_thread::sleep_for(10ms);
        }
    }

    ought(before > 0 && before < big.size());

    {
        const Taker taker{taker_root, std::nullopt};

        ought(taker.reached(id, "done", 6));
    }

    same(inside(fetched_into(library, id) / "Heat.mkv"), big);

    // Udostępniający wysłał całość raz, plus najwyżej kawałek przerwany w locie.
    const std::optional<Invitation> after = giving.invitation(invitation);

    ought(after && after->use.bytes <= big.size() + film.subtitles.size() + widest_read);
}

// Plik ruszony po stronie biorącego między startami demona (tu: zniknął): od zera, bez dziury zer.
TRIAL("Pobieranie: plik usunięty u biorącego między startami przychodzi od zera") {
    const Film film = filmed("twa-pobieranie-ruszony");
    const std::string big = ladder(24u << 20);

    written(film.folder / "Heat.mkv", big);

    const Giving giving{film.root};
    const auto [invitation, code] =
        giving.invited(proposed_for(film, Limits{std::nullopt, std::nullopt, std::nullopt, 1, 8u << 20}));

    const stdfs::path library = nooked("twa-pobieranie-ruszony-u-biorcy");
    const stdfs::path taker_root = nooked("twa-pobieranie-ruszony-biorca");

    std::string id;

    {
        const Taker taker{taker_root, std::nullopt};

        id = taker.fetched(code, giving.address().spelled(), library);

        for (int each = 0; each < 500 && number_of(taker.fetch(id), "fetched") == 0; ++each) std::this_thread::sleep_for(10ms);
    }

    stdfs::remove(fetched_into(library, id) / "Heat.mkv");

    {
        const Taker taker{taker_root, std::nullopt};

        ought(taker.reached(id, "done", 6));
    }

    same(inside(fetched_into(library, id) / "Heat.mkv"), big);
}

// Plik zmieniony u źródła w trakcie — tu krótszy niż to, co już przyszło: nowa rozmowa od razu
// (przerwa po kłopocie jest długa, więc czekanie na nią by tu nie zdążyło), plik od zera, a na
// końcu nowa treść bez ogona starej.
TRIAL("Pobieranie: plik zmieniony u źródła przychodzi w nowej postaci") {
    const Film film = filmed("twa-pobieranie-zmiana");
    const std::string big = ladder(24u << 20);

    written(film.folder / "Heat.mkv", big);

    const Giving giving{film.root};
    const auto [invitation, code] =
        giving.invited(proposed_for(film, Limits{std::nullopt, std::nullopt, std::nullopt, 1, 8u << 20}));

    const stdfs::path library = nooked("twa-pobieranie-zmiana-u-biorcy");
    const Taker taker{nooked("twa-pobieranie-zmiana-biorca"), std::nullopt, std::chrono::milliseconds{60'000}};
    const std::string id = taker.fetched(code, giving.address().spelled(), library);

    for (int each = 0; each < 1000 && number_of(taker.fetch(id), "fetched") < (16u << 20); ++each)
        std::this_thread::sleep_for(10ms);

    const std::string changed = ladder(10u << 20) + "inna";

    written(film.folder / "Heat.mkv", changed);
    stdfs::last_write_time(film.folder / "Heat.mkv", stdfs::last_write_time(film.folder / "Heat.mkv") + 5s);

    ought(taker.reached(id, "done", 3));
    same(inside(fetched_into(library, id) / "Heat.mkv"), changed);
}

// Odwołane u udostępniającego w trakcie: odmowa na stałe od razu (bez czekania na przerwę po kłopocie),
// a kłopot sprzed niej znika — zlecenie mówi już tylko o odmowie.
TRIAL("Pobieranie: odwołane u udostępniającego to odmowa na stałe, bez dawnego kłopotu") {
    const Film film = filmed("twa-pobieranie-odwolane");

    written(film.folder / "Heat.mkv", ladder(16u << 20));

    const Giving giving{film.root};
    const auto [invitation, code] =
        giving.invited(proposed_for(film, Limits{std::nullopt, std::nullopt, std::nullopt, 1, 4u << 20}));

    same(giving.state("pause", invitation), std::string{"paused"});

    const Taker taker{nooked("twa-pobieranie-odwolane-biorca"), std::nullopt, std::chrono::milliseconds{60'000}};
    const std::string id = taker.fetched(code, giving.address().spelled(), nooked("twa-pobieranie-odwolane-u-biorcy"));

    for (int each = 0; each < 200 && text_of(talcite::json::member(*taker.fetch(id), "trouble")) != "paused"; ++each)
        std::this_thread::sleep_for(20ms);

    same(text_of(talcite::json::member(*taker.fetch(id), "trouble")), std::string{"paused"});

    // Wznowione i odwołane w trakcie kawałka.
    same(giving.state("resume", invitation), std::string{"active"});
    ought(taker.asked("resume-fetch", Object{{"fetch", Value{id}}}).ok.has_value());

    for (int each = 0; each < 500 && number_of(taker.fetch(id), "fetched") == 0; ++each) std::this_thread::sleep_for(10ms);

    same(giving.state("revoke", invitation), std::string{"revoked"});

    ought(taker.reached(id, "failed", 1));
    same(text_of(talcite::json::member(*taker.fetch(id), "refusal")), std::string{"revoked"});
    same(text_of(talcite::json::member(*taker.fetch(id), "trouble")), std::string{});
}

// Plik, który zmienia się bez końca: po trzech nowych rozmowach kłopot, nie pętla.
TRIAL("Pobieranie: plik zmieniany bez przerwy to w końcu kłopot") {
    const Film film = filmed("twa-pobieranie-bez-konca");

    written(film.folder / "Heat.mkv", ladder(8u << 20));

    const Giving giving{film.root};
    const auto [invitation, code] =
        giving.invited(proposed_for(film, Limits{std::nullopt, std::nullopt, std::nullopt, 1, 4u << 20}));

    std::atomic<bool> going{true};

    // Dwie treści na zmianę, policzone z góry — pisanie ma być szybsze niż kawałek, także pod ASan.
    const std::string odd = ladder((8u << 20) + 1);
    const std::string even = ladder((8u << 20) + 2);

    std::thread changer{[&going, &film, &odd, &even] {
        for (int round = 1; going.load(); ++round) {
            written(film.folder / "Heat.mkv", round % 2 == 0 ? even : odd);
            stdfs::last_write_time(film.folder / "Heat.mkv", stdfs::file_time_type::clock::now() + std::chrono::seconds{round});

            std::this_thread::sleep_for(150ms);
        }
    }};

    const Taker taker{nooked("twa-pobieranie-bez-konca-biorca"), std::nullopt, std::chrono::milliseconds{60'000}};
    const std::string id = taker.fetched(code, giving.address().spelled(), nooked("twa-pobieranie-bez-konca-u-biorcy"));

    bool troubled = false;

    for (int each = 0; each < 3000 && !troubled; ++each) {
        troubled = text_of(talcite::json::member(*taker.fetch(id), "trouble")) == "changed";

        std::this_thread::sleep_for(20ms);
    }

    going = false;
    changer.join();

    ought(troubled);
    same(taker.stage(id), std::string{"waiting"});
}

TRIAL("Pobieranie: wstrzymanie, odwołanie i zapomnienie") {
    const Film film = filmed("twa-pobieranie-odwolanie");

    written(film.folder / "Heat.mkv", ladder(16u << 20));

    const Giving giving{film.root};
    const auto [invitation, code] =
        giving.invited(proposed_for(film, Limits{std::nullopt, std::nullopt, std::nullopt, 1, 4u << 20}));

    const stdfs::path library = nooked("twa-pobieranie-odwolanie-u-biorcy");
    const stdfs::path taker_root = nooked("twa-pobieranie-odwolanie-biorca");
    const Taker taker{taker_root, std::nullopt};
    const std::string id = taker.fetched(code, giving.address().spelled(), library);

    for (int each = 0; each < 500 && number_of(taker.fetch(id), "fetched") == 0; ++each) std::this_thread::sleep_for(10ms);

    const Answer paused = taker.asked("pause-fetch", Object{{"fetch", Value{id}}});

    ought(paused.ok.has_value());
    same(taker.stage(id), std::string{"paused"});

    bool idle = false;

    for (int each = 0; each < 200 && !idle; ++each) {
        const std::optional<Value> now = taker.fetch(id);
        const Value* running = now ? talcite::json::member(*now, "running") : nullptr;

        idle = running != nullptr && running->boolean() != nullptr && !*running->boolean();

        std::this_thread::sleep_for(10ms);
    }

    ought(idle);

    const std::uint64_t held = number_of(taker.fetch(id), "fetched");

    std::this_thread::sleep_for(600ms);

    ought(number_of(taker.fetch(id), "fetched") <= held + widest_read);

    const Answer cancelled = taker.asked("cancel-fetch", Object{{"fetch", Value{id}}});

    ought(cancelled.ok.has_value());
    same(taker.stage(id), std::string{"cancelled"});
    same(taker.asked("resume-fetch", Object{{"fetch", Value{id}}}).error, std::string{"cancelled"});

    std::this_thread::sleep_for(100ms);

    ought(!word_kept(taker_root / "stan", id));
    ought(stdfs::exists(library / ".twa" / "fetched" / id));

    const Answer forgotten = taker.asked("forget-fetch", Object{{"fetch", Value{id}}});

    ought(forgotten.ok.has_value());
    same(taker.stage(id), std::string{"brak"});

    for (int each = 0; each < 200 && stdfs::exists(library / ".twa" / "fetched" / id); ++each) std::this_thread::sleep_for(10ms);

    ought(!stdfs::exists(library / ".twa" / "fetched" / id));
    same(taker.asked("pause-fetch", Object{{"fetch", Value{id}}}).error, std::string{"unknown"});
}

// Postęp idzie zdarzeniami w trakcie, nie tylko na końcu.
TRIAL("Pobieranie: postęp płynie zdarzeniami w trakcie") {
    const Film film = filmed("twa-pobieranie-postep");

    written(film.folder / "Heat.mkv", ladder(32u << 20));

    const Giving giving{film.root};
    const auto [invitation, code] =
        giving.invited(proposed_for(film, Limits{std::nullopt, std::nullopt, std::nullopt, 1, 16u << 20}));

    const Taker taker{nooked("twa-pobieranie-postep-biorca"), std::nullopt};
    const std::string id = taker.fetched(code, giving.address().spelled(), nooked("twa-pobieranie-postep-u-biorcy"));

    std::vector<std::uint64_t> seen;

    for (int each = 0; each < 100 && seen.size() < 3; ++each) {
        const Value one = taker.link().told().timeout(patience).await();

        if (text_of(talcite::json::member(one, "event")) != "fetches") continue;

        const Value* list = talcite::json::member(one, "fetches");

        if (list == nullptr || list->array() == nullptr || list->array()->empty()) continue;

        const std::uint64_t now = number_of(list->array()->front(), "fetched");

        if (now > 0 && now < (32u << 20) && (seen.empty() || now > seen.back())) seen.push_back(now);
    }

    ought(seen.size() >= 2);
}

// Zlecenie, które straciło słowo (plik słów zgubiony), nie da się wznowić — odmowa mówi dlaczego.
TRIAL("Pobieranie: bez słowa wznowienie to odmowa") {
    const stdfs::path root = nooked("twa-pobieranie-bez-slowa");
    const twa::codecs::Json json = twa::codecs::json();

    Fetches these = recalled_fetches(root / "stan", json).await();

    these.all.push_back(ordered(Code{"k7mx", "abcdefghjk"}, {"203.0.113.7:50000"}, root / "biblioteka", std::chrono::sys_seconds{}));
    these.all.back().paused = true;

    kept_fetches(root / "stan", json, these).await();
    stdfs::remove(root / "stan" / "fetch-secrets.json");

    const Taker taker{root, std::nullopt};
    const std::string id = these.all.back().id;

    same(taker.stage(id), std::string{"failed"});
    same(taker.asked("resume-fetch", Object{{"fetch", Value{id}}}).error, std::string{"forgotten"});
}

// Demon z czekającym zleceniem nie kończy po ciszy; odwołane zlecenie już go nie trzyma.
TRIAL("Pobieranie: czekające zlecenie trzyma demona przy życiu") {
    const stdfs::path root = nooked("twa-pobieranie-zycie");
    const Place place{root / "stan", root / "ulotny", std::nullopt};

    Taking how{agreed(), ciphers()};

    auto ended = std::async(std::launch::async, [place, how] {
        return served(place, twa::codecs::json(), Pace{300ms, 20ms, 60'000ms}, std::nullopt, how);
    });

    std::optional<Link> link;

    for (int each = 0; each < 200 && !link; ++each) {
        link = Link::reached(place.runtime, twa::codecs::json()).await();

        if (!link) std::this_thread::sleep_for(20ms);
    }

    ought(link.has_value());

    if (!link) return;

    const Answer made = link->asked("fetch", Object{{"code", Value{"k7mx-23456-789ab"}},
                                                    {"reaches", Value{"127.0.0.1:9"}},
                                                    {"library", Value{talcite::fs::stored(root / "biblioteka")}}})
                            .timeout(patience)
                            .await();
    const Value* fetch = made.ok ? talcite::json::member(*made.ok, "fetch") : nullptr;

    ought(fetch != nullptr);

    if (fetch == nullptr) return;

    const std::string id = text_of(talcite::json::member(*fetch, "id"));

    link->close();

    ought(ended.wait_for(1500ms) == std::future_status::timeout);

    link = Link::reached(place.runtime, twa::codecs::json()).await();

    ought(link && link->asked("cancel-fetch", Object{{"fetch", Value{id}}}).timeout(patience).await().ok.has_value());

    if (link) link->close();

    ought(ended.wait_for(patience) == std::future_status::ready);
}

TRIAL("Pobieranie: zlecenie spoza kształtu to odmowa, a demon bez pobierania go nie zna") {
    const Taker taker{nooked("twa-pobieranie-ksztalt-biorca"), std::nullopt};
    const stdfs::path library = nooked("twa-pobieranie-ksztalt-u-biorcy");

    same(taker.fetched(Code{"k7mx", "x"}, "", library), std::string{"odmowa: bad"});
    same(taker.fetched(Code{"k7mx", "23456789ab"}, "203.0.113.7", library), std::string{"odmowa: bad"});
    same(taker.fetched(Code{"k7mx", "23456789ab"}, "", stdfs::path{"wzgledna"}), std::string{"odmowa: bad"});
    same(taker.asked("fetch-nonsense").error, std::string{"unknown-ask"});

    const Film film = filmed("twa-pobieranie-ksztalt");
    const Giving giving{film.root};

    same(giving.asked("fetches").error, std::string{"not-taking"});
}
