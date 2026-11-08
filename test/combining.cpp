#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <cstddef>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/http.hpp"
#include "talcite/loop.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/menubar.hpp"
#include "talcite/menu.hpp"
#include "twa/carddialog.hpp"
#include "twa/panels.hpp"
#include "twa/preferences.hpp"
#include "twa/codecs.hpp"
#include "twa/shelf.hpp"
#include "twa/history.hpp"
#include "twa/match.hpp"
#include "twa/plan.hpp"
#include "twa/settings.hpp"
#include "twa/source.hpp"

#include "matchwords.hpp"
#include "kit/kit.hpp"
#include "pictures.hpp"
#include "searches.hpp"
#include "tmdb/tmdb.hpp"
#include "tvmaze/tvmaze.hpp"
#include "wikidata/wikidata.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// Recombining sources: a candidate's details are put together from several sources in the order
// from the settings (the leading one, those absorbed at merging, and those that fill in by ids), and
// each adds only what is missing. A hint says where it came from ("Sources:" with addresses), the
// poster comes from whoever has it, and each realm has its own list of sources. All on fake sources.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

using Ids = std::map<std::string, std::string>;

// A film card with a title, a year and ids.
Card carded(std::string title, std::optional<int> year, Ids ids) {
    Card made;

    made.identity.kind = Kind::movie;
    made.identity.title = std::move(title);
    made.identity.years.from = year;
    made.description.set(Trait::ids, std::move(ids));

    return made;
}

// A fake source: its details are the card given at construction; filling in gives the description
// given at construction when the card has the id `knowing`. `refusing` refuses everything. The
// address is "https://<id>/<number>".
class Scripted final : public Source {
public:
    // A fake source with this id and these answers.
    Scripted(std::string id, Card detail = {}, std::string knowing = {}, Description adding = {}, bool refusing = false)
        : id_(std::move(id)), detail_(std::move(detail)), knowing_(std::move(knowing)), adding_(std::move(adding)),
          refusing_(refusing) {}

    std::string poster_bytes;
    std::vector<Kind> kinds{Kind::movie};
    std::atomic<int> details{0};
    std::atomic<int> additions{0};
    std::atomic<int> posters{0};

    // The name, the same as the id.
    [[nodiscard]] std::string_view name() const override { return id_; }

    // The id given at construction.
    [[nodiscard]] std::string_view id() const override { return id_; }

    // Whether the kind is one of `kinds`.
    [[nodiscard]] bool suits(Kind kind) const override { return std::find(kinds.begin(), kinds.end(), kind) != kinds.end(); }

    // Finds nothing; these trials do not search.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        return talcite::ready(std::vector<Candidate>{});
    }

    // Counts the call and gives the card from construction, or refuses.
    [[nodiscard]] talcite::Promise<Card> detail_card(Candidate, Tongue) {
        ++details;

        if (refusing_) return refused<Card>();

        return talcite::ready(Card(detail_));
    }

    // The candidate with the card `detail_card` gives.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue tongue) override {
        return detail_card(one, tongue).then([one](Card made) mutable {
            one.card = std::move(made);

            return one;
        });
    }

    // Counts the call and gives `poster_bytes`, refusing when there are none.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        ++posters;

        if (poster_bytes.empty()) return refused<talcite::Bytes>();

        return talcite::ready(talcite::Bytes(talcite::bytes(poster_bytes)));
    }

    // Whether the card carries the id this source fills in by.
    [[nodiscard]] bool knows(const Card& one) const override {
        const Ids* ids = one.description.get<Ids>(Trait::ids);

        return !knowing_.empty() && ids != nullptr && ids->contains(knowing_);
    }

    // A source has a picture for exactly the cards it knows.
    [[nodiscard]] bool pictures(const Card& one) const override { return knows(one); }

    // Counts the call and gives the description from construction, or refuses.
    [[nodiscard]] talcite::Promise<Description> added(Card, Tongue) override {
        ++additions;

        if (refusing_) return refused<Description>();

        return talcite::ready(Description(adding_));
    }

    // "https://<id>/<number>" when the card has this source's id, otherwise empty.
    [[nodiscard]] std::string address(const Card& one) const override {
        const Ids* ids = one.description.get<Ids>(Trait::ids);

        if (ids == nullptr || !ids->contains(id_)) return {};

        return "https://" + id_ + "/" + ids->at(id_);
    }

private:
    // A promise that rejects at once.
    template <typename T>
    static talcite::Promise<T> refused() {
        return talcite::failed<T>(std::make_exception_ptr(std::runtime_error{"The fake refuses."}));
    }

    std::string id_;
    Card detail_;
    std::string knowing_;
    Description adding_;
    bool refusing_;
};

// A search over these sources, in this order.
Search ordered(std::vector<std::shared_ptr<Scripted>> these) {
    Search made;

    for (const std::shared_ptr<Scripted>& one : these) made.sources.emplace_back(one);

    return made;
}

// A candidate for Heat (1995) from the leading source, with the ids it absorbed in `also`.
Candidate leading(std::string source, std::string id, std::vector<std::string> also = {}) {
    Candidate made;

    made.card = carded("Heat", 1995, {{source, id}});
    made.source = std::move(source);
    made.id = std::move(id);
    made.also = std::move(also);

    return made;
}

// A description with a single trait.
Description told(Trait trait, Value value) {
    Description made;

    made.set(trait, std::move(value));

    return made;
}

}

TRIAL("Recombination: the leading source wins, absorbed and filling sources add what is missing in the settings order") {
    Card first = carded("Gorączka", 1995, {{"pierwsze", "1"}, {"imdb", "tt0113277"}});

    first.description.set(Trait::tagline, std::string{"z pierwszego"});

    Card second = carded("Heat", 1995, {{"drugie", "7"}});

    second.description.set(Trait::tagline, std::string{"z drugiego"});
    second.description.set(Trait::outline, std::string{"zarys z drugiego"});
    second.identity.by = "Michael Mann";

    Description third = told(Trait::outline, std::string{"zarys z trzeciego"});

    third.set(Trait::director, std::vector<std::string>{"Michael Mann"});

    const auto one = std::make_shared<Scripted>("pierwsze", first);
    const auto two = std::make_shared<Scripted>("drugie", second);
    const auto three = std::make_shared<Scripted>("trzecie", Card{}, "imdb", third);

    const Candidate made = detailed(ordered({one, two, three}), leading("pierwsze", "1", {"drugie:7"})).get();

    SAME(made.card.identity.title, std::string{"Gorączka"});
    SAME(one->details.load(), 1);
    SAME(made.card.identity.by, std::string{"Michael Mann"});
    SAME(*made.card.description.get<std::string>(Trait::tagline), std::string{"z pierwszego"});
    SAME(*made.card.description.get<std::string>(Trait::outline), std::string{"zarys z drugiego"});
    SAME(*made.card.description.get<std::vector<std::string>>(Trait::director), std::vector<std::string>{"Michael Mann"});
    SAME(*made.card.description.get<Ids>(Trait::ids), (Ids{{"pierwsze", "1"}, {"imdb", "tt0113277"}, {"drugie", "7"}}));
    SAME(made.filled, std::vector<std::string>{"trzecie"});
    SAME(two->details.load(), 1);
    SAME(three->additions.load(), 1);

    // With the filling source before the absorbed one in the settings, the outline is its.
    const Candidate back = detailed(ordered({one, three, two}), leading("pierwsze", "1", {"drugie:7"})).get();

    SAME(*back.card.description.get<std::string>(Trait::outline), std::string{"zarys z trzeciego"});
}

// A filling source is asked about the card only after the leading source's details, since only
// they carry the ids by which the card is known. A source off the list does not answer at all, even
// though the candidate absorbed it.
TRIAL("Recombination: a filling source knows the card from the leading details, a disabled one does not answer") {
    const auto one = std::make_shared<Scripted>("pierwsze", carded("Heat", 1995, {{"pierwsze", "1"}, {"imdb", "tt0113277"}}));
    const auto three = std::make_shared<Scripted>("trzecie", Card{}, "imdb", told(Trait::tagline, std::string{"z trzeciego"}));

    const Candidate made = detailed(ordered({one, three}), leading("pierwsze", "1", {"drugie:7"})).get();

    SAME(*made.card.description.get<std::string>(Trait::tagline), std::string{"z trzeciego"});
    SAME(made.filled, std::vector<std::string>{"trzecie"});
    SAME(made.also, std::vector<std::string>{"drugie:7"});
}

// A leading source that knows its own card by its own id does not fill in for itself.
TRIAL("Recombination: the leading source does not fill in for itself") {
    const auto one = std::make_shared<Scripted>("pierwsze", carded("Heat", 1995, {{"pierwsze", "1"}}), "pierwsze",
                                                told(Trait::tagline, std::string{"od siebie"}));

    const Candidate made = detailed(ordered({one}), leading("pierwsze", "1")).get();

    SAME(one->additions.load(), 0);
    OUGHT(made.filled.empty());
}

// A filling source that only repeated what the card already had is not listed among the sources:
// nothing on the card is its.
TRIAL("Recombination: a refusing filler does not spoil the card, an empty or repeating one is not listed") {
    const auto one = std::make_shared<Scripted>("pierwsze", carded("Heat", 1995, {{"pierwsze", "1"}, {"imdb", "x"}}));
    const auto refusing = std::make_shared<Scripted>("odmowa", Card{}, "imdb", Description{}, true);
    const auto empty = std::make_shared<Scripted>("pusty", Card{}, "imdb");
    const auto late = std::make_shared<Scripted>("spóźniony", Card{}, "imdb", told(Trait::ids, Ids{{"pierwsze", "1"}}));
    const auto absorbed = std::make_shared<Scripted>("drugie", Card{}, "", Description{}, true);

    const Candidate made = detailed(ordered({one, refusing, empty, late, absorbed}), leading("pierwsze", "1", {"drugie:7"})).get();

    SAME(made.card.identity.title, std::string{"Heat"});
    OUGHT(made.filled.empty());
    SAME(refusing->additions.load(), 1);
    SAME(empty->additions.load(), 1);
    SAME(late->additions.load(), 1);
    SAME(absorbed->details.load(), 1);
}

TRIAL("Recombination: a refusing leading source refuses the details, and the fillers are not asked") {
    const auto one = std::make_shared<Scripted>("pierwsze", Card{}, "", Description{}, true);
    const auto three = std::make_shared<Scripted>("trzecie", Card{}, "pierwsze", told(Trait::tagline, std::string{"x"}));

    THREW(detailed(ordered({one, three}), leading("pierwsze", "1")).get());

    SAME(three->additions.load(), 0);
}

TRIAL("Recombination: the identity gains the artist and years, the end year only with the same start") {
    Card into = carded("Fargo", std::nullopt, {});

    Card from = carded("Fargo", 2014, {});

    from.identity.years.to = 2024;
    from.identity.by = "Noah Hawley";

    completed(into, from);

    SAME(into.identity.title, std::string{"Fargo"});
    SAME(into.identity.by, std::string{"Noah Hawley"});
    OUGHT(into.identity.years.from == 2014 && into.identity.years.to == 2024);

    Card started = carded("Fargo", 2014, {});
    Card other = carded("Fargo", 1996, {});

    other.identity.years.to = 1997;

    completed(started, other);

    OUGHT(started.identity.years.from == 2014 && !started.identity.years.to);

    Card same_start = carded("Fargo", 2014, {});

    completed(same_start, from);

    OUGHT(same_start.identity.years.to == 2024);

    Card named = carded("Fargo", 2014, {});

    named.identity.by = "ktoś";

    completed(named, from);

    SAME(named.identity.by, std::string{"ktoś"});
}

TRIAL("Sources: leading, absorbed and filling, each once, with an address; a source off the list is absent") {
    const auto one = std::make_shared<Scripted>("pierwsze");
    const auto two = std::make_shared<Scripted>("drugie");
    const auto three = std::make_shared<Scripted>("trzecie");

    Candidate made = leading("pierwsze", "1", {"drugie:7", "wyłączone:3"});

    made.card.description.set(Trait::ids, Ids{{"pierwsze", "1"}, {"drugie", "7"}});
    made.filled = {"trzecie", "drugie"};

    SAME(origins(ordered({one, two, three}), made),
         (std::vector<Origin>{{"pierwsze", "https://pierwsze/1"}, {"drugie", "https://drugie/7"}, {"trzecie", ""}}));

    const twa::Lang& said = twa::Lang::instance();

    // Names from `Lang`, the address after the name, a source without an address by name alone.
    SAME(twa::ui::credited({{"tmdb", "https://www.themoviedb.org/movie/949"}, {"wikidata", ""}}, said),
         std::string{"Sources: TMDB https://www.themoviedb.org/movie/949 · Wikidata"});
    SAME(twa::ui::credited({}, said), std::string{});
}

TRIAL("Poster: from the source of its address, else from the first with a picture for the card, after a refusal the next") {
    const auto one = std::make_shared<Scripted>("pierwsze");
    const auto two = std::make_shared<Scripted>("drugie");
    const auto knowing = std::make_shared<Scripted>("zna", Card{}, "imdb");
    const auto refusing = std::make_shared<Scripted>("odmawia", Card{}, "imdb");

    two->poster_bytes = "z drugiego";
    knowing->poster_bytes = "ze znającego";

    Candidate lent = leading("pierwsze", "1");

    lent.poster = "/plakat.jpg";
    lent.pictured = "drugie";

    SAME(talcite::text(posted(ordered({one, two}), lent).get()), std::string{"z drugiego"});
    SAME(one->posters.load(), 0);

    Candidate bare = leading("pierwsze", "1");

    bare.card.description.set(Trait::ids, Ids{{"imdb", "tt0113277"}});

    SAME(talcite::text(posted(ordered({one, refusing, knowing}), bare).get()), std::string{"ze znającego"});
    SAME(refusing->posters.load(), 1);

    // A source that does not know the card is not asked for a poster.
    SAME(one->posters.load(), 0);

    THREW(posted(ordered({one, refusing}), bare).get());
}

// A source off the list (`Search::unlisted`) answers only for what the person pointed at with a
// link: the details, the address and the poster of such a candidate come from it, while a candidate
// it gave before it left the list gets nothing from it, and it is not asked.
TRIAL("Sources: a source off the list answers only for what a link pointed at") {
    const auto listed = std::make_shared<Scripted>("pierwsze");
    const auto aside = std::make_shared<Scripted>("poza", carded("Heat", 1995, {{"poza", "5"}}));

    aside->poster_bytes = "spoza listy";

    Search search = ordered({listed});

    search.unlisted.emplace_back(aside);

    Candidate before = leading("poza", "5");

    before.poster = "/plakat.jpg";

    OUGHT(source_named(search, "poza", false) == nullptr);
    THREW(detailed(search, before).get());
    OUGHT(!picturable(search, before));
    OUGHT(origins(search, before).empty());
    SAME(aside->details.load(), 0);
    SAME(aside->posters.load(), 0);

    Candidate pointed = before;

    pointed.pointed = true;

    OUGHT(source_named(search, "poza", true) != nullptr);
    OUGHT(source_named(search, "pierwsze", false) != nullptr);

    const Candidate got = detailed(search, pointed).get();

    SAME(got.card.identity.title, std::string{"Heat"});
    OUGHT(got.pointed);
    OUGHT(picturable(search, pointed));
    SAME(talcite::text(posted(search, pointed).get()), std::string{"spoza listy"});
    SAME(origins(search, pointed), (std::vector<Origin>{{"poza", "https://poza/5"}}));
    SAME(aside->details.load(), 1);
}

// Order is precedence: tidying up stops at the first source that decides, so the local base of IMDb,
// last on the list, answers only for what the network sources did not settle.
TRIAL("Settings: the film sources end with IMDb") {
    const twa::Settings settings;

    const auto films = settings.get<std::vector<std::string>>("metadata", "films");

    OUGHT(!films.empty());
    SAME(films.back(), std::string{"imdb"});
}

// Each realm asks the sources of its own list, in its order; books have none. The realm's other
// sources stand aside for links.
TRIAL("Settings: every realm has its own list of sources, books none, the rest stand aside for links") {
    twa::Settings settings;

    const auto film = std::make_shared<Scripted>("filmowe");
    const auto other = std::make_shared<Scripted>("drugie");

    settings.set("metadata", "films", std::vector<std::string>{"filmowe"});
    settings.set("metadata", "music", std::vector<std::string>{"drugie", "filmowe"});

    const std::vector<talcite::Seam<Source>> sources{talcite::Seam<Source>{film}, talcite::Seam<Source>{other}};

    const auto ids = [](const Search& one) {
        std::vector<std::string> made;

        for (const talcite::Seam<Source>& each : one.sources) made.emplace_back(each.provider().id());

        return made;
    };

    SAME(ids(twa::ui::searched(settings, sources, Realm::film)), std::vector<std::string>{"filmowe"});
    SAME(ids(twa::ui::searched(settings, sources, Realm::music)), (std::vector<std::string>{"drugie", "filmowe"}));
    OUGHT(twa::ui::searched(settings, sources, Realm::book).sources.empty());

    // The fake knows only films, so the options page does not offer it in the music list.
    OUGHT(twa::ui::serves(*film, Realm::film));
    OUGHT(!twa::ui::serves(*film, Realm::music));

    // The realm's sources the list leaves out stand aside for links; an empty list asks nobody,
    // links included.
    const auto aside = [](const Search& one) {
        std::vector<std::string> made;

        for (const talcite::Seam<Source>& each : one.unlisted) made.emplace_back(each.provider().id());

        return made;
    };

    SAME(aside(twa::ui::searched(settings, sources, Realm::film)), std::vector<std::string>{"drugie"});
    OUGHT(aside(twa::ui::searched(settings, sources, Realm::music)).empty());

    settings.set("metadata", "films", std::vector<std::string>{});

    OUGHT(twa::ui::searched(settings, sources, Realm::film).sources.empty());
    OUGHT(twa::ui::searched(settings, sources, Realm::film).unlisted.empty());
}

namespace {

// A fetcher that records the moment of every request.
class Clocked final : public Fetcher {
public:
    std::mutex guard;
    std::vector<std::chrono::steady_clock::time_point> asked;

    // The fetcher's name.
    [[nodiscard]] std::string_view name() const override { return "clocked"; }

    // Records the moment and answers 200 with no body.
    [[nodiscard]] talcite::Promise<talcite::net::Response> get(talcite::net::Request) override {
        {
            const std::lock_guard<std::mutex> held{guard};

            asked.push_back(std::chrono::steady_clock::now());
        }

        return talcite::run(talcite::io(), []() -> talcite::net::Response {
            talcite::net::Response made;

            made.status = 200;

            return made;
        });
    }
};

}

// MusicBrainz and ListenBrainz want one request per second: the queue keeps a gap between starts,
// also with several requests in flight at once.
TRIAL("Queue: a gap between requests, also with several at once") {
    const auto clock = std::make_shared<Clocked>();

    twa::sources::kit::Queue queue{talcite::Seam<Fetcher>{clock}, twa::sources::kit::Pace{4, 1, std::chrono::milliseconds{10}, std::chrono::milliseconds{60}}};

    std::vector<talcite::Promise<talcite::net::Response>> asked;

    for (int at = 0; at < 3; ++at) asked.push_back(queue.pulled(talcite::net::Request{}));

    for (talcite::Promise<talcite::net::Response>& one : asked) (void)std::move(one).get();

    const std::lock_guard<std::mutex> held{clock->guard};

    SAME(clock->asked.size(), std::size_t{3});

    for (std::size_t at = 1; at < clock->asked.size(); ++at) OUGHT(clock->asked[at] - clock->asked[at - 1] >= std::chrono::milliseconds{55});

    // Without a gap, all go at once.
    const auto free = std::make_shared<Clocked>();

    twa::sources::kit::Queue loose{talcite::Seam<Fetcher>{free}, twa::sources::kit::Pace{4, 1, std::chrono::milliseconds{10}}};

    std::vector<talcite::Promise<talcite::net::Response>> quick;

    for (int at = 0; at < 3; ++at) quick.push_back(loose.pulled(talcite::net::Request{}));

    for (talcite::Promise<talcite::net::Response>& one : quick) (void)std::move(one).get();

    OUGHT(free->asked.back() - free->asked.front() < std::chrono::milliseconds{50});
}

TRIAL("Addresses: TMDB by kind, TVmaze and Wikidata by their own number, empty without a number") {
    const talcite::Seam<Fetcher> web{std::make_shared<Clocked>()};

    const std::shared_ptr<Source> tmdb = twa::sources::tmdb::source(web, {}, {});
    const std::shared_ptr<Source> tvmaze = twa::sources::tvmaze::source(web, {});
    const std::shared_ptr<Source> wikidata = twa::sources::wikidata::source(web, {});

    Card film = carded("Heat", 1995, {{"tmdb", "949"}, {"wikidata", "Q496255"}});
    Card show = carded("Fargo", 2014, {{"tmdb", "60622"}, {"tvmaze", "1290"}});

    show.identity.kind = Kind::series;

    SAME(tmdb->address(film), std::string{"https://www.themoviedb.org/movie/949"});
    SAME(tmdb->address(show), std::string{"https://www.themoviedb.org/tv/60622"});
    SAME(tvmaze->address(show), std::string{"https://www.tvmaze.com/shows/1290"});
    SAME(wikidata->address(film), std::string{"https://www.wikidata.org/wiki/Q496255"});

    OUGHT(tvmaze->address(film).empty());
    OUGHT(wikidata->address(show).empty());
    OUGHT(tmdb->address(carded("Heat", 1995, {})).empty());
}

// The options page gets from the screen the list of sources for each realm: a film source does not
// appear in the music list, so confirming removes it from there, while it stays in the film list.
TRIAL("Options: a realm's list takes only sources that know that realm") {
    twa::Settings settings;

    talcite::Loop loop;

    const auto film = std::make_shared<Scripted>("filmowe");
    const auto both = std::make_shared<Scripted>("oba");

    const auto tune = std::make_shared<Scripted>("muzyczne");

    both->kinds = {Kind::movie, Kind::album};
    tune->kinds = {Kind::album, Kind::track};

    settings.set("metadata", "films", std::vector<std::string>{"filmowe", "muzyczne", "oba"});
    settings.set("metadata", "music", std::vector<std::string>{"filmowe", "oba", "muzyczne"});

    twa::ui::Panels one{settings, twa::codecs::Xml{},
                        {talcite::Seam<Source>{film}, talcite::Seam<Source>{both}, talcite::Seam<Source>{tune}}};

    (void)one.render({{0, 0}, {80, 24}});

    auto* options = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[3]->children()[0].get());

    OUGHT(options != nullptr);

    if (options != nullptr) options->pick();

    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::Preferences*>(one.modals()->current()) != nullptr; }));

    auto* window = dynamic_cast<twa::ui::Preferences*>(one.modals()->current());

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    window->revert();
    window->apply(settings);

    SAME(settings.get<std::vector<std::string>>("metadata", "films"), (std::vector<std::string>{"filmowe", "oba"}));
    SAME(settings.get<std::vector<std::string>>("metadata", "music"), (std::vector<std::string>{"oba", "muzyczne"}));
}

// A card asks the list of its shelf's realm: in a music library the film list gives no web search.
TRIAL("Card: in a music library it searches with the music list, not the film list") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = stdfs::temp_directory_path() / "twa-karta-muzyki";

    std::error_code why;

    stdfs::remove_all(where, why);
    stdfs::create_directories(where / "Album", why);

    std::ofstream{where / "Album" / "01 - Jeden.mp3"} << "x";

    founded(Library{where, Layout::plex, Realm::music}, twa::codecs::json()).get();

    const auto film = std::make_shared<Scripted>("filmowe");

    film->kinds = {Kind::movie, Kind::album};

    settings.set("metadata", "films", std::vector<std::string>{"filmowe"});
    settings.set("metadata", "music", std::vector<std::string>{});

    twa::ui::Panels one{settings, twa::codecs::Xml{}, {talcite::Seam<Source>{film}}};

    one.visit(one.left(), where);

    OUGHT(awaited(loop, [&one, &where] { return one.left()->where() == where && !one.left()->entries().empty() && !one.left()->shelving(); }));

    (void)one.render({{0, 0}, {100, 30}});

    for (std::size_t at = 0; at < one.left()->entries().size(); ++at)
        if (one.left()->entries()[at].where.filename() == "Album") one.left()->table()->which(at);

    talcite::ui::KeyEvent card{talcite::ui::Key{U'c', talcite::ui::Mods{.alt = true}}};

    OUGHT(one.dispatch(card));

    auto* opened = dynamic_cast<twa::ui::CardDialog*>(one.modals()->current());

    OUGHT(opened != nullptr);
    OUGHT(opened != nullptr && !anywhere(one.render({{0, 0}, {100, 30}}), "Search the web"));

    stdfs::remove_all(where, why);
}
