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

#include "dialogs.hpp"
#include "kit/kit.hpp"
#include "pictures.hpp"
#include "searches.hpp"
#include "tmdb/tmdb.hpp"
#include "tvmaze/tvmaze.hpp"
#include "wikidata/wikidata.hpp"

#include "proving.hpp"
#include "stage.hpp"

// **Rekombinacja źródeł**: szczegóły kandydata składają się z kilku źródeł w kolejności z ustawień —
// prowadzące, wchłonięte przy zlewaniu, dopełniające po identyfikatorach — a każde dokłada tylko to,
// czego brak. Przy podpowiedzi stoi, skąd ją wzięliśmy („Źródła:" z adresami), plakat idzie od tego,
// kto go ma, a lista źródeł jest osobna dla każdej dziedziny. Wszystko na atrapach źródeł.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

using Ids = std::map<std::string, std::string>;

Card carded(std::string title, std::optional<int> year, Ids ids) {
    Card made;

    made.identity.kind = Kind::movie;
    made.identity.title = std::move(title);
    made.identity.years.from = year;
    made.description.set(Trait::ids, std::move(ids));

    return made;
}

// Atrapa źródła: szczegóły to karta podana przy budowie, dopełnianie — opis podany przy budowie,
// gdy karta ma identyfikator `knowing`. `refusing` odmawia wszystkiego. Adres to „https://<id>/<numer>".
class Scripted final : public Source {
public:
    Scripted(std::string id, Card detail = {}, std::string knowing = {}, Description adding = {}, bool refusing = false)
        : id_(std::move(id)), detail_(std::move(detail)), knowing_(std::move(knowing)), adding_(std::move(adding)),
          refusing_(refusing) {}

    std::string poster_bytes;
    std::vector<Kind> kinds{Kind::movie};
    std::atomic<int> details{0};
    std::atomic<int> additions{0};
    std::atomic<int> posters{0};

    [[nodiscard]] std::string_view name() const override { return id_; }

    [[nodiscard]] std::string_view id() const override { return id_; }

    [[nodiscard]] bool suits(Kind kind) const override { return std::find(kinds.begin(), kinds.end(), kind) != kinds.end(); }

    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        return talcite::Promise<std::vector<Candidate>>{[](auto resolve, auto) { resolve(std::vector<Candidate>{}); }};
    }

    [[nodiscard]] talcite::Promise<Card> detail(Candidate, Tongue) override {
        ++details;

        if (refusing_) return refused<Card>();

        return talcite::Promise<Card>{[made = detail_](auto resolve, auto) { resolve(made); }};
    }

    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        ++posters;

        if (poster_bytes.empty()) return refused<talcite::Bytes>();

        return talcite::Promise<talcite::Bytes>{[made = talcite::bytes(poster_bytes)](auto resolve, auto) { resolve(made); }};
    }

    [[nodiscard]] bool knows(const Card& one) const override {
        const Ids* ids = one.description.get<Ids>(Trait::ids);

        return !knowing_.empty() && ids != nullptr && ids->contains(knowing_);
    }

    [[nodiscard]] bool pictures(const Card& one) const override { return knows(one); }

    [[nodiscard]] talcite::Promise<Description> added(Card, Tongue) override {
        ++additions;

        if (refusing_) return refused<Description>();

        return talcite::Promise<Description>{[made = adding_](auto resolve, auto) { resolve(made); }};
    }

    [[nodiscard]] std::string address(const Card& one) const override {
        const Ids* ids = one.description.get<Ids>(Trait::ids);

        if (ids == nullptr || !ids->contains(id_)) return {};

        return "https://" + id_ + "/" + ids->at(id_);
    }

private:
    template <typename T>
    static talcite::Promise<T> refused() {
        return talcite::Promise<T>{[](auto, auto reject) { reject(std::make_exception_ptr(std::runtime_error{"Atrapa odmawia."})); }};
    }

    std::string id_;
    Card detail_;
    std::string knowing_;
    Description adding_;
    bool refusing_;
};

Search ordered(std::vector<std::shared_ptr<Scripted>> these) {
    Search made;

    for (const std::shared_ptr<Scripted>& one : these) made.sources.emplace_back(one);

    return made;
}

Candidate leading(std::string source, std::string id, std::vector<std::string> also = {}) {
    Candidate made;

    made.card = carded("Heat", 1995, {{source, id}});
    made.source = std::move(source);
    made.id = std::move(id);
    made.also = std::move(also);

    return made;
}

Description told(Trait trait, Value value) {
    Description made;

    made.set(trait, std::move(value));

    return made;
}

}

TRIAL("Rekombinacja: prowadzący wygrywa, braki dokładają wchłonięty i dopełniający w kolejności z ustawień") {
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

    const Candidate made = detailed(ordered({one, two, three}), leading("pierwsze", "1", {"drugie:7"})).await();

    same(made.card.identity.title, std::string{"Gorączka"});
    same(one->details.load(), 1);
    same(made.card.identity.by, std::string{"Michael Mann"});
    same(*made.card.description.get<std::string>(Trait::tagline), std::string{"z pierwszego"});
    same(*made.card.description.get<std::string>(Trait::outline), std::string{"zarys z drugiego"});
    same(*made.card.description.get<std::vector<std::string>>(Trait::director), std::vector<std::string>{"Michael Mann"});
    same(*made.card.description.get<Ids>(Trait::ids), (Ids{{"pierwsze", "1"}, {"imdb", "tt0113277"}, {"drugie", "7"}}));
    same(made.filled, std::vector<std::string>{"trzecie"});
    same(two->details.load(), 1);
    same(three->additions.load(), 1);

    // Dopełniający przed wchłoniętym w ustawieniach — zarys jest jego.
    const Candidate back = detailed(ordered({one, three, two}), leading("pierwsze", "1", {"drugie:7"})).await();

    same(*back.card.description.get<std::string>(Trait::outline), std::string{"zarys z trzeciego"});
}

// Dopełniający pytamy o kartę już po szczegółach prowadzącego: dopiero one niosą identyfikatory, po
// których się ją poznaje. Źródło spoza listy nie odpowiada wcale, choć kandydat je wchłonął.
TRIAL("Rekombinacja: dopełniający poznaje kartę po szczegółach prowadzącego, wyłączony nie odpowiada") {
    const auto one = std::make_shared<Scripted>("pierwsze", carded("Heat", 1995, {{"pierwsze", "1"}, {"imdb", "tt0113277"}}));
    const auto three = std::make_shared<Scripted>("trzecie", Card{}, "imdb", told(Trait::tagline, std::string{"z trzeciego"}));

    const Candidate made = detailed(ordered({one, three}), leading("pierwsze", "1", {"drugie:7"})).await();

    same(*made.card.description.get<std::string>(Trait::tagline), std::string{"z trzeciego"});
    same(made.filled, std::vector<std::string>{"trzecie"});
    same(made.also, std::vector<std::string>{"drugie:7"});
}

// Prowadzący, który zna własną kartę po swoim identyfikatorze, nie dopełnia sam siebie.
TRIAL("Rekombinacja: prowadzący nie dopełnia sam siebie") {
    const auto one = std::make_shared<Scripted>("pierwsze", carded("Heat", 1995, {{"pierwsze", "1"}}), "pierwsze",
                                                told(Trait::tagline, std::string{"od siebie"}));

    const Candidate made = detailed(ordered({one}), leading("pierwsze", "1")).await();

    same(one->additions.load(), 0);
    ought(made.filled.empty());
}

// Dopełniający, który powtórzył tylko to, co karta już miała, w źródłach nie staje — nic z niej nie jest jego.
TRIAL("Rekombinacja: odmowa dopełniającego nie psuje karty, pusty i powtarzający nie stają w źródłach") {
    const auto one = std::make_shared<Scripted>("pierwsze", carded("Heat", 1995, {{"pierwsze", "1"}, {"imdb", "x"}}));
    const auto refusing = std::make_shared<Scripted>("odmowa", Card{}, "imdb", Description{}, true);
    const auto empty = std::make_shared<Scripted>("pusty", Card{}, "imdb");
    const auto late = std::make_shared<Scripted>("spóźniony", Card{}, "imdb", told(Trait::ids, Ids{{"pierwsze", "1"}}));
    const auto absorbed = std::make_shared<Scripted>("drugie", Card{}, "", Description{}, true);

    const Candidate made = detailed(ordered({one, refusing, empty, late, absorbed}), leading("pierwsze", "1", {"drugie:7"})).await();

    same(made.card.identity.title, std::string{"Heat"});
    ought(made.filled.empty());
    same(refusing->additions.load(), 1);
    same(empty->additions.load(), 1);
    same(late->additions.load(), 1);
    same(absorbed->details.load(), 1);
}

TRIAL("Rekombinacja: odmowa prowadzącego to odmowa szczegółów, a dopełniających się nie pyta") {
    const auto one = std::make_shared<Scripted>("pierwsze", Card{}, "", Description{}, true);
    const auto three = std::make_shared<Scripted>("trzecie", Card{}, "pierwsze", told(Trait::tagline, std::string{"x"}));

    threw(detailed(ordered({one, three}), leading("pierwsze", "1")).await());

    same(three->additions.load(), 0);
}

TRIAL("Rekombinacja: tożsamość dopełnia wykonawcę i lata, koniec lat tylko przy tym samym początku") {
    Card into = carded("Fargo", std::nullopt, {});

    Card from = carded("Fargo", 2014, {});

    from.identity.years.to = 2024;
    from.identity.by = "Noah Hawley";

    completed(into, from);

    same(into.identity.title, std::string{"Fargo"});
    same(into.identity.by, std::string{"Noah Hawley"});
    ought(into.identity.years.from == 2014 && into.identity.years.to == 2024);

    Card started = carded("Fargo", 2014, {});
    Card other = carded("Fargo", 1996, {});

    other.identity.years.to = 1997;

    completed(started, other);

    ought(started.identity.years.from == 2014 && !started.identity.years.to);

    Card same_start = carded("Fargo", 2014, {});

    completed(same_start, from);

    ought(same_start.identity.years.to == 2024);

    Card named = carded("Fargo", 2014, {});

    named.identity.by = "ktoś";

    completed(named, from);

    same(named.identity.by, std::string{"ktoś"});
}

TRIAL("Źródła: prowadzący, wchłonięci i dopełniający, każdy raz, z adresem; źródła spoza listy nie ma") {
    const auto one = std::make_shared<Scripted>("pierwsze");
    const auto two = std::make_shared<Scripted>("drugie");
    const auto three = std::make_shared<Scripted>("trzecie");

    Candidate made = leading("pierwsze", "1", {"drugie:7", "wyłączone:3"});

    made.card.description.set(Trait::ids, Ids{{"pierwsze", "1"}, {"drugie", "7"}});
    made.filled = {"trzecie", "drugie"};

    same(origins(ordered({one, two, three}), made),
         (std::vector<Origin>{{"pierwsze", "https://pierwsze/1"}, {"drugie", "https://drugie/7"}, {"trzecie", ""}}));

    const twa::Lang& said = twa::Lang::instance();

    // Nazwy z `Lang`, adres za nazwą, źródło bez adresu samą nazwą.
    same(twa::ui::credited({{"tmdb", "https://www.themoviedb.org/movie/949"}, {"wikidata", ""}}, said),
         std::string{"Sources: TMDB https://www.themoviedb.org/movie/949 · Wikidata"});
    same(twa::ui::credited({}, said), std::string{});
}

TRIAL("Plakat: od źródła swojego adresu, bez adresu od pierwszego, które ma obraz dla karty, po odmowie od następnego") {
    const auto one = std::make_shared<Scripted>("pierwsze");
    const auto two = std::make_shared<Scripted>("drugie");
    const auto knowing = std::make_shared<Scripted>("zna", Card{}, "imdb");
    const auto refusing = std::make_shared<Scripted>("odmawia", Card{}, "imdb");

    two->poster_bytes = "z drugiego";
    knowing->poster_bytes = "ze znającego";

    Candidate lent = leading("pierwsze", "1");

    lent.poster = "/plakat.jpg";
    lent.pictured = "drugie";

    same(talcite::text(posted(ordered({one, two}), lent).await()), std::string{"z drugiego"});
    same(one->posters.load(), 0);

    Candidate bare = leading("pierwsze", "1");

    bare.card.description.set(Trait::ids, Ids{{"imdb", "tt0113277"}});

    same(talcite::text(posted(ordered({one, refusing, knowing}), bare).await()), std::string{"ze znającego"});
    same(refusing->posters.load(), 1);

    // Źródło, które karty nie zna, nie dostaje pytania o plakat.
    same(one->posters.load(), 0);

    threw(posted(ordered({one, refusing}), bare).await());
}

TRIAL("Ustawienia: każda dziedzina ma swoją listę źródeł, książki żadnej") {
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

    same(ids(twa::ui::searched(settings, sources, Realm::film)), std::vector<std::string>{"filmowe"});
    same(ids(twa::ui::searched(settings, sources, Realm::music)), (std::vector<std::string>{"drugie", "filmowe"}));
    ought(twa::ui::searched(settings, sources, Realm::book).sources.empty());

    // Atrapa zna tylko filmy — strona opcji nie zaproponuje jej w liście muzyki.
    ought(twa::ui::serves(*film, Realm::film));
    ought(!twa::ui::serves(*film, Realm::music));
}

namespace {

// Pobieranie, które zapisuje chwilę każdego pytania.
class Clocked final : public Fetcher {
public:
    std::mutex guard;
    std::vector<std::chrono::steady_clock::time_point> asked;

    [[nodiscard]] std::string_view name() const override { return "clocked"; }

    [[nodiscard]] talcite::Promise<talcite::net::Response> get(talcite::net::Request) override {
        {
            const std::lock_guard<std::mutex> held{guard};

            asked.push_back(std::chrono::steady_clock::now());
        }

        return talcite::Promise<talcite::net::Response>{[](auto resolve, auto) {
            talcite::net::Response made;

            made.status = 200;

            resolve(std::move(made));
        }};
    }
};

}

// MusicBrainz i ListenBrainz chcą jednego zapytania na sekundę: kolejka trzyma odstęp między startami,
// także przy kilku zapytaniach w locie naraz.
TRIAL("Kolejka: odstęp między zapytaniami, także kilku naraz") {
    const auto clock = std::make_shared<Clocked>();

    twa::sources::kit::Queue queue{talcite::Seam<Fetcher>{clock}, twa::sources::kit::Pace{4, 1, std::chrono::milliseconds{10}, std::chrono::milliseconds{60}}};

    std::vector<talcite::Promise<talcite::net::Response>> asked;

    for (int at = 0; at < 3; ++at) asked.push_back(queue.pulled(talcite::net::Request{}));

    for (talcite::Promise<talcite::net::Response>& one : asked) (void)one.await();

    const std::lock_guard<std::mutex> held{clock->guard};

    same(clock->asked.size(), std::size_t{3});

    for (std::size_t at = 1; at < clock->asked.size(); ++at) ought(clock->asked[at] - clock->asked[at - 1] >= std::chrono::milliseconds{55});

    // Bez odstępu — wszystkie naraz.
    const auto free = std::make_shared<Clocked>();

    twa::sources::kit::Queue loose{talcite::Seam<Fetcher>{free}, twa::sources::kit::Pace{4, 1, std::chrono::milliseconds{10}}};

    std::vector<talcite::Promise<talcite::net::Response>> quick;

    for (int at = 0; at < 3; ++at) quick.push_back(loose.pulled(talcite::net::Request{}));

    for (talcite::Promise<talcite::net::Response>& one : quick) (void)one.await();

    ought(free->asked.back() - free->asked.front() < std::chrono::milliseconds{50});
}

TRIAL("Adresy: TMDB po rodzaju, TVmaze i Wikidata po swoim numerze, bez numeru pusto") {
    const talcite::Seam<Fetcher> web{std::make_shared<Clocked>()};

    const std::shared_ptr<Source> tmdb = twa::sources::tmdb::source(web, {}, {});
    const std::shared_ptr<Source> tvmaze = twa::sources::tvmaze::source(web, {});
    const std::shared_ptr<Source> wikidata = twa::sources::wikidata::source(web, {});

    Card film = carded("Heat", 1995, {{"tmdb", "949"}, {"wikidata", "Q496255"}});
    Card show = carded("Fargo", 2014, {{"tmdb", "60622"}, {"tvmaze", "1290"}});

    show.identity.kind = Kind::series;

    same(tmdb->address(film), std::string{"https://www.themoviedb.org/movie/949"});
    same(tmdb->address(show), std::string{"https://www.themoviedb.org/tv/60622"});
    same(tvmaze->address(show), std::string{"https://www.tvmaze.com/shows/1290"});
    same(wikidata->address(film), std::string{"https://www.wikidata.org/wiki/Q496255"});

    ought(tvmaze->address(film).empty());
    ought(wikidata->address(show).empty());
    ought(tmdb->address(carded("Heat", 1995, {})).empty());
}

// Strona opcji dostaje od ekranu wykaz źródeł na każdą dziedzinę: źródło filmów nie staje w liście
// muzyki, więc zatwierdzenie zdejmuje je stamtąd, a w liście filmów zostaje.
TRIAL("Opcje: lista dziedziny przyjmuje tylko źródła, które tę dziedzinę znają") {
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

    ought(options != nullptr);

    if (options != nullptr) options->pick();

    ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::Preferences*>(one.modals()->current()) != nullptr; }));

    auto* window = dynamic_cast<twa::ui::Preferences*>(one.modals()->current());

    ought(window != nullptr);

    if (window == nullptr) return;

    window->revert();
    window->apply(settings);

    same(settings.get<std::vector<std::string>>("metadata", "films"), (std::vector<std::string>{"filmowe", "oba"}));
    same(settings.get<std::vector<std::string>>("metadata", "music"), (std::vector<std::string>{"oba", "muzyczne"}));
}

// Karta pyta listę dziedziny swojej półki: w bibliotece muzyki lista filmów nie daje szukania w sieci.
TRIAL("Karta: w bibliotece muzyki szuka listą muzyki, nie filmów") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = stdfs::temp_directory_path() / "twa-karta-muzyki";

    std::error_code why;

    stdfs::remove_all(where, why);
    stdfs::create_directories(where / "Album", why);

    std::ofstream{where / "Album" / "01 - Jeden.mp3"} << "x";

    founded(Library{where, Layout::plex, Realm::music}, twa::codecs::json()).await();

    const auto film = std::make_shared<Scripted>("filmowe");

    film->kinds = {Kind::movie, Kind::album};

    settings.set("metadata", "films", std::vector<std::string>{"filmowe"});
    settings.set("metadata", "music", std::vector<std::string>{});

    twa::ui::Panels one{settings, twa::codecs::Xml{}, {talcite::Seam<Source>{film}}};

    one.visit(one.left(), where);

    ought(awaited(loop, [&one, &where] { return one.left()->where() == where && !one.left()->entries().empty(); }));

    (void)one.render({{0, 0}, {100, 30}});

    for (std::size_t at = 0; at < one.left()->entries().size(); ++at)
        if (one.left()->entries()[at].where.filename() == "Album") one.left()->table()->which(at);

    talcite::ui::KeyEvent card{talcite::ui::Key{U'c', talcite::ui::Mods{.alt = true}}};

    ought(one.dispatch(card));

    auto* opened = dynamic_cast<twa::ui::CardDialog*>(one.modals()->current());

    ought(opened != nullptr);
    ought(opened != nullptr && !anywhere(one.render({{0, 0}, {100, 30}}), "Search the web"));

    stdfs::remove_all(where, why);
}
