#include "twa/sieve.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "talcite/json.hpp"
#include "twa/daemon.hpp"
#include "twa/settings.hpp"
#include "twa/wire.hpp"

#include "giving.hpp"
#include "tal/testing.hpp"
#include "stage.hpp"

// The sieve for what arrives over the network: rules from the settings (name patterns and the
// largest file), checked on the core without a network and in the recipient's daemon, which sifts
// the forest before it fetches anything.

namespace {

namespace stdfs = std::filesystem;

using namespace twa::share;
using namespace sharing;

using talcite::json::Array;
using talcite::json::Object;
using talcite::json::Value;

// A shared file with this path and size, and a fixed time.
Shared shared(std::string shown, std::uint64_t size) {
    return Shared{0, stdfs::path{shown}, size, std::chrono::sys_seconds{std::chrono::seconds{1'700'000'000}}, twa::shelf::Media::other};
}

// The whole contents of a file.
std::string inside(const stdfs::path& where) {
    std::ifstream in{where, std::ios::binary};

    return {std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

// An integer field of a JSON object, or 0 when there is none.
std::uint64_t number_of(const std::optional<Value>& one, const char* name) {
    const Value* got = one ? talcite::json::member(*one, name) : nullptr;

    return got != nullptr && got->integer() != nullptr ? static_cast<std::uint64_t>(*got->integer()) : 0;
}

}

TRIAL("Sieve: a pattern on the name alone, ignoring case, and the largest file") {
    const Sieve sieve{{"*.exe", "setup?.*", "[a-c]*.js"}, 1000};

    OUGHT(passes(sieve, shared("Heat (1995)/Heat.mkv", 1000)));
    OUGHT(!passes(sieve, shared("Heat (1995)/Heat.mkv", 1001)));
    OUGHT(!passes(sieve, shared("Heat (1995)/KODEK.EXE", 10)));
    OUGHT(!passes(sieve, shared("Heat (1995)/Setup1.txt", 10)));
    OUGHT(passes(sieve, shared("Heat (1995)/Setup12.txt", 10)));
    OUGHT(!passes(sieve, shared("Heat (1995)/Bonus.js", 10)));
    OUGHT(passes(sieve, shared("Heat (1995)/dodatek.js", 10)));

    // A pattern does not look at the folders along the way.
    OUGHT(passes(sieve, shared("Program.exe/Heat.mkv", 10)));

    // Without a size limit any size passes.
    OUGHT(passes(Sieve{{}, 0}, shared("Heat.mkv", std::uint64_t{1} << 50)));

    const std::vector<Shared> forest{shared("a/Heat.mkv", 10), shared("a/codec.exe", 10), shared("a/Heat.srt", 2000)};
    const std::vector<Shared> left = sifted(forest, sieve);

    SAME(left.size(), std::size_t{1});
    OUGHT(!left.empty() && left.front() == forest.front());
}

TRIAL("Sieve: from the settings in gigabytes, through the talk and back, malformed parts drop out") {
    const stdfs::path root = nooked("twa-sito-ustawienia");

    twa::Settings settings{root / "settings.json"};

    const Sieve usual = sieve_of(settings);

    OUGHT(std::find(usual.blocked.begin(), usual.blocked.end(), "*.exe") != usual.blocked.end());
    SAME(usual.largest, std::uint64_t{0});

    settings.set("share", "largest", 3);
    settings.set("share", "blocked", std::vector<std::string>{"*.iso"});

    SAME(sieve_of(settings), (Sieve{{"*.iso"}, 3'000'000'000}));

    const Sieve told{{"*.exe", "*.bat"}, 123};

    SAME(sieve_from(described(told)), told);

    // An empty pattern, something other than a string, and a negative limit do not get in.
    const Value crooked{Object{{"blocked", Value{Array{Value{""}, Value{std::int64_t{7}}, Value{"*.lnk"}}}}, {"largest", Value{std::int64_t{-5}}}}};

    SAME(sieve_from(crooked), (Sieve{{"*.lnk"}, 0}));
    SAME(sieve_from(Value{"nic"}), Sieve{});
}

TRIAL("Sieve: the recipient's daemon does not fetch what the sieve stops, and takes a new sieve from the talk") {
    const Film film = filmed("twa-sito-pobieranie");
    const Giving giving{film.root};
    const auto [invitation, key] = giving.invited(proposed_for(film));

    const stdfs::path library = nooked("twa-sito-pobieranie-u-biorcy") / "Filmy";
    const Taker taker{nooked("twa-sito-pobieranie-biorca"), std::nullopt};

    const Value told = described(Sieve{{"*.SRT"}, 0});

    OUGHT(taker.asked("sieve", *told.object()).ok.has_value());

    const std::string id = taker.fetched(key, giving.address().spelled(), library);

    OUGHT(taker.reached(id, "done"));

    const std::optional<Value> done = taker.fetch(id);

    SAME(number_of(done, "wanted"), std::uint64_t{film.video.size()});

    const stdfs::path into = library / ".twa" / "fetched" / id / "Heat (1995)";

    SAME(inside(into / "Heat.mkv"), film.video);
    OUGHT(!stdfs::exists(into / "Heat.srt"));

    // A daemon that does not fetch does not know the sieve.
    SAME(giving.asked("sieve", *told.object()).error, std::string{"not-taking"});
}
