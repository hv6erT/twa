#include "twa/visit.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "talcite/address.hpp"
#include "talcite/base64.hpp"
#include "talcite/channel.hpp"
#include "talcite/bytes.hpp"
#include "talcite/digest.hpp"
#include "talcite/fs.hpp"
#include "talcite/handshake.hpp"
#include "talcite/json.hpp"
#include "talcite/listener.hpp"
#include "talcite/random.hpp"
#include "talcite/seam.hpp"
#include "twa/codecs.hpp"
#include "twa/daemon.hpp"
#include "twa/friend.hpp"
#include "twa/invitation.hpp"
#include "twa/link.hpp"
#include "twa/wire.hpp"

#include "giving.hpp"
#include "tal/testing.hpp"
#include "stage.hpp"
#include "text.hpp"

// Sharing between computers: a daemon with a server on the loopback and a receiver on the other
// side, over real TCP, a real agreement (CPace on the word, as in the program) and the system's real
// ciphers. Talking to the daemon goes over a local socket, so a system without them (Wine) skips the
// daemon trials.

namespace {

namespace stdfs = std::filesystem;

using namespace twa::share;
using namespace sharing;

using talcite::json::Array;
using talcite::json::Member;
using talcite::json::Object;
using talcite::json::Value;

using namespace std::chrono_literals;

}

// --- The envelope and a stranger's forest ---------------------------------------------------------

TRIAL("Sharing: an envelope carries a head and a body, a malformed one is refused") {
    const twa::codecs::Json json = twa::codecs::json();

    const talcite::Bytes made = enveloped(json, Value{Object{{"n", Value{1}}}}, talcite::bytes("treść"));
    const Envelope back = unenveloped(json, made);

    OUGHT(talcite::json::member(back.head, "n") != nullptr && *talcite::json::member(back.head, "n") == Value{1});
    SAME(text(back.body), std::string{"treść"});

    const Envelope bare = unenveloped(json, enveloped(json, Value{Object{}}));

    OUGHT(bare.body.empty());

    THREW(static_cast<void>(unenveloped(json, talcite::Bytes{std::byte{0}, std::byte{0}})));
    THREW(static_cast<void>(unenveloped(json, talcite::Bytes{std::byte{0}, std::byte{0}, std::byte{0}, std::byte{9}, std::byte{'{'}})));
    THREW(static_cast<void>(
        unenveloped(json, talcite::Bytes{std::byte{0xff}, std::byte{0xff}, std::byte{0xff}, std::byte{0xff}, std::byte{'{'}})));
    THREW(static_cast<void>(unenveloped(json, enveloped(json, Value{Array{}}))));

    SAME(context_of("k7mx"), std::string{"twa share 1 k7mx"});
    SAME(twa::hexed(talcite::Bytes{std::byte{0}, std::byte{0xab}, std::byte{0x10}}), std::string{"00ab10"});
}

TRIAL("Sharing: a forest from a stranger is checked strictly") {
    const std::vector<Shared> good{
        Shared{0, stdfs::path{"Heat (1995)"} / "Heat.mkv", 10, std::chrono::sys_seconds{std::chrono::seconds{5}}, twa::shelf::Media::video},
        Shared{1, stdfs::path{"Heat (1995)"} / "Heat.srt", 3, std::chrono::sys_seconds{std::chrono::seconds{6}},
               twa::shelf::Media::subtitle}};

    OUGHT(checked(described(good)) == good);

    const auto one = [](std::string path, std::string media, std::int64_t index = 0, std::int64_t size = 1) {
        return Value{Array{Value{Object{{"i", Value{index}},
                                        {"path", Value{std::move(path)}},
                                        {"size", Value{size}},
                                        {"changed", Value{0}},
                                        {"media", Value{std::move(media)}}}}}};
    };

    OUGHT(checked(one("a/b.mkv", "video")).size() == 1);

    THREW(static_cast<void>(checked(one("../b.mkv", "video"))));
    THREW(static_cast<void>(checked(one("a/../b.mkv", "video"))));
    THREW(static_cast<void>(checked(one("/b.mkv", "video"))));
    THREW(static_cast<void>(checked(one("a//b.mkv", "video"))));
    THREW(static_cast<void>(checked(one("a\\b.mkv", "video"))));
    THREW(static_cast<void>(checked(one("C:b.mkv", "video"))));
    THREW(static_cast<void>(checked(one("a/./b.mkv", "video"))));
    THREW(static_cast<void>(checked(one("a/b\n.mkv", "video"))));

    // Names a Windows taker could not keep as they are: a device, a dot or a space at the end, a
    // character Windows forbids. A space at the start is kept everywhere.
    for (const char* each : {"NUL.mkv", "con.mkv", "a/aux .mkv", "a./b.mkv", "a /b.mkv", "b?.mkv", "b*.mkv", "b<.mkv",
                             "b>.mkv", "b|.mkv", "b\".mkv"})
        THREW(static_cast<void>(checked(one(each, "video"))));

    OUGHT(checked(one(" b.mkv", "video")).size() == 1);
    OUGHT(checked(one("nullish.mkv", "video")).size() == 1);
    THREW(static_cast<void>(checked(one(".twa/b.mkv", "video"))));
    THREW(static_cast<void>(checked(one("a/" + std::string(256, 'x') + ".mkv", "video"))));
    THREW(static_cast<void>(checked(one("b.exe", "video"))));
    THREW(static_cast<void>(checked(one("b.mkv", "subtitle"))));
    THREW(static_cast<void>(checked(one("b.mkv", "nieznany"))));
    THREW(static_cast<void>(checked(one("b.mkv", "video", 1))));
    THREW(static_cast<void>(checked(one("b.mkv", "video", 0, -1))));
    THREW(static_cast<void>(checked(one("b.mkv", "video", 0, std::int64_t{1} << 51))));
    THREW(static_cast<void>(checked(Value{Object{}})));

    std::string deep;

    for (int each = 0; each < 33; ++each) deep += "a/";

    THREW(static_cast<void>(checked(one(deep + "b.mkv", "video"))));

    // The same path twice, also when the two differ only in case.
    Value twice = one("a/b.mkv", "video");

    twice.array()->push_back(one("A/B.mkv", "video", 1).array()->front());

    THREW(static_cast<void>(checked(twice)));

    Value many{Array{}};

    for (std::size_t each = 0; each <= widest_forest; ++each)
        many.array()->push_back(one("p" + std::to_string(each) + ".mkv", "video", static_cast<std::int64_t>(each)).array()->front());

    THREW(static_cast<void>(checked(many)));
}

// --- The daemon and the receiver -----------------------------------------------------------------

TRIAL("Sharing: the receiver gets the forest and files byte for byte, the invitation counts files, data and persons") {
    const Film film = filmed("twa-dzielenie-calosc");
    const Giving giving{film.root};

    const auto [id, key] = giving.invited(proposed_for(film, Limits{std::nullopt, std::nullopt, std::nullopt, 2, std::nullopt}));

    const Visit visit = giving.visit(key).timeout(patience).get();

    const std::vector<Shared> forest = visit.opened().timeout(patience).get();

    SAME(forest.size(), std::size_t{2});

    if (forest.size() != 2) return;

    OUGHT(forest[0].shown == stdfs::path{"Heat (1995)"} / "Heat.mkv");
    SAME(forest[0].size, std::uint64_t{2'500'000});
    OUGHT(forest[0].media == twa::shelf::Media::video);
    OUGHT(forest[1].shown == stdfs::path{"Heat (1995)"} / "Heat.srt");

    SAME(text(visit.read(0, 0, widest_read).timeout(patience).get()), film.video);
    SAME(text(visit.read(0, 1'500'000, widest_read).timeout(patience).get()), film.video.substr(1'500'000));
    SAME(text(visit.read(0, 1'000, 10).timeout(patience).get()), film.video.substr(1'000, 10));
    SAME(text(visit.read(1, 0, widest_read).timeout(patience).get()), film.subtitles);
    OUGHT(visit.read(0, 2'500'000, 1).timeout(patience).get().empty());

    // The receiver does not even ask for what is not in the forest.
    THREW(static_cast<void>(visit.read(2, 0, 1).get()));
    THREW(static_cast<void>(visit.read(0, 2'500'001, 1).get()));

    // The forest a second time: the same one, counted once per session.
    OUGHT(visit.opened().timeout(patience).get() == forest);

    const std::optional<Invitation> after = giving.invitation(id);

    OUGHT(after.has_value());

    if (!after) return;

    SAME(after->use.files, std::uint64_t{2});
    SAME(after->use.bytes, std::uint64_t{2'500'000 + 1'000'000 + 10 + film.subtitles.size()});
    OUGHT(after->use.persons == std::vector<std::string>{"komputer-ani"});
    SAME(after->log.size(), std::size_t{2});
    OUGHT(!after->log.empty() && after->log.front().who == "komputer-ani" &&
          stdfs::path{after->log.front().what} == stdfs::path{"Heat (1995)"} / "Heat.mkv");

    // A second person fits within the limit of two, a third does not.
    const Visit second = giving.visit(key, "komputer-bartka").timeout(patience).get();

    SAME(second.opened().timeout(patience).get().size(), std::size_t{2});
    SAME(refusal(giving.visit(key, "komputer-celiny")), std::string{"crowded"});
}

TRIAL("Sharing: a wrong word is refused, and five tries stall the label") {
    const Film film = filmed("twa-dzielenie-slowo");
    const Giving giving{film.root};

    const auto [id, key] = giving.invited(proposed_for(film));

    Key wrong = key;

    wrong.word = wrong.word == "2222222222" ? "3333333333" : "2222222222";

    for (int each = 0; each < 5; ++each) SAME(refusal(giving.visit(wrong)), std::string{"denied"});

    // The receiver learns of the wrong word before the sharer (it is the first to see a foreign tag
    // and hangs up), so the count of tries arrives a moment later.
    std::optional<Invitation> after = giving.invitation(id);

    for (int each = 0; each < 100 && !(after && after->use.failures == 5); ++each) {
        std::this_thread::sleep_for(20ms);

        after = giving.invitation(id);
    }

    OUGHT(after && after->use.failures == 5);
    OUGHT(after && !after->log.empty() && after->log.back().what == "failed handshake");

    SAME(refusal(giving.visit(key)), std::string{"stalled"});

    SAME(refusal(giving.visit(Key{"zzzz", key.word})), std::string{"unknown"});
    SAME(refusal(giving.visit(key, "zły znak!")), std::string{"bad"});
}

#ifndef _WIN32
// A file whose name a Windows taker could not keep (allowed here) goes under a name every system
// keeps, the way the library spells titles, instead of making the taker refuse the whole forest;
// names that differ only in case get a number.
TRIAL("Sharing: a name no Windows could keep goes spelled") {
    const Film film = filmed("twa-dzielenie-nazwy");

    std::ofstream{film.folder / "Heat?.mkv"} << "x";
    std::ofstream{film.folder / "heat.mkv"} << "x";

    const Giving giving{film.root};

    const auto [id, key] = giving.invited(proposed_for(film));

    const Visit visit = giving.visit(key).timeout(patience).get();
    const std::vector<Shared> forest = visit.opened().timeout(patience).get();

    std::set<std::string> names;

    for (const Shared& each : forest) names.insert(talcite::fs::to_string(each.shown.filename()));

    SAME(forest.size(), std::size_t{4});
    OUGHT(names.contains("Heat_.mkv"));
    OUGHT((names.contains("Heat.mkv") && names.contains("heat (2).mkv")) ||
          (names.contains("heat.mkv") && names.contains("Heat (2).mkv")));
}
#endif

// A guest that greets and hangs up before the key agreement has guessed nothing: five of them do not
// stall the label, and the right word still opens it.
TRIAL("Sharing: a guest gone before the key agreement is not a wrong word") {
    const Film film = filmed("twa-dzielenie-rozlaczony");
    const Giving giving{film.root};

    const auto [id, key] = giving.invited(proposed_for(film));

    const twa::codecs::Json json = twa::codecs::json();

    for (int each = 0; each < 5; ++each) {
        talcite::net::Stream stream = talcite::net::Stream::connect(giving.address(), patience).get();

        greet(stream, json,
              Value{Object{{"versions", Value{Array{Value{wire_version}, Value{wire_version}}}},
                           {"label", Value{key.label}},
                           {"person", Value{"komputer-ani"}}}},
              patience)
            .get();

        static_cast<void>(greeted(stream, json, patience).get());

        stream.close();
    }

    std::this_thread::sleep_for(300ms);

    const std::optional<Invitation> after = giving.invitation(id);

    OUGHT(after && after->use.failures == 0);

    const Visit visit = giving.visit(key).timeout(patience).get();

    OUGHT(!visit.opened().timeout(patience).get().empty());
}

// The address given to the receiver must work after the computer restarts: the daemon comes up on
// the same port, and when that one is taken, on another, which it then remembers.
TRIAL("Sharing: the daemon comes back on its port, and moves to a new one when it is taken") {
    const stdfs::path root = nooked("twa-dzielenie-port");

    std::uint16_t first = 0;

    {
        const Giving giving{root};

        first = giving.address().port();
    }

    OUGHT(first != 0);

    {
        const Giving giving{root};

        SAME(giving.address().port(), first);
    }

    std::uint16_t second = 0;

    {
        talcite::net::Listener squatter{talcite::net::Address::loopback(talcite::net::Family::four, first)};

        const Giving giving{root};

        second = giving.address().port();

        OUGHT(second != first);
    }

    {
        const Giving giving{root};

        SAME(giving.address().port(), second);
    }

    // A port given outright is used and not remembered: the next start without it returns to the
    // remembered one.
    std::uint16_t given = 0;

    {
        talcite::net::Listener probe{talcite::net::Address::loopback(talcite::net::Family::four, 0)};

        given = probe.mine().port();

        probe.close();
    }

    {
        const Giving giving{root, Arranged{given}};

        SAME(giving.address().port(), given);

        // The port held as asked: `where` says so, for the key window to tell about forwarding it.
        const twa::share::Answer where = giving.asked("where");
        const talcite::json::Value* place = where.ok ? talcite::json::member(*where.ok, "where") : nullptr;
        const talcite::json::Value* fixed = place != nullptr ? talcite::json::member(*place, "fixed") : nullptr;

        OUGHT(fixed != nullptr && fixed->integer() != nullptr && *fixed->integer() == given);
    }

    const Giving giving{root};

    SAME(giving.address().port(), second);
}

// A port given outright (`share.port`) that another program holds does not stop sharing: the
// daemon starts as without it, on the remembered port, and says which port it could not take, for
// the key window to warn that a forwarding on the router for it reaches nothing. The options give
// the port; zero, and a number that is no port, mean one the system gives.
TRIAL("Sharing: a port from the options that is taken falls back and is told") {
    const stdfs::path root = nooked("twa-dzielenie-port-zajety");

    std::uint16_t remembered = 0;

    {
        const Giving giving{root};

        remembered = giving.address().port();
    }

    talcite::net::Listener squatter{talcite::net::Address::loopback(talcite::net::Family::four, 0)};

    const std::uint16_t held = squatter.mine().port();
    const Giving giving{root, Arranged{held}};

    SAME(giving.address().port(), remembered);

    const twa::share::Answer where = giving.asked("where");
    const talcite::json::Value* place = where.ok ? talcite::json::member(*where.ok, "where") : nullptr;
    const talcite::json::Value* taken = place != nullptr ? talcite::json::member(*place, "taken") : nullptr;

    OUGHT(taken != nullptr && taken->integer() != nullptr && *taken->integer() == held);
    OUGHT(place != nullptr && talcite::json::member(*place, "fixed") == nullptr);

    twa::Settings settings;

    SAME(twa::share::port_of(settings), std::uint16_t{0});

    settings.set("share", "port", 4000);

    SAME(twa::share::port_of(settings), std::uint16_t{4000});

    settings.set("share", "port", 70000);

    SAME(twa::share::port_of(settings), std::uint16_t{0});
}

TRIAL("Sharing: pausing, a changed file and revoking act at once, during a session") {
    const Film film = filmed("twa-dzielenie-wtrakcie");
    const Giving giving{film.root};

    const auto [id, key] = giving.invited(proposed_for(film));

    const Visit visit = giving.visit(key).timeout(patience).get();

    SAME(visit.opened().timeout(patience).get().size(), std::size_t{2});

    SAME(giving.state("pause", id), std::string{"paused"});
    SAME(refusal(visit.read(0, 0, 10)), std::string{"paused"});
    SAME(refusal(giving.visit(key)), std::string{"paused"});

    SAME(giving.state("resume", id), std::string{"active"});
    SAME(text(visit.read(0, 0, 10).timeout(patience).get()), film.video.substr(0, 10));

    // A file changed after the forest was counted: another write time means other content.
    stdfs::last_write_time(film.folder / "Heat.srt", stdfs::last_write_time(film.folder / "Heat.srt") + std::chrono::seconds{30});

    SAME(refusal(visit.read(1, 0, 10)), std::string{"changed"});

    SAME(giving.state("revoke", id), std::string{"revoked"});
    SAME(refusal(visit.read(0, 0, 10)), std::string{"revoked"});
    SAME(refusal(giving.visit(key)), std::string{"revoked"});
}

TRIAL("Sharing: the file limit, the kinds from the invitation and the speed") {
    const Film film = filmed("twa-dzielenie-granice");
    const Giving giving{film.root};

    Proposal only_video = proposed_for(film, Limits{std::nullopt, 1, std::nullopt, 1, std::nullopt});

    only_video.media = {twa::shelf::Media::video, twa::shelf::Media::subtitle};

    const auto [id, key] = giving.invited(only_video);

    const Visit visit = giving.visit(key).timeout(patience).get();

    SAME(visit.opened().timeout(patience).get().size(), std::size_t{2});
    SAME(text(visit.read(0, 0, 10).timeout(patience).get()), film.video.substr(0, 10));

    // The same file is still allowed, a second one is not.
    SAME(text(visit.read(0, 10, 10).timeout(patience).get()), film.video.substr(10, 10));
    SAME(refusal(visit.read(1, 0, 10)), std::string{"exhausted"});

    // A started file can be finished in the next session, though the invitation is already used up;
    // a used-up invitation does not let a new person in at all.
    {
        const Visit again = giving.visit(key).timeout(patience).get();

        SAME(again.opened().timeout(patience).get().size(), std::size_t{2});
        SAME(text(again.read(0, 20, 10).timeout(patience).get()), film.video.substr(20, 10));
        SAME(refusal(again.read(1, 0, 10)), std::string{"exhausted"});
    }

    SAME(refusal(giving.visit(key, "komputer-bartka")), std::string{"exhausted"});

    // Subtitles only: a forest without video.
    Proposal subtitles = proposed_for(film);

    subtitles.media = {twa::shelf::Media::subtitle};

    const auto [other_id, other_code] = giving.invited(subtitles);

    const Visit reader = giving.visit(other_code).timeout(patience).get();
    const std::vector<Shared> forest = reader.opened().timeout(patience).get();

    SAME(forest.size(), std::size_t{1});
    OUGHT(!forest.empty() && forest.front().media == twa::shelf::Media::subtitle);

    // Four mebibytes per second: two packets mean at least half a second of pauses.
    const auto [slow_id, slow_code] = giving.invited(proposed_for(film, Limits{std::nullopt, std::nullopt, std::nullopt, 1, 4u << 20}));

    const Visit slow = giving.visit(slow_code).timeout(patience).get();

    SAME(slow.opened().timeout(patience).get().size(), std::size_t{2});

    const auto started = std::chrono::steady_clock::now();

    SAME(text(slow.read(0, 0, 2u << 20).timeout(patience).get()), film.video.substr(0, 2u << 20));
    OUGHT(std::chrono::steady_clock::now() - started >= 450ms);
}

// The speed limit of all sending together (`share.limit`): a daemon that starts with one keeps to
// it across sessions, and a limit sent to a running daemon (`limit`) holds from the next packet on.
// The options give it in KB/s.
TRIAL("Sharing: the speed limit of all sending together, at the start and sent later") {
    const Film film = filmed("twa-dzielenie-limit");

    // Two sessions at once, a packet each: at four mebibytes a second together, the second waits
    // for the first, so both take at least half a second, not a quarter.
    {
        const Giving giving{film.root, Arranged{.limit = 4u << 20}};
        const auto [id, key] = giving.invited(proposed_for(film, Limits{std::nullopt, std::nullopt, std::nullopt, 2, std::nullopt}));
        const Visit first = giving.visit(key).timeout(patience).get();
        const Visit second = giving.visit(key, "komputer-bartka").timeout(patience).get();

        SAME(first.opened().timeout(patience).get().size(), std::size_t{2});
        SAME(second.opened().timeout(patience).get().size(), std::size_t{2});

        const auto started = std::chrono::steady_clock::now();

        talcite::Promise<talcite::Bytes> one = first.read(0, 0, 1u << 20);
        talcite::Promise<talcite::Bytes> two = second.read(0, 0, 1u << 20);

        SAME(text(std::move(one).timeout(patience).get()), film.video.substr(0, 1u << 20));
        SAME(text(std::move(two).timeout(patience).get()), film.video.substr(0, 1u << 20));
        OUGHT(std::chrono::steady_clock::now() - started >= 450ms);
    }

    const Giving giving{film.root};

    OUGHT(giving.asked("limit", talcite::json::Object{{"bytes", talcite::json::Value{std::int64_t{4} << 20}}}).ok.has_value());
    SAME(giving.asked("limit", talcite::json::Object{{"bytes", talcite::json::Value{std::int64_t{-1}}}}).error, std::string{"bad"});

    const auto [id, key] = giving.invited(proposed_for(film));
    const Visit visit = giving.visit(key).timeout(patience).get();

    SAME(visit.opened().timeout(patience).get().size(), std::size_t{2});

    const auto started = std::chrono::steady_clock::now();

    SAME(text(visit.read(0, 0, 2u << 20).timeout(patience).get()), film.video.substr(0, 2u << 20));
    OUGHT(std::chrono::steady_clock::now() - started >= 450ms);

    twa::Settings settings;

    SAME(twa::share::limit_of(settings), std::uint64_t{0});

    settings.set("share", "limit", 500);

    SAME(twa::share::limit_of(settings), std::uint64_t{500 * 1024});
}

namespace {

// A sharer faked by the trial: greeting, agreement and channel as the real one, then answers laid
// out in advance, including some a real sharer would never send.
//
// The agreement of the faked ends comes straight from talcite, not through `paced`: the password is
// the key's word, the context the talk's version and the label. This way the trial sees what really
// goes into CPace on the receiving and on the sharing side.
std::shared_ptr<talcite::net::Handshake> spoken(talcite::net::Side side, const Key& key) {
    return talcite::net::cpace(side, talcite::bytes(key.word), "twa share 1 " + key.label, ciphers());
}
struct Script {
    Value forest;
    std::vector<std::pair<Object, talcite::Bytes>> replies;
    bool echo_wrong = false;
};

// Plays the faked sharer on one connection: answers the forest request with the script's forest,
// then the read with the script's replies, numbered as asked (or wrongly, with `echo_wrong`). Ends
// quietly on any error.
std::string faked(const talcite::net::Listener& gate, const Key& key, Script script) {
    const twa::codecs::Json json = twa::codecs::json();

    try {
        talcite::net::Stream stream = gate.accept(patience).get();

        static_cast<void>(greeted(stream, json, patience).get());

        greet(stream, json, Value{Object{{"version", Value{wire_version}}}}, patience).get();

        const talcite::net::Channel channel =
            talcite::net::Channel::opened(stream, spoken(talcite::net::Side::answering, key),
                                          ciphers(), patience)
                .get();

        const Envelope open = unenveloped(json, channel.receive(patience).get());
        const Value number = *talcite::json::member(open.head, "n");

        channel.send(enveloped(json, Value{Object{{"n", number}, {"forest", script.forest}}}), patience).get();

        const Envelope read = unenveloped(json, channel.receive(patience).get());
        const Value asked = *talcite::json::member(read.head, "n");

        for (auto& [head, body] : script.replies) {
            Object full = head;

            full.insert(full.begin(), Member{"n", script.echo_wrong ? Value{999} : asked});

            channel.send(enveloped(json, Value{std::move(full)}, body), patience).get();
        }

        static_cast<void>(channel.receive(2000ms).get());
    } catch (const std::exception&) {
    }

    return "ended";
}

// A forest of one video file of the given size.
Value one_file(std::int64_t size) {
    return described(std::vector<Shared>{
        Shared{0, "a.mkv", static_cast<std::uint64_t>(size), std::chrono::sys_seconds{}, twa::shelf::Media::video}});
}

// The head of a packet of file `index` at offset `at`, with the SHA-256 of `body`.
Object packet(std::int64_t index, std::int64_t at, const talcite::Bytes& body) {
    return Object{{"i", Value{index}}, {"at", Value{at}}, {"sha256", Value{twa::hexed(talcite::summed(talcite::Sum::sha256, body))}}};
}

// A sharer faked for a friendship request: it answers with a key half of the given length. The
// result is the length of the half the receiver accepted, or its refusal.
std::string halved(std::size_t much) {
    const Key key{"abcd", "abcdefghjk"};
    const talcite::net::Listener gate{talcite::net::Address::loopback(talcite::net::Family::four, 0)};

    auto giving = std::async(std::launch::async, [&gate, key, much] {
        const twa::codecs::Json json = twa::codecs::json();

        try {
            talcite::net::Stream stream = gate.accept(patience).get();

            static_cast<void>(greeted(stream, json, patience).get());

            greet(stream, json, Value{Object{{"version", Value{wire_version}}}}, patience).get();

            const talcite::net::Channel channel =
                talcite::net::Channel::opened(stream, spoken(talcite::net::Side::answering, key), ciphers(), patience).get();

            const Envelope asked = unenveloped(json, channel.receive(patience).get());

            channel.send(enveloped(json, Value{Object{{"n", *talcite::json::member(asked.head, "n")},
                                                      {"half", Value{talcite::base64(talcite::random(much))}}}}),
                         patience)
                .get();

            static_cast<void>(channel.receive(2000ms).get());
        } catch (const std::exception&) {
        }
    });

    std::string made;

    try {
        const Visit visit = Visit::made(gate.mine(), key, "komputer-ani", agreed(), ciphers(), twa::codecs::json())
                                .timeout(patience)
                                .get();

        made = std::to_string(visit.befriend(friend_id(), talcite::random(friend_secret_size), Bearings{}).timeout(patience).get().half.size());
    } catch (const std::exception& why) {
        made = std::string{"refused: "} + why.what();
    }

    static_cast<void>(giving.wait_for(patience));

    return made;
}

// The receiver against the faked sharer: the forest accepted, the chunk rejected (or accepted when
// everything is right). Gives the chunk's text or the refusal.
std::string taken(Script script) {
    const Key key{"abcd", "abcdefghjk"};
    const talcite::net::Listener gate{talcite::net::Address::loopback(talcite::net::Family::four, 0)};

    auto giving = std::async(std::launch::async, [&gate, key, script] { return faked(gate, key, script); });

    std::string made;

    try {
        const Visit visit = Visit::made(gate.mine(), key, "komputer-ani", agreed(), ciphers(), twa::codecs::json())
                                .timeout(patience)
                                .get();

        static_cast<void>(visit.opened().timeout(patience).get());

        made = text(visit.read(0, 0, 10).timeout(patience).get());
    } catch (const std::exception& why) {
        made = std::string{"refused: "} + why.what();
    }

    static_cast<void>(giving.wait_for(patience));

    return made;
}

}

// A sharer that answers the greeting and then hangs up before the key agreement has refused
// nothing: the receiver gets a trouble to try again, not the lasting `denied` of a wrong word.
TRIAL("Sharing: a conversation cut before the key agreement is a trouble, not denied") {
    const Key key{"abcd", "abcdefghjk"};
    const talcite::net::Listener gate{talcite::net::Address::loopback(talcite::net::Family::four, 0)};
    const twa::codecs::Json json = twa::codecs::json();

    auto hanging = std::async(std::launch::async, [&gate, json] {
        try {
            talcite::net::Stream stream = gate.accept(patience).get();

            static_cast<void>(greeted(stream, json, patience).get());

            greet(stream, json, Value{Object{{"version", Value{wire_version}}}}, patience).get();

            stream.close();
        } catch (const std::exception&) {
        }
    });

    bool refused = false;
    bool troubled = false;

    try {
        static_cast<void>(Visit::made(gate.mine(), key, "komputer-ani", agreed(), ciphers(), json).timeout(patience).get());
    } catch (const Refused&) {
        refused = true;
    } catch (const std::exception&) {
        troubled = true;
    }

    hanging.wait();

    OUGHT(!refused);
    OUGHT(troubled);
}

// A file changed during a chunk: the packets have gone, but the end of the chunk reports the change,
// so the receiver does not put a chunk together from two different contents.
TRIAL("Sharing: a file changed during a chunk is refused at the chunk's end") {
    const Film film = filmed("twa-dzielenie-zmiana-w-trakcie");
    const Giving giving{film.root};
    const auto [id, key] =
        giving.invited(proposed_for(film, Limits{std::nullopt, std::nullopt, std::nullopt, 1, 4u << 20}));

    const Visit visit = giving.visit(key).timeout(patience).get();

    SAME(visit.opened().timeout(patience).get().size(), std::size_t{2});

    talcite::Promise<talcite::Bytes> reading = visit.read(0, 0, 2u << 20);

    std::this_thread::sleep_for(100ms);

    written(film.folder / "Heat.mkv", film.video + "dopisane");

    SAME(refusal(std::move(reading)), std::string{"changed"});
}

TRIAL("Sharing: the receiver does not trust the sharer's packets") {
    const talcite::Bytes ten = talcite::bytes("0123456789");
    const talcite::Bytes five = talcite::bytes("01234");
    const talcite::Bytes rest = talcite::bytes("56789");

    // Everything right: two packets and the end.
    SAME(taken(Script{one_file(10), {{packet(0, 0, five), five}, {packet(0, 5, rest), rest}, {Object{{"done", Value{true}}}, {}}}}),
         std::string{"0123456789"});

    const auto refused_here = [](const std::string& got) { return got.rfind("refused: ", 0) == 0; };

    // A packet out of place, from another file, with another sum, too large, an end too early, an
    // answer to another question. Every bad answer is complete: had the receiver let the flaw pass,
    // it would have got ten bytes.
    const Object finished{{"done", Value{true}}};

    OUGHT(refused_here(taken(Script{one_file(10), {{packet(0, 5, rest), rest}, {packet(0, 0, five), five}, {finished, {}}}})));
    OUGHT(refused_here(taken(Script{one_file(10), {{packet(1, 0, five), five}, {packet(1, 5, rest), rest}, {finished, {}}}})));

    Object wrong_sum = packet(0, 0, five);

    wrong_sum.back().value = Value{twa::hexed(talcite::summed(talcite::Sum::sha256, rest))};

    OUGHT(refused_here(taken(Script{one_file(10), {{wrong_sum, five}, {packet(0, 5, rest), rest}, {finished, {}}}})));
    OUGHT(refused_here(taken(Script{one_file(4), {{packet(0, 0, five), five}}})));
    OUGHT(refused_here(taken(Script{one_file(10), {{packet(0, 0, five), five}, {Object{{"done", Value{true}}}, {}}}})));
    OUGHT(refused_here(taken(Script{one_file(10), {{packet(0, 0, ten), ten}, {Object{{"done", Value{true}}}, {}}}, true})));

    // A refusal with a reason arrives as `Refused` with that reason.
    const std::string why = taken(Script{one_file(10), {{Object{{"refused", Value{"changed"}}}, {}}}});

    OUGHT(why.find("changed") != std::string::npos);

    // A malformed forest does not pass at all.
    OUGHT(refused_here(taken(Script{Value{Array{Value{Object{{"i", Value{0}}, {"path", Value{"../a.mkv"}}}}}}, {}})));
}

TRIAL("Sharing: a too long greeting ends the talk, pausing and revoking catch both the forest and packets") {
    const Film film = filmed("twa-dzielenie-wpol");
    const Giving giving{film.root};

    // A greeting over four kilobytes: the sharer ends the talk and reads no further.
    talcite::net::Stream greedy = talcite::net::Stream::connect(giving.address(), patience).get();

    greedy.write(talcite::Bytes{std::byte{0}, std::byte{0}, std::byte{0x13}, std::byte{0x88}}, patience).get();

    OUGHT(greedy.read(16, patience).get().empty());

    const auto [id, key] = giving.invited(proposed_for(film, Limits{std::nullopt, std::nullopt, std::nullopt, 1, 2u << 20}));

    const Visit visit = giving.visit(key).timeout(patience).get();

    // A receiver that does not check its own questions: a chunk outside the file, a file outside the
    // forest, a chunk before the forest and an unknown question; the sharer refuses each, and the
    // talk goes on.
    {
        const twa::codecs::Json json = twa::codecs::json();

        talcite::net::Stream stream = talcite::net::Stream::connect(giving.address(), patience).get();

        greet(stream, json,
              Value{Object{{"versions", Value{Array{Value{wire_version}, Value{wire_version}}}},
                           {"label", Value{key.label}},
                           {"person", Value{"komputer-ani"}}}},
              patience)
            .get();

        OUGHT(talcite::json::member(greeted(stream, json, patience).get(), "version") != nullptr);

        const talcite::net::Channel channel =
            talcite::net::Channel::opened(stream, spoken(talcite::net::Side::calling, key),
                                          ciphers(), patience)
                .get();

        const auto asked = [&](Object head) {
            channel.send(enveloped(json, Value{std::move(head)}), patience).get();

            return unenveloped(json, channel.receive(patience).get()).head;
        };

        const auto error_of = [](const Value& head) { return text_of(talcite::json::member(head, "error")); };

        SAME(error_of(asked(Object{{"n", Value{1}}, {"ask", Value{"read"}}, {"i", Value{0}}, {"from", Value{0}}, {"much", Value{1}}})),
             std::string{"bad"});

        OUGHT(talcite::json::member(asked(Object{{"n", Value{2}}, {"ask", Value{"open"}}}), "forest") != nullptr);

        SAME(error_of(asked(Object{{"n", Value{3}}, {"ask", Value{"read"}}, {"i", Value{0}}, {"from", Value{2'500'001}}, {"much", Value{1}}})),
             std::string{"bad"});
        SAME(error_of(asked(Object{{"n", Value{4}}, {"ask", Value{"read"}}, {"i", Value{2}}, {"from", Value{0}}, {"much", Value{1}}})),
             std::string{"bad"});
        SAME(error_of(asked(Object{{"n", Value{5}}, {"ask", Value{"read"}}, {"i", Value{0}}, {"from", Value{0}}, {"much", Value{0}}})),
             std::string{"bad"});
        SAME(error_of(asked(Object{{"n", Value{6}}, {"ask", Value{"fly"}}})), std::string{"unknown-ask"});
    }

    SAME(giving.state("pause", id), std::string{"paused"});
    SAME(refusal(visit.opened()), std::string{"paused"});
    SAME(giving.state("resume", id), std::string{"active"});

    SAME(visit.opened().timeout(patience).get().size(), std::size_t{2});

    // Four packets at two mebibytes per second take two seconds; revoking after a moment catches the
    // download halfway.
    auto reading = std::async(std::launch::async, [&visit] { return refusal(visit.read(0, 0, 4u << 20)); });

    std::this_thread::sleep_for(600ms);

    SAME(giving.state("revoke", id), std::string{"revoked"});
    SAME(reading.get(), std::string{"revoked"});
}

TRIAL("Sharing: against a faked sharer the receiver takes only a full half of the friendship key") {
    SAME(halved(friend_secret_size), std::to_string(friend_secret_size));
    SAME(halved(friend_secret_size / 2), std::string{"refused: The other half of the key is missing."});
}
