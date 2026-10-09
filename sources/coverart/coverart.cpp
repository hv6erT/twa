#include "coverart/coverart.hpp"

#include <exception>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kit/kit.hpp"

// **Źródło Cover Art Archive** (L12c) — okładki albumów po numerze MusicBrainz, poza rdzeniem twa, na szwie
// `Fetcher`. Nie szuka i nie opisuje: zna kartę, która niesie numer grupy wydań albo wydania
// (`knows`, `pictures`), i daje jej okładkę (`poster`) — przednią, w miniaturze 500 pikseli, którą archiwum trzyma
// gotową. Obrazy leżą w Internet Archive; archiwum odsyła tam przekierowaniem, które idzie za klientem
// HTTP. Licencji okładek archiwum nie podaje, więc okładka idzie tylko do biblioteki człowieka.
namespace twa::sources::coverart {

namespace {

using kit::broken;
using shelf::Candidate;
using shelf::Card;
using shelf::Kind;
using shelf::Tongue;

constexpr std::string_view host = "coverartarchive.org";

// Ścieżka okładki: grupa wydań, gdy karta ją zna (okładka wybrana dla całej grupy), inaczej wydanie.
std::string path_of(const Card& one) {
    if (const std::string* group = kit::known_as(one, "musicbrainzreleasegroup")) return "/release-group/" + kit::encoded(*group);

    if (const std::string* release = kit::known_as(one, "musicbrainzalbum")) return "/release/" + kit::encoded(*release);

    return {};
}

class Coverart : public shelf::Source {
public:
    Coverart(talcite::Seam<shelf::Fetcher> fetcher, Setting setting)
        : queue_(std::move(fetcher), kit::Pace{setting.together, setting.attempts, setting.pause}) {}

    [[nodiscard]] std::string_view name() const override { return "Cover Art Archive"; }

    [[nodiscard]] std::string_view id() const override { return "coverart"; }

    [[nodiscard]] std::string address(const Card& one) const override {
        const std::string path = path_of(one);

        return path.empty() ? std::string{} : "https://coverartarchive.org" + path;
    }

    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::album; }

    [[nodiscard]] bool knows(const Card& one) const override { return one.identity.kind == Kind::album && !path_of(one).empty(); }

    [[nodiscard]] bool pictures(const Card& one) const override { return knows(one); }

    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(shelf::Identity, Tongue) override {
        return talcite::Promise<std::vector<Candidate>>{[](auto resolve, auto) { resolve(std::vector<Candidate>{}); }};
    }

    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        return talcite::Promise<Card>{[card = std::move(one.card)](auto resolve, auto) mutable { resolve(std::move(card)); }};
    }

    // Okładka przednia; 404 to brak okładki u archiwum, a nie zepsuta rozmowa — tak samo mówi odmowa.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate one) override {
        const std::string path = path_of(one.card);

        if (path.empty())
            return talcite::Promise<talcite::Bytes>{[](auto, auto reject) {
                reject(std::make_exception_ptr(broken("The Cover Art Archive needs a MusicBrainz number.")));
            }};

        talcite::net::Request request = kit::requested(host, path + "/front-500");

        request.headers.clear();

        return queue_.pulled(std::move(request)).then([](talcite::net::Response got) {
            if (got.status == 404) throw broken("The Cover Art Archive has no cover for this album.");

            if (got.status != 200) throw broken("The Cover Art Archive answered " + std::to_string(got.status) + ".");

            return std::move(got.body);
        });
    }

private:
    kit::Queue queue_;
};

}

std::shared_ptr<shelf::Source> source(talcite::Seam<shelf::Fetcher> fetcher, Setting setting) {
    return std::make_shared<Coverart>(std::move(fetcher), setting);
}

}
