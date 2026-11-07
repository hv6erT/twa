#include "twa/fetch.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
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

// Fetching from an invitation, on the taking side: a fetch in the taker's daemon that downloads the
// whole invitation from the sharer's daemon, with two daemons on the loopback, real TCP, CPace and
// the system's ciphers. Besides that, the core without the network: addresses from the dialog, the
// record with resumption, and the stage derived from facts.

namespace {

namespace stdfs = std::filesystem;

using namespace twa::share;
using namespace sharing;
using namespace std::chrono_literals;

using talcite::json::Object;
using talcite::json::Value;

// The whole contents of a file.
std::string inside(const stdfs::path& where) {
    std::ifstream in{where, std::ios::binary};

    return {std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

// Whether the file holds exactly `expected`, read in pieces of a megabyte. A file of tens of
// megabytes read whole into a string grows it by doubling, and the 32-bit process of
// AddressSanitizer on Windows finds no free run of addresses that long.
bool holds(const stdfs::path& where, std::string_view expected) {
    std::ifstream in{where, std::ios::binary};
    std::string piece(std::size_t{1} << 20, '\0');
    std::size_t at = 0;

    while (in) {
        in.read(piece.data(), static_cast<std::streamsize>(piece.size()));

        const auto got = static_cast<std::size_t>(in.gcount());

        if (got > expected.size() - at || std::string_view{piece}.substr(0, got) != expected.substr(at, got)) return false;

        at += got;
    }

    return at == expected.size();
}

// The unsigned number in the named field of an object, or 0.
std::uint64_t number_of(const std::optional<Value>& one, std::string_view name) {
    const Value* got = one ? talcite::json::member(*one, name) : nullptr;

    return got != nullptr && got->integer() != nullptr ? static_cast<std::uint64_t>(*got->integer()) : 0;
}

// Whether the words file holds the fetch's word under its id, however it is stored (Base64, the
// account key).
bool word_kept(const stdfs::path& state, const std::string& id) {
    try {
        const Value all = twa::codecs::json().decoded(talcite::bytes(inside(state / "fetch-secrets.json")));
        const Value* words = talcite::json::member(all, "words");

        return words != nullptr && talcite::json::member(*words, id) != nullptr;
    } catch (const std::exception&) {
        return false;
    }
}

// The daemon answers before it saves, and saving goes through the pool: the word leaves the secrets
// file a while after the answer. Waits for that up to five seconds, so a loaded machine still
// passes.
bool word_dropped(const stdfs::path& state, const std::string& id) {
    for (int each = 0; each < 500; ++each) {
        if (stdfs::exists(state / "fetch-secrets.json") && !word_kept(state, id)) return true;

        std::this_thread::sleep_for(10ms);
    }

    return false;
}

// Where the fetch puts the test film inside the library.
stdfs::path fetched_into(const stdfs::path& library, const std::string& id) {
    return library / ".twa" / "fetched" / id / "Heat (1995)";
}

// A forest entry with a fixed date; a .srt name is subtitles, anything else video.
Shared shared(std::uint64_t index, std::string shown, std::uint64_t size) {
    return Shared{index, stdfs::path{shown}, size, std::chrono::sys_seconds{std::chrono::seconds{1'700'000'000}},
                  shown.ends_with(".srt") ? twa::shelf::Media::subtitle : twa::shelf::Media::video};
}

}

// --- The core without the network -----------------------------------------------------------------

TRIAL("Downloads: addresses from the dialog, split by commas and spaces, with a port, in one form") {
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

    // A name: at most 63 characters in a label and 253 in all.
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

TRIAL("Downloads: the stage from facts, strongest first, and lasting refusals") {
    Fetch one = ordered(Key{"k7mx", "abcdefghjk"}, {}, nooked("twa-pobieranie-stan"), std::chrono::sys_seconds{});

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

TRIAL("Downloads: a new forest keeps what was verified for the same file, whatever its number") {
    Fetch one = ordered(Key{"k7mx", "abcdefghjk"}, {}, nooked("twa-pobieranie-las"), std::chrono::sys_seconds{});

    relisted(one, {shared(0, "Heat (1995)/Heat.mkv", 100), shared(1, "Heat (1995)/Heat.srt", 10)});

    ought(one.listed);
    one.files[0].verified = 60;
    one.files[1].verified = 10;

    same(fetched_bytes(one), std::uint64_t{70});
    same(wanted_bytes(one), std::uint64_t{110});

    relisted(one, {shared(0, "Heat (1995)/Heat.mkv", 100), shared(1, "Heat (1995)/Heat.srt", 12)});

    same(one.files[0].verified, std::uint64_t{60});
    same(one.files[1].verified, std::uint64_t{0});

    // A file added in front at the sharer's shifts the numbers of the others, which keep their
    // bytes: the number is only a place in the list.
    one.files[1].verified = 12;

    relisted(one, {shared(0, "Heat (1995)/extras.txt", 5), shared(1, "Heat (1995)/Heat.mkv", 100),
                   shared(2, "Heat (1995)/Heat.srt", 12)});

    same(one.files.size(), std::size_t{3});
    same(one.files[0].verified, std::uint64_t{0});
    same(one.files[1].verified, std::uint64_t{60});
    same(one.files[1].shared.index, std::uint64_t{1});
    same(one.files[2].verified, std::uint64_t{12});

    one.trouble = "paused";

    finished(one);

    ought(one.done && one.key.word.empty() && one.trouble.empty());
    same(fetching_in(one), one.library / ".twa" / "fetched" / one.id);
}

TRIAL("Downloads: record and back, the word apart, no word means a refusal, the computer mark stays") {
    const stdfs::path root = nooked("twa-pobieranie-zapis");
    const twa::codecs::Json json = twa::codecs::json();

    const Fetches empty = recalled_fetches(root, json).get();

    ought(empty.all.empty());
    same(empty.person.size(), std::size_t{16});

    Fetches these{empty.person, {}};

    Fetch one = ordered(Key{"k7mx", "abcdefghjk"}, {"203.0.113.7:50000"}, root / "biblioteka", std::chrono::sys_seconds{std::chrono::seconds{1'700'000'000}});

    relisted(one, {shared(0, "Heat (1995)/Heat.mkv", 100)});
    one.files[0].verified = 42;
    one.trouble = "paused";

    Fetch two = ordered(Key{"p3qr", "mnpqrstuvw"}, {}, root / "biblioteka", std::chrono::sys_seconds{});

    finished(two);

    these.all = {one, two};

    kept_fetches(root, json, these).get();

    ought(inside(root / "fetches.json").find("abcdefghjk") == std::string::npos);
    ought(inside(root / "fetch-secrets.json").find(one.id) != std::string::npos);
    ought(inside(root / "fetch-secrets.json").find(two.id) == std::string::npos);

#ifndef _WIN32
    same(stdfs::status(root / "fetch-secrets.json").permissions() & stdfs::perms::all,
         stdfs::perms::owner_read | stdfs::perms::owner_write);
#endif

    const Fetches back = recalled_fetches(root, json).get();

    same(back.person, these.person);
    same(back.all.size(), std::size_t{2});

    if (back.all.size() == 2) {
        ought(back.all[0] == one);
        ought(back.all[1] == two);
    }

    // Without the words file an unfinished fetch has no way to complete.
    stdfs::remove(root / "fetch-secrets.json");

    const Fetches lost = recalled_fetches(root, json).get();

    ought(lost.all.size() == 2 && lost.all[0].refusal == "forgotten" && lost.all[1].refusal.empty());

    // A malformed words file (words not as an object) counts as no words at all.
    kept_fetches(root, json, these).get();
    written(root / "fetch-secrets.json", R"({"version":1,"shielded":false,"words":["abcdefghjk"]})");

    const Fetches odd_words = recalled_fetches(root, json).get();

    ought(odd_words.all.size() == 2 && odd_words.all[0].refusal == "forgotten");

    // A malformed entry drops out and the rest stays; a bad computer mark is replaced by a new one.
    written(root / "fetches.json",
            R"({"version":1,"person":"ZLY","fetches":[{"id":"x"},)" + text(json.encoded(described(one))) + "]}");

    const Fetches odd = recalled_fetches(root, json).get();

    same(odd.all.size(), std::size_t{1});
    ought(odd.person != "ZLY" && odd.person.size() == 16);
}

// Each flaw of an entry on its own: no id, no label, no library, a malformed address, a count of
// verified sizes different from the count of files, more verified than the size; the entry drops
// out entirely.
TRIAL("Downloads: a record entry with a single flaw drops out entirely") {
    Fetch one = ordered(Key{"k7mx", "abcdefghjk"}, {"203.0.113.7:50000"}, nooked("twa-pobieranie-wady"), std::chrono::sys_seconds{});

    relisted(one, {shared(0, "Heat (1995)/Heat.mkv", 100), shared(1, "Heat (1995)/Heat.srt", 10)});
    one.files[0].verified = 50;

    const Value good = described(one);

    ought(fetch_of(good) == std::optional<Fetch>{[&] {
              Fetch made = one;

              made.key.word.clear();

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

// What the talk shows of an order: no forest, but what the screen says of it, read back the same.
TRIAL("Downloads: a glance without the forest, with bytes, whole files and the names at the top") {
    Fetch one = ordered(Key{"k7mx", "abcdefghjk"}, {"203.0.113.7:50000"}, nooked("twa-pobieranie-rzut"), std::chrono::sys_seconds{});

    relisted(one, {shared(0, "Heat (1995)/Heat.mkv", 100), shared(1, "Heat (1995)/Heat.srt", 10), shared(2, "Ronin (1998).mkv", 30)});
    one.files[0].verified = 50;
    one.files[1].verified = 10;

    const Glance seen = glance(one, true);

    same(seen.fetched, std::uint64_t{60});
    same(seen.wanted, std::uint64_t{140});
    same(seen.files, std::size_t{3});
    same(seen.got, std::size_t{1});
    same(seen.top, std::string{"Heat (1995)"});
    same(seen.tops, std::size_t{2});
    ought(seen.running);
    ought(seen.fetch.files.empty() && seen.fetch.key.word.empty() && seen.fetch.key.label == "k7mx");

    const Value told = described(seen);

    ought(talcite::json::member(told, "files") == nullptr && talcite::json::member(told, "only") == nullptr);
    same(text_of(talcite::json::member(told, "stage")), std::string{"waiting"});
    ought(glance_of(told) == std::optional<Glance>{seen});

    // A glance is no record: without its forest it does not pass for one.
    ought(!fetch_of(told));
}

// A sharer gone for good: after `Pace::forsaken` without an answer the fetch ends with the lasting
// refusal "unreachable" instead of trying every few minutes forever.
TRIAL("Downloads: a sharer silent for `Pace::forsaken` makes the fetch unreachable") {
    const stdfs::path root = nooked("twa-pobieranie-porzucone");
    const Taker taker{root / "biorca", std::nullopt, 300ms, 0ms};
    const std::string id = taker.fetched(Key{"k7mx", "abcdefghjk"}, talcite::net::Address::loopback(talcite::net::Family::four, 9).spelled(),
                                         nooked("twa-pobieranie-porzucone-biblioteka"));

    ought(taker.reached(id, "failed"));
    same(text_of(talcite::json::member(*taker.fetch(id), "refusal")), std::string{"unreachable"});
}

// --- Two daemons ------------------------------------------------------------------------------------

TRIAL("Downloads: the whole invitation arrives byte for byte, and the word goes away") {
    const Film film = filmed("twa-pobieranie-cale");

    written(film.folder / "Heat.en.srt", "");

    const Giving giving{film.root};
    const auto [invitation, key] = giving.invited(proposed_for(film));

    const stdfs::path library = nooked("twa-pobieranie-cale-u-biorcy") / "Filmy";
    const stdfs::path taker_root = nooked("twa-pobieranie-cale-biorca");

    std::string id;

    {
        const Taker taker{taker_root, std::nullopt};

        id = taker.fetched(key, giving.address().spelled(), library);

        ought(taker.reached(id, "done"));

        const std::optional<Value> done = taker.fetch(id);

        same(number_of(done, "fetched"), number_of(done, "wanted"));
        same(number_of(done, "wanted"), std::uint64_t{film.video.size() + film.subtitles.size()});
    }

    same(inside(fetched_into(library, id) / "Heat.mkv"), film.video);
    same(inside(fetched_into(library, id) / "Heat.srt"), film.subtitles);

    // An empty file of the forest arrives too: without pieces, but onto the disk.
    ought(stdfs::exists(fetched_into(library, id) / "Heat.en.srt"));
    ought(stdfs::exists(fetched_into(library, id) / "Heat.en.srt") && stdfs::file_size(fetched_into(library, id) / "Heat.en.srt") == 0);
    ought(!stdfs::exists(fetched_into(library, id) / "notatka.txt"));

    ought(word_dropped(taker_root / "stan", id));

    const std::optional<Invitation> after = giving.invitation(invitation);

    // An empty file is only asked about, whether it is still empty, so it does not count against the
    // file limit; it costs nothing.
    ought(after && after->use.files == 2 && after->use.persons.size() == 1);
}

TRIAL("Downloads: without an address, the beacon in this network") {
    const Film film = filmed("twa-pobieranie-majak");
    const Giving giving{film.root, Arranged{0, std::uint16_t{0}, nullptr}};
    const auto [invitation, key] = giving.invited(proposed_for(film));

    const stdfs::path library = nooked("twa-pobieranie-majak-u-biorcy") / "Filmy";
    const Taker taker{nooked("twa-pobieranie-majak-biorca"), giving.beacon()};

    const std::string id = taker.fetched(key, "", library);

    ought(taker.reached(id, "done"));
    same(inside(fetched_into(library, id) / "Heat.srt"), film.subtitles);
}

TRIAL("Downloads: a wrong word is a lasting refusal, and resuming tries again") {
    const Film film = filmed("twa-pobieranie-slowo");
    const Giving giving{film.root};
    const auto [invitation, key] = giving.invited(proposed_for(film));

    Key wrong = key;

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

TRIAL("Downloads: paused at the sharer's is a trouble, and after resuming it arrives") {
    const Film film = filmed("twa-pobieranie-wstrzymane");
    const Giving giving{film.root};
    const auto [invitation, key] = giving.invited(proposed_for(film));

    same(giving.state("pause", invitation), std::string{"paused"});

    // A long pause after a trouble: without the user asking there will be no new attempt.
    const Taker taker{nooked("twa-pobieranie-wstrzymane-biorca"), std::nullopt, std::chrono::milliseconds{60'000}};
    const stdfs::path library = nooked("twa-pobieranie-wstrzymane-u-biorcy");
    const std::string id = taker.fetched(key, giving.address().spelled(), library);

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

// An interruption halfway: the taker's daemon ends in the middle, starts again and takes only the
// rest.
TRIAL("Downloads: resuming after the daemon's end from the first unverified byte") {
    const Film film = filmed("twa-pobieranie-wznowienie");
    const std::string big = ladder(24u << 20);

    written(film.folder / "Heat.mkv", big);

    const Giving giving{film.root};
    const auto [invitation, key] =
        giving.invited(proposed_for(film, Limits{std::nullopt, std::nullopt, std::nullopt, 1, 8u << 20}));

    const stdfs::path library = nooked("twa-pobieranie-wznowienie-u-biorcy");
    const stdfs::path taker_root = nooked("twa-pobieranie-wznowienie-biorca");

    std::string id;
    std::uint64_t before = 0;

    {
        const Taker taker{taker_root, std::nullopt};

        id = taker.fetched(key, giving.address().spelled(), library);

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

    ought(holds(fetched_into(library, id) / "Heat.mkv", big));
    ought(!holds(fetched_into(library, id) / "Heat.mkv", std::string_view{big}.substr(0, big.size() - 1)));
    ought(!holds(fetched_into(library, id) / "Heat.mkv", std::string_view{big}.substr(1)));

    // The sharer sent the whole once, plus at most one piece interrupted in flight.
    const std::optional<Invitation> after = giving.invitation(invitation);

    ought(after && after->use.bytes <= big.size() + film.subtitles.size() + widest_read);
}

// A file touched on the taker's side between daemon starts (here: it disappeared) comes again
// from zero, without a hole of zeros.
TRIAL("Downloads: a file deleted at the taker's between starts arrives from zero") {
    const Film film = filmed("twa-pobieranie-ruszony");
    const std::string big = ladder(24u << 20);

    written(film.folder / "Heat.mkv", big);

    const Giving giving{film.root};
    const auto [invitation, key] =
        giving.invited(proposed_for(film, Limits{std::nullopt, std::nullopt, std::nullopt, 1, 8u << 20}));

    const stdfs::path library = nooked("twa-pobieranie-ruszony-u-biorcy");
    const stdfs::path taker_root = nooked("twa-pobieranie-ruszony-biorca");

    std::string id;

    {
        const Taker taker{taker_root, std::nullopt};

        id = taker.fetched(key, giving.address().spelled(), library);

        for (int each = 0; each < 500 && number_of(taker.fetch(id), "fetched") == 0; ++each) std::this_thread::sleep_for(10ms);
    }

    stdfs::remove(fetched_into(library, id) / "Heat.mkv");

    {
        const Taker taker{taker_root, std::nullopt};

        ought(taker.reached(id, "done", 6));
    }

    ought(holds(fetched_into(library, id) / "Heat.mkv", big));
}

// A file changed at the source in the middle, here to something shorter than what has already
// arrived: a new conversation at once (the pause after a trouble is long, so waiting for it would
// not finish in time here), the file from zero, and in the end the new contents without the tail
// of the old.
TRIAL("Downloads: a file changed at the source arrives in its new form") {
    const Film film = filmed("twa-pobieranie-zmiana");
    const std::string big = ladder(24u << 20);

    written(film.folder / "Heat.mkv", big);

    const Giving giving{film.root};
    const auto [invitation, key] =
        giving.invited(proposed_for(film, Limits{std::nullopt, std::nullopt, std::nullopt, 1, 8u << 20}));

    const stdfs::path library = nooked("twa-pobieranie-zmiana-u-biorcy");
    const Taker taker{nooked("twa-pobieranie-zmiana-biorca"), std::nullopt, std::chrono::milliseconds{60'000}};
    const std::string id = taker.fetched(key, giving.address().spelled(), library);

    for (int each = 0; each < 1000 && number_of(taker.fetch(id), "fetched") < (16u << 20); ++each)
        std::this_thread::sleep_for(10ms);

    const std::string changed = ladder(10u << 20) + "inna";

    written(film.folder / "Heat.mkv", changed);
    stdfs::last_write_time(film.folder / "Heat.mkv", stdfs::last_write_time(film.folder / "Heat.mkv") + 5s);

    ought(taker.reached(id, "done", 3));
    ought(holds(fetched_into(library, id) / "Heat.mkv", changed));
}

// Revoked at the sharer's in the middle: a lasting refusal at once (without waiting for the pause
// after a trouble), and the trouble from before it goes away; the fetch speaks only of the refusal.
TRIAL("Downloads: revoked at the sharer's is a lasting refusal, without the earlier trouble") {
    const Film film = filmed("twa-pobieranie-odwolane");

    written(film.folder / "Heat.mkv", ladder(16u << 20));

    const Giving giving{film.root};
    const auto [invitation, key] =
        giving.invited(proposed_for(film, Limits{std::nullopt, std::nullopt, std::nullopt, 1, 4u << 20}));

    same(giving.state("pause", invitation), std::string{"paused"});

    const Taker taker{nooked("twa-pobieranie-odwolane-biorca"), std::nullopt, std::chrono::milliseconds{60'000}};
    const std::string id = taker.fetched(key, giving.address().spelled(), nooked("twa-pobieranie-odwolane-u-biorcy"));

    for (int each = 0; each < 200 && text_of(talcite::json::member(*taker.fetch(id), "trouble")) != "paused"; ++each)
        std::this_thread::sleep_for(20ms);

    same(text_of(talcite::json::member(*taker.fetch(id), "trouble")), std::string{"paused"});

    // Resumed, then revoked in the middle of a piece.
    same(giving.state("resume", invitation), std::string{"active"});
    ought(taker.asked("resume-fetch", Object{{"fetch", Value{id}}}).ok.has_value());

    for (int each = 0; each < 500 && number_of(taker.fetch(id), "fetched") == 0; ++each) std::this_thread::sleep_for(10ms);

    same(giving.state("revoke", invitation), std::string{"revoked"});

    ought(taker.reached(id, "failed", 1));
    same(text_of(talcite::json::member(*taker.fetch(id), "refusal")), std::string{"revoked"});
    same(text_of(talcite::json::member(*taker.fetch(id), "trouble")), std::string{});
}

// A file that changes endlessly: after three new conversations a trouble, not a loop.
TRIAL("Downloads: a file changing all the time ends in a trouble") {
    const Film film = filmed("twa-pobieranie-bez-konca");

    written(film.folder / "Heat.mkv", ladder(8u << 20));

    const Giving giving{film.root};
    const auto [invitation, key] =
        giving.invited(proposed_for(film, Limits{std::nullopt, std::nullopt, std::nullopt, 1, 4u << 20}));

    std::atomic<bool> going{true};

    // Two contents in turn, computed in advance: writing has to be faster than a piece, also under
    // ASan.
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
    const std::string id = taker.fetched(key, giving.address().spelled(), nooked("twa-pobieranie-bez-konca-u-biorcy"));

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

// A file empty in the forest that gets its content while the rest comes is asked about at the end:
// "changed" starts over, and the file arrives with its content, not empty.
TRIAL("Downloads: a file empty when listed and written meanwhile does not arrive empty") {
    const Film film = filmed("twa-pobieranie-pusty-zapisany");

    written(film.folder / "Heat.mkv", ladder(8u << 20));
    written(film.folder / "Heat.en.srt", "");

    const Giving giving{film.root};
    const auto [invitation, key] =
        giving.invited(proposed_for(film, Limits{std::nullopt, std::nullopt, std::nullopt, 1, 4u << 20}));

    const stdfs::path library = nooked("twa-pobieranie-pusty-zapisany-u-biorcy");
    const Taker taker{nooked("twa-pobieranie-pusty-zapisany-biorca"), std::nullopt, std::chrono::milliseconds{60'000}};
    const std::string id = taker.fetched(key, giving.address().spelled(), library);

    std::this_thread::sleep_for(300ms);

    written(film.folder / "Heat.en.srt", "1\n00:00:01,000 --> 00:00:02,000\nHeat\n");

    ought(taker.reached(id, "done"));
    same(inside(fetched_into(library, id) / "Heat.en.srt"), std::string{"1\n00:00:01,000 --> 00:00:02,000\nHeat\n"});
    ought(holds(fetched_into(library, id) / "Heat.mkv", ladder(8u << 20)));
}

TRIAL("Downloads: pause, stop and forget") {
    const Film film = filmed("twa-pobieranie-odwolanie");

    written(film.folder / "Heat.mkv", ladder(16u << 20));

    const Giving giving{film.root};
    const auto [invitation, key] =
        giving.invited(proposed_for(film, Limits{std::nullopt, std::nullopt, std::nullopt, 1, 4u << 20}));

    const stdfs::path library = nooked("twa-pobieranie-odwolanie-u-biorcy");
    const stdfs::path taker_root = nooked("twa-pobieranie-odwolanie-biorca");
    const Taker taker{taker_root, std::nullopt};
    const std::string id = taker.fetched(key, giving.address().spelled(), library);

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

    ought(word_dropped(taker_root / "stan", id));
    ought(stdfs::exists(library / ".twa" / "fetched" / id));

    const Answer forgotten = taker.asked("forget-fetch", Object{{"fetch", Value{id}}});

    ought(forgotten.ok.has_value());
    same(taker.stage(id), std::string{"none"});

    for (int each = 0; each < 200 && stdfs::exists(library / ".twa" / "fetched" / id); ++each) std::this_thread::sleep_for(10ms);

    ought(!stdfs::exists(library / ".twa" / "fetched" / id));
    same(taker.asked("pause-fetch", Object{{"fetch", Value{id}}}).error, std::string{"unknown"});
}

// Progress comes in events along the way, not only at the end: light ones of the running fetch
// alone, not the whole list.
TRIAL("Downloads: progress flows in events along the way") {
    const Film film = filmed("twa-pobieranie-postep");

    written(film.folder / "Heat.mkv", ladder(32u << 20));

    const Giving giving{film.root};
    const auto [invitation, key] =
        giving.invited(proposed_for(film, Limits{std::nullopt, std::nullopt, std::nullopt, 1, 16u << 20}));

    const Taker taker{nooked("twa-pobieranie-postep-biorca"), std::nullopt};
    const std::string id = taker.fetched(key, giving.address().spelled(), nooked("twa-pobieranie-postep-u-biorcy"));

    std::vector<std::uint64_t> seen;

    for (int each = 0; each < 100 && seen.size() < 3; ++each) {
        const Value one = taker.link().told().timeout(patience).get();

        if (text_of(talcite::json::member(one, "event")) != "progress") continue;

        same(text_of(talcite::json::member(one, "fetch")), id);
        ought(talcite::json::member(one, "fetches") == nullptr);

        const std::uint64_t now = number_of(one, "fetched");

        if (now > 0 && now < (32u << 20) && (seen.empty() || now > seen.back())) seen.push_back(now);
    }

    ought(seen.size() >= 2);
}

// A fetch that lost its word (the words file is gone) cannot be resumed; the refusal says why.
TRIAL("Downloads: without the word resuming is a refusal") {
    const stdfs::path root = nooked("twa-pobieranie-bez-slowa");
    const twa::codecs::Json json = twa::codecs::json();

    Fetches these = recalled_fetches(root / "stan", json).get();

    these.all.push_back(ordered(Key{"k7mx", "abcdefghjk"}, {"203.0.113.7:50000"}, root / "biblioteka", std::chrono::sys_seconds{}));
    these.all.back().paused = true;

    kept_fetches(root / "stan", json, these).get();
    stdfs::remove(root / "stan" / "fetch-secrets.json");

    const Taker taker{root, std::nullopt};
    const std::string id = these.all.back().id;

    same(taker.stage(id), std::string{"failed"});
    same(taker.asked("resume-fetch", Object{{"fetch", Value{id}}}).error, std::string{"forgotten"});
}

// A daemon with a waiting fetch does not end after silence; a stopped fetch no longer holds it.
TRIAL("Downloads: a waiting fetch keeps the daemon alive") {
    const stdfs::path root = nooked("twa-pobieranie-zycie");
    const Place place{root / "stan", root / "ulotny", std::nullopt};

    Taking how{agreed(), ciphers()};

    auto ended = std::async(std::launch::async, [place, how] {
        return served(place, twa::codecs::json(), Pace{300ms, 20ms, 60'000ms}, std::nullopt, how);
    });

    std::optional<Link> link;

    for (int each = 0; each < 200 && !link; ++each) {
        link = Link::reached(place.runtime, twa::codecs::json()).get();

        if (!link) std::this_thread::sleep_for(20ms);
    }

    ought(link.has_value());

    if (!link) return;

    const Answer made = link->asked("fetch", Object{{"key", Value{"k7mx-23456-789ab"}},
                                                    {"reaches", Value{"127.0.0.1:9"}},
                                                    {"library", Value{talcite::fs::stored(root / "biblioteka")}}})
                            .timeout(patience)
                            .get();
    const Value* fetch = made.ok ? talcite::json::member(*made.ok, "fetch") : nullptr;

    ought(fetch != nullptr);

    if (fetch == nullptr) return;

    const std::string id = text_of(talcite::json::member(*fetch, "id"));

    link->close();

    ought(ended.wait_for(1500ms) == std::future_status::timeout);

    link = Link::reached(place.runtime, twa::codecs::json()).get();

    ought(link && link->asked("cancel-fetch", Object{{"fetch", Value{id}}}).timeout(patience).get().ok.has_value());

    if (link) link->close();

    ought(ended.wait_for(patience) == std::future_status::ready);
}

TRIAL("Downloads: a malformed fetch is refused, and a daemon without fetching does not know the question") {
    const Taker taker{nooked("twa-pobieranie-ksztalt-biorca"), std::nullopt};
    const stdfs::path library = nooked("twa-pobieranie-ksztalt-u-biorcy");

    same(taker.fetched(Key{"k7mx", "x"}, "", library), std::string{"refused: bad"});
    same(taker.fetched(Key{"k7mx", "23456789ab"}, "203.0.113.7", library), std::string{"refused: bad"});
    same(taker.fetched(Key{"k7mx", "23456789ab"}, "", stdfs::path{"wzgledna"}), std::string{"refused: bad"});
    same(taker.asked("fetch-nonsense").error, std::string{"unknown-ask"});

    const Film film = filmed("twa-pobieranie-ksztalt");
    const Giving giving{film.root};

    same(giving.asked("fetches").error, std::string{"not-taking"});
}
