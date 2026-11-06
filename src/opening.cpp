#include "twa/panels.hpp"

#include <algorithm>
#include <exception>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "talcite/archive.hpp"
#include "talcite/desktop.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/message.hpp"
#include "talcite/pool.hpp"
#include "talcite/promise.hpp"
#include "twa/lang.hpp"
#include "twa/openwithdialog.hpp"
#include "twa/programs.hpp"
#include "dialogs.hpp"
#include "menus.hpp"
#include "messages.hpp"
#include "prompts.hpp"
#include "shells.hpp"
#include "subshell.hpp"

// Opening from a panel (Enter, a double click, File > Open, File > Open with...). A folder, `..`
// and a place of This computer are entered as before (`Panel::pick`); a file goes to the desktop of
// the system (`talcite::Desktop`), as the file manager of the system would open it, with one
// difference the user chose: a console program and a script run in twa's terminal, in the panel's
// folder, as if typed on the command line (`Subshell::launch`), while a program with windows starts
// as from the system's file manager.
//
// The order for a file: a console program or a script goes to the terminal, asking first when
// Windows marked the file as downloaded from the internet, since nothing else would ask; any other
// file goes to the program the person chose for its kind ("Always open… with this program",
// `programs`), and without one to the system's default program. A chosen program that is gone opens
// "Open with..." with a sentence saying so, rather than anything else in its place. A type without
// a default program opens "Open with..." at once, with a sentence saying why, instead of an error.
// Without a graphical session (over ssh) a window has nowhere to appear, and the screen offers
// twa's own viewer and editor instead. A default program that works in a terminal (a desktop entry
// with Terminal=true on Linux) runs in twa's terminal too. On macOS an application bundle is a
// folder, but Enter starts it, as in Finder.
namespace twa::ui {

namespace {

// Whether the folder is an application bundle that opens rather than being entered: macOS only.
bool bundled(const std::filesystem::path& where) {
#ifdef __APPLE__
    return where.extension() == ".app";
#else
    (void)where;

    return false;
#endif
}

// Whether the system has a window of its own for choosing a program (`Desktop::chosen`): Windows.
#ifdef _WIN32
constexpr bool chooses = true;
#else
constexpr bool chooses = false;
#endif

// The sentence of an error to open the file, with the reason.
std::string unopened(const std::filesystem::path& file, const std::exception& why) {
    return filled(Lang::instance().get("opening", "failed"), {talcite::fs::to_string(file.filename()), why.what()});
}

}

// Open on the active panel's entry: a place, a folder and `..` are entered, a file is opened. An
// archive's file is entered as a folder, also one inside an archive; any other file inside an
// archive is taken out first (`fetch`).
void Panels::open_entry() {
    if (active_->computer()) {
        active_->pick();

        return;
    }

    const talcite::fs::Entry* held = active_->current();

    if (held == nullptr) return;

    const bool folder = held->kind == talcite::fs::Kind::folder || held->reach == talcite::fs::Kind::folder;

    if (folder && (active_->upward() || !bundled(held->where))) {
        active_->pick();

        return;
    }

    // An archive inside an archive is entered too, as a level below (`descend_archive`).
    if (const talcite::archive::Member* member = active_->member(held->where); member != nullptr && talcite::archive::format_of(held->where)) {
        if (member->refusal == talcite::archive::Refusal::none) {
            visit(active_, held->where);

            return;
        }
    }

    if (active_->inside() != nullptr) {
        fetch(active_, held->where, Fetch::open);

        return;
    }

    if (held->reach == talcite::fs::Kind::file && talcite::archive::format_of(held->where)) {
        open_archive(active_, held->where, {});

        return;
    }

    open_file(held->where);
}

// Open with... on the active panel's entry, any but `..`; This computer has no files. A file inside
// an archive is taken out first (`fetch`), and a folder there is no file to open.
void Panels::open_entry_with() {
    if (active_->computer()) return;

    const talcite::fs::Entry* held = active_->current();

    if (held == nullptr || active_->upward()) return;

    if (active_->inside() != nullptr) {
        fetch(active_, held->where, Fetch::open_with);

        return;
    }

    open_file_with(held->where, {});
}

// Opens the file as the head of this file says: a console program or a script in the terminal,
// anything else in the program chosen for its kind, or in the system's default program.
void Panels::open_file(std::filesystem::path file) {
    if (!desktop_.bound()) return;

    tend(desktop_.provider()
             .runnable(file)
             .here()
             .then([this, file](talcite::Runnable how) -> talcite::Promise<void> {
                 if (how == talcite::Runnable::console || how == talcite::Runnable::script) {
                     run_file(file);

                     return talcite::ready();
                 }

                 if (std::optional<Program> chosen = program_for(settings_, file)) {
                     open_chosen(file, std::move(*chosen));

                     return talcite::ready();
                 }

                 return desktop_.provider().open(file).here().then([this, file](talcite::Started started) { opened(file, started, std::nullopt); });
             })
             .recover([this, file](const std::exception& why) { failed(*modals_, unopened(file, why)); }),
         {});
}

// Opens the file with the program chosen for its kind: one the system lists, found again among the
// programs the system gives the file now (by its `id`), or one the person named, found as a path
// or in PATH. One that is gone opens "Open with..." with the sentence why, its tick of always
// opening so already on, as the person had chosen it.
void Panels::open_chosen(std::filesystem::path file, Program chosen) {
    const std::string extension = extension_of(file);
    const std::string named = chosen.id.empty() ? chosen.program : chosen.name;
    const std::string missing = filled(Lang::instance().get("openwith", "missing"), {extension, named});

    if (!chosen.id.empty()) {
        tend(desktop_.provider()
                 .applications(file)
                 .here()
                 .then([this, file, chosen, missing](std::vector<talcite::Application> listed) -> talcite::Promise<void> {
                     const auto found = std::find_if(listed.begin(), listed.end(), [&chosen](const talcite::Application& one) { return one.id == chosen.id; });

                     if (found == listed.end()) {
                         open_file_with(file, missing, true);

                         return talcite::ready();
                     }

                     const talcite::Application with = *found;

                     return desktop_.provider().open_with(file, with).here().then([this, file, with](talcite::Started how) { opened(file, how, with); });
                 })
                 .recover([this, file](const std::exception& why) { failed(*modals_, unopened(file, why)); }),
             {});

        return;
    }

    const std::filesystem::path given = talcite::fs::from_string(chosen.program);

    // A path is asked about as a path (relative to the file's folder), a name in PATH.
    talcite::Promise<bool> standing =
        given.has_parent_path()
            ? talcite::fs::kind(given.is_absolute() ? given : file.parent_path() / given).then([](talcite::fs::Kind kind) { return kind != talcite::fs::Kind::none; })
            : talcite::run(talcite::io(), [name = talcite::fs::to_string(given)] { return !searched(name).empty(); });

    tend(std::move(standing)
             .here()
             .then([this, file, chosen, missing](bool there) {
                 if (there) run_by(file, chosen.program);
                 else open_file_with(file, missing, true);
             })
             .recover([this, file](const std::exception& why) { failed(*modals_, unopened(file, why)); }),
         {});
}

// Keeps the program of the answer for the file's kind, when the person ticked always opening so:
// a program the system lists by its id and name, one the person named by its text. The system's
// own choice is no program to keep. The settings are saved at once.
void Panels::kept_program(const std::filesystem::path& file, const OpenWithDialog::Answer& answer) {
    if (!answer.always || answer.system) return;

    Program one{extension_of(file)};

    if (answer.application) {
        one.id = answer.application->id;
        one.name = answer.application->name;
    } else {
        one.program = answer.program;
    }

    if (one.extension.empty() || (one.id.empty() && one.program.empty())) return;

    remember_program(settings_, std::move(one));
    Menus::stored(*this);
}

// Browse... in a window choosing a program: the program is chosen in a tree (`browsing_program`)
// and goes into the window's field.
void Panels::browsed_with(const std::shared_ptr<OpenWithDialog>& window) {
    const std::weak_ptr<OpenWithDialog> weak = window;

    window->keep(window->on<BrowseEvent>([this, weak](BrowseEvent& what) {
        tend(browsing_program(what.typed())
                 .here()
                 .then([weak](std::optional<std::string> got) {
                     if (const auto one = weak.lock()) one->browsed(got);
                 })
                 .recover([](const std::exception&) {}),
             {});

        return true;
    }));
}

// Opens "Open with..." for the file once the system has listed its programs. `note` says why the
// window came by itself; empty when the user asked for it. `always` ticks always opening this kind
// so at first. The answer goes to the program chosen, to the program named (a path, or a name
// looked up in PATH), or to the system's own choice, and the program is kept for the kind when the
// person ticked it (`kept_program`).
void Panels::open_file_with(std::filesystem::path file, std::string note, bool always) {
    if (!desktop_.bound()) return;

    tend(desktop_.provider()
             .applications(file)
             .here()
             .then([this, file, note, always](std::vector<talcite::Application> listed) {
                 const auto window = std::make_shared<OpenWithDialog>(file, std::move(listed), note, chooses, always);
                 const std::weak_ptr<OpenWithDialog> weak = window;

                 window->keep(window->on<talcite::ui::CloseEvent>([this, weak, file](talcite::ui::CloseEvent&) {
                     const auto kept = weak.lock();

                     if (!kept) return false;

                     const std::optional<OpenWithDialog::Answer> answer = kept->answer();

                     if (!answer.has_value()) return false;

                     kept_program(file, *answer);

                     if (answer->application.has_value()) {
                         const talcite::Application with = *answer->application;

                         tend(desktop_.provider()
                                  .open_with(file, with)
                                  .here()
                                  .then([this, file, with](talcite::Started how) { opened(file, how, with); })
                                  .recover([this, file](const std::exception& why) { failed(*modals_, unopened(file, why)); }),
                              {});
                     } else if (answer->system) {
                         tend(desktop_.provider()
                                  .chosen(file)
                                  .here()
                                  .then([this, file](talcite::Started how) { opened(file, how, std::nullopt); })
                                  .recover([this, file](const std::exception& why) {
                                      if (dynamic_cast<const talcite::Cancelled*>(&why) == nullptr) failed(*modals_, unopened(file, why));
                                  }),
                              {});
                     } else {
                         run_by(file, answer->program);
                     }

                     return false;
                 }));

                 browsed_with(window);

                 modals_->open(window);
                 window->begin();
             })
             .recover([this, file](const std::exception& why) { failed(*modals_, unopened(file, why)); }),
         {});
}

// Opens the file with a program the user named in "Open with...": a path (relative to the file's
// folder) or a name found in PATH, looked up on the pool. A console program or a script runs in the
// terminal with the file, anything else is let loose by the system (`Desktop::open_by`).
void Panels::run_by(std::filesystem::path file, std::string named) {
    const std::filesystem::path given = talcite::fs::from_string(named);

    tend(talcite::run(talcite::io(),
                      [given, folder = file.parent_path()] {
                          if (given.has_parent_path()) return (given.is_absolute() ? given : folder / given).lexically_normal();

                          const std::filesystem::path found = searched(talcite::fs::to_string(given));

                          return found.empty() ? given : found;
                      })
             .here()
             .then([this, file](std::filesystem::path program) {
                 return desktop_.provider().runnable(program).here().then([this, file, program](talcite::Runnable how) -> talcite::Promise<void> {
                     if (how == talcite::Runnable::console || how == talcite::Runnable::script) {
                         run_program(talcite::Command{program, {talcite::fs::to_string(file)}, file.parent_path(), {}, true, false});

                         return talcite::ready();
                     }

                     return desktop_.provider().open_by(file, program).here().then([this, file](talcite::Started started) {
                         opened(file, started, std::nullopt);
                     });
                 });
             })
             .recover([this, file](const std::exception& why) { failed(*modals_, unopened(file, why)); }),
         {});
}

// What the desktop answered for the file opened with `with` (none: the default program). A type
// without a program opens "Open with..."; without a session the screen offers its viewer and
// editor; a program that works in a terminal runs in twa's (the default one is the first the
// system lists, marked `preferred`).
void Panels::opened(std::filesystem::path file, talcite::Started how, std::optional<talcite::Application> with) {
    const Lang& said = Lang::instance();

    switch (how) {
        case talcite::Started::opened: return;
        case talcite::Started::unassociated: {
            const std::string extension = talcite::fs::to_string(file.extension());

            open_file_with(file, extension.size() > 1 ? filled(said.get("openwith", "unknown"), {extension.substr(1)}) : said.get("openwith", "unknown_plain"));

            return;
        }
        case talcite::Started::sessionless: unwindowed(file); return;
        case talcite::Started::terminal: break;
    }

    talcite::Promise<std::optional<talcite::Application>> program =
        with.has_value() ? talcite::ready(std::optional<talcite::Application>{with})
                         : desktop_.provider().applications(file).here().then([](std::vector<talcite::Application> listed) {
                               for (const talcite::Application& one : listed)
                                   if (one.preferred) return std::optional<talcite::Application>{one};

                               return std::optional<talcite::Application>{};
                           });

    tend(std::move(program)
             .then([this, file](std::optional<talcite::Application> chosen) -> talcite::Promise<std::optional<talcite::Command>> {
                 if (!chosen.has_value()) return talcite::ready(std::optional<talcite::Command>{});

                 return desktop_.provider().command(file, *chosen).here();
             })
             .then([this, file](std::optional<talcite::Command> made) {
                 if (!made.has_value()) throw std::runtime_error{"The program gives no command line for a terminal."};

                 run_program(std::move(*made));
             })
             .recover([this, file](const std::exception& why) { failed(*modals_, unopened(file, why)); }),
         {});
}

// A console program or a script opened from a panel: in the terminal at once, unless Windows marked
// it as downloaded from the internet (`Desktop::origin`); then only after the user agrees, as the
// system would have asked before starting it from its own file manager.
void Panels::run_file(std::filesystem::path file) {
    talcite::Command made{file, {}, file.parent_path(), {}, true, false};

    tend(desktop_.provider()
             .origin(file)
             .here()
             .then([this, file, made](talcite::Origin from) {
                 if (from == talcite::Origin::here) {
                     run_program(made);

                     return;
                 }

                 const Lang& said = Lang::instance();
                 const auto asking = confirmed(*modals_, said.get("opening", "asked"),
                                               filled(said.get("opening", "internet"), {talcite::fs::to_string(file.filename())}), "opening", "run");
                 const std::weak_ptr<Confirm> weak = asking;

                 asking->keep(asking->on<talcite::ui::CloseEvent>([this, weak, made](talcite::ui::CloseEvent&) {
                     const auto kept = weak.lock();

                     if (kept && kept->agreed()) run_program(made);

                     return false;
                 }));
             })
             .recover([this, file](const std::exception& why) { failed(*modals_, unopened(file, why)); }),
         {});
}

// A program for the terminal, typed into the shell as one line (`invoked`); a name with a line
// break cannot be typed and is refused.
void Panels::run_program(talcite::Command what) {
    if (!invokable(what)) {
        failed(*modals_, filled(Lang::instance().get("opening", "unspoken"), {talcite::fs::to_string(what.program.filename())}));

        return;
    }

    subshell_->launch(std::move(what));
}

// Without a graphical session the file cannot open in a window, so the screen offers what it can
// do itself: View and Edit (twa's viewer and editor), or Close.
void Panels::unwindowed(std::filesystem::path file) {
    const Lang& said = Lang::instance();

    const auto one = std::make_shared<Hooked<talcite::ui::Message>>(said.get("opening", "title"),
                                                                    filled(said.get("opening", "sessionless"), {talcite::fs::to_string(file.filename())}), unboxed);
    const std::weak_ptr<talcite::ui::Message> weak = one;

    const auto looking = buttoned_as(*one, "opening", "view");
    const auto changing = buttoned_as(*one, "opening", "edit");
    const auto shut = buttoned_as(*one, "opening", "close");

    looking->primary(true);

    one->keep(looking->on<talcite::ui::PickEvent>([this, weak, file](talcite::ui::PickEvent&) {
        if (const auto kept = weak.lock()) kept->close();

        view(file);

        return true;
    }));
    one->keep(changing->on<talcite::ui::PickEvent>([this, weak, file](talcite::ui::PickEvent&) {
        if (const auto kept = weak.lock()) kept->close();

        edit(file);

        return true;
    }));

    one->closes(*shut);
    one->keep(escapable(*one));

    modals_->open(one);
}

}
