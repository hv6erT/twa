#include "twa/source.hpp"

#include <algorithm>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "talcite/loop.hpp"
#include "twa/settings.hpp"

// **Szwy źródeł danych o pozycjach**: `Source` mówi, co źródło umie, `Fetcher` pobiera po HTTP,
// a `Vault` trzyma sekrety — klucze do usług. Rdzeń twa zna tylko szwy; źródła (TMDB, a potem
// TVmaze i Wikidata) żyją obok, w `sources/`, i dostają `Fetcher` i `Vault` od tego, kto składa
// program. Dzięki temu próba źródła idzie na atrapie pobierania z nagranymi odpowiedziami, a próba
// ekranu — na atrapie źródła, i żadna nie idzie do sieci.
namespace twa::shelf {

// Źródło, które seriali nie zna, nie zna też ich odcinków — odpowiada pustą listą, a nie odmową:
// brak odcinków nie jest kłopotem źródła, tylko granicą tego, co umie.
talcite::Promise<std::vector<Card>> Source::episodes(Candidate, int, Tongue) {
    return talcite::Promise<std::vector<Card>>{[](auto resolve, auto) { resolve(std::vector<Card>{}); }};
}

// **Dopełnianie po identyfikatorze.** Źródło, które nie szuka albo szuka czego innego, może dołożyć do już
// rozpoznanej karty to, co wie po jej identyfikatorach (`knows`, `added`). Domyślnie nie wie nic.
bool Source::knows(const Card&) const { return false; }

talcite::Promise<Description> Source::added(Card, Tongue) {
    return talcite::Promise<Description>{[](auto resolve, auto) { resolve(Description{}); }};
}

// **Obraz po identyfikatorze** (L12d): źródło, które trzyma obrazy pod identyfikatorami karty (okładki
// Cover Art Archive), mówi tu „tak” i daje obraz bez adresu w kandydacie. Domyślnie nie — plakaty
// filmów przychodzą adresem od źródła, które kandydata znalazło.
bool Source::pictures(const Card&) const { return false; }

// Adres wpisu karty u źródła — do „Źródła:" przy podpowiedzi. Pusty, gdy źródło karty nie zna.
std::string Source::address(const Card&) const { return {}; }

namespace {

// `HttpClient` z talcite pod szwem — domyślny sposób pobierania. **User-Agent** idzie z każdym
// zapytaniem do każdego źródła, chyba że źródło podało własny: Wikimedia wymaga go z nazwą, wersją
// i kontaktem, a zapytania bez niego trafiają do najciaśniejszego limitu i dostają 429. Napis składa
// ten, kto składa program (wersja i kontakt z CMake), więc rdzeń nie zna ani jednego, ani drugiego.
class Http : public Fetcher {
public:
    Http(talcite::net::HttpClient client, std::string agent) : client_(std::move(client)), agent_(std::move(agent)) {}

    [[nodiscard]] std::string_view name() const override { return "talcite HTTP"; }

    [[nodiscard]] talcite::Promise<talcite::net::Response> get(talcite::net::Request request) override {
        const bool told = std::any_of(request.headers.begin(), request.headers.end(), [](const talcite::net::Header& one) {
            constexpr std::string_view wanted = "user-agent";

            return std::equal(one.name.begin(), one.name.end(), wanted.begin(), wanted.end(), [](char left, char right) {
                return (left >= 'A' && left <= 'Z' ? static_cast<char>(left - 'A' + 'a') : left) == right;
            });
        });

        if (!agent_.empty() && !told) request.headers.push_back(talcite::net::Header{"User-Agent", agent_});

        return client_.get(std::move(request));
    }

private:
    talcite::net::HttpClient client_;
    std::string agent_;
};

// **Sekrety w ustawieniach**, w sekcji `keys`: jeden wpis na usługę, a nazwa w sejfie to nazwa
// wpisu. Plik ustawień jest dzięki temu jeden, z prawami tylko dla właściciela zakładanymi przed
// pierwszym bajtem, a klucz wpisuje się na stronie „Klucze" w oknie opcji, gdzie stoi w kropkach.
//
// Magazyn ustawień czyta się i pisze **na wątku pętli**, a źródło pyta sejf skądkolwiek — także
// z puli, po ponowieniu. Sejf pamięta więc pętlę, na której powstał, i każde pytanie przenosi na
// nią. Pusty wpis to brak klucza, tak jak wpis, którego nie ma.
class Keyring : public Vault {
public:
    explicit Keyring(Settings& settings) : settings_(&settings), loop_(talcite::Loop::current()) {
        if (loop_ == nullptr) throw std::logic_error{"The settings vault needs the loop that reads the settings."};
    }

    [[nodiscard]] std::string_view name() const override { return "settings"; }

    [[nodiscard]] talcite::Promise<std::optional<std::string>> secret(std::string name) override {
        Settings* const settings = settings_;

        return arrived().on(*loop_).then([settings, name = std::move(name)]() -> std::optional<std::string> {
            if (!settings->has("keys", name)) return std::nullopt;

            std::string made = settings->get<std::string>("keys", name);

            if (made.empty()) return std::nullopt;

            return made;
        });
    }

    [[nodiscard]] talcite::Promise<void> keep(std::string name, std::string value) override {
        Settings* const settings = settings_;

        return arrived().on(*loop_).then([settings, name = std::move(name), value = std::move(value)] {
            settings->set("keys", name, value);

            return settings->write();
        });
    }

private:
    [[nodiscard]] static talcite::Promise<void> arrived() {
        return talcite::Promise<void>{[](auto resolve, auto) { resolve(); }};
    }

    Settings* settings_;
    talcite::Loop* loop_;
};

}

SourceTrouble::SourceTrouble(Why why, const std::string& said) : talcite::Trouble(said), why_(why) {}

// Uścisk TLS, któremu przejściówka umiała podać powód (szyfry, zaufanie, termin, nazwa) — albo nic.
// Kłopot bez powodu mówi się jak każda inna zepsuta rozmowa ze źródłem.
const talcite::net::TlsTrouble* insecure(const std::exception& why) {
    const auto* made = dynamic_cast<const talcite::net::TlsTrouble*>(&why);

    return made != nullptr && made->why() != talcite::net::TlsTrouble::Why::other ? made : nullptr;
}

std::shared_ptr<Fetcher> fetcher(talcite::net::HttpClient client, std::string agent) {
    return std::make_shared<Http>(std::move(client), std::move(agent));
}

std::shared_ptr<Vault> vault(Settings& settings) { return std::make_shared<Keyring>(settings); }

}
