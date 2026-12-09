#include "hearing.hpp"

#include <algorithm>
#include <cmath>
#include <set>

#include "tal/json.hpp"
#include "tal/process.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "sources.hpp"

namespace twa {

namespace {

// How much of a track fpcalc listens to, from its start, in seconds: enough for AcoustID.
constexpr std::string_view listened_seconds = "120";

// The least score of AcoustID taken as the recording heard.
constexpr double heard_score = 0.6;

}

// fpcalc beside our own program, never one from PATH (`tal::beside_us`).
tal::Path fpcalc_path() { return tal::beside_us(fpcalc_name); }

// Whether fpcalc is beside our own program, as `files` sees it; not when the system cannot tell
// where our program is.
tal::Task<bool> fpcalc_present(tal::Port<tal::fs::Files> files) {
    const tal::Path program = fpcalc_path();

    if (program.empty()) co_return false;

    try {
        const std::optional<tal::fs::Entry> entry = co_await files->look(program);

        co_return entry && (entry->type == tal::fs::Type::file || entry->reach == tal::fs::Type::file);
    } catch (const tal::Trouble&) {
    }

    co_return false;
}

// What fpcalc wrote with "-json": the length it heard and the fingerprint; malformed for what is
// not that.
Fingerprint print_read(std::string_view output) {
    tal::json::Value read;

    try {
        read = tal::json::parsed(output);
    } catch (const tal::Trouble&) {
        throw tal::Trouble{tal::Kind::malformed, "fpcalc: no JSON"};
    }

    const tal::json::Value* length = read.kind() == tal::json::Kind::object ? read.find("duration") : nullptr;
    const tal::json::Value* print = read.kind() == tal::json::Kind::object ? read.find("fingerprint") : nullptr;
    double seconds = 0.0;

    if (length != nullptr && length->kind() == tal::json::Kind::number) seconds = length->number();
    else if (length != nullptr && length->kind() == tal::json::Kind::integer) seconds = static_cast<double>(length->integer());

    // A length past a week is no recording (and its milliseconds would leave the bounds of their
    // count); it is no fingerprint either.
    constexpr double most_seconds = 7.0 * 24 * 3600;

    if (print == nullptr || print->kind() != tal::json::Kind::string || print->string().empty() || !(seconds > 0.0 && seconds <= most_seconds))
        throw tal::Trouble{tal::Kind::malformed, "fpcalc: no fingerprint"};

    return Fingerprint{std::chrono::milliseconds{std::llround(seconds * 1000.0)}, print->string()};
}

// The fingerprint of `track` that `program` (fpcalc) makes of its first two minutes; broken when
// it fails, with what it said.
tal::Task<Fingerprint> printed(tal::Path track, tal::Path program) {
    tal::Command command;

    command.program = std::move(program);
    command.arguments = {"-json", "-length", std::string{listened_seconds}, std::string{track.stored()}};

    const tal::Output out = co_await tal::Process::run(std::move(command));

    if (out.exit.ended != tal::Exit::Ended::normal || out.exit.code != 0) {
        std::string said = tal::text::of(out.errors);

        while (!said.empty() && (said.back() == '\n' || said.back() == '\r')) said.pop_back();

        throw tal::Trouble{tal::Kind::broken, "fpcalc: " + (said.empty() ? std::to_string(out.exit.code) : said), track.text()};
    }

    co_return print_read(tal::text::of(out.output));
}

// Which of `count` tracks to listen to, at most `most`, spread over the album: the first, the
// last, and between them evenly.
std::vector<std::size_t> sampled(std::size_t count, std::size_t most) {
    std::vector<std::size_t> made;

    if (count == 0 || most == 0) return made;

    const std::size_t taken = std::min(count, most);

    for (std::size_t at = 0; at < taken; ++at) {
        const std::size_t one = taken == 1 ? 0 : (at * (count - 1) + (taken - 1) / 2) / (taken - 1);

        if (made.empty() || made.back() != one) made.push_back(one);
    }

    return made;
}

// What AcoustID (`source`) hears in some of `tracks` (`sampled`), each fingerprinted by
// `program`: for every release, how many of them it heard on it (a recording of score 0.6 and
// more), and how many it answered for; the releases most heard first. A track fpcalc cannot
// read is passed; a source that refuses (no key: `keyless`) or cannot be reached ends it, saying
// why.
tal::Task<Listened> listened(std::vector<Track> tracks, Source& source, tal::Path program, std::size_t most) {
    Listened made;
    std::vector<std::string> order;

    for (const std::size_t at : sampled(tracks.size(), most)) {
        Fingerprint print;

        try {
            print = co_await printed(tracks[at].where, program);
        } catch (const tal::Trouble& why) {
            made.why = why.what();

            continue;
        }

        std::vector<Heard> heard;

        try {
            tal::Task<std::vector<Heard>> asking = source.heard(std::move(print));

            heard = co_await std::move(asking);
        } catch (const tal::Trouble& why) {
            made.why = why.what();
            made.keyless = why.kind() == tal::Kind::refused && why.code() == 0;

            break;
        }

        ++made.printed;

        std::set<std::string> on;

        for (const Heard& one : heard)
            if (one.score >= heard_score) on.insert(one.releases.begin(), one.releases.end());

        for (const std::string& id : on) {
            if (made.heard[id]++ == 0) order.push_back(id);
        }
    }

    std::stable_sort(order.begin(), order.end(), [&made](const std::string& one, const std::string& other) { return made.heard[one] > made.heard[other]; });
    made.releases = std::move(order);

    co_return made;
}

}
