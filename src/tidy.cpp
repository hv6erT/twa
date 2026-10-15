#include "twa/panels.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/form.hpp"
#include "talcite/fs.hpp"
#include "talcite/gauge.hpp"
#include "talcite/message.hpp"
#include "talcite/promise.hpp"
#include "talcite/span.hpp"
#include "twa/history.hpp"
#include "twa/lang.hpp"
#include "twa/sizes.hpp"
#include "twa/plan.hpp"
#include "twa/historydialog.hpp"
#include "twa/identitydialog.hpp"
#include "twa/plandialog.hpp"

#include "batch.hpp"
#include "chronicle.hpp"
#include "decisions.hpp"
#include "den.hpp"
#include "dialogs.hpp"
#include "libraries.hpp"
#include "menus.hpp"
#include "planrows.hpp"
#include "searches.hpp"
#include "tallies.hpp"

// Tidy up: the library under the active panel, or, when there is none and the directory looks like
// films, a new one, with the realm and layout from the guess and no window; then the plan on the
// pool and one plan window for the rest: the answers of the sources coming in, the choice, the run
// on the pool with a progress bar, and the result. A person learns one concept, not two: "tidy up",
// not "first initialize a library".
namespace twa::ui {

namespace {

// Whether two paths name the same place, compared lexically.
bool same(const std::filesystem::path& left, const std::filesystem::path& right) {
    return left.lexically_normal() == right.lexically_normal();
}

// Whether a path lies in a directory or is that directory.
bool within(const std::filesystem::path& where, const std::filesystem::path& root) {
    const std::filesystem::path relative = where.lexically_normal().lexically_relative(root.lexically_normal());

    return !relative.empty() && *relative.begin() != "..";
}

// Panels standing in the library are read again: those at the root stay there, those deeper go back
// to the root, because their directory may just have been renamed.
void refreshed(Panels& panels, const std::filesystem::path& root) {
    for (const std::shared_ptr<Panel>& one : {panels.left(), panels.right()})
        if (within(one->where(), root)) panels.visit(one, same(one->where(), root) ? one->where() : root);
}

// Whether a reversal plan has anything to show: something to do, something to decide (a file that
// changed since the entry), or a clash that must be reported.
bool worth(const shelf::Plan& plan) {
    return std::any_of(plan.placements.begin(), plan.placements.end(), [](const shelf::Placement& one) {
        return one.standing == shelf::Standing::certain || one.standing == shelf::Standing::doubtful ||
               one.standing == shelf::Standing::clashing;
    });
}

// The result of looking for an entry to undo or redo. `running` marks an entry that a living owner
// is still carrying out (in another window or on another computer).
struct Sought {
    bool library = false;
    std::optional<shelf::Plan> plan;
    shelf::Entry entry;
    bool running = false;
};

// The plan for an entry: the reversal of an undo entry is a redo, of any other an undo. Nothing for
// an open entry that a living owner is still carrying out: its execution is still changing the
// disk the plan would be computed against.
talcite::Promise<std::optional<shelf::Plan>> reversal(const shelf::History& history, const shelf::Entry& one) {
    const bool again = one.cause == shelf::Cause::undo;

    talcite::Promise<bool> busy = one.finished ? talcite::ready(false) : history.running(one.number);

    return std::move(busy).then([history, one, again](bool running) -> talcite::Promise<std::optional<shelf::Plan>> {
        if (running) return talcite::ready(std::optional<shelf::Plan>{});

        return shelf::reversed(history, one).then([again](shelf::Plan made) {
            if (again) made.cause = shelf::Cause::redo;

            return std::optional<shelf::Plan>{std::move(made)};
        });
    });
}

// Goes through the candidates in turn and takes the first whose plan has something to show. An
// entry that is already fully undone gives an "all in order" plan, and the search goes on. An entry
// still being carried out stops the search: it is the newest of what is left, and passing it over
// would undo something older behind its back.
talcite::Promise<Sought> hunted(shelf::History history, std::shared_ptr<const std::vector<shelf::Entry>> list,
                                std::shared_ptr<const std::vector<std::size_t>> order, std::size_t at) {
    if (at >= order->size()) return talcite::ready(Sought{true, std::nullopt, {}});

    const shelf::Entry one = (*list)[(*order)[at]];

    return reversal(history, one).then([history, list, order, at, one](std::optional<shelf::Plan> plan) -> talcite::Promise<Sought> {
        if (!plan) return talcite::ready(Sought{true, std::nullopt, one, true});

        if (worth(*plan)) return talcite::ready(Sought{true, std::move(*plan), one});

        return hunted(history, list, order, at + 1);
    });
}

// The candidates, newest first. Undo takes actions (tidying up, drop-ins and redos) and skips undos
// (a second Ctrl+Z does not redo) and changes from outside twa (they have no reversal). Redo takes
// only the undos at the tail of the history, those made after the last action, as in an editor: a
// new action cuts off the branch of redos. It skips redos, because a redone undo has an empty plan,
// and undoing a redo is already Ctrl+Z.
std::vector<std::size_t> candidates(const std::vector<shelf::Entry>& list, bool again) {
    std::vector<std::size_t> made;

    std::size_t floor = 0;

    if (again)
        for (std::size_t at = list.size(); at > 0; --at)
            if (list[at - 1].cause == shelf::Cause::tidy || list[at - 1].cause == shelf::Cause::drop) {
                floor = at;

                break;
            }

    for (std::size_t at = list.size(); at > floor; --at) {
        const shelf::Cause cause = list[at - 1].cause;

        if (again ? cause == shelf::Cause::undo
                  : cause == shelf::Cause::tidy || cause == shelf::Cause::drop || cause == shelf::Cause::redo)
            made.push_back(at - 1);
    }

    return made;
}

// The root of a library and its entries; an empty root means there is no library.
using Chronicled = std::pair<std::filesystem::path, std::vector<shelf::Entry>>;

// Going back to the state after an entry: the later entries are undone one by one, newest first,
// each with an entry of its own.
struct Walk {
    shelf::History history;
    std::vector<shelf::Entry> later;
    std::size_t at = 0;
    std::shared_ptr<shelf::Tally> tally;
    std::weak_ptr<talcite::ui::Span> said;
    std::optional<std::pair<std::uint64_t, std::filesystem::path>> stopped;
    bool altered = false;
    std::chrono::days keep{0};
    std::optional<std::uint64_t> running{};
};

// Undoes the next later entry and goes on with the rest, until all are done, the run is halted, or
// a clash or a file changed since the entry stops it (`stopped`, with `altered` for the latter), or
// an entry still being carried out (`running`).
talcite::Promise<void> walked(const std::shared_ptr<Walk>& walk) {
    if (walk->at >= walk->later.size() || walk->tally->halted.load()) return talcite::ready();

    const shelf::Entry one = walk->later[walk->at];

    return reversal(walk->history, one).here().then([walk, one](std::optional<shelf::Plan> got) -> talcite::Promise<void> {
        if (!got) {
            walk->running = one.number;

            return talcite::ready();
        }

        shelf::Plan plan = std::move(*got);

        if (const auto kept = walk->said.lock())
            kept->text(filled(Lang::instance().get("history", "returning"),
                              {std::to_string(walk->at + 1), std::to_string(walk->later.size())}));

        // A clash stops the chain before running: further undos would stand on uncertain ground.
        // So does a file changed since the entry: the chain has no window in which to ask about it.
        for (const shelf::Placement& placement : plan.placements)
            if (placement.standing == shelf::Standing::clashing || placement.standing == shelf::Standing::doubtful) {
                walk->stopped = std::pair{one.number, placement.standing == shelf::Standing::clashing ? placement.to : placement.from};
                walk->altered = placement.standing == shelf::Standing::doubtful;

                return talcite::ready();
            }

        if (!worth(plan)) {
            ++walk->at;

            return walked(walk);
        }

        // The next entry is computed on the loop: `here` in `walked` needs its thread. An entry
        // interrupted midway does not count as undone.
        return shelf::carried(walk->history, std::move(plan), walk->tally, {}, walk->keep)
            .here()
            .then([walk](const std::optional<shelf::Entry>&) {
                if (!walk->tally->halted.load()) ++walk->at;

                return walked(walk);
            });
    });
}

// A window for the time a library is being looked through: with a few thousand items the plan
// takes seconds, and Cancel stops it (`stop`) instead of waiting for a result nobody wants any more.
// Esc stops it as Cancel does: a window that only hid would leave the plan running, and its next
// window would come up later by itself.
template <typename Stop>
std::shared_ptr<Hooked<talcite::ui::Message>> waiting_on(const std::string& title, const std::string& text, Stop stop) {
    const auto made = std::make_shared<Hooked<talcite::ui::Message>>(title, text, unboxed);
    const std::weak_ptr<talcite::ui::Message> weak = made;

    made->keep(buttoned(*made, "cancel")->on<talcite::ui::PickEvent>([stop, weak](talcite::ui::PickEvent&) {
        stop();

        if (const auto kept = weak.lock()) kept->close();

        return true;
    }));

    made->keep(made->on<talcite::ui::KeyEvent>([stop, weak](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::escape) return false;

        stop();

        if (const auto kept = weak.lock()) kept->close();

        return true;
    }));

    return made;
}

// The item of a library's plan that an entry of a panel stands for (`relative` to the root): the
// item one of whose places is the entry or holds it (a film folder holds its video; another version
// of a loose film, a season pack and a loose episode are places of their film or series, as the lens
// marks them), else the one item that has a place inside the entry (an artist's folder with a single
// album). A folder holding several items (a bag of films, an artist with albums) names none of them,
// and says so (`several`), since the entry does not tell which one is meant.
struct Spotted {
    std::optional<std::size_t> item;
    bool several = false;
};

// The places of an item, as the lens gives them rows: where it is, its other versions and the parts
// that lie elsewhere.
std::vector<std::filesystem::path> places_of(const shelf::Placement& one) {
    std::vector<std::filesystem::path> made{one.from};

    made.insert(made.end(), one.along.begin(), one.along.end());

    for (const shelf::Part& part : one.parts)
        if (part.from != one.from) made.push_back(part.from);

    return made;
}

// Finds the item of the plan for the entry, as `Spotted` says.
Spotted spotted(const shelf::Plan& plan, const std::filesystem::path& relative) {
    Spotted made;
    std::size_t inside = 0;

    for (std::size_t at = 0; at < plan.placements.size(); ++at) {
        bool holds = false;

        for (const std::filesystem::path& place : places_of(plan.placements[at])) {
            if (within(relative, place)) return Spotted{at};

            holds = holds || within(place, relative);
        }

        if (holds && inside++ == 0) made.item = at;
    }

    if (inside > 1) return Spotted{std::nullopt, true};

    return made;
}

// What an item is known as, for the fields of Recognize as...: the candidate it follows, else what
// the disk says, else its name (a file's without the extension, a folder's whole, since a folder
// name like "Mr. Robot" has no extension to drop).
shelf::Identity known_as(const shelf::Placement& one) {
    if (one.chosen && *one.chosen < one.candidates.size()) return one.candidates[*one.chosen].candidate.card.identity;

    if (one.recognition) return one.recognition->identity;

    shelf::Identity made;

    const shelf::Media kind = shelf::media(one.from);

    made.title = talcite::fs::to_string(kind == shelf::Media::video || kind == shelf::Media::audio ? one.from.stem() : one.from.filename());

    return made;
}

// How a library tidies up: by itself for the certain items, or always through the plan window. The
// library's own setting first, then the program's.
shelf::Tidy way_of(const Settings& settings, const shelf::Library& on) {
    const std::optional<shelf::Tidy> told = shelf::tidy(settings.get<std::string>("shelf", "tidy"));

    return on.tidy.value_or(told.value_or(shelf::Tidy::plan));
}

}

// The list of the realm's sources in `metadata`: `films` for films and series, `music` for music.
// Books have no list, because there is no source yet that knows them.
std::string_view listed_in(shelf::Realm realm) {
    switch (realm) {
        case shelf::Realm::film: return "films";
        case shelf::Realm::music: return "music";
        case shelf::Realm::book: return {};
    }

    return {};
}

// Whether a source knows any kind of the realm; the options page offers only such sources in the
// realm's list.
bool serves(const shelf::Source& one, shelf::Realm realm) {
    for (int at = 0; at <= static_cast<int>(shelf::Kind::cycle); ++at) {
        const auto kind = static_cast<shelf::Kind>(at);

        if (shelf::has(shelf::kinds(realm), kind) && one.suits(kind)) return true;
    }

    return false;
}

// The search in the sources, from the current settings, built anew at every tidying up and every
// opening of a card, so a change in the options works at once. The number of results keeps within
// the limits of the options page even when the file was edited by hand.
//
// The sources come from the realm's list, in its order: only those the person named, and each only
// once; names the program does not know are dropped. An empty list means "nowhere", and the network
// stays untouched.
shelf::Search searched(const Settings& settings, const std::vector<talcite::Seam<shelf::Source>>& sources,
                       shelf::Realm realm) {
    shelf::Search made;

    const std::string_view list = listed_in(realm);

    const std::vector<std::string> names =
        list.empty() ? std::vector<std::string>{} : settings.get<std::vector<std::string>>("metadata", std::string{list});

    for (const std::string& name : names) {
        const auto found = std::find_if(sources.begin(), sources.end(), [&name](const talcite::Seam<shelf::Source>& one) {
            return one.provider().id() == name;
        });

        const bool twice = std::any_of(made.sources.begin(), made.sources.end(), [&name](const talcite::Seam<shelf::Source>& one) {
            return one.provider().id() == name;
        });

        if (found != sources.end() && !twice) made.sources.push_back(*found);
    }

    made.tongue = shelf::Tongue{Lang::spoken(settings.get<std::string>("metadata", "language")),
                                Lang::spoken(settings.get<std::string>("metadata", "fallback"))};
    made.most = static_cast<std::size_t>(std::clamp(settings.get<int>("metadata", "results"), 1, 50));

    return made;
}

// A library from recognition, without a window: the film realm, the layout from the guess (neutral
// without NFO), `.twa` on the disk, and after it an entry in the list of libraries in the settings.
// Shared by Alt+U on a directory outside a library and by `shelf.recognize` set to auto on
// entering. Runs on the loop, because it writes the settings. Nobody chose the layout, so the
// library counts as new (`fresh_`) until its first plan is carried out: its plan window offers
// the other layouts in the meantime.
talcite::Promise<shelf::Library> Panels::established(std::filesystem::path where, shelf::Inspection guess) {
    const codecs::Json json = codecs::json();

    const shelf::Library made{.root = where,
                              .layout = guess.layout.value_or(shelf::Layout::neutral),
                              .realm = guess.realm.value_or(shelf::Realm::film)};

    const talcite::SharedPromise<void> written =
        after_library_writes().then([made, json] { return shelf::founded(made, json); }).share();

    library_written(written);

    // Into the list of known roots only after founding: a root where `.twa` failed (a read-only
    // medium) does not stay on the list and does not come back on every visit.
    return written.view().here().then([this, made] {
        std::vector<shelf::Library> list = libraries(settings_);

        std::erase_if(list, [&made](const shelf::Library& one) { return same(one.root, made.root); });

        list.push_back(made);

        set_libraries(settings_, list);
        Menus::stored(*this);

        fresh_.insert(made.root);

        return made;
    });
}

// Tidy up for the active panel.
void Panels::open_tidy() {
    // On "This computer" there is no library under the panel, and an empty path would look for one
    // from the program's current directory.
    if (active_->computer()) return;

    open_tidy(active_->where());
}

// Tidy up for a folder: finds or founds the library, plans on the pool behind a waiting window,
// then matches and opens the plan window.
void Panels::open_tidy(std::filesystem::path where) {
    const Lang& said = Lang::instance();
    const codecs::Readers readers = readers_;
    const codecs::Xml xml = readers_.xml;
    const codecs::Json json = codecs::json();

    const std::string title = filled(said.get("plan", "title"), {talcite::fs::to_string(where.filename())});

    tidying_.reset();

    const std::shared_ptr<talcite::ui::Message> waiting = waiting_on(title, said.get("plan", "planning"), [this] { tidying_.reset(); });
    const std::weak_ptr<talcite::ui::Message> weak = waiting;

    modals_->open(waiting);

    const auto shut = [weak] {
        if (const auto kept = weak.lock()) kept->close();
    };

    // The window with the matching progress bar, when it is up; the end of matching or a failure
    // closes it.
    const auto matching = std::make_shared<std::weak_ptr<talcite::ui::Form>>();

    tidying_.emplace(
        shelf::found(where, json)
            .here()
            .then([this, where, xml, json](std::optional<shelf::Library> on) -> talcite::Promise<std::optional<shelf::Library>> {
                if (on.has_value()) return talcite::ready(std::move(on));

                return talcite::fs::list(where)
                    .then([where, xml](std::vector<talcite::fs::Entry>) { return shelf::inspected(where, xml); })
                    .here()
                    .then([this, where](shelf::Inspection guess) -> talcite::Promise<std::optional<shelf::Library>> {
                        if (!guess.realm || !shelf::tidies(*guess.realm)) return talcite::ready(std::optional<shelf::Library>{});

                        return established(where, guess).then([](shelf::Library made) { return std::optional{made}; });
                    });
            })
            .then([readers](std::optional<shelf::Library> on) -> talcite::Promise<std::optional<shelf::Plan>> {
                if (!on.has_value() || !shelf::tidies(on->realm)) return talcite::ready(std::optional<shelf::Plan>{});

                return shelf::planned(*on, readers).then([](shelf::Plan made) { return std::optional{std::move(made)}; });
            })
            .here()
            .then([this, shut, matching, title](std::optional<shelf::Plan> made) -> talcite::Promise<void> {
                shut();

                if (!made.has_value()) {
                    (void)noted(*modals_, title, Lang::instance().get("plan", "films"), nullptr);

                    return talcite::ready();
                }

                return assessed(std::move(*made), title, matching);
            })
            .recover([this, shut, matching](const std::exception& why) {
                if (const auto kept = matching->lock()) kept->close();

                shut();

                failed(*modals_, why.what());
            }));
}

// Recognize as... for the entry under the cursor of the active panel: the library is planned on
// the pool behind a waiting window, from the matching memory and without the network, as the lens
// plans it (`shelf::reckoned`), and the item the entry stands for (`spotted`) gets a small window
// (`IdentityDialog`) that names the item and asks what it is, filled with what it is known as
// (`known_as`); after OK the plan of that one item follows what was entered (`recognized`). It
// works on an entry of a film or music library; `..` and This computer have no item to recognize.
// A path where the plan has no item, or several, gets a message; so does an identical copy of
// another film, which has nothing to be recognized as, only the trash that tidying up offers.
void Panels::open_recognize() {
    if (active_->computer()) return;

    const std::size_t side = active_ == right_ ? 1 : 0;
    const std::optional<shelf::Library>& on = shelves_[side];
    const talcite::fs::Entry* held = active_->current();

    if (!on.has_value() || !shelf::tidies(on->realm)) {
        tell(side, Lang::instance().get("identity", "outside"));

        return;
    }

    if (held == nullptr || held->where.parent_path() != active_->where() || !within(held->where, on->root)) return;

    const Lang& said = Lang::instance();
    const shelf::Library library = *on;

    const std::string title = filled(said.get("plan", "title"), {talcite::fs::to_string(library.root.filename())});
    const std::string name = talcite::fs::to_string(held->where.filename());
    const std::filesystem::path relative = held->where.lexically_relative(library.root);

    tidying_.reset();

    const std::shared_ptr<talcite::ui::Message> waiting = waiting_on(title, said.get("plan", "planning"), [this] { tidying_.reset(); });
    const std::weak_ptr<talcite::ui::Message> weak = waiting;

    modals_->open(waiting);

    const auto shut = [weak] {
        if (const auto kept = weak.lock()) kept->close();
    };

    tidying_.emplace(
        shelf::reckoned(library, readers_, searched(settings_, sources_, library.realm), codecs::json())
            .here()
            .then([this, shut, title, name, relative](shelf::Plan made) {
                shut();

                const Lang& said = Lang::instance();
                const Spotted found = spotted(made, relative);

                if (!found.item) {
                    (void)noted(*modals_, title, filled(said.get("identity", found.several ? "several" : "nothing"), {name}), nullptr);

                    return;
                }

                shelf::Placement one = std::move(made.placements[*found.item]);

                if (one.twin) {
                    (void)noted(*modals_, title,
                                filled(said.get("identity", "twin"), {talcite::fs::to_string(one.from), talcite::fs::to_string(*one.twin)}),
                                nullptr);

                    return;
                }

                const shelf::Identity given = known_as(one);
                const std::string item = talcite::fs::to_string(one.from);

                made.placements = {std::move(one)};
                made.clashes.clear();

                const auto plan = std::make_shared<shelf::Plan>(std::move(made));
                const auto asked = std::make_shared<IdentityDialog>(item, plan->library.realm, given);
                const std::weak_ptr<IdentityDialog> dialog = asked;

                asked->keep(asked->on<talcite::ui::CloseEvent>([this, dialog, plan](talcite::ui::CloseEvent&) {
                    if (const auto kept = dialog.lock(); kept && kept->changed()) recognized(std::move(*plan), kept->value());

                    return false;
                }));

                modals_->open(asked);
            })
            .recover([this, shut](const std::exception& why) {
                shut();

                failed(*modals_, why.what());
            }));
}

// The plan of one item (`plan`, which holds only it), following what was entered for it: a
// candidate by hand made of `identity` (`shelf::handmade`) joins the candidates the item has, or
// stands where the same entry already does, and is chosen (`shelf::chosen`, on the pool), so the
// item's place, its steps and its clashes with what stands on the disk are those of the entry. The
// plan window then shows where the item goes, and Carry out takes it there and remembers the entry
// in the matching memory, as after an entry in the plan window, together with the candidates the
// memory held for the item. Planning without the network reads the memory only for the items that
// wait for a decision, so an item in any other state is first matched alone, from the memory and
// without the network: being recognized anew, it waits for a decision now.
// What the other items of the library would do is not in this plan, so it does not warn of an item
// that a later tidying up would send to the same place; that one then finds the place taken.
void Panels::recognized(shelf::Plan plan, shelf::Identity identity) {
    if (plan.placements.size() != 1) return;

    shelf::Placement& one = plan.placements.front();

    const bool asks = one.standing != shelf::Standing::doubtful && one.recognition && !one.twin && !one.rival;

    if (asks) one.standing = shelf::Standing::doubtful;

    shelf::Search search = searched(settings_, sources_, plan.library.realm);

    search.offline = true;

    talcite::Promise<shelf::Plan> recalled =
        asks ? shelf::matched(std::move(plan), std::move(search), codecs::json()) : talcite::ready(std::move(plan));

    // The entry joins the candidates the item has, or stands where the same entry already does,
    // and is chosen.
    const auto entered = [by_hand = shelf::handmade(std::move(identity))](shelf::Plan known) {
        shelf::Placement& item = known.placements.front();

        const auto same = std::find_if(item.candidates.begin(), item.candidates.end(),
                                       [&by_hand](const shelf::Ranked& each) { return keyed(each.candidate) == keyed(by_hand); });

        const auto at = static_cast<std::size_t>(same - item.candidates.begin());

        if (same == item.candidates.end()) item.candidates.push_back(shelf::Ranked{by_hand, 1.0});

        return shelf::chosen(std::move(known), 0, at);
    };

    tidying_.reset();

    tidying_.emplace(std::move(recalled)
                         .then(entered)
                         .here()
                         .then([this](shelf::Plan chosen) { offered(std::move(chosen), {}); })
                         .recover([this](const std::exception& why) { failed(*modals_, why.what()); }));
}

// Matching in the sources, then the plan window, shared by tidying up and drop-in. The items to
// confirm go to the sources; the plan window comes up at once with the plan as it stands and a bar
// telling how many answers have come. Abort lets go of the questions in flight and the window
// shows the plan with what has arrived. Tidying up whose certain items go by themselves does not
// know before the answers whether a window is wanted at all, so it waits in a window with a bar of
// its own. Without sources there are no questions, only the memory of choices from
// .twa/matches.json (tidying up), so there is no bar either. A plan with no items to confirm goes
// to the window at once. A drop-in gets its own window title.
talcite::Promise<void> Panels::assessed(shelf::Plan plan, std::string title,
                                        std::shared_ptr<std::weak_ptr<talcite::ui::Form>> shown,
                                        std::vector<std::filesystem::path> these) {
    std::string named = plan.cause == shelf::Cause::drop ? title : std::string{};

    const bool doubtful = std::any_of(plan.placements.begin(), plan.placements.end(),
                                      [](const shelf::Placement& one) { return one.standing == shelf::Standing::doubtful; });

    if (!doubtful) {
        decided(std::move(plan), std::move(named), std::move(these));

        return talcite::ready();
    }

    const Lang& said = Lang::instance();

    const auto tally = std::make_shared<shelf::Tally>();

    shelf::Search search = searched(settings_, sources_, plan.library.realm);

    // The film files tell their running time through the same reader as the tags.
    search.meta = readers_.meta;

    // The plan window comes up at once and shows the answers coming in, unless the certain items
    // go by themselves after matching, without the window.
    if (!search.sources.empty() && !(plan.cause == shelf::Cause::tidy && way_of(settings_, plan.library) == shelf::Tidy::certain)) {
        const auto dialog = windowed(plan, named);
        const std::weak_ptr<PlanDialog> held = dialog;

        dialog->matching(tally);
        modals_->open(dialog);

        *shown = dialog;

        return shelf::matched(std::move(plan), std::move(search), codecs::json(), tally)
            .here()
            .then([this, held, these](shelf::Plan got) {
                const auto kept = held.lock();

                if (!kept) return;

                kept->matched(std::move(got));
                furnished(*kept, these);
            });
    }

    if (!search.sources.empty()) {
        const auto progress = std::make_shared<Hooked<talcite::ui::Form>>(title);

        progress->body()->children().add(std::make_shared<Counted>(tally, "matching"));
        progress->body()->children().add(std::make_shared<Tallied>(50, tally));

        const auto halt = progress->buttons().add(said.get("dialog", "abort", "text"));

        if (std::size_t at = 0; !said.get("dialog", "abort", "key").empty())
            halt->keys().add(talcite::ui::Key{talcite::utf8::decode(said.get("dialog", "abort", "key"), at)});

        progress->keep(halt->on<talcite::ui::PickEvent>([tally](talcite::ui::PickEvent&) {
            tally->halt();

            return true;
        }));

        // Esc is Abort here too: the items matched so far stay, the rest keep their names.
        progress->keep(progress->on<talcite::ui::KeyEvent>([tally](talcite::ui::KeyEvent& what) {
            if (what.key().code() != talcite::ui::Code::escape) return false;

            tally->halt();

            return true;
        }));

        modals_->open(progress);

        *shown = progress;
    }

    return shelf::matched(std::move(plan), std::move(search), codecs::json(), tally)
        .here()
        .then([this, shown, named, these](shelf::Plan got) {
            if (const auto kept = shown->lock()) kept->close();

            decided(std::move(got), named, these);
        });
}

// F5 and F6 into a library. When the `shelf.drop` setting says "put in place", the target is a
// directory in a film library, and no source lies in that library, a drop-in with a plan takes the
// place of copying. In every other case, and at any obstacle in recognizing the target, the
// ordinary queue. The pool tells whether the target is a directory and whether it lies in a
// library.
void Panels::delivered(std::vector<std::filesystem::path> these, std::filesystem::path to, bool moving) {
    const Batch::Action action = moving ? Batch::Action::move : Batch::Action::copy;
    const std::shared_ptr<Panel> from = active_;

    if (these.empty() || settings_.get<std::string>("shelf", "drop") != "place") {
        Batch::start(*this, action, std::move(these), std::move(to), from);

        return;
    }

    const codecs::Json json = codecs::json();

    tend(talcite::fs::kind(to)
             .then([to, json](talcite::fs::Kind kind) -> talcite::Promise<std::optional<shelf::Library>> {
                 if (kind != talcite::fs::Kind::folder) return talcite::ready(std::optional<shelf::Library>{});

                 return shelf::found(to, json);
             })
             .here()
             .then([this, these, to, moving, action, from](std::optional<shelf::Library> on) {
                 const bool outside =
                     on.has_value() && std::none_of(these.begin(), these.end(), [&on](const std::filesystem::path& one) {
                         return within(one, on->root);
                     });

                 if (!outside || !shelf::tidies(on->realm)) {
                     Batch::start(*this, action, these, to, from);

                     return;
                 }

                 open_drop(*on, these, to, moving);
             })
             .recover([this, these, to, action, from](const std::exception&) {
                 Batch::start(*this, action, these, to, from);
             }),
         {});
}

// The drop-in plan on the pool, with a window for the time it looks through, then matching and the
// plan window. The plan window has an extra Plain copy button (`offered`): a way out to the
// ordinary queue at any trouble.
void Panels::open_drop(shelf::Library on, std::vector<std::filesystem::path> these, std::filesystem::path into,
                       bool moving) {
    const Lang& said = Lang::instance();

    const std::string title = filled(said.get("drop", "title"), {talcite::fs::to_string(on.root.filename())});

    // A new drop-in replaces the one still being planned, its window too: a cancelled one does not
    // close it by itself (cancelling can also mean the end of the screen), and its Cancel would
    // break off the new one.
    if (const auto old = drop_note_.lock()) old->close();

    dropping_.reset();

    const std::shared_ptr<talcite::ui::Message> waiting = waiting_on(title, said.get("drop", "planning"), [this] { dropping_.reset(); });
    const std::weak_ptr<talcite::ui::Message> weak = waiting;

    drop_note_ = waiting;

    modals_->open(waiting);

    const auto matching = std::make_shared<std::weak_ptr<talcite::ui::Form>>();

    dropping_.emplace(shelf::dropped(on, these, into, moving, readers_)
                          .here()
                          .then([this, weak, matching, title, these](shelf::Plan made) {
                              if (const auto kept = weak.lock()) kept->close();

                              return assessed(std::move(made), title, matching, these);
                          })
                          .recover([this, weak, matching](const std::exception& why) {
                              if (const auto kept = matching->lock()) kept->close();

                              if (const auto kept = weak.lock()) kept->close();

                              failed(*modals_, why.what());
                          }));
}

// Runs the chosen plan, in the plan window that chose it (`host`) when there is one. A drop-in first
// checks that the library has room for what it brings, with shelf.least_room megabytes left free
// (`shelf::roomed`): a disk filled to the last byte breaks the copy of a film halfway and leaves the
// system without room. Without room the window that chose, or a message, says how much is missing
// and nothing starts.
void Panels::carry(shelf::Plan plan, std::size_t undecided, std::weak_ptr<PlanDialog> host) {
    if (plan.cause != shelf::Cause::drop) {
        carried_out(std::move(plan), undecided, std::move(host));

        return;
    }

    const auto least = static_cast<std::uintmax_t>(std::max(settings_.get<int>("shelf", "least_room"), 0));
    const auto checked = std::make_shared<shelf::Plan>(plan);

    tend(shelf::roomed(std::move(plan), least << 20).here().then([this, checked, undecided, host](std::optional<shelf::Shortage> shortage) {
        if (!shortage) {
            carried_out(std::move(*checked), undecided, host);

            return;
        }

        const std::string text = filled(Lang::instance().get("drop", "room"),
                                        {spoken(shortage->needed), spoken(shortage->free), spoken(shortage->kept)});

        // The plan window that chose tells it in place of the result; without one, a message.
        if (const auto shown = host.lock()) shown->finished(text);
        else failed(*modals_, text);
    }),
         {});
}

// Carries out the chosen plan: the pool moves, a bar shows how much is left (in the plan window that
// chose, or in a window of its own), and Abort finishes after the current item; the history entry
// then tells what managed to happen. At the end the result, in the same window or a message, and the
// panels on the library are read again: one standing at the root stays, one standing deeper goes
// back to the root, because its directory may just have been renamed.
void Panels::carried_out(shelf::Plan plan, std::size_t undecided, std::weak_ptr<PlanDialog> host) {
    const Lang& said = Lang::instance();
    const codecs::Json json = codecs::json();

    const std::filesystem::path root = plan.library.root;
    const shelf::Cause cause = plan.cause;
    const char* titled = cause == shelf::Cause::tidy ? "plan" : cause == shelf::Cause::drop ? "drop" : "history";

    // The first plan carried out settles a library founded by twa itself, with the window or without
    // it (`fresh_`).
    if (cause == shelf::Cause::tidy) fresh_.erase(root);
    const std::string title = filled(said.get(titled, "title"), {talcite::fs::to_string(root.filename())});

    // After a drop-in the panel the person dropped from is read again without marks: after F6 what
    // was moved is no longer there.
    std::filesystem::path source;

    if (cause == shelf::Cause::drop && !plan.placements.empty()) source = plan.placements.front().from.parent_path();

    const auto tally = std::make_shared<shelf::Tally>();

    // Descriptions and posters before the moves: only when tidying up or dropping in, and only when
    // some item writes an NFO or wants a poster. Also without sources, because a candidate may have
    // come from the matching memory, and then the message says the NFO was written without details.
    // One progress bar for both stages; Abort in the first one carries out nothing.
    const bool readying =
        (cause == shelf::Cause::tidy || cause == shelf::Cause::drop) &&
        std::any_of(plan.placements.begin(), plan.placements.end(), [](const shelf::Placement& one) {
            return one.pictured || std::any_of(one.steps.begin(), one.steps.end(), [](const shelf::Step& step) {
                       return std::holds_alternative<shelf::Wrote>(step);
                   });
        });

    const auto over = std::make_shared<std::atomic<bool>>(!readying);

    // With music the picture is a cover, not a poster: the same sentences with another word.
    const bool covered = plan.library.realm == shelf::Realm::music;

    // The plan window that chose shows the progress itself; without one a window with a bar does.
    std::shared_ptr<Hooked<talcite::ui::Form>> progress;

    if (const auto shown = host.lock()) {
        shown->running(tally, over);
    } else {
        progress = std::make_shared<Hooked<talcite::ui::Form>>(title);

        progress->body()->children().add(
            std::make_shared<Counted>(tally, covered ? "covering" : "readying", over, said.get(branch(cause), "carrying")));
        progress->body()->children().add(std::make_shared<Tallied>(50, tally));

        const auto halt = progress->buttons().add(said.get("dialog", "abort", "text"));

        if (std::size_t at = 0; !said.get("dialog", "abort", "key").empty())
            halt->keys().add(talcite::ui::Key{talcite::utf8::decode(said.get("dialog", "abort", "key"), at)});

        progress->keep(halt->on<talcite::ui::PickEvent>([tally](talcite::ui::PickEvent&) {
            tally->halt();

            return true;
        }));

        // Esc is Abort here too: the window stays until the item being carried out stops.
        progress->keep(progress->on<talcite::ui::KeyEvent>([tally](talcite::ui::KeyEvent& what) {
            if (what.key().code() != talcite::ui::Code::escape) return false;

            tally->halt();

            return true;
        }));

        modals_->open(progress);
    }

    const std::weak_ptr<talcite::ui::Form> weak = progress;

    carrying_.reset();

    const auto ready = std::make_shared<shelf::Plan>();

    shelf::Search search = searched(settings_, sources_, plan.library.realm);

    talcite::Promise<shelf::Plan> prepared =
        readying ? shelf::readied(std::move(plan), std::move(search), images_, tally) : talcite::ready(std::move(plan));

    carrying_.emplace(
        std::move(prepared)
            .then([over, ready, root, json, tally, xml = readers_.xml, keep = trash_period(settings_)](shelf::Plan made) {
                over->store(true);

                *ready = made;

                return shelf::carried(shelf::History{root, json}, std::move(made), tally, xml, keep);
            })
            .here()
            .then([this, weak, host, tally, root, title, cause, ready, readying, covered, source,
                   undecided](const std::optional<shelf::Entry>& entry) {
                const Lang& said = Lang::instance();

                if (const auto kept = weak.lock()) kept->close();

                const std::string done = std::to_string(tally->done.load());
                const std::string whole = std::to_string(tally->whole.load());

                const std::size_t all = tally->whole.load();

                std::string text = tally->halted.load() ? filled(said.counted(all, "plan", "halted"), {done, whole})
                                                        : filled(said.counted(all, branch(cause), "done"), {done, whole});

                // Without an entry nothing moved: there is nothing missed and nothing to undo.
                if (entry && !entry->missed.empty())
                    text += "\n" + filled(said.get("plan", "missed"), {std::to_string(entry->missed.size())});

                // What the sources did not give: details for the NFO (the NFO was written from the
                // search card) or a poster.
                if (readying && !tally->halted.load()) {
                    std::size_t undescribed = 0;
                    std::size_t unpostered = 0;

                    for (const shelf::Placement& one : ready->placements) {
                        const bool noting = std::any_of(one.steps.begin(), one.steps.end(), [](const shelf::Step& step) {
                            return std::holds_alternative<shelf::Wrote>(step);
                        });
                        const bool postered = std::any_of(one.steps.begin(), one.steps.end(), [](const shelf::Step& step) {
                            const auto* moved = std::get_if<shelf::Moved>(&step);

                            return moved != nullptr && shelf::inside_incoming(moved->from);
                        });

                        if (noting && !one.described) ++undescribed;
                        if (one.pictured && !postered) ++unpostered;
                    }

                    if (undescribed > 0) text += "\n" + filled(said.get("plan", "undescribed"), {std::to_string(undescribed)});
                    if (unpostered > 0) text += "\n" + filled(said.get("plan", covered ? "uncovered" : "unpostered"), {std::to_string(unpostered)});
                }

                // Certain ones by themselves: the message says how many wait, and Show opens the
                // plan window with the rest, computed without the network from the memory matching
                // has just written.
                const bool rest = undecided > 0 && !tally->halted.load();

                if (rest) text += "\n" + filled(said.get("rest", "waiting"), {std::to_string(undecided)});

                // The result in the plan window that chose, or in a message. Both offer what
                // follows from it: Show the rest, and undo right away, by the same road as Ctrl+Z,
                // through the plan window, only without looking for the entry.
                const bool undoable = (cause == shelf::Cause::tidy || cause == shelf::Cause::drop) && entry && !entry->steps.empty();
                const std::uint64_t number = entry ? entry->number : 0;

                const auto followed = [this, rest, undoable, root, number](auto& window) {
                    const std::weak_ptr<talcite::ui::Node> held = window.shared_from_this();

                    Hooks heard;

                    if (rest) {
                        const auto more = buttoned_as(window, "rest", "show");

                        heard.push_back(more->template on<talcite::ui::PickEvent>([this, held, root](talcite::ui::PickEvent&) {
                            if (const auto kept = std::dynamic_pointer_cast<talcite::ui::Modal>(held.lock())) kept->close();

                            remainder(root);

                            return true;
                        }));
                    }

                    if (undoable) {
                        const auto undo = buttoned_as(window, "history", "revert");

                        heard.push_back(undo->template on<talcite::ui::PickEvent>([this, held, root, number](talcite::ui::PickEvent&) {
                            if (const auto kept = std::dynamic_pointer_cast<talcite::ui::Modal>(held.lock())) kept->close();

                            undo_entry(root, number);

                            return true;
                        }));
                    }

                    return heard;
                };

                if (const auto shown = host.lock()) {
                    shown->finished(text);

                    for (talcite::ui::Hook& one : followed(*shown)) shown->keep_in_phase(std::move(one));
                } else {
                    const auto told = noted(*modals_, title, text, nullptr);

                    told->keep(followed(*told));
                }

                refreshed(*this, root);

                // Whoever waited for this plan (a mailbox that dropped into the library with it)
                // learns of it from the entry.
                if (entry) {
                    CarriedEvent what{root, *entry};

                    (void)trigger(what);
                }

                if (!source.empty()) {
                    Filter whole;

                    whole.pattern = "*";
                    whole.only = false;

                    for (const std::shared_ptr<Panel>& one : {left_, right_})
                        if (same(one->where(), source)) one->mark(whole, false);

                    revisit(source);
                }
            })
            .recover([this, weak, host](const std::exception& why) {
                if (const auto kept = weak.lock()) kept->close();

                if (const auto shown = host.lock()) {
                    shown->finished(why.what());

                    return;
                }

                failed(*modals_, why.what());
            }));
}

}

namespace twa::ui {

// The plan window for a plan (tidying up, drop-in, undo or redo), with a title when one is given.
// It stays open through the run: Carry out announces the choice (`ChosenEvent`), and the run shows
// its progress and its result in the same window. Tidying up and dropping in get a search from the
// current settings, so the items' choices can search; the person's choices go to the matching
// memory before the run, because the memory knows items by their present paths. A failed write of
// the memory does not hold up the run.
std::shared_ptr<PlanDialog> Panels::windowed(shelf::Plan plan, std::string title) {
    const bool tidying = plan.cause == shelf::Cause::tidy;
    const bool dropping = plan.cause == shelf::Cause::drop;

    std::optional<shelf::Search> search;

    if (tidying || dropping) search = searched(settings_, sources_, plan.library.realm);

    const auto dialog = std::make_shared<PlanDialog>(std::move(plan), std::move(search), images_);
    const std::weak_ptr<PlanDialog> held = dialog;

    if (!title.empty()) dialog->title(std::move(title));

    dialog->stays();

    // A library twa founded by itself shows as the first row of its plan, with the layouts as
    // choices. Another layout founds it anew and tidying up starts again with it, in that library
    // whichever panel is active by then; a library that cannot be written says why.
    if (tidying && fresh_.contains(dialog->plan().library.root)) {
        dialog->founded();

        dialog->keep(dialog->on<LaidEvent>([this, held](LaidEvent& what) {
            const auto kept = held.lock();

            if (!kept) return false;

            const shelf::Library was = kept->plan().library;

            shelf::Inspection guess;

            guess.realm = was.realm;
            guess.layout = what.layout();

            kept->close();

            tend(established(was.root, guess)
                     .here()
                     .then([this](const shelf::Library& made) { open_tidy(made.root); })
                     .recover([this](const std::exception& why) {
                         failed(*modals_, why.what());
                     }),
                 {});

            return true;
        }));
    }

    dialog->keep(dialog->on<ChosenEvent>([this, held, tidying](ChosenEvent&) {
        const auto kept = held.lock();

        if (!kept) return false;

        std::optional<shelf::Plan> chosen = kept->chosen();

        if (!chosen.has_value()) return false;

        if (!tidying) {
            carry(std::move(*chosen), 0, held);

            return true;
        }

        tend(shelf::memorized(kept->plan(), codecs::json())
                 .recover([](const std::exception&) {})
                 .here()
                 .then([this, held, chosen = std::move(*chosen)] { carry(chosen, 0, held); }),
             {});

        return true;
    }));

    return dialog;
}

// The buttons a plan window gets beside its own once the choosing begins. Enter the key...: when
// some source lacked a key, or the source did not accept it, a button closes the window and opens
// Options right on the Keys page; a plan without a key knows no more than the names on the disk
// anyway, so after entering the key tidying up starts again. Plain copy, in a drop-in: back to the
// ordinary queue with what the person pointed at (`these`) and the same target.
void Panels::furnished(PlanDialog& dialog, std::vector<std::filesystem::path> these) {
    const std::weak_ptr<PlanDialog> held = std::static_pointer_cast<PlanDialog>(dialog.shared_from_this());
    const shelf::Plan& plan = dialog.plan();

    const bool keyless = std::any_of(plan.hitches.begin(), plan.hitches.end(), [](const shelf::Hitch& one) {
        return one.why == shelf::SourceTrouble::Why::keyless || one.why == shelf::SourceTrouble::Why::refused;
    });

    if (keyless) {
        const std::shared_ptr<talcite::ui::Button> keyed = buttoned_as(dialog, "plan", "keyed");

        dialog.keep_in_phase(keyed->on<talcite::ui::PickEvent>([this, held](talcite::ui::PickEvent&) {
            if (const auto kept = held.lock()) kept->close();

            open_options("keys");

            return true;
        }));
    }

    if (plan.cause == shelf::Cause::drop) {
        const std::filesystem::path into = plan.library.root / plan.into;
        const bool moving = plan.moving;
        const std::shared_ptr<talcite::ui::Button> plain = buttoned_as(dialog, "drop", "plain");

        dialog.keep_in_phase(plain->on<talcite::ui::PickEvent>([this, held, these, into, moving](talcite::ui::PickEvent&) {
            if (const auto kept = held.lock()) kept->close();

            Batch::start(*this, moving ? Batch::Action::move : Batch::Action::copy, these, into);

            return true;
        }));
    }
}

// The plan window for a ready plan, with its buttons, on the screen.
void Panels::offered(shelf::Plan plan, std::string title, std::vector<std::filesystem::path> these) {
    const auto dialog = windowed(std::move(plan), std::move(title));

    furnished(*dialog, std::move(these));

    modals_->open(dialog);
}

// Certain ones by themselves. Tidying up with `certain` (from the library, or without its own
// exception from `shelf.tidy`) does not open the plan window when there is something to carry out:
// the certain items go at once, since `carried` carries out only certain ones anyway, and the rest
// waits for Show in the message. The memory need not be written: there were no choices by the
// person, and matching wrote the answers of the sources. The first time on a library there is a
// question (`Unshown`); "Don't ask again for this library" goes to library.json as `trusted`, by
// the same road as a write from the library window, and the run waits for the write. Drop-ins,
// undos and plans without certain items get the plan window.
void Panels::decided(shelf::Plan plan, std::string title, std::vector<std::filesystem::path> these) {
    const shelf::Tidy way = way_of(settings_, plan.library);

    const std::size_t sure = shelf::certain(plan);

    if (plan.cause != shelf::Cause::tidy || way != shelf::Tidy::certain || sure == 0) {
        offered(std::move(plan), std::move(title), std::move(these));

        return;
    }

    const std::size_t rest = shelf::undecided(plan);

    if (plan.library.trusted) {
        carry(std::move(plan), rest);

        return;
    }

    const Lang& said = Lang::instance();

    const auto asked = std::make_shared<Unshown>(
        filled(said.get("plan", "title"), {talcite::fs::to_string(plan.library.root.filename())}), sure);
    const std::weak_ptr<Unshown> weak = asked;
    const auto held = std::make_shared<shelf::Plan>(std::move(plan));

    asked->keep(asked->on<talcite::ui::CloseEvent>([this, weak, held, rest](talcite::ui::CloseEvent&) {
        const auto kept = weak.lock();

        if (!kept || !kept->answer()) return false;

        if (!*kept->answer()) {
            offered(*held, {});

            return false;
        }

        if (!kept->never()) {
            carry(*held, rest);

            return false;
        }

        shelf::Library trusted = held->library;

        trusted.trusted = true;

        const talcite::SharedPromise<void> written =
            after_library_writes().then([trusted, json = codecs::json()] { return shelf::founded(trusted, json); }).share();

        library_written(written);

        tend(written.view().recover([](const std::exception&) {}).here().then([this, held, rest] { carry(*held, rest); }), {});

        return false;
    }));

    modals_->open(asked);
}

// Show after tidying up without the plan: the plan window with what is left, computed like the
// lens, without the network, because the memory already has the answers of the sources. The
// candidates in the window can still be searched, as with any plan.
void Panels::remainder(std::filesystem::path root) {
    const codecs::Json json = codecs::json();

    // Only the library on the disk knows the realm, and the settings are read on the loop, so the
    // search for every realm is built here, and the pool takes the one that fits.
    std::map<shelf::Realm, shelf::Search> searches;

    for (const shelf::Realm one : shelf::realms()) searches.emplace(one, searched(settings_, sources_, one));

    tidying_.reset();

    tidying_.emplace(
        shelf::found(root, json)
            .then([readers = readers_, searches = std::move(searches), json](
                      std::optional<shelf::Library> on) -> talcite::Promise<std::optional<shelf::Plan>> {
                if (!on.has_value()) return talcite::ready(std::optional<shelf::Plan>{});

                return shelf::reckoned(*on, readers, searches.at(on->realm), json).then([](shelf::Plan made) { return std::optional{std::move(made)}; });
            })
            .here()
            .then([this](std::optional<shelf::Plan> made) {
                if (made.has_value()) offered(std::move(*made), {});
            })
            .recover([this](const std::exception& why) {
                failed(*modals_, why.what());
            }));
}

// Ctrl+Z: undoes the latest action in the library under the active panel.
void Panels::undo_library() { retraced(false); }

// Ctrl+Y: redoes the latest undo in the library under the active panel.
void Panels::redo_library() { retraced(true); }

// Ctrl+Z and Ctrl+Y: the library under the active panel, its entries, and the first candidate whose
// plan has something to show (`candidates`, `hunted`). The plan window always comes, with a title
// saying which entry and from when, because Ctrl+Z out of habit can hit a tidying up from a week
// ago. Outside a library the key does nothing; in a library with nothing to undo, a message.
void Panels::retraced(bool again) {
    if (active_->computer()) return;

    const std::filesystem::path where = active_->where();
    const codecs::Json json = codecs::json();

    tidying_.reset();

    tidying_.emplace(
        shelf::found(where, json)
            .then([json, again](std::optional<shelf::Library> on) -> talcite::Promise<Sought> {
                if (!on.has_value()) return talcite::ready(Sought{});

                const shelf::History history{on->root, json};

                return history.entries().then([history, again](std::vector<shelf::Entry> list) {
                    const auto order = std::make_shared<const std::vector<std::size_t>>(candidates(list, again));

                    return hunted(history, std::make_shared<const std::vector<shelf::Entry>>(std::move(list)), order, 0);
                });
            })
            .here()
            .then([this, again, where](Sought got) {
                const Lang& said = Lang::instance();

                if (!got.library) return;

                if (got.running) {
                    (void)noted(*modals_, said.get("command", again ? "redo" : "undo", "text"),
                                filled(said.get("history", "running"), {std::to_string(got.entry.number)}), nullptr);

                    return;
                }

                if (!got.plan.has_value()) {
                    (void)noted(*modals_, said.get("command", again ? "redo" : "undo", "text"),
                                said.get(again ? "redo" : "undo", "none"), nullptr);

                    return;
                }

                const shelf::Cause cause = got.plan->cause;

                offered(std::move(*got.plan), filled(said.get(branch(cause), "title"),
                                                     {std::to_string(got.entry.number), told(got.entry)}));
            })
            .recover([this](const std::exception& why) {
                failed(*modals_, why.what());
            }));
}

// Undoes one chosen entry, from the message after tidying up and from the history window. An undo
// entry is reversed by a redo.
void Panels::undo_entry(std::filesystem::path root, std::uint64_t number) {
    const codecs::Json json = codecs::json();

    tidying_.reset();

    tidying_.emplace(
        shelf::History{root, json}
            .entries()
            .then([root, json, number](std::vector<shelf::Entry> list) -> talcite::Promise<Sought> {
                for (const shelf::Entry& one : list)
                    if (one.number == number)
                        return reversal(shelf::History{root, json}, one).then([one](std::optional<shelf::Plan> plan) {
                            if (!plan) return Sought{true, std::nullopt, one, true};

                            return Sought{true, worth(*plan) ? std::move(plan) : std::nullopt, one};
                        });

                return talcite::ready(Sought{true, std::nullopt, {}});
            })
            .here()
            .then([this](Sought got) {
                const Lang& said = Lang::instance();

                if (!got.plan.has_value()) {
                    const bool again = got.entry.cause == shelf::Cause::undo;

                    (void)noted(*modals_, said.get("command", again ? "redo" : "undo", "text"),
                                got.running ? filled(said.get("history", "running"), {std::to_string(got.entry.number)})
                                            : said.get(again ? "redo" : "undo", "none"),
                                nullptr);

                    return;
                }

                const shelf::Cause cause = got.plan->cause;

                offered(std::move(*got.plan), filled(said.get(branch(cause), "title"),
                                                     {std::to_string(got.entry.number), told(got.entry)}));
            })
            .recover([this](const std::exception& why) {
                failed(*modals_, why.what());
            }));
}

// The history window of the library under the active panel; a choice from it goes to undoing an
// entry or to going back to it.
void Panels::open_history() {
    if (active_->computer()) return;

    const std::filesystem::path where = active_->where();
    const codecs::Json json = codecs::json();

    tidying_.reset();

    tidying_.emplace(
        shelf::found(where, json)
            .then([json](std::optional<shelf::Library> on) -> talcite::Promise<Chronicled> {
                if (!on.has_value()) return talcite::ready(Chronicled{});

                const std::filesystem::path root = on->root;

                return shelf::History{root, json}.entries().then([root](std::vector<shelf::Entry> list) {
                    return Chronicled{root, std::move(list)};
                });
            })
            .here()
            .then([this](Chronicled got) {
                const Lang& said = Lang::instance();

                if (got.first.empty()) return;

                if (got.second.empty()) {
                    (void)noted(*modals_,
                                filled(said.get("history", "title"), {talcite::fs::to_string(got.first.filename())}),
                                said.get("history", "none"), nullptr);

                    return;
                }

                const std::filesystem::path root = got.first;
                const auto dialog = std::make_shared<HistoryDialog>(std::move(got.second), root);
                const std::weak_ptr<HistoryDialog> held = dialog;

                dialog->keep(dialog->on<talcite::ui::CloseEvent>([this, held, root](talcite::ui::CloseEvent&) {
                    const auto kept = held.lock();

                    if (!kept) return false;

                    if (const std::optional<std::uint64_t> one = kept->reverting()) undo_entry(root, *one);
                    if (const std::optional<std::uint64_t> one = kept->returning()) return_to(root, *one);

                    return false;
                }));

                modals_->open(dialog);
            })
            .recover([this](const std::exception& why) {
                failed(*modals_, why.what());
            }));
}

// Going back to the state after an entry: undoing, one by one, all later entries, newest first,
// undos included (undoing an undo is a redo), since only that gives exactly the state after the
// chosen one. Changes from outside twa are skipped, because they have no reversal. Asks once, shows
// a progress bar and the number of the entry being undone; a plan with a clash stops the chain
// before running, and the message says where it stopped.
void Panels::return_to(std::filesystem::path root, std::uint64_t number) {
    const codecs::Json json = codecs::json();

    tidying_.reset();

    tidying_.emplace(
        shelf::History{root, json}
            .entries()
            .here()
            .then([this, root, number, json](std::vector<shelf::Entry> list) {
                const Lang& said = Lang::instance();

                std::vector<shelf::Entry> later;

                for (auto one = list.rbegin(); one != list.rend(); ++one)
                    if (one->number > number && one->cause != shelf::Cause::outside) later.push_back(*one);

                const std::string title = filled(said.get("history", "title"), {talcite::fs::to_string(root.filename())});

                if (later.empty()) {
                    (void)noted(*modals_, title, filled(said.get("history", "returned"), {std::to_string(number)}), nullptr);

                    return;
                }

                const auto asked = std::make_shared<Question>(
                    title, filled(said.get("history", "asked"), {std::to_string(number), std::to_string(later.size())}), false,
                    std::vector<const char*>{"yes", "no"});
                const std::weak_ptr<Question> held = asked;

                asked->keep(asked->on<talcite::ui::CloseEvent>([this, held, root, number, json, title,
                                                          later = std::move(later)](talcite::ui::CloseEvent&) {
                    const auto kept = held.lock();

                    if (!kept || kept->value() != "yes") return false;

                    const Lang& words = Lang::instance();

                    const auto walk = std::make_shared<Walk>(Walk{shelf::History{root, json}, later, 0,
                                                                  std::make_shared<shelf::Tally>(), {}, std::nullopt, false,
                                                                  trash_period(settings_)});

                    const auto progress = std::make_shared<Hooked<talcite::ui::Form>>(title);
                    const auto line = std::make_shared<talcite::ui::Span>(
                        filled(words.get("history", "returning"), {"1", std::to_string(later.size())}));

                    walk->said = line;

                    progress->body()->children().add(line);
                    progress->body()->children().add(std::make_shared<Tallied>(50, walk->tally));

                    const auto halt = progress->buttons().add(words.get("dialog", "abort", "text"));

                    if (std::size_t at = 0; !words.get("dialog", "abort", "key").empty())
                        halt->keys().add(talcite::ui::Key{talcite::utf8::decode(words.get("dialog", "abort", "key"), at)});

                    progress->keep(halt->on<talcite::ui::PickEvent>([walk](talcite::ui::PickEvent&) {
                        walk->tally->halt();

                        return true;
                    }));

                    modals_->open(progress);

                    const std::weak_ptr<talcite::ui::Form> shown = progress;

                    carrying_.reset();

                    carrying_.emplace(walked(walk)
                                          .here()
                                          .then([this, walk, shown, root, number, title] {
                                              const Lang& said = Lang::instance();

                                              if (const auto open = shown.lock()) open->close();

                                              const std::string text =
                                                  walk->running ? filled(said.get("history", "running"), {std::to_string(*walk->running)})
                                                  : walk->stopped ? filled(said.get("history", walk->altered ? "altered" : "stopped"),
                                                                         {std::to_string(walk->stopped->first),
                                                                          talcite::fs::to_string(walk->stopped->second)})
                                                  : walk->tally->halted.load()
                                                      ? filled(said.counted(walk->later.size(), "history", "halted"),
                                                               {std::to_string(walk->at), std::to_string(walk->later.size())})
                                                      : filled(said.get("history", "returned"), {std::to_string(number)});

                                              (void)noted(*modals_, title, text, nullptr);

                                              refreshed(*this, root);
                                          })
                                          .recover([this, shown](const std::exception& why) {
                                              if (const auto open = shown.lock()) open->close();

                                              failed(*modals_, why.what());
                                          }));

                    return false;
                }));

                modals_->open(asked);
            })
            .recover([this](const std::exception& why) {
                failed(*modals_, why.what());
            }));
}

}
