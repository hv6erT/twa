#include "talcite/digest.hpp"
#include "talcite/root.hpp"

#ifndef _WIN32
#include "digest.hpp"
#endif

#include "tal/testing.hpp"

// Runs the trials of twa on the runner of `tal::testing`. Digests come as in the program: from the
// kernel, and where it has none, from libcrypto (the sharing trials). Every frame of a root is
// painted whole as well and compared with painting only the changes (`Root::frame`), so a change
// nobody announced fails the trial that made it.
int main(int count, char** given) {
#ifndef _WIN32
    talcite::spared(talcite::adapters::openssl::digests());
#endif

    talcite::ui::frames_checked(true);

    return tal::testing::run(count, given);
}
