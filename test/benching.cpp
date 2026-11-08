#include "twa/panels.hpp"
#include "twa/program.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>

#include "talcite/clock.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/root.hpp"
#include "talcite/term.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"
#include "twa/skins.hpp"

#include "xml.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

#if __has_include(<valgrind/callgrind.h>)
#include <valgrind/callgrind.h>
#define TWA_CALLGRIND 1
#endif

// The measurements of scripts/bench.py. They run only when `TWA_BENCH` is set; in an ordinary run
// each passes at once, so the suite does not slow down. Each measured stretch prints one line,
// `BENCH <name> <milliseconds per repetition>`, and under callgrind (started with
// `--instr-atstart=no`) it is also the only instrumented code, dumped as `<name>/<repetitions>`,
// so the script divides the instructions by the repetitions. Instruction counts repeat closely
// (stretches that wait for background work within about one percent), the times only roughly; the
// thresholds in the plan of talcite.next are set on the counts.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

// Whether the run is a measurement, asked for by scripts/bench.py.
bool benching() { return std::getenv("TWA_BENCH") != nullptr; }

// The XML codec of the panels, as in the program.
twa::codecs::Xml xml() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

// Writes a file of `much` bytes, creating its folders.
void filled(const stdfs::path& where, std::size_t much) {
    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << std::string(much, 'x');
}

// Runs `work` `times` times as one measured stretch named `name` and prints its time per
// repetition; under callgrind only this stretch is instrumented.
template <typename Work>
void measured(const std::string& name, int times, Work&& work) {
    const std::string dumped = name + "/" + std::to_string(times);
    const auto began = std::chrono::steady_clock::now();

#ifdef TWA_CALLGRIND
    CALLGRIND_ZERO_STATS;
    CALLGRIND_START_INSTRUMENTATION;
#endif

    for (int at = 0; at < times; ++at) work();

#ifdef TWA_CALLGRIND
    CALLGRIND_STOP_INSTRUMENTATION;
    CALLGRIND_DUMP_STATS_AT(dumped.c_str());
#endif

    const double each = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count() / times;

    std::printf("BENCH %s %.4f\n", name.c_str(), each);
    std::fflush(stdout);
}

// Settings of a fresh program in English, starting in the current folder, as the program trials
// have them (running.cpp).
stdfs::path aside() {
    const stdfs::path made = nooked("twa-bench-ustawienia") / "settings.json";

    std::ofstream{made, std::ios::binary} << R"({"appearance": {"language": "en-US"}, "panel": {"start": "here"}})" << '\n';

    return made;
}

// Enters a folder for its lifetime and returns to the one before.
struct Here {
    stdfs::path was;

    // Enters `where`, remembering the current folder.
    explicit Here(const stdfs::path& where) {
        std::error_code why;

        was = stdfs::current_path(why);
        stdfs::current_path(where, why);
    }

    // Returns to the folder that was current before.
    ~Here() {
        std::error_code why;

        stdfs::current_path(was, why);
    }

    Here(const Here&) = delete;
    Here& operator=(const Here&) = delete;
};

}

// The program from its construction until the panels stand on the terminal with the entries of
// the current folder (200 files): settings, language, skin and the first reading of the folder.
TRIAL("Bench: the start of the program up to the panels with their entries") {
    if (!benching()) return;

    const stdfs::path where = nooked("twa-bench-start");

    for (int at = 0; at < 200; ++at) filled(where / ("plik " + std::to_string(at) + ".txt"), 10);

    Here here{where};

    talcite::ui::frames_checked(false);

    measured("start", 1, [&where] {
        twa::Settings settings{aside()};
        talcite::Loop loop;
        talcite::Term term{{}, muted()};
        twa::ui::Program program{term, settings, {}, {}, pocketed()};

        OUGHT(awaited(loop, [&term, &program, &where] {
            try {
                return term.shown() == &program.panels() && program.panels().left()->where() == where &&
                       program.panels().left()->entries().size() >= 200;
            } catch (const std::logic_error&) {
                return false;
            }
        }));
    });

    talcite::ui::frames_checked(true);
}

// Frames of the panels over a film library of 150 items on a 200×60 terminal: a frame in which
// nothing changed, and a frame after the cursor moved one row.
TRIAL("Bench: frames of the panels over a library") {
    if (!benching()) return;

    talcite::ui::frames_checked(false);

    talcite::Loop loop;
    talcite::ManualClock time;
    twa::Settings settings;

    const stdfs::path root = nooked("twa-bench-ramki");

    for (int at = 0; at < 150; ++at) {
        const std::string name = "Film number " + std::to_string(at);

        filled(root / (name + " (19" + std::to_string(10 + at % 90) + ")") / (name + ".mkv"), 5);
    }

    founded(Library{root, Layout::jellyfin, Realm::film}, twa::codecs::json()).get();

    twa::ui::Panels one{settings, xml(), {}, {}, {}, {}, time};

    one.skin(twa::skins::read("mono").get());
    one.unicode(true);
    one.visit(one.left(), root);

    const auto ready = [&one, &root] {
        return one.left()->where() == root && !one.left()->entries().empty() && !one.left()->shelving() && !one.left()->lens_due();
    };

    OUGHT(awaited(loop, ready));

    talcite::Term term{{}, muted()};

    term.show(one);

    for (int at = 0; at < 3; ++at) term.draw();

    measured("frame-still", 200, [&term] { term.draw(); });

    std::size_t row = 1;

    measured("cursor-move", 200, [&one, &term, &row] {
        one.left()->table()->which(row);
        row = row % 100 + 1;
        term.draw();
    });

    talcite::ui::frames_checked(true);
}

// A folder of 20 000 files on the local disk: entering it, sorting it by size and by name, and
// reading it again after one file went away.
TRIAL("Bench: a folder of 20 000 files") {
    if (!benching()) return;

    talcite::ui::frames_checked(false);

    talcite::Loop loop;
    twa::Settings settings;

    const stdfs::path root = nooked("twa-bench-duzy");
    const char* const kinds[] = {".mkv", ".txt", ".jpg"};

    for (int at = 0; at < 20000; ++at)
        filled(root / ("Plik numer " + std::to_string(at) + kinds[at % 3]), static_cast<std::size_t>(at % 997));

    twa::ui::Panels one{settings};

    measured("folder-enter", 1, [&one, &loop, &root] {
        one.visit(one.left(), root);

        OUGHT(awaited(loop, [&one, &root] {
            return one.left()->where() == root && one.left()->entries().size() >= 20000 && !one.left()->shelving();
        }));

        (void)one.render({{0, 0}, {200, 60}});
    });

    measured("sort-size", 1, [&one] { one.left()->sort(twa::ui::Sort{.order = twa::ui::Order::size}); });
    measured("sort-name", 1, [&one] { one.left()->sort(twa::ui::Sort{.order = twa::ui::Order::name}); });

    std::error_code why;

    stdfs::remove(root / "Plik numer 10003.txt", why);

    const std::size_t want = one.left()->table()->rows() - 1;

    measured("folder-refresh", 1, [&one, &loop, &root, want] {
        one.revisit(root);

        OUGHT(awaited(loop, [&one, want] { return one.left()->table()->rows() == want; }));
    });

    talcite::ui::frames_checked(true);
}
