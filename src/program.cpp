#include "twa/program.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>
#include <system_error>
#include <utility>

#include "talcite/button.hpp"
#include "talcite/child.hpp"
#include "talcite/desktop.hpp"
#include "talcite/fs.hpp"
#include "talcite/message.hpp"
#include "talcite/promise.hpp"
#include "talcite/root.hpp"
#include "talcite/event.hpp"
#include "talcite/modals.hpp"
#include "talcite/setup.hpp"
#include "talcite/time.hpp"
#include "twa/codecs.hpp"
#include "twa/event.hpp"
#include "twa/hooked.hpp"
#include "twa/lang.hpp"
#include "twa/order.hpp"
#include "twa/viewscreen.hpp"
#include "bars.hpp"
#include "twa/skins.hpp"
#include "twa/mend.hpp"
#include "twa/roster.hpp"
#include "twa/editscreen.hpp"
#include "twa/screen.hpp"
#include "twa/session.hpp"
#include "twa/settings.hpp"

namespace twa::ui {

// Assembling the application. `Program` is the only place that knows all the screens at once and
// knows what their events mean: F4 brings up the editor, F3 the viewer, `DoneEvent` sends them
// away, a save refreshes the panels, and confirmed options retune everyone. It also knows `Term`,
// but only to tell it `show`, `stop` or `reconfigure`; it touches neither drawing nor keys.
//
// The program has no interface of its own: no widget, no text and no key of its own invention.
// Anything like that belongs to a screen. Since `Term` can be set up without a terminal, the whole
// assembly can be checked by a test.
//
// The border with `Term` runs like this: `Term` is the device (raw mode, decoder, frames, loop)
// and knows which root it draws; `Program` knows which roots exist at all and which one should be
// shown after what. talcite knows neither the panels nor the editor, and that stays so.

namespace {

// The `appearance.colors` setting, for the library's `Setup`. `auto` means "say nothing", and then
// `Term` detects the terminal itself; any other value is a wish that `Term` fulfills and `Root`
// passes on to the skin as a fact.
[[nodiscard]] std::optional<talcite::Colors> wished(const std::string& said) {
    if (said == "mono") return talcite::Colors::mono;
    if (said == "16") return talcite::Colors::ansi;
    if (said == "256") return talcite::Colors::palette;
    if (said == "rgb") return talcite::Colors::rgb;

    return std::nullopt;
}

// The `appearance.glyphs` setting, in the same way: "ascii" or "unicode" is a wish, anything else
// (`auto`) leaves the choice to `Term`.
[[nodiscard]] std::optional<bool> lettered(const std::string& said) {
    if (said == "ascii") return false;
    if (said == "unicode") return true;

    return std::nullopt;
}

// Pictures (`appearance.pictures`). `pixels`, the default, tells the terminal nothing about
// graphics: there are pixels when talcite's probe finds sixel support and the cell size, and the
// picture's characters (when the picture is covered or there are no pixels) are sextants.
// `sextants` and `blocks` turn pixels off explicitly and choose the characters. Sextants are
// always only a wish: the probe takes the lesser of the wish and the terminal's ceiling, and it
// measures the character's width, not whether the font has it, so `blocks` remains for a font
// without sextants.
void pictured(const std::string& said, talcite::Setup& into) {
    into.blocks = said == "blocks" ? talcite::ui::Blocks::basic : talcite::ui::Blocks::sextants;

    if (said == "sextants" || said == "blocks") into.graphics = talcite::Graphics::none;
}

// The terminal setup that the appearance settings ask for.
[[nodiscard]] talcite::Setup told(const Settings& settings) {
    talcite::Setup made;

    made.colors = wished(settings.get<std::string>("appearance", "colors"));
    made.unicode = lettered(settings.get<std::string>("appearance", "glyphs"));
    pictured(settings.get<std::string>("appearance", "pictures"), made);

    return made;
}

}

struct Program::Held {
    talcite::Term& term;
    Settings& settings;
    codecs::Readers readers;
    talcite::Seam<talcite::ImageProvider> images;
    talcite::Seam<talcite::Clipboard> clipboard;
    std::vector<talcite::Seam<shelf::Source>> sources;

    // The screens are made only once the settings are settled (`started`). With a damaged file the
    // question screen (`Mend`) comes first, and retuning panels after the repair would be a second
    // route to what an ordinary start gives. The question screen stays in memory until the program
    // ends: it emits `DoneEvent` from its own handler, and a root must not die in the middle of its
    // own `dispatch`.
    std::shared_ptr<Panels> panels;
    std::optional<Screens> screens;

    // The hooks of the program's listeners on the panels, which live as long as the program.
    Hooks heard;

    std::shared_ptr<Mend> mend;

    // Until the start is over the terminal shows an empty root: `Term::run` throws without a root,
    // and the loop must run for the start's promises to come back. A failure that happens without
    // English sets up its own root with nothing but the message (`fatal`); both live as long as the
    // program.
    talcite::ui::Root blank;
    std::shared_ptr<talcite::ui::Root> fallen;
    std::optional<talcite::Promise<void>> starting;
    int code = 0;

    // One of each, made lazily: the editor at the first F4, the viewer at the first F3. They die
    // when they leave; once taken off the list, a screen still lives until the next turn of the
    // loop, because it announces its leaving from its own handler.
    std::shared_ptr<EditScreen> edit_screen;
    std::shared_ptr<ViewScreen> view_screen;

    // The program quits through its screens (`leaving`). This state lasts from the request to quit
    // until only the panels are left, or until some screen says it stays (`StayEvent`).
    bool quitting = false;

    // The program's state (state.json next to the settings file): where the panels stood, their
    // trails, "Go to..." and the visited shares. The panels emit `PlacedEvent`, and the write
    // happens a second later (one write after a series of moves, not several), and once more on
    // exit. Paths given on the command line (`asked`) win over everything.
    Session session;
    std::vector<std::filesystem::path> asked;

    // The program's cache on this computer, where the panels keep the memory of the libraries
    // (`Panels::recall_at`); empty, as in the trials, means no memory.
    std::filesystem::path cache;

    // The program's state folder on this computer, where the panels keep their history
    // (`Panels::panel_history_at`); empty, as in the trials, means none.
    std::filesystem::path state;
    std::optional<talcite::Promise<void>> noted;
    bool due = false;

    Held(talcite::Term& given, Settings& kept, codecs::Readers made, talcite::Seam<talcite::ImageProvider> seen,
         talcite::Seam<talcite::Clipboard> copied, std::vector<talcite::Seam<shelf::Source>> told,
         std::vector<std::filesystem::path> wanted, std::filesystem::path cached, std::filesystem::path stated)
        : term(given), settings(kept), readers(std::move(made)), images(std::move(seen)), clipboard(std::move(copied)),
          sources(std::move(told)), session(kept.where().parent_path() / "state.json"), asked(std::move(wanted)),
          cache(std::move(cached)),
          state(std::move(stated)) {}

    // The skin from the settings, or the built-in one when that cannot be loaded. This is the only
    // place that swallows that failure, and the only one entitled to: there is nobody to abort the
    // start. The name in the settings stays untouched: a skin file that has gone missing is no
    // reason to forget which one the user chose. The promise always fulfills: `recover` lets the read
    // end however it ends, and the built-in skin is in reserve from the beginning.
    [[nodiscard]] talcite::Promise<talcite::ui::Skin> worn() const {
        const auto made = std::make_shared<talcite::ui::Skin>(skins::plain());

        return skins::read(settings.get<std::string>("appearance", "skin"))
            .then([made](talcite::ui::Skin got) { *made = std::move(got); })
            .recover([](const std::exception&) {})
            .then([made] { return *made; });
    }

    // The start as a chain of promises: the settings file, the language from the settings, the skin
    // from the settings. The pool reads the disk and the main thread waits for nothing; until then
    // the terminal shows the empty root. With a damaged file the question (`Mend`) comes first, and
    // after it the same chain from the language on, because the file may have named a different
    // one. A missing English language file, or any exception while assembling the screens, ends in
    // a message without `Lang` (`fatal`).
    void begun() {
        starting.emplace(settings.read()
                             .then([this] { return session.read(); })
                             .then([this] { return dressed(); })
                             .here()
                             .then([this](talcite::ui::Skin skin) {
                                 if (settings.damaged()) mended(std::move(skin));
                                 else started(std::move(skin));
                             })
                             .recover([this](const std::exception& why) { fatal(why.what()); }));
    }

    // The language and the skin from the current settings, at the start and after repairing the
    // file.
    [[nodiscard]] talcite::Promise<talcite::ui::Skin> dressed() {
        return Lang::instance()
            .read(settings.get<std::string>("appearance", "language"))
            .then([this] { return worn(); });
    }

    // The screen asking about the damaged file. Once it is resolved, the language and the skin are
    // read again (the file may have named other ones), and only then do the screens come up.
    void mended(talcite::ui::Skin skin) {
        mend = std::make_shared<Mend>(settings, skin);

        mend->keep(mend->on<DoneEvent>([this](DoneEvent&) {
            starting.emplace(dressed()
                                 .here()
                                 .then([this](talcite::ui::Skin again) { started(std::move(again)); })
                                 .recover([this](const std::exception& why) { fatal(why.what()); }));

            return true;
        }));

        term.show(*mend);
    }

    // A message for when the program has nothing to speak with yet, and after a failure from the
    // loop: the built-in skin, in English and without `Lang`, because `Lang` may be what failed.
    // Not `std::cerr`: the terminal is in the program's mode, and text on the raw output would be
    // buried under it. The button, Enter and Esc close it; the program then exits with code 1.
    void fatal(const std::string& said) {
        code = 1;

        fallen = std::make_shared<talcite::ui::Root>();

        const auto modals = std::make_shared<talcite::ui::Modals>();
        const auto one = std::make_shared<Hooked<talcite::ui::Message>>("Error", said);

        one->role("talcite.error");

        one->keep(one->buttons().add("OK")->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            term.stop();

            return true;
        }));

        one->keep(one->on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
            if (what.key().code() != talcite::ui::Code::escape) return false;

            term.stop();

            return true;
        }));

        fallen->children().add(modals);
        fallen->skin(skins::plain());

        modals->open(one);

        term.show(*fallen);
    }

    // The title of a screen in the list, as in Midnight Commander: "Panels", "Edit: <file>",
    // "View: <file>". Whoever made the screens knows these; the list window gets only the titles.
    [[nodiscard]] std::string titled(const talcite::ui::Root& one) const {
        const Lang& said = Lang::instance();

        if (&one == edit_screen.get())
            return filled(said.get("screens", "edit"), {talcite::fs::to_string(edit_screen->draft()->where())});

        if (&one == view_screen.get())
            return filled(said.get("screens", "view"), {talcite::fs::to_string(view_screen->seen())});

        return said.get("screens", "panels");
    }

    // Alt+` opens the screen list window in the modals of the screen that is visible. The window
    // returns a number, and here it is known what that number means.
    void rostered(talcite::ui::Modals& modals) {
        std::vector<std::string> these;
        std::size_t shown = 0;

        for (std::size_t at = 0; at < screens->many(); ++at) {
            these.push_back(titled((*screens)[at]));

            if (&(*screens)[at] == term.shown()) shown = at;
        }

        const auto made = std::make_shared<Roster>(std::move(these), shown);
        const std::weak_ptr<Roster> weak = made;

        made->keep(made->on<talcite::ui::CloseEvent>([this, weak](talcite::ui::CloseEvent&) {
            const auto kept = weak.lock();

            if (!kept) return false;

            if (const std::optional<std::size_t> which = kept->which(); which.has_value())
                term.show((*screens)[*which]);

            return false;
        }));

        modals.open(made);
    }

    // Alt+}, Alt+{ and Alt+` on every screen that joins the list. A key reaches the root only when
    // nobody below has taken it, just like Tab in the panels. The caller keeps the hook: a screen
    // that comes and goes keeps it itself, the program keeps the one on the panels.
    [[nodiscard]] talcite::ui::Hook switching(talcite::ui::Root& one, talcite::ui::Modals& modals) {
        return one.on<talcite::ui::KeyEvent>([this, &one, &modals](talcite::ui::KeyEvent& what) {
            if (!what.mods().alt || what.mods().ctrl) return false;

            switch (what.key().letter()) {
                case U'}': term.show(screens->next(one)); return true;
                case U'{': term.show(screens->previous(one)); return true;
                case U'`': rostered(modals); return true;
                default: return false;
            }
        });
    }

    // Quitting the program goes through the screens in turn, as in Midnight Commander: the panels
    // ask to quit, and each open screen gets the chance to leave in its own way; the editor asks
    // about unsaved files in its own window. When only the panels are left, the terminal stops.
    //
    // Screens speak through events rather than calling a given function: each `leave()` ends in
    // exactly one of two, `DoneEvent` (it left; the program goes on to the next one) or `StayEvent`
    // (it stays, after "Cancel" in the question or a failed save, and quitting ends). The program
    // subscribes to both when a screen is born and remembers only that it is quitting
    // (`quitting`).
    //
    // The screen being asked comes to the terminal first; otherwise the question would hang where
    // nobody sees it.
    void leaving() {
        if (screens->many() == 1) {
            quitting = false;

            // We wait for the state to be written on exit: after the loop stops the pool might not
            // finish the write, and this is the last moment it is known where the panels stood. A
            // disk problem does not stop the exit: the state is a convenience, not the user's data.
            try {
                kept().get();
            } catch (const std::exception&) {
            }

            // The directory tree too, when it changed since its last write.
            try {
                if (panels) panels->tree_kept().get();
            } catch (const std::exception&) {
            }

            // The shell under the panels is hung up and its startup files go, for the same reason:
            // after the loop the pool might not get to them.
            try {
                panels->parted().get();
            } catch (const std::exception&) {
            }

            term.stop();

            return;
        }

        quitting = true;

        talcite::ui::Root& one = (*screens)[1];

        term.show(one);

        // The second one on the list is never the panels, which stand first from birth, so it is a
        // screen that can leave in its own way.
        if (auto* screen = dynamic_cast<Screen*>(&one)) screen->leave();
    }

    // A screen has left: it comes off the list, and while quitting the program goes on to the next
    // one.
    void gone(talcite::ui::Root& one) {
        term.show(screens->remove(one));

        if (quitting) leaving();
    }

    // Takes a screen into the program: its end (`DoneEvent`: off the list, and the next one while
    // quitting; `StayEvent`: quitting ends) and the screen list keys. Shared by the editor and the
    // viewer. The end handler takes ownership away from the program's field before the screen
    // comes off the list, and a removed screen dies after a turn of the loop (`Screens::remove`).
    template <typename Shown>
    void adopted(std::shared_ptr<Shown>& held) {
        held->keep(held->template on<DoneEvent>([this, &held](DoneEvent&) {
            const std::shared_ptr<Shown> kept = std::move(held);

            gone(*kept);

            return true;
        }));

        held->keep(held->template on<StayEvent>([this](StayEvent&) {
            quitting = false;

            return true;
        }));

        held->keep(switching(*held, *held->modals()));
    }

    // The editor on demand: made on first use with its handlers, then added to the list and shown.
    EditScreen& opened_edit_screen() {
        if (!edit_screen) {
            edit_screen = std::make_shared<EditScreen>(settings, clipboard);

            // The same skin the panels wear; the editor does not read it itself.
            edit_screen->tune(panels->skin());

            adopted(edit_screen);

            // A save changes the file's size and time, and the panels live in another root and do
            // not know about it.
            edit_screen->keep(edit_screen->on<SavedEvent>([this](SavedEvent& saved) {
                panels->revisit(saved.where().parent_path());

                return true;
            }));
        }

        term.show(screens->add(edit_screen));

        return *edit_screen;
    }

    // The viewer on demand, the same way. The image seam goes here, because only the viewer decodes
    // images.
    ViewScreen& opened_view_screen() {
        if (!view_screen) {
            view_screen = std::make_shared<ViewScreen>(images);

            // The viewer reads its keys and the panel keys of its help from the settings.
            view_screen->settings(settings);

            view_screen->tune(panels->skin());

            adopted(view_screen);
        }


        term.show(screens->add(view_screen));

        return *view_screen;
    }

    // The ordinary start: the panels, their handlers and the terminal set up from the settings,
    // which are settled by now.
    void started(talcite::ui::Skin skin) {
        panels = std::make_shared<Panels>(settings, readers, sources, images, clipboard, talcite::desktop());
        screens.emplace(panels);

        Panels& one = *panels;

        // Settings from an older version get their new meanings first (`revised`).
        one.revise();

        // The directory tree is kept beside the state, read now and written as it changes.
        one.tree_at(settings.where().parent_path() / "tree.json");

        // The memory of the libraries is a cache, not a setting: it lives with the program's cache.
        one.recall_at(cache.empty() ? std::filesystem::path{} : cache / "recall");

        // What F5, F6 and Info change outside the libraries is kept for Ctrl+Z, in the state of
        // this computer alone: paths of one computer mean nothing on another.
        one.panel_history_at(state);

        // Colors and glyphs from the settings: the terminal is set from the store, not the other way
        // around.
        term.reconfigure(told(settings));

        // A screen says what happened, not who should act on it. Events travel up the tree, so
        // listening at the root is enough.
        heard.push_back(one.on<QuitEvent>([this](QuitEvent&) {
            leaving();

            return true;
        }));

        // `Setup` is put together again; with `auto`, `Term` detects the terminal by itself once
        // more. The root's skin stays, because `Term` only lays facts about the terminal over it.
        heard.push_back(one.on<SetupEvent>([this](SetupEvent&) {
            term.reconfigure(told(settings));

            return true;
        }));

        // F4 on a file. The same file only returns to the editor screen; `EditScreen::edit` decides.
        heard.push_back(one.on<EditEvent>([this](EditEvent& what) {
            opened_edit_screen().edit(what.where());

            return true;
        }));

        // F3 on a file and the output of a handbook command both go to the viewer.
        heard.push_back(one.on<ViewEvent>([this](ViewEvent& what) {
            opened_view_screen().view(what.where(), what.seen());

            return true;
        }));

        heard.push_back(one.on<OutputEvent>([this](OutputEvent& what) {
            opened_view_screen().show(what.title(), what.what());

            return true;
        }));

        // Options confirmed at the panels also concern the screens on the list.
        heard.push_back(one.on<PreferencesEvent>([this](PreferencesEvent&) {
            if (edit_screen) edit_screen->tune(panels->skin());
            if (view_screen) view_screen->tune(panels->skin());

            return true;
        }));

        // The screen list keys: on the panels from birth, on the other screens when they are born.
        heard.push_back(switching(one, *one.modals()));

        // A handbook command gets the terminal the same way: the screen says "hand it over"
        // (`HandEvent`), and whoever holds `Term` hands it over. The call lasts until the command
        // ends; the loop stands still, as in Midnight Commander.
        heard.push_back(one.on<HandEvent>([this](HandEvent& what) {
            (void)term.execute(what.command());

            return true;
        }));

        // The skin with its variants; its root sets the level from the facts `Term` lays down in
        // `show`.
        one.skin(std::move(skin));

        heard.push_back(one.on<PlacedEvent>([this](PlacedEvent&) {
            remembered();

            return true;
        }));

        opened(one);

        // The shell of the terminal under the panels starts where the active panel starts.
        one.start_shell();

        term.show(one);
    }

    // Where the panels stand at the start. Paths given on the command line come first, left then
    // right; after that the `panel.start` setting: `last` is where they were on exit, with the
    // trail and the active panel; `here` is the current folder, as in Midnight Commander;
    // `computer` is "This computer". The first time with `last` (there is no state yet) the left
    // panel goes home and the right one to "This computer": home is the user's place, and next to
    // it is everything they can go to. Entering goes through `arrive`, so a place that no longer
    // exists leads to the nearest one that does.
    void opened(Panels& one) {
        const std::string start = settings.get<std::string>("panel", "start");

        const auto pathed = [](const std::vector<std::string>& these) {
            std::vector<std::filesystem::path> made;

            for (const std::string& each : these) made.push_back(talcite::fs::restored(each));

            return made;
        };

        one.shares(pathed(session.get<std::vector<std::string>>("panels", "shares")));
        one.libraries(pathed(session.get<std::vector<std::string>>("panels", "libraries")));
        one.went(pathed(session.get<std::vector<std::string>>("panels", "went")));
        one.commands(session.get<std::vector<std::string>>("panels", "commands"));

        std::error_code why;

        const std::filesystem::path here = std::filesystem::current_path(why);
        const bool first = !session.changed("left", "where") && !session.changed("right", "where");

        std::array<std::filesystem::path, 2> wanted{};

        for (std::size_t at = 0; at < 2; ++at) {
            const std::shared_ptr<Panel>& panel = at == 0 ? one.left() : one.right();
            const char* side = at == 0 ? "left" : "right";

            // The order of each panel is its own and comes back whatever folder the panel starts
            // in; a panel the state knows no order of keeps the default the screen gave it.
            if (const std::string order = session.get<std::string>(side, "sort", "order"); !order.empty())
                panel->sort(Sort{worded_order(order), session.get<bool>(side, "sort", "reverse"),
                                 session.get<bool>(side, "sort", "exact"), session.get<bool>(side, "sort", "runnable")});

            if (start == "here") wanted[at] = here;
            else if (start == "last" && first) wanted[at] = at == 0 ? talcite::fs::home() : std::filesystem::path{};
            else if (start == "last") {
                wanted[at] = talcite::fs::restored(session.get<std::string>(side, "where"));

                std::vector<std::filesystem::path> trail = pathed(session.get<std::vector<std::string>>(side, "trail"));

                if (!trail.empty()) panel->trail(std::move(trail));

                // The filter comes back together with the folder: a panel that showed only `*.mkv`
                // on exit must not pretend after the start that the folder holds nothing more, nor
                // that it holds more. What it asks the card comes back with it.
                Filter filter{session.get<std::string>(side, "filter"), session.get<bool>(side, "files"),
                              session.get<bool>(side, "exact")};

                for (const std::string& word : session.get<std::vector<std::string>>(side, "card", "dropped"))
                    if (const std::optional<Mark> mark = worded_mark(word)) filter.dropped.insert(*mark);

                // A bound of zero is none.
                const auto bound = [this, side](const char* what, const char* end) -> std::optional<int> {
                    const int number = session.get<int>(side, "card", what, end);

                    return number > 0 ? std::optional{number} : std::nullopt;
                };

                filter.genres = session.get<std::vector<std::string>>(side, "card", "genres");
                filter.years = Bounds{bound("years", "from"), bound("years", "upto")};
                filter.minutes = Bounds{bound("minutes", "from"), bound("minutes", "upto")};
                filter.rated = session.get<std::string>(side, "card", "rated");

                panel->filter(std::move(filter));
            }
        }

        for (std::size_t at = 0; at < asked.size() && at < 2; ++at)
            wanted[at] = asked[at].is_absolute() ? asked[at] : (here / asked[at]).lexically_normal();

        one.arrive(one.left(), wanted[0]);
        one.arrive(one.right(), wanted[1]);

        if (start == "last" && asked.empty() && session.get<std::string>("panels", "active") == "right")
            one.right()->table()->focus();
    }

    // The state from the panels into the state store and onto the disk. A trail keeps at most the
    // last thirty places. Paths are in their stored form (`fs::stored`), so a name outside UTF-8
    // does not break writing the session.
    [[nodiscard]] talcite::Promise<void> kept() {
        if (panels) {
            const Panels& one = *panels;

            const auto texts = [](const auto& these, std::size_t most) {
                std::vector<std::string> made;

                for (const std::filesystem::path& each : these) made.push_back(talcite::fs::stored(each));

                if (made.size() > most) made.erase(made.begin(), made.end() - static_cast<std::ptrdiff_t>(most));

                return made;
            };

            for (const auto& [panel, side] : {std::pair{one.left(), "left"}, std::pair{one.right(), "right"}}) {
                session.set(side, "where", talcite::fs::stored(panel->location()));
                session.set(side, "trail", texts(panel->trail(), 30));
                session.set(side, "filter", panel->filter().pattern);
                session.set(side, "files", panel->filter().only);
                session.set(side, "exact", panel->filter().exact);

                const Filter& filter = panel->filter();

                std::vector<std::string> dropped;

                for (const Mark mark : filter.dropped) dropped.emplace_back(mark_word(mark));

                session.set(side, "card", "dropped", dropped);
                session.set(side, "card", "genres", filter.genres);
                session.set(side, "card", "years", "from", filter.years.from.value_or(0));
                session.set(side, "card", "years", "upto", filter.years.upto.value_or(0));
                session.set(side, "card", "minutes", "from", filter.minutes.from.value_or(0));
                session.set(side, "card", "minutes", "upto", filter.minutes.upto.value_or(0));
                session.set(side, "card", "rated", filter.rated);
                session.set(side, "sort", "order", std::string{order_word(panel->sort().order)});
                session.set(side, "sort", "reverse", panel->sort().reverse);
                session.set(side, "sort", "exact", panel->sort().exact);
                session.set(side, "sort", "runnable", panel->sort().runnable);
            }

            session.set("panels", "active", std::string{one.active() == one.right() ? "right" : "left"});
            session.set("panels", "went", texts(one.went(), 20));
            session.set("panels", "shares", texts(one.shares(), 8));
            session.set("panels", "libraries", texts(one.libraries(), 16));
            session.set("panels", "commands", one.commands());
        }

        return session.write();
    }

    // Writes the state a second after entering a folder; entries made in the meantime join the same
    // write.
    void remembered() {
        if (due) return;

        due = true;

        noted.emplace(talcite::later(std::chrono::seconds{1})
                          .here()
                          .then([this] {
                              due = false;

                              return kept();
                          })
                          .recover([](const std::exception&) {}));
    }
};

// The program hands out the settings. It gets them from `main`, which makes them like `Term`, and
// passes them down one step: `Settings&` to the panels screen and the repair screen, the ones that
// write, and a const `Settings&` to the editor. Windows get them from the screen that opens them.
// `Lang` and skins do not know the settings: the program reads the language code and the skin
// name here and passes on the value.
Program::Program(talcite::Term& term, Settings& settings, codecs::Readers readers,
                 talcite::Seam<talcite::ImageProvider> images, talcite::Seam<talcite::Clipboard> clipboard,
                 std::vector<talcite::Seam<shelf::Source>> sources, std::vector<std::filesystem::path> asked,
                 std::filesystem::path cache, std::filesystem::path state)
    : kept_(std::make_unique<Held>(term, settings, std::move(readers), std::move(images), std::move(clipboard),
                                   std::move(sources), std::move(asked), std::move(cache), std::move(state))) {
    term.show(kept_->blank);

    kept_->begun();
}

Program::~Program() = default;

// Shows the fatal message screen; the program then exits with code 1.
void Program::fatal(const std::string& said) { kept_->fatal(said); }

// The code the program exits with: 0, or 1 after a fatal message.
int Program::exit_code() const { return kept_->code; }

// Before the settings are settled there are no screens yet; asking for them is the caller's mistake.
Panels& Program::panels() const {
    if (!kept_->panels) throw std::logic_error{"Program: the screens start after the settings are settled"};

    return *kept_->panels;
}

// The list of screens; like `panels`, it exists only once the settings are settled.
const Screens& Program::screens() const {
    if (!kept_->screens) throw std::logic_error{"Program: the screens start after the settings are settled"};

    return *kept_->screens;
}

}
