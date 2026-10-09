#include "giving.hpp"

#include <fstream>
#include <stdexcept>
#include <system_error>
#include <thread>

#include "talcite/fs.hpp"
#include "twa/codecs.hpp"

#include "cipher.hpp"
#include "stage.hpp"

namespace sharing {

namespace {

namespace stdfs = std::filesystem;

using namespace twa::share;
using namespace std::chrono_literals;

using talcite::json::Object;
using talcite::json::Value;

}

talcite::Seam<talcite::CipherProvider> ciphers() {
#ifdef _WIN32
    return talcite::Seam<talcite::CipherProvider>{talcite::adapters::cng::cipher()};
#else
    return talcite::Seam<talcite::CipherProvider>{talcite::adapters::openssl::cipher()};
#endif
}

const std::shared_ptr<const Agreements>& agreed() {
    static const std::shared_ptr<const Agreements> made = paced(ciphers());

    return made;
}

void written(const stdfs::path& where, const std::string& what) {
    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << what;
}

std::string ladder(std::size_t much) {
    std::string made(much, '\0');

    std::uint32_t state = 2166136261u;

    for (std::size_t at = 0; at < much; ++at) {
        state = state * 16777619u ^ static_cast<std::uint32_t>(at);
        made[at] = static_cast<char>(state >> 24);
    }

    return made;
}

std::string text(const talcite::Bytes& got) { return std::string(reinterpret_cast<const char*>(got.data()), got.size()); }

std::string text_of(const Value* one) { return one != nullptr && one->string() != nullptr ? *one->string() : std::string{}; }

Standing::Standing(Place place, std::optional<Serving> serving, std::optional<Taking> taking, std::chrono::milliseconds retry)
    : runtime_(place.runtime),
      ended_(std::async(std::launch::async, [place, serving, taking, retry] {
          return served(place, twa::codecs::json(), Pace{60'000ms, 20ms, retry}, serving, taking);
      })) {
    const auto until = std::chrono::steady_clock::now() + patience;

    while (!link_ && std::chrono::steady_clock::now() < until) {
        link_ = Link::reached(place.runtime, twa::codecs::json()).await();

        if (!link_) std::this_thread::sleep_for(20ms);
    }

    if (!link_) throw std::runtime_error("demon nie wstał");
}

Standing::~Standing() {
    try {
        if (link_) static_cast<void>(link_->asked("quit").timeout(patience).await());
    } catch (const std::exception&) {
    }

    static_cast<void>(ended_.wait_for(patience));
}

Answer Standing::asked(std::string what, Object with) const {
    return link_->asked(std::move(what), std::move(with)).timeout(patience).await();
}

namespace {

Taking taking_for(std::optional<std::uint16_t> beacon) {
    Taking how{agreed(), ciphers()};

    if (beacon) {
        how.beacon = *beacon;
        how.beacon_to = {talcite::net::Address::loopback(talcite::net::Family::four, *beacon)};
    }

    how.seeking = talcite::net::Patience{500};

    return how;
}

Serving serving_for(const Arranged& arranged) {
    Serving how{agreed(), ciphers(), talcite::net::Address::loopback(talcite::net::Family::four, arranged.fixed)};

    how.beacon = arranged.beacon;
    how.porter = arranged.porter;

    return how;
}

}

Giving::Giving(const stdfs::path& root, Arranged arranged)
    : standing_{Place{root / "stan", root / "ulotny", std::nullopt}, serving_for(arranged),
                arranged.taking ? std::optional{taking_for(std::nullopt)} : std::nullopt, arranged.retry} {
    const Answer hello = asked("hello");
    const Value* port = hello.ok ? talcite::json::member(*hello.ok, "port") : nullptr;
    const Value* beacon = hello.ok ? talcite::json::member(*hello.ok, "beacon") : nullptr;

    if (port == nullptr || port->integer() == nullptr) throw std::runtime_error("demon nie słucha");

    where_ = talcite::net::Address::loopback(talcite::net::Family::four, static_cast<std::uint16_t>(*port->integer()));

    if (beacon != nullptr && beacon->integer() != nullptr) beacon_ = static_cast<std::uint16_t>(*beacon->integer());
}

Answer Giving::asked(std::string what, Object with) const { return standing_.asked(std::move(what), std::move(with)); }

std::pair<std::string, Code> Giving::invited(const Proposal& wanted) const {
    const Answer made = asked("invite", Object{{"proposal", described(wanted)}});

    const Value* invitation = made.ok ? talcite::json::member(*made.ok, "invitation") : nullptr;
    const std::optional<Code> code = made.ok ? heard(text_of(talcite::json::member(*made.ok, "code"))) : std::nullopt;

    if (invitation == nullptr || !code) throw std::runtime_error("demon nie zaprosił");

    return {text_of(talcite::json::member(*invitation, "id")), *code};
}

std::optional<Invitation> Giving::invitation(const std::string& id) const {
    const Answer listed = asked("list");
    const Value* list = listed.ok ? talcite::json::member(*listed.ok, "invitations") : nullptr;

    if (list == nullptr || list->array() == nullptr) return std::nullopt;

    for (const Value& each : *list->array())
        if (text_of(talcite::json::member(each, "id")) == id) return understood(each);

    return std::nullopt;
}

std::string Giving::state(const std::string& what, const std::string& id) const {
    const Answer done = asked(what, Object{{"invitation", Value{id}}});
    const Value* invitation = done.ok ? talcite::json::member(*done.ok, "invitation") : nullptr;

    return invitation != nullptr ? text_of(talcite::json::member(*invitation, "state")) : done.error;
}

talcite::Promise<Visit> Giving::visit(Code code, std::string person) const {
    return Visit::made(where_, std::move(code), std::move(person), agreed(), ciphers(), twa::codecs::json());
}

Taker::Taker(const stdfs::path& root, std::optional<std::uint16_t> beacon, std::chrono::milliseconds retry)
    : standing_{Place{root / "stan", root / "ulotny", std::nullopt}, std::nullopt, taking_for(beacon), retry} {}

Answer Taker::asked(std::string what, Object with) const { return standing_.asked(std::move(what), std::move(with)); }

std::string Taker::fetched(const Code& code, const std::string& reaches, const stdfs::path& library) const {
    const Answer made = asked("fetch", Object{{"code", Value{spelled(code)}},
                                              {"reaches", Value{reaches}},
                                              {"library", Value{talcite::fs::stored(library)}}});

    const Value* fetch = made.ok ? talcite::json::member(*made.ok, "fetch") : nullptr;

    return fetch != nullptr ? text_of(talcite::json::member(*fetch, "id")) : "odmowa: " + made.error;
}

std::optional<Value> Taker::fetch(const std::string& id) const {
    const Answer listed = asked("fetches");
    const Value* list = listed.ok ? talcite::json::member(*listed.ok, "fetches") : nullptr;

    if (list == nullptr || list->array() == nullptr) return std::nullopt;

    for (const Value& each : *list->array())
        if (text_of(talcite::json::member(each, "id")) == id) return each;

    return std::nullopt;
}

std::string Taker::stage(const std::string& id) const {
    const std::optional<Value> one = fetch(id);

    return one ? text_of(talcite::json::member(*one, "stage")) : std::string{"brak"};
}

bool Taker::reached(const std::string& id, const std::string& wanted, int times) const {
    const auto until = std::chrono::steady_clock::now() + patience * times;

    while (std::chrono::steady_clock::now() < until) {
        if (stage(id) == wanted) return true;

        std::this_thread::sleep_for(20ms);
    }

    return stage(id) == wanted;
}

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
    stdfs::create_symlink(root / "tajne" / "Sekret.mkv", folder / "Skrót.mkv", why);
#endif

    return made;
}

Proposal proposed_for(const Film& film, Limits limits) {
    return Proposal{"Dla Ani", {film.folder}, usual_media(), limits, Alphabet::mixed};
}

}
