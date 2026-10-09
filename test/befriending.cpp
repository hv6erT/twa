#include "twa/friend.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "talcite/base64.hpp"
#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "talcite/listener.hpp"
#include "talcite/loop.hpp"
#include "talcite/random.hpp"
#include "twa/codecs.hpp"
#include "twa/invitation.hpp"
#include "twa/visit.hpp"
#include "twa/wire.hpp"

#include "circle.hpp"
#include "giving.hpp"
#include "keeping.hpp"
#include "proving.hpp"
#include "reach.hpp"
#include "stage.hpp"

// **Znajomi** (S2c): rdzeń bez sieci — klucz, odcisk, adresy, zapis — i dwa demony na pętli zwrotnej,
// z których każdy i udostępnia, i pobiera: prośba na zaproszeniu, zawołanie, zły klucz, usunięcie.

namespace {

namespace stdfs = std::filesystem;

using namespace sharing;
using namespace twa::share;
using namespace std::chrono_literals;

using talcite::json::Object;
using talcite::json::Value;

const std::chrono::sys_seconds noon{std::chrono::sys_days{std::chrono::year{2026} / 10 / 8} + 12h};

// Demon, który i udostępnia, i pobiera — tak stoi twad w programie.
Giving both(const stdfs::path& root) { return Giving{root, Arranged{0, std::nullopt, nullptr, 300ms, true}}; }

std::vector<Value> friends_of(const Giving& one) {
    const Answer listed = one.asked("friends");
    const Value* list = listed.ok ? talcite::json::member(*listed.ok, "friends") : nullptr;

    if (list == nullptr || list->array() == nullptr) return {};

    return *list->array();
}

std::optional<Value> only_friend(const Giving& one) {
    const std::vector<Value> all = friends_of(one);

    return all.size() == 1 ? std::optional{all.front()} : std::nullopt;
}

std::string field(const std::optional<Value>& one, const char* name) { return one ? text_of(talcite::json::member(*one, name)) : std::string{}; }

bool eventually(const std::function<bool()>& holds, int times = 3) {
    const auto until = std::chrono::steady_clock::now() + patience * times;

    while (!holds()) {
        if (std::chrono::steady_clock::now() >= until) return false;

        std::this_thread::sleep_for(20ms);
    }

    return true;
}

Proposal friendly(const Film& film) {
    Proposal made = proposed_for(film);

    made.friendship = true;

    return made;
}

Proposal friends_only() {
    Proposal made;

    made.name = "Znajomość";
    made.friendship = true;

    return made;
}

// Znajomi z dysku, gdy zapis dogonił zgodę: klucz jest, słowa prośby już nie. Zapis idzie po
// zdarzeniu, więc zaraz po zgodzie dysk potrafi mieć jeszcze prośbę.
std::vector<Friend> stored_agreed(const stdfs::path& state) {
    std::vector<Friend> made;

    static_cast<void>(eventually([&made, &state] {
        made = recalled_friends(state, twa::codecs::json()).await();

        return made.size() == 1 && made.front().key.size() == friend_key_size && made.front().code.word.empty();
    }));

    return made;
}

// Kłopot, jakim kończy się obietnica — albo to, że się nie skończyła kłopotem.
template <typename T>
std::string failure(talcite::Promise<T> one) {
    try {
        static_cast<void>(one.timeout(patience).await());
    } catch (const std::exception& why) {
        return why.what();
    }

    return "bez kłopotu";
}

// Znajomi rozmów bez demona — próba sama układa, kogo rozmowy znają, i liczy zmiany.
class Kindred final : public Kith {
public:
    std::vector<Friend> all;
    int changes = 0;

    Friend* kin(const std::string& id) override {
        const auto found = std::find_if(all.begin(), all.end(), [&id](const Friend& one) { return one.id == id; });

        return found == all.end() ? nullptr : &*found;
    }

    [[nodiscard]] const std::string& person() const override { return person_; }

    [[nodiscard]] Bearings bearings() override { return {}; }

    void friended() override { ++changes; }

private:
    std::string person_ = "komputer-proby";
};

std::string befriended(const Giving& asker, const Code& code, const std::string& reaches, const std::string& name) {
    const Answer made = asker.asked("befriend", Object{{"code", Value{spelled(code)}}, {"reaches", Value{reaches}}, {"name", Value{name}}});
    const Value* one = made.ok ? talcite::json::member(*made.ok, "friend") : nullptr;

    return one != nullptr ? text_of(talcite::json::member(*one, "id")) : "odmowa: " + made.error;
}

}

TRIAL("Znajomi: klucz z obu połówek jest ten sam po obu stronach, odcisk do porównania na głos") {
    const talcite::Bytes calling = talcite::random(32);
    const talcite::Bytes answering = talcite::random(32);
    const std::string id = friend_id();

    ought(decent_friend_id(id));
    ought(!decent_friend_id("ABCDEF0123456789abcdef0123456789"));
    ought(!decent_friend_id(id.substr(1)));

    const talcite::Bytes key = friend_key(id, calling, answering);

    same(key.size(), friend_key_size);
    ought(key == friend_key(id, calling, answering));
    ought(key != friend_key(id, answering, calling));
    ought(key != friend_key(friend_id(), calling, answering));

    const std::string print = fingerprint(key);

    same(print.size(), std::size_t{19});
    same(print, fingerprint(key));
    ought(print != fingerprint(friend_key(id, calling, talcite::random(32))));

    for (std::size_t at = 0; at < print.size(); ++at) {
        if (at % 5 == 4) {
            same(print[at], '-');

            continue;
        }

        ought(std::string_view{"ABCDEFGHJKLMNPQRSTUVWXYZ23456789"}.find(print[at]) != std::string_view::npos);
    }

    // Wektory przypięte, policzone niezależnie (Python, hashlib): ta sama przyjaźń w innej wersji
    // programu musi dać ten sam klucz i ten sam odcisk.
    const talcite::Bytes pinned =
        friend_key("0123456789abcdef0123456789abcdef", talcite::Bytes(32, std::byte{0}), talcite::Bytes(32, std::byte{1}));

    same(hex_of(pinned), std::string{"db2ec55697245fe18a2c88b3f18bce1642aa225b0aad14ca483397cae5a917b4"});
    same(fingerprint(pinned), std::string{"FQ89-232M-8NYL-F4CT"});

    // Znak przyjaźni: dokładnie 32 małe cyfry szesnastkowe; klucz krótszy niż pełny to jeszcze nie zgoda.
    ought(!decent_friend_id(id + "0"));
    ought(!decent_friend_id("0123456789abcdefg123456789abcdef"));

    Friend half;

    half.key = talcite::random(16);

    ought(bond(half) == Bond::asking);
}

TRIAL("Znajomi: adresy — świeże z przodu, bez powtórek i krzywych, najwyżej osiem") {
    same(remembered({"10.0.0.2:5000"}, {"203.0.113.7:50000", "10.0.0.2:5000"}),
         (std::vector<std::string>{"203.0.113.7:50000", "10.0.0.2:5000"}));
    same(remembered({}, {"bez-portu", "203.0.113.7:0", "203.0.113.7:50000"}), (std::vector<std::string>{"203.0.113.7:50000"}));

    std::vector<std::string> many;

    for (int at = 1; at <= 12; ++at) many.push_back("10.0.0." + std::to_string(at) + ":5000");

    const std::vector<std::string> kept = remembered({"192.168.1.9:5000"}, many);

    same(kept.size(), most_friend_reaches);
    same(kept.front(), std::string{"10.0.0.1:5000"});
}

TRIAL("Znajomi: zapis trzyma klucz i słowo osobno, a bez sekretów prośba wraca jako zapomniana") {
    const stdfs::path folder = nooked("twa-znajomi-zapis");
    const twa::codecs::Json json = twa::codecs::json();

    Friend agreed;

    agreed.id = friend_id();
    agreed.name = "Laptop Ani";
    agreed.mine = true;
    agreed.reaches = {"203.0.113.7:50000"};
    agreed.person = "0123456789abcdef";
    agreed.made = noon;
    agreed.seen = noon + 1h;
    agreed.key = talcite::random(32);

    Friend asking = asked_for(Code{"ab12", "slowo1234"}, {"10.0.0.2:5000"}, "NAS", noon);

    asking.trouble = "unreachable";

    // Wpis z krzywym znakiem i powtórzony znak nie wracają.
    Friend crooked = agreed;

    crooked.id = "krzywy";

    kept_friends(folder, json, {agreed, crooked, asking, agreed}).await();

    same(recalled_friends(folder, json).await(), (std::vector<Friend>{agreed, asking}));

    // Plik zamknięty przed następnym zapisem — na Windows otwarty plik nie daje się zastąpić.
    const std::string plain = [&folder] {
        std::ifstream open{folder / "friends.json", std::ios::binary};

        return std::string{std::istreambuf_iterator<char>{open}, std::istreambuf_iterator<char>{}};
    }();

    ought(plain.find("slowo1234") == std::string::npos);
    ought(plain.find(talcite::base64(agreed.key)) == std::string::npos);
    ought(plain.find(fingerprint(agreed.key)) == std::string::npos);

#ifndef _WIN32
    const stdfs::perms rights = stdfs::status(folder / "friend-secrets.json").permissions();

    ought((rights & (stdfs::perms::group_all | stdfs::perms::others_all)) == stdfs::perms::none);
#endif

    stdfs::remove(folder / "friend-secrets.json");

    const std::vector<Friend> lost = recalled_friends(folder, json).await();

    same(lost.size(), std::size_t{2});

    if (lost.size() == 2) {
        ought(bond(lost[0]) == Bond::refused);
        same(lost[0].refusal, std::string{"forgotten"});
        ought(bond(lost[1]) == Bond::refused);
    }

    // Klucz nie tej długości w pliku sekretów to brak klucza; za długa nazwa przycięta.
    Friend named = agreed;

    named.name = std::string(300, 'a');
    kept_friends(folder, json, {named}).await();

    {
        std::ofstream{folder / "friend-secrets.json", std::ios::binary}
            << text(hidden(json, 1, {{agreed.id + "/key", talcite::base64(talcite::random(16))}}));
    }

    const std::vector<Friend> shortened = recalled_friends(folder, json).await();

    same(shortened.size(), std::size_t{1});

    if (shortened.size() == 1) {
        same(shortened.front().name.size(), std::size_t{200});
        ought(shortened.front().key.empty());
    }

    // Wykaz innej wersji zapisu to nie nasz wykaz — choćby wpis w nim był w porządku.
    std::ofstream{folder / "friends.json", std::ios::binary}
        << text(encoded(json, Value{Object{{"version", Value{std::int64_t{2}}}, {"friends", Value{talcite::json::Array{described(named)}}}}}));

    ought(recalled_friends(folder, json).await().empty());

    std::ofstream{folder / "friends.json", std::ios::binary} << "{zepsute";

    ought(recalled_friends(folder, json).await().empty());
}

// Jak trafić do drugiej strony: podane adresy, a na życzenie także majak w tej sieci; odmowa na
// chwilę pod jedynym adresem to kłopot, nie odmowa na stałe; bez adresów i bez odpowiedzi — `nowhere`.
TRIAL("Znajomi: adresy i majak, odmowa na chwilę to kłopot, nikogo — nowhere") {
    const Film film = filmed("twa-znajomi-trafianie");
    const Giving giver{film.root, Arranged{0, std::uint16_t{0}, nullptr}};

    ought(giver.beacon().has_value());

    if (!giver.beacon()) return;

    const auto [invitation, code] = giver.invited(proposed_for(film));

    Taking how{agreed(), ciphers()};

    how.beacon = *giver.beacon();
    how.beacon_to = {talcite::net::Address::loopback(talcite::net::Family::four, *giver.beacon())};
    how.seeking = talcite::net::Patience{1500};

    const std::string dead = talcite::net::Address::loopback(talcite::net::Family::four, 9).spelled();

    const std::vector<talcite::net::Address> only = whereabouts({dead}, code.label, false, how, twa::codecs::json()).await();
    const std::vector<talcite::net::Address> also = whereabouts({dead, dead}, code.label, true, how, twa::codecs::json()).await();

    same(only.size(), std::size_t{1});
    same(also.size(), std::size_t{2});
    ought(std::find(also.begin(), also.end(), giver.address()) != also.end());

    // Wstrzymane zaproszenie: odmowa `paused` przychodzi jako kłopot, nie jako odmowa na stałe.
    ought(giver.asked("pause", Object{{"invitation", Value{invitation}}}).ok.has_value());

    try {
        static_cast<void>(visited({giver.address()}, code, "komputer-ani", how, twa::codecs::json()).await());
        ought(false);
    } catch (const Refused&) {
        ought(false);
    } catch (const std::exception& why) {
        same(std::string{why.what()}, std::string{"paused"});
    }

    try {
        static_cast<void>(visited({}, code, "komputer-ani", how, twa::codecs::json()).await());
        ought(false);
    } catch (const Refused&) {
        ought(false);
    } catch (const std::exception& why) {
        same(std::string{why.what()}, std::string{"nowhere"});
    }

    // Odwołane: odmowa na stałe.
    ought(giver.asked("revoke", Object{{"invitation", Value{invitation}}}).ok.has_value());
    same(refusal(visited({giver.address()}, code, "komputer-ani", how, twa::codecs::json())), std::string{"revoked"});

    // Kilka odmów na stałe: liczy się pierwsza — pod pierwszym adresem był ktoś, kto zaproszenia nie zna.
    const Giving stranger{nooked("twa-znajomi-trafianie-obcy")};

    same(refusal(visited({stranger.address(), giver.address()}, code, "komputer-ani", how, twa::codecs::json())), std::string{"unknown"});
}

TRIAL("Znajomi: prośba na zaproszeniu, które na nią pozwala — obie strony mają ten sam odcisk") {
    const Film film = filmed("twa-znajomi-prosba");
    const stdfs::path asking = nooked("twa-znajomi-prosba-prosi");
    const Giving giver = both(nooked("twa-znajomi-prosba-daje"));
    const Giving asker = both(asking);
    const auto [invitation, code] = giver.invited(friendly(film));

    const std::string id = befriended(asker, code, giver.address().spelled(), "Komputer Huberta");

    ought(decent_friend_id(id));
    ought(eventually([&asker] { return field(only_friend(asker), "bond") == "agreed"; }));
    ought(eventually([&giver] { return field(only_friend(giver), "bond") == "agreed"; }));

    const std::optional<Value> mine = only_friend(asker);
    const std::optional<Value> theirs = only_friend(giver);

    same(field(mine, "id"), id);
    same(field(theirs, "id"), id);
    same(field(mine, "name"), std::string{"Komputer Huberta"});
    same(field(theirs, "name"), std::string{"Dla Ani"});
    ought(!field(mine, "print").empty());
    same(field(mine, "print"), field(theirs, "print"));

    // Kto pyta, pamięta adres, który przyjął; kto odpowiada — adres, z którego przyszło, z portem serwera.
    const Value* reaches = mine ? talcite::json::member(*mine, "reaches") : nullptr;

    ought(reaches != nullptr && reaches->array() != nullptr && !reaches->array()->empty() &&
          text_of(&reaches->array()->front()) == giver.address().spelled());

    const Value* back = theirs ? talcite::json::member(*theirs, "reaches") : nullptr;

    ought(back != nullptr && back->array() != nullptr && !back->array()->empty() &&
          text_of(&back->array()->front()) == asker.address().spelled());

    // Dziennik zaproszenia mówi, kto został znajomym; słowa u proszącego już nie ma.
    const std::optional<Invitation> given = giver.invitation(invitation);

    ought(given && std::any_of(given->log.begin(), given->log.end(), [](const Note& one) { return one.what == "befriended"; }));
    ought(!field(mine, "label").empty());
    ought(mine && talcite::json::member(*mine, "seen") != nullptr);

    const std::vector<Friend> stored = stored_agreed(asking / "stan");

    ought(stored.size() == 1 && stored.front().code.word.empty() && stored.front().key.size() == friend_key_size);
}

TRIAL("Znajomi: zaproszenie bez zgody na znajomość odmawia, a prośba zostaje z powodem") {
    const Film film = filmed("twa-znajomi-bez");
    const Giving giver = both(nooked("twa-znajomi-bez-daje"));
    const Giving asker = both(nooked("twa-znajomi-bez-prosi"));
    const auto [invitation, code] = giver.invited(proposed_for(film));

    static_cast<void>(befriended(asker, code, giver.address().spelled(), "Ktoś"));

    ought(eventually([&asker] { return field(only_friend(asker), "bond") == "refused"; }));
    same(field(only_friend(asker), "refusal"), std::string{"no-friendship"});
    ought(friends_of(giver).empty());

    // Zły kod to też odmowa na stałe — i dalej żadnego znajomego po drugiej stronie.
    const Giving other = both(nooked("twa-znajomi-bez-inny"));
    const auto [second, right] = giver.invited(friendly(film));

    std::string wrong = right.word;

    std::rotate(wrong.begin(), wrong.begin() + 1, wrong.end());

    static_cast<void>(befriended(other, Code{right.label, wrong}, giver.address().spelled(), "Zgadujący"));

    ought(eventually([&other] { return field(only_friend(other), "bond") == "refused"; }));
    same(field(only_friend(other), "refusal"), std::string{"denied"});
    ought(friends_of(giver).empty());
}

TRIAL("Znajomi: zawołanie w obie strony odświeża adresy i ostatnią rozmowę") {
    const Giving giver = both(nooked("twa-znajomi-wolanie-daje"));
    const Giving asker = both(nooked("twa-znajomi-wolanie-prosi"));
    const auto [invitation, code] = giver.invited(friends_only());
    const std::string id = befriended(asker, code, giver.address().spelled(), "Druga strona");

    ought(eventually([&giver] { return field(only_friend(giver), "bond") == "agreed"; }));
    ought(eventually([&asker] { return field(only_friend(asker), "bond") == "agreed"; }));

    const auto seen = [](const std::optional<Value>& one) {
        const Value* when = one ? talcite::json::member(*one, "seen") : nullptr;

        return when != nullptr && when->integer() != nullptr ? *when->integer() : std::int64_t{0};
    };

    const std::int64_t before = seen(only_friend(giver));

    std::this_thread::sleep_for(1100ms);

    ought(asker.asked("call", Object{{"friend", Value{id}}}).ok.has_value());
    ought(eventually([&giver, &seen, before] { return seen(only_friend(giver)) > before; }));
    ought(eventually([&asker, &seen, before] { return seen(only_friend(asker)) > before; }));
    same(field(only_friend(asker), "trouble"), std::string{});

    // Odpowiadający też umie zawołać — pod adresem, z którego przyszła prośba.
    ought(giver.asked("call", Object{{"friend", Value{id}}}).ok.has_value());

    const std::int64_t asked_at = seen(only_friend(asker));

    std::this_thread::sleep_for(1100ms);

    ought(giver.asked("call", Object{{"friend", Value{id}}}).ok.has_value());
    ought(eventually([&asker, &seen, asked_at] { return seen(only_friend(asker)) > asked_at; }));
    same(field(only_friend(giver), "trouble"), std::string{});

    // Nowa nazwa i „to mój komputer" — tylko u siebie.
    ought(asker.asked("friend", Object{{"friend", Value{id}}, {"name", Value{"Mój NAS"}}, {"mine", Value{true}}}).ok.has_value());
    same(field(only_friend(asker), "name"), std::string{"Mój NAS"});

    const std::optional<Value> marked = only_friend(asker);
    const Value* mine = marked ? talcite::json::member(*marked, "mine") : nullptr;

    ought(mine != nullptr && mine->boolean() != nullptr && *mine->boolean());
    same(field(only_friend(giver), "name"), std::string{"Znajomość"});
    same(asker.asked("friend", Object{{"friend", Value{id}}, {"name", Value{""}}}).error, std::string{"bad"});
    same(asker.asked("friend", Object{{"friend", Value{id}}, {"mine", Value{"tak"}}}).error, std::string{"bad"});
    same(asker.asked("call", Object{{"friend", Value{"0123"}}}).error, std::string{"unknown"});
}

TRIAL("Znajomi: zły klucz to odmowa, a obcy znak przyjaźni — nieznany") {
    const Giving giver = both(nooked("twa-znajomi-klucz-daje"));
    const Giving asker = both(nooked("twa-znajomi-klucz-prosi"));
    const auto [invitation, code] = giver.invited(friends_only());
    const std::string id = befriended(asker, code, giver.address().spelled(), "Druga strona");

    ought(eventually([&asker] { return field(only_friend(asker), "bond") == "agreed"; }));

    same(refusal(Visit::called(giver.address(), Kin{id, talcite::random(32)}, "obcy-komputer", ciphers(), twa::codecs::json())),
         std::string{"denied"});
    same(refusal(Visit::called(giver.address(), Kin{friend_id(), talcite::random(32)}, "obcy-komputer", ciphers(), twa::codecs::json())),
         std::string{"unknown"});

    ought(field(only_friend(giver), "bond") == "agreed");
}

TRIAL("Znajomi: usunięcie wymazuje u siebie od razu, a druga strona dowiaduje się pożegnaniem") {
    const stdfs::path leaving = nooked("twa-znajomi-koniec-prosi");
    const Giving giver = both(nooked("twa-znajomi-koniec-daje"));
    const Giving asker = both(leaving);
    const auto [invitation, code] = giver.invited(friends_only());
    const std::string id = befriended(asker, code, giver.address().spelled(), "Druga strona");

    ought(eventually([&giver] { return field(only_friend(giver), "bond") == "agreed"; }));
    ought(eventually([&asker] { return field(only_friend(asker), "bond") == "agreed"; }));

    ought(asker.asked("unfriend", Object{{"friend", Value{id}}}).ok.has_value());
    ought(friends_of(asker).empty());
    ought(eventually([&giver] { return friends_of(giver).empty(); }));

    // Klucz zniknął z dysku razem ze znajomym.
    const std::optional<std::string> kept = [&leaving]() -> std::optional<std::string> {
        std::ifstream secrets{leaving / "stan" / "friend-secrets.json", std::ios::binary};

        if (!secrets.is_open()) return std::nullopt;

        return std::string{std::istreambuf_iterator<char>{secrets}, std::istreambuf_iterator<char>{}};
    }();

    ought(kept.has_value());

    ought(kept && kept->find(id) == std::string::npos);
    same(asker.asked("unfriend", Object{{"friend", Value{id}}}).error, std::string{"unknown"});
}

TRIAL("Znajomi: prośba bez drugiej strony czeka i trzyma demona, póki jest słowo") {
    const Giving asker = both(nooked("twa-znajomi-czeka"));
    const auto spare = talcite::net::Address::loopback(talcite::net::Family::four, 9);

    const std::string nobody = befriended(asker, coined(Alphabet::mixed, {}), spare.spelled(), "Nikt");

    ought(eventually([&asker] { return !field(only_friend(asker), "trouble").empty(); }));
    same(field(only_friend(asker), "bond"), std::string{"asking"});
    same(field(only_friend(asker), "trouble"), std::string{"unreachable"});

    // Zawołać da się tylko znajomego, z którym jest zgoda.
    same(asker.asked("call", Object{{"friend", Value{nobody}}}).error, std::string{"unknown"});

    // Kłopot wraca po przerwie, nie w kółko: strona, która przyjmuje i od razu się rozłącza, widzi
    // kilka prób w półtorej sekundy przy przerwie 300 ms — nie dziesiątki.
    {
        talcite::net::Listener gate{talcite::net::Address::loopback(talcite::net::Family::four, 0)};
        std::atomic<int> knocks{0};
        std::atomic<bool> going{true};

        std::thread door{[&gate, &knocks, &going] {
            while (going.load()) {
                try {
                    talcite::net::Stream one = gate.accept(talcite::net::Patience{100}).await();

                    ++knocks;
                    one.close();
                } catch (const std::exception&) {
                }
            }
        }};

        static_cast<void>(befriended(asker, coined(Alphabet::mixed, {}), gate.mine().spelled(), "Zamknięte drzwi"));

        std::this_thread::sleep_for(1500ms);

        going = false;
        door.join();
        gate.close();

        ought(knocks.load() >= 2);
        ought(knocks.load() <= 10);
    }

    // Pod pierwszym adresem nikt, pod drugim ktoś, kto zaproszenia nie zna: nie wszyscy odmówili,
    // więc to kłopot na chwilę, a prośba czeka dalej.
    const Giving stranger = both(nooked("twa-znajomi-czeka-obcy"));
    const std::string mixed = befriended(asker, coined(Alphabet::mixed, {}), spare.spelled() + ", " + stranger.address().spelled(), "Obcy");

    ought(eventually([&asker, &mixed] {
        const std::vector<Value> all = friends_of(asker);

        return std::any_of(all.begin(), all.end(), [&mixed](const Value& one) {
            return text_of(talcite::json::member(one, "id")) == mixed && text_of(talcite::json::member(one, "trouble")) == "unknown" &&
                   text_of(talcite::json::member(one, "bond")) == "asking";
        });
    }));

    same(asker.asked("befriend", Object{{"code", Value{"nie-kod"}}, {"reaches", Value{""}}, {"name", Value{"x"}}}).error, std::string{"bad"});
    same(asker.asked("befriend", Object{{"code", Value{spelled(coined(Alphabet::mixed, {}))}}, {"reaches", Value{""}}, {"name", Value{""}}}).error,
         std::string{"bad"});

    const Giving giver_only{nooked("twa-znajomi-czeka-sam")};

    same(giver_only.asked("befriend", Object{{"code", Value{spelled(coined(Alphabet::mixed, {}))}}, {"reaches", Value{""}}, {"name", Value{"x"}}}).error,
         std::string{"not-taking"});
}

TRIAL("Znajomi: zawołanie szuka też majakiem, jedno naraz, a odmowa mówi, kto kogo nie zna") {
    const stdfs::path asking = nooked("twa-znajomi-krag-prosi");
    const Giving giver{nooked("twa-znajomi-krag-daje"), Arranged{0, std::uint16_t{0}, nullptr, 300ms, true}};
    const Giving asker = both(asking);

    ought(giver.beacon().has_value());

    if (!giver.beacon()) return;

    const auto [invitation, code] = giver.invited(friends_only());
    const std::string id = befriended(asker, code, giver.address().spelled(), "Druga strona");

    ought(eventually([&giver] { return field(only_friend(giver), "bond") == "agreed"; }));
    ought(eventually([&asker] { return field(only_friend(asker), "bond") == "agreed"; }));

    const std::vector<Friend> stored = stored_agreed(asking / "stan");

    same(stored.size(), std::size_t{1});

    if (stored.size() != 1) return;

    Taking how{agreed(), ciphers()};

    how.beacon = *giver.beacon();
    how.beacon_to = {talcite::net::Address::loopback(talcite::net::Family::four, *giver.beacon())};
    how.seeking = talcite::net::Patience{1500};

    // Majak odpowiada tylko za znajomych, z którymi jest zgoda — nie za prośbę, która czeka.
    const std::string waiting =
        befriended(giver, coined(Alphabet::mixed, {}), talcite::net::Address::loopback(talcite::net::Family::four, 9).spelled(), "Nikt");

    ought(decent_friend_id(waiting));
    ought(whereabouts({}, friend_label(waiting), false, how, twa::codecs::json()).await().empty());

    // Znak prośby, która czeka, nie otwiera rozmowy znajomego — klucza jeszcze nie ma.
    same(refusal(Visit::called(giver.address(), Kin{waiting, talcite::random(friend_key_size)}, "obcy-komputer", ciphers(),
                               twa::codecs::json())),
         std::string{"unknown"});

    talcite::Loop loop;
    Kindred kith;
    Circle circle{kith, how, twa::codecs::json(), Pace{}, loop};

    // Zapamiętany adres już nieważny — znajomego znajduje majak w tej sieci. Drugie zawołanie
    // w trakcie pierwszego to to samo zawołanie.
    Friend moved = stored.front();

    moved.reaches = {talcite::net::Address::loopback(talcite::net::Family::four, 9).spelled()};
    moved.seen.reset();
    kith.all = {moved};

    circle.called(id);
    circle.called(id);

    ought(awaited(loop, [&circle] { return !circle.working(); }));
    same(kith.changes, 1);
    same(kith.all.front().trouble, std::string{});
    ought(kith.all.front().seen.has_value());
    ought(std::find(kith.all.front().reaches.begin(), kith.all.front().reaches.end(), giver.address().spelled()) !=
          kith.all.front().reaches.end());

    // Znak, którego druga strona nie zna — nas już tam nie ma; ten sam znak z innym kluczem — klucze się rozeszły.
    Friend forgotten = stored.front();

    forgotten.id = friend_id();
    forgotten.reaches = {giver.address().spelled()};

    Friend forged = stored.front();

    forged.key = talcite::random(friend_key_size);
    forged.reaches = {giver.address().spelled()};
    kith.all = {forgotten, forged};

    circle.called(forgotten.id);

    ought(awaited(loop, [&circle] { return !circle.working(); }));

    circle.called(forged.id);

    ought(awaited(loop, [&circle] { return !circle.working(); }));
    same(kith.all.front().trouble, std::string{"unknown-friend"});
    same(kith.all.back().trouble, std::string{"wrong-key"});

    circle.close();
}

TRIAL("Znajomi: krzywa prośba — krótka połowa klucza, znak, który już jest, i przywitanie z dwoma znakami") {
    const Giving giver = both(nooked("twa-znajomi-krzywe-daje"));
    const auto [invitation, code] = giver.invited(friends_only());
    const std::string id = friend_id();
    const std::string misunderstood = "The other side did not understand: bad.";

    Visit visit = giver.visit(code).timeout(patience).await();

    same(failure(visit.befriend(id, talcite::random(friend_key_size / 2), Bearings{})), misunderstood);
    ought(friends_of(giver).empty());

    const Befriended got = visit.befriend(id, talcite::random(friend_key_size), Bearings{}).timeout(patience).await();

    same(got.half.size(), friend_key_size);
    same(failure(visit.befriend(id, talcite::random(friend_key_size), Bearings{})), misunderstood);
    same(friends_of(giver).size(), std::size_t{1});

    visit.close();

    // Przywitanie ze znakiem zaproszenia i znakiem przyjaźni naraz to odmowa, nie wybór jednego z nich.
    const twa::codecs::Json json = twa::codecs::json();

    talcite::net::Stream stream = talcite::net::Stream::connect(giver.address(), patience).await();

    greet(stream, json,
          Value{Object{{"versions", Value{talcite::json::Array{Value{wire_version}, Value{wire_version}}}},
                       {"label", Value{code.label}},
                       {"friend", Value{id}},
                       {"person", Value{"komputer-ani"}}}},
          patience)
        .await();

    same(text_of(talcite::json::member(greeted(stream, json, patience).await(), "refused")), std::string{"bad"});
}
