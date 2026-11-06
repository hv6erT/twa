#include "twa/panels.hpp"

#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"
#include "twa/codecs.hpp"
#include "twa/foundingdialog.hpp"
#include "twa/history.hpp"
#include "twa/lang.hpp"
#include "twa/librarydialog.hpp"
#include "twa/places.hpp"
#include "twa/removaldialog.hpp"
#include "libraries.hpp"
#include "messages.hpp"
#include "twa/shortcuts.hpp"

// The life of a library on the screen: founding it (`open_founding`, `founding`), its settings
// (`open_library`) and removing it (`open_removal`). A library comes into being only through the
// New library window, its settings exist only for a library that exists, and it is removed from its
// own window, never from the options.
//
// Each window gets everything ready: what the folder looks like (`shelf::inspected`), the state of
// its `.twa` (`shelf::surveyed`) and what `.twa` keeps (`shelf::hoarded`), all read on the pool,
// since a window must not read the disk when it opens. The windows return values, and the screen
// writes the truth to disk, one write after another (`after_library_writes`), then reads again the
// panels standing in the library (`reread`), so the lens appears, changes or goes out at once, and
// keeps the libraries "This computer" knows (`known`, `unknown`).
namespace twa::ui {

namespace {

// The library as the options would found it at `root`: what new libraries start with, copied into
// the library at founding, so a later change in the options does not reach it.
shelf::Library started(const Settings& settings, std::filesystem::path root) {
    shelf::Library made;

    made.root = std::move(root);
    made.tidy = shelf::tidy(settings.get<std::string>("shelf", "tidy")).value_or(shelf::Tidy::plan);
    made.trash_days = static_cast<int>(trash_period(settings).count());
    made.recheck_days = static_cast<int>(recheck_period(settings).count());

    return made;
}

// What the windows of a library get ready from the pool.
struct Gathered {
    shelf::Den den;
    shelf::Hoard hoard;
};

// The state of `.twa` at `root` and what it keeps, on the pool.
talcite::Promise<Gathered> gathered(std::filesystem::path root) {
    return shelf::surveyed(root, codecs::json()).then([root](shelf::Den den) {
        return shelf::hoarded(root).then([den = std::move(den)](shelf::Hoard hoard) { return Gathered{den, hoard}; });
    });
}

// Whether a plan is being carried out in the library now, by this program or another one on another
// computer: an entry of its history is open and its owner alive (`History::running`).
talcite::Promise<bool> busy(std::filesystem::path root) {
    const shelf::History history{root, codecs::json()};

    return history.entries().then([history](std::vector<shelf::Entry> entries) {
        talcite::Promise<bool> made = talcite::ready(false);

        for (const shelf::Entry& one : entries)
            if (!one.finished)
                made = std::move(made).then([history, number = one.number](bool already) {
                    return already ? talcite::ready(true) : history.running(number);
                });

        return made;
    });
}

}

// The root the library commands of the active panel act on: on This computer the library under the
// cursor, elsewhere the library the panel stands in, from its root, wherever in the library the
// panel is. Empty when there is none.
std::filesystem::path Panels::library_root() const {
    if (active_->computer()) {
        const Place* spot = active_->place();

        return spot != nullptr && spot->group == Place::Group::library ? spot->where : std::filesystem::path{};
    }

    const std::optional<shelf::Library>& on = shelves_[side_of(active_)];

    return on.has_value() ? on->root : std::filesystem::path{};
}

// Reads again the panels that stand in the library at `root`, and This computer, which tells what
// libraries there are: after founding, a change of the settings and a removal the lens and the
// state column have to follow.
void Panels::reread(const std::filesystem::path& root) {
    for (const std::shared_ptr<Panel>& one : {left_, right_})
        if (one->computer() || twa::within(one->where(), root)) visit(one, one->computer() ? std::filesystem::path{} : one->where());
}

// New library...: for the folder of the active panel, or for the place under the cursor on This
// computer. A folder that already is a library opens its settings instead, and a folder inside a
// library in use gets none of its own: a library inside a library would take items from the one it
// lies in. What the folder looks like comes from the session's memory of looks when the panels
// have already looked at it (`inspections_`), otherwise from the pool. An archive gets none.
void Panels::open_founding(std::filesystem::path root, bool tidying) {
    if (root.empty() && active_->inside() != nullptr) return;

    if (root.empty() && active_->computer()) {
        const Place* spot = active_->place();

        if (spot == nullptr) return;

        root = spot->where;
    }

    if (root.empty()) root = active_->where();

    const codecs::Xml xml = readers_.xml;
    const codecs::Json json = codecs::json();
    const auto remembered = inspections_.find(root);
    const std::optional<shelf::Inspection> known_look =
        remembered != inspections_.end() ? std::optional<shelf::Inspection>{remembered->second} : std::nullopt;

    founding_.reset();

    founding_.emplace(
        shelf::found(root, json)
            .here()
            .then([this, root, xml, known_look, tidying](std::optional<shelf::Library> on) -> talcite::Promise<void> {
                if (on.has_value() && same(on->root, root)) {
                    open_library(root);

                    return talcite::ready();
                }

                if (on.has_value()) {
                    tell(side_of(active_),
                         filled(Lang::instance().get("library", "inside"), {talcite::fs::to_string(on->root.filename())}));

                    return talcite::ready();
                }

                if (known_look) {
                    founding(root, *known_look, tidying);

                    return talcite::ready();
                }

                return talcite::fs::list(root)
                    .then([root, xml](std::vector<talcite::fs::Entry>) { return shelf::inspected(root, xml); })
                    .here()
                    .then([this, root, tidying](shelf::Inspection guess) {
                        remember(root, guess);
                        founding(root, std::move(guess), tidying);
                    });
            })
            .recover([this, root](const std::exception& why) {
                failed(*modals_, filled(Lang::instance().get("error", "visit"), {talcite::fs::to_string(root)}) + "\n" + why.what());
            }));
}

// The New library window for `root`, with what the folder looks like (`guess`). After Create the
// library is written: its description last, so a founding cut short leaves no library behind
// (`shelf::founded`). Then the panels in it read again, the library joins the known ones, and the
// hint line says what to do next, or, when the window came from tidying up (`tidying`), the tidying
// up starts in the new library. A forgotten library comes back with its history (Restore). From
// tidying up the window comes by itself, at the end of a looking in the background (`unbidden`).
void Panels::founding(std::filesystem::path root, shelf::Inspection guess, bool tidying) {
    const codecs::Json json = codecs::json();

    curating_.reset();

    curating_.emplace(gathered(root)
                          .here()
                          .then([this, root, guess = std::move(guess), json, tidying](Gathered made) {
                              const auto dialog = std::make_shared<FoundingDialog>(guess, made.den, made.hoard, started(settings_, root));
                              const std::weak_ptr<FoundingDialog> weak = dialog;

                              dialog->keep(dialog->on<talcite::ui::CloseEvent>([this, weak, root, json, tidying](talcite::ui::CloseEvent&) {
                                  const auto kept = weak.lock();

                                  if (!kept || !kept->changed()) return false;

                                  const shelf::Library value = kept->value();

                                  const talcite::SharedPromise<void> written =
                                      after_library_writes().then([value, json] { return shelf::founded(value, json); }).share();

                                  library_written(written);

                                  tend(written.view()
                                           .here()
                                           .then([this, root, tidying] {
                                               known(root);
                                               reread(root);

                                               const Lang& said = Lang::instance();

                                               if (tidying) {
                                                   open_tidy(root, root);

                                                   return;
                                               }

                                               announce(filled(said.get("library", "created"),
                                                               {talcite::fs::to_string(root.filename()), shortcuts().shown(Act::tidy)}));
                                           })
                                           .recover([this](const std::exception& why) { failed(*modals_, why.what()); }),
                                       {});

                                  return false;
                              }));

                              if (tidying) unbidden(dialog);
                              else modals_->open(dialog);
                          })
                          .recover([this](const std::exception& why) { failed(*modals_, why.what()); }));
}

// Library settings...: for the library the active panel stands in, or the one under the cursor on
// This computer. A root that is no library in use any more says so. After OK with a change the
// description is written (`shelf::founded`, which keeps the history and the day of founding) and
// the panels in the library read again; Remove... opens the removal window.
void Panels::open_library(std::filesystem::path root) {
    if (root.empty()) root = library_root();

    if (root.empty()) return;

    const codecs::Json json = codecs::json();

    curating_.reset();

    curating_.emplace(gathered(root)
                          .here()
                          .then([this, root, json](Gathered made) {
                              if (made.den.state != shelf::Den::State::active || !made.den.library) {
                                  unknown(root);
                                  announce(Lang::instance().get("reason", "no-library"));

                                  return;
                              }

                              const auto dialog = std::make_shared<LibraryDialog>(*made.den.library, made.den, made.hoard, started(settings_, root));
                              const std::weak_ptr<LibraryDialog> weak = dialog;

                              dialog->keep(dialog->on<talcite::ui::CloseEvent>([this, weak, root, json](talcite::ui::CloseEvent&) {
                                  const auto kept = weak.lock();

                                  if (!kept) return false;

                                  if (kept->removing()) {
                                      open_removal(root);

                                      return false;
                                  }

                                  if (!kept->changed()) return false;

                                  const shelf::Library value = kept->value();

                                  const talcite::SharedPromise<void> written =
                                      after_library_writes().then([value, json] { return shelf::founded(value, json); }).share();

                                  library_written(written);

                                  tend(written.view()
                                           .here()
                                           .then([this, root] { reread(root); })
                                           .recover([this](const std::exception& why) { failed(*modals_, why.what()); }),
                                       {});

                                  return false;
                              }));

                              modals_->open(dialog);
                          })
                          .recover([this](const std::exception& why) { failed(*modals_, why.what()); }));
}

// Remove library...: the removal window for the library the active panel stands in, or the one
// under the cursor on This computer, or the one whose settings asked for it. A library in which a
// plan is being carried out is not removed meanwhile: the window does not open, a message says why.
// Nor is one this program is looking through for a plan (`engaged`): the hint line says so, and
// Cancel beside the bar of the looking frees it.
// Forget puts the forgotten marker in the description (`shelf::forgotten`), Delete erases the
// library's part of `.twa` (`shelf::erased`); either way the library leaves the known ones, the
// panels in it read again, and the hint line says what happened.
void Panels::open_removal(std::filesystem::path root) {
    if (root.empty()) root = library_root();

    if (root.empty()) return;

    if (engaged(root)) {
        tell(side_of(active_), filled(Lang::instance().get("library", "busy"), {talcite::fs::to_string(root.filename())}));

        return;
    }

    const codecs::Json json = codecs::json();

    curating_.reset();

    curating_.emplace(busy(root)
                          .then([root](bool running) {
                              return gathered(root).then([running](Gathered made) { return std::pair{running, std::move(made)}; });
                          })
                          .here()
                          .then([this, root, json](std::pair<bool, Gathered> got) {
                              const Lang& said = Lang::instance();
                              const auto& [running, made] = got;

                              if (made.den.state != shelf::Den::State::active || !made.den.library) {
                                  unknown(root);
                                  announce(said.get("reason", "no-library"));

                                  return;
                              }

                              if (running) {
                                  (void)noted(*modals_, said.get("removal", "title"), said.get("removal", "running"), nullptr);

                                  return;
                              }

                              const auto dialog = std::make_shared<RemovalDialog>(*made.den.library, made.hoard);
                              const std::weak_ptr<RemovalDialog> weak = dialog;

                              dialog->keep(dialog->on<talcite::ui::CloseEvent>([this, weak, root, json](talcite::ui::CloseEvent&) {
                                  const auto kept = weak.lock();

                                  if (!kept || !kept->answer()) return false;

                                  const bool erasing = *kept->answer() == Removal::erase;

                                  const talcite::SharedPromise<void> written =
                                      after_library_writes()
                                          .then([erasing, root, json] { return erasing ? shelf::erased(root) : shelf::forgotten(root, json); })
                                          .share();

                                  library_written(written);

                                  tend(written.view()
                                           .here()
                                           .then([this, root, erasing] {
                                               unknown(root);
                                               reread(root);

                                               announce(filled(Lang::instance().get("removal", erasing ? "erased" : "forgot"),
                                                               {talcite::fs::to_string(root.filename())}));
                                           })
                                           .recover([this, root](const std::exception& why) {
                                               reread(root);

                                               failed(*modals_, filled(Lang::instance().get("removal", "failed"), {why.what()}));
                                           }),
                                       {});

                                  return false;
                              }));

                              modals_->open(dialog);
                          })
                          .recover([this](const std::exception& why) { failed(*modals_, why.what()); }));
}

}
