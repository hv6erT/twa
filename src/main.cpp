#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "tal/app.hpp"
#include "tal/bytes.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"
#include "tal/window.hpp"

#include "screen.hpp"
#include "speaking.hpp"

namespace {

// The text of the file `file`, or none when it cannot be read (it is missing the first time).
tal::Task<std::optional<std::string>> text_of(tal::Port<tal::fs::Files> files, tal::Path file) {
    std::optional<std::string> made;

    try {
        const tal::Bytes read = co_await files->read(file);

        made = std::string{reinterpret_cast<const char*>(read.data()), read.size()};
    } catch (const tal::Trouble&) {
    }

    co_return made;
}

// Keeps `text` as the file `file`, in a folder made when missing, written whole or not at all.
tal::Task<void> kept(tal::Port<tal::fs::Files> files, tal::Path file, std::string text) {
    try {
        co_await files->make(file.parent());
    } catch (const tal::Trouble&) {
    }

    tal::Task<void> writing = files->write(file, tal::bytes(text));

    co_await std::move(writing);
}

}

// twa: the language of the system (among those twa speaks), the layout saved last time, the screen
// shown until the command Quit, and the layout kept for the next time in twa's folder of settings.
int main() {
    tal::App app;
    tal::Document document;
    tal::Layers& layers = document.children().add<tal::Layers>();

    if (const std::optional<tal::text::Language> language = tal::text::proposed()) {
        tal::text::choose(*language);
        tal::wait(app.loop(), twa::spoken(std::string{language->tag()}));
    }

    tal::Port<tal::fs::Files> files;
    const std::optional<tal::Path> home = tal::wait(app.loop(), files->known(tal::fs::Known::home));
    const std::optional<tal::Path> settings = tal::wait(app.loop(), files->known(tal::fs::Known::settings));
    const std::optional<tal::Path> file = settings ? std::optional<tal::Path>{*settings / "twa" / "layout.json"} : std::nullopt;
    const std::optional<std::string> layout = file ? tal::wait(app.loop(), text_of(files, *file)) : std::nullopt;
    auto screen = std::make_shared<twa::Screen>(files, home.value_or(tal::Path{"."}), layout);

    (void)layers.open(screen);

    const tal::Hook quitting = screen->on<twa::Quit>([&app](twa::Quit&) { app.stop(); });

    app.show(document);
    screen->begun();

    const int ended = app.run();

    if (const std::optional<std::string> text = screen->layout(); text && file) {
        try {
            tal::wait(app.loop(), kept(files, *file, *text));
        } catch (const std::exception&) {
        }
    }

    return ended;
}
