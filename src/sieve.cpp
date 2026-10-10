#include "twa/sieve.hpp"

#include <algorithm>
#include <cctype>
#include <exception>

#include "talcite/fs.hpp"
#include "twa/order.hpp"

// The sieve for what comes in over the network: the user's rules from the settings, namely name
// patterns that are kept out (by default executables and scripts) and the largest file allowed. The
// receiving side sifts the forest before it downloads anything, so a file stopped by the sieve never
// reaches the disk. A pattern works as in the panel filter (`*`, `?`, `[a-z]`), on the file name
// alone and ignoring case, since Windows does not tell case apart either.
namespace twa::share {

namespace {

using talcite::json::Array;
using talcite::json::Object;
using talcite::json::Value;

constexpr std::uint64_t giga = 1'000'000'000;

// The text with ASCII capitals made small; other bytes stay as they are.
std::string lowered(std::string text) {
    for (char& one : text)
        if (one >= 'A' && one <= 'Z') one = static_cast<char>(one - 'A' + 'a');

    return text;
}

}

// Whether a shared file gets through the sieve: not larger than the limit and matching no pattern.
bool passes(const Sieve& sieve, const Shared& one) {
    if (sieve.largest != 0 && one.size > sieve.largest) return false;

    const std::string name = lowered(talcite::fs::to_string(one.shown.filename()));

    return std::none_of(sieve.blocked.begin(), sieve.blocked.end(),
                        [&name](const std::string& pattern) { return ui::matched(name, lowered(pattern)); });
}

// The files of `forest` that get through the sieve, in their order.
std::vector<Shared> sifted(const std::vector<Shared>& forest, const Sieve& sieve) {
    std::vector<Shared> made;

    std::copy_if(forest.begin(), forest.end(), std::back_inserter(made), [&sieve](const Shared& one) { return passes(sieve, one); });

    return made;
}

// The sieve from the settings: the patterns and the largest file in gigabytes (zero means no limit).
// Settings that cannot be read leave what has been read so far.
Sieve sieve_of(const Settings& settings) {
    Sieve made;

    try {
        made.blocked = settings.get<std::vector<std::string>>("share", "blocked");

        const int largest = settings.get<int>("share", "largest");

        made.largest = largest > 0 ? static_cast<std::uint64_t>(largest) * giga : 0;
    } catch (const std::exception&) {
    }

    return made;
}

// The sieve as JSON, for handing it to the daemon.
Value described(const Sieve& one) {
    Array blocked;

    for (const std::string& each : one.blocked) blocked.push_back(Value{each});

    return Value{Object{{"blocked", Value{std::move(blocked)}}, {"largest", Value{static_cast<std::int64_t>(one.largest)}}}};
}

// The sieve read back from JSON; empty patterns, a non-positive size and anything malformed are
// ignored.
Sieve sieve_from(const Value& one) {
    Sieve made;

    if (const Value* blocked = talcite::json::member(one, "blocked"); blocked != nullptr && blocked->array() != nullptr)
        for (const Value& each : *blocked->array())
            if (each.string() != nullptr && !each.string()->empty()) made.blocked.push_back(*each.string());

    if (const Value* largest = talcite::json::member(one, "largest"); largest != nullptr && largest->integer() != nullptr && *largest->integer() > 0)
        made.largest = static_cast<std::uint64_t>(*largest->integer());

    return made;
}

}
