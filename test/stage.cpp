#include "stage.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <ctime>
#include <exception>
#include <fstream>
#include <iterator>
#include <memory>
#include <system_error>
#include <version>

#ifdef _WIN32
#include <windows.h>
#endif

#include "talcite/encoding.hpp"
#include "talcite/fs.hpp"
#include "talcite/image.hpp"
#include "twa/lang.hpp"
#include "twa/settings.hpp"
#include "twa/skins.hpp"

namespace {

// Waiting rings on the loop's bell, not on a clock: pool work that comes back to the loop rings
// and wakes the trial at once; work that does not come back (a file written in the background)
// wakes it after this time at the latest.
constexpr std::chrono::milliseconds nap{5};

// The longest `awaited` waits: long enough to sit out a slow machine, and short enough for a trial
// waiting for something that will never come to fail in reasonable time.
constexpr std::chrono::seconds patience{10};

}

// A row of the view as text: cells without a letter (the second half of a wide character) are
// skipped, and trailing spaces are cut, since a frame, if there is one, stands at the end anyway.
std::string read(const talcite::Snapshot& one, int y) {
    std::string made;

    for (int x = 0; x < one.size().wide; ++x)
        if (const char32_t letter = one.at({x, y}).letter; letter != 0) made += talcite::spelled(letter);

    while (!made.empty() && made.back() == ' ') made.pop_back();

    return made;
}

// Whether the text appears in any row of the view.
bool anywhere(const talcite::Snapshot& one, std::string_view said) { return !row(one, said).empty(); }

// What the source reads in the address (`Source::linked`), waited for; nothing when the address is
// not the source's.
std::optional<std::vector<twa::shelf::Candidate>> linked_by(twa::shelf::Source& one, std::string_view address, twa::shelf::Kind wanted) {
    std::optional<talcite::Promise<std::vector<twa::shelf::Candidate>>> reading = one.linked(address, wanted);

    if (!reading) return std::nullopt;

    return std::move(*reading).get();
}

// Whether an image under the node holds a picture. A picture is painted with colors the trial root
// does not have, so we ask the node.
bool pictured(talcite::ui::Node& under) {
    if (auto* image = dynamic_cast<talcite::ui::Image*>(&under); image != nullptr && image->held()) return true;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (pictured(*under.children()[at])) return true;

    return false;
}

// A path written in the trial with slashes, turned into how the system shows it: twa's windows
// speak in system paths, so on Windows it has backslashes.
std::string native(std::string_view relative) {
    std::string made{relative};

#ifdef _WIN32
    std::replace(made.begin(), made.end(), '/', '\\');
#endif

    return made;
}

#ifdef _WIN32
// The contents of a file the program is writing, read so as not to disturb it. On Windows the
// file is opened with `FILE_SHARE_DELETE`, as in `slurped`: `std::ifstream` shares only
// reading and writing, and a trial that keeps opening the file in an `awaited` loop would make the
// program's rename onto that name fail ("Cannot rename"), a failure caused by the trial itself. A
// missing file gives an empty string.
std::string peeked(const std::filesystem::path& where) {
    const HANDLE one = CreateFileW(where.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                   nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

    if (one == INVALID_HANDLE_VALUE) return {};

    std::string made;
    std::array<char, 4096> part{};
    DWORD got = 0;

    while (ReadFile(one, part.data(), static_cast<DWORD>(part.size()), &got, nullptr) != 0 && got != 0)
        made.append(part.data(), got);

    CloseHandle(one);

    return made;
}
#else
// The contents of a file, or an empty string when it is missing.
std::string peeked(const std::filesystem::path& where) {
    std::ifstream input{where, std::ios::binary};

    return {std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}
#endif

// The first row that contains the text, or an empty string when there is none.
std::string row(const talcite::Snapshot& one, std::string_view said) {
    for (int y = 0; y < one.size().high; ++y)
        if (std::string made = read(one, y); made.find(said) != std::string::npos) return made;

    return {};
}

namespace {

// A row of the plan window found by its tick and the start of its name: the row, and the mark
// between them.
struct Listed {
    std::string row;
    std::string mark;
};

// The first row that shows the tick `box`, then the meter, then a mark, then `name` from its start.
// The mark is one character between two spaces; the meter between the tick and the mark is
// whatever stands there, as long as it holds no letter or digit (its segments, or the unknown glyph
// of a bare skin).
std::optional<Listed> found_listed(const talcite::Snapshot& one, std::string_view box, std::string_view name) {
    for (int y = 0; y < one.size().high; ++y) {
        const std::string made = read(one, y);

        for (std::size_t at = made.find(box); at != std::string::npos; at = made.find(box, at + 1)) {
            const std::size_t from = at + box.size();

            if (from >= made.size() || made[from] != ' ') continue;

            for (std::size_t named = made.find(name, from); named != std::string::npos; named = made.find(name, named + 1)) {
                if (named < from + 3 || made[named - 1] != ' ') continue;

                // The mark: one character of UTF-8 before the space, its first byte found back
                // over the bytes that continue it, with a space before it.
                std::size_t mark = named - 2;

                while (mark > from && (static_cast<unsigned char>(made[mark]) & 0xC0U) == 0x80U) --mark;

                if (mark <= from || made[mark - 1] != ' ') continue;

                const std::string_view meter = std::string_view{made}.substr(from, mark - from);

                if (std::none_of(meter.begin(), meter.end(), [](char letter) { return std::isalnum(static_cast<unsigned char>(letter)) != 0; }))
                    return Listed{made, made.substr(mark, named - 1 - mark)};
            }
        }
    }

    return std::nullopt;
}

}

// The row of the plan window that shows the tick `box`, then the meter, then any mark, then `name`
// from its start (`found_listed`), or an empty string when there is none.
std::string listed(const talcite::Snapshot& one, std::string_view box, std::string_view name) {
    const std::optional<Listed> found = found_listed(one, box, name);

    return found ? found->row : std::string{};
}

// The mark of that row, or an empty string when there is none.
std::string marked(const talcite::Snapshot& one, std::string_view box, std::string_view name) {
    const std::optional<Listed> found = found_listed(one, box, name);

    return found ? found->mark : std::string{};
}

// How many segments of the meter in the first row with the text and a meter are lit, and how many
// there are: a segment is a cell of the meter's lit glyph (`lit`) or its empty one (`empty`), lit
// when it has the lit glyph and is not faint, as the mono skin draws the empty ones (in Unicode
// both glyphs are the same). Nothing when no row has both.
std::optional<std::pair<int, int>> metered(const talcite::Snapshot& one, std::string_view said, char32_t lit, char32_t empty) {
    for (int y = 0; y < one.size().high; ++y) {
        if (read(one, y).find(said) == std::string::npos) continue;

        std::pair<int, int> made{0, 0};

        for (int x = 0; x < one.size().wide; ++x) {
            const talcite::Cell cell = one.at({x, y});

            if (cell.letter != lit && cell.letter != empty) continue;

            ++made.second;

            if (cell.letter == lit && !cell.style.faint) ++made.first;
        }

        if (made.second == 0) continue;

        return made;
    }

    return std::nullopt;
}

// A key event for a letter with modifiers.
talcite::ui::KeyEvent keyed(char32_t letter, talcite::ui::Mods mods) {
    return talcite::ui::KeyEvent{talcite::ui::Key{letter, mods}};
}

// A key sent through the root, as from the terminal. The root holds the windows until the event
// ends, so a button that takes down its own window is not left without an owner.
bool pressed(talcite::ui::Root& top, talcite::ui::Code code, talcite::ui::Mods mods) {
    talcite::ui::KeyEvent what{talcite::ui::Key{code, mods}};

    return top.dispatch(what);
}

// A letter key sent through the root, in the same way.
bool pressed(talcite::ui::Root& top, char32_t letter, talcite::ui::Mods mods) {
    talcite::ui::KeyEvent what = keyed(letter, mods);

    return top.dispatch(what);
}

// Types the text letter by letter, decoding UTF-8, so a Polish letter goes in as one character,
// not two bytes.
void typed(talcite::ui::Root& top, std::string_view what) {
    std::size_t at = 0;

    while (at < what.size()) {
        talcite::ui::KeyEvent letter{talcite::utf8::decode(what, at)};

        (void)top.dispatch(letter);
    }
}

// A fresh, empty trial folder in the temporary folder; whatever a previous run left there goes away.
std::filesystem::path nooked(std::string_view name) {
    const std::filesystem::path made = std::filesystem::temp_directory_path() / talcite::fs::from_string(name);

    std::error_code why;

    std::filesystem::remove_all(made, why);
    std::filesystem::create_directories(made, why);

    return made;
}

// A file of the given length without writing its contents, as `resize_file` does. libc++ on
// Windows truncates the length there to 32 bits (its `off_t`), turning 5 GiB into 1 GiB; there we
// do through the system what MSVC's `resize_file` does.
void stretched(const std::filesystem::path& where, std::uintmax_t size, std::error_code& why) {
    why.clear();

#if defined(_WIN32) && defined(_LIBCPP_VERSION)
    const HANDLE file = CreateFileW(where.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);

    if (file == INVALID_HANDLE_VALUE) {
        why.assign(static_cast<int>(GetLastError()), std::system_category());

        return;
    }

    FILE_END_OF_FILE_INFO end{};

    end.EndOfFile.QuadPart = static_cast<LONGLONG>(size);

    if (SetFileInformationByHandle(file, FileEndOfFileInfo, &end, sizeof end) == 0)
        why.assign(static_cast<int>(GetLastError()), std::system_category());

    CloseHandle(file);
#else
    std::filesystem::resize_file(where, size, why);
#endif
}

// A symbolic link, if the system makes it: Windows refuses without the privilege, and Wine accepts
// and makes nothing (libc++ takes its word for it, libstdc++ under MinGW does not even ask). A
// trial that needs one then backs off instead of blaming the program.
bool symlinked(const std::filesystem::path& where, const std::filesystem::path& onto, bool folder) {
    std::error_code why;

    if (folder) std::filesystem::create_directory_symlink(onto, where, why);
    else std::filesystem::create_symlink(onto, where, why);

    return !why && std::filesystem::is_symlink(std::filesystem::symlink_status(where, why)) && !why;
}

// A shipped skin from the project placed in the user's skins folder, as installation would put it
// there. A trial that goes through OK in the options applies the skin from the settings and needs
// its file.
void shipped(std::string_view skin) {
    const std::filesystem::path root = std::filesystem::path{__FILE__}.parent_path().parent_path();
    const std::string file = std::string{skin} + ".json";

    std::error_code why;

    std::filesystem::create_directories(twa::skins::where(), why);
    std::filesystem::copy_file(root / "skins" / file, twa::skins::where() / file,
                               std::filesystem::copy_options::overwrite_existing, why);
}

// The clock's zone set to UTC while a window or a text that names a moment is made, so that it
// reads the same on every computer; the zone from before comes back afterwards.
Utc::Utc() {
    if (const char* was = std::getenv("TZ")) was_ = was;

    zoned("UTC0");
}

// Puts the zone from before back.
Utc::~Utc() { zoned(was_); }

// Sets the zone, or unsets it for nothing.
void Utc::zoned(const std::optional<std::string>& one) {
#ifdef _WIN32
    (void)_putenv_s("TZ", one ? one->c_str() : "");
    _tzset();
#else
    if (one) ::setenv("TZ", one->c_str(), 1);
    else ::unsetenv("TZ");

    ::tzset();
#endif
}

// A shipped language placed in the user's languages folder for the duration of a trial, as
// installation would put it there. The file goes away with the object: the `auto` language takes
// the closest one from the list, so a Polish file left behind would make later trials speak Polish
// on every Polish system.
Bundled::Bundled(std::string_view code) : file_{twa::Lang::where() / (std::string{code} + ".json")} {
    const std::filesystem::path root = std::filesystem::path{__FILE__}.parent_path().parent_path();

    std::error_code why;

    std::filesystem::create_directories(twa::Lang::where(), why);
    std::filesystem::copy_file(root / "lang" / file_.filename(), file_, std::filesystem::copy_options::overwrite_existing,
                               why);
}

// Removes the language file again.
Bundled::~Bundled() {
    std::error_code why;

    std::filesystem::remove(file_, why);
}

// Turns the loop until the condition holds or patience runs out. The condition is checked after
// every turn, because a promise's continuation comes back to the loop and nothing changes without
// a turn.
bool awaited(talcite::Loop& loop, const std::function<bool()>& until) {
    const auto end = std::chrono::steady_clock::now() + patience;

    while (std::chrono::steady_clock::now() < end) {
        (void)loop.turn();

        if (until()) return true;

        (void)loop.bell().wait(nap);
    }

    (void)loop.turn();

    return until();
}

// A few turns of the loop, to check that something did not happen: we wait on the bell after
// each one, so whatever was going to come back anyway has the time to.
void settled(talcite::Loop& loop, int turns) {
    for (int at = 0; at < turns; ++at) {
        (void)loop.bell().wait(nap);
        (void)loop.turn();
    }
}

// A promise taken to its end on the trial's loop, including one that comes back to the loop on the
// way (`here`), where `get` would hang. Gives an empty string on fulfilment, the error text on
// rejection, and, when it does not settle in time, a string that says so. The loop collects the
// result (`on`), so that the end marker is written and read on the same thread; a promise ending
// on the pool would otherwise race with the trial reading it.
std::string outcome(talcite::Loop& loop, talcite::Promise<void> what) {
    const auto over = std::make_shared<bool>(false);
    const auto said = std::make_shared<std::string>();

    talcite::Promise<void> kept = std::move(what)
                                      .on(loop)
                                      .then([over] { *over = true; })
                                      .recover([over, said](const std::exception& why) {
                                          *said = why.what();
                                          *over = true;

                                          if (said->empty()) *said = "rejected without a word";
                                      });

    if (!awaited(loop, [over] { return *over; })) return "did not settle in time";

    return *said;
}

// A console without a terminal: there is no one to talk to, so probing asks nothing and hears
// nothing, and whatever `Term` writes is dropped instead of landing in the trials' output. The
// environment is that of a typical terminal, not of the process, so that colors do not depend on
// what the run was started from.
std::string_view Mute::name() const { return "mute console"; }

// The environment as a typical terminal has it: TERM and LANG, nothing else.
std::optional<std::string> Mute::variable(std::string_view name) const {
    if (name == "TERM") return std::string{"xterm-256color"};

    if (name == "LANG") return std::string{"C.UTF-8"};

    return std::nullopt;
}

// Not interactive: nothing to probe.
bool Mute::lively() const { return false; }

// No VT sequences.
bool Mute::vt() const { return false; }

// No size known.
std::optional<talcite::ui::Size> Mute::size() const { return std::nullopt; }

// The usual double-click interval, 400 ms.
std::chrono::milliseconds Mute::double_click() const { return std::chrono::milliseconds{400}; }

void Mute::raw(bool) {}

void Mute::write(std::string_view) {}

// Hears nothing, ever.
std::string Mute::hear(std::optional<std::chrono::milliseconds>, const talcite::Bell*) { return {}; }

// A clipboard in memory. Trials do not reach the system clipboard: on Windows they would overwrite
// what the user had copied.
std::string_view Pocket::name() const { return "pocket"; }

// Keeps the text and counts the copy.
bool Pocket::copy(std::string_view what) {
    ++copies;

    kept = std::string{what};

    return true;
}

// The text copied last, if any.
std::optional<std::string> Pocket::paste() { return kept; }

// Keeps the files, or forgets them for an empty list. Returns `system`, which plays a system
// clipboard that took them or, when false, a clipboard that kept them only in the program.
bool Pocket::give(const talcite::Files& what) {
    if (what.paths.empty()) files.reset();
    else files = what;

    return system;
}

// The files given last, if any.
std::optional<talcite::Files> Pocket::taken() { return files; }

// The mute console behind a seam, for `Term` in trials.
talcite::Seam<talcite::Console> muted() { return talcite::Seam<talcite::Console>{std::make_shared<Mute>()}; }

// The memory clipboard behind a seam.
talcite::Seam<talcite::Clipboard> pocketed() { return talcite::Seam<talcite::Clipboard>{std::make_shared<Pocket>()}; }

// Settings with nothing in them, for the windows whose keys come from the settings: the defaults,
// the same for every trial and alive for the whole run.
const twa::Store& defaults() {
    static const twa::Settings made;

    return made;
}
