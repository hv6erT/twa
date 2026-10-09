#include "kit/kit.hpp"

#include <algorithm>
#include <charconv>
#include <deque>
#include <map>
#include <mutex>
#include <system_error>
#include <utility>

#include "talcite/time.hpp"

// **Narzędzia źródeł** — to, czego potrzebuje każda przejściówka nad HTTP i JSON, a co nie należy do
// rdzenia: kolejka zapytań z wstrzymaniem po 429 i ponawianiem 5xx (`Queue`), kodowanie procentowe
// i odczyt pól JSON. TMDB i TVmaze stoją na tym samym; następne źródło (Wikidata, MusicBrainz) też.
namespace twa::sources::kit {

namespace json = talcite::json;

namespace {

// **Stan kolejki**: najwyżej `together` w locie, reszta czeka w kolejności przyjścia. `quiet` to chwila,
// do której po 429 nikt nie pyta — wstrzymanie dotyczy wszystkich, bo serwer liczy zapytania
// klucza albo adresu, a nie jednego wątku. `next` to najwcześniejsza chwila następnego startu przy
// usługach, które chcą odstępu (`spacing` — MusicBrainz i ListenBrainz: jedno na sekundę).
struct Lane {
    Lane(talcite::Seam<shelf::Fetcher> given, Pace paced) : fetcher(std::move(given)), pace(paced) {}

    talcite::Seam<shelf::Fetcher> fetcher;
    Pace pace;

    std::mutex guard;
    std::size_t busy = 0;
    std::deque<talcite::Promise<void>::Resolve> waiting;
    std::chrono::steady_clock::time_point quiet{};
    std::chrono::steady_clock::time_point next{};
};

using Shared = std::shared_ptr<Lane>;

talcite::Promise<void> entered(const Shared& held) {
    return talcite::Promise<void>{[held](auto resolve, auto) {
        {
            const std::lock_guard<std::mutex> locked{held->guard};

            if (held->busy >= std::max<std::size_t>(held->pace.together, 1)) {
                held->waiting.push_back(std::move(resolve));

                return;
            }

            ++held->busy;
        }

        resolve();
    }};
}

void left(const Shared& held) {
    talcite::Promise<void>::Resolve next;

    {
        const std::lock_guard<std::mutex> locked{held->guard};

        if (held->waiting.empty()) {
            --held->busy;
        } else {
            next = std::move(held->waiting.front());

            held->waiting.pop_front();
        }
    }

    if (next) next();
}

// Czekanie do końca wstrzymania, jeśli trwa, i do odstępu od poprzedniego startu. Chwilę startu bierze
// pod zamkiem dopiero ten, kto po przebudzeniu nie ma już na co czekać — kto obudził się za wcześnie
// albo przegrał wyścig z innym, liczy na nowo i czeka dalej. Dzięki temu odstęp dotyczy prawdziwych
// startów, a nie planów, które zegar spełnia z opóźnieniem.
talcite::Promise<void> quieted(const Shared& held) {
    const auto now = std::chrono::steady_clock::now();

    std::chrono::steady_clock::time_point until;

    {
        const std::lock_guard<std::mutex> locked{held->guard};

        until = std::max(held->quiet, held->next);

        if (until <= now) {
            held->next = now + held->pace.spacing;

            return talcite::Promise<void>{[](auto resolve, auto) { resolve(); }};
        }
    }

    return talcite::Time::later(std::chrono::ceil<std::chrono::milliseconds>(until - now)).then([held] { return quieted(held); });
}

void hushed(const Shared& held, std::chrono::milliseconds much) {
    const std::lock_guard<std::mutex> locked{held->guard};

    held->quiet = std::max(held->quiet, std::chrono::steady_clock::now() + much);
}

// Ile czekać po odmowie: `Retry-After` w sekundach, jeśli serwer powiedział, a inaczej `pause`
// podwajane z każdą próbą.
std::chrono::milliseconds waited(const talcite::net::Response& got, std::chrono::milliseconds pause, int attempt) {
    if (const std::string* said = got.header("retry-after")) {
        unsigned seconds = 0;

        const auto [end, why] = std::from_chars(said->data(), said->data() + said->size(), seconds);

        if (why == std::errc{} && end == said->data() + said->size()) return std::chrono::seconds{seconds};
    }

    return pause * (1 << std::min(attempt - 1, 10));
}

// Odpowiedź przez kolejkę: 429 i 5xx ponawiają się po wstrzymaniu, do `attempts` razy; każda inna
// odpowiedź — i ostatnia odmowa — wraca do źródła, które samo wie, co znaczy jego 401 czy 404.
talcite::Promise<talcite::net::Response> tried(const Shared& held, talcite::net::Request request, int attempt) {
    return entered(held)
        .then([held] { return quieted(held); })
        .then([held, request] { return held->fetcher.provider().get(request); })
        .finally([held] { left(held); })
        .then([held, request, attempt](talcite::net::Response got) -> talcite::Promise<talcite::net::Response> {
            const bool again = got.status == 429 || got.status >= 500;

            if (!again || attempt >= held->pace.attempts)
                return talcite::Promise<talcite::net::Response>{
                    [got = std::move(got)](auto resolve, auto) mutable { resolve(std::move(got)); }};

            hushed(held, waited(got, held->pace.pause, attempt));

            return tried(held, request, attempt + 1);
        });
}

}

struct Queue::Held : Lane {
    using Lane::Lane;
};

Queue::Queue(talcite::Seam<shelf::Fetcher> fetcher, Pace pace)
    : kept_(std::make_shared<Held>(std::move(fetcher), pace)) {}

talcite::Promise<talcite::net::Response> Queue::pulled(talcite::net::Request request) {
    return tried(kept_, std::move(request), 1);
}

// Kodowanie procentowe wartości w zapytaniu — wszystko poza znakami niezastrzeżonymi (RFC 3986).
// Zepsuta rozmowa ze zdaniem źródła — jedyna odmowa, którą zna źródło bez klucza.
shelf::SourceTrouble broken(const std::string& said) { return shelf::SourceTrouble{shelf::SourceTrouble::Why::broken, said}; }

// Żądanie GET po HTTPS na port 443, z prośbą o JSON — tak pytają wszystkie źródła; które chce obrazu,
// zdejmuje nagłówek.
talcite::net::Request requested(std::string_view host, std::string target) {
    talcite::net::Request made;

    made.url.secure = true;
    made.url.host = std::string{host};
    made.url.port = 443;
    made.url.target = std::move(target);
    made.headers.push_back({"Accept", "application/json"});

    return made;
}

std::string encoded(std::string_view text) {
    static constexpr std::string_view digits = "0123456789ABCDEF";

    std::string made;

    for (const char one : text) {
        const auto byte = static_cast<unsigned char>(one);

        if ((byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') || (byte >= '0' && byte <= '9') || one == '-' ||
            one == '.' || one == '_' || one == '~') {
            made += one;
        } else {
            made += '%';
            made += digits[byte >> 4];
            made += digits[byte & 0x0F];
        }
    }

    return made;
}

// Tekst pola; puste pole to brak.
const std::string* text_of(const json::Value& one, std::string_view name) {
    const json::Value* found = json::member(one, name);

    if (found == nullptr) return nullptr;

    const std::string* text = found->string();

    return text == nullptr || text->empty() ? nullptr : text;
}

std::optional<std::int64_t> number_of(const json::Value& one, std::string_view name) {
    const json::Value* found = json::member(one, name);

    if (found == nullptr || found->integer() == nullptr) return std::nullopt;

    return *found->integer();
}

// Data „RRRR-MM-DD"; pusta albo krzywa to brak daty.
std::optional<std::chrono::year_month_day> dated(const std::string* text) {
    if (text == nullptr || text->size() != 10 || (*text)[4] != '-' || (*text)[7] != '-') return std::nullopt;

    int year = 0;
    unsigned month = 0;
    unsigned day = 0;

    const char* at = text->data();

    if (std::from_chars(at, at + 4, year).ptr != at + 4 || std::from_chars(at + 5, at + 7, month).ptr != at + 7 ||
        std::from_chars(at + 8, at + 10, day).ptr != at + 10)
        return std::nullopt;

    const std::chrono::year_month_day made{std::chrono::year{year}, std::chrono::month{month}, std::chrono::day{day}};

    if (!made.ok()) return std::nullopt;

    return made;
}

// Numer karty w jednej bazie (`Trait::ids`) — po nim źródło poznaje swój wpis: adres do „Źródła:",
// a przy dopełnianiu — czy kartę zna. Pusty numer to brak.
const std::string* known_as(const shelf::Card& one, std::string_view key) {
    const auto* ids = one.description.get<std::map<std::string, std::string>>(shelf::Trait::ids);

    if (ids == nullptr) return nullptr;

    const auto found = ids->find(std::string{key});

    return found == ids->end() || found->second.empty() ? nullptr : &found->second;
}

}
