#include "usermenu.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/child.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/form.hpp"
#include "talcite/fs.hpp"
#include "talcite/list.hpp"
#include "talcite/listitem.hpp"
#include "talcite/random.hpp"
#include "talcite/trouble.hpp"
#include "twa/codecs.hpp"
#include "twa/event.hpp"
#include "twa/lang.hpp"
#include "twa/paths.hpp"
#include "dialogs.hpp"
#include "bars.hpp"
#include "promises.hpp"

#ifdef _WIN32
#include <windows.h>
#endif

// F2: the user menu. The file is read every time: people edit it by hand and should see the change
// without restarting. The window is a list of commands with keys; a letter chooses at once, Enter
// chooses the current one, Esc closes. A command runs only after all its {ask:...} questions are
// answered, and its output goes to the viewer with the command's title, and the exit code at the
// end when it was not zero. After the run the panels in the command's directory are read again;
// that is what `tend` is for. All of this consists of static members of `Panels::UserMenu`, a
// private nested class of the screen: they need its overlays, `tend` and `trigger`, and nobody
// outside the screen is meant to call them.
namespace twa::ui {

namespace {

// The scene is a snapshot, not a handle: pointers to entries belong to the panel's table and die at
// every reading of the directory. It is put together right before use and not held across any
// window; the window holds the handbook and the command's number, and takes the scene anew when the
// person presses Enter.
Scene staged(const Panels& panels) {
    const std::shared_ptr<Panel>& mine = panels.active();
    const std::shared_ptr<Panel>& theirs = mine == panels.right() ? panels.left() : panels.right();

    Scene made;

    made.entry = mine->current();
    made.marked = mine->marked();
    made.where = mine->where();
    made.other = theirs->current();
    made.other_marked = theirs->marked();
    made.other_where = theirs->where();

    return made;
}

// The script goes to a temporary file under a random name and to the system shell: `sh` on POSIX,
// cmd /c on Windows, with @echo off at the top, because without it `cmd` prints every line before
// running it, and with chcp 65001, because the script is in UTF-8 while `cmd` reads the rest of the
// file in the console code page, so without it a path with letters outside ASCII would reach the
// program garbled. The pool writes it, with owner-only rights set before the first byte. The file
// is created only as a new one (`Mode::exclusive`): the name is in the temporary directory, where a
// file or link planted beforehand would take over an ordinary open. The promise yields the path of
// the finished script.
talcite::Promise<std::filesystem::path> scripted(const std::string& body) {
    // The name comes from the system's randomness, not from mt19937 seeded by random_device: on
    // MinGW that can give the same sequence on every run, and two instances of twa would then hit
    // the same name, the second getting a refusal from `Mode::exclusive`.
    std::uint64_t roll = 0;

    for (const std::byte one : talcite::random(8)) roll = (roll << 8) | std::to_integer<std::uint64_t>(one);

#ifdef _WIN32
    const std::filesystem::path where = talcite::fs::temp() / ("twa-" + std::to_string(roll) + ".cmd");
    const std::string whole = "@echo off\r\nchcp 65001 >nul\r\n" + body;
#else
    const std::filesystem::path where = talcite::fs::temp() / ("twa-" + std::to_string(roll) + ".sh");
    const std::string whole = body;
#endif

    const talcite::Bytes bytes = talcite::bytes(whole);

    return talcite::fs::open(where, talcite::fs::Mode::exclusive)
        .then([where](talcite::fs::File file) {
            return talcite::fs::rights(where, std::filesystem::perms::owner_all).then([file] { return file; });
        })
        .then([bytes](talcite::fs::File file) {
            return file.write(0, bytes).then([file](std::size_t) mutable { file.close(); });
        })
        .then([where] { return where; });
}

// After the run the script is removed on the pool; the loop does not wait, and should it fail, the
// file stays in the temporary directory, just as after `Rewrite::drop`.
void cleared(const std::filesystem::path& script) {
    if (!script.empty()) talcite::fs::erase(script).start();
}

// A pause at the end of a terminal script: after another program the screen repaints at once, and
// its output would vanish before a person reads it. MC has the pause_after_run option for this; we
// always pause, for now. The text comes from `Lang`, but goes into the script, so it is quoted for
// the shell and has no {} placeholder.
std::string paused(const std::string& said) {
#ifdef _WIN32
    return "echo.\r\necho " + said + "\r\npause >nul\r\n";
#else
    return "printf '\\n%s' " + twa::quoted(said) + "\nread twa_pause\n";
#endif
}

// The command that runs the script with the system shell in the given directory, with standard
// error merged into the output.
talcite::Command cooked(const std::filesystem::path& script, const std::filesystem::path& where) {
    talcite::Command made;

#ifdef _WIN32
    // `cmd` from the system directory, not by bare name: Windows looks for a program in the current
    // directory first, and in a file manager that is often someone else's directory with its own
    // cmd.exe.
    std::wstring system(MAX_PATH, L'\0');

    const UINT much = GetSystemDirectoryW(system.data(), static_cast<UINT>(system.size()));

    system.resize(much > 0 && much < MAX_PATH ? much : 0);

    made.program = system.empty() ? std::filesystem::path{"cmd"} : std::filesystem::path{system} / "cmd.exe";
    made.arguments = {"/c", talcite::fs::to_string(script)};
#else
    made.program = "sh";
    made.arguments = {talcite::fs::to_string(script)};
#endif

    made.where = where;
    made.merge = true;

    return made;
}

struct Run {
    talcite::Child child;
    talcite::Bytes got;
    talcite::Exit exit;
    std::filesystem::path script;
};

// The output is collected to the end, chunk by chunk, because the viewer's `Feed` is random-access
// and does not accept a stream. An empty chunk is the end of the stream.
talcite::Promise<void> drained(std::shared_ptr<Run> run) {
    return run->child.read(1 << 16).then([run](talcite::Bytes got) -> talcite::Promise<void> {
        if (got.empty()) return talcite::Promise<void>{[](auto done, talcite::Reject) { done(); }};

        run->got.insert(run->got.end(), got.begin(), got.end());

        return drained(run);
    });
}

// The {ask:...} questions are collected before substitution, because a window does not stop the
// program: the answer comes when the window closes, and `expanded` wants it right away. Each
// question is asked once, even if it appears on several lines; cancelling any of them cancels the
// whole command. A trial run with blank answers checks the remaining macros before anybody starts
// answering.
std::vector<std::string> prompted(const Handbook::Command& one, const Scene& scene) {
    std::vector<std::string> made;

    for (const std::string& line : one.run)
        for (const std::string& prompt : questions(line))
            if (std::find(made.begin(), made.end(), prompt) == made.end()) made.push_back(prompt);

    Answers blank;

    for (const std::string& prompt : made) blank[prompt] = {};

    for (const std::string& line : one.run) (void)expanded(line, scene, blank);

    return made;
}

}

// The pool reads the handbook, including whether it lies with the user or beside the program
// (`paths::fetched`); the menu appears after a turn of the loop. A file that is missing or cannot
// be read gives the same message as a broken one, with the cause below.
void Panels::UserMenu::open(Panels& panels) {
    const std::filesystem::path where = Handbook::where();

    panels.tend(paths::fetched(where.filename())
                    .then([](std::optional<talcite::Bytes> got) {
                        if (!got) throw talcite::Trouble{"The file does not exist."};

                        return std::move(*got);
                    })
                    .here()
                    .then([&panels, where](talcite::Bytes bytes) { offered(panels, where, bytes); })
                    .fail([&panels, where](const std::exception& why) {
                        if (cancelled(why)) return;

                        failed(*panels.modals_,
                               filled(Lang::instance().get("error", "handbook"), {talcite::fs::to_string(where)}) + "\n" +
                                   why.what());
                    }),
                {});
}

// The menu from the handbook that was read: the commands that fit the scene, on the preferred one.
void Panels::UserMenu::offered(Panels& panels, const std::filesystem::path& where, const talcite::Bytes& bytes) {
    const Lang& said = Lang::instance();

    std::shared_ptr<Handbook> book;
    std::vector<const Handbook::Command*> these;
    const Handbook::Command* first = nullptr;

    try {
        book = std::make_shared<Handbook>(codecs::json().decoded(bytes));

        const Scene now = staged(panels);

        these = book->shown(now);
        first = book->preferred(now);
    } catch (const std::exception& why) {
        failed(*panels.modals_, filled(said.get("error", "handbook"), {talcite::fs::to_string(where)}) + "\n" +
                                   why.what());

        return;
    }

    if (these.empty()) {
        noted(*panels.modals_, said.get("handbook", "title"), said.get("handbook", "none"), nullptr);

        return;
    }

    // A form without buttons: the list itself is the answer. Enter chooses, Esc closes, a letter
    // chooses at once.
    const auto made = std::make_shared<talcite::ui::Form>(said.get("handbook", "title"));
    const auto list = std::make_shared<talcite::ui::List>(
        talcite::ui::plenty, static_cast<int>(std::min(these.size(), std::size_t{16})));

    const std::weak_ptr<talcite::ui::Form> weak = made;

    const auto running = [&panels, weak, book](const Handbook::Command* one) {
        if (const auto kept = weak.lock()) kept->close();

        run(panels, book, *one);
    };

    for (const Handbook::Command* one : these) {
        const std::string head = one->key.empty() ? std::string{" "} : one->key;
        const auto item = std::make_shared<talcite::ui::ListItem>(head + "  " + one->text);

        (void)item->on<talcite::ui::PickEvent>([running, one](talcite::ui::PickEvent&) {
            running(one);

            return true;
        });

        list->children().add(item);

        if (one == first) list->current(*item);
    }

    made->body()->children().add(list);

    escapable(*made);

    (void)made->on<talcite::ui::KeyEvent>([running, these](talcite::ui::KeyEvent& what) {
        if (what.mods().ctrl || what.mods().alt) return false;

        const char32_t letter = what.key().letter();

        if (letter == 0) return false;

        for (const Handbook::Command* one : these) {
            std::size_t at = 0;

            if (!one->key.empty() && talcite::utf8::decode(one->key, at) == letter) {
                running(one);

                return true;
            }
        }

        return false;
    });

    panels.modals_->open(made);

    list->focus();
}

// Runs a command: questions, substitution, script, process, viewer. The scene is put together
// twice, for the questions and for the substitution, because windows stand between them, and during
// the windows the panel may be read again.
void Panels::UserMenu::run(Panels& panels, std::shared_ptr<const Handbook> book, const Handbook::Command& one) {
    std::vector<std::string> prompts;

    try {
        prompts = prompted(one, staged(panels));
    } catch (const std::exception& why) {
        failed(*panels.modals_, why.what());

        return;
    }

    asked(panels, std::move(book), one, std::move(prompts), {});
}

// One question at a time: a window with the first of those left, and after it closes with an
// answer, the next one; with no questions left, the run. Cancel, Esc or an empty text end
// everything: a command without answers does not start. The handbook holds the window's handle,
// because `one` points inside it, and the question windows outlive the caller. Each step is a named
// function calling itself, so there is no self-referencing callback to make a cycle.
void Panels::UserMenu::asked(Panels& panels, std::shared_ptr<const Handbook> book, const Handbook::Command& one,
                             std::vector<std::string> left, Answers answers) {
    if (left.empty()) {
        ran(panels, one, answers);

        return;
    }

    const auto window = std::make_shared<Prompt>(Lang::instance().get("handbook", "ask"), left.front(), "");
    const std::weak_ptr<Prompt> weak = window;

    (void)window->on<talcite::ui::CloseEvent>(
        [&panels, book, &one, left, answers, weak](talcite::ui::CloseEvent&) mutable {
            const auto told = weak.lock();

            if (!told || !told->changed()) return false;

            answers[left.front()] = told->value();
            left.erase(left.begin());

            asked(panels, book, one, std::move(left), std::move(answers));

            return false;
        });

    panels.modals_->open(window);
}

// Substitution and the run, in the terminal or into the viewer.
void Panels::UserMenu::ran(Panels& panels, const Handbook::Command& one, const Answers& answers) {
    const Lang& said = Lang::instance();

    const Scene now = staged(panels);

    std::string body;

    for (const std::string& line : one.run) {
        try {
            body += expanded(line, now, answers);
        } catch (const std::exception& why) {
            failed(*panels.modals_, why.what());

            return;
        }

        body += '\n';
    }

    // Terminal or viewer. By default the program gets the terminal, as in MC; `view` sends the
    // output to the viewer. Whoever has the terminal hands it over: the screen raises `HandEvent`,
    // and `Program` listens to it (`Term::execute`). The event runs at once, so a terminal run
    // happens here and now (`trigger` returns when the program ends), and right after it we read
    // the panels standing in the command's directory, with no promises and no `tend`. If nobody
    // took the event, there is no terminal.
    if (!one.view) {
        // The pool writes the script; the terminal is handed over only once it is on the disk. The
        // run in the terminal itself holds the loop until the other program ends; that is not
        // waiting for the disk but handing over the terminal, as in MC.
        const std::filesystem::path where = now.where;

        panels.tend(scripted(body + paused(said.get("handbook", "pause")))
                        .here()
                        .then([&panels, where](std::filesystem::path script) {
                            HandEvent handed{cooked(script, where)};

                            bool taken = false;

                            try {
                                taken = panels.trigger(handed);
                            } catch (const std::exception& why) {
                                cleared(script);

                                failed(*panels.modals_, why.what());

                                return;
                            }

                            cleared(script);

                            if (!taken) {
                                failed(*panels.modals_, "The screen has no terminal to hand the command to.");

                                return;
                            }

                            panels.revisit(where);
                        })
                        .fail([&panels](const std::exception& why) {
                            if (cancelled(why)) return;

                            failed(*panels.modals_, why.what());
                        }),
                    {});

        return;
    }

    const auto run = std::make_shared<Run>();

    const std::string title = one.text;
    const std::filesystem::path where = now.where;

    talcite::Promise<void> what =
        scripted(body)
            .then([run, where](std::filesystem::path script) {
                run->script = std::move(script);

                return talcite::Child::start(cooked(run->script, where));
            })
            .then([run](talcite::Child child) {
                run->child = child;

                return drained(run);
            })
            .then([run] { return run->child.wait(); })
            .then([run](talcite::Exit exit) { run->exit = exit; });

    panels.tend(what.here()
            .then([&panels, run, title] {
                cleared(run->script);

                if (run->exit.code != 0) {
                    const std::string tail =
                        "\n" + filled(Lang::instance().get("handbook", "code"), {std::to_string(run->exit.code)}) + "\n";

                    const talcite::Bytes told = talcite::bytes(tail);

                    run->got.insert(run->got.end(), told.begin(), told.end());
                }

                OutputEvent shown{title, std::move(run->got)};

                (void)panels.trigger(shown);
            })
            .fail([&panels, run](const std::exception& why) {
                cleared(run->script);

                if (cancelled(why)) return;

                failed(*panels.modals_, why.what());
            }),
         where);
}

}
