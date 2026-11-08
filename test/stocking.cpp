#include "twa/source.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "talcite/promise.hpp"
#include "talcite/unpack.hpp"

#include "imdb/imdb.hpp"
#include "unpack.hpp"

#include "tal/testing.hpp"

// The IMDb source on a fake fetcher: a download writes a small gzip of a data set, made here from
// the text below (stored DEFLATE blocks with a correct trailer), into the file asked for, and the
// real miniz adapter unpacks it. The lines follow the shape of IMDb's data sets, with a few films,
// a series with two episodes, titles in two regions, and lines that must be left out (an adult
// title, a short, an episode of an unknown series, a working title). Nothing goes to the network.

using namespace twa::shelf;

namespace stdfs = std::filesystem;

namespace {

namespace imdb = twa::sources::imdb;

constexpr std::string_view basics =
    "tconst\ttitleType\tprimaryTitle\toriginalTitle\tisAdult\tstartYear\tendYear\truntimeMinutes\tgenres\n"
    "tt0000001\tshort\tCarmencita\tCarmencita\t0\t1894\t\\N\t1\tDocumentary,Short\n"
    "tt0043014\tmovie\tA Place in the Sun\tA Place in the Sun\t0\t1951\t\\N\t122\tDrama,Romance\n"
    "tt0045152\tmovie\tSingin' in the Rain\tSingin' in the Rain\t0\t1952\t\\N\t103\tComedy,Musical,Romance\n"
    "tt0070999\tmovie\tMatrix\tMatrix\t0\t1973\t\\N\t\\N\t\\N\n"
    "tt0108778\ttvSeries\tFriends\tFriends\t0\t1994\t2004\t22\tComedy,Romance\n"
    "tt0133093\tmovie\tThe Matrix\tThe Matrix\t0\t1999\t\\N\t136\tAction,Sci-Fi\n"
    "tt0583459\ttvEpisode\tThe One Where Monica Gets a Roommate\tThe One Where Monica Gets a Roommate\t0\t1994\t\\N\t22\tComedy\n"
    "tt0583647\ttvEpisode\tEpisode #1.2\tEpisode #1.2\t0\t1994\t\\N\t22\tComedy\n"
    "tt0583999\ttvEpisode\tThe One Nobody Numbered\tThe One Nobody Numbered\t0\t1995\t\\N\t22\tComedy\n"
    "tt9999991\tmovie\tHidden Adult\tHidden Adult\t1\t2001\t\\N\t90\tAdult\n"
    "tt10000001\ttvMovie\tThe Matrix\tThe Matrix\t0\t2019\t\\N\t60\tDocumentary\n";

constexpr std::string_view episodes =
    "tconst\tparentTconst\tseasonNumber\tepisodeNumber\n"
    "tt0583459\ttt0108778\t1\t1\n"
    "tt0583647\ttt0108778\t1\t2\n"
    "tt0583999\ttt0108778\t\\N\t\\N\n"
    "tt0584000\ttt0999999\t1\t1\n";

constexpr std::string_view akas =
    "titleId\tordering\ttitle\tregion\tlanguage\ttypes\tattributes\tisOriginalTitle\n"
    "tt0043014\t1\tMiejsce pod słońcem\tPL\t\\N\timdbDisplay\t\\N\t0\n"
    "tt0043014\t2\tMiejsce na słońcu\tPL\t\\N\tworking\t\\N\t0\n"
    "tt0045152\t1\tŚpiewając w deszczu\tPL\t\\N\t\\N\t\\N\t0\n"
    "tt0045152\t2\tDeszczowa piosenka\tPL\t\\N\timdbDisplay\t\\N\t0\n"
    "tt0108778\t1\tPrzyjaciele\tPL\t\\N\timdbDisplay\t\\N\t0\n"
    "tt0108778\t2\tFreunde\tDE\t\\N\timdbDisplay\t\\N\t0\n"
    "tt0133093\t1\tMatrix\tPL\t\\N\timdbDisplay\t\\N\t0\n";

const Tongue polish{"pl-PL", "en-US"};
const Tongue english{"en-US", "en-US"};

// The CRC-32 of the bytes (the gzip polynomial), computed bit by bit.
std::uint32_t crc_of(std::string_view given) {
    std::uint32_t made = 0xFFFFFFFFu;

    for (const char one : given) {
        made ^= static_cast<unsigned char>(one);

        for (int bit = 0; bit < 8; ++bit) made = (made >> 1) ^ (0xEDB88320u & (0u - (made & 1u)));
    }

    return ~made;
}

// A gzip member of the text in stored DEFLATE blocks of at most 65535 bytes, with its trailer.
std::string gzipped(std::string_view given) {
    std::string made{"\x1f\x8b\x08\x00\x00\x00\x00\x00\x00\xff", 10};

    const auto put_long = [&made](std::uint32_t value) {
        for (int at = 0; at < 4; ++at) made.push_back(static_cast<char>((value >> (8 * at)) & 0xFF));
    };

    std::size_t at = 0;

    do {
        const std::size_t much = std::min<std::size_t>(65535, given.size() - at);

        made.push_back(static_cast<char>(at + much == given.size() ? 1 : 0));
        made.push_back(static_cast<char>(much & 0xFF));
        made.push_back(static_cast<char>(much >> 8));
        made.push_back(static_cast<char>(~much & 0xFF));
        made.push_back(static_cast<char>((~much >> 8) & 0xFF));
        made.append(given.substr(at, much));

        at += much;
    } while (at < given.size());

    put_long(crc_of(given));
    put_long(static_cast<std::uint32_t>(given.size()));

    return made;
}

// A fake fetcher of the data sets: a download writes the file it holds under the name asked for, or
// answers 404 for a name it does not hold; while `stalled`, a download never ends until it is
// cancelled. It keeps the targets asked for.
class Datasets : public Fetcher {
public:
    // The fetcher's name.
    [[nodiscard]] std::string_view name() const override { return "datasets"; }

    // The packed files by name.
    void hold(std::map<std::string, std::string> files) {
        const std::lock_guard<std::mutex> held{guard_};

        files_ = std::move(files);
    }

    // Every GET is a 404: the source only downloads.
    [[nodiscard]] talcite::Promise<talcite::net::Response> get(talcite::net::Request) override {
        return talcite::run(talcite::io(), []() -> talcite::net::Response {
            talcite::net::Response made;

            made.status = 404;

            return made;
        });
    }

    // Writes the held file into `into` and answers 200, or 404 without a file.
    [[nodiscard]] talcite::Promise<talcite::net::Response> save(talcite::net::Request request, stdfs::path into) override {
        std::optional<std::string> body;

        {
            const std::lock_guard<std::mutex> held{guard_};

            targets.push_back(request.url.host + request.url.target);

            if (const auto found = files_.find(request.url.target); found != files_.end()) body = found->second;
        }

        if (busy.load() > 0) {
            --busy;

            return talcite::run(talcite::io(), []() -> talcite::net::Response {
                talcite::net::Response made;

                made.status = 503;

                return made;
            });
        }

        if (stalled.load()) {
            auto [made, settle] = talcite::promised<talcite::net::Response>();

            {
                const std::lock_guard<std::mutex> held{guard_};

                stalls_.push_back(std::move(settle));
            }

            asked.store(true);

            return std::move(made);
        }

        return talcite::run(talcite::io(), [body, into]() -> talcite::net::Response {
            talcite::net::Response made;

            made.status = body ? 200 : 404;

            if (body) {
                std::ofstream out{into, std::ios::binary | std::ios::trunc};

                out << *body;
            }

            return made;
        });
    }

    std::vector<std::string> targets;
    std::atomic<int> busy{0};
    std::atomic<bool> stalled{false};
    std::atomic<bool> asked{false};

private:
    std::mutex guard_;
    std::map<std::string, std::string> files_;
    std::vector<talcite::Settle<talcite::net::Response>> stalls_;
};

// The three data sets, packed.
std::map<std::string, std::string> whole() {
    return {{"/title.basics.tsv.gz", gzipped(basics)},
            {"/title.episode.tsv.gz", gzipped(episodes)},
            {"/title.akas.tsv.gz", gzipped(akas)}};
}

// A fresh folder for a trial's base.
stdfs::path folder(const std::string& name) {
    const stdfs::path made = stdfs::temp_directory_path() / ("twa-imdb-" + name);

    std::error_code ignored;

    stdfs::remove_all(made, ignored);

    return made;
}

struct Stage {
    std::shared_ptr<Datasets> web = std::make_shared<Datasets>();
    stdfs::path where;
    std::shared_ptr<Source> source;

    // A source over a fresh folder named after the trial, its fetcher holding the three data sets.
    explicit Stage(const std::string& name)
        : where(folder(name)),
          source(imdb::source(talcite::Seam<Fetcher>{web}, talcite::Seam<talcite::UnpackProvider>{talcite::adapters::miniz::provider()},
                              where)) {
        web->hold(whole());
    }

    // Removes the trial's folder.
    ~Stage() {
        std::error_code ignored;

        stdfs::remove_all(where, ignored);
    }

    Stage(const Stage&) = delete;
    Stage& operator=(const Stage&) = delete;
};

// An identity of the kind with the title and the year.
Identity wanted(Kind kind, std::string title, std::optional<int> year = std::nullopt) {
    Identity made;

    made.kind = kind;
    made.title = std::move(title);
    made.years.from = year;

    return made;
}

// The original title of a card, or empty.
std::string original(const Card& one) {
    const std::string* made = one.description.get<std::string>(Trait::original);

    return made != nullptr ? *made : std::string{};
}

// The IMDb id of a card, or empty.
std::string imdb_of(const Card& one) {
    const auto* ids = one.description.get<std::map<std::string, std::string>>(Trait::ids);

    if (ids == nullptr) return {};

    const auto found = ids->find("imdb");

    return found != ids->end() ? found->second : std::string{};
}

// The ids of the candidates, in order.
std::vector<std::string> ids_of(const std::vector<Candidate>& found) {
    std::vector<std::string> made;

    for (const Candidate& one : found) made.push_back(one.id);

    return made;
}

// Whether the promise rejected with a `SourceTrouble` of the reason.
template <typename Value>
bool troubled(talcite::Promise<Value> one, SourceTrouble::Why why) {
    try {
        (void)std::move(one).get();
    } catch (const SourceTrouble& trouble) {
        return trouble.why() == why;
    } catch (...) {
        return false;
    }

    return false;
}

// Builds the base and returns its state.
Stock built(Stage& stage, const Tongue& tongue = polish) {
    return stage.source->restocked(tongue, std::make_shared<Stocking>()).get();
}

}

// Before the base exists the source finds nothing, refuses nothing, and says it has no base; it
// says it keeps one, so the options offer to download it.
TRIAL("IMDb: no base, no candidates and no refusal") {
    Stage stage{"brak"};

    OUGHT(stage.source->stocks());
    OUGHT(!stage.source->stock().get().made.has_value());
    OUGHT(stage.source->seek(wanted(Kind::movie, "The Matrix", 1999), polish).get().empty());
    OUGHT(stage.source->identified({{"imdb", "tt0133093"}}, polish).get().empty());
    OUGHT(stage.source->suits(Kind::movie) && stage.source->suits(Kind::series) && !stage.source->suits(Kind::album));
}

// A build downloads the three data sets, in this order, from IMDb's host, leaves none of them
// behind, and gives the state: films and series counted (the short and the adult title stay out),
// the region of the language, the moment it was made. The progress ends on the writing step.
TRIAL("IMDb: a build downloads three data sets into a base") {
    Stage stage{"budowa"};

    const auto progress = std::make_shared<Stocking>();
    const auto before = std::chrono::system_clock::now() - std::chrono::seconds{2};

    const Stock made = stage.source->restocked(polish, progress).get();

    SAME(stage.web->targets, (std::vector<std::string>{"datasets.imdbws.com/title.basics.tsv.gz", "datasets.imdbws.com/title.episode.tsv.gz",
                                                       "datasets.imdbws.com/title.akas.tsv.gz"}));
    SAME(made.entries, std::uint64_t{6});
    SAME(made.region, std::string{"PL"});
    OUGHT(made.made.has_value() && *made.made >= before);
    OUGHT(progress->step() == Stocking::Step::writing);
    OUGHT(stage.source->stock().get() == made);

    OUGHT(!stdfs::exists(stage.where / "next"));
    OUGHT(!stdfs::exists(stage.where / "base" / "work"));
    OUGHT(stdfs::exists(stage.where / "base" / "state.tsv"));

    // Without a region in the language, titles in the regions are not needed, and the third data
    // set is not downloaded at all.
    Stage plain{"bez-regionu"};

    const Stock bare = built(plain, Tongue{"en", "en"});

    SAME(plain.web->targets.size(), std::size_t{2});
    SAME(bare.entries, std::uint64_t{6});
    SAME(bare.region, std::string{});
}

// A search looks the title's key up: the primary, the original and the regional titles all lead to
// the work. The title shown is the regional one for the region of the base and the primary one for
// any other language; the closest year leads; a film is not a series, and titles left out of the
// base are not found.
TRIAL("IMDb: a search by title, with regional titles and years") {
    Stage stage{"szukanie"};

    (void)built(stage);

    const std::vector<Candidate> matrix = stage.source->seek(wanted(Kind::movie, "The Matrix", 1999), polish).get();

    SAME(ids_of(matrix), (std::vector<std::string>{"tt0133093", "tt10000001"}));
    SAME(matrix.front().source, std::string{"imdb"});
    SAME(matrix.front().card.identity.title, std::string{"Matrix"});
    SAME(original(matrix.front().card), std::string{"The Matrix"});
    SAME(matrix.front().card.identity.years.from, std::optional<int>{1999});
    OUGHT(matrix.front().card.description.get<std::chrono::minutes>(Trait::runtime) != nullptr &&
          *matrix.front().card.description.get<std::chrono::minutes>(Trait::runtime) == std::chrono::minutes{136});
    SAME(imdb_of(matrix.front().card), std::string{"tt0133093"});

    // In English the primary title stands; the 2019 television film comes second, a year further.
    const std::vector<Candidate> english_matrix = stage.source->seek(wanted(Kind::movie, "The Matrix", 2019), english).get();

    SAME(ids_of(english_matrix), (std::vector<std::string>{"tt10000001", "tt0133093"}));
    SAME(english_matrix.back().card.identity.title, std::string{"The Matrix"});

    // "Matrix" is the 1973 film and the Polish title of the 1999 one.
    SAME(ids_of(stage.source->seek(wanted(Kind::movie, "Matrix", 1973), polish).get()),
         (std::vector<std::string>{"tt0070999", "tt0133093"}));

    // Both Polish titles lead to the film; the one IMDb shows in Poland is the local title, and
    // diacritics do not matter.
    for (const std::string title : {"Deszczowa piosenka", "Spiewajac w deszczu"}) {
        const std::vector<Candidate> rain = stage.source->seek(wanted(Kind::movie, title), polish).get();

        SAME(ids_of(rain), std::vector<std::string>{"tt0045152"});
        SAME(rain.front().card.identity.title, std::string{"Deszczowa piosenka"});
        SAME(original(rain.front().card), std::string{"Singin' in the Rain"});
    }

    // A name made of the original and the translated title finds the film through its split.
    SAME(ids_of(stage.source->seek(wanted(Kind::movie, "A Place in the Sun Miejsce pod sloncem", 1951), polish).get()),
         std::vector<std::string>{"tt0043014"});

    // A working title is no key.
    OUGHT(stage.source->seek(wanted(Kind::movie, "Miejsce na słońcu"), polish).get().empty());

    // A series is found as a series, with its years and genres, and not as a film.
    const std::vector<Candidate> friends = stage.source->seek(wanted(Kind::series, "Friends"), polish).get();

    SAME(ids_of(friends), std::vector<std::string>{"tt0108778"});
    SAME(friends.front().card.identity.kind, Kind::series);
    SAME(friends.front().card.identity.title, std::string{"Przyjaciele"});
    SAME(friends.front().card.identity.years.from, std::optional<int>{1994});
    SAME(friends.front().card.identity.years.to, std::optional<int>{2004});
    OUGHT(friends.front().card.description.get<std::vector<std::string>>(Trait::genre) != nullptr &&
          *friends.front().card.description.get<std::vector<std::string>>(Trait::genre) == (std::vector<std::string>{"Comedy", "Romance"}));

    OUGHT(stage.source->seek(wanted(Kind::movie, "Friends"), polish).get().empty());
    OUGHT(stage.source->seek(wanted(Kind::movie, "Hidden Adult"), polish).get().empty());
    OUGHT(stage.source->seek(wanted(Kind::movie, "Carmencita"), polish).get().empty());
    OUGHT(stage.source->seek(wanted(Kind::album, "The Matrix"), polish).get().empty());
}

// An IMDb id the item carries leads straight to the work; the details are read again from the base;
// a season's episodes come in the order of their numbers, an episode without a title (IMDb's
// placeholder) with its number alone, and an episode without numbers or of an unknown series not
// at all. The source has no posters, and the address is the title's page.
TRIAL("IMDb: by id, details, episodes and the address") {
    Stage stage{"odcinki"};

    (void)built(stage);

    const std::vector<Candidate> rain = stage.source->identified({{"imdb", "tt0045152"}, {"tmdb", "1"}}, polish).get();

    SAME(ids_of(rain), std::vector<std::string>{"tt0045152"});
    OUGHT(stage.source->identified({{"imdb", "tt7777777"}}, polish).get().empty());
    OUGHT(stage.source->identified({{"imdb", "nm0000001"}}, polish).get().empty());

    const Card detailed = stage.source->detail(rain.front(), english).get().card;

    SAME(detailed.identity.title, std::string{"Singin' in the Rain"});

    // A candidate the base no longer knows keeps its own card.
    Candidate gone = rain.front();

    gone.id = "tt7777777";
    gone.card.identity.title = "Remembered";

    SAME(stage.source->detail(gone, polish).get().card.identity.title, std::string{"Remembered"});

    const Candidate friends = stage.source->seek(wanted(Kind::series, "Friends"), polish).get().front();
    const std::vector<Card> first = stage.source->episodes(friends, 1, polish).get().cards;

    SAME(first.size(), std::size_t{2});
    SAME(first[0].identity.kind, Kind::episode);
    SAME(first[0].identity.number, std::optional<int>{1});
    SAME(first[0].identity.title, std::string{"The One Where Monica Gets a Roommate"});
    SAME(imdb_of(first[0]), std::string{"tt0583459"});
    OUGHT(first[0].identity.parent != nullptr && first[0].identity.parent->kind == Kind::season &&
          first[0].identity.parent->number == std::optional<int>{1});
    SAME(first[1].identity.number, std::optional<int>{2});
    SAME(first[1].identity.title, std::string{});

    OUGHT(stage.source->episodes(friends, 2, polish).get().cards.empty());
    OUGHT(stage.source->episodes(friends, -1, polish).get().cards.empty());

    THREW((void)stage.source->poster(friends).get());

    SAME(stage.source->address(friends.card), std::string{"https://www.imdb.com/title/tt0108778/"});
    SAME(stage.source->address(Card{}), std::string{});
}

// A server busy for a moment (503) is asked again, and the build goes on.
TRIAL("IMDb: a busy server is asked again") {
    Stage stage{"zajety"};

    stage.web->busy.store(2);

    const Stock made = stage.source->restocked(polish, std::make_shared<Stocking>()).get();

    OUGHT(made.entries > 0);
    SAME(stage.web->busy.load(), 0);
    SAME(stage.web->targets.size(), std::size_t{5});
}

// A refresh replaces the base whole. One that fails, because a data set is missing (404) or arrives
// damaged, leaves the old base serving as it was and nothing of its own on the disk.
TRIAL("IMDb: a refresh replaces the base, a failed one keeps the old") {
    Stage stage{"odswiezanie"};

    const Stock first = built(stage);

    std::map<std::string, std::string> missing = whole();

    missing.erase("/title.episode.tsv.gz");
    stage.web->hold(missing);

    try {
        (void)stage.source->restocked(polish, std::make_shared<Stocking>()).get();

        OUGHT(false);
    } catch (const SourceTrouble& why) {
        SAME(why.status(), std::optional<int>{404});
    }

    std::map<std::string, std::string> damaged = whole();

    damaged["/title.basics.tsv.gz"].resize(damaged["/title.basics.tsv.gz"].size() - 6);
    stage.web->hold(damaged);

    THREW((void)stage.source->restocked(polish, std::make_shared<Stocking>()).get());

    OUGHT(stage.source->stock().get() == first);
    OUGHT(!stdfs::exists(stage.where / "next"));
    SAME(ids_of(stage.source->seek(wanted(Kind::movie, "The Matrix", 1999), polish).get()).front(), std::string{"tt0133093"});

    // A refresh from new data sets: one film fewer, and the new base serves at once.
    std::string fewer{basics};

    fewer.erase(fewer.find("tt0070999"), fewer.find('\n', fewer.find("tt0070999")) - fewer.find("tt0070999") + 1);

    std::map<std::string, std::string> renewed = whole();

    renewed["/title.basics.tsv.gz"] = gzipped(fewer);
    stage.web->hold(renewed);

    std::this_thread::sleep_for(std::chrono::milliseconds{1100});

    const Stock second = built(stage);

    SAME(second.entries, std::uint64_t{5});
    OUGHT(second.made > first.made);
    OUGHT(stage.source->stock().get() == second);
    SAME(ids_of(stage.source->seek(wanted(Kind::movie, "Matrix", 1973), polish).get()), std::vector<std::string>{"tt0133093"});
    OUGHT(!stdfs::exists(stage.where / "old"));
}

// A build cancelled while it downloads stops, leaves nothing behind, and does not keep the next
// build from starting; one build at a time, so a second one asked for meanwhile is refused.
TRIAL("IMDb: a cancelled build stops and leaves nothing") {
    Stage stage{"przerwana"};

    stage.web->stalled.store(true);

    const auto progress = std::make_shared<Stocking>();

    talcite::Promise<Stock> running = stage.source->restocked(polish, progress);

    for (int tries = 0; tries < 5000 && !stage.web->asked.load(); ++tries) std::this_thread::sleep_for(std::chrono::milliseconds{1});

    OUGHT(stage.web->asked.load());
    SAME(progress->step(), Stocking::Step::fetching);
    SAME(progress->part(), std::size_t{1});
    SAME(progress->parts(), std::size_t{3});

    OUGHT(troubled(stage.source->restocked(polish, std::make_shared<Stocking>()), SourceTrouble::Why::refused));

    running.cancel();

    stage.web->stalled.store(false);

    // The cancelled build tidies up on its own thread; the next one starts once it has.
    std::optional<Stock> made;

    for (int tries = 0; tries < 500 && !made; ++tries) {
        try {
            made = built(stage);
        } catch (const SourceTrouble&) {
            std::this_thread::sleep_for(std::chrono::milliseconds{10});
        }
    }

    OUGHT(made.has_value() && made->entries == 6);
    OUGHT(!stdfs::exists(stage.where / "next"));
}
