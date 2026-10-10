#include "coverart/coverart.hpp"

#include <exception>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kit/kit.hpp"

// The Cover Art Archive source: album covers by MusicBrainz number, outside the core of twa, behind
// the `Fetcher` seam. It neither searches nor describes: it knows a card that carries a release group
// or release number (`knows`, `pictures`) and gives it a cover (`poster`), the front one, as the
// 500-pixel thumbnail the archive keeps ready. The images live in the Internet Archive; the archive
// sends the client there with a redirect, which the HTTP client follows. The archive states no license
// for the covers, so a cover goes only into the user's own library.
namespace twa::sources::coverart {

namespace {

using kit::broken;
using shelf::Candidate;
using shelf::Card;
using shelf::Kind;
using shelf::Tongue;

constexpr std::string_view host = "coverartarchive.org";

// The cover's path at the archive: the release group when the card knows it (the cover chosen for the
// whole group), otherwise the release. Empty when the card has neither number.
std::string path_of(const Card& one) {
    if (const std::string* group = kit::known_as(one, "musicbrainzreleasegroup")) return "/release-group/" + kit::encoded(*group);

    if (const std::string* release = kit::known_as(one, "musicbrainzalbum")) return "/release/" + kit::encoded(*release);

    return {};
}

class Coverart : public shelf::Source {
public:
    Coverart(talcite::Seam<shelf::Fetcher> fetcher, Setting setting)
        : queue_(std::move(fetcher), kit::Pace{setting.together, setting.attempts, setting.pause}) {}

    // The source's name as the user sees it.
    [[nodiscard]] std::string_view name() const override { return "Cover Art Archive"; }

    // The source's identifier in the settings.
    [[nodiscard]] std::string_view id() const override { return "coverart"; }

    // The address of the card's cover listing at the archive, or empty when the card has no number.
    [[nodiscard]] std::string address(const Card& one) const override {
        const std::string path = path_of(one);

        return path.empty() ? std::string{} : "https://coverartarchive.org" + path;
    }

    // The archive holds covers for albums only.
    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::album; }

    // An album card is known when it carries a release group or release number.
    [[nodiscard]] bool knows(const Card& one) const override { return one.identity.kind == Kind::album && !path_of(one).empty(); }

    // The source gives a picture for every card it knows.
    [[nodiscard]] bool pictures(const Card& one) const override { return knows(one); }

    // The archive is not searched: the result is always empty.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(shelf::Identity, Tongue) override {
        return talcite::Promise<std::vector<Candidate>>{[](auto resolve, auto) { resolve(std::vector<Candidate>{}); }};
    }

    // The archive adds no description: the candidate's card comes back unchanged.
    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        return talcite::Promise<Card>{[card = std::move(one.card)](auto resolve, auto) mutable { resolve(std::move(card)); }};
    }

    // Fetches the front cover. A 404 means the archive has no cover, not a broken exchange, and the
    // rejection says so.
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

// Creates the Cover Art Archive source, which fetches through `fetcher` at the pace from `setting`.
std::shared_ptr<shelf::Source> source(talcite::Seam<shelf::Fetcher> fetcher, Setting setting) {
    return std::make_shared<Coverart>(std::move(fetcher), setting);
}

}
