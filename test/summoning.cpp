#include "twa/daemon.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <iostream>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/child.hpp"
#include "talcite/claim.hpp"
#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "talcite/listener.hpp"
#include "talcite/promise.hpp"
#include "talcite/stream.hpp"
#include "twa/codecs.hpp"
#include "twa/invitation.hpp"
#include "twa/link.hpp"
#include "twa/talk.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

#ifndef _WIN32
#include <csignal>
#include <cstring>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

// The sharing daemon and the talk with it. The daemon runs on its own thread with its own loop, as if
// in a separate process; twa talks to it through a real local socket. At the end, the real `twad`
// program woken by `Link::summoned`. On Windows without AF_UNIX and under Wine the socket is a named
// pipe, so the trials run everywhere.

namespace {

namespace stdfs = std::filesystem;

using namespace twa::share;

using talcite::json::Array;
using talcite::json::Member;
using talcite::json::Object;
using talcite::json::Value;

using namespace std::chrono_literals;

const Pace brisk{std::chrono::milliseconds{60'000}, std::chrono::milliseconds{20}};

// Every wait in these trials has a deadline: a daemon that lost an answer must fail the trial, not
// hang it.
constexpr std::chrono::milliseconds patience{5000};

// A daemon on its own thread. A trial that failed halfway must not hang at the end: on cleanup, a
// daemon that is still up gets a request to quit.
class Running {
public:
    // Starts the daemon for `place` on a thread of its own.
    explicit Running(Place place, Pace pace = brisk)
        : place_(std::move(place)),
          ended_(std::async(std::launch::async, [place = place_, pace] { return served(place, twa::codecs::json(), pace); })) {}

    Running(const Running&) = delete;
    Running& operator=(const Running&) = delete;

    // Asks a daemon that is still running to quit.
    ~Running() {
        if (over(0ms)) return;

        try {
            if (const std::optional<Link> link = Link::reached(place_.runtime, twa::codecs::json()).get())
                static_cast<void>(link->asked("quit").timeout(patience).get());
        } catch (const std::exception&) {
        }
    }

    // Whether the daemon has ended, waiting at most `within`.
    [[nodiscard]] bool over(std::chrono::milliseconds within) const {
        return !ended_.valid() || ended_.wait_for(within) == std::future_status::ready;
    }

    // How the daemon ended; waits for the end.
    [[nodiscard]] Ending ended() { return ended_.get(); }

private:
    Place place_;
    std::future<Ending> ended_;
};

// The state and runtime folders of a daemon under `root`.
Place placed(const stdfs::path& root) { return Place{root / "stan", root / "ulotny"}; }

// The daemon comes up on its own thread; we knock until it answers.
Link linked(const stdfs::path& runtime) {
    const auto until = std::chrono::steady_clock::now() + 5s;

    while (std::chrono::steady_clock::now() < until) {
        if (std::optional<Link> got = Link::reached(runtime, twa::codecs::json()).get()) return *got;

        std::this_thread::sleep_for(20ms);
    }

    throw std::runtime_error("the daemon did not start");
}

// A refusal, not a deadline: a promise that never settles also ends with an exception (`Overdue`),
// but that is silence, not a refusal.
template <typename T>
bool refused(talcite::Promise<T> one) {
    try {
        static_cast<void>(std::move(one).timeout(patience).get());
    } catch (const talcite::Overdue&) {
        return false;
    } catch (const std::exception&) {
        return true;
    }

    return false;
}

// Asks the daemon and waits for the answer within `patience`.
Answer ask(const Link& link, std::string what, Object with = {}) {
    return link.asked(std::move(what), std::move(with)).timeout(patience).get();
}

// A member of a successful answer, or null.
const Value* at(const Answer& one, const char* name) {
    return one.ok ? talcite::json::member(*one.ok, name) : nullptr;
}

// The string held by a JSON value, or empty.
std::string text(const Value* one) { return one != nullptr && one->string() != nullptr ? *one->string() : std::string{}; }

// The state of the invitation in an answer.
std::string state_of(const Answer& one) {
    const Value* invitation = at(one, "invitation");

    return invitation != nullptr ? text(talcite::json::member(*invitation, "state")) : std::string{};
}

// The arguments that name an invitation by its id.
Object about(const std::string& id) { return Object{{"invitation", Value{id}}}; }

// A proposal for an invitation sharing one folder under `root`.
Proposal proposal(const stdfs::path& root) {
    return Proposal{"Dla Ani", {root / "filmy"}, usual_media(), Limits{}, Alphabet::digits};
}

// Two ends of one local connection, with the listener that made it.
struct Pair {
    talcite::net::Listener gate;
    talcite::net::Stream server;
    talcite::net::Stream client;
};

// A connected pair of local streams through a socket in a fresh folder.
Pair paired(const std::string& name) {
    const stdfs::path where = nooked("twa-rozmowa-" + name) / "r.sock";

    Pair made;

    made.gate = talcite::net::Listener{talcite::net::Address::local(talcite::fs::to_string(where))};

    auto meeting = made.gate.accept(2000ms);
    auto joining = talcite::net::Stream::connect(talcite::net::Address::local(talcite::fs::to_string(where)), 2000ms);

    made.server = std::move(meeting).get();
    made.client = std::move(joining).get();

    return made;
}

}

// --- Frames ---------------------------------------------------------------------------------------

TRIAL("Talk: a frame is a length and a body, piece by piece and several at once") {
    const talcite::Bytes one = framed(talcite::bytes("abc"));

    SAME(one.size(), std::size_t{7});
    OUGHT(one[0] == std::byte{0} && one[1] == std::byte{0} && one[2] == std::byte{0} && one[3] == std::byte{3});

    talcite::Bytes pending;

    OUGHT(!unframed(pending));

    // Byte by byte: complete only with the last one.
    for (std::size_t each = 0; each + 1 < one.size(); ++each) {
        pending.push_back(one[each]);

        OUGHT(!unframed(pending));
    }

    pending.push_back(one.back());

    OUGHT(unframed(pending) == std::optional{talcite::bytes("abc")});
    OUGHT(pending.empty());

    // Two and a half frames at once: two come out, the rest waits.
    const talcite::Bytes big = framed(talcite::Bytes(300, std::byte{7}));

    pending = one;
    pending.insert(pending.end(), big.begin(), big.end());
    pending.insert(pending.end(), one.begin(), one.begin() + 5);

    OUGHT(unframed(pending) == std::optional{talcite::bytes("abc")});
    OUGHT(unframed(pending) == std::optional{talcite::Bytes(300, std::byte{7})});
    OUGHT(!unframed(pending));
    SAME(pending.size(), std::size_t{5});

    // An empty body is a frame too.
    talcite::Bytes empty = framed({});

    OUGHT(unframed(empty) == std::optional{talcite::Bytes{}});

    // A frame over a mebibyte can be neither sent nor accepted; right at the limit it still can.
    THREW(static_cast<void>(framed(talcite::Bytes(widest_frame + 1))));
    SAME(framed(talcite::Bytes(widest_frame)).size(), widest_frame + 4);

    talcite::Bytes huge{std::byte{0}, std::byte{0x10}, std::byte{0}, std::byte{1}};

    THREW(static_cast<void>(unframed(huge)));

    talcite::Bytes edge{std::byte{0}, std::byte{0x10}, std::byte{0}, std::byte{0}};

    OUGHT(!unframed(edge));
}

TRIAL("Talk: messages go in order, an end after a frame is nothing, a cut frame is a refusal") {
    Pair both = paired("kolejnosc");

    const Talk server{both.server, twa::codecs::json()};
    Talk client{both.client, twa::codecs::json()};

    // A thousand messages without waiting for any: the order of the calls is the order on the wire.
    // A separate thread reads: a local socket counts every small write with an overhead, so without
    // a reader it fills up after a few hundred and writing rightly stops.
    auto reading = std::async(std::launch::async, [server] {
        for (int each = 0; each < 1000; ++each) {
            const std::optional<Value> got = server.heard().timeout(patience).get();

            const Value* number = got ? talcite::json::member(*got, "n") : nullptr;

            if (number == nullptr || number->integer() == nullptr || *number->integer() != each) return each;
        }

        return 1000;
    });

    std::optional<talcite::Promise<void>> last;

    for (int each = 0; each < 1000; ++each) last.emplace(client.said(Value{Object{{"n", Value{each}}}}));

    std::move(*last).timeout(patience).get();

    OUGHT(reading.wait_for(patience) == std::future_status::ready);
    SAME(reading.get(), 1000);

    OUGHT(client.kindred() == server.kindred());

    // A second copy of the handle of the same talk: closing one breaks both.
    const Talk twin = client;

    client.close();

    OUGHT(!server.heard().timeout(patience).get().has_value());

    THREW(client.said(Value{1}).get());
    // A refusal at once, not silence until the deadline: the queue of a broken talk wakes no one
    // any more.
    OUGHT(refused(twin.said(Value{1})));
    THREW(client.heard().timeout(patience).get());

    // A cut frame: three bytes of the body out of four, then the end.
    Pair cut = paired("urwana");

    const Talk listener{cut.server, twa::codecs::json()};

    talcite::Bytes half = framed(talcite::bytes("[1,2]"));

    half.pop_back();

    cut.client.write(half, 2000ms).get();
    cut.client.close();

    THREW(listener.heard().timeout(patience).get());
}

TRIAL("Talk: a message too long goes as its stand-in, and of a kind only the newest waits") {
    Pair both = paired("zastepstwo");

    const Talk server{both.server, twa::codecs::json()};
    const Talk client{both.client, twa::codecs::json()};

    const auto heard_text = [&server] {
        const std::optional<Value> got = server.heard().timeout(patience).get();

        return got && got->string() != nullptr ? *got->string() : std::string{"?"};
    };

    // Too long for a frame: the stand-in goes; what fits goes itself.
    client.said(Value{std::string(widest_frame, 'x')}, Value{"za-duzo"}).timeout(patience).get();

    SAME(heard_text(), std::string{"za-duzo"});

    client.said(Value{"krotko"}, Value{"za-duzo"}).timeout(patience).get();

    SAME(heard_text(), std::string{"krotko"});

    // Nobody reads, so the big frames stay in the queue. A newer message of the same kind takes the
    // place of the waiting one and goes after what was said in between; the older one's promise is
    // kept when the newer goes out.
    const std::string big(widest_frame - 16, 'y');

    for (int each = 0; each < 4; ++each) static_cast<void>(client.said(Value{big}));

    talcite::Promise<void> first = client.said(Value{"stan-1"}, Value{"za-duzo"}, "stan");

    static_cast<void>(client.said(Value{"pomiedzy"}, Value{"za-duzo"}));

    talcite::Promise<void> second = client.said(Value{"stan-2"}, Value{"za-duzo"}, "stan");

    for (int each = 0; each < 4; ++each) SAME(heard_text().size(), big.size());

    SAME(heard_text(), std::string{"pomiedzy"});
    SAME(heard_text(), std::string{"stan-2"});

    std::move(first).timeout(patience).get();
    std::move(second).timeout(patience).get();
}

// A daemon stood in by the trial: a listener in place of the socket and answers by hand, so we see
// what `Link` does with an answer without a result and with a flood of events the real daemon would
// not send.
TRIAL("Talk with the daemon: an answer without a result is a refusal, and at most a thousand events wait") {
    const stdfs::path runtime = nooked("twa-rozmowa-podstawiona");

    const talcite::net::Listener gate{talcite::net::Address::local(talcite::fs::to_string(socket_in(runtime)))};

    auto meeting = gate.accept(patience);

    const std::optional<Link> link = Link::reached(runtime, twa::codecs::json()).timeout(patience).get();

    OUGHT(link.has_value());

    if (!link) return;

    Talk daemon{std::move(meeting).get(), twa::codecs::json()};

    // A thousand and one events before anyone asks: the oldest one is dropped.
    std::optional<talcite::Promise<void>> last;

    for (int each = 0; each < 1001; ++each)
        last.emplace(daemon.said(Value{Object{{"event", Value{"tick"}}, {"n", Value{each}}}}));

    std::move(*last).timeout(patience).get();

    // The question after the events: when the answer comes, the events already lie in the queue.
    auto asking = link->asked("hello");

    const std::optional<Value> question = daemon.heard().timeout(patience).get();

    OUGHT(question.has_value());

    const Value* number = question ? talcite::json::member(*question, "id") : nullptr;

    OUGHT(number != nullptr && question && text(talcite::json::member(*question, "ask")) == "hello");

    // An answer without a result and without a reason is the refusal `bad`; one with someone else's
    // number is skipped.
    daemon.said(Value{Object{{"re", Value{std::int64_t{999}}}, {"ok", Value{Object{}}}}}).timeout(patience).get();
    daemon.said(Value{Object{{"re", number != nullptr ? *number : Value{}}}}).timeout(patience).get();

    const Answer answer = std::move(asking).timeout(patience).get();

    OUGHT(!answer.ok.has_value());
    SAME(answer.error, std::string{"bad"});

    const Value first = link->told().timeout(patience).get();

    OUGHT(talcite::json::member(first, "n") != nullptr && *talcite::json::member(first, "n") == Value{1});

    // A message without an answer number and without an event goes nowhere.
    daemon.said(Value{Object{{"coś", Value{1}}}}).timeout(patience).get();

    int counted = 1;

    for (; counted < 1000; ++counted) {
        const Value next = link->told().timeout(patience).get();

        if (talcite::json::member(next, "n") == nullptr || *talcite::json::member(next, "n") != Value{counted + 1}) break;
    }

    SAME(counted, 1000);

    // The end of the talk on the daemon's side: whoever waits for an event and whoever asked without
    // an answer get a refusal.
    auto waiting = link->told();
    auto pending = link->asked("list");

    OUGHT(daemon.heard().timeout(patience).get().has_value());

    daemon.close();

    OUGHT(refused(std::move(waiting)));
    OUGHT(refused(std::move(pending)));
}

// --- Daemon ---------------------------------------------------------------------------------------

TRIAL("Daemon: greeting, a second copy stops at the lock, ending on request") {
    const stdfs::path root = nooked("twa-demon-blokada");
    const Place place = placed(root);

    Running one{place};

    const Link link = linked(place.runtime);

    const Answer hello = ask(link, "hello");

    OUGHT(hello.ok.has_value() && hello.error.empty());
    OUGHT(at(hello, "version") != nullptr && *at(hello, "version") == Value{talk_version});

    // A second copy: the lock is taken, it ends at once, and the first one still answers.
    OUGHT(served(place, twa::codecs::json(), brisk) == Ending::already);
    OUGHT(ask(link, "hello").ok.has_value());

    const Answer bye = ask(link, "quit");

    OUGHT(bye.ok.has_value());
    OUGHT(one.over(5s));
    OUGHT(one.ended() == Ending::finished);

    // After the end: the socket is gone, the talk refuses, and the lock is free for the next copy.
    // The socket file goes with the last handle, and the last one is released by an accept that ends
    // in the pool, a moment after the daemon ends, so here we wait for it.
    const auto until = std::chrono::steady_clock::now() + 5s;

    while (stdfs::exists(socket_in(place.runtime)) && std::chrono::steady_clock::now() < until)
        std::this_thread::sleep_for(10ms);

    OUGHT(!stdfs::exists(socket_in(place.runtime)));
    THREW(link.told().timeout(patience).get());
    THREW(link.asked("hello").timeout(patience).get());

    Running two{place};
    const Link again = linked(place.runtime);

    OUGHT(ask(again, "quit").ok.has_value());
    OUGHT(two.over(5s));
}

TRIAL("Daemon: an invitation through the talk — key, state, an event for the other client, and the record") {
    const stdfs::path root = nooked("twa-demon-zaproszenia");
    const Place place = placed(root);

    {
        Running one{place};

        const Link mine = linked(place.runtime);
        const Link other = linked(place.runtime);

        // The second client is already at the daemon before the change.
        OUGHT(ask(other, "hello").ok.has_value());
        OUGHT(ask(mine, "hello").ok.has_value());

        const Answer made = ask(mine, "invite", Object{{"proposal", described(proposal(root))}});

        OUGHT(made.ok.has_value());

        const std::optional<Key> key = heard(text(at(made, "key")));

        OUGHT(key.has_value() && key->word.size() == 15);

        const std::optional<Invitation> invitation =
            at(made, "invitation") != nullptr ? understood(*at(made, "invitation")) : std::nullopt;

        OUGHT(invitation.has_value());

        if (!invitation || !key) return;

        SAME(invitation->name, std::string{"Dla Ani"});
        OUGHT(invitation->scope == std::vector<stdfs::path>{root / "filmy"});
        OUGHT(invitation->key.label == key->label);
        OUGHT(invitation->key.word.empty());
        SAME(state_of(made), std::string{"active"});

        // Both get the event, including the one who made the change.
        for (const Link* each : {&other, &mine}) {
            const Value event = each->told().timeout(patience).get();

            SAME(text(talcite::json::member(event, "event")), std::string{"invitations"});

            const Value* list = talcite::json::member(event, "invitations");

            OUGHT(list != nullptr && list->array() != nullptr && list->array()->size() == 1);
        }

        const Answer listed = ask(other, "list");
        const Value* list = at(listed, "invitations");

        OUGHT(list != nullptr && list->array() != nullptr && list->array()->size() == 1);
        OUGHT(list != nullptr && list->array() != nullptr && !list->array()->empty() &&
              text(talcite::json::member(list->array()->front(), "state")) == "active");

        SAME(text(at(ask(other, "key", about(invitation->id)), "key")), spelled(*key));

        SAME(state_of(ask(mine, "pause", about(invitation->id))), std::string{"paused"});
        SAME(state_of(ask(mine, "resume", about(invitation->id))), std::string{"active"});

        Object past = about(invitation->id);

        past.push_back(Member{"until", Value{std::int64_t{1000}}});

        SAME(state_of(ask(mine, "extend", past)), std::string{"expired"});

        Object endless = about(invitation->id);

        endless.push_back(Member{"until", Value{nullptr}});

        SAME(state_of(ask(mine, "extend", endless)), std::string{"active"});

        Object wrong = about(invitation->id);

        wrong.push_back(Member{"until", Value{"jutro"}});

        SAME(ask(mine, "extend", wrong).error, std::string{"bad"});
        SAME(ask(mine, "extend", about(invitation->id)).error, std::string{"bad"});

        // The log a page at a time; a negative start is malformed, an unknown invitation unknown.
        const Answer page = ask(mine, "invitation-log", about(invitation->id));
        const Value* lines = at(page, "log");

        OUGHT(lines != nullptr && lines->array() != nullptr && lines->array()->empty());
        const Value* logged = at(page, "logged");

        OUGHT(logged != nullptr && logged->integer() != nullptr && *logged->integer() == 0);

        Object before = about(invitation->id);

        before.push_back(Member{"from", Value{std::int64_t{-1}}});

        SAME(ask(mine, "invitation-log", before).error, std::string{"bad"});
        SAME(ask(mine, "invitation-log", about("nieznane")).error, std::string{"unknown"});

        SAME(state_of(ask(mine, "revoke", about(invitation->id))), std::string{"revoked"});

        // A revoked invitation stays revoked and no longer shows its word.
        SAME(ask(mine, "key", about(invitation->id)).error, std::string{"revoked"});
        SAME(ask(mine, "resume", about(invitation->id)).error, std::string{"revoked"});
        SAME(ask(mine, "extend", endless).error, std::string{"revoked"});

        OUGHT(ask(mine, "quit").ok.has_value());
        OUGHT(one.over(5s));
    }

    // On disk: revoked, without the word.
    const std::vector<Invitation> kept_ones = recalled(place.state, twa::codecs::json()).get();

    SAME(kept_ones.size(), std::size_t{1});
    OUGHT(!kept_ones.empty() && kept_ones.front().revoked && kept_ones.front().key.word.empty());

    // The next daemon reads the record; a forgotten invitation leaves the list and the disk.
    {
        Running two{place};
        const Link mine = linked(place.runtime);

        const Answer listed = ask(mine, "list");
        const Value* list = at(listed, "invitations");

        OUGHT(list != nullptr && list->array() != nullptr && list->array()->size() == 1);

        OUGHT(ask(mine, "forget", about(kept_ones.front().id)).ok.has_value());

        const Answer emptied = ask(mine, "list");
        const Value* after = at(emptied, "invitations");

        OUGHT(after != nullptr && after->array() != nullptr && after->array()->empty());

        SAME(ask(mine, "forget", about(kept_ones.front().id)).error, std::string{"unknown"});

        OUGHT(ask(mine, "quit").ok.has_value());
        OUGHT(two.over(5s));
    }

    OUGHT(recalled(place.state, twa::codecs::json()).get().empty());
}

TRIAL("Daemon: a question outside the protocol is refused, and the talk goes on") {
    const stdfs::path root = nooked("twa-demon-odmowy");
    const Place place = placed(root);

    Running one{place};

    const Link link = linked(place.runtime);

    SAME(ask(link, "fly").error, std::string{"unknown-ask"});
    SAME(ask(link, "invite").error, std::string{"bad"});
    SAME(ask(link, "invite", Object{{"proposal", Value{Object{{"name", Value{"bez zakresu"}}}}}}).error, std::string{"bad"});
    SAME(ask(link, "pause", about("nie-ma-takiego")).error, std::string{"unknown"});
    SAME(ask(link, "key").error, std::string{"unknown"});

    // Without a question, and not an object: a refusal with the number that came, or without one.
    std::optional<talcite::net::Stream> raw;

    for (int tries = 0; tries < 50 && !raw; ++tries) {
        try {
            raw = talcite::net::Stream::connect(
                      talcite::net::Address::local(talcite::fs::to_string(socket_in(place.runtime))), 2000ms)
                      .get();
        } catch (const std::exception&) {
            std::this_thread::sleep_for(20ms);
        }
    }

    OUGHT(raw.has_value());

    if (!raw) return;

    const Talk talk{*raw, twa::codecs::json()};

    talk.said(Value{Object{{"id", Value{7}}}}).get();

    const std::optional<Value> no_ask = talk.heard().timeout(patience).get();

    OUGHT(no_ask && talcite::json::member(*no_ask, "re") != nullptr && *talcite::json::member(*no_ask, "re") == Value{7});
    OUGHT(no_ask && text(talcite::json::member(*no_ask, "error")) == "bad");

    talk.said(Value{Array{Value{1}, Value{2}}}).get();

    const std::optional<Value> not_object = talk.heard().timeout(patience).get();

    OUGHT(not_object && talcite::json::member(*not_object, "re") != nullptr &&
          talcite::json::member(*not_object, "re")->type() == talcite::json::Type::null);
    OUGHT(not_object && text(talcite::json::member(*not_object, "error")) == "bad");

    OUGHT(ask(link, "hello").ok.has_value());

    // A frame over a mebibyte breaks this one talk; the daemon and the other clients stay.
    talcite::net::Stream greedy = talcite::net::Stream::connect(
                                      talcite::net::Address::local(talcite::fs::to_string(socket_in(place.runtime))), 2000ms)
                                      .get();

    greedy.write(talcite::Bytes{std::byte{0}, std::byte{0x20}, std::byte{0}, std::byte{0}}, 2000ms).get();

    OUGHT(greedy.read(16, 5000ms).get().empty());
    OUGHT(ask(link, "hello").ok.has_value());

    OUGHT(ask(link, "quit").ok.has_value());
    OUGHT(one.over(5s));
}

TRIAL("Daemon: ends after silence, but not while someone talks or an invitation is active") {
    const stdfs::path root = nooked("twa-demon-cisza");
    const Place place = placed(root);
    const Pace quick{std::chrono::milliseconds{300}, std::chrono::milliseconds{20}};

    {
        Running one{place, quick};

        Link link = linked(place.runtime);

        std::this_thread::sleep_for(700ms);

        OUGHT(!one.over(0ms));
        OUGHT(ask(link, "hello").ok.has_value());

        link.close();

        OUGHT(one.over(5s));
    }

    // An active invitation keeps the daemon up without clients; a paused one does not.
    kept(place.state, twa::codecs::json(), {fresh(proposal(root), {}, std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()))})
        .get();

    {
        Running two{place, quick};

        Link link = linked(place.runtime);

        const Answer listed = ask(link, "list");
        const Value* list = at(listed, "invitations");

        OUGHT(list != nullptr && list->array() != nullptr && list->array()->size() == 1);

        const std::string id =
            list != nullptr && list->array() != nullptr && !list->array()->empty()
                ? text(talcite::json::member(list->array()->front(), "id"))
                : std::string{};

        link.close();

        std::this_thread::sleep_for(700ms);

        OUGHT(!two.over(0ms));

        link = linked(place.runtime);

        SAME(state_of(ask(link, "pause", about(id))), std::string{"paused"});

        link.close();

        OUGHT(two.over(5s));
    }
}

#ifndef _WIN32

// An environment variable set for the time of one trial and restored afterwards.
class Varied {
public:
    // Sets the variable, remembering its previous value.
    Varied(const char* name, const std::string& value) : name_(name) {
        if (const char* was = std::getenv(name)) was_ = std::string{was};

        ::setenv(name, value.c_str(), 1);
    }

    // Restores the previous value, or removes the variable if it had none.
    ~Varied() {
        if (was_) ::setenv(name_, was_->c_str(), 1);
        else ::unsetenv(name_);
    }

    Varied(const Varied&) = delete;
    Varied& operator=(const Varied&) = delete;

private:
    const char* name_;
    std::optional<std::string> was_;
};

// Whether the condition comes true within `patience`, checking every 10 ms.
template <typename Fn>
bool eventually(Fn holds) {
    const auto until = std::chrono::steady_clock::now() + patience;

    while (!holds()) {
        if (std::chrono::steady_clock::now() >= until) return false;

        std::this_thread::sleep_for(10ms);
    }

    return true;
}

// The login start entry follows whether anything is active: it appears with an active invitation,
// goes away on pause and on revoke, and stays after a quit on request while the invitation still
// waits. An entry left by a previous daemon goes away at once when nothing is active.
TRIAL("Daemon: starts at login while something is active") {
    const stdfs::path root = nooked("twa-demon-logowanie");
    const Varied config{"XDG_CONFIG_HOME", talcite::fs::to_string(root / "config")};
    const stdfs::path entry = root / "config" / "autostart" / "twad.desktop";

    Place place = placed(root);

    place.again = daemon_in("/opt/twa");

    stdfs::create_directories(entry.parent_path());
    std::ofstream{entry} << "[Desktop Entry]\nExec=/stary/twad\n";

    std::string id;

    {
        Running one{place};

        const Link link = linked(place.runtime);

        OUGHT(eventually([&entry] { return !stdfs::exists(entry); }));

        const Answer made = ask(link, "invite", Object{{"proposal", described(proposal(root))}});
        const Value* invitation = at(made, "invitation");

        id = invitation != nullptr ? text(talcite::json::member(*invitation, "id")) : std::string{};

        OUGHT(eventually([&entry] { return stdfs::exists(entry); }));

        std::ifstream input{entry, std::ios::binary};
        const std::string inside{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

        OUGHT(inside.find("Exec=/opt/twa/twad\n") != std::string::npos);

        OUGHT(state_of(ask(link, "pause", about(id))) == "paused");
        OUGHT(eventually([&entry] { return !stdfs::exists(entry); }));

        OUGHT(state_of(ask(link, "resume", about(id))) == "active");
        OUGHT(eventually([&entry] { return stdfs::exists(entry); }));

        OUGHT(ask(link, "quit").ok.has_value());
        OUGHT(one.over(5s));
    }

    OUGHT(stdfs::exists(entry));

    {
        Running two{place};

        const Link link = linked(place.runtime);

        OUGHT(state_of(ask(link, "revoke", about(id))) == "revoked");
        OUGHT(eventually([&entry] { return !stdfs::exists(entry); }));

        // An invitation that expires by itself, without any change: the entry goes away as time passes.
        Proposal brief = proposal(root);

        brief.limits.until = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()) + std::chrono::seconds{2};

        OUGHT(ask(link, "invite", Object{{"proposal", described(brief)}}).ok.has_value());
        OUGHT(eventually([&entry] { return stdfs::exists(entry); }));
        OUGHT(eventually([&entry] { return !stdfs::exists(entry); }));

        OUGHT(ask(link, "quit").ok.has_value());
        OUGHT(two.over(5s));
    }

    // Without a start command the daemon does not touch the entry at all.
    std::ofstream{entry} << "[Desktop Entry]\nExec=/obcy\n";

    {
        Running three{placed(root)};

        const Link link = linked(place.runtime);

        OUGHT(ask(link, "list").ok.has_value());
        OUGHT(ask(link, "quit").ok.has_value());
        OUGHT(three.over(5s));
    }

    OUGHT(stdfs::exists(entry));
}

// The setting from twa: off, the entry goes away despite an active invitation; on, it comes back.
// A daemon with the setting off from the start never writes the entry.
TRIAL("Daemon: the start-at-login setting changed in twa takes effect at once") {
    const stdfs::path root = nooked("twa-demon-ustawienie");
    const Varied config{"XDG_CONFIG_HOME", talcite::fs::to_string(root / "config")};
    const stdfs::path entry = root / "config" / "autostart" / "twad.desktop";

    Place place = placed(root);

    place.again = daemon_in("/opt/twa");

    {
        Running one{place};

        const Link link = linked(place.runtime);

        OUGHT(ask(link, "invite", Object{{"proposal", described(proposal(root))}}).ok.has_value());
        OUGHT(eventually([&entry] { return stdfs::exists(entry); }));

        SAME(ask(link, "autostart").error, std::string{"bad"});
        SAME(ask(link, "autostart", Object{{"on", Value{"tak"}}}).error, std::string{"bad"});

        const Answer off = ask(link, "autostart", Object{{"on", Value{false}}});
        const Value* said = at(off, "autostart");

        OUGHT(said != nullptr && said->boolean() != nullptr && !*said->boolean());
        OUGHT(eventually([&entry] { return !stdfs::exists(entry); }));

        OUGHT(ask(link, "autostart", Object{{"on", Value{true}}}).ok.has_value());
        OUGHT(eventually([&entry] { return stdfs::exists(entry); }));

        OUGHT(ask(link, "quit").ok.has_value());
        OUGHT(one.over(5s));
    }

    stdfs::remove(entry);

    place.autostart = false;

    {
        Running two{place};

        const Link link = linked(place.runtime);

        OUGHT(ask(link, "list").ok.has_value());

        // A loop turn right after the start would write the entry; a moment is enough to see it.
        std::this_thread::sleep_for(300ms);

        OUGHT(!stdfs::exists(entry));
        OUGHT(ask(link, "quit").ok.has_value());
        OUGHT(two.over(5s));
    }

    OUGHT(!stdfs::exists(entry));
}

// The real program: the runtime folder and the settings folder come from environment variables, as
// for every Linux user, only substituted.
TRIAL("Daemon: twa wakes the twad program, and refuses when it is missing or silent") {
    const stdfs::path root = nooked("twa-demon-program");
    const stdfs::path xdg = root / "xdg";

    stdfs::create_directories(xdg);
    stdfs::permissions(xdg, stdfs::perms::owner_all, stdfs::perm_options::replace);

    const stdfs::path runtime = xdg / "twa";

    talcite::Command daemon;

    daemon.program = TWA_DAEMON;
    daemon.where = root;
    daemon.environment = {talcite::Variable{"XDG_RUNTIME_DIR", talcite::fs::to_string(xdg)},
                          talcite::Variable{"XDG_CONFIG_HOME", talcite::fs::to_string(root / "config")}};

    const Link link = Link::summoned(runtime, twa::codecs::json(), daemon, 5s).timeout(10s).get();

    OUGHT(ask(link, "hello").ok.has_value());

    // A second call finds the daemon and does not wake another.
    const Link again = Link::summoned(runtime, twa::codecs::json(), daemon, 5s).timeout(10s).get();

    OUGHT(ask(again, "hello").ok.has_value());

    OUGHT(ask(link, "quit").ok.has_value());

    const auto until = std::chrono::steady_clock::now() + 5s;

    while (stdfs::exists(socket_in(runtime)) && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(20ms);

    OUGHT(!stdfs::exists(socket_in(runtime)));
    OUGHT(stdfs::exists(root / "config" / "twa"));

    // No program: refused at once; a program that does not listen: refused after the patience.
    talcite::Command missing = daemon;

    missing.program = root / "nie-ma-takiego";

    THREW(Link::summoned(runtime, twa::codecs::json(), missing, 1s).timeout(patience).get());

    talcite::Command silent = daemon;

    silent.program = "/bin/true";

    const auto started = std::chrono::steady_clock::now();

    THREW(Link::summoned(runtime, twa::codecs::json(), silent, 300ms).timeout(patience).get());

    // Refused after the patience, not after the trial's deadline.
    const auto waited_for = std::chrono::steady_clock::now() - started;

    OUGHT(waited_for >= 300ms && waited_for < 3s);

    // While nobody answers, the program is woken again at most once a second, not at every knock: a
    // copy woken while an old daemon still holds the lock ends at once, and more of them would not
    // help. Each start of this program leaves a line.
    const stdfs::path woken = root / "woken";

    talcite::Command counted = daemon;

    counted.program = "/bin/sh";
    counted.arguments = {"-c", "echo . >> \"$0\"", talcite::fs::to_string(woken)};

    THREW(Link::summoned(runtime, twa::codecs::json(), counted, 1500ms).timeout(patience).get());

    std::this_thread::sleep_for(200ms);

    std::ifstream lines{woken};
    const auto starts = std::count(std::istreambuf_iterator<char>{lines}, std::istreambuf_iterator<char>{}, '\n');

    OUGHT(starts >= 1 && starts <= 2);
}

// A daemon left running by the previous build answers the greeting with another version: twa asks
// it to quit and wakes the twad program next to it in its place, so the conversation goes on with a
// daemon that knows this build's requests. The old one is stood in by the trial: a listener at the
// daemon's address that greets without naming a version, answers the request to quit, and goes.
// Like the real one, it holds the lock a while after its address is gone (the real one saves and
// closes); the copy of ours woken meanwhile ends at the lock, so twa has to wake it again.
TRIAL("Daemon: one of another version is asked to quit, and ours takes its place") {
    const stdfs::path root = nooked("twa-demon-stary");
    const stdfs::path xdg = root / "xdg";

    stdfs::create_directories(xdg);
    stdfs::permissions(xdg, stdfs::perms::owner_all, stdfs::perm_options::replace);

    const stdfs::path runtime = xdg / "twa";

    stdfs::create_directories(runtime);

    std::vector<std::string> heard;

    // The stand-in listens before twa knocks, and answers on its own thread; a wait that runs out
    // ends the thread rather than the whole program.
    std::optional<talcite::Claim> lock = talcite::Claim::taken(lock_in(runtime)).get();

    OUGHT(lock.has_value());

    talcite::net::Listener gate{talcite::net::Address::local(talcite::fs::to_string(socket_in(runtime)))};

    std::thread old([&gate, &heard, &lock] {
        try {
            Talk talk{gate.accept(patience).get(), twa::codecs::json()};

            for (int each = 0; each < 2; ++each) {
                const std::optional<Value> question = talk.heard().timeout(patience).get();

                if (!question) break;

                const std::string ask = text(talcite::json::member(*question, "ask"));
                const Value* number = talcite::json::member(*question, "id");

                heard.push_back(ask);

                talk.said(Value{Object{{"re", number != nullptr ? *number : Value{}}, {"ok", Value{Object{}}}}}).timeout(patience).get();
            }

            talk.close();
            gate.close();

            std::this_thread::sleep_for(1500ms);
        } catch (const std::exception&) {
        }

        if (lock) lock->release();
    });

    talcite::Command daemon;

    daemon.program = TWA_DAEMON;
    daemon.where = root;
    daemon.environment = {talcite::Variable{"XDG_RUNTIME_DIR", talcite::fs::to_string(xdg)},
                          talcite::Variable{"XDG_CONFIG_HOME", talcite::fs::to_string(root / "config")}};

    talcite::Outcome<Link> got = Link::summoned(runtime, twa::codecs::json(), daemon, 5s).timeout(10s).outcome().get();

    old.join();

    SAME(heard, (std::vector<std::string>{"hello", "quit"}));
    OUGHT(got.ok());

    if (!got.ok()) return;

    const Link link = std::move(got).value();
    const Answer hello = ask(link, "hello");

    OUGHT(at(hello, "version") != nullptr && *at(hello, "version") == Value{talk_version});

    OUGHT(ask(link, "quit").ok.has_value());

    const auto until = std::chrono::steady_clock::now() + 5s;

    while (stdfs::exists(socket_in(runtime)) && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(20ms);

    // A daemon whose conversation breaks before it greets is let go too, and ours takes its place.
    talcite::net::Listener cut{talcite::net::Address::local(talcite::fs::to_string(socket_in(runtime)))};

    std::thread breaking([&cut] {
        try {
            Talk talk{cut.accept(patience).get(), twa::codecs::json()};

            (void)talk.heard().timeout(patience).get();

            talk.close();
            cut.close();
        } catch (const std::exception&) {
        }
    });

    talcite::Outcome<Link> again = Link::summoned(runtime, twa::codecs::json(), daemon, 5s).timeout(10s).outcome().get();

    breaking.join();

    OUGHT(again.ok());

    if (!again.ok()) return;

    const Link other = std::move(again).value();
    const Answer greeting = ask(other, "hello");

    OUGHT(at(greeting, "version") != nullptr && *at(greeting, "version") == Value{talk_version});

    OUGHT(ask(other, "quit").ok.has_value());

    const auto later = std::chrono::steady_clock::now() + 5s;

    while (stdfs::exists(socket_in(runtime)) && std::chrono::steady_clock::now() < later) std::this_thread::sleep_for(20ms);
}

// Someone else listens at the daemon's address: twa does not talk to it, since invitation keys go
// to the daemon. Only the administrator can become someone else, so without those rights the trial
// is skipped.
TRIAL("Talk with the daemon: someone else at the daemon's address — twa does not connect") {
    if (::geteuid() != 0) {
        std::cout << "        without administrator rights one cannot become another user, trial skipped\n";

        return;
    }

    const stdfs::path runtime = nooked("twa-rozmowa-obcy");
    const std::string path = talcite::fs::to_string(socket_in(runtime));

    ::chmod(talcite::fs::to_string(runtime).c_str(), 0777);

    const pid_t child = ::fork();

    if (child == 0) {
        if (::setgid(65534) != 0 || ::setuid(65534) != 0) ::_exit(3);

        // No trial output: the child holds no pipes that whoever started the trials waits on.
        for (const int one : {0, 1, 2}) ::close(one);

        const int one = ::socket(AF_UNIX, SOCK_STREAM, 0);

        sockaddr_un where{};

        where.sun_family = AF_UNIX;

        std::memcpy(where.sun_path, path.c_str(), path.size() + 1);

        if (::bind(one, reinterpret_cast<sockaddr*>(&where), sizeof where) != 0 || ::listen(one, 4) != 0) ::_exit(4);

        for (;;) {
            const int talk = ::accept(one, nullptr, nullptr);

            if (talk >= 0) ::close(talk);
        }
    }

    // The child always goes away, also when the trial fails halfway; otherwise it would hold the
    // trials' output.
    struct Ended {
        pid_t child;

        // Kills the child and reaps it.
        ~Ended() {
            ::kill(child, SIGKILL);

            int status = 0;

            ::waitpid(child, &status, 0);
        }
    } const ended{child};

    OUGHT(eventually([&path] { return stdfs::exists(path); }));
    OUGHT(!Link::reached(runtime, twa::codecs::json()).timeout(patience).get().has_value());
}

#endif

