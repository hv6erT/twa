#include "leftover.hpp"

#include <exception>
#include <memory>
#include <utility>

#include "tal/task.hpp"
#include "tal/trouble.hpp"

// The file that work cut off halfway leaves behind. A task cancelled catches nothing: only the
// destructors of what it held run, and they cannot wait for files, so the file is removed by a task
// of its own, in a scope that task keeps until it ends. The loop waits for it before it goes, so
// the file goes too when twa closes right after.

namespace twa {

namespace {

// Removes `where` through `files`, keeping `scope`, in which it runs, until it ends.
tal::Task<void> remove_alone(tal::Port<tal::fs::Files> files, tal::Path where, std::shared_ptr<tal::Scope> scope) {
    (void)scope;

    try {
        co_await files->remove(where);
    } catch (const tal::Trouble&) {
    }
}

}

// Watches over `where` on `files`, which the work is about to write.
Leftover::Leftover(tal::Port<tal::fs::Files> files, tal::Path where) : files_(std::move(files)), where_(std::move(where)) {}

// Has the file removed, unless the work settled what becomes of it.
Leftover::~Leftover() {
    if (settled_) return;

    try {
        const auto scope = std::make_shared<tal::Scope>();

        scope->run(remove_alone(files_, where_, scope));
    } catch (const std::exception&) {
    }
}

// The work moved the file into its place, or removed it itself.
void Leftover::settle() { settled_ = true; }

}
