#include "scanner.hpp"

#include <cstdlib>
#include <fstream>
#include <system_error>

#include "talcite/fs.hpp"

namespace sharing {

namespace {

namespace stdfs = std::filesystem;

#ifndef _WIN32

// Writes an executable shell script with this body.
void program(const stdfs::path& where, const std::string& body) {
    std::ofstream{where, std::ios::binary} << "#!/bin/sh\n" << body;

    stdfs::permissions(where, stdfs::perms::owner_all, stdfs::perm_options::replace);
}

#endif

}

// An antivirus scanner substituted in PATH for the duration of a trial (POSIX): a ClamAV daemon
// that is not running, and a clamscan that reports any file containing the text "ZARAZA".
// Without a scanner (`present` false), PATH holds only the empty folder. On Windows nothing is
// substituted: there the system's attachment service does the scanning.
Scanner::Scanner(const stdfs::path& bin, bool present) {
#ifndef _WIN32
    std::error_code why;

    stdfs::create_directories(bin, why);

    if (present) {
        program(bin / "clamdscan", "echo 'ERROR: Could not connect'\nexit 2\n");
        program(bin / "clamscan", "if grep -q ZARAZA \"$3\"; then echo \"$3: Zaraza FOUND\"; exit 1; fi\nexit 0\n");
    }

    if (const char* path = std::getenv("PATH")) was_ = std::string{path};

    const std::string path = talcite::fs::to_string(bin) + (present ? ":/usr/bin:/bin" : "");

    ::setenv("PATH", path.c_str(), 1);
#else
    static_cast<void>(bin);
    static_cast<void>(present);
#endif
}

// Puts the original PATH back, or removes it when there was none.
Scanner::~Scanner() {
#ifndef _WIN32
    if (was_) ::setenv("PATH", was_->c_str(), 1);
    else ::unsetenv("PATH");
#endif
}

}
