#include "twa/box.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "talcite/random.hpp"
#include "twa/codecs.hpp"
#include "twa/fetch.hpp"
#include "twa/friend.hpp"
#include "twa/invitation.hpp"
#include "twa/mailbox.hpp"
#include "twa/visit.hpp"

#include "giving.hpp"
#include "keeping.hpp"
#include "proving.hpp"
#include "stage.hpp"

// **Skrzynki ze znajomymi** (S2d): rdzeń bez sieci — skrzynka, jej zapis, poczekalnia, pobranie
// wybranych plików z zapisem — i dwa demony na pętli zwrotnej: propozycja, zgoda, las skrzynki,
// pobranie, wiadomość o nowym, zamknięcie i odmowy.

namespace {

namespace stdfs = std::filesystem;

using namespace sharing;
using namespace twa::share;
using namespace std::chrono_literals;

using talcite::json::Array;
using talcite::json::Object;
using talcite::json::Value;

Giving both(const stdfs::path& root) { return Giving{root, Arranged{0, std::nullopt, nullptr, 300ms, true}}; }

bool eventually(const std::function<bool()>& holds, int times = 3) {
    const auto until = std::chrono::steady_clock::now() + patience * times;

    while (!holds()) {
        if (std::chrono::steady_clock::now() >= until) return false;

        std::this_thread::sleep_for(20ms);
    }

    return true;
}

std::vector<Value> listed(const Giving& one, const char* ask, const char* field) {
    const Answer got = one.asked(ask);
    const Value* list = got.ok ? talcite::json::member(*got.ok, field) : nullptr;

    if (list == nullptr || list->array() == nullptr) return {};

    return *list->array();
}

std::optional<Box> only_box(const Giving& one) {
    const std::vector<Value> all = listed(one, "boxes", "boxes");

    return all.size() == 1 ? box_of(all.front()) : std::nullopt;
}

std::string friend_id_of(const Giving& one) {
    const std::vector<Value> all = listed(one, "friends", "friends");

    return all.size() == 1 ? text_of(talcite::json::member(all.front(), "id")) : std::string{};
}

// Dwa demony, które są już znajomymi — przez zaproszenie do znajomych, jak w programie.
struct Pair {
    Giving giver;
    Giving taker;
    std::string kin;

    explicit Pair(const std::string& name)
        : giver(both(nooked(name + "-daje"))), taker(both(nooked(name + "-bierze"))) {
        Proposal friendly;

        friendly.name = "Znajomość";
        friendly.friendship = true;

        const auto [invitation, code] = giver.invited(friendly);

        static_cast<void>(taker.asked("befriend", Object{{"code", Value{spelled(code)}},
                                                        {"reaches", Value{giver.address().spelled()}},
                                                        {"name", Value{"Daje"}}}));

        ought(eventually([this] {
            const std::vector<Value> all = listed(taker, "friends", "friends");

            return all.size() == 1 && text_of(talcite::json::member(all.front(), "bond")) == "agreed";
        }));

        kin = friend_id_of(giver);
    }
};

// Klucz przyjaźni tak, jak go zna demon w tym katalogu stanu — do rozmowy znajomego wprost.
std::optional<Kin> kin_in(const stdfs::path& state) {
    for (const Friend& one : recalled_friends(state, twa::codecs::json()).await())
        if (bond(one) == Bond::agreed) return Kin{one.id, one.key};

    return std::nullopt;
}

std::string refused_with(talcite::Promise<Value> one) {
    try {
        const Value got = one.timeout(patience).await();

        return text_of(talcite::json::member(got, "refused"));
    } catch (const Refused& why) {
        return why.reason();
    } catch (const std::exception& why) {
        return why.what();
    }
}

stdfs::path filled_with(const std::string& name) {
    const stdfs::path root = nooked(name);

    written(root / "Heat (1995)" / "Heat.mkv", ladder(300'000));
    written(root / "Heat (1995)" / "Heat.srt", "1\n00:00:01,000 --> 00:00:02,000\nHeat\n");
    written(root / "notatka.txt", "nie do skrzynki");

    return root;
}

}

TRIAL("Skrzynki ze znajomymi: kierunek z drugiej strony, zapis i poczekalnia w naszym końcu") {
    ought(mirrored(twa::mail::Kind::sending) == twa::mail::Kind::receiving);
    ought(mirrored(twa::mail::Kind::receiving) == twa::mail::Kind::sending);
    ought(mirrored(twa::mail::Kind::both) == twa::mail::Kind::both);

    Box one;

    one.id = box_id();
    one.kin = friend_id();
    one.name = "Dla NAS-a";
    one.here = nooked("twa-skrzynki-zapis-koniec");
    one.kind = twa::mail::Kind::receiving;
    one.media = usual_media();
    one.course = Course::agreed;
    one.news = true;
    one.trouble = "unreachable";

    Box proposed = one;

    proposed.id = box_id();
    proposed.here.clear();
    proposed.course = Course::proposed;
    proposed.news = false;

    const stdfs::path folder = nooked("twa-skrzynki-zapis");

    kept_boxes(folder, twa::codecs::json(), {one, proposed}).await();

    same(recalled_boxes(folder, twa::codecs::json()).await(), (std::vector<Box>{one, proposed}));

    // Zgodzona bez naszego końca i krzywy znak nie wracają.
    Box broken = one;

    broken.here.clear();

    ought(!box_of(described(broken)).has_value());

    broken = one;
    broken.kin = "krzywy";

    ought(!box_of(described(broken)).has_value());

    broken = one;
    broken.id = "krzywy";

    ought(!box_of(described(broken)).has_value());

    // Za długa nazwa przycięta; ten sam znak drugi raz to ta sama skrzynka; zapis innej wersji —
    // nie nasz zapis.
    Box named = one;

    named.name = std::string(300, 'a');

    const std::optional<Box> cut = box_of(described(named));

    ought(cut && cut->name.size() == 200);

    kept_boxes(folder, twa::codecs::json(), {one, one}).await();

    same(recalled_boxes(folder, twa::codecs::json()).await().size(), std::size_t{1});

    written(folder / "boxes.json", text(encoded(twa::codecs::json(), Value{Object{{"version", Value{std::int64_t{2}}},
                                                                                   {"boxes", Value{Array{described(one)}}}}})));

    ought(recalled_boxes(folder, twa::codecs::json()).await().empty());

    same(staging_of(one), one.here / ".twa" / "boxes" / one.id);

    const twa::mail::Mailbox box = mailbox_of(one);

    same(box.here, one.here);
    same(box.there, staging_of(one));
    ought(box.moving);
    ought(box.kind == twa::mail::Kind::receiving);
}

// Wrzutka z poczekalni przenosi, ale plik zostaje u znajomego — księga pamięta jego las, więc gdy
// znajomy plik potem usunie, u nas wyjdzie to jako usunięcie, a nie jako nic.
TRIAL("Skrzynki ze znajomymi: wrzutka z poczekalni zapisuje w księdze las znajomego") {
    Box one;

    one.id = box_id();
    one.kin = friend_id();
    one.name = "Od NAS-a";
    one.here = nooked("twa-skrzynki-ksiega-tu");
    one.kind = twa::mail::Kind::receiving;
    one.media = usual_media();
    one.course = Course::agreed;

    const stdfs::path at = stdfs::path{"Heat (1995)"} / "Heat.srt";
    const std::chrono::sys_seconds when{std::chrono::seconds{1'700'000'000}};

    written(staging_of(one) / at, "napisy");
    talcite::fs::modified(staging_of(one) / at, when).await();

    const twa::mail::Mailbox box = mailbox_of(one);
    const twa::mail::Post post{nooked("twa-skrzynki-ksiega-ustawienia"), {}, twa::codecs::json()};
    const twa::mail::Listing remote{{at, twa::mail::Found{twa::mail::Stamp{6, when}, false}}};

    twa::mail::Survey survey =
        twa::mail::compared(box, twa::mail::recalled(post, box).await(), twa::mail::listed(box.here, box.media).await(), remote);

    same(survey.differences.size(), std::size_t{1});

    const twa::mail::Delivery got = twa::mail::delivered(post, survey, {twa::mail::Choice{at, twa::mail::Side::there}}, nullptr, remote).await();

    ought(stdfs::exists(one.here / at));
    ought(!stdfs::exists(staging_of(one) / at));
    ought(std::any_of(got.ledger.records.begin(), got.ledger.records.end(),
                      [&at](const twa::mail::Record& each) { return each.at == at && each.here && each.there; }));
}

TRIAL("Skrzynki ze znajomymi: pobranie wybranych plików pamięta wybór i wraca z zapisu") {
    const stdfs::path here = nooked("twa-skrzynki-pobranie-koniec");

    Fetch one = pulled(friend_id(), box_id(), {"203.0.113.7:50000"}, here, {stdfs::path{"Heat (1995)"} / "Heat.srt"},
                       std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));

    same(fetching_in(one), here / ".twa" / "boxes" / one.box);

    const std::vector<Shared> forest{Shared{0, stdfs::path{"Heat (1995)"} / "Heat.mkv", 300'000, {}, twa::shelf::Media::video},
                                     Shared{1, stdfs::path{"Heat (1995)"} / "Heat.srt", 40, {}, twa::shelf::Media::subtitle}};

    relisted(one, forest);

    same(one.files.size(), std::size_t{1});
    same(wanted_bytes(one), std::uint64_t{40});

    const stdfs::path folder = nooked("twa-skrzynki-pobranie");

    kept_fetches(folder, twa::codecs::json(), Fetches{"0123456789abcdef", {one}}).await();

    const Fetches back = recalled_fetches(folder, twa::codecs::json()).await();

    same(back.all.size(), std::size_t{1});

    if (back.all.size() == 1) {
        same(back.all.front(), one);
        same(back.all.front().refusal, std::string{});
    }
}

TRIAL("Skrzynki ze znajomymi: po obu stronach to samo — nie ma czego przenosić") {
    twa::mail::Mailbox box;

    box.name = "s";
    box.here = "/tu";
    box.there = "/tam";
    box.kind = twa::mail::Kind::both;

    const twa::mail::Stamp stamp{100, std::chrono::sys_seconds{std::chrono::seconds{1'000'000}}};

    twa::mail::Ledger ledger{"/tu", "/tam", {twa::mail::Record{"film.mkv", stamp, std::nullopt}}};

    const twa::mail::Survey same_both = twa::mail::compared(box, ledger, {{"film.mkv", twa::mail::Found{stamp, false}}},
                                                            {{"film.mkv", twa::mail::Found{stamp, false}}});

    ought(same_both.differences.empty());
}

TRIAL("Skrzynki ze znajomymi: propozycja, zgoda, las skrzynki, pobranie i zamknięcie") {
    const Pair pair{"twa-skrzynki-droga"};
    const stdfs::path given = filled_with("twa-skrzynki-droga-tu");
    const stdfs::path taken = nooked("twa-skrzynki-droga-tam");

    std::error_code why;

    stdfs::create_directories(taken, why);

#ifndef _WIN32
    // Plik z bitem wykonania jest w lesie skrzynki uruchamialny — okno zgody u znajomego to pokaże.
    stdfs::permissions(given / "Heat (1995)" / "Heat.mkv", stdfs::perms::owner_exec, stdfs::perm_options::add);
#endif

    // Bez znajomego — nikomu; bez rodzajów — krzywa prośba.
    same(pair.giver.asked("offer-box", Object{{"friend", Value{friend_id()}}, {"name", Value{"x"}}, {"here", Value{talcite::fs::stored(given)}},
                                              {"kind", Value{"sending"}}, {"media", Value{"video"}}})
             .error,
         std::string{"unknown-friend"});
    same(pair.giver.asked("offer-box", Object{{"friend", Value{pair.kin}}, {"name", Value{"x"}}, {"here", Value{talcite::fs::stored(given)}},
                                              {"kind", Value{"sending"}}, {"media", Value{""}}})
             .error,
         std::string{"bad"});
    same(pair.giver.asked("offer-box", Object{{"friend", Value{pair.kin}}, {"name", Value{""}}, {"here", Value{talcite::fs::stored(given)}},
                                              {"kind", Value{"sending"}}, {"media", Value{"video"}}})
             .error,
         std::string{"bad"});
    same(pair.giver.asked("offer-box", Object{{"friend", Value{pair.kin}}, {"name", Value{"x"}}, {"here", Value{"wzgledny"}},
                                              {"kind", Value{"sending"}}, {"media", Value{"video"}}})
             .error,
         std::string{"bad"});

    // Propozycja, która nie doszła, to nie skrzynka: znajomy, którego już nie ma pod żadnym adresem.
    {
        std::string gone;

        {
            const Giving other = both(nooked("twa-skrzynki-droga-inny"));

            Proposal friendly;

            friendly.name = "Druga znajomość";
            friendly.friendship = true;

            const auto [invitation, code] = pair.giver.invited(friendly);

            static_cast<void>(other.asked("befriend", Object{{"code", Value{spelled(code)}},
                                                            {"reaches", Value{pair.giver.address().spelled()}},
                                                            {"name", Value{"Daje"}}}));

            ought(eventually([&pair, &gone] {
                for (const Value& each : listed(pair.giver, "friends", "friends"))
                    if (const std::string id = text_of(talcite::json::member(each, "id")); id != pair.kin) gone = id;

                return !gone.empty();
            }));
        }

        ought(!pair.giver.asked("offer-box", Object{{"friend", Value{gone}}, {"name", Value{"Nikomu"}}, {"here", Value{talcite::fs::stored(given)}},
                                                    {"kind", Value{"sending"}}, {"media", Value{"video"}}})
                   .error.empty());
        ought(listed(pair.giver, "boxes", "boxes").empty());
        ought(pair.giver.asked("unfriend", Object{{"friend", Value{gone}}}).ok.has_value());
    }

    const Answer offered = pair.giver.asked("offer-box", Object{{"friend", Value{pair.kin}},
                                                                {"name", Value{"Dla NAS-a"}},
                                                                {"here", Value{talcite::fs::stored(given)}},
                                                                {"kind", Value{"sending"}},
                                                                {"media", Value{media_of(usual_media())}}});

    ought(offered.ok.has_value());

    const std::optional<Box> mine = only_box(pair.giver);
    const std::optional<Box> theirs = only_box(pair.taker);

    ought(mine && theirs);

    if (!mine || !theirs) return;

    ought(mine->course == Course::offered);
    ought(theirs->course == Course::proposed);
    ought(theirs->kind == twa::mail::Kind::receiving);
    same(theirs->id, mine->id);
    same(theirs->name, std::string{"Dla NAS-a"});
    ought(theirs->here.empty());

    // Przed zgodą nie ma ani wiadomości o nowym, ani lasu — także dla znajomego, który zapyta wprost.
    same(pair.giver.asked("news-box", Object{{"box", Value{mine->id}}}).error, std::string{"bad"});
    same(pair.taker.asked("survey-box", Object{{"box", Value{theirs->id}}}).error, std::string{"bad"});

    if (const std::optional<Kin> taker_kin = kin_in(stdfs::temp_directory_path() / "twa-skrzynki-droga-bierze" / "stan")) {
        Visit talk = Visit::called(pair.giver.address(), *taker_kin, "komputer-biorcy", ciphers(), twa::codecs::json()).timeout(patience).await();

        same(refusal(talk.opened(mine->id)), std::string{"unknown"});

        talk.close();
    } else {
        ought(false);
    }

    // Zgoda: koniec drugiej strony, obie strony gotowe.
    same(pair.taker.asked("accept-box", Object{{"box", Value{theirs->id}}, {"here", Value{"wzgledny"}}}).error, std::string{"bad"});
    ought(pair.taker.asked("accept-box", Object{{"box", Value{theirs->id}}, {"here", Value{talcite::fs::stored(taken)}}}).ok.has_value());
    ought(eventually([&pair] { return only_box(pair.giver) && only_box(pair.giver)->course == Course::agreed; }));
    ought(only_box(pair.taker)->course == Course::agreed);

    // Zgoda drugi raz nie ma na co się zgadzać.
    same(pair.taker.asked("accept-box", Object{{"box", Value{theirs->id}}, {"here", Value{talcite::fs::stored(taken)}}}).error, std::string{"bad"});

    // Strona wysyłająca nie bierze: las tylko w stronę, w którą płynie.
    same(pair.giver.asked("survey-box", Object{{"box", Value{mine->id}}}).error, std::string{"unknown"});
    ought(only_box(pair.giver) && only_box(pair.giver)->trouble == "unknown");

    // „Mam coś nowego" dochodzi do drugiej strony; przegląd je zdejmuje.
    ought(pair.giver.asked("news-box", Object{{"box", Value{mine->id}}}).ok.has_value());
    ought(eventually([&pair] { return only_box(pair.taker) && only_box(pair.taker)->news; }));

    const Answer surveyed = pair.taker.asked("survey-box", Object{{"box", Value{theirs->id}}});
    const Value* forest = surveyed.ok ? talcite::json::member(*surveyed.ok, "forest") : nullptr;

    ought(forest != nullptr);

    if (forest == nullptr) return;

    const std::vector<Shared> seen = checked(*forest);

    same(seen.size(), std::size_t{2});

    for (const Shared& each : seen) ought(talcite::fs::to_string(*each.shown.begin()) == "Heat (1995)");

#ifndef _WIN32
    ought(std::any_of(seen.begin(), seen.end(), [](const Shared& each) { return each.shown.filename() == "Heat.mkv" && each.runnable; }));
    ought(std::none_of(seen.begin(), seen.end(), [](const Shared& each) { return each.shown.filename() == "Heat.srt" && each.runnable; }));
#endif

    ought(eventually([&pair] { return only_box(pair.taker) && !only_box(pair.taker)->news; }));

    // Pobranie tylko napisów — do poczekalni w naszym końcu, z czasem zmiany jak u źródła.
    same(pair.taker.asked("pull-box", Object{{"box", Value{theirs->id}}, {"files", Value{Array{}}}}).error, std::string{"bad"});

    const Answer pulled_one = pair.taker.asked(
        "pull-box", Object{{"box", Value{theirs->id}}, {"files", Value{Array{Value{talcite::fs::stored(stdfs::path{"Heat (1995)"} / "Heat.srt")}}}}});
    const Value* fetch = pulled_one.ok ? talcite::json::member(*pulled_one.ok, "fetch") : nullptr;
    const std::string id = fetch != nullptr ? text_of(talcite::json::member(*fetch, "id")) : std::string{};

    ought(!id.empty());
    ought(eventually([&pair, &id] {
        for (const Value& each : listed(pair.taker, "fetches", "fetches"))
            if (text_of(talcite::json::member(each, "id")) == id) return text_of(talcite::json::member(each, "stage")) == "done";

        return false;
    }));

    const stdfs::path arrived = staging_of(*only_box(pair.taker)) / "Heat (1995)" / "Heat.srt";

    ought(stdfs::exists(arrived));
    ought(!stdfs::exists(staging_of(*only_box(pair.taker)) / "Heat (1995)" / "Heat.mkv"));
    same(talcite::fs::modified(arrived).await(), talcite::fs::modified(given / "Heat (1995)" / "Heat.srt").await());

    // Zamknięcie u biorącego: u udostępniającego skrzynka też znika.
    ought(pair.taker.asked("close-box", Object{{"box", Value{theirs->id}}}).ok.has_value());
    ought(!only_box(pair.taker));
    ought(eventually([&pair] { return listed(pair.giver, "boxes", "boxes").empty(); }));
}

TRIAL("Skrzynki ze znajomymi: obcy znajomy nie dostaje lasu, a zerwana znajomość zabiera skrzynki") {
    const Pair pair{"twa-skrzynki-obcy"};
    const stdfs::path given = filled_with("twa-skrzynki-obcy-tu");
    const stdfs::path taken = nooked("twa-skrzynki-obcy-tam");

    std::error_code why;

    stdfs::create_directories(taken, why);

    ought(pair.giver.asked("offer-box", Object{{"friend", Value{pair.kin}},
                                               {"name", Value{"Skrzynka"}},
                                               {"here", Value{talcite::fs::stored(given)}},
                                               {"kind", Value{"both"}},
                                               {"media", Value{media_of(usual_media())}}})
              .ok.has_value());

    const std::optional<Box> theirs = only_box(pair.taker);

    ought(theirs && theirs->kind == twa::mail::Kind::both);

    if (!theirs) return;

    ought(pair.taker.asked("accept-box", Object{{"box", Value{theirs->id}}, {"here", Value{talcite::fs::stored(taken)}}}).ok.has_value());

    // Znajomy z krzywym znakiem skrzynki albo ze znakiem, który już jest, dostaje odmowę.
    const std::optional<Kin> taker_kin = kin_in(stdfs::temp_directory_path() / "twa-skrzynki-obcy-bierze" / "stan");

    ought(taker_kin.has_value());

    if (taker_kin) {
        Visit talk = Visit::called(pair.giver.address(), *taker_kin, "komputer-biorcy", ciphers(), twa::codecs::json()).timeout(patience).await();

        const auto proposal = [](const std::string& id) {
            return Object{{"ask", Value{"box"}}, {"id", Value{id}}, {"name", Value{"x"}}, {"kind", Value{"sending"}}, {"media", Value{"video"}}};
        };

        ought(refused_with(talk.asked(proposal("krzywy"))).find("bad") != std::string::npos);
        ought(refused_with(talk.asked(proposal(theirs->id))).find("bad") != std::string::npos);

        // Zgoda na skrzynkę, która już jest zgodzona, to nie zgoda na nic.
        same(refused_with(talk.asked(Object{{"ask", Value{"box-agreed"}}, {"id", Value{theirs->id}}})), std::string{"unknown"});

        talk.close();
    }

    // Inny znajomy nie zamknie cudzej skrzynki.
    {
        const Giving other = both(nooked("twa-skrzynki-obcy-inny"));

        Proposal friendly;

        friendly.name = "Druga znajomość";
        friendly.friendship = true;

        const auto [invitation, code] = pair.giver.invited(friendly);

        static_cast<void>(other.asked("befriend", Object{{"code", Value{spelled(code)}},
                                                        {"reaches", Value{pair.giver.address().spelled()}},
                                                        {"name", Value{"Daje"}}}));

        std::optional<Kin> stranger;

        ought(eventually([&stranger] {
            stranger = kin_in(stdfs::temp_directory_path() / "twa-skrzynki-obcy-inny" / "stan");

            return stranger.has_value();
        }));

        if (stranger) {
            Visit talk = Visit::called(pair.giver.address(), *stranger, "komputer-innego", ciphers(), twa::codecs::json()).timeout(patience).await();

            same(refused_with(talk.asked(Object{{"ask", Value{"box-closed"}}, {"id", Value{theirs->id}}})), std::string{"unknown"});
            same(refusal(talk.opened(theirs->id)), std::string{"unknown"});

            talk.close();
        }

        same(listed(pair.giver, "boxes", "boxes").size(), std::size_t{1});
    }

    // Ktoś z innym kluczem nie ma tu nic do szukania — ani znajomości, ani lasu.
    same(refusal(Visit::called(pair.giver.address(), Kin{friend_id(), talcite::random(32)}, "obcy-komputer", ciphers(), twa::codecs::json())),
         std::string{"unknown"});

    // Znajomość zerwana po stronie udostępniającego: skrzynki znikają po obu stronach.
    ought(pair.giver.asked("unfriend", Object{{"friend", Value{pair.kin}}}).ok.has_value());
    ought(listed(pair.giver, "boxes", "boxes").empty());
    ought(eventually([&pair] { return listed(pair.taker, "boxes", "boxes").empty(); }));
}

TRIAL("Skrzynki ze znajomymi: przegląd, który nie doszedł, zostawia kłopot, a następny go zdejmuje") {
    const stdfs::path giving = nooked("twa-skrzynki-przerwa-daje");
    const stdfs::path given = filled_with("twa-skrzynki-przerwa-tu");
    const stdfs::path taken = nooked("twa-skrzynki-przerwa-tam");
    const auto started = [&giving] { return std::make_unique<Giving>(giving, Arranged{0, std::nullopt, nullptr, 300ms, true}); };

    std::unique_ptr<Giving> giver = started();
    const Giving taker = both(nooked("twa-skrzynki-przerwa-bierze"));

    {
        Proposal friendly;

        friendly.name = "Znajomość";
        friendly.friendship = true;

        const auto [invitation, code] = giver->invited(friendly);

        static_cast<void>(taker.asked("befriend", Object{{"code", Value{spelled(code)}},
                                                        {"reaches", Value{giver->address().spelled()}},
                                                        {"name", Value{"Daje"}}}));
    }

    ought(eventually([&giver] { return !friend_id_of(*giver).empty(); }));

    ought(giver->asked("offer-box", Object{{"friend", Value{friend_id_of(*giver)}},
                                           {"name", Value{"Skrzynka"}},
                                           {"here", Value{talcite::fs::stored(given)}},
                                           {"kind", Value{"sending"}},
                                           {"media", Value{media_of(usual_media())}}})
              .ok.has_value());

    const std::optional<Box> theirs = only_box(taker);

    ought(theirs.has_value());

    if (!theirs) return;

    std::error_code why;

    stdfs::create_directories(taken, why);

    ought(taker.asked("accept-box", Object{{"box", Value{theirs->id}}, {"here", Value{talcite::fs::stored(taken)}}}).ok.has_value());

    // Udostępniający schodzi: przegląd nie dochodzi, a skrzynka pamięta kłopot.
    giver.reset();

    ought(!taker.asked("survey-box", Object{{"box", Value{theirs->id}}}).error.empty());
    ought(only_box(taker) && !only_box(taker)->trouble.empty());

    // Wraca na swój port: następny przegląd dochodzi i kłopot znika.
    giver = started();

    ought(eventually([&taker, &theirs] { return taker.asked("survey-box", Object{{"box", Value{theirs->id}}}).ok.has_value(); }));
    ought(only_box(taker) && only_box(taker)->trouble.empty());
}
