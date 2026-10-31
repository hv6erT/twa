#include "shells.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/pool.hpp"
#include "talcite/promise.hpp"

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

// The shell of the terminal under the panels: which one, and the few lines that tie it to twa. A
// shell twa knows (bash, zsh, fish, PowerShell, cmd) starts with a startup script of twa's own,
// written into a folder of its own in the temporary folder, which first reads the user's own
// startup files as the shell would and then adds the marks twa reads: the folder the shell stands
// in (OSC 7, or OSC 9;9 on Windows) and the marks of the prompt (OSC 133), the same that VS Code,
// WezTerm and Windows Terminal read. The user's files stay untouched. A key of its own then moves
// the shell to another folder without a word on the screen: twa writes the folder into a file
// (`going`) and presses the key; the shell reads the file, changes the folder and draws its prompt
// again. cmd has no such key, so there the change is an ordinary `cd /d`, seen on the screen. Any
// other shell runs as it is, without marks, and does not follow the panels.
namespace twa::ui {

namespace {

// The key the shells bind to the silent change of folder. A sequence no keyboard sends, for the
// shells that read the terminal's bytes themselves; PowerShell gets its keys from the pseudoconsole
// as keys, so it takes a real one nobody presses: Ctrl+Alt+Shift+F12.
constexpr std::string_view stepped = "\x1b[99~";
constexpr std::string_view stepped_on_windows = "\x1b[24;8~";

// bash: the user's ~/.bashrc first (/etc/bash.bashrc bash reads by itself), then the marks. The
// prompt is wrapped after the other prompt commands have run, since some of them build the prompt
// anew every time; the status is taken before any of them can change it.
constexpr std::string_view bashrc = R"twa([ -f ~/.bashrc ] && . ~/.bashrc
__twa_where() { printf '\033]7;file://%s%s\007' "${HOSTNAME:-localhost}" "${PWD//%/%25}"; }
__twa_done() { local s=$?; printf '\033]133;D;%s\007' "$s"; __twa_where; return $s; }
__twa_wrap() { case "$PS1" in *'133;A'*) ;; *) PS1='\[\033]133;A\007\]'"$PS1"'\[\033]133;B\007\]' ;; esac; }
__twa_go() { local t; IFS= read -r t < "$TWA_GO" && builtin cd -- "$t" && __twa_where; }
PROMPT_COMMAND="__twa_done${PROMPT_COMMAND:+;$PROMPT_COMMAND};__twa_wrap"
PS0=$'\033]133;C\007'
bind -x '"\e[99~": __twa_go' 2>/dev/null
)twa";

// zsh reads its startup files from ZDOTDIR, which points here: each file of twa reads the user's
// own from where it really is and gives ZDOTDIR back at the end, so the user's settings see the
// ZDOTDIR they know.
constexpr std::string_view zshenv = R"twa(__twa_dot=$ZDOTDIR
ZDOTDIR=${TWA_ZDOTDIR:-$HOME}
[[ -f $ZDOTDIR/.zshenv ]] && . $ZDOTDIR/.zshenv
ZDOTDIR=$__twa_dot
)twa";

constexpr std::string_view zshrc = R"twa(ZDOTDIR=${TWA_ZDOTDIR:-$HOME}
unset __twa_dot
[[ -f $ZDOTDIR/.zshrc ]] && . $ZDOTDIR/.zshrc
__twa_where() { printf '\e]7;file://%s%s\a' "${HOST:-localhost}" "${PWD//\%/%25}"; }
__twa_status() { __twa_s=$?; }
__twa_done() { printf '\e]133;D;%s\a' "$__twa_s"; __twa_where; [[ $PS1 == *'133;A'* ]] || PS1=$'%{\e]133;A\a%}'"$PS1"$'%{\e]133;B\a%}'; }
__twa_ran() { printf '\e]133;C\a'; }
__twa_go() { local t; IFS= read -r t < $TWA_GO && builtin cd -- $t && __twa_where; zle reset-prompt; }
precmd_functions=(__twa_status $precmd_functions __twa_done)
preexec_functions+=(__twa_ran)
zle -N __twa_go
bindkey '\e[99~' __twa_go
bindkey -M viins '\e[99~' __twa_go 2>/dev/null
)twa";

// fish: its own configuration is read before the command given at the start, so the marks come
// after it and wrap whatever prompt it set.
constexpr std::string_view fishrc = R"twa(function __twa_where
    printf '\e]7;file://%s%s\a' (hostname) (string replace -a '%' '%25' -- $PWD)
end
function __twa_done --on-event fish_prompt
    printf '\e]133;D;%s\a\e]133;A\a' $status
    __twa_where
end
function __twa_ran --on-event fish_preexec
    printf '\e]133;C\a'
end
functions -q fish_prompt; and functions -c fish_prompt __twa_prompt
function fish_prompt
    functions -q __twa_prompt; and __twa_prompt
    printf '\e]133;B\a'
end
function __twa_go
    read -l t < $TWA_GO; and cd -- $t; and __twa_where
    commandline -f repaint
end
bind \e\[99\~ __twa_go
bind -M insert \e\[99\~ __twa_go 2>/dev/null
)twa";

// PowerShell: the user's profile is read first, then this wraps the prompt and binds the keys of
// PSReadLine, which every PowerShell since 5.1 has. The folder goes as OSC 9;9, as Windows Terminal
// reads it, only for a folder of the file system.
constexpr std::string_view powershellrc = R"twa($global:__twaPrompt = $function:prompt
function global:prompt {
    $ok = $global:?
    $code = if ($ok) { 0 } elseif ($global:LASTEXITCODE) { $global:LASTEXITCODE } else { 1 }
    $e = [char]27; $b = [char]7
    $here = $executionContext.SessionState.Path.CurrentLocation
    $made = "$e]133;D;$code$b"
    if ($here.Provider.Name -eq 'FileSystem') { $made += "$e]9;9;`"$($here.ProviderPath)`"$b" }
    $made + "$e]133;A$b" + (& $global:__twaPrompt) + "$e]133;B$b"
}
if (Get-Command Set-PSReadLineKeyHandler -ErrorAction SilentlyContinue) {
    Set-PSReadLineKeyHandler -Key Enter -ScriptBlock {
        [Console]::Write("$([char]27)]133;C$([char]7)")
        [Microsoft.PowerShell.PSConsoleReadLine]::AcceptLine()
    }
    Set-PSReadLineKeyHandler -Chord 'Ctrl+Alt+Shift+F12' -ScriptBlock {
        $t = Get-Content -LiteralPath $env:TWA_GO -Raw -Encoding UTF8
        if ($t) { Set-Location -LiteralPath $t.TrimEnd("`r", "`n") }
        [Microsoft.PowerShell.PSConsoleReadLine]::InvokePrompt()
    }
}
)twa";

// cmd: only the prompt, which carries the folder and the marks; cmd knows no start and no end of a
// command, so the terminal counts it busy from the moment a line goes to it until the next prompt.
constexpr std::string_view cmd_prompt = "$e]9;9;$P$e\\$e]133;A$e\\$P$G$e]133;B$e\\";

// The name of a program, lowercase, without its extension.
std::string named(const std::filesystem::path& program) {
    std::string made = talcite::fs::to_string(program.stem());

    std::transform(made.begin(), made.end(), made.begin(), [](unsigned char one) { return static_cast<char>(std::tolower(one)); });

    return made;
}

}

// A program by name in the folders of PATH, as the system would find it; on Windows also with the
// extension `.exe`. Empty when none is there.
std::filesystem::path searched(const std::string& name) {
    const char* path = std::getenv("PATH");

    if (path == nullptr) return {};

#ifdef _WIN32
    constexpr char between = ';';
#else
    constexpr char between = ':';
#endif

    const std::string all{path};

    std::size_t from = 0;

    while (from <= all.size()) {
        const std::size_t to = std::min(all.find(between, from), all.size());
        const std::string folder = all.substr(from, to - from);

        from = to + 1;

        if (folder.empty()) continue;

        std::error_code why;

        for (const std::string& each : {name, name + ".exe"}) {
            const std::filesystem::path one = talcite::fs::from_string(folder) / talcite::fs::from_string(each);

            if (std::filesystem::is_regular_file(one, why)) return one;
        }
    }

    return {};
}

// The folder programs are installed in, where a tree choosing a program starts: Program Files on
// Windows (as the system names it), /Applications on macOS, /usr/bin elsewhere.
std::filesystem::path programs_folder() {
#ifdef _WIN32
    const char* given = std::getenv("ProgramFiles");

    return talcite::fs::from_string(given != nullptr && *given != 0 ? given : "C:\\Program Files");
#elif defined(__APPLE__)
    return "/Applications";
#else
    return "/usr/bin";
#endif
}

namespace {

// The shell to start: the one the settings name (a path, or a name found in PATH), otherwise the
// user's: $SHELL on POSIX, /bin/sh without it; on Windows PowerShell 7, else Windows PowerShell,
// else cmd.
std::filesystem::path chosen_shell(const std::string& chosen) {
    if (!chosen.empty()) {
        const std::filesystem::path given = talcite::fs::from_string(chosen);

        if (given.has_parent_path()) return given;

        const std::filesystem::path found = searched(chosen);

        return found.empty() ? given : found;
    }

#ifdef _WIN32
    for (const char* one : {"pwsh", "powershell"}) {
        const std::filesystem::path found = searched(one);

        if (!found.empty()) return found;
    }

    const char* spec = std::getenv("ComSpec");

    return talcite::fs::from_string(spec != nullptr ? std::string{spec} : std::string{"cmd.exe"});
#else
    const char* own = std::getenv("SHELL");

    return std::filesystem::path{own != nullptr && *own != '\0' ? own : "/bin/sh"};
#endif
}

// Writes a startup file; false when it could not be written.
bool written(const std::filesystem::path& where, std::string_view what) {
    std::ofstream into{where, std::ios::binary | std::ios::trunc};

    into.write(what.data(), static_cast<std::streamsize>(what.size()));

    return static_cast<bool>(into);
}

// A folder of this program's own in the temporary folder, unique among its sessions.
std::filesystem::path denned() {
    static std::atomic<unsigned> counted{0};

#ifdef _WIN32
    const unsigned long mine = GetCurrentProcessId();
#else
    const auto mine = static_cast<unsigned long>(::getpid());
#endif

    std::error_code why;

    return std::filesystem::temp_directory_path(why) /
           ("twa-shell-" + std::to_string(mine) + "-" + std::to_string(counted.fetch_add(1)));
}

// A path in single quotes for a shell's command line, with a quote inside it escaped as the shell
// wants it: fish takes \' inside quotes, PowerShell a doubled quote.
std::string quoted(const std::filesystem::path& one, Dialect dialect) {
    std::string made = "'";

    for (const char each : talcite::fs::to_string(one)) {
        if (each == '\'') made += dialect == Dialect::fish ? "\\" : "'";
        if (each == '\\' && dialect == Dialect::fish) made += '\\';

        made += each;
    }

    return made + "'";
}

// Whether the word goes into a POSIX shell or fish as it is: only letters, digits and the
// characters no shell gives a meaning to in a word.
bool plain(std::string_view word) {
    return !word.empty() && std::all_of(word.begin(), word.end(), [](unsigned char one) {
        return std::isalnum(one) != 0 || std::string_view{"_@%+=:,./-"}.find(static_cast<char>(one)) != std::string_view::npos;
    });
}

// The word quoted so the shell reads it literally. bash, zsh and other POSIX shells: in single
// quotes, where nothing is special, and a single quote as '\''. fish: in single quotes, where a
// backslash escapes a single quote and itself. PowerShell: in single quotes, a quote doubled; its
// typographic single quotes count as quotes too, so they are doubled as well. cmd: in double
// quotes, which keep spaces and & | < > ^ literal; a percent sign would still expand a variable
// inside them, so it steps out of the quotes escaped ("^%"). Windows names hold no double quote.
std::string quoted(Dialect dialect, std::string_view word) {
    std::string made;

    switch (dialect) {
        case Dialect::cmd:
            made = "\"";

            for (const char one : word) made += one == '%' ? std::string{"\"^%\""} : std::string(1, one);

            return made + "\"";

        case Dialect::powershell: {
            made = "'";

            for (std::size_t at = 0; at < word.size(); ++at) {
                made += word[at];

                if (word[at] == '\'') made += '\'';

                // U+2018 to U+201B, three bytes in UTF-8: E2 80 98 to E2 80 9B.
                if (at + 2 < word.size() && static_cast<unsigned char>(word[at]) == 0xE2 && static_cast<unsigned char>(word[at + 1]) == 0x80 &&
                    static_cast<unsigned char>(word[at + 2]) >= 0x98 && static_cast<unsigned char>(word[at + 2]) <= 0x9B) {
                    made += word.substr(at + 1, 2);
                    made += word.substr(at, 3);
                    at += 2;
                }
            }

            return made + "'";
        }

        case Dialect::fish:
            if (plain(word)) return std::string{word};

            made = "'";

            for (const char one : word) {
                if (one == '\'' || one == '\\') made += '\\';

                made += one;
            }

            return made + "'";

        case Dialect::bash:
        case Dialect::zsh:
        case Dialect::other:
            if (plain(word)) return std::string{word};

            made = "'";

            for (const char one : word) made += one == '\'' ? std::string{"'\\''"} : std::string(1, one);

            return made + "'";
    }

    return std::string{word};
}

}

// Which shell a program is, by its name: a login shell's leading dash and the extension do not
// count.
Dialect dialect_of(const std::filesystem::path& program) {
    std::string name = named(program);

    if (name.starts_with('-')) name.erase(0, 1);

    if (name == "bash") return Dialect::bash;
    if (name == "zsh") return Dialect::zsh;
    if (name == "fish") return Dialect::fish;
    if (name == "pwsh" || name == "powershell") return Dialect::powershell;
    if (name == "cmd") return Dialect::cmd;

    return Dialect::other;
}

// The shell, ready to start in `where`, on the pool: the program, its startup files written into a
// folder of their own, and the command with the terminal's variables (TERM for the programs that
// draw, TWA_GO for the file of the silent change of folder). A folder that cannot be made leaves
// the shell without marks, as a shell twa does not know.
talcite::Promise<Shell> prepared(std::string chosen, std::filesystem::path where) {
    return talcite::run(talcite::io(), [chosen = std::move(chosen), where = std::move(where)]() -> Shell {
        Shell made;

        const std::filesystem::path program = chosen_shell(chosen);

        made.dialect = dialect_of(program);
        made.command.program = program;
        made.command.where = where;
        made.command.inherit = true;
        made.command.environment = {{"TERM", "xterm-256color"}, {"COLORTERM", "truecolor"}};

        std::error_code why;

        if (made.dialect != Dialect::other && made.dialect != Dialect::cmd) {
            made.den = denned();

            std::filesystem::create_directories(made.den, why);

            if (why) {
                made.dialect = Dialect::other;
                made.den.clear();
            }
        }

        if (!made.den.empty()) {
            made.going = made.den / "go";

            made.command.environment.push_back({"TWA_GO", talcite::fs::to_string(made.going)});
        }

        const auto failed = [&made] {
            made.dialect = Dialect::other;
            made.command.arguments.clear();
        };

        switch (made.dialect) {
            case Dialect::bash:
                if (!written(made.den / "bashrc", bashrc)) failed();
                else made.command.arguments = {"--rcfile", talcite::fs::to_string(made.den / "bashrc"), "-i"};

                break;
            case Dialect::zsh: {
                const char* own = std::getenv("ZDOTDIR");
                const char* home = std::getenv("HOME");

                if (!written(made.den / ".zshenv", zshenv) || !written(made.den / ".zshrc", zshrc)) {
                    failed();

                    break;
                }

                made.command.environment.push_back({"TWA_ZDOTDIR", own != nullptr ? own : home != nullptr ? home : ""});
                made.command.environment.push_back({"ZDOTDIR", talcite::fs::to_string(made.den)});
                made.command.arguments = {"-i"};

                break;
            }
            case Dialect::fish:
                if (!written(made.den / "init.fish", fishrc)) failed();
                else made.command.arguments = {"--interactive", "--init-command", "source " + quoted(made.den / "init.fish", Dialect::fish)};

                break;
            case Dialect::powershell:
                if (!written(made.den / "init.ps1", powershellrc)) failed();
                else made.command.arguments = {"-NoLogo", "-NoExit", "-Command", ". " + quoted(made.den / "init.ps1", Dialect::powershell)};

                break;
            case Dialect::cmd: made.command.environment.push_back({"PROMPT", std::string{cmd_prompt}}); break;
            case Dialect::other:
#ifndef _WIN32
                made.command.arguments = {"-i"};
#endif
                break;
        }

        return made;
    });
}

// Whether the shell tells its folder and its prompt, so the terminal can follow the panel and the
// panel the shell.
bool integrated(Dialect dialect) { return dialect != Dialect::other; }

// The key that makes the shell read `going` and change its folder without a word; empty for cmd,
// which takes an ordinary command (`changing`), and for a shell twa does not know.
std::string stepping(Dialect dialect) {
    switch (dialect) {
        case Dialect::bash:
        case Dialect::zsh:
        case Dialect::fish: return std::string{stepped};
        case Dialect::powershell: return std::string{stepped_on_windows};
        case Dialect::cmd:
        case Dialect::other: return {};
    }

    return {};
}

// The command line that changes the shell's folder where no silent key exists: `cd /d` for cmd,
// with the drive too.
std::string changing(Dialect dialect, const std::filesystem::path& where) {
    if (dialect != Dialect::cmd) return {};

    return "cd /d \"" + talcite::fs::to_string(where) + "\"";
}

// Whether a program and its arguments can be typed into a shell as one line: none of them holds a
// line break, which would end the line in the middle of a name, or a NUL.
bool invokable(const talcite::Command& what) {
    const auto fits = [](const std::string& one) { return one.find_first_of(std::string_view{"\r\n\0", 3}) == std::string::npos; };

    return fits(talcite::fs::to_string(what.program)) && std::all_of(what.arguments.begin(), what.arguments.end(), fits);
}

// The command line that runs the program with its arguments in the shell, each word quoted the way
// the shell reads it literally (`quoted`). PowerShell runs a quoted program through its call
// operator; a PowerShell script in another shell goes through powershell -File, since only
// PowerShell runs it. The caller checks `invokable` first.
std::string invoked(Dialect dialect, const talcite::Command& what) {
    std::vector<std::string> words;

    std::string extension = talcite::fs::to_string(what.program.extension());

    std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char one) { return static_cast<char>(std::tolower(one)); });

    if (extension == ".ps1" && dialect != Dialect::powershell) words = {"powershell", "-File"};

    words.push_back(talcite::fs::to_string(what.program));
    words.insert(words.end(), what.arguments.begin(), what.arguments.end());

    std::string made = dialect == Dialect::powershell ? "& " : "";

    for (std::size_t at = 0; at < words.size(); ++at) {
        if (at > 0) made += ' ';

        made += quoted(dialect, words[at]);
    }

    return made;
}

// Whether the shell can be sent to the folder: the file the shells read takes one line, so a name
// with a line break in it cannot go.
bool steerable(const std::filesystem::path& where) {
    const std::string written = talcite::fs::to_string(where);

    return !written.empty() && written.find_first_of("\r\n") == std::string::npos;
}

// Writes the folder the shell is to go to into the file its key reads (`going`), on the pool, in
// UTF-8 and with a line end, as `read` in the shells wants it. A file that cannot be written fails
// the promise, and the key is then not pressed.
talcite::Promise<void> aimed(std::filesystem::path going, std::filesystem::path where) {
    return talcite::run(talcite::io(), [going = std::move(going), where = std::move(where)] {
        if (!written(going, talcite::fs::to_string(where) + "\n"))
            throw std::runtime_error{"twa: the folder for the shell could not be written"};
    });
}

// Removes the folder of a shell's startup files once the shell has ended, on the pool; what cannot
// be removed stays to the system's cleaning of the temporary folder.
talcite::Promise<void> dismissed(std::filesystem::path den) {
    return talcite::run(talcite::io(), [den = std::move(den)] {
        if (den.empty()) return;

        std::error_code why;

        std::filesystem::remove_all(den, why);
    });
}

}
