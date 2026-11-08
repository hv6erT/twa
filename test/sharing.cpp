#include "twa/places.hpp"

#include <memory>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <system_error>

#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "talcite/share.hpp"
#include "talcite/span.hpp"
#include "twa/panel.hpp"
#include "twa/panels.hpp"
#include "twa/settings.hpp"
#include "twa/sharelogin.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// Network shares: the refusal sentences and, on POSIX, the whole path through Ctrl+G with a fake
// gio on PATH and a substituted XDG_RUNTIME_DIR. The fake accepts only one user and password,
// mounting creates the directory GVfs would create, and every call appends its arguments to a
// file, so that the trials can check that the password never travels in the arguments.
namespace {

namespace stdfs = std::filesystem;

// Sets an environment variable for the lifetime of the object and restores it afterwards.
class Planted {
public:
    // Remembers the variable's current value and sets the new one.
    Planted(const char* name, const std::string& value) : name_(name) {
        if (const char* was = std::getenv(name)) was_ = was;

        put(value);
    }

    Planted(const Planted&) = delete;
    Planted& operator=(const Planted&) = delete;

    // Puts back the value the variable had; an unset variable stays unset.
    ~Planted() { put(was_.value_or(std::string{})); }

private:
    // Sets the variable; an empty value unsets it outside Windows.
    void put(const std::string& value) const {
#ifdef _WIN32
        (void)::_putenv_s(name_, value.c_str());
#else
        if (value.empty()) ::unsetenv(name_);
        else ::setenv(name_, value.c_str(), 1);
#endif
    }

    const char* name_;
    std::optional<std::string> was_;
};

// Waits until the panel shows the given directory, with entries, away from "This computer".
bool stood(talcite::Loop& loop, const twa::ui::Panel& one, const stdfs::path& where) {
    return awaited(loop, [&one, &where] { return !one.computer() && one.where() == where && !one.entries().empty() && !one.shelving(); });
}

// Waits until the text appears anywhere on the screen.
bool showing(talcite::Loop& loop, twa::ui::Panels& one, std::string_view said) {
    return awaited(loop, [&one, said] { return anywhere(one.render({{0, 0}, {120, 34}}), said); });
}

// Ctrl+G with the given address typed over the current one, then Enter.
void went(twa::ui::Panels& one, std::string_view address) {
    (void)pressed(one, U'g', talcite::ui::Mods{.ctrl = true});

    const std::string given = one.left()->where().empty() ? std::string{} : talcite::fs::to_string(one.left()->where());

    for (std::size_t at = 0; at < given.size() + 2; ++at) (void)pressed(one, talcite::ui::Code::backspace);

    typed(one, address);

    (void)pressed(one, talcite::ui::Code::enter);
}

}

namespace {

// The login dialog on its own, in the modal layer over the root, as in the program.
struct Alone : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    std::shared_ptr<twa::ui::ShareLogin> window;

    // Opens the login dialog for a fixed share address with the given user, the remember option
    // and the trouble from the previous attempt.
    Alone(const std::string& user, bool rememberable, const std::string& trouble)
        : window(std::make_shared<twa::ui::ShareLogin>("\\\\NAS\\filmy", user, rememberable, trouble)) {
        children().add(modals);
        (void)render({{0, 0}, {80, 24}});
        modals->open(window);
        (void)render({{0, 0}, {80, 24}});
    }

    // The screen as it looks now.
    [[nodiscard]] talcite::Snapshot seen() { return render({{0, 0}, {80, 24}}); }
};

}

// The login dialog: the address, the fields, the password masked, "Remember in the system" only
// where the system keeps credentials, and the refusal from the previous attempt above the fields.
// OK gives the login once; Esc gives nothing.
TRIAL("Share: the login dialog gives the login once, the password masked") {
    {
        Alone stage{{}, true, {}};

        OUGHT(anywhere(stage.seen(), "\\\\NAS\\filmy asks for a login."));
        OUGHT(anywhere(stage.seen(), "Remember in the system"));
        OUGHT(!anywhere(stage.seen(), "did not accept"));

        typed(stage, "guest");
        (void)pressed(stage, talcite::ui::Code::tab);
        typed(stage, "tajne");

        OUGHT(!anywhere(stage.seen(), "tajne"));

        // The "Remember in the system" box: Tab to it and Space, then Tab to OK.
        (void)pressed(stage, talcite::ui::Code::tab);
        (void)pressed(stage, U' ');
        (void)pressed(stage, talcite::ui::Code::tab);
        (void)pressed(stage, talcite::ui::Code::enter);

        std::optional<twa::ui::Login> got = stage.window->taken();

        OUGHT(got.has_value());

        if (got) {
            SAME(got->user, std::string{"guest"});
            SAME(got->password, std::string{"tajne"});
            OUGHT(got->remember);
        }

        OUGHT(!stage.window->taken().has_value());
    }

    {
        Alone stage{"guest", false, "\\\\NAS\\filmy did not accept this user or password."};

        OUGHT(anywhere(stage.seen(), "did not accept this user or password."));
        OUGHT(!anywhere(stage.seen(), "Remember in the system"));
        OUGHT(anywhere(stage.seen(), "guest"));

        (void)pressed(stage, talcite::ui::Code::tab);
        typed(stage, "x");
        (void)pressed(stage, talcite::ui::Code::enter);

        std::optional<twa::ui::Login> got = stage.window->taken();

        OUGHT(got.has_value());

        if (got) {
            SAME(got->user, std::string{"guest"});
            OUGHT(!got->remember);
        }
    }

    {
        Alone stage{{}, true, {}};

        typed(stage, "guest");
        (void)pressed(stage, talcite::ui::Code::escape);

        OUGHT(!stage.window->taken().has_value());
    }
}

TRIAL("Share: refusals in plain words, with the address without the rest of the path") {
    const talcite::fs::Share one{"NAS", "filmy", "HD", ""};
    const std::string address = talcite::fs::written(talcite::fs::Share{"NAS", "filmy", "", ""});
    const std::string server = talcite::fs::written(talcite::fs::Share{"NAS", "", "", ""});

    SAME(twa::refusal(talcite::fs::Refused::login, one, {}), address + " did not accept this user or password.");
    SAME(twa::refusal(talcite::fs::Refused::missing, one, {}), address + " — no such share.");
    OUGHT(twa::refusal(talcite::fs::Refused::network, one, {}).starts_with("Cannot reach " + address + ":"));
    OUGHT(twa::refusal(talcite::fs::Refused::unsupported, one, {}).starts_with("This system cannot enter " + address + " "));
    SAME(twa::refusal(talcite::fs::Refused::other, one, "Bad thing."), "Cannot enter " + address + ": Bad thing.");

    // A credentials conflict speaks of the server: one account holds for the whole server.
    const std::string conflict = twa::refusal(talcite::fs::Refused::conflict, one, {});

    OUGHT(conflict.starts_with("Windows is already connected to " + server + " as another user"));
    OUGHT(conflict.find("filmy") == std::string::npos);
}

#ifndef _WIN32

namespace {

// A fake gio in a directory at the front of PATH, and the GVfs directory in a substituted
// XDG_RUNTIME_DIR.
struct Fake {
    stdfs::path base;
    stdfs::path runtime;

    std::optional<Planted> path;
    std::optional<Planted> xdg;

    // Writes the fake gio script into a fresh directory and points PATH and XDG_RUNTIME_DIR at it.
    explicit Fake(std::string_view name) : base(nooked(name)), runtime(base / "run") {
        stdfs::create_directories(base / "bin");
        stdfs::create_directories(runtime / "gvfs");

        {
            std::ofstream script{base / "bin" / "gio"};

            script << "#!/bin/sh\n"
                      "echo \"$@\" >> \"$XDG_RUNTIME_DIR/args\"\n"
                      "case \"$1\" in\n"
                      "mount)\n"
                      "  case \"$2\" in\n"
                      "  */wolny/) sleep 1; exit 0;;\n"
                      "  */filmy/) ;;\n"
                      "  smb://zamkniety/)\n"
                      "    read user; read domain; read pass\n"
                      "    if [ \"$user\" = guest ] && [ \"$pass\" = tajne ]; then touch \"$XDG_RUNTIME_DIR/wpuszczony\"; exit 0; fi\n"
                      "    echo \"gio: $2: Password dialog cancelled\" >&2; exit 2;;\n"
                      "  *) exit 0;;\n"
                      "  esac\n"
                      "  read user; read domain; read pass\n"
                      "  if [ \"$user\" = guest ] && [ \"$pass\" = tajne ]; then\n"
                      "    mkdir -p \"$XDG_RUNTIME_DIR/gvfs/smb-share:server=nas,share=filmy/HD\"\n"
                      "    echo x > \"$XDG_RUNTIME_DIR/gvfs/smb-share:server=nas,share=filmy/HD/film.mkv\"\n"
                      "    echo \"$domain\" > \"$XDG_RUNTIME_DIR/domain\"\n"
                      "    exit 0\n"
                      "  fi\n"
                      "  echo \"gio: $2: Password dialog cancelled\" >&2; exit 2;;\n"
                      "list)\n"
                      "  case \"$2\" in\n"
                      "  smb://pusty/) printf 'IPC$\\n'; exit 0;;\n"
                      "  smb://zamkniety/) [ -f \"$XDG_RUNTIME_DIR/wpuszczony\" ] || { echo \"gio: $2: Permission denied\" >&2; exit 2; };;\n"
                      "  esac\n"
                      "  printf 'filmy\\nmuzyka/\\nIPC$\\n'; exit 0;;\n"
                      "esac\n"
                      "exit 1\n";
        }

        stdfs::permissions(base / "bin" / "gio", stdfs::perms::owner_all);

        const char* was = std::getenv("PATH");

        path.emplace("PATH", talcite::fs::to_string(base / "bin") + ":" + (was != nullptr ? was : "/usr/bin:/bin"));
        xdg.emplace("XDG_RUNTIME_DIR", talcite::fs::to_string(runtime));
    }

    // Where GVfs would mount the share "filmy" of the server "nas".
    [[nodiscard]] stdfs::path mounted() const { return runtime / "gvfs" / "smb-share:server=nas,share=filmy"; }

    // Every argument list the fake gio was called with, one call per line.
    [[nodiscard]] std::string called() const {
        std::ifstream input{runtime / "args"};

        return std::string{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
    }
};

}

TRIAL("Share: a mounted share is entered directly, and the address goes into history") {
    talcite::Loop loop;

    const Fake fake{"twa-udzial-wprost"};

    stdfs::create_directories(fake.mounted() / "HD");
    std::ofstream{fake.mounted() / "HD" / "film.mkv"} << "x";

    twa::Settings settings;
    twa::ui::Panels one{settings};

    went(one, "smb://NAS/filmy/HD");

    OUGHT(stood(loop, *one.left(), fake.mounted() / "HD"));

    SAME(one.went().size(), std::size_t{1});

    if (!one.went().empty()) SAME(talcite::fs::to_string(one.went().front()), std::string{"smb://NAS/filmy/HD"});

    // A mounted share does not call gio at all, and the "Connecting to …" hint goes away.
    SAME(fake.called(), std::string{});
    SAME(one.hint()->text(), std::string{});

    // A visit made while connecting wins: the share's late answer no longer does anything.
    const stdfs::path base = nooked("twa-udzial-wprost-inny");

    std::ofstream{base / "plik.txt"} << "x";

    went(one, "smb://NAS/filmy/HD");
    one.visit(one.left(), base);

    OUGHT(stood(loop, *one.left(), base));

    settled(loop);

    SAME(one.left()->where(), base);

    // The late answer also ends the waiting: Esc has nothing left to abandon.
    OUGHT(!pressed(one, talcite::ui::Code::escape));
}

TRIAL("Share: a refusal opens the login, a wrong password returns to the dialog, a right one enters") {
    talcite::Loop loop;

    const Fake fake{"twa-udzial-logowanie"};

    twa::Settings settings;
    twa::ui::Panels one{settings};

    went(one, "smb://nas/filmy/HD");

    OUGHT(showing(loop, one, "asks for a login."));

    // On POSIX the system keeps no credentials, so there is no "Remember in the system" box.
    OUGHT(!anywhere(one.render({{0, 0}, {120, 34}}), "Remember in the system"));

    typed(one, "guest");
    (void)pressed(one, talcite::ui::Code::tab);
    typed(one, "zle");
    (void)pressed(one, talcite::ui::Code::enter);

    OUGHT(showing(loop, one, "did not accept this user or password."));

    // The password is masked and appears nowhere on the screen.
    OUGHT(!anywhere(one.render({{0, 0}, {120, 34}}), "zle"));

    // The user stays in its field; the focus goes to the password.
    (void)pressed(one, talcite::ui::Code::tab);
    typed(one, "tajne");
    (void)pressed(one, talcite::ui::Code::enter);

    OUGHT(stood(loop, *one.left(), fake.mounted() / "HD"));
    OUGHT(one.modals()->current() == nullptr);

    // The password went through standard input, not as an argument.
    const std::string called = fake.called();

    OUGHT(called.find("mount smb://nas/filmy/") != std::string::npos);
    OUGHT(called.find("tajne") == std::string::npos);
    OUGHT(called.find("zle") == std::string::npos);
}

TRIAL("Share: a bare server gives the list of shares without the hidden ones") {
    talcite::Loop loop;

    const Fake fake{"twa-udzial-wykaz"};

    stdfs::create_directories(fake.mounted());
    std::ofstream{fake.mounted() / "film.mkv"} << "x";

    twa::Settings settings;
    twa::ui::Panels one{settings};

    went(one, "smb://nas");

    OUGHT(showing(loop, one, "Shares on smb://nas"));
    OUGHT(anywhere(one.render({{0, 0}, {120, 34}}), "muzyka"));
    OUGHT(!anywhere(one.render({{0, 0}, {120, 34}}), "IPC$"));

    (void)pressed(one, talcite::ui::Code::enter);

    OUGHT(stood(loop, *one.left(), fake.mounted()));

    // The history holds the server and the chosen share, the newest on top.
    SAME(one.went().size(), std::size_t{2});

    if (one.went().size() == 2) {
        SAME(talcite::fs::to_string(one.went().front()), std::string{"smb://nas/filmy"});
        SAME(talcite::fs::to_string(one.went().back()), std::string{"smb://nas"});
    }
}

TRIAL("Share: a server without shares says what to enter") {
    talcite::Loop loop;

    const Fake fake{"twa-udzial-pusty"};

    twa::Settings settings;
    twa::ui::Panels one{settings};

    went(one, "smb://pusty");

    OUGHT(showing(loop, one, "smb://pusty shows no shares."));
}

// A server that shows no list without a login: the login dialog, and after it the list anew, with
// the user who logged in shown in the title.
TRIAL("Share: a login to the bare server, then the list") {
    talcite::Loop loop;

    const Fake fake{"twa-udzial-zamkniety"};

    twa::Settings settings;
    twa::ui::Panels one{settings};

    went(one, "smb://zamkniety");

    OUGHT(showing(loop, one, "asks for a login."));

    typed(one, "guest");
    (void)pressed(one, talcite::ui::Code::tab);
    typed(one, "tajne");
    (void)pressed(one, talcite::ui::Code::enter);

    OUGHT(showing(loop, one, "Shares on smb://guest@zamkniety"));
    OUGHT(fake.called().find("tajne") == std::string::npos);
}

// Esc while connecting abandons the waiting: the panel stays, and the server's late answer says
// nothing.
TRIAL("Share: Esc abandons connecting") {
    talcite::Loop loop;

    const Fake fake{"twa-udzial-esc"};

    twa::Settings settings;
    twa::ui::Panels one{settings};

    const stdfs::path base = nooked("twa-udzial-esc-tu");

    std::ofstream{base / "plik.txt"} << "x";

    one.visit(one.left(), base);

    OUGHT(stood(loop, *one.left(), base));

    went(one, "smb://nas/wolny");

    OUGHT(one.hint()->text().find("smb://nas/wolny") != std::string::npos);
    OUGHT(pressed(one, talcite::ui::Code::escape));

    // The fake sleeps a second and reports success, but creates no GVfs directory; without Esc a
    // message about the missing path would come out.
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds{1800};

    while (std::chrono::steady_clock::now() < until) settled(loop, 5);

    OUGHT(one.modals()->current() == nullptr);
    SAME(one.left()->where(), base);
}

TRIAL("Share: without GVfs it says what to do, and the panel stays") {
    talcite::Loop loop;

    const Planted runtime{"XDG_RUNTIME_DIR", ""};

    twa::Settings settings;
    twa::ui::Panels one{settings};

    const stdfs::path base = nooked("twa-udzial-bez");

    std::ofstream{base / "plik.txt"} << "x";

    one.visit(one.left(), base);

    OUGHT(stood(loop, *one.left(), base));

    went(one, "smb://nas/filmy");

    OUGHT(showing(loop, one, "This system cannot enter smb://nas/filmy by itself."));

    SAME(one.left()->where(), base);

    // The refusal removes "Connecting to …"; the message already says everything.
    SAME(one.hint()->text(), std::string{});
}

// A share mounted by GVfs: entering its directory puts it on "This computer" under an smb://
// address, and Enter on that place goes the way of a share: a mounted one is entered without gio.
TRIAL("Share: a GVfs directory appears on This computer as smb://, Enter enters it") {
    talcite::Loop loop;

    const Fake fake{"twa-udzial-gvfs"};

    stdfs::create_directories(fake.mounted() / "HD");
    std::ofstream{fake.mounted() / "HD" / "film.mkv"} << "x";

    SAME(talcite::fs::to_string(twa::share_of(fake.mounted() / "HD")), std::string{"smb://nas/filmy"});

    twa::Settings settings;
    twa::ui::Panels one{settings};

    one.visit(one.left(), fake.mounted() / "HD");

    OUGHT(stood(loop, *one.left(), fake.mounted() / "HD"));

    OUGHT(!one.shares().empty());

    if (!one.shares().empty()) SAME(talcite::fs::to_string(one.shares().front()), std::string{"smb://nas/filmy"});

    one.visit(one.right(), {});

    OUGHT(awaited(loop, [&one] { return one.right()->computer() && !one.right()->places().empty(); }));

    std::size_t at = 0;

    while (at < one.right()->places().size() && one.right()->places()[at].group != twa::Place::Group::share) ++at;

    OUGHT(at < one.right()->places().size());

    if (at >= one.right()->places().size()) return;

    one.right()->table()->focus();
    one.right()->table()->which(at);

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(stood(loop, *one.right(), fake.mounted()));
    SAME(fake.called(), std::string{});
}

#endif
