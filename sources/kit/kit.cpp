#include "kit/kit.hpp"

#include <algorithm>
#include <charconv>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>
#include <utility>

#include "talcite/time.hpp"

// Tools for the sources: what every adapter over HTTP and JSON needs but what does not belong to the
// core. That is a request queue that holds off after 429 and retries 5xx (`Queue`), percent-encoding
// and reading JSON fields. All the sources (TMDB, TVmaze, Wikidata, MusicBrainz and the rest) stand
// on it.
namespace twa::sources::kit {

namespace json = talcite::json;

namespace {

// The state of the queue: at most `together` requests in flight, the rest wait in order of arrival.
// `quiet` is the moment until which nobody asks after a 429. The hold applies to everyone, because
// the server counts the requests of a key or an address, not of one thread. `next` is the earliest
// moment of the next start, for services that want requests spaced out (`spacing`; MusicBrainz and
// ListenBrainz allow one per second).
struct Lane;

using Shared = std::shared_ptr<Lane>;

void left(const Shared& held);

// A place in the queue, from the moment it is granted. Letting go of it gives the place back, so a
// place handed to a request that has meanwhile been cancelled, or whose chain never gets to use it,
// still comes back to the queue.
class Slot {
public:
    explicit Slot(Shared held) : held_(std::move(held)) {}

    Slot(Slot&& other) noexcept = default;
    Slot& operator=(Slot&& other) = delete;

    Slot(const Slot&) = delete;
    Slot& operator=(const Slot&) = delete;

    // Gives the place back, unless it has moved on to another slot.
    ~Slot() {
        if (held_) left(held_);
    }

private:
    Shared held_;
};

struct Lane {
    Lane(talcite::Seam<shelf::Fetcher> given, Pace paced) : fetcher(std::move(given)), pace(paced) {}

    talcite::Seam<shelf::Fetcher> fetcher;
    Pace pace;

    std::mutex guard;
    std::size_t busy = 0;
    std::deque<talcite::Settle<Slot>> waiting;
    std::chrono::steady_clock::time_point quiet{};
    std::chrono::steady_clock::time_point next{};
};

// Takes a place in the queue: at once while fewer than `together` requests are in flight, otherwise
// when `left` hands a freed place over.
talcite::Promise<Slot> entered(const Shared& held) {
    {
        const std::lock_guard<std::mutex> locked{held->guard};

        if (held->busy >= std::max<std::size_t>(held->pace.together, 1)) {
            auto [made, settle] = talcite::promised<Slot>();

            held->waiting.push_back(std::move(settle));

            return std::move(made);
        }

        ++held->busy;
    }

    return talcite::ready(Slot{held});
}

// Gives the place back: hands it to the first waiting request that still wants it, or lowers the
// count of requests in flight when nobody waits. A request cancelled while waiting is passed over;
// one cancelled just as the place reaches it lets go of the place, which comes back here.
void left(const Shared& held) {
    for (;;) {
        std::optional<talcite::Settle<Slot>> next;

        {
            const std::lock_guard<std::mutex> locked{held->guard};

            if (held->waiting.empty()) {
                --held->busy;

                return;
            }

            next.emplace(std::move(held->waiting.front()));
            held->waiting.pop_front();
        }

        if (next->stop().stopped()) continue;

        (void)next->value(Slot{held});

        return;
    }
}

// Waits until the hold is over, if there is one, and until the spacing after the previous start has
// passed. Only a request that has nothing left to wait for when it wakes claims the start time under
// the lock; one that woke too early or lost a race with another recomputes and waits again. That way
// the spacing applies to real starts, not to planned ones that the timer fulfills late.
talcite::Promise<void> quieted(const Shared& held) {
    const auto now = std::chrono::steady_clock::now();

    std::chrono::steady_clock::time_point until;

    {
        const std::lock_guard<std::mutex> locked{held->guard};

        until = std::max(held->quiet, held->next);

        if (until <= now) {
            held->next = now + held->pace.spacing;

            return talcite::ready();
        }
    }

    return talcite::later(std::chrono::ceil<std::chrono::milliseconds>(until - now)).then([held] { return quieted(held); });
}

// Holds off every request of the queue for `much` from now, unless a longer hold is already set.
void hushed(const Shared& held, std::chrono::milliseconds much) {
    const std::lock_guard<std::mutex> locked{held->guard};

    held->quiet = std::max(held->quiet, std::chrono::steady_clock::now() + much);
}

// How long to wait after a refusal: the Retry-After header in seconds if the server sent one,
// otherwise `pause` doubled with every attempt.
std::chrono::milliseconds waited(const talcite::net::Response& got, std::chrono::milliseconds pause, int attempt) {
    if (const std::string* said = got.header("retry-after")) {
        unsigned seconds = 0;

        const auto [end, why] = std::from_chars(said->data(), said->data() + said->size(), seconds);

        if (why == std::errc{} && end == said->data() + said->size()) return std::chrono::seconds{seconds};
    }

    return pause * (1 << std::min(attempt - 1, 10));
}

// The longest hold before a retry. A server that asks for more (Retry-After: 3600) gets its refusal
// back to the source at once: a program that waits minutes in silence looks hung, and Abort would
// wait as long.
constexpr std::chrono::seconds longest_hold{30};

// A response fetched through the queue. A 429 or 5xx is retried after a hold, up to `attempts`
// times and while the hold is not longer than `longest_hold`; any other response, and the last
// refusal, goes back to the source, which knows itself what its 401 or 404 means.
talcite::Promise<talcite::net::Response> tried(const Shared& held, talcite::net::Request request, int attempt) {
    return entered(held)
        .then([held, request](Slot slot) {
            const auto kept = std::make_shared<std::optional<Slot>>(std::move(slot));

            return quieted(held)
                .then([held, request] {
                    return request.method == "POST" ? held->fetcher.provider().post(request)
                                                    : held->fetcher.provider().get(request);
                })
                .finally([kept] { kept->reset(); });
        })
        .then([held, request, attempt](talcite::net::Response got) -> talcite::Promise<talcite::net::Response> {
            const bool again = got.status == 429 || got.status >= 500;
            const std::chrono::milliseconds hold = again ? waited(got, held->pace.pause, attempt) : std::chrono::milliseconds{0};

            if (!again || attempt >= held->pace.attempts || hold > longest_hold)
                return talcite::ready(talcite::net::Response(std::move(got)));

            hushed(held, hold);

            return tried(held, request, attempt + 1);
        });
}

}

struct Queue::Held : Lane {
    using Lane::Lane;
};

Queue::Queue(talcite::Seam<shelf::Fetcher> fetcher, Pace pace)
    : kept_(std::make_shared<Held>(std::move(fetcher), pace)) {}

// Sends a request through the queue, starting with the first attempt.
talcite::Promise<talcite::net::Response> Queue::pulled(talcite::net::Request request) {
    return tried(kept_, std::move(request), 1);
}

// A broken exchange with the source's own description: the only refusal a source without a key
// knows.
shelf::SourceTrouble broken(const std::string& said) { return shelf::SourceTrouble{shelf::SourceTrouble::Why::broken, said}; }

// A broken exchange because the source answered with another HTTP status than 200: the status goes
// with it, so the plan can say what the server answered (403 is a refusal, 429 too many questions).
shelf::SourceTrouble answered(std::string_view source, int status) {
    return shelf::SourceTrouble{shelf::SourceTrouble::Why::broken,
                                std::string{source} + " answered " + std::to_string(status) + ".", status};
}

// A GET request over HTTPS to port 443 that asks for JSON, which is how every source asks. A source
// that wants an image removes the Accept header.
talcite::net::Request requested(std::string_view host, std::string target) {
    talcite::net::Request made;

    made.url.secure = true;
    made.url.host = std::string{host};
    made.url.port = 443;
    made.url.target = std::move(target);
    made.headers.push_back({"Accept", "application/json"});

    return made;
}

// A POST over HTTPS to port 443 that sends JSON and asks for JSON, which is how a GraphQL service is
// asked.
talcite::net::Request posted(std::string_view host, std::string target, talcite::Bytes body) {
    talcite::net::Request made = requested(host, std::move(target));

    made.method = "POST";
    made.headers.push_back({"Content-Type", "application/json"});
    made.body = std::move(body);

    return made;
}

// Percent-encodes a value for a query: everything except the unreserved characters (RFC 3986).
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

// The text of a field, or null when the field is missing, not a string or empty.
const std::string* text_of(const json::Value& one, std::string_view name) {
    const json::Value* found = json::member(one, name);

    if (found == nullptr) return nullptr;

    const std::string* text = found->string();

    return text == nullptr || text->empty() ? nullptr : text;
}

// A summary written as a piece of HTML (TVmaze's <p>...<b>...</b></p>, AniList's <br> and <i>): the
// tags go, a few entities turn back into characters, and runs of whitespace merge into one space.
std::string unmarked(std::string_view given) {
    std::string bare;

    for (std::size_t at = 0; at < given.size(); ++at) {
        if (given[at] == '<') {
            const std::size_t shut = given.find('>', at);

            if (shut == std::string_view::npos) break;

            bare += ' ';
            at = shut;

            continue;
        }

        bare += given[at];
    }

    constexpr std::pair<std::string_view, std::string_view> entities[] = {
        {"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&#39;", "'"}, {"&apos;", "'"}, {"&nbsp;", " "}};

    std::string made;

    for (std::size_t at = 0; at < bare.size();) {
        bool replaced = false;

        if (bare[at] == '&')
            for (const auto& [entity, sign] : entities)
                if (bare.compare(at, entity.size(), entity) == 0) {
                    made += sign;
                    at += entity.size();
                    replaced = true;

                    break;
                }

        if (replaced) continue;

        const char one = bare[at++];
        const bool blank = one == ' ' || one == '\n' || one == '\t' || one == '\r';

        if (blank && (made.empty() || made.back() == ' ')) continue;

        made += blank ? ' ' : one;
    }

    while (!made.empty() && made.back() == ' ') made.pop_back();

    return made;
}

// The non-empty strings of the named array member; nothing when the member is not an array.
std::vector<std::string> texts(const json::Value& one, std::string_view name) {
    std::vector<std::string> made;

    const json::Value* found = json::member(one, name);

    if (found == nullptr || found->array() == nullptr) return made;

    for (const json::Value& each : *found->array())
        if (const std::string* said = each.string(); said != nullptr && !said->empty()) made.push_back(*said);

    return made;
}

// The integer of a field, or nothing when the field is missing or not an integer.
std::optional<std::int64_t> number_of(const json::Value& one, std::string_view name) {
    const json::Value* found = json::member(one, name);

    if (found == nullptr || found->integer() == nullptr) return std::nullopt;

    return *found->integer();
}

// A date in the form YYYY-MM-DD; an empty or malformed one means no date.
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

// The card's number in one database (`Trait::ids`). By it a source recognizes its own entry: for
// the address under "Sources:" and, when completing a card, to tell whether it knows the card. An
// empty number means none.
const std::string* known_as(const shelf::Card& one, std::string_view key) {
    const auto* ids = one.description.get<std::map<std::string, std::string>>(shelf::Trait::ids);

    if (ids == nullptr) return nullptr;

    const auto found = ids->find(std::string{key});

    return found == ids->end() || found->second.empty() ? nullptr : &found->second;
}

// The number a path segment begins with, as the addresses of TMDB, TVmaze and AniList write their
// ids before the title ("949-heat" gives "949"); nothing when the segment does not begin with a
// digit.
std::optional<std::string> numeral(std::string_view text) {
    std::size_t digits = 0;

    while (digits < text.size() && text[digits] >= '0' && text[digits] <= '9') ++digits;

    if (digits == 0) return std::nullopt;

    return std::string{text.substr(0, digits)};
}

}
