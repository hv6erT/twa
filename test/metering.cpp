#include "twa/lang.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "talcite/snapshot.hpp"
#include "twa/plan.hpp"
#include "batch.hpp"
#include "looking.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// The hint line's parts for the work in the background, in every bundled language: a job of the
// queue with its count and the jobs waiting (a job of files gives its bytes up first when the row
// is short), and a looking through a library with its sentence, each with its bar and Cancel, stand
// whole in 80 columns, so nothing a person reads to know what runs is cut off on the smallest
// screen twa is made for.
namespace {

namespace stdfs = std::filesystem;

constexpr int wide = 80;

// A library's name of an ordinary length, for the sentences of the lookings.
constexpr const char* named = "Filmy rodzinne";

// The part drawn alone in one row of 80 columns, read back.
std::string drawn(talcite::ui::Node& part) { return read(part.render({{0, 0}, {wide, 1}}), 0); }

// The label of Cancel as the hint line shows it.
std::string cancel() { return "[" + twa::Lang::instance().get("queue", "cancel") + "]"; }

// A meter of a job of files at its last entry of 999, with the bytes weighed (100 MB an entry) and
// nine jobs waiting behind it.
std::shared_ptr<twa::ui::Meter> carrying(twa::ui::Operation doing) {
    auto made = std::make_shared<twa::ui::Meter>();

    made->doing = doing;
    made->many = 999;
    made->at = 998;
    made->waiting = 9;

    for (std::size_t at = 0; at <= made->many; ++at) made->sums.push_back({at * 100'000'000U, at + 1});

    return made;
}

// A meter of a job of a plan at its last item of 999, under the word of its kind, with nine jobs
// waiting behind it.
std::shared_ptr<twa::ui::Meter> planning(const char* word) {
    auto made = std::make_shared<twa::ui::Meter>();
    auto tally = std::make_shared<twa::shelf::Tally>();

    tally->whole.store(999);
    tally->done.store(998);

    made->tally = tally;
    made->word = word;
    made->waiting = 9;

    return made;
}

// Whether the row holds the text whole.
bool holds(const std::string& row, const std::string& text) { return row.find(text) != std::string::npos; }

}

// Every bundled language, each operation and each word of a plan at 999 of 999 with nine jobs
// waiting, and each looking through a library of an ordinary name: the words, the counts and Cancel
// are all in the row.
TRIAL("Hint line: in every language a job of the queue and a looking stand whole in 80 columns") {
    talcite::Loop loop;

    const stdfs::path lang = stdfs::path{__FILE__}.parent_path().parent_path() / "lang";

    std::error_code why;

    std::size_t files = 0;

    std::vector<std::string> cut;

    for (const auto& file : stdfs::directory_iterator{lang, why}) {
        if (file.path().extension() != ".json") continue;

        ++files;

        const std::string code = talcite::fs::to_string(file.path().stem());

        std::optional<Bundled> tongue;

        if (code != "en-US") tongue.emplace(code);

        SAME(outcome(loop, twa::Lang::instance().read(code)), std::string{});

        const twa::Lang& said = twa::Lang::instance();
        const std::string waiting = twa::filled(said.get("queue", "waiting"), {"9"});

        // A job of files: when its bytes leave no room, they give way, and the count and the jobs
        // waiting stay.
        for (const auto& [doing, word] : {std::pair{twa::ui::Operation::copy, "copy"}, std::pair{twa::ui::Operation::move, "move"},
                                          std::pair{twa::ui::Operation::erase, "erase"}}) {
            twa::ui::Underway part{carrying(doing)};

            const std::string row = drawn(part);

            if (!holds(row, twa::filled(said.get("queue", word), {"999", "999"})) || !holds(row, waiting) || !holds(row, cancel()))
                cut.push_back(code + ": " + row);
        }

        for (const char* word : {"tidy", "drop", "undo", "redo", "readying", "covering", "mail", "return"}) {
            twa::ui::Underway part{planning(word)};

            const std::string row = drawn(part);

            if (!holds(row, twa::filled(said.get("queue", word), {"999", "999"})) || !holds(row, waiting) || !holds(row, cancel()))
                cut.push_back(code + ": " + row);
        }

        for (const char* word : {"tidy", "drop", "recognize", "undo", "redo"}) {
            auto lookouts = std::make_shared<twa::ui::Lookouts>();

            lookouts->library.active = true;
            lookouts->library.said = twa::filled(said.get("looking", word), {named});

            twa::ui::Looking part{lookouts};

            const std::string row = drawn(part);

            if (!holds(row, lookouts->library.said) || !holds(row, cancel())) cut.push_back(code + ": " + row);
        }
    }

    OUGHT(files >= 14);

    SAME(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});

    std::string told;

    for (const std::string& one : cut) told += "\n  " + one;

    if (!cut.empty()) ::tal::testing::fell(__FILE__, __LINE__, "rows cut in 80 columns:" + told);
}

// The bytes of a job of files stay while the row has room for them.
TRIAL("Hint line: the bytes of a job of files stand in the row while it has room") {
    talcite::Loop loop;

    SAME(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});

    twa::ui::Underway part{carrying(twa::ui::Operation::copy)};

    const std::string row = read(part.render({{0, 0}, {120, 1}}), 0);

    OUGHT(holds(row, "Copying 999/999 · "));
    OUGHT(holds(row, " of "));
    OUGHT(holds(row, "+9 waiting"));
}

// A plan that brings files in counts the whole plan by the weight of its steps, the bytes of its
// copies with them: a series of many episodes goes once from 0 to 100%, not once for every file,
// and the row says the bytes beside the count of items, which says 1/1 for the whole series. A
// tally nobody weighed counts the running operation alone, and says no bytes.
TRIAL("Hint line: a plan counts the whole by its weight and says its bytes") {
    talcite::Loop loop;

    SAME(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});

    auto tally = std::make_shared<twa::shelf::Tally>();

    tally->whole.store(1);
    tally->weighed({3000, 0});
    tally->stepping({1500, 0}, {1500, 0});

    SAME(tally->share(), 0.5);
    SAME(tally->borne(), (std::optional<std::pair<std::uint64_t, std::uint64_t>>{std::pair<std::uint64_t, std::uint64_t>{1500, 3000}}));

    auto meter = std::make_shared<twa::ui::Meter>();

    meter->tally = tally;
    meter->word = "drop";

    twa::ui::Underway part{meter};

    const std::string row = read(part.render({{0, 0}, {120, 1}}), 0);

    OUGHT(holds(row, "Bringing in 1/1 · "));
    OUGHT(holds(row, " of "));
    OUGHT(holds(row, "50%"));

    // Before the plan has counted its items the row says it is getting ready, not "1/0".
    auto early = std::make_shared<twa::ui::Meter>();

    early->tally = std::make_shared<twa::shelf::Tally>();
    early->word = "drop";

    twa::ui::Underway ready{early};

    const std::string first = read(ready.render({{0, 0}, {120, 1}}), 0);

    OUGHT(holds(first, "Getting ready…"));
    OUGHT(!holds(first, "/0"));

    // The step's watch ends: it is behind at once, and the share does not fall back.
    tally->unwatched();

    SAME(tally->share(), 1.0);

    auto plain = std::make_shared<twa::shelf::Tally>();

    plain->whole.store(1);

    SAME(plain->share(), 0.0);
    OUGHT(!plain->borne().has_value());

    meter->tally = plain;

    OUGHT(!holds(read(part.render({{0, 0}, {120, 1}}), 0), " · "));
}

// A chain of plans counts each plan by its weight (`Meter::sums`): behind the first entry of one
// step, with three steps of the second still to go, a quarter is done.
TRIAL("Hint line: a chain of plans counts each plan by its weight") {
    talcite::Loop loop;

    SAME(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});

    auto meter = std::make_shared<twa::ui::Meter>();

    meter->tally = std::make_shared<twa::shelf::Tally>();
    meter->word = "return";
    meter->many = 2;
    meter->at = 1;
    meter->sums = twa::ui::summed({twa::ui::Weight{0, 1}, twa::ui::Weight{0, 3}});

    twa::ui::Underway part{meter};

    const std::string row = read(part.render({{0, 0}, {120, 1}}), 0);

    OUGHT(holds(row, "Returning: entry 2 of 2"));
    OUGHT(holds(row, "25%"));
}
