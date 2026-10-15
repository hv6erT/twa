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
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/fs.hpp"
#include "talcite/meta.hpp"
#include "talcite/seam.hpp"
#include "talcite/tls.hpp"
#include "twa/codecs.hpp"
#include "twa/shelf.hpp"

#include "xml.hpp"

#include "proving.hpp"
#include "stage.hpp"

// Matching a plan against sources, on a fake source that answers from a table: the recognized title
// gives candidates or a trouble. The plan and the matching run on the pool and do not return to the
// loop, so the trials wait for the promise directly.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

// A path from UTF-8 text.
stdfs::path pathed(const std::string& one) { return talcite::fs::from_string(one); }

// The path as text with forward slashes, so that expectations read the same on Windows.
std::string slashed(const stdfs::path& one) {
    std::string made = talcite::fs::to_string(one);

    std::replace(made.begin(), made.end(), '\\', '/');

    return made;
}

// Writes a file at the relative path under the root, creating its folders; returns its full path.
stdfs::path put(const stdfs::path& root, const std::string& relative, const std::string& content = "x") {
    const stdfs::path where = root / pathed(relative);

    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << content;

    return where;
}

// A Jellyfin film library at the root.
Library film(const stdfs::path& root) { return Library{root, Layout::jellyfin, Realm::film}; }

// The local plan of the library, without sources, waited for.
Plan plan(const Library& on) { return planned(on, twa::codecs::Xml{talcite::adapters::pugixml::codec()}).get(); }

// A film candidate of the fake source, with the poster path /id.jpg and an optional original title.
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

// The fake's answer to one title: candidates, a source trouble, or a TLS handshake refusal.
struct Answer {
    std::vector<Candidate> candidates;
    std::optional<SourceTrouble::Why> trouble{};
    std::optional<talcite::net::TlsTrouble::Why> handshake{};
};

// A fake source answering from a table by title; it counts the searches and records the titles
// asked for.
class Scripted : public Source {
public:
    // This fake has no posters: every poster request is rejected.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::failed<talcite::Bytes>(std::make_exception_ptr(std::runtime_error{"No posters here."}));
    }

    // A fake with the answer table; with `movies` false it suits no kind.
    explicit Scripted(std::map<std::string, Answer> answers, bool movies = true)
        : answers_(std::move(answers)), movies_(movies) {}

    // The name the program shows for this source.
    [[nodiscard]] std::string_view name() const override { return "atrapa"; }

    // The id stored with candidates and in the match memory.
    [[nodiscard]] std::string_view id() const override { return "atrapa"; }

    // Films only, unless built with `movies` false.
    [[nodiscard]] bool suits(Kind kind) const override { return movies_ && kind == Kind::movie; }

    // Counts and records the question, then answers from the table: candidates, a TLS refusal or a
    // source trouble; an unknown title gets an empty list.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity wanted, Tongue) override {
        calls.fetch_add(1);

        {
            const std::lock_guard<std::mutex> held{guard_};

            asked_.push_back(wanted.title);
        }

        const auto found = answers_.find(wanted.title);
        const Answer answer = found == answers_.end() ? Answer{} : found->second;

        return talcite::run(talcite::io(), [answer]() -> std::vector<Candidate> {
            if (answer.handshake) {
                throw talcite::net::TlsTrouble{*answer.handshake, "Handshake rejected.", "api.atrapa.test"};
            }

            if (answer.trouble) {
                throw SourceTrouble{*answer.trouble, "The fake refuses."};
            }

            return answer.candidates;
        });
    }

    // Records the IMDb id asked for as "id:tt…" and answers from the id table; an unknown id or
    // none gets an empty list.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> identified(std::map<std::string, std::string> ids, Tongue) override {
        std::vector<Candidate> made;

        {
            const std::lock_guard<std::mutex> held{guard_};

            const auto imdb = ids.find("imdb");

            if (imdb != ids.end()) {
                asked_.push_back("id:" + imdb->second);

                if (const auto found = by_id_.find(imdb->second); found != by_id_.end()) made = found->second;
            }
        }

        return talcite::ready(std::vector<Candidate>(made));
    }

    // Answers for an IMDb id.
    void known_as(std::string imdb, std::vector<Candidate> these) {
        const std::lock_guard<std::mutex> held{guard_};

        by_id_[std::move(imdb)] = std::move(these);
    }

    // The candidate's own card, unchanged.
    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        return talcite::run(talcite::io(), [one]() -> Card { return one.card; });
    }

    // The titles asked for so far, sorted, since the pool asks in any order.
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
    std::map<std::string, std::vector<Candidate>> by_id_;
};

// A fake that holds its answers until the trial releases them, so that we can count how many
// questions are in flight at once. Released answers give an empty list.
class Parked : public Source {
public:
    // This fake has no posters: every poster request is rejected.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::failed<talcite::Bytes>(std::make_exception_ptr(std::runtime_error{"No posters here."}));
    }

    // The name the program shows for this source.
    [[nodiscard]] std::string_view name() const override { return "parking"; }

    // The id stored with candidates.
    [[nodiscard]] std::string_view id() const override { return "parking"; }

    // This fake serves every kind.
    [[nodiscard]] bool suits(Kind) const override { return true; }

    // Parks the answer until `released`. A question let go of hears it, as the questions of a real
    // source do, and ends without an answer.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        auto [made, settle] = talcite::promised<std::vector<Candidate>>();

        auto kept = std::make_shared<talcite::Settle<std::vector<Candidate>>>(std::move(settle));

        talcite::Hook heard = kept->stop().when([weak = std::weak_ptr{kept}] {
            if (const auto one = weak.lock()) (void)one->fail("The question was let go of.");
        });

        const std::lock_guard<std::mutex> held{guard_};

        waiting_.push_back(Asked{std::move(kept), std::move(heard)});

        return std::move(made);
    }

    // The candidate's own card, unchanged.
    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        return talcite::run(talcite::io(), [one]() -> Card { return one.card; });
    }

    // How many answers are parked, that is, how many questions are in flight.
    [[nodiscard]] std::size_t parked() const {
        const std::lock_guard<std::mutex> held{guard_};

        return static_cast<std::size_t>(
            std::count_if(waiting_.begin(), waiting_.end(), [](const Asked& one) { return !one.settle->settled(); }));
    }

    // Answers every parked question with an empty list.
    void released() {
        std::vector<Asked> going;

        {
            const std::lock_guard<std::mutex> held{guard_};

            going.swap(waiting_);
        }

        for (Asked& one : going) (void)one.settle->value(std::vector<Candidate>{});
    }

private:
    struct Asked {
        std::shared_ptr<talcite::Settle<std::vector<Candidate>>> settle;
        talcite::Hook heard;
    };

    mutable std::mutex guard_;
    std::vector<Asked> waiting_;
};

// The fake source whose details carry a running time by candidate id; it counts the details asked.
class Timed : public Scripted {
public:
    // The answer table of the searches and the running times of the details, in minutes.
    Timed(std::map<std::string, Answer> answers, std::map<std::string, int> minutes)
        : Scripted(std::move(answers)), minutes_(std::move(minutes)) {}

    // The candidate's card with its running time, when the table has one.
    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        details.fetch_add(1);

        if (const auto found = minutes_.find(one.id); found != minutes_.end())
            one.card.description.set(Trait::runtime, std::chrono::minutes{found->second});

        return talcite::run(talcite::io(), [one]() -> Card { return one.card; });
    }

    std::atomic<int> details{0};

private:
    std::map<std::string, int> minutes_;
};

// A fake reader of the files' own properties: a film file of the trial holds its running time in
// minutes, written as text, and a file that holds no number has none.
class Stopwatch final : public talcite::MetaProvider {
public:
    // The name the seam reports.
    [[nodiscard]] std::string_view name() const override { return "stopwatch"; }

    // The running time from the number in the file; counts the files read.
    [[nodiscard]] std::string describe(talcite::meta::Reader& from, talcite::meta::Description& into) override {
        read.fetch_add(1);

        const std::string said = talcite::text(from.read(0, 16));

        if (!said.empty() && std::all_of(said.begin(), said.end(), [](char one) { return one >= '0' && one <= '9'; }))
            into.properties.duration = std::chrono::minutes{std::stoi(said)};

        return {};
    }

    // This fake has no pictures.
    [[nodiscard]] std::string picture(talcite::meta::Reader&, std::size_t, talcite::Bytes&) override { return "No pictures here."; }

    std::atomic<int> read{0};
};

// The running times of the two Solaris films, as TMDB gives them.
const std::map<std::string, int>& lengths() {
    static const std::map<std::string, int> made{{"593", 167}, {"2103", 99}};

    return made;
}

// The answer table: heat and goraczka give the same Heat (1995), solaris gives both Solaris films,
// and popsute gives a broken exchange.
const std::map<std::string, Answer>& table() {
    static const std::map<std::string, Answer> made{
        {"heat", Answer{{movie("Gorączka", 1995, "949", "Heat")}, std::nullopt}},
        {"goraczka", Answer{{movie("Gorączka", 1995, "949", "Heat")}, std::nullopt}},
        {"solaris", Answer{{movie("Solaris", 1972, "593"), movie("Solaris", 2002, "2103")}, std::nullopt}},
        {"popsute", Answer{{}, SourceTrouble::Why::broken}},
    };

    return made;
}

// A search over the one fake in pl-PL with en-US as a fallback, keeping at most `most` candidates.
Search searched(const std::shared_ptr<Scripted>& one, std::size_t most = 8) {
    Search made;

    made.sources.push_back(talcite::Seam<Source>{one});
    made.tongue = Tongue{"pl-PL", "en-US"};
    made.most = most;

    return made;
}

// The library's plan matched against the fake, waited for.
Plan hunted(const Library& on, const std::shared_ptr<Scripted>& one, std::shared_ptr<Tally> tally = {}) {
    return matched(plan(on), searched(one), twa::codecs::json(), std::move(tally)).get();
}

// The item that starts at the relative path; throws when there is none.
// The name comes as a view: a string made from a literal would be a temporary, and the compiler would
// suspect the returned reference of pointing into it.
const Placement& at(const Plan& from, std::string_view relative) {
    for (const Placement& one : from.placements)
        if (slashed(one.from) == relative) return one;

    throw std::runtime_error{"There is no item " + std::string{relative} + "."};
}

// The index of the item that starts at the relative path; throws when there is none.
std::size_t index_of(const Plan& from, const std::string& relative) {
    for (std::size_t made = 0; made < from.placements.size(); ++made)
        if (slashed(from.placements[made].from) == relative) return made;

    throw std::runtime_error{"There is no item " + relative + "."};
}

// The content of the library's match memory, .twa/matches.json; empty when there is none.
std::string remembered(const stdfs::path& root) {
    std::ifstream input{root / ".twa" / "matches.json", std::ios::binary};

    return std::string{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

}

TRIAL("Matching: a doubtful item follows the candidate that settles it") {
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

    // Following the candidate also brings an NFO with its description: the last step, new, under
    // the video's name.
    ought(std::get<Wrote>(one.steps[3]) == (Wrote{"Heat (1995)/Heat (1995).nfo", true}));

    // The local recognition stays as it was; undoing the pick returns to it.
    same(one.recognition->identity.title, at(local, "heat.mkv").recognition->identity.title);
    ought(made.hitches.empty());
    ought(made.clashes.empty());
}

// A name with both titles finds nothing as a whole; the title is asked again shorter, word by word
// from its end, until the first title finds the film, and the whole name then decides against the
// candidate's two titles.
TRIAL("Matching: a title that finds nothing is asked again shorter, and the whole name decides") {
    const stdfs::path root = nooked("twa-dopasowanie-krotszy");

    put(root, "A.place. in.the. Sun. Miejsce. pod. słońcem. 1951.mkv");

    const auto source = std::make_shared<Scripted>(std::map<std::string, Answer>{
        {"A place in the Sun", Answer{{movie("Miejsce pod słońcem", 1951, "25673", "A Place in the Sun")}, std::nullopt}}});

    const Plan made = hunted(film(root), source);
    const Placement& one = at(made, "A.place. in.the. Sun. Miejsce. pod. słońcem. 1951.mkv");

    same(source->asked(), (std::vector<std::string>{"A place in the Sun", "A place in the Sun Miejsce", "A place in the Sun Miejsce pod",
                                                    "A place in the Sun Miejsce pod słońcem"}));
    same(one.chosen, std::optional<std::size_t>{0});
    same(slashed(one.to), std::string{"A Place in the Sun (1951)"});

    // A title that finds nothing at all stops at two words.
    const stdfs::path none = nooked("twa-dopasowanie-krotszy-nic");

    put(none, "Jakis.zupelnie.nieznany.film.2001.mkv");

    const auto empty = std::make_shared<Scripted>(std::map<std::string, Answer>{});

    (void)hunted(film(none), empty);

    same(empty->asked(), (std::vector<std::string>{"Jakis zupelnie", "Jakis zupelnie nieznany", "Jakis zupelnie nieznany film"}));
}

// An IMDb id from the release's NFO finds the film by id; the title is not asked, and the film
// decides whatever its title says. An id the source does not know falls back to the title.
TRIAL("Matching: an IMDb id from the release's NFO finds the film by id") {
    const stdfs::path root = nooked("twa-dopasowanie-imdb");

    put(root, "Dyrygent. 1979. Film-edited/grp.nfo", "https://www.imdb.com/title/tt0080681/");
    put(root, "Dyrygent. 1979. Film-edited/Dyrygent. 1979. Film-edited.avi");

    Candidate conductor = movie("Dyrygent", 1980, "31428");

    conductor.card.description.set(Trait::ids, std::map<std::string, std::string>{{"imdb", "tt0080681"}, {"tmdb", "31428"}});

    const auto source = std::make_shared<Scripted>(std::map<std::string, Answer>{});

    source->known_as("tt0080681", {conductor});

    const Plan made = hunted(film(root), source);
    const Placement& one = at(made, "Dyrygent. 1979. Film-edited");

    same(source->asked(), std::vector<std::string>{"id:tt0080681"});
    same(one.chosen, std::optional<std::size_t>{0});
    same(slashed(one.to), std::string{"Dyrygent (1980)"});

    const stdfs::path other = nooked("twa-dopasowanie-imdb-obcy");

    put(other, "Dyrygent. 1979. Film-edited/grp.nfo", "https://www.imdb.com/title/tt0080681/");
    put(other, "Dyrygent. 1979. Film-edited/Dyrygent. 1979. Film-edited.avi");

    const auto stranger = std::make_shared<Scripted>(std::map<std::string, Answer>{});

    (void)hunted(film(other), stranger);

    same(stranger->asked(), (std::vector<std::string>{"Dyrygent", "id:tt0080681"}));
}

TRIAL("Matching: without a settling candidate the item waits with its candidates") {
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

// A remake under the same title, without a year in the name: the running time of the file parts the
// two films. It is read from the file once per run; the details of the two leading candidates give
// their running times, and the memory keeps them, so a later run without the network decides the
// same and asks nobody.
TRIAL("Matching: the running time of the file decides between two films under one title") {
    const stdfs::path root = nooked("twa-dopasowanie-czas");

    put(root, "solaris.mkv", "101");

    const auto source = std::make_shared<Timed>(table(), lengths());

    Search search = searched(source);

    search.meta = twa::codecs::Meta{std::make_shared<Stopwatch>()};

    const Plan made = matched(plan(film(root)), search, twa::codecs::json()).get();
    const Placement& one = at(made, "solaris.mkv");

    same(one.standing, Standing::certain);
    same(one.chosen, std::optional<std::size_t>{0});
    same(one.candidates.front().candidate.id, std::string{"2103"});
    same(slashed(one.to), std::string{"Solaris (2002)"});
    same(source->details.load(), 2);
    ought(remembered(root).find("\"runtime\": 99") != std::string::npos);

    Search offline = search;

    offline.offline = true;

    const int calls = source->calls.load();
    const Plan again = matched(plan(film(root)), offline, twa::codecs::json()).get();

    same(at(again, "solaris.mkv").chosen, std::optional<std::size_t>{0});
    same(at(again, "solaris.mkv").candidates.front().candidate.id, std::string{"2103"});
    same(source->calls.load(), calls);
    same(source->details.load(), 2);
}

// Abort before the first question stops also the reading of the files: the window shows no progress
// yet, and on a network share this part alone takes long. Without the network (the lens) the files
// are not read at all; the running time comes from the memory a tidying run left.
TRIAL("Matching: Abort and the lens read no film files") {
    const stdfs::path root = nooked("twa-dopasowanie-czas-przerwa");

    put(root, "solaris.mkv", "101");

    const auto source = std::make_shared<Timed>(table(), lengths());
    const auto watch = std::make_shared<Stopwatch>();

    Search search = searched(source);

    search.meta = twa::codecs::Meta{watch};

    const auto tally = std::make_shared<Tally>();

    tally->halted.store(true);

    (void)matched(plan(film(root)), search, twa::codecs::json(), tally).get();

    same(watch->read.load(), 0);
    same(source->calls.load(), 0);

    Search offline = search;

    offline.offline = true;

    (void)matched(plan(film(root)), offline, twa::codecs::json()).get();

    same(watch->read.load(), 0);
}

// Without a reader of the files, and with a file that fits neither film, the tie stays: the first
// asks no details at all, the second asks them and finds no fit.
TRIAL("Matching: without the file's running time, or with one that fits nobody, the tie stays") {
    const stdfs::path root = nooked("twa-dopasowanie-czas-brak");

    put(root, "solaris.mkv", "101");

    const auto blind = std::make_shared<Timed>(table(), lengths());
    const Plan unread = matched(plan(film(root)), searched(blind), twa::codecs::json()).get();

    ought(!at(unread, "solaris.mkv").chosen.has_value());
    same(blind->details.load(), 0);

    const stdfs::path other = nooked("twa-dopasowanie-czas-obcy");

    put(other, "solaris.mkv", "3");

    const auto source = std::make_shared<Timed>(table(), lengths());

    Search search = searched(source);

    search.meta = twa::codecs::Meta{std::make_shared<Stopwatch>()};

    const Plan made = matched(plan(film(other)), search, twa::codecs::json()).get();

    same(at(made, "solaris.mkv").standing, Standing::doubtful);
    ought(!at(made, "solaris.mkv").chosen.has_value());
    same(source->details.load(), 2);
}

TRIAL("Matching: certain and tidy items do not ask the source") {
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

TRIAL("Matching: a source that does not suit the kind is not asked") {
    const stdfs::path root = nooked("twa-dopasowanie-rodzaj");

    put(root, "heat.mkv");

    const auto source = std::make_shared<Scripted>(table(), false);
    const Plan made = hunted(film(root), source);

    same(source->calls.load(), 0);
    same(at(made, "heat.mkv").standing, Standing::doubtful);
}

TRIAL("Matching: a missing key is one hitch and closes the source for the rest of the run") {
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
    same(made.hitches.front().said, std::string{"The fake refuses."});

    // After the first refusal nobody asks any more: at most as many questions as pumps ran at once.
    ought(source->calls.load() <= 4);
    same(tally->done.load(), std::size_t{8});

    for (const Placement& one : made.placements) same(one.standing, Standing::doubtful);
}

TRIAL("Matching: a broken exchange does not close the source") {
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

// A TLS handshake refusal with a reason reaches the plan with the reason and the server name, once
// per source and reason, because every further question will end the same way; another reason is
// a separate hitch. It does not close the source: it is a broken exchange, not a key. A handshake
// without a reason is an ordinary broken exchange.
TRIAL("Matching: a TLS handshake refusal reaches the plan with the reason and the server name") {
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
        same(one.said, std::string{"Handshake rejected."});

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

TRIAL("Matching: two items following one candidate clash") {
    const stdfs::path root = nooked("twa-dopasowanie-kolizja");

    put(root, "heat.mkv");
    put(root, "goraczka.mkv");

    const Plan made = hunted(film(root), std::make_shared<Scripted>(table()));

    same(at(made, "heat.mkv").standing, Standing::clashing);
    same(at(made, "goraczka.mkv").standing, Standing::clashing);
    same(made.clashes.size(), std::size_t{1});
    same(slashed(made.clashes.front().at), std::string{"Heat (1995)"});
}

TRIAL("Matching: at most as many candidates as the search allows") {
    const stdfs::path root = nooked("twa-dopasowanie-ilu");

    put(root, "solaris.mkv");

    const auto source = std::make_shared<Scripted>(table());
    const Plan made = matched(plan(film(root)), searched(source, 1), twa::codecs::json()).get();

    same(at(made, "solaris.mkv").candidates.size(), std::size_t{1});

    // One candidate left after trimming settles the item: trimming comes after ranking, not before.
    same(at(made, "solaris.mkv").standing, Standing::certain);
}

TRIAL("Matching: halted before the start, it asks nothing") {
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

TRIAL("Cache: a second run does not ask the network, a changed file does") {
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

// A JSON seam that reads like the real one and refuses every write: this is what a memory that
// cannot be saved looks like (a full disk, a string JSON does not accept).
class Unwritable : public talcite::Codec<talcite::json::Value> {
public:
    // The codec's name.
    [[nodiscard]] std::string_view name() const override { return "unwritable"; }

    // Decodes with the program's real JSON codec.
    [[nodiscard]] std::string decode(const talcite::Bytes& given, talcite::json::Value& into) override {
        return twa::codecs::json().provider().decode(given, into);
    }

    // Refuses every encoding with "no room".
    [[nodiscard]] std::string encode(const talcite::json::Value&, talcite::Bytes&) override { return "no room"; }
};

// A memory that cannot be saved does not spoil the plan: the matching ends with candidates, and the
// next run simply asks the network. The refusal must come as a rejected promise; an exception
// thrown before the save's promise exists would leave the matching unsettled forever and the plan
// window waiting without end.
TRIAL("Cache: a refused save does not stop the matching") {
    const stdfs::path root = nooked("twa-pamiec-odmowa");

    put(root, "heat.mkv");

    const auto source = std::make_shared<Scripted>(table());
    const twa::codecs::Json refusing{std::make_shared<Unwritable>()};

    const Plan made = matched(plan(film(root)), searched(source), refusing, {}).get();

    same(at(made, "heat.mkv").standing, Standing::certain);
    ought(!stdfs::exists(root / ".twa" / "matches.json"));
}

// An item with a name outside UTF-8 (a folder in Latin-1 from an old archive): the memory is saved
// in the stored form, and the second run recognizes it and does not ask the network.
TRIAL("Cache: an item with a non-UTF-8 name is saved and comes back") {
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

TRIAL("Cache: a broken file is an empty cache, and entries outside the plan are dropped") {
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

TRIAL("Cache: another version of the file is an empty cache") {
    const stdfs::path root = nooked("twa-pamiec-wersja");

    put(root, "heat.mkv");
    put(root, ".twa/matches.json", R"({"version": 2, "entries": {}})");

    const auto source = std::make_shared<Scripted>(table());

    (void)hunted(film(root), source);

    same(source->calls.load(), 1);
}

TRIAL("Choice: a person's candidate and none of them") {
    const stdfs::path root = nooked("twa-wybor");

    put(root, "solaris.mkv");

    const Plan made = hunted(film(root), std::make_shared<Scripted>(table()));
    const std::size_t which = index_of(made, "solaris.mkv");
    const std::string local = slashed(made.placements[which].to);

    const Plan picked = chosen(made, which, 1).get();
    const Placement& one = picked.placements[which];

    same(one.chosen, std::optional<std::size_t>{1});
    ought(one.confirmed);
    same(one.standing, Standing::certain);
    same(slashed(one.to), std::string{"Solaris (2002)"});

    // "None of them" returns to the local recognition, but that is a person's decision too.
    const Plan undone = chosen(picked, which, std::nullopt).get();
    const Placement& back = undone.placements[which];

    ought(!back.chosen.has_value());
    ought(back.confirmed);
    same(back.standing, Standing::doubtful);
    same(slashed(back.to), local);

    threw(chosen(made, which, 2).get());
    threw(chosen(made, 9, std::nullopt).get());
}

TRIAL("Choice: a remembered pick returns in the next run, and so does none") {
    const stdfs::path root = nooked("twa-wybor-pamiec");

    put(root, "solaris.mkv");

    const Plan made = hunted(film(root), std::make_shared<Scripted>(table()));
    const std::size_t which = index_of(made, "solaris.mkv");
    const Plan picked = chosen(made, which, 1).get();

    memorized(picked, twa::codecs::json()).get();

    ought(remembered(root).find("\"atrapa:2103\"") != std::string::npos);

    const auto source = std::make_shared<Scripted>(table());
    const Plan again = hunted(film(root), source);
    const Placement& one = at(again, "solaris.mkv");

    same(source->calls.load(), 0);
    same(one.chosen, std::optional<std::size_t>{1});
    ought(one.confirmed);
    same(one.standing, Standing::certain);
    same(slashed(one.to), std::string{"Solaris (2002)"});

    const Plan undone = chosen(again, index_of(again, "solaris.mkv"), std::nullopt).get();

    memorized(undone, twa::codecs::json()).get();

    ought(remembered(root).find("\"atrapa:2103\"") == std::string::npos);
    ought(remembered(root).find("\"chosen\": \"\"") != std::string::npos);

    const Plan third = hunted(film(root), std::make_shared<Scripted>(table()));

    ought(!at(third, "solaris.mkv").chosen.has_value());
    ought(at(third, "solaris.mkv").confirmed);
}

// "None of them" wins over a candidate that settles the item: the next matching does not choose
// for the person. An item without a person's decision removes the pick from the memory, and then
// the program chooses by itself again.
TRIAL("Choice: a remembered none keeps the program from picking the settling candidate") {
    const stdfs::path root = nooked("twa-wybor-zaden");

    put(root, "heat.mkv");

    const Plan made = hunted(film(root), std::make_shared<Scripted>(table()));
    const std::size_t which = index_of(made, "heat.mkv");

    same(made.placements[which].chosen, std::optional<std::size_t>{0});
    ought(!made.placements[which].confirmed);

    memorized(chosen(made, which, std::nullopt).get(), twa::codecs::json()).get();

    const Plan again = hunted(film(root), std::make_shared<Scripted>(table()));
    const Placement& one = at(again, "heat.mkv");

    ought(!one.chosen.has_value());
    ought(one.confirmed);
    same(one.standing, Standing::doubtful);

    Plan plain = again;

    plain.placements[index_of(plain, "heat.mkv")].confirmed = false;

    memorized(plain, twa::codecs::json()).get();

    ought(remembered(root).find("\"chosen\"") == std::string::npos);

    const Plan third = hunted(film(root), std::make_shared<Scripted>(table()));

    same(at(third, "heat.mkv").chosen, std::optional<std::size_t>{0});
}

// A pick from a list the memory does not know (a manual search) saves that list; otherwise the
// next run would not find the picked candidate among the remembered ones.
TRIAL("Choice: candidates from a manual search go to the cache with the pick") {
    const stdfs::path root = nooked("twa-wybor-reczny");

    put(root, "solaris.mkv");

    Plan made = hunted(film(root), std::make_shared<Scripted>(table()));
    const std::size_t which = index_of(made, "solaris.mkv");

    made.placements[which].candidates = ranked(Recognition{}, {movie("Solaris", 1968, "77777")});

    memorized(chosen(made, which, 0).get(), twa::codecs::json()).get();

    const std::string written = remembered(root);

    ought(written.find("\"atrapa:77777\"") != std::string::npos);
    ought(written.find("\"2103\"") == std::string::npos);

    const Plan again = hunted(film(root), std::make_shared<Scripted>(table()));
    const Placement& one = at(again, "solaris.mkv");

    same(one.chosen, std::optional<std::size_t>{0});
    same(one.candidates.front().candidate.id, std::string{"77777"});
    same(slashed(one.to), std::string{"Solaris (1968)"});
}

TRIAL("Choice: remembered also without an earlier entry") {
    const stdfs::path root = nooked("twa-wybor-bez-wpisu");

    put(root, "solaris.mkv");

    Plan made = hunted(film(root), std::make_shared<Scripted>(table()));

    std::error_code why;

    stdfs::remove(root / ".twa" / "matches.json", why);

    const Plan picked = chosen(made, index_of(made, "solaris.mkv"), 0).get();

    memorized(picked, twa::codecs::json()).get();

    const std::string written = remembered(root);

    ought(written.find("\"atrapa:593\"") != std::string::npos);
    ought(written.find("\"2103\"") != std::string::npos);

    // Nothing to change, nothing to save.
    stdfs::remove(root / ".twa" / "matches.json", why);

    memorized(plan(film(root)), twa::codecs::json()).get();

    ought(!stdfs::exists(root / ".twa" / "matches.json"));
}

TRIAL("Matching: at most four items in flight at once") {
    const stdfs::path root = nooked("twa-dopasowanie-naraz");

    for (const std::string name : {"a", "b", "c", "d", "e", "f"}) put(root, "film" + name + ".mkv");

    const auto source = std::make_shared<Parked>();

    Search search;

    search.sources.push_back(talcite::Seam<Source>{source});

    const auto over = std::make_shared<std::atomic<bool>>(false);

    talcite::Promise<void> going = matched(plan(film(root)), search, twa::codecs::json()).then([over](const Plan&) {
        over->store(true);
    });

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

// Abort while the sources are being asked does not wait for their answers: the questions in flight
// are let go of, and the run ends with what it has, though no answer ever comes.
TRIAL("Matching: Abort ends the run without waiting for the questions in flight") {
    const stdfs::path root = nooked("twa-dopasowanie-przerwa-w-locie");

    for (const std::string name : {"a", "b", "c", "d", "e", "f"}) put(root, "film" + name + ".mkv");

    const auto source = std::make_shared<Parked>();

    Search search;

    search.sources.push_back(talcite::Seam<Source>{source});

    const auto tally = std::make_shared<Tally>();
    const auto over = std::make_shared<std::atomic<bool>>(false);

    talcite::Promise<void> going =
        matched(plan(film(root)), search, twa::codecs::json(), tally).then([over](const Plan&) { over->store(true); });

    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds{10};

    while (source->parked() < 4 && std::chrono::steady_clock::now() < until)
        std::this_thread::sleep_for(std::chrono::milliseconds{5});

    same(source->parked(), std::size_t{4});

    tally->halt();

    while (!over->load() && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(std::chrono::milliseconds{5});

    ought(over->load());
    ought(tally->done.load() < std::size_t{6});

    // The run ended only once the questions it let go of had truly stopped.
    same(source->parked(), std::size_t{0});
}

TRIAL("Matching: a folder with a film follows the candidate whole, and the cache knows the film inside") {
    const stdfs::path root = nooked("twa-dopasowanie-katalog");

    put(root, "solaris.720p/solaris.720p.mkv");
    put(root, "solaris.720p/solaris.720p.pl.srt");

    const Plan made = hunted(film(root), std::make_shared<Scripted>(table()));
    const Plan picked = chosen(made, index_of(made, "solaris.720p"), 1).get();
    const Placement& one = at(picked, "solaris.720p");

    same(slashed(one.to), std::string{"Solaris (2002)"});
    same(one.steps.size(), std::size_t{4});
    same(slashed(std::get<Moved>(one.steps[1]).to), std::string{"Solaris (2002)/Solaris (2002).mkv"});
    same(slashed(std::get<Moved>(one.steps[2]).to), std::string{"Solaris (2002)/Solaris (2002).pl.srt"});
    ought(std::get<Wrote>(one.steps[3]) == (Wrote{"Solaris (2002)/Solaris (2002).nfo", true}));

    // The folder's mark is the film inside: changing the film does not touch the folder's time, and
    // the memory asks anyway.
    put(root, "solaris.720p/solaris.720p.mkv", "inny film, dłuższy");

    const auto again = std::make_shared<Scripted>(table());

    (void)hunted(film(root), again);

    same(again->calls.load(), 1);
}

// A film on discs is marked by the first disc's film, not by its folder, whose time changes when a
// poster or an NFO is written into it: writing one keeps the remembered answer.
TRIAL("Cache: a film on discs keeps its memory when its folder gets a poster") {
    const stdfs::path root = nooked("twa-pamiec-plyty");

    put(root, "solaris.2002/CD1/solaris-a.avi");
    put(root, "solaris.2002/CD2/solaris-b.avi");

    const auto first = std::make_shared<Scripted>(table());

    (void)hunted(film(root), first);

    ought(first->calls.load() > 0);

    std::error_code why;

    const stdfs::path folder = root / "solaris.2002";

    put(root, "solaris.2002/poster.jpg");
    stdfs::last_write_time(folder, stdfs::last_write_time(folder, why) + std::chrono::hours{48}, why);

    const auto again = std::make_shared<Scripted>(table());

    (void)hunted(film(root), again);

    same(again->calls.load(), 0);
}

TRIAL("Cache: a changed time with the same size asks too") {
    const stdfs::path root = nooked("twa-pamiec-czas");

    const stdfs::path file = put(root, "heat.mkv");

    (void)hunted(film(root), std::make_shared<Scripted>(table()));

    std::error_code why;

    stdfs::last_write_time(file, stdfs::last_write_time(file, why) - std::chrono::hours{48}, why);

    const auto again = std::make_shared<Scripted>(table());

    (void)hunted(film(root), again);

    same(again->calls.load(), 1);
}

TRIAL("Cache: a run from the cache counts progress and returns posters") {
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

TRIAL("Cache: a candidate of an unknown kind drops out, another file version voids everything") {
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

    // The same file under another version is an empty memory, despite matching entries.
    text = remembered(root);

    const std::size_t version = text.find("\"version\": 1");

    ought(version != std::string::npos);

    text.replace(version, 12, "\"version\": 2");

    std::ofstream{where, std::ios::binary | std::ios::trunc} << text;

    const auto again = std::make_shared<Scripted>(table());

    (void)hunted(film(root), again);

    same(again->calls.load(), 1);
}

TRIAL("Cache: a pick made by the matching alone is not stored as a person's pick") {
    const stdfs::path root = nooked("twa-pamiec-sam");

    put(root, "heat.mkv");

    const Plan made = hunted(film(root), std::make_shared<Scripted>(table()));

    same(at(made, "heat.mkv").chosen, std::optional<std::size_t>{0});

    memorized(made, twa::codecs::json()).get();

    ought(remembered(root).find("\"chosen\"") == std::string::npos);
}

TRIAL("Choice: an unknown item with a candidate someone gave follows it") {
    const stdfs::path root = nooked("twa-wybor-nieznana");

    put(root, "zbior/notatki.txt");

    Plan made = plan(film(root));
    const std::size_t which = index_of(made, "zbior");

    same(made.placements[which].standing, Standing::unknown);

    made.placements[which].candidates = ranked(Recognition{}, {movie("Gorączka", 1995, "949", "Heat")});

    const Plan picked = chosen(made, which, 0).get();

    same(picked.placements[which].standing, Standing::certain);
    same(slashed(picked.placements[which].to), std::string{"Heat (1995)"});

    const Plan undone = chosen(picked, which, std::nullopt).get();

    same(undone.placements[which].standing, Standing::unknown);
    ought(undone.placements[which].steps.empty());
    ought(undone.placements[which].confirmed);
}

namespace {

// A second fake: its own id, one candidate for every question, and details with a mark that they
// came from it.
class Second : public Source {
public:
    // This fake has no posters: every poster request is rejected.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::failed<talcite::Bytes>(std::make_exception_ptr(std::runtime_error{"No posters here."}));
    }

    // A fake that answers, or always fails with `trouble` when given; with `movies` false it suits
    // no kind.
    explicit Second(std::optional<SourceTrouble::Why> trouble = std::nullopt, bool movies = true)
        : trouble_(trouble), movies_(movies) {}

    // The name the program shows for this source.
    [[nodiscard]] std::string_view name() const override { return "Druga"; }

    // The id candidates of this source carry.
    [[nodiscard]] std::string_view id() const override { return "druga"; }

    // Films only, unless built with `movies` false.
    [[nodiscard]] bool suits(Kind kind) const override { return movies_ && kind == Kind::movie; }

    // Records the language, counts the question and answers with one candidate (the wanted title,
    // 1990, id 5), or with the trouble.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity wanted, Tongue tongue) override {
        told = tongue;
        calls.fetch_add(1);

        return talcite::run(talcite::io(), [trouble = trouble_, wanted]() -> std::vector<Candidate> {
            if (trouble) {
                throw SourceTrouble{*trouble, "The second fake refuses."};
            }

            Candidate one = movie(wanted.title, 1990, "5");

            one.source = "druga";

            return std::vector<Candidate>{one};
        });
    }

    // The candidate's card with a tagline that marks this source.
    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        return talcite::run(talcite::io(), [one]() -> Card {
            Card made = one.card;

            made.description.set(Trait::tagline, std::string{"z drugiej"});

            return made;
        });
    }

    Tongue told;
    std::atomic<int> calls{0};

private:
    std::optional<SourceTrouble::Why> trouble_;
    bool movies_ = true;
};

// A search over the given sources in pl-PL with en-US as a fallback, keeping at most `most`
// candidates.
Search both(std::vector<std::shared_ptr<Source>> sources, std::size_t most = 8) {
    Search made;

    for (std::shared_ptr<Source>& one : sources) made.sources.push_back(talcite::Seam<Source>{std::move(one)});

    made.tongue = Tongue{"pl-PL", "en-US"};
    made.most = most;

    return made;
}

// A film identity to search for, with a title and an optional year.
Identity asked_for(std::string title, std::optional<int> year = std::nullopt) {
    Identity made;

    made.kind = Kind::movie;
    made.title = std::move(title);
    made.years.from = year;

    return made;
}

}

// A manual search asks all sources that know the kind, in the given language, and ranks the
// candidates against what the person is looking for; the result is trimmed to `Search::most`.
TRIAL("Manual search: all sources, ranking against the wanted identity, trimming") {
    const auto second = std::make_shared<Second>();
    const std::vector<Ranked> found =
        sought(both({std::make_shared<Scripted>(table()), second}), asked_for("solaris", 2002)).get();

    same(found.size(), std::size_t{3});
    same(found.front().candidate.id, std::string{"2103"});
    same(second->told.language, std::string{"pl-PL"});

    const std::vector<Ranked> one = sought(both({std::make_shared<Scripted>(table()), second}, 1), asked_for("solaris", 1972)).get();

    same(one.size(), std::size_t{1});
    same(one.front().candidate.id, std::string{"593"});

    // A source that does not know the kind is not asked; without any source the result is empty.
    const auto skipped = std::make_shared<Scripted>(table(), false);

    ought(sought(both({skipped}), asked_for("solaris")).get().empty());
    same(skipped->calls.load(), 0);

    Identity series = asked_for("solaris");

    series.kind = Kind::series;

    ought(sought(both({std::make_shared<Scripted>(table())}), series).get().empty());
}

// A refusal by one source does not spoil the results of the others; when none answers, the promise
// carries the first refusal, with its reason, so that the window can say why there is nothing. An
// error from outside the sources is a broken exchange.
TRIAL("Manual search: one source's refusal does not spoil the others, a refusal by all is passed on") {
    const std::vector<Ranked> found =
        sought(both({std::make_shared<Second>(SourceTrouble::Why::keyless), std::make_shared<Scripted>(table())}),
               asked_for("heat"))
            .get();

    same(found.size(), std::size_t{1});

    // A key refusal wins over a broken exchange in either order.
    const auto why_of = [](std::vector<std::shared_ptr<Source>> sources) -> std::optional<SourceTrouble::Why> {
        try {
            (void)sought(both(std::move(sources)), asked_for("heat")).get();
        } catch (const SourceTrouble& trouble) {
            return trouble.why();
        }

        return std::nullopt;
    };

    same(why_of({std::make_shared<Second>(SourceTrouble::Why::broken), std::make_shared<Second>(SourceTrouble::Why::keyless)}),
         std::optional{SourceTrouble::Why::keyless});
    same(why_of({std::make_shared<Second>(SourceTrouble::Why::keyless), std::make_shared<Second>(SourceTrouble::Why::broken)}),
         std::optional{SourceTrouble::Why::keyless});
    // Two key refusals come from the pool in any order; one of them remains.
    const std::optional<SourceTrouble::Why> keyed =
        why_of({std::make_shared<Second>(SourceTrouble::Why::refused), std::make_shared<Second>(SourceTrouble::Why::keyless)});

    ought(keyed == SourceTrouble::Why::refused || keyed == SourceTrouble::Why::keyless);
    same(why_of({std::make_shared<Second>(SourceTrouble::Why::broken), std::make_shared<Second>(SourceTrouble::Why::broken)}),
         std::optional{SourceTrouble::Why::broken});

    bool broken = false;

    try {
        (void)sought(both({std::make_shared<Scripted>(table())}), asked_for("popsute")).get();
    } catch (const SourceTrouble& trouble) {
        broken = trouble.why() == SourceTrouble::Why::broken;
    }

    ought(broken);
}

// Details come from the source whose id the candidate carries; a candidate of an unknown source is
// an error.
TRIAL("Details: from the candidate's source, and an error without it") {
    const Search search = both({std::make_shared<Scripted>(table()), std::make_shared<Second>()});

    Candidate theirs = movie("Heat", 1995, "5");

    theirs.source = "druga";

    const Card got = detailed(search, theirs).get().card;

    same(*got.description.get<std::string>(Trait::tagline), std::string{"z drugiej"});

    const Card ours = detailed(search, movie("Heat", 1995, "949")).get().card;

    ought(ours.description.get<std::string>(Trait::tagline) == nullptr);

    Candidate stray = movie("Heat", 1995, "1");

    stray.source = "nikt";

    threw(detailed(search, stray).get());
}

// A source that throws before it hands over a promise, for the search and the details (the poster
// goes the same way). A window that set a "searching" mark before the call waits for the promise:
// an exception from the call itself would pass beside it, the mark would stay forever, and every
// further attempt for that candidate would be refused.
TRIAL("A source throwing before its promise gives a rejection, not an exception from the call") {
    class Throwing : public Scripted {
    public:
        Throwing() : Scripted({}) {}

        // Throws instead of returning a promise.
        [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
            throw std::runtime_error{"The fake throws."};
        }

        // Throws instead of returning a promise.
        [[nodiscard]] talcite::Promise<Card> detail(Candidate, Tongue) override { throw std::runtime_error{"The fake throws."}; }

        // Throws instead of returning a promise.
        [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
            throw std::runtime_error{"The fake throws."};
        }
    };

    const Search search = both({std::make_shared<Throwing>()});

    // The promises are made outside `threw`, which catches everything, including an exception from
    // the call itself.
    std::optional<talcite::Promise<std::vector<Ranked>>> found;
    std::optional<talcite::Promise<Candidate>> card;

    try {
        found.emplace(sought(search, asked_for("heat")));
        card.emplace(detailed(search, movie("Heat", 1995, "949")));
    } catch (const std::exception&) {
    }

    ought(found.has_value() && card.has_value());

    if (found) threw(std::move(*found).get());
    if (card) threw(std::move(*card).get());
}

// The memory keeps all candidates from the network, the item only those trimmed to `Search::most`.
// An item without a person's decision does not touch the remembered list; otherwise every "Carry
// out" would cut the memory down to `Search::most`.
TRIAL("Choice: an item without a person's decision does not trim the remembered candidates") {
    const stdfs::path root = nooked("twa-wybor-przyciecie");

    put(root, "solaris.mkv");

    const Plan made = matched(plan(film(root)), searched(std::make_shared<Scripted>(table()), 1), twa::codecs::json()).get();

    same(at(made, "solaris.mkv").candidates.size(), std::size_t{1});
    ought(remembered(root).find("\"2103\"") != std::string::npos);
    ought(remembered(root).find("\"593\"") != std::string::npos);

    memorized(made, twa::codecs::json()).get();

    ought(remembered(root).find("\"2103\"") != std::string::npos);
    ought(remembered(root).find("\"593\"") != std::string::npos);
}
