#include <chrono>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/fs.hpp"
#include "tal/http.hpp"
#include "tal/path.hpp"
#include "tal/process.hpp"
#include "tal/task.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "hearing.hpp"
#include "music.hpp"
#include "sources.hpp"

// Albums heard: fpcalc beside the program makes the fingerprints of a few of their tracks, on a
// script of programs, and AcoustID, on a script of the network, tells the recordings and the
// releases they are on.

namespace {

using namespace std::chrono_literals;
using tal::Path;
using Line = twa::trial::ScriptedWeb::Line;
using twa::trial::Desk;

// The answer of AcoustID for the recording `recording` at `score`, on the releases `releases`.
std::string acoustid_answer(const std::string& recording, double score, const std::vector<std::string>& releases) {
    std::string on;

    for (const std::string& one : releases) on += (on.empty() ? "" : ", ") + std::string{R"({"id": ")"} + one + "\"}";

    return R"({"status": "ok", "results": [{"id": "t", "score": )" + std::to_string(score) + R"(, "recordings": [{"id": ")" + recording + R"(", "releases": [)" + on + "]}]}]}";
}

// The kind of the trouble `run` throws; none when it throws none.
template <typename F>
std::optional<tal::Kind> thrown(F run) {
    try {
        (void)run();
    } catch (const tal::Trouble& why) {
        return why.kind();
    }

    return std::nullopt;
}

// The tracks of an album at "/Muzyka/A", `count` of them.
std::vector<twa::Track> tracks_of(int count) {
    std::vector<twa::Track> made;

    for (int at = 1; at <= count; ++at) {
        twa::Track one;

        one.where = Path{"/Muzyka/A/" + std::to_string(at) + ".flac"};
        made.push_back(std::move(one));
    }

    return made;
}

}

// What fpcalc writes read: the length and the fingerprint, else malformed; the tracks listened to
// spread over the album, the first and the last among them.
TRIAL("Music: what fpcalc writes, and the tracks listened to") {
    SAME(twa::print_read(R"({"duration": 20.49, "fingerprint": "AQAB"})"), (twa::Fingerprint{20490ms, "AQAB"}));
    SAME(twa::print_read(R"({"duration": 3, "fingerprint": "AQAB"})").length, 3000ms);
    SAME(thrown([&] { return twa::print_read("ERROR: no audio"); }), std::optional<tal::Kind>{tal::Kind::malformed});
    SAME(thrown([&] { return twa::print_read(R"({"duration": 0, "fingerprint": "AQAB"})"); }), std::optional<tal::Kind>{tal::Kind::malformed});
    SAME(thrown([&] { return twa::print_read(R"({"duration": 20})"); }), std::optional<tal::Kind>{tal::Kind::malformed});
    SAME(thrown([&] { return twa::print_read(R"({"duration": 1e300, "fingerprint": "AQAB"})"); }), std::optional<tal::Kind>{tal::Kind::malformed});

    SAME(twa::sampled(12, 3), (std::vector<std::size_t>{0, 6, 11}));
    SAME(twa::sampled(2, 3), (std::vector<std::size_t>{0, 1}));
    SAME(twa::sampled(1, 3), (std::vector<std::size_t>{0}));
    OUGHT(twa::sampled(0, 3).empty());
}

// fpcalc only beside the program; run there with JSON of the first two minutes of the track, its
// complaint the trouble when it fails.
TRIAL("Music: fpcalc beside the program") {
    Desk desk;
    const Path program = twa::fpcalc_path();

    OUGHT(!program.empty());
    SAME(program.name(), std::string_view{"fpcalc"});
    OUGHT(!tal::wait(desk.loop, twa::fpcalc_present(tal::Port<tal::fs::Files>{desk.memory})));

    desk.make_folder(program.parent().stored());
    desk.write_file(program.stored(), "program");
    OUGHT(tal::wait(desk.loop, twa::fpcalc_present(tal::Port<tal::fs::Files>{desk.memory})));

    desk.processes->add(std::string{program.stored()}, [](tal::Running& with) -> tal::Task<int> {
        if (with.command.arguments.back() == "/Muzyka/zły.flac") {
            co_await with.errors.write(tal::bytes("ERROR: Could not open the input file\n"));

            co_return 2;
        }

        co_await with.output.write(tal::bytes(R"({"duration": 201.2, "fingerprint": "AQAB"})"));

        co_return 0;
    });

    SAME(tal::wait(desk.loop, twa::printed(Path{"/Muzyka/dobry.flac"}, program)), (twa::Fingerprint{201200ms, "AQAB"}));
    SAME(desk.processes->started().back().arguments, (std::vector<std::string>{"-json", "-length", "120", "/Muzyka/dobry.flac"}));

    try {
        (void)tal::wait(desk.loop, twa::printed(Path{"/Muzyka/zły.flac"}, program));
        OUGHT(false);
    } catch (const tal::Trouble& why) {
        SAME(why.kind(), tal::Kind::broken);
        SAME(std::string{why.what()}, std::string{"fpcalc: ERROR: Could not open the input file"});
    }
}

// AcoustID: refused without a key; the fingerprint and the key in the body, never the address;
// the recordings best first with the releases they are on; a key it does not know refused; what
// its answer to the check of a key says.
TRIAL("Music: AcoustID") {
    Desk desk;
    twa::AcoustidSource source;

    SAME(thrown([&] { return tal::wait(desk.loop, source.heard(twa::Fingerprint{200000ms, "AQAB"})); }), std::optional<tal::Kind>{tal::Kind::refused});

    desk.secrets->held[std::string{twa::acoustid_secret}] = "klucz";
    desk.web->script = {
        Line{"api.acoustid.org/v2/lookup", 200,
             R"({"status": "ok", "results": [{"id": "a", "score": 0.5, "recordings": [{"id": "rec-2", "releases": [{"id": "r-9"}]}]},
                                              {"id": "b", "score": 0.97, "recordings": [{"id": "rec-1", "releases": [{"id": "r-1"}, {"id": "r-2"}]}]}]})",
             {}, 1},
        Line{"api.acoustid.org/v2/lookup", 400, R"({"status": "error", "error": {"code": 4, "message": "invalid API key"}})"},
    };

    const std::vector<twa::Heard> heard = tal::wait(desk.loop, source.heard(twa::Fingerprint{200400ms, "AQAB-_"}));

    SAME(heard, (std::vector<twa::Heard>{{"rec-1", 0.97, {"r-1", "r-2"}}, {"rec-2", 0.5, {"r-9"}}}));

    const tal::net::Request& asked = desk.web->asked.front();

    SAME(asked.method, std::string{"POST"});
    SAME(asked.url.text(), std::string{"https://api.acoustid.org/v2/lookup"});
    SAME(tal::text::of(asked.body), std::string{"client=klucz&meta=recordings%20releaseids&duration=200&fingerprint=AQAB-_"});
    SAME(thrown([&] { return tal::wait(desk.loop, source.heard(twa::Fingerprint{200000ms, "AQAB"})); }), std::optional<tal::Kind>{tal::Kind::refused});

    const auto answer = [](int status, std::string body) { return tal::net::Response{status, {}, tal::bytes(body), {}}; };

    SAME(twa::AcoustidSource::accepted(answer(200, "{}")), std::optional<bool>{true});
    SAME(twa::AcoustidSource::accepted(answer(400, R"({"status": "error", "error": {"code": 3, "message": "invalid fingerprint"}})")), std::optional<bool>{true});
    SAME(twa::AcoustidSource::accepted(answer(400, R"({"status": "error", "error": {"code": 4, "message": "invalid API key"}})")), std::optional<bool>{false});
    SAME(twa::AcoustidSource::accepted(answer(503, "")), std::optional<bool>{});
    SAME(tal::text::of(twa::AcoustidSource::checking("k").body).substr(0, 9), std::string{"client=k&"});
}

// An album listened to: three of its tracks, the first, the middle one and the last, each
// fingerprinted and heard; for every release how many of them were heard on it, a score too low
// passed; a track fpcalc cannot read passed, saying why; AcoustID refusing ends it, saying why.
TRIAL("Music: an album listened to") {
    Desk desk;
    const Path program{"/opt/fpcalc"};

    desk.secrets->held[std::string{twa::acoustid_secret}] = "klucz";
    desk.processes->add("/opt/fpcalc", [](tal::Running& with) -> tal::Task<int> {
        const std::string& track = with.command.arguments.back();

        if (track == "/Muzyka/A/9.flac") co_return 1;

        co_await with.output.write(tal::bytes(R"({"duration": 200, "fingerprint": "F)" + track.substr(10, 1) + "\"}"));

        co_return 0;
    });
    desk.web->script = {
        Line{"api.acoustid.org/v2/lookup", 200, acoustid_answer("rec-1", 0.95, {"r-1", "r-2"}), {}, 1},
        Line{"api.acoustid.org/v2/lookup", 200, acoustid_answer("rec-2", 0.9, {"r-1"}), {}, 1},
        Line{"api.acoustid.org/v2/lookup", 200, acoustid_answer("rec-5", 0.3, {"r-7"}), {}, 1},
    };

    twa::AcoustidSource source;
    const twa::Listened heard = tal::wait(desk.loop, twa::listened(tracks_of(5), source, program));

    SAME(heard.printed, std::size_t{3});
    SAME(heard.heard, (std::map<std::string, std::size_t>{{"r-1", 2}, {"r-2", 1}}));
    SAME(heard.releases, (std::vector<std::string>{"r-1", "r-2"}));

    std::vector<std::string> listened_to;

    for (const tal::Command& one : desk.processes->started()) listened_to.push_back(one.arguments.back());

    SAME(listened_to, (std::vector<std::string>{"/Muzyka/A/1.flac", "/Muzyka/A/3.flac", "/Muzyka/A/5.flac"}));

    twa::Track unreadable;

    unreadable.where = Path{"/Muzyka/A/9.flac"};

    const twa::Listened unread = tal::wait(desk.loop, twa::listened({unreadable}, source, program));

    SAME(unread.printed, std::size_t{0});
    SAME(unread.why.substr(0, 7), std::string{"fpcalc:"});

    desk.secrets->held.clear();

    const twa::Listened refused = tal::wait(desk.loop, twa::listened(tracks_of(2), source, program));

    SAME(refused.printed, std::size_t{0});
    SAME(refused.why, std::string{"acoustid: no key"});
    OUGHT(refused.keyless);
    OUGHT(!unread.keyless);
}
