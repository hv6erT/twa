#include "scales.hpp"

#include <exception>
#include <utility>

#include "twa/shelf.hpp"

// Sizes of shelf items, after the scan. The scan gives the panel its items at once, without the
// sizes of containers, and the sizes arrive here: each item folder is weighed by `shelf::weighed`,
// a promise on the pool, and the result comes back to the loop and lands in the size column
// (`Panel::weighed`).
//
// There are always `most` promises in flight, one per pan. A single promise for the whole shelf
// could not be stopped half way; all of them at once (`all`) would be a thread per folder,
// because the pool's io lane starts a thread per job; and a chain of `then` built up front would
// recurse through all its links on start and on cancel. Here each weighed pan frees its place for
// the next folder, as long as folders remain.
//
// The pans hold their promises, because a dropped promise is cancelled. A finished pan is removed
// only on a later turn (`start` and `freed`), when its promise has ended, not in its own
// continuation: `freed` is called from `then` or `recover`, while the pan's promise still runs.
//
// The scales belong to one visit: `Panels::visit` drops the panel's previous scales together with
// its reading, and destroying the scales cancels the weighing on the pool (`walk` checks for
// cancellation along the way). The scales hold the panel weakly.
namespace twa::ui {

// Prepares to weigh `folders` for `panel`; nothing starts until `start`.
Panels::Scales::Scales(const std::shared_ptr<Panel>& panel, std::vector<std::filesystem::path> folders)
    : panel_(panel), folders_(std::move(folders)) {}

// Removes finished pans and starts weighing further folders until `most` are in flight or none
// are left.
void Panels::Scales::start() {
    std::erase_if(pans_, [](const talcite::Promise<void>& one) { return one.ready(); });

    while (busy_ < most && next_ < folders_.size()) {
        const std::filesystem::path folder = folders_[next_++];
        const std::weak_ptr<Scales> self = weak_from_this();

        ++busy_;

        pans_.push_back(shelf::weighed(folder)
                .here()
                .then([self, folder](std::uintmax_t size) {
                    const std::shared_ptr<Scales> scales = self.lock();

                    if (!scales) return;

                    if (const std::shared_ptr<Panel> panel = scales->panel_.lock())
                        panel->weighed(folder, size);

                    scales->freed();
                })
                .recover([self](const std::exception&) {
                    if (const std::shared_ptr<Scales> scales = self.lock()) scales->freed();
                }));
    }
}

// Frees a pan and starts the next folder. A folder that cannot be weighed stays without a size and
// frees its pan as well.
void Panels::Scales::freed() {
    --busy_;

    start();
}

}
