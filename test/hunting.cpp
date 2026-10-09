#include "twa/plan.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/seam.hpp"
#include "talcite/tls.hpp"
#include "twa/codecs.hpp"
#include "twa/shelf.hpp"

#include "xml.hpp"

#include "proving.hpp"
#include "stage.hpp"

// Dopasowanie planu do źródeł — na atrapie źródła, która odpowiada z tabeli: tytuł z rozpoznania →
// kandydaci albo kłopot. Plan i dopasowanie biegną na puli i nie wracają na pętlę, więc próby czekają
// na obietnicę wprost.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

stdfs::path pathed(const std::string& one) { return talcite::fs::from_string(one); }

std::string slashed(const stdfs::path& one) {
    std::string made = talcite::fs::to_string(one);

    std::replace(made.begin(), made.end(), '\\', '/');

    return made;
}

stdfs::path put(const stdfs::path& root, const std::string& relative, const std::string& content = "x") {
    const stdfs::path where = root / pathed(relative);

    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << content;

    return where;
}

Library film(const stdfs::path& root) { return Library{root, Layout::jellyfin, Realm::film}; }

Plan plan(const Library& on) { return planned(on, twa::codecs::Xml{talcite::adapters::pugixml::codec()}).await(); }

Candidate movie(std::string title, std::optional<int> year, std::string id, std::string original = {}) {
    Candidate made;

    made.source = "atrapa";
    made.id = std::move(id);
    made.card.identity.title = std::move(title);
    made.card.identity.years.from = year;
    made.poster = "/" + made.id + ".jpg";

    if (!original.empty()) made.card.description.set(Trait::original, original);

    return made;
}

// Odpowiedź atrapy na jeden tytuł: kandydaci albo kłopot.
struct Answer {
    std::vector<Candidate> candidates;
    std::optional<SourceTrouble::Why> trouble;
    std::optional<talcite::net::TlsTrouble::Why> handshake;
};

class Scripted : public Source {
public:
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::Promise<talcite::Bytes>{
            [](auto, auto reject) { reject(std::make_exception_ptr(std::runtime_error{"No posters here."})); }};
    }

    explicit Scripted(std::map<std::string, Answer> answers, bool movies = true)
        : answers_(std::move(answers)), movies_(movies) {}

    [[nodiscard]] std::string_view name() const override { return "atrapa"; }


    [[nodiscard]] std::string_view id() const override { return "atrapa"; }

    [[nodiscard]] bool suits(Kind kind) const override { return movies_ && kind == Kind::movie; }

    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity wanted, Tongue) override {
        calls.fetch_add(1);

        {
            const std::lock_guard<std::mutex> held{guard_};

            asked_.push_back(wanted.title);
        }

        const auto found = answers_.find(wanted.title);
        const Answer answer = found == answers_.end() ? Answer{} : found->second;

        return talcite::Promise<std::vector<Candidate>>{[answer](auto resolve, auto reject) {
            if (answer.handshake) {
                reject(std::make_exception_ptr(talcite::net::TlsTrouble{*answer.handshake, "Uścisk odrzucony.", "api.atrapa.test"}));

                return;
            }

            if (answer.trouble) {
                reject(std::make_exception_ptr(SourceTrouble{*answer.trouble, "Atrapa odmawia."}));

                return;
            }

            resolve(answer.candidates);
        }};
    }

    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        return talcite::Promise<Card>{[one](auto resolve, auto) { resolve(one.card); }};
    }

    [[nodiscard]] std::vector<std::string> asked() const {
        const std::lock_guard<std::mutex> held{guard_};

        std::vector<std::string> made = asked_;

        std::sort(made.begin(), made.end());

        return made;
    }

    std::atomic<int> calls{0};

private:
    std::map<std::string, Answer> answers_;
    bool movies_ = true;

    mutable std::mutex guard_;
    std::vector<std::string> asked_;
};

// Atrapa, która trzyma odpowiedzi, dopóki próba ich nie puści — żeby policzyć, ile pytań jest naraz
// w locie. Puszczone odpowiadają pustą listą.
class Parked : public Source {
public:
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::Promise<talcite::Bytes>{
            [](auto, auto reject) { reject(std::make_exception_ptr(std::runtime_error{"No posters here."})); }};
    }

    [[nodiscard]] std::string_view name() const override { return "parking"; }

    [[nodiscard]] std::string_view id() const override { return "parking"; }

    [[nodiscard]] bool suits(Kind) const override { return true; }

    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        return talcite::Promise<std::vector<Candidate>>{[this](auto resolve, auto) {
            const std::lock_guard<std::mutex> held{guard_};

            waiting_.push_back(std::move(resolve));
        }};
    }

    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        return talcite::Promise<Card>{[one](auto resolve, auto) { resolve(one.card); }};
    }

    [[nodiscard]] std::size_t parked() const {
        const std::lock_guard<std::mutex> held{guard_};

        return waiting_.size();
    }

    void released() {
        std::vector<talcite::Promise<std::vector<Candidate>>::Resolve> going;

        {
            const std::lock_guard<std::mutex> held{guard_};

            going.swap(waiting_);
        }

        for (auto& one : going) one(std::vector<Candidate>{});
    }

private:
    mutable std::mutex guard_;
    std::vector<talcite::Promise<std::vector<Candidate>>::Resolve> waiting_;
};

const std::map<std::string, Answer>& table() {
    static const std::map<std::string, Answer> made{
        {"heat", Answer{{movie("Gorączka", 1995, "949", "Heat")}, std::nullopt}},
        {"goraczka", Answer{{movie("Gorączka", 1995, "949", "Heat")}, std::nullopt}},
        {"solaris", Answer{{movie("Solaris", 1972, "593"), movie("Solaris", 2002, "2103")}, std::nullopt}},
        {"popsute", Answer{{}, SourceTrouble::Why::broken}},
    };

    return made;
}

Search searched(const std::shared_ptr<Scripted>& one, std::size_t most = 8) {
    Search made;

    made.sources.push_back(talcite::Seam<Source>{one});
    made.tongue = Tongue{"pl-PL", "en-US"};
    made.most = most;

    return made;
}

Plan hunted(const Library& on, const std::shared_ptr<Scripted>& one, std::shared_ptr<Tally> tally = {}) {
    return matched(plan(on), searched(one), twa::codecs::json(), std::move(tally)).await();
}

const Placement& at(const Plan& from, const std::string& relative) {
    for (const Placement& one : from.placements)
        if (slashed(one.from) == relative) return one;

    throw std::runtime_error{"Nie ma pozycji " + relative + "."};
}

std::size_t index_of(const Plan& from, const std::string& relative) {
    for (std::size_t made = 0; made < from.placements.size(); ++made)
        if (slashed(from.placements[made].from) == relative) return made;

    throw std::runtime_error{"Nie ma pozycji " + relative + "."};
}

std::string remembered(const stdfs::path& root) {
    std::ifstream input{root / ".twa" / "matches.json", std::ios::binary};

    return std::string{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

}

TRIAL("Dopasowanie: niepewna pozycja idzie za kandydatem, który rozstrzyga") {
    const stdfs::path root = nooked("twa-dopasowanie-pewne");

    put(root, "heat.mkv");
    put(root, "heat.en.srt");

    const Plan local = plan(film(root));

    same(at(local, "heat.mkv").standing, Standing::doubtful);

    const auto source = std::make_shared<Scripted>(table());
    const Plan made = hunted(film(root), source);
    const Placement& one = at(made, "heat.mkv");

    same(one.standing, Standing::certain);
    same(one.candidates.size(), std::size_t{1});
    same(one.chosen, std::optional<std::size_t>{0});
    ought(!one.confirmed);
    same(slashed(one.to), std::string{"Heat (1995)"});
    same(one.steps.size(), std::size_t{4});
    ought(std::holds_alternative<Moved>(one.steps[1]));
    same(slashed(std::get<Moved>(one.steps[1]).to), std::string{"Heat (1995)/Heat (1995).mkv"});
    same(slashed(std::get<Moved>(one.steps[2]).to), std::string{"Heat (1995)/Heat (1995).en.srt"});

    // Za kandydatem idzie też NFO z jego opisem (L7) — ostatnie, nowe, pod nazwą wideo.
    ought(std::get<Wrote>(one.steps[3]) == (Wrote{"Heat (1995)/Heat (1995).nfo", true}));

    // Rozpoznanie lokalne zostaje, jakie było — do niego wraca cofnięcie wyboru.
    same(one.recognition->identity.title, at(local, "heat.mkv").recognition->identity.title);
    ought(made.hitches.empty());
    ought(made.clashes.empty());
}

TRIAL("Dopasowanie: bez rozstrzygnięcia pozycja czeka z kandydatami") {
    const stdfs::path root = nooked("twa-dopasowanie-remake");

    put(root, "solaris.mkv");

    const Plan local = plan(film(root));
    const auto source = std::make_shared<Scripted>(table());
    const Plan made = hunted(film(root), source);
    const Placement& one = at(made, "solaris.mkv");

    same(one.standing, Standing::doubtful);
    same(one.candidates.size(), std::size_t{2});
    ought(!one.chosen.has_value());
    same(slashed(one.to), slashed(at(local, "solaris.mkv").to));
    same(one.candidates.front().candidate.id, std::string{"593"});
}

TRIAL("Dopasowanie: pozycje pewne i w porządku nie pytają źródła") {
    const stdfs::path root = nooked("twa-dopasowanie-pewne-bez-pytan");

    put(root, "Heat (1995)/Heat (1995).mkv");
    put(root, "Alien (1979).mkv");

    const auto source = std::make_shared<Scripted>(table());
    const auto tally = std::make_shared<Tally>();
    const Plan made = hunted(film(root), source, tally);

    same(source->calls.load(), 0);
    same(tally->whole.load(), std::size_t{0});
    same(at(made, "Heat (1995)").standing, Standing::tidy);
    same(at(made, "Alien (1979).mkv").standing, Standing::certain);
    ought(!stdfs::exists(root / ".twa" / "matches.json"));
}

TRIAL("Dopasowanie: źródło nie pasujące do rodzaju nie jest pytane") {
    const stdfs::path root = nooked("twa-dopasowanie-rodzaj");

    put(root, "heat.mkv");

    const auto source = std::make_shared<Scripted>(table(), false);
    const Plan made = hunted(film(root), source);

    same(source->calls.load(), 0);
    same(at(made, "heat.mkv").standing, Standing::doubtful);
}

TRIAL("Dopasowanie: brak klucza to jeden kłopot i źródło zamknięte do końca") {
    const stdfs::path root = nooked("twa-dopasowanie-klucz");

    std::map<std::string, Answer> keyless;

    for (const std::string name : {"a", "b", "c", "d", "e", "f", "g", "h"}) {
        put(root, "film" + name + ".mkv");
        keyless.emplace("film" + name, Answer{{}, SourceTrouble::Why::keyless});
    }

    const auto source = std::make_shared<Scripted>(keyless);
    const auto tally = std::make_shared<Tally>();
    const Plan made = hunted(film(root), source, tally);

    same(made.hitches.size(), std::size_t{1});
    same(made.hitches.front().source, std::string{"atrapa"});
    ought(made.hitches.front().why == SourceTrouble::Why::keyless);
    same(made.hitches.front().said, std::string{"Atrapa odmawia."});

    // Po pierwszej odmowie nikt już nie pyta: najwyżej tyle pytań, ile pomp szło naraz.
    ought(source->calls.load() <= 4);
    same(tally->done.load(), std::size_t{8});

    for (const Placement& one : made.placements) same(one.standing, Standing::doubtful);
}

TRIAL("Dopasowanie: zepsuta rozmowa nie zamyka źródła") {
    const stdfs::path root = nooked("twa-dopasowanie-zepsute");

    put(root, "popsute.mkv");
    put(root, "heat.mkv");

    const auto source = std::make_shared<Scripted>(table());
    const Plan made = hunted(film(root), source);

    same(made.hitches.size(), std::size_t{1});
    ought(made.hitches.front().why == SourceTrouble::Why::broken);
    same(at(made, "heat.mkv").standing, Standing::certain);
    same(source->asked(), (std::vector<std::string>{"heat", "popsute"}));
}

// Odmowa uścisku TLS z powodem trafia do planu z powodem i nazwą serwera — raz na źródło i powód, bo
// każde następne pytanie skończy się tak samo; inny powód to osobny kłopot. Źródła nie zamyka: to
// zepsuta rozmowa, nie klucz. Uścisk bez powodu to zwykła zepsuta rozmowa.
TRIAL("Dopasowanie: odmowa uścisku TLS w planie z powodem i nazwą serwera") {
    const stdfs::path root = nooked("twa-dopasowanie-uscisk");

    std::map<std::string, Answer> refused;

    for (const std::string name : {"a", "b", "c"}) {
        put(root, "film" + name + ".mkv");
        refused.emplace("film" + name, Answer{{}, std::nullopt, talcite::net::TlsTrouble::Why::ciphers});
    }

    put(root, "filmd.mkv");
    refused.emplace("filmd", Answer{{}, std::nullopt, talcite::net::TlsTrouble::Why::untrusted});
    put(root, "filme.mkv");
    refused.emplace("filme", Answer{{}, std::nullopt, talcite::net::TlsTrouble::Why::other});

    const auto source = std::make_shared<Scripted>(refused);
    const Plan made = hunted(film(root), source);

    same(made.hitches.size(), std::size_t{3});
    same(source->calls.load(), 5);

    std::size_t ciphers = 0;
    std::size_t untrusted = 0;
    std::size_t plain = 0;

    for (const Hitch& one : made.hitches) {
        same(one.source, std::string{"atrapa"});
        ought(one.why == SourceTrouble::Why::broken);
        same(one.said, std::string{"Uścisk odrzucony."});

        if (one.secure == talcite::net::TlsTrouble::Why::other) {
            ++plain;
            ought(one.host.empty());

            continue;
        }

        same(one.host, std::string{"api.atrapa.test"});

        if (one.secure == talcite::net::TlsTrouble::Why::ciphers) ++ciphers;
        if (one.secure == talcite::net::TlsTrouble::Why::untrusted) ++untrusted;
    }

    same(ciphers, std::size_t{1});
    same(untrusted, std::size_t{1});
    same(plain, std::size_t{1});
}

TRIAL("Dopasowanie: dwie pozycje za jednym kandydatem kolidują") {
    const stdfs::path root = nooked("twa-dopasowanie-kolizja");

    put(root, "heat.mkv");
    put(root, "goraczka.mkv");

    const Plan made = hunted(film(root), std::make_shared<Scripted>(table()));

    same(at(made, "heat.mkv").standing, Standing::clashing);
    same(at(made, "goraczka.mkv").standing, Standing::clashing);
    same(made.clashes.size(), std::size_t{1});
    same(slashed(made.clashes.front().at), std::string{"Heat (1995)"});
}

TRIAL("Dopasowanie: kandydatów najwyżej tylu, ile każe wyszukanie") {
    const stdfs::path root = nooked("twa-dopasowanie-ilu");

    put(root, "solaris.mkv");

    const auto source = std::make_shared<Scripted>(table());
    const Plan made = matched(plan(film(root)), searched(source, 1), twa::codecs::json()).await();

    same(at(made, "solaris.mkv").candidates.size(), std::size_t{1});

    // Jeden kandydat po przycięciu rozstrzyga — przycina się po ocenie, nie przed.
    same(at(made, "solaris.mkv").standing, Standing::certain);
}

TRIAL("Dopasowanie: przerwane przed startem niczego nie pyta") {
    const stdfs::path root = nooked("twa-dopasowanie-przerwane");

    put(root, "heat.mkv");
    put(root, "solaris.mkv");

    const auto source = std::make_shared<Scripted>(table());
    const auto tally = std::make_shared<Tally>();

    tally->halted.store(true);

    const Plan made = hunted(film(root), source, tally);

    same(source->calls.load(), 0);
    same(tally->whole.load(), std::size_t{2});
    same(tally->done.load(), std::size_t{0});
    same(at(made, "heat.mkv").standing, Standing::doubtful);
    ought(at(made, "heat.mkv").candidates.empty());
}

TRIAL("Pamięć: drugi przebieg nie pyta sieci, zmieniony plik — pyta") {
    const stdfs::path root = nooked("twa-pamiec-drugi");

    put(root, "heat.mkv");
    put(root, "solaris.mkv");

    const auto first = std::make_shared<Scripted>(table());

    (void)hunted(film(root), first);

    same(first->calls.load(), 2);

    const std::string written = remembered(root);

    ought(written.find("\"heat.mkv\"") != std::string::npos);
    ought(written.find("\"949\"") != std::string::npos);
    ought(written.find("\"Heat\"") != std::string::npos);
    ought(written.find("\"/949.jpg\"") != std::string::npos);

    const auto second = std::make_shared<Scripted>(table());
    const Plan again = hunted(film(root), second);

    same(second->calls.load(), 0);
    same(at(again, "heat.mkv").standing, Standing::certain);
    same(slashed(at(again, "heat.mkv").to), std::string{"Heat (1995)"});
    same(at(again, "solaris.mkv").candidates.size(), std::size_t{2});
    same(at(again, "solaris.mkv").candidates[1].candidate.card.identity.years.from, std::optional<int>{2002});

    put(root, "heat.mkv", "dłuższa treść");

    const auto third = std::make_shared<Scripted>(table());

    (void)hunted(film(root), third);

    same(third->asked(), (std::vector<std::string>{"heat"}));
}

// Szew JSON, który czyta jak prawdziwy, a każdego zapisu odmawia — tak wygląda pamięć, której nie da się
// zapisać (pełny dysk, napis, którego JSON nie przyjmie).
class Unwritable : public talcite::Codec<talcite::json::Value> {
public:
    [[nodiscard]] std::string_view name() const override { return "unwritable"; }

    [[nodiscard]] std::string decode(const talcite::Bytes& given, talcite::json::Value& into) override {
        return twa::codecs::json().provider().decode(given, into);
    }

    [[nodiscard]] std::string encode(const talcite::json::Value&, talcite::Bytes&) override { return "no room"; }
};

// Pamięć, której nie da się zapisać, nie psuje planu: dopasowanie kończy się z kandydatami, a następny
// przebieg po prostu pyta sieć. Wcześniej odmowa zapisu rzucała, zanim powstała obietnica zapisu,
// i dopasowanie nie rozstrzygało się nigdy — okno planu czekało bez końca.
TRIAL("Pamięć: odmowa zapisu nie zatrzymuje dopasowania") {
    const stdfs::path root = nooked("twa-pamiec-odmowa");

    put(root, "heat.mkv");

    const auto source = std::make_shared<Scripted>(table());
    const twa::codecs::Json refusing{std::make_shared<Unwritable>()};

    const Plan made = matched(plan(film(root)), searched(source), refusing, {}).await();

    same(at(made, "heat.mkv").standing, Standing::certain);
    ought(!stdfs::exists(root / ".twa" / "matches.json"));
}

// Pozycja o nazwie spoza UTF-8 (katalog w Latin-1 ze starego archiwum): pamięć zapisuje się postacią
// przechowaną, a drugi przebieg ją rozpoznaje i nie pyta sieci — dawniej zapis pamięci odmawiał.
TRIAL("Pamięć: pozycja o nazwie spoza UTF-8 zapisuje się i wraca") {
#ifndef _WIN32
    const stdfs::path root = nooked("twa-pamiec-latin");
    const std::string odd = "Heat (1995) \xE9";

    put(root, odd + "/heat.mkv");

    std::error_code why;

    if (!stdfs::exists(root / stdfs::path{odd} / "heat.mkv", why)) return;

    const auto first = std::make_shared<Scripted>(table());

    (void)hunted(film(root), first);

    ought(first->calls.load() > 0);
    ought(remembered(root).find("\xEF\xBF\xBFHeat (1995) %E9") != std::string::npos);

    const auto second = std::make_shared<Scripted>(table());

    (void)hunted(film(root), second);

    same(second->calls.load(), 0);
#endif
}

TRIAL("Pamięć: zepsuty plik to pamięć pusta, a wpisy spoza planu schodzą") {
    const stdfs::path root = nooked("twa-pamiec-zepsuta");

    put(root, "heat.mkv");
    put(root, ".twa/matches.json", "{to nie jest json");

    const auto source = std::make_shared<Scripted>(table());

    (void)hunted(film(root), source);

    same(source->calls.load(), 1);
    ought(remembered(root).find("\"heat.mkv\"") != std::string::npos);

    put(root, "solaris.mkv");

    std::error_code why;

    stdfs::remove(root / "heat.mkv", why);

    (void)hunted(film(root), std::make_shared<Scripted>(table()));

    ought(remembered(root).find("\"heat.mkv\"") == std::string::npos);
    ought(remembered(root).find("\"solaris.mkv\"") != std::string::npos);
}

TRIAL("Pamięć: inna wersja pliku to pamięć pusta") {
    const stdfs::path root = nooked("twa-pamiec-wersja");

    put(root, "heat.mkv");
    put(root, ".twa/matches.json", R"({"version": 2, "entries": {}})");

    const auto source = std::make_shared<Scripted>(table());

    (void)hunted(film(root), source);

    same(source->calls.load(), 1);
}

TRIAL("Wybór: kandydat człowieka i „żaden z nich”") {
    const stdfs::path root = nooked("twa-wybor");

    put(root, "solaris.mkv");

    const Plan made = hunted(film(root), std::make_shared<Scripted>(table()));
    const std::size_t which = index_of(made, "solaris.mkv");
    const std::string local = slashed(made.placements[which].to);

    const Plan picked = chosen(made, which, 1).await();
    const Placement& one = picked.placements[which];

    same(one.chosen, std::optional<std::size_t>{1});
    ought(one.confirmed);
    same(one.standing, Standing::certain);
    same(slashed(one.to), std::string{"Solaris (2002)"});

    // „Żaden z nich" wraca do rozpoznania lokalnego, ale to też decyzja człowieka.
    const Plan undone = chosen(picked, which, std::nullopt).await();
    const Placement& back = undone.placements[which];

    ought(!back.chosen.has_value());
    ought(back.confirmed);
    same(back.standing, Standing::doubtful);
    same(slashed(back.to), local);

    threw(chosen(made, which, 2).await());
    threw(chosen(made, 9, std::nullopt).await());
}

TRIAL("Wybór: zapamiętany wraca w następnym przebiegu, „żaden” też") {
    const stdfs::path root = nooked("twa-wybor-pamiec");

    put(root, "solaris.mkv");

    const Plan made = hunted(film(root), std::make_shared<Scripted>(table()));
    const std::size_t which = index_of(made, "solaris.mkv");
    const Plan picked = chosen(made, which, 1).await();

    memorized(picked, twa::codecs::json()).await();

    ought(remembered(root).find("\"atrapa:2103\"") != std::string::npos);

    const auto source = std::make_shared<Scripted>(table());
    const Plan again = hunted(film(root), source);
    const Placement& one = at(again, "solaris.mkv");

    same(source->calls.load(), 0);
    same(one.chosen, std::optional<std::size_t>{1});
    ought(one.confirmed);
    same(one.standing, Standing::certain);
    same(slashed(one.to), std::string{"Solaris (2002)"});

    const Plan undone = chosen(again, index_of(again, "solaris.mkv"), std::nullopt).await();

    memorized(undone, twa::codecs::json()).await();

    ought(remembered(root).find("\"atrapa:2103\"") == std::string::npos);
    ought(remembered(root).find("\"chosen\": \"\"") != std::string::npos);

    const Plan third = hunted(film(root), std::make_shared<Scripted>(table()));

    ought(!at(third, "solaris.mkv").chosen.has_value());
    ought(at(third, "solaris.mkv").confirmed);
}

// „Żaden z nich" wygrywa z kandydatem, który rozstrzyga: następne dopasowanie nie wybiera za
// człowieka. Pozycja bez decyzji człowieka wybór w pamięci zdejmuje i wtedy program znów wybiera sam.
TRIAL("Wybór: zapamiętane „żaden” nie daje programowi wybrać rozstrzygającego") {
    const stdfs::path root = nooked("twa-wybor-zaden");

    put(root, "heat.mkv");

    const Plan made = hunted(film(root), std::make_shared<Scripted>(table()));
    const std::size_t which = index_of(made, "heat.mkv");

    same(made.placements[which].chosen, std::optional<std::size_t>{0});
    ought(!made.placements[which].confirmed);

    memorized(chosen(made, which, std::nullopt).await(), twa::codecs::json()).await();

    const Plan again = hunted(film(root), std::make_shared<Scripted>(table()));
    const Placement& one = at(again, "heat.mkv");

    ought(!one.chosen.has_value());
    ought(one.confirmed);
    same(one.standing, Standing::doubtful);

    Plan plain = again;

    plain.placements[index_of(plain, "heat.mkv")].confirmed = false;

    memorized(plain, twa::codecs::json()).await();

    ought(remembered(root).find("\"chosen\"") == std::string::npos);

    const Plan third = hunted(film(root), std::make_shared<Scripted>(table()));

    same(at(third, "heat.mkv").chosen, std::optional<std::size_t>{0});
}

// Wybór z listy, której pamięć nie zna (szukanie ręczne), zapisuje tę listę — inaczej następny
// przebieg nie znalazłby wybranego kandydata wśród zapamiętanych.
TRIAL("Wybór: kandydaci z szukania ręcznego idą do pamięci razem z wyborem") {
    const stdfs::path root = nooked("twa-wybor-reczny");

    put(root, "solaris.mkv");

    Plan made = hunted(film(root), std::make_shared<Scripted>(table()));
    const std::size_t which = index_of(made, "solaris.mkv");

    made.placements[which].candidates = ranked(Recognition{}, {movie("Solaris", 1968, "77777")});

    memorized(chosen(made, which, 0).await(), twa::codecs::json()).await();

    const std::string written = remembered(root);

    ought(written.find("\"atrapa:77777\"") != std::string::npos);
    ought(written.find("\"2103\"") == std::string::npos);

    const Plan again = hunted(film(root), std::make_shared<Scripted>(table()));
    const Placement& one = at(again, "solaris.mkv");

    same(one.chosen, std::optional<std::size_t>{0});
    same(one.candidates.front().candidate.id, std::string{"77777"});
    same(slashed(one.to), std::string{"Solaris (1968)"});
}

TRIAL("Wybór: zapamiętany także bez wcześniejszego wpisu") {
    const stdfs::path root = nooked("twa-wybor-bez-wpisu");

    put(root, "solaris.mkv");

    Plan made = hunted(film(root), std::make_shared<Scripted>(table()));

    std::error_code why;

    stdfs::remove(root / ".twa" / "matches.json", why);

    const Plan picked = chosen(made, index_of(made, "solaris.mkv"), 0).await();

    memorized(picked, twa::codecs::json()).await();

    const std::string written = remembered(root);

    ought(written.find("\"atrapa:593\"") != std::string::npos);
    ought(written.find("\"2103\"") != std::string::npos);

    // Nic do zmiany — nic do zapisu.
    stdfs::remove(root / ".twa" / "matches.json", why);

    memorized(plan(film(root)), twa::codecs::json()).await();

    ought(!stdfs::exists(root / ".twa" / "matches.json"));
}

TRIAL("Dopasowanie: w locie najwyżej cztery pozycje naraz") {
    const stdfs::path root = nooked("twa-dopasowanie-naraz");

    for (const std::string name : {"a", "b", "c", "d", "e", "f"}) put(root, "film" + name + ".mkv");

    const auto source = std::make_shared<Parked>();

    Search search;

    search.sources.push_back(talcite::Seam<Source>{source});

    const auto over = std::make_shared<std::atomic<bool>>(false);

    talcite::Promise<void> going = matched(plan(film(root)), search, twa::codecs::json()).then([over](const Plan&) {
        over->store(true);
    });

    going.start();

    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds{10};

    while (source->parked() < 4 && std::chrono::steady_clock::now() < until)
        std::this_thread::sleep_for(std::chrono::milliseconds{5});

    std::this_thread::sleep_for(std::chrono::milliseconds{100});

    same(source->parked(), std::size_t{4});

    while (!over->load() && std::chrono::steady_clock::now() < until) {
        source->released();

        std::this_thread::sleep_for(std::chrono::milliseconds{5});
    }

    ought(over->load());
}

TRIAL("Dopasowanie: katalog z filmem idzie za kandydatem w całości, a pamięć zna film w środku") {
    const stdfs::path root = nooked("twa-dopasowanie-katalog");

    put(root, "solaris.720p/solaris.720p.mkv");
    put(root, "solaris.720p/solaris.720p.pl.srt");

    const Plan made = hunted(film(root), std::make_shared<Scripted>(table()));
    const Plan picked = chosen(made, index_of(made, "solaris.720p"), 1).await();
    const Placement& one = at(picked, "solaris.720p");

    same(slashed(one.to), std::string{"Solaris (2002)"});
    same(one.steps.size(), std::size_t{4});
    same(slashed(std::get<Moved>(one.steps[1]).to), std::string{"Solaris (2002)/Solaris (2002).mkv"});
    same(slashed(std::get<Moved>(one.steps[2]).to), std::string{"Solaris (2002)/Solaris (2002).pl.srt"});
    ought(std::get<Wrote>(one.steps[3]) == (Wrote{"Solaris (2002)/Solaris (2002).nfo", true}));

    // Znacznik katalogu to film w środku: zmiana filmu nie rusza czasu katalogu, a pamięć i tak pyta.
    put(root, "solaris.720p/solaris.720p.mkv", "inny film, dłuższy");

    const auto again = std::make_shared<Scripted>(table());

    (void)hunted(film(root), again);

    same(again->calls.load(), 1);
}

TRIAL("Pamięć: zmieniony czas przy tym samym rozmiarze też pyta") {
    const stdfs::path root = nooked("twa-pamiec-czas");

    const stdfs::path file = put(root, "heat.mkv");

    (void)hunted(film(root), std::make_shared<Scripted>(table()));

    std::error_code why;

    stdfs::last_write_time(file, stdfs::last_write_time(file, why) - std::chrono::hours{48}, why);

    const auto again = std::make_shared<Scripted>(table());

    (void)hunted(film(root), again);

    same(again->calls.load(), 1);
}

TRIAL("Pamięć: przebieg z pamięci liczy postęp i oddaje plakaty") {
    const stdfs::path root = nooked("twa-pamiec-postep");

    put(root, "heat.mkv");
    put(root, "solaris.mkv");

    (void)hunted(film(root), std::make_shared<Scripted>(table()));

    const auto tally = std::make_shared<Tally>();
    const Plan again = hunted(film(root), std::make_shared<Scripted>(table()), tally);

    same(tally->whole.load(), std::size_t{2});
    same(tally->done.load(), std::size_t{2});
    same(at(again, "solaris.mkv").candidates[1].candidate.poster, std::string{"/2103.jpg"});
}

TRIAL("Pamięć: kandydat nieznanego rodzaju wypada, inna wersja pliku nic nie znaczy") {
    const stdfs::path root = nooked("twa-pamiec-rodzaj");

    put(root, "solaris.mkv");

    (void)hunted(film(root), std::make_shared<Scripted>(table()));

    const stdfs::path where = root / ".twa" / "matches.json";

    std::string text = remembered(root);

    const std::size_t kind = text.find("\"movie\"");

    ought(kind != std::string::npos);

    text.replace(kind, 7, "\"nonsense\"");

    std::ofstream{where, std::ios::binary | std::ios::trunc} << text;

    const Plan once = hunted(film(root), std::make_shared<Scripted>(table()));

    same(at(once, "solaris.mkv").candidates.size(), std::size_t{1});

    // Ten sam plik pod inną wersją to pamięć pusta — mimo zgodnych wpisów.
    text = remembered(root);

    const std::size_t version = text.find("\"version\": 1");

    ought(version != std::string::npos);

    text.replace(version, 12, "\"version\": 2");

    std::ofstream{where, std::ios::binary | std::ios::trunc} << text;

    const auto again = std::make_shared<Scripted>(table());

    (void)hunted(film(root), again);

    same(again->calls.load(), 1);
}

TRIAL("Pamięć: wybór samego dopasowania nie idzie do pamięci jako wybór człowieka") {
    const stdfs::path root = nooked("twa-pamiec-sam");

    put(root, "heat.mkv");

    const Plan made = hunted(film(root), std::make_shared<Scripted>(table()));

    same(at(made, "heat.mkv").chosen, std::optional<std::size_t>{0});

    memorized(made, twa::codecs::json()).await();

    ought(remembered(root).find("\"chosen\"") == std::string::npos);
}

TRIAL("Wybór: pozycja nieznana z kandydatem, którego ktoś dał, idzie za nim") {
    const stdfs::path root = nooked("twa-wybor-nieznana");

    put(root, "zbior/notatki.txt");

    Plan made = plan(film(root));
    const std::size_t which = index_of(made, "zbior");

    same(made.placements[which].standing, Standing::unknown);

    made.placements[which].candidates = ranked(Recognition{}, {movie("Gorączka", 1995, "949", "Heat")});

    const Plan picked = chosen(made, which, 0).await();

    same(picked.placements[which].standing, Standing::certain);
    same(slashed(picked.placements[which].to), std::string{"Heat (1995)"});

    const Plan undone = chosen(picked, which, std::nullopt).await();

    same(undone.placements[which].standing, Standing::unknown);
    ought(undone.placements[which].steps.empty());
    ought(undone.placements[which].confirmed);
}

namespace {

// Druga atrapa: własny identyfikator, jeden kandydat na każde pytanie, a szczegóły ze znakiem, że
// przyszły od niej.
class Second : public Source {
public:
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::Promise<talcite::Bytes>{
            [](auto, auto reject) { reject(std::make_exception_ptr(std::runtime_error{"No posters here."})); }};
    }

    explicit Second(std::optional<SourceTrouble::Why> trouble = std::nullopt, bool movies = true)
        : trouble_(trouble), movies_(movies) {}

    [[nodiscard]] std::string_view name() const override { return "Druga"; }

    [[nodiscard]] std::string_view id() const override { return "druga"; }

    [[nodiscard]] bool suits(Kind kind) const override { return movies_ && kind == Kind::movie; }

    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity wanted, Tongue tongue) override {
        told = tongue;

        return talcite::Promise<std::vector<Candidate>>{[trouble = trouble_, wanted](auto resolve, auto reject) {
            if (trouble) {
                reject(std::make_exception_ptr(SourceTrouble{*trouble, "Druga odmawia."}));

                return;
            }

            Candidate one = movie(wanted.title, 1990, "5");

            one.source = "druga";

            resolve(std::vector<Candidate>{one});
        }};
    }

    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        return talcite::Promise<Card>{[one](auto resolve, auto) {
            Card made = one.card;

            made.description.set(Trait::tagline, std::string{"z drugiej"});

            resolve(made);
        }};
    }

    Tongue told;

private:
    std::optional<SourceTrouble::Why> trouble_;
    bool movies_ = true;
};

Search both(std::vector<std::shared_ptr<Source>> sources, std::size_t most = 8) {
    Search made;

    for (std::shared_ptr<Source>& one : sources) made.sources.push_back(talcite::Seam<Source>{std::move(one)});

    made.tongue = Tongue{"pl-PL", "en-US"};
    made.most = most;

    return made;
}

Identity asked_for(std::string title, std::optional<int> year = std::nullopt) {
    Identity made;

    made.kind = Kind::movie;
    made.title = std::move(title);
    made.years.from = year;

    return made;
}

}

// Szukanie ręczne pyta wszystkie źródła, które znają rodzaj, w podanym języku, i ocenia kandydatów
// względem tego, czego szuka człowiek; wynik przycięty do `most`.
TRIAL("Szukanie ręczne: wszystkie źródła, ocena względem szukanego, przycięcie") {
    const auto second = std::make_shared<Second>();
    const std::vector<Ranked> found =
        sought(both({std::make_shared<Scripted>(table()), second}), asked_for("solaris", 2002)).await();

    same(found.size(), std::size_t{3});
    same(found.front().candidate.id, std::string{"2103"});
    same(second->told.language, std::string{"pl-PL"});

    const std::vector<Ranked> one = sought(both({std::make_shared<Scripted>(table()), second}, 1), asked_for("solaris", 1972)).await();

    same(one.size(), std::size_t{1});
    same(one.front().candidate.id, std::string{"593"});

    // Źródło, które rodzaju nie zna, nie jest pytane; bez żadnego — pusto.
    const auto skipped = std::make_shared<Scripted>(table(), false);

    ought(sought(both({skipped}), asked_for("solaris")).await().empty());
    same(skipped->calls.load(), 0);

    Identity series = asked_for("solaris");

    series.kind = Kind::series;

    ought(sought(both({std::make_shared<Scripted>(table())}), series).await().empty());
}

// Odmowa jednego źródła nie psuje wyniku innych; gdy nie odpowie żadne, obietnica niesie pierwszą
// odmowę — z powodem, żeby okno powiedziało, czemu nic nie ma. Błąd spoza źródeł to zepsuta rozmowa.
TRIAL("Szukanie ręczne: odmowa jednego źródła nie psuje innych, odmowa wszystkich idzie dalej") {
    const std::vector<Ranked> found =
        sought(both({std::make_shared<Second>(SourceTrouble::Why::keyless), std::make_shared<Scripted>(table())}),
               asked_for("heat"))
            .await();

    same(found.size(), std::size_t{1});

    // Odmowa klucza wygrywa z zepsutą rozmową w każdej kolejności.
    const auto why_of = [](std::vector<std::shared_ptr<Source>> sources) -> std::optional<SourceTrouble::Why> {
        try {
            (void)sought(both(std::move(sources)), asked_for("heat")).await();
        } catch (const SourceTrouble& trouble) {
            return trouble.why();
        }

        return std::nullopt;
    };

    same(why_of({std::make_shared<Second>(SourceTrouble::Why::broken), std::make_shared<Second>(SourceTrouble::Why::keyless)}),
         std::optional{SourceTrouble::Why::keyless});
    same(why_of({std::make_shared<Second>(SourceTrouble::Why::keyless), std::make_shared<Second>(SourceTrouble::Why::broken)}),
         std::optional{SourceTrouble::Why::keyless});
    // Dwie odmowy klucza przychodzą z puli w dowolnej kolejności — zostaje jedna z nich.
    const std::optional<SourceTrouble::Why> keyed =
        why_of({std::make_shared<Second>(SourceTrouble::Why::refused), std::make_shared<Second>(SourceTrouble::Why::keyless)});

    ought(keyed == SourceTrouble::Why::refused || keyed == SourceTrouble::Why::keyless);
    same(why_of({std::make_shared<Second>(SourceTrouble::Why::broken), std::make_shared<Second>(SourceTrouble::Why::broken)}),
         std::optional{SourceTrouble::Why::broken});

    bool broken = false;

    try {
        (void)sought(both({std::make_shared<Scripted>(table())}), asked_for("popsute")).await();
    } catch (const SourceTrouble& trouble) {
        broken = trouble.why() == SourceTrouble::Why::broken;
    }

    ought(broken);
}

// Szczegóły idą ze źródła, którego identyfikator nosi kandydat; kandydat nieznanego źródła to błąd.
TRIAL("Szczegóły: ze źródła kandydata, a bez niego błąd") {
    const Search search = both({std::make_shared<Scripted>(table()), std::make_shared<Second>()});

    Candidate theirs = movie("Heat", 1995, "5");

    theirs.source = "druga";

    const Card got = detailed(search, theirs).await().card;

    same(*got.description.get<std::string>(Trait::tagline), std::string{"z drugiej"});

    const Card ours = detailed(search, movie("Heat", 1995, "949")).await().card;

    ought(ours.description.get<std::string>(Trait::tagline) == nullptr);

    Candidate stray = movie("Heat", 1995, "1");

    stray.source = "nikt";

    threw(detailed(search, stray).await());
}

// Źródło, które rzuca, zanim odda obietnicę — szukanie i szczegóły (plakat idzie tą samą drogą). Okno, które przed
// wołaniem ustawiło znacznik „szukam", czeka na obietnicę: wyjątek z samego wołania szedłby obok
// niej i znacznik zostawał na zawsze, a każda następna próba dla tego kandydata była odrzucana.
TRIAL("Źródło rzucające przed obietnicą daje odmowę, nie wyjątek z wołania") {
    class Throwing : public Scripted {
    public:
        Throwing() : Scripted({}) {}

        [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
            throw std::runtime_error{"Atrapa rzuca."};
        }

        [[nodiscard]] talcite::Promise<Card> detail(Candidate, Tongue) override { throw std::runtime_error{"Atrapa rzuca."}; }

        [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
            throw std::runtime_error{"Atrapa rzuca."};
        }
    };

    const Search search = both({std::make_shared<Throwing>()});

    // Obietnice powstają poza `threw` — ten łapie wszystko, także wyjątek z samego wołania.
    std::optional<talcite::Promise<std::vector<Ranked>>> found;
    std::optional<talcite::Promise<Candidate>> card;

    try {
        found.emplace(sought(search, asked_for("heat")));
        card.emplace(detailed(search, movie("Heat", 1995, "949")));
    } catch (const std::exception&) {
    }

    ought(found.has_value() && card.has_value());

    if (found) threw(found->await());
    if (card) threw(card->await());
}

// Pamięć trzyma wszystkich kandydatów z sieci, a pozycja — przyciętych do `most`. Pozycja bez decyzji
// człowieka zapamiętanej listy nie rusza — inaczej każde „Wykonaj" ucinałoby pamięć do `most`.
TRIAL("Wybór: pozycja bez decyzji człowieka nie przycina zapamiętanych kandydatów") {
    const stdfs::path root = nooked("twa-wybor-przyciecie");

    put(root, "solaris.mkv");

    const Plan made = matched(plan(film(root)), searched(std::make_shared<Scripted>(table()), 1), twa::codecs::json()).await();

    same(at(made, "solaris.mkv").candidates.size(), std::size_t{1});
    ought(remembered(root).find("\"2103\"") != std::string::npos);
    ought(remembered(root).find("\"593\"") != std::string::npos);

    memorized(made, twa::codecs::json()).await();

    ought(remembered(root).find("\"2103\"") != std::string::npos);
    ought(remembered(root).find("\"593\"") != std::string::npos);
}
