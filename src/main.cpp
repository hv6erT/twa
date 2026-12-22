#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "tal/app.hpp"
#include "tal/bytes.hpp"
#include "tal/clipboard.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/desktop.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/secrets.hpp"
#include "tal/stalls.hpp"
#include "tal/task.hpp"
#include "tal/trouble.hpp"
#include "tal/window.hpp"

#include "archiving.hpp"
#include "preset.hpp"
#include "screen.hpp"
#include "skins.hpp"
#include "speaking.hpp"

namespace {

// The text of the file `file`, or none when it cannot be read (it is missing the first time).
tal::Task<std::optional<std::string>> text_of(tal::Port<tal::fs::Files> files, tal::Path file) {
    std::optional<std::string> made;

    try {
        const std::optional<tal::Bytes> read = co_await files->read(file);

        if (read) made = std::string{reinterpret_cast<const char*>(read->data()), read->size()};
    } catch (const tal::Trouble&) {
    }

    co_return made;
}

// Keeps `text` as the file `file`, in a folder made when missing, written whole or not at all.
tal::Task<void> keep_file(tal::Port<tal::fs::Files> files, tal::Path file, std::string text) {
    try {
        co_await files->make(file.parent());
    } catch (const tal::Trouble&) {
    }

    tal::Task<void> writing = files->write(file, tal::bytes(text));

    co_await std::move(writing);
}

// Reads into `into` (the journal or the checks) its log `log` through `files`, on `loop`; without
// one, what the twa before the log wrote whole in `whole`, which then becomes the log at once and
// goes once the log is there. A journal of a newer twa stays as it is.
template <typename Logged>
void take_log(tal::Loop& loop, const tal::Port<tal::fs::Files>& files, Logged& into, const tal::Path& log, const tal::Path& whole) {
    if (const std::optional<std::string> text = tal::wait(loop, text_of(files, log))) {
        (void)into.read(*text);

        return;
    }

    const std::optional<std::string> old = tal::wait(loop, text_of(files, whole));

    if (!old || !into.read(*old)) return;

    if constexpr (requires { into.newer(); }) {
        if (into.newer()) return;
    }

    try {
        tal::wait(loop, keep_file(files, log, into.written()));
        tal::wait(loop, files->remove(whole));
    } catch (const tal::Trouble&) {
    }
}

}

// twa: archives seen as folders by every port of files (`bind_archives`), the settings saved last
// time and the language they choose (the system's, among those twa speaks, unless they name one),
// twa's languages and the person's from the folder "texts" of twa's folder of settings, twa's skins
// and the person's from its folder "skins", the state saved last time (state.json, or layout.json
// of a twa before it), the journal of changes kept there (journal.log, a change added at its end;
// journal.json of a twa before it taken over, `take_log`), the checks of files read whole
// (checks.log, the same; checks.json before) and the releases of MusicBrainz (musicbrainz.json,
// written after every change), the screen shown until the command Quit or the end of the terminal
// (`tal::Ended`: the window closed, the system ending twa), which stops the operations under way
// first, and the state and the settings kept for the next time in twa's folder of settings, and the
// folder aside of files unpacked for programs cleared (`clear_aside`). Built with TAL_SECRETS_FILE,
// the keys go to secrets.json there, readable by its owner alone, where the system has no store.
// Built with TWA_STALL_DUMP, a loop silent for 5 s has the stacks of the program written to
// stalls.txt there (`tal::StallWatch`).
int main() {
    tal::App app;
    tal::Document document;
    tal::Layers& layers = document.children().add<tal::Layers>();

    twa::bind_archives();

    tal::Port<tal::fs::Files> files;
    const std::optional<tal::Path> home = tal::wait(app.loop(), files->known(tal::fs::Known::home));
    const std::optional<tal::Path> settings = tal::wait(app.loop(), files->known(tal::fs::Known::settings));
    const std::optional<tal::Path> file = settings ? std::optional<tal::Path>{*settings / "twa" / "state.json"} : std::nullopt;
    const std::optional<tal::Path> earlier = settings ? std::optional<tal::Path>{*settings / "twa" / "layout.json"} : std::nullopt;
    const std::optional<tal::Path> options = settings ? std::optional<tal::Path>{*settings / "twa" / "settings.json"} : std::nullopt;
    std::optional<std::string> layout = file ? tal::wait(app.loop(), text_of(files, *file)) : std::nullopt;

    if (!layout && earlier) layout = tal::wait(app.loop(), text_of(files, *earlier));

    const std::optional<tal::Path> changes = settings ? std::optional<tal::Path>{*settings / "twa" / "journal.log"} : std::nullopt;

#ifdef TAL_SECRETS_FILE
    if (settings) tal::defaults().set<tal::Secrets>(std::make_shared<tal::FileSecrets>(*settings / "twa" / "secrets.json"));
#endif

    auto chosen = std::make_shared<tal::Settings>(twa::preset::builtin(), options.value_or(tal::Path{}));

    if (options) tal::wait(app.loop(), chosen->read());

    auto translations = std::make_shared<twa::Translations>();

    if (settings) tal::wait(app.loop(), translations->read(files, *settings / "twa" / "texts"));

    tal::wait(app.loop(), twa::speak(chosen->get(twa::preset::language::spoken), translations));

    auto skins = std::make_shared<twa::Skins>();

    if (settings) tal::wait(app.loop(), skins->read(files, *settings / "twa" / "skins"));

    auto screen = std::make_shared<twa::Screen>(files, tal::Port<tal::Clipboard>{}, tal::Port<tal::Processes>{}, tal::Port<tal::Desktop>{}, home.value_or(tal::Path{"."}), layout, chosen, skins, translations);

    if (settings) screen->workspace().recall_in(files, *settings / "twa" / "cache" / "listings");

    if (changes) {
        take_log(app.loop(), files, screen->journal(), *changes, *settings / "twa" / "journal.json");
        screen->journal().keep(files, *changes);
    }

    if (settings) {
        const tal::Path checked = *settings / "twa" / "checks.log";

        take_log(app.loop(), files, screen->checks(), checked, *settings / "twa" / "checks.json");
        screen->checks().keep(files, checked);

        const tal::Path released = *settings / "twa" / "musicbrainz.json";

        if (const std::optional<std::string> text = tal::wait(app.loop(), text_of(files, released))) (void)screen->releases().read(*text);

        screen->releases().keep(files, released);
    }

    (void)layers.open(screen);

    // Letters only in the options make tal draw ASCII everywhere; Unicode leaves it to the terminal.
    const auto letters = [] {
        tal::Setup made;

        made.unicode = false;

        return made;
    };
    bool lettered = !screen->options().unicode();

    if (lettered) app.reconfigure(letters());

    const tal::Hook relettering = screen->options().on<twa::OptionsAltered>([&app, &screen, &lettered, &letters](twa::OptionsAltered&) {
        if (lettered == !screen->options().unicode()) return;

        lettered = !lettered;
        app.reconfigure(lettered ? letters() : tal::Setup{});
    });
    const tal::Hook quitting = screen->on<twa::Quit>([&app](twa::Quit&) { app.stop(); });
    const tal::Hook ending = document.on<tal::Ended>([&screen](tal::Ended&) { screen->operations().stop_all(); });

    app.show(document);
    screen->begin();

#ifdef TWA_STALL_DUMP
    std::optional<tal::StallWatch> stalls;

    if (settings) stalls.emplace(app.loop(), *settings / "twa" / "stalls.txt");
#endif

    const int ended = app.run();

    if (const std::optional<std::string> text = screen->layout(); text && file) {
        try {
            tal::wait(app.loop(), keep_file(files, *file, *text));
        } catch (const std::exception&) {
        }
    }

    if (options) {
        try {
            tal::wait(app.loop(), files->make(options->parent()));
        } catch (const std::exception&) {
        }

        try {
            tal::wait(app.loop(), chosen->write());
        } catch (const std::exception&) {
        }
    }

    tal::wait(app.loop(), twa::clear_aside(files));

    return ended;
}
