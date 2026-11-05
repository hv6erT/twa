#include "giving.hpp"

#include <cstdint>
#include <fstream>
#include <stdexcept>
#include <system_error>
#include <thread>

#include "talcite/fs.hpp"
#include "twa/codecs.hpp"

#include "cipher.hpp"
#include "stage.hpp"

// Shared by the sharing trials: a daemon with a server on the loopback (`Giving`), a daemon that
// downloads (`Taker`), the system's ciphers, the program's agreement path and a film folder to
// share. The header's `refusal` waits for a promise and gives the refusal reason it ended with, and
// nothing else: another error comes back as "other trouble: ..." and a fulfillment as "no refusal".
namespace sharing {

namespace {

namespace stdfs = std::filesystem;

using namespace twa::share;
using namespace std::chrono_literals;

using talcite::json::Object;
using talcite::json::Value;

}

// The system's ciphers: CNG on Windows, OpenSSL elsewhere.
talcite::Seam<talcite::CipherProvider> ciphers() {
#ifdef _WIN32
    return talcite::Seam<talcite::CipherProvider>{talcite::adapters::cng::cipher()};
#else
    return talcite::Seam<talcite::CipherProvider>{talcite::adapters::openssl::cipher()};
#endif
}

// The program's agreement path over the system's ciphers, made once for all trials.
const std::shared_ptr<const Agreements>& agreed() {
    static const std::shared_ptr<const Agreements> made = paced(ciphers());

    return made;
}

// Writes a file, creating its folders; failures are left for the trial to notice.
void written(const stdfs::path& where, const std::string& what) {
    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << what;
}

// Content of `much` bytes in which every packet differs (an FNV-style sequence), so a reordered or
// lost packet cannot pass.
std::string ladder(std::size_t much) {
    std::string made(much, '\0');

    std::uint32_t state = 2166136261u;

    for (std::size_t at = 0; at < much; ++at) {
        state = state * 16777619u ^ static_cast<std::uint32_t>(at);
        made[at] = static_cast<char>(state >> 24);
    }

    return made;
}

// The bytes as a string, unchanged.
std::string text(const talcite::Bytes& got) { return std::string(reinterpret_cast<const char*>(got.data()), got.size()); }

// The string in a JSON value, or an empty one when the value is missing or not a string.
std::string text_of(const Value* one) { return one != nullptr && one->string() != nullptr ? *one->string() : std::string{}; }

// Starts a daemon on its own thread with what the trial gives it, and waits until it answers on
// its link; throws when it does not come up within `patience`.
Standing::Standing(Place place, std::optional<Serving> serving, std::optional<Taking> taking, Pace pace)
    : runtime_(place.runtime),
      ended_(std::async(std::launch::async, [place, serving, taking, pace] { return served(place, twa::codecs::json(), pace, serving, taking); })) {
    const auto until = std::chrono::steady_clock::now() + patience;

    while (!link_ && std::chrono::steady_clock::now() < until) {
        link_ = Link::reached(place.runtime, twa::codecs::json()).get();

        if (!link_) std::this_thread::sleep_for(20ms);
    }

    if (!link_) throw std::runtime_error("the daemon did not start");
}

// Asks the daemon to quit and waits for it, so that a trial does not hang.
Standing::~Standing() {
    try {
        if (link_) static_cast<void>(link_->asked("quit").timeout(patience).get());
    } catch (const std::exception&) {
    }

    static_cast<void>(ended_.wait_for(patience));
}

// Asks the daemon one question and waits for the answer at most `patience`.
Answer Standing::asked(std::string what, Object with) const {
    return link_->asked(std::move(what), std::move(with)).timeout(patience).get();
}

namespace {

// How a downloading daemon takes connections; with a beacon port, the beacon asks on that port on
// the loopback.
Taking taking_for(std::optional<std::uint16_t> beacon) {
    Taking how{agreed(), ciphers()};

    if (beacon) {
        how.beacon = *beacon;
        how.beacon_to = {talcite::net::Address::loopback(talcite::net::Family::four, *beacon)};
    }

    how.seeking = talcite::net::Patience{500};

    return how;
}

// How a sharing daemon serves on the loopback, with what the trial arranged.
Serving serving_for(const Arranged& arranged) {
    Serving how{agreed(), ciphers(), talcite::net::Address::loopback(talcite::net::Family::four, arranged.fixed)};

    how.beacon = arranged.beacon;
    how.porter = arranged.porter;
    how.limit = arranged.limit;
    how.scout = arranged.scout;

    return how;
}

}

// A sharing daemon with a server. What a trial can set beyond the usual (`Arranged`): a fixed port,
// a beacon, a router, the pause after a failed port opening, and whether the daemon also downloads,
// as twad runs in the program, which friends need.
Giving::Giving(const stdfs::path& root, Arranged arranged)
    : standing_{Place{root / "stan", root / "ulotny", std::nullopt}, serving_for(arranged),
                arranged.taking ? std::optional{taking_for(std::nullopt)} : std::nullopt, Pace{60'000ms, 20ms, arranged.retry, arranged.forsaken}} {
    const Answer hello = asked("hello");
    const Value* port = hello.ok ? talcite::json::member(*hello.ok, "port") : nullptr;
    const Value* beacon = hello.ok ? talcite::json::member(*hello.ok, "beacon") : nullptr;

    if (port == nullptr || port->integer() == nullptr) throw std::runtime_error("the daemon is not listening");

    where_ = talcite::net::Address::loopback(talcite::net::Family::four, static_cast<std::uint16_t>(*port->integer()));

    if (beacon != nullptr && beacon->integer() != nullptr) beacon_ = static_cast<std::uint16_t>(*beacon->integer());
}

// Asks the sharing daemon one question.
Answer Giving::asked(std::string what, Object with) const { return standing_.asked(std::move(what), std::move(with)); }

// A new invitation: its id and the key to give the receiving side.
std::pair<std::string, Key> Giving::invited(const Proposal& wanted) const {
    const Answer made = asked("invite", Object{{"proposal", described(wanted)}});

    const Value* invitation = made.ok ? talcite::json::member(*made.ok, "invitation") : nullptr;
    const std::optional<Key> key = made.ok ? heard(text_of(talcite::json::member(*made.ok, "key"))) : std::nullopt;

    if (invitation == nullptr || !key) throw std::runtime_error("the daemon did not invite");

    return {text_of(talcite::json::member(*invitation, "id")), *key};
}

// The invitation with this id as the daemon lists it, with its whole log asked for page by page
// (the list carries only the newest line), or nothing.
std::optional<Invitation> Giving::invitation(const std::string& id) const {
    const Answer listed = asked("list");
    const Value* list = listed.ok ? talcite::json::member(*listed.ok, "invitations") : nullptr;

    if (list == nullptr || list->array() == nullptr) return std::nullopt;

    for (const Value& each : *list->array()) {
        if (text_of(talcite::json::member(each, "id")) != id) continue;

        talcite::json::Array log;

        for (;;) {
            const Answer page = asked("invitation-log", Object{{"invitation", Value{id}}, {"from", Value{static_cast<std::int64_t>(log.size())}}});
            const Value* lines = page.ok ? talcite::json::member(*page.ok, "log") : nullptr;

            if (lines == nullptr || lines->array() == nullptr || lines->array()->empty()) break;

            log.insert(log.end(), lines->array()->begin(), lines->array()->end());
        }

        Value whole = each;

        *talcite::json::member(whole, "log") = Value{std::move(log)};

        return understood(whole);
    }

    return std::nullopt;
}

// Asks `what` about an invitation and gives its new state, or the daemon's error code.
std::string Giving::state(const std::string& what, const std::string& id) const {
    const Answer done = asked(what, Object{{"invitation", Value{id}}});
    const Value* invitation = done.ok ? talcite::json::member(*done.ok, "invitation") : nullptr;

    return invitation != nullptr ? text_of(talcite::json::member(*invitation, "state")) : done.error;
}

// A visit to this daemon with the key, as the given person.
talcite::Promise<Visit> Giving::visit(Key key, std::string person) const {
    return Visit::made(where_, std::move(key), std::move(person), agreed(), ciphers(), twa::codecs::json());
}

// A daemon that downloads, the receiving side, without a server.
Taker::Taker(const stdfs::path& root, std::optional<std::uint16_t> beacon, std::chrono::milliseconds retry, std::chrono::milliseconds forsaken)
    : standing_{Place{root / "stan", root / "ulotny", std::nullopt}, std::nullopt, taking_for(beacon), Pace{60'000ms, 20ms, retry, forsaken}} {}

// Asks the downloading daemon one question.
Answer Taker::asked(std::string what, Object with) const { return standing_.asked(std::move(what), std::move(with)); }

// A new order: its id, or the daemon's refusal prefixed with "refused: ".
std::string Taker::fetched(const Key& key, const std::string& reaches, const stdfs::path& library) const {
    const Answer made = asked("fetch", Object{{"key", Value{spelled(key)}},
                                              {"reaches", Value{reaches}},
                                              {"library", Value{talcite::fs::stored(library)}}});

    const Value* fetch = made.ok ? talcite::json::member(*made.ok, "fetch") : nullptr;

    return fetch != nullptr ? text_of(talcite::json::member(*fetch, "id")) : "refused: " + made.error;
}

// The order as the daemon's answers show it (with stage and progress), or nothing.
std::optional<Value> Taker::fetch(const std::string& id) const {
    const Answer listed = asked("fetches");
    const Value* list = listed.ok ? talcite::json::member(*listed.ok, "fetches") : nullptr;

    if (list == nullptr || list->array() == nullptr) return std::nullopt;

    for (const Value& each : *list->array())
        if (text_of(talcite::json::member(each, "id")) == id) return each;

    return std::nullopt;
}

// The order's stage, or "none" when there is no such order.
std::string Taker::stage(const std::string& id) const {
    const std::optional<Value> one = fetch(id);

    return one ? text_of(talcite::json::member(*one, "stage")) : std::string{"none"};
}

// Waits until the order reaches the stage, at most `patience` times `times`.
bool Taker::reached(const std::string& id, const std::string& wanted, int times) const {
    const auto until = std::chrono::steady_clock::now() + patience * times;

    while (std::chrono::steady_clock::now() < until) {
        if (stage(id) == wanted) return true;

        std::this_thread::sleep_for(20ms);
    }

    return stage(id) == wanted;
}

// A film folder with what should be shared and what must not be: a note, history, a partial
// download and, outside Windows, links to a secret folder and file.
Film filmed(const std::string& name) {
    const stdfs::path root = nooked(name);
    const stdfs::path folder = root / "filmy" / "Heat (1995)";

    Film made{root, folder, ladder(2'500'000), "1\n00:00:01,000 --> 00:00:02,000\nHeat\n"};

    written(folder / "Heat.mkv", made.video);
    written(folder / "Heat.srt", made.subtitles);
    written(folder / "notatka.txt", "nie do udostępnienia");
    written(folder / ".twa" / "history" / "00000001.json", "{}");
    written(folder / ".Heat.mkv.a1B2c3.part", "w toku");
    written(root / "tajne" / "Sekret.mkv", "cudza treść");

#ifndef _WIN32
    std::error_code why;

    stdfs::create_directory_symlink(root / "tajne", folder / "obce", why);
    stdfs::create_symlink(root / "tajne" / "Sekret.mkv", folder / talcite::fs::from_string("Skrót.mkv"), why);
#endif

    return made;
}

// A proposal sharing the film's folder with the usual media.
Proposal proposed_for(const Film& film, Limits limits) {
    return Proposal{"Dla Ani", {film.folder}, usual_media(), limits, Alphabet::mixed};
}

}
