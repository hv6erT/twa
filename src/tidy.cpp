#include "twa/panels.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/message.hpp"
#include "talcite/promise.hpp"
#include "talcite/span.hpp"
#include "twa/history.hpp"
#include "twa/lang.hpp"
#include "twa/sizes.hpp"
#include "twa/plan.hpp"
#include "twa/historydialog.hpp"
#include "twa/identitydialog.hpp"
#include "twa/outcomedialog.hpp"
#include "twa/reviewdialog.hpp"
#include "twa/places.hpp"

#include "approvals.hpp"
#include "batch.hpp"
#include "carriage.hpp"
#include "cells.hpp"
#include "chronicle.hpp"
#include "den.hpp"
#include "dialogs.hpp"
#include "libraries.hpp"
#include "looking.hpp"
#include "menus.hpp"
#include "messages.hpp"
#include "pacing.hpp"
#include "planrows.hpp"
#include "prompts.hpp"
#include "searches.hpp"

// Tidy up: the library under the active panel, or, when there is none and the directory looks like
// films, a new one, with the realm and layout from the guess and no window; then the plan on the
// pool with the approvals the library keeps, and one plan window for the rest: the sources asked in
// the background, the person's approvals and decisions, the run on the pool with a progress bar,
// and the result. A person learns one concept, not two: "tidy up",
// not "first initialize a library".
namespace twa::ui {

namespace {

// What tidying up looks for in the items in order (`shelf::lacked`), as far as the options say it,
// read on the loop: posters when they are wanted, whether there are sources of the realm to ask at
// all (`asking`, from the same list the plan window asks), and the program's period of checking the
// sources again; the library's own period comes in `lacks_in`.
shelf::Lacks lacks_of(const Settings& settings, bool asking) {
    return shelf::Lacks{settings.get<bool>("metadata", "pictures"), asking, recheck_period(settings)};
}

// The same for the library `on`: its own period of checking the sources again wins.
shelf::Lacks lacks_in(shelf::Lacks wanted, const shelf::Library& on) {
    wanted.recheck = recheck_period(wanted.recheck, on);

    return wanted;
}

// The check of the sources for changes in tidying up (`shelf::rechecked`), as `wanted` says it for
// the library: on request every film in order in the folder `every` names (empty for the whole
// library), otherwise only what went stale, with posters when they are wanted.
shelf::Rechecks rechecks_of(const shelf::Lacks& wanted, const std::optional<std::filesystem::path>& every) {
    shelf::Rechecks made{every.has_value(), wanted.pictures, wanted.recheck};

    if (every) made.within = *every;

    return made;
}

// The folder of a library tidying up was asked for, as the plan keeps it (`Plan::scope`): from the
// library's root, which holds it, since the library was looked for from it; empty at the root.
std::filesystem::path scope_in(const shelf::Library& on, const std::filesystem::path& asked) {
    const std::optional<std::filesystem::path> made = inside(asked, on.root);

    return !made || *made == "." ? std::filesystem::path{} : *made;
}

// The result of looking for an entry to undo or redo. `running` marks an entry that a living owner
// is still carrying out (in another window or on another computer); `panel` an entry of the
// history of the panels, looked for outside the libraries.
struct Sought {
    bool library = false;
    std::optional<shelf::Plan> plan;
    shelf::Entry entry;
    bool running = false;
    bool panel = false;
};

// Goes through the candidates in turn and takes the first whose plan has something to show. An
// entry that is already fully undone gives an "all in order" plan, and the search goes on. An entry
// still being carried out stops the search: it is the newest of what is left, and passing it over
// would undo something older behind its back. The history of the panels (`panel`) plans by its own
// rules.
talcite::Promise<Sought> hunted(shelf::History history, std::shared_ptr<const std::vector<shelf::Entry>> list,
                                std::shared_ptr<const std::vector<std::size_t>> order, std::size_t at, bool panel = false) {
    if (at >= order->size()) return talcite::ready(Sought{true, std::nullopt, {}, false, panel});

    const shelf::Entry one = (*list)[(*order)[at]];

    return reversal(history, one, panel)
        .then([history, list, order, at, one, panel](std::optional<shelf::Plan> plan) -> talcite::Promise<Sought> {
            if (!plan) return talcite::ready(Sought{true, std::nullopt, one, true, panel});

            if (worth(*plan)) return talcite::ready(Sought{true, std::move(*plan), one, false, panel});

            return hunted(history, list, order, at + 1, panel);
        });
}

// Whether a thing lies in the library: under its root, but not in twa's own folder there, whose
// trash holds what is no longer in the library. F5 from the trash into the library is a drop in.
bool held_in(const std::filesystem::path& one, const shelf::Library& on) {
    return twa::within(one, on.root) && !twa::within(one, shelf::den_of(on.root));
}

// Whether an entry is an action of its own: tidying up, a drop-in, a restoring from the trash, or
// an operation of the panels (a copy, a move, a change from Info).
bool acted(shelf::Cause cause) {
    return cause == shelf::Cause::tidy || cause == shelf::Cause::drop || cause == shelf::Cause::restore || cause == shelf::Cause::copy ||
           cause == shelf::Cause::move || cause == shelf::Cause::info;
}

// The candidates, newest first. Undo takes actions (`acted`) and redos and skips undos (a second
// Ctrl+Z does not redo) and changes from outside twa (they have no reversal). Redo takes only the
// undos at the tail of the history, those made after the last action, as in an editor: a new
// action cuts off the branch of redos. It skips redos, because a redone undo has an empty plan,
// and undoing a redo is already Ctrl+Z.
std::vector<std::size_t> candidates(const std::vector<shelf::Entry>& list, bool again) {
    std::vector<std::size_t> made;

    std::size_t floor = 0;

    if (again)
        for (std::size_t at = list.size(); at > 0; --at)
            if (acted(list[at - 1].cause)) {
                floor = at;

                break;
            }

    for (std::size_t at = list.size(); at > floor; --at) {
        const shelf::Cause cause = list[at - 1].cause;

        if (again ? cause == shelf::Cause::undo : acted(cause) || cause == shelf::Cause::redo) made.push_back(at - 1);
    }

    return made;
}

// The root of a library and its entries; an empty root means there is no library.
using Chronicled = std::pair<std::filesystem::path, std::vector<shelf::Entry>>;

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
    if (const shelf::Candidate* followed = shelf::candidate_of(one)) return followed->card.identity;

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
// stays untouched, links included; with a list, the realm's other sources stand aside (`unlisted`),
// only for what a link points at.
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

    // The realm's other sources, which the list leaves out: nobody asks them on their own, but a
    // candidate a link brought from one of them is answered by it (`source_named`). An empty list
    // means nobody is asked, links included.
    if (!made.sources.empty())
        for (const talcite::Seam<shelf::Source>& one : sources) {
            const bool listed = std::any_of(made.sources.begin(), made.sources.end(), [&one](const talcite::Seam<shelf::Source>& each) {
                return each.provider().id() == one.provider().id();
            });

            if (!listed && serves(one.provider(), realm)) made.unlisted.push_back(one);
        }

    made.tongue = shelf::Tongue{Lang::spoken(settings.get<std::string>("metadata", "language")),
                                Lang::spoken(settings.get<std::string>("metadata", "fallback"))};
    made.most = static_cast<std::size_t>(std::clamp(settings.get<int>("metadata", "results"), 1, 50));

    return made;
}

// Tidy up for the active panel: for the folder it stands in, looked for from the library's root
// when the panel knows it already, so the hint line names the library, not the folder.
void Panels::open_tidy() {
    // On "This computer" there is no library under the panel, nor in an archive, and an empty path
    // would look for one from the program's current directory.
    if (active_->computer() || active_->inside() != nullptr) return;

    const std::filesystem::path root = library_root();
    const std::filesystem::path here = active_->where();

    open_tidy(root.empty() ? here : root, here);
}

// Tidy up for a folder: finds the library and plans on the pool with the approvals the ledger keeps
// (`with_approvals`), in the background: the panels stay free, the hint line shows the looking with
// Cancel beside its bar, and the plan window comes by itself once the plan is ready, asking the
// sources itself. A folder that is no library yet is looked at first: one that holds films or music
// gets the New library window, and after Create the tidying up starts in the new library
// (`founding`), so a library never comes into being without the person creating it; anything else
// gets a message. A library with a plan's job in the queue takes no second plan (`busy_with`).
// The plan is of the whole library, but the window starts with the items of the folder asked for
// (`asked`, `Plan::scope`), when it lies inside the library; at its root, and in a library just
// created, there is nothing to narrow.
void Panels::open_tidy(std::filesystem::path where, std::filesystem::path asked) {
    const Lang& said = Lang::instance();
    const codecs::Readers readers = readers_;
    const codecs::Xml xml = readers_.xml;
    const codecs::Json json = codecs::json();

    const std::string name = talcite::fs::to_string(where.filename());
    const std::string title = filled(said.get("plan", "title"), {name});

    if (busy_with(where)) return;

    if (!look_out(Work::library, where, filled(said.get("looking", "tidy"), {name}))) return;

    keep_looking(
        Work::library,
        shelf::found(where, json)
            .here()
            .then([this, where, asked, xml, json, readers, title](std::optional<shelf::Library> on) -> talcite::Promise<void> {
                if (on.has_value()) {
                    // The library is known now from its root, wherever in it the folder lay.
                    lookouts_->library.root = on->root;

                    const std::filesystem::path scope = scope_in(*on, asked);

                    if (!shelf::tidies(on->realm)) {
                        unbidden(note(title, Lang::instance().get("plan", "films"), nullptr));

                        return talcite::ready();
                    }

                    const shelf::Lacks lacks = lacks_in(lacks_of(settings_, asks(on->realm)), *on);

                    shelf::Search search = searched(settings_, sources_, on->realm);

                    search.meta = readers.meta;

                    return shelf::planned(*on, readers)
                        .then([json](shelf::Plan made) { return shelf::with_approvals(std::move(made), json, true); })
                        .then([json, lacks](shelf::Plan made) { return shelf::lacked(std::move(made), lacks, json); })
                        .then([json, lacks, search](shelf::Plan made) {
                            return shelf::rechecked(std::move(made), search, rechecks_of(lacks, std::nullopt), json);
                        })
                        .here()
                        .then([this, scope](shelf::Plan made) {
                            made.scope = scope;

                            decided(std::move(made), {}, {});
                        });
                }

                return talcite::fs::list(where)
                    .then([where, xml](std::vector<talcite::fs::Entry>) { return shelf::inspected(where, xml); })
                    .here()
                    .then([this, where, title](shelf::Inspection guess) {
                        remember(where, guess);

                        if (!guess.realm || !shelf::tidies(*guess.realm)) {
                            unbidden(note(title, Lang::instance().get("plan", "films"), nullptr));

                            return;
                        }

                        founding(where, std::move(guess), true);
                    });
            })
            .recover([this](const std::exception& why) { unbidden(failure(why.what())); }));
}

// Recognize as... for the entry under the cursor of the active panel: the library is planned on
// the pool in the background, with the looking in the hint line, from the matching memory and
// without the network, as the lens plans it (`shelf::reckoned`), and the item the entry stands for
// (`spotted`) gets a small window by itself (`IdentityDialog`) that names the item and asks what it
// is, filled with what it is known as (`known_as`); after OK the plan of that one item follows what
// was entered (`recognized`). A library with a plan's job in the queue is not planned again
// meanwhile (`busy_with`). It
// works on an entry of a film or music library; `..` and This computer have no item to recognize.
// A path where the plan has no item, or several, gets a message; so does an identical copy of
// another film, which has nothing to be recognized as, only the trash that tidying up offers.
void Panels::open_recognize() {
    if (active_->computer()) return;

    const std::size_t side = side_of(active_);
    const std::optional<shelf::Library>& on = shelves_[side];
    const talcite::fs::Entry* held = active_->current();

    if (!on.has_value() || !shelf::tidies(on->realm)) {
        tell(side, Lang::instance().get("identity", "outside"));

        return;
    }

    if (held == nullptr || held->where.parent_path() != active_->where() || !twa::within(held->where, on->root)) return;

    recognize(*on, held->where);
}

// Recognize as... for the item at `where` in the library `on`, by the road of `open_recognize`;
// also Enter on an item brought in, in the result window of dropping in.
void Panels::recognize(const shelf::Library& on, const std::filesystem::path& where) {
    const Lang& said = Lang::instance();
    const shelf::Library library = on;

    const std::string title = filled(said.get("plan", "title"), {talcite::fs::to_string(library.root.filename())});
    const std::string name = talcite::fs::to_string(where.filename());
    const std::filesystem::path relative = where.lexically_relative(library.root);

    if (busy_with(library.root)) return;

    if (!look_out(Work::library, library.root, filled(said.get("looking", "recognize"), {name}))) return;

    keep_looking(
        Work::library,
        shelf::reckoned(library, readers_, searched(settings_, sources_, library.realm), codecs::json())
            .here()
            .then([this, title, name, relative](shelf::Plan made) {
                const Lang& said = Lang::instance();
                const Spotted found = spotted(made, relative);

                if (!found.item) {
                    unbidden(note(title, filled(said.get("identity", found.several ? "several" : "nothing"), {name}), nullptr));

                    return;
                }

                shelf::Placement one = std::move(made.placements[*found.item]);

                if (one.twin) {
                    unbidden(note(title,
                                  filled(said.get("identity", "twin"), {talcite::fs::to_string(one.from), talcite::fs::to_string(*one.twin)}),
                                  nullptr));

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

                unbidden(asked);
            })
            .recover([this](const std::exception& why) { unbidden(failure(why.what())); }));
}

// The plan of one item (`plan`, which holds only it), following what was entered for it: a
// candidate by hand made of `identity` (`shelf::handmade`) joins the candidates the item has, or
// stands where the same entry already does, and is the person's decision, approved and computed on
// the pool (`shelf::drawn`), so the item's place, its steps and its clashes with what stands on the
// disk are those of the entry. The approval is kept under the print of the item's file, read for it
// here, since the plan without the network knows only the prints kept already. The plan window then
// shows the item decided, and Carry out takes it there and keeps the approval. What the other items
// of the library would do is not in this plan, so it does not warn of an item that a later tidying
// up would send to the same place; that one then finds the place taken. The computing is a looking
// of the library, as the one that found the item was.
void Panels::recognized(shelf::Plan plan, shelf::Identity identity) {
    if (plan.placements.size() != 1) return;

    const std::filesystem::path root = plan.library.root;
    const std::string name = talcite::fs::to_string(plan.placements.front().from.filename());

    if (busy_with(root)) return;

    if (!look_out(Work::library, root, filled(Lang::instance().get("looking", "recognize"), {name}))) return;

    shelf::Search search = searched(settings_, sources_, plan.library.realm);

    search.offline = true;

    struct Asked {
        shelf::Plan plan;
        std::vector<shelf::Change> changes;
    };

    // The candidate by hand joins the item's own on the pool, which reads the print of its file.
    talcite::Promise<Asked> asked = talcite::run(talcite::io(), [plan = std::move(plan), by_hand = shelf::handmade(std::move(identity))]() mutable {
        shelf::Placement& item = plan.placements.front();

        if (const std::optional<std::filesystem::path> file = shelf::principal(plan.library.root, item.from))
            item.print = shelf::printed(*file);

        shelf::Change made;
        made.candidates = item.candidates;
        made.confirmed = true;
        made.approval = shelf::approval_of(by_hand);

        const std::string key = keyed(by_hand);

        const auto same = std::find_if(made.candidates.begin(), made.candidates.end(), [&key](const shelf::Ranked& each) {
            return keyed(each.candidate) == key;
        });

        made.chosen = static_cast<std::size_t>(same - made.candidates.begin());

        if (same == made.candidates.end()) made.candidates.push_back(shelf::Ranked{by_hand, 1.0, 1.0});

        return Asked{std::move(plan), {std::move(made)}};
    });

    keep_looking(Work::library,
                 std::move(asked)
                     .then([search, json = codecs::json()](Asked got) {
                         return shelf::drawn(std::move(got.plan), std::move(got.changes), search, json);
                     })
                     .here()
                     .then([this](shelf::Plan chosen) { offered(std::move(chosen), {}); })
                     .recover([this](const std::exception& why) { unbidden(failure(why.what())); }));
}

// F5 and F6 into a library. When the `shelf.drop` setting says "put in place", the target is a
// directory in a film library, and no source lies in that library (`held_in`: its trash does not
// count), a drop-in with a plan takes the place of copying, without what another drop-in in the
// queue already brings in (`Queue::brought`). In every other case, and at any obstacle in
// recognizing the target, the ordinary queue. The pool tells whether the target is a directory and
// whether it lies in a library.
void Panels::delivered(std::vector<std::filesystem::path> these, std::filesystem::path to, bool moving) {
    const Operation action = moving ? Operation::move : Operation::copy;
    const std::shared_ptr<Panel> from = active_;

    if (these.empty() || settings_.get<std::string>("shelf", "drop") != "place") {
        Batch::start(*this, action, std::move(these), std::move(to));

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
                         return held_in(one, *on);
                     });

                 if (!outside || !shelf::tidies(on->realm)) {
                     Batch::start(*this, action, these, to);

                     return;
                 }

                 // What another drop-in already brings in is not planned again: it would show as
                 // still to come, beside the same thing on its way.
                 std::vector<std::filesystem::path> fresh = these;

                 const std::set<std::filesystem::path> brought = queue_->brought();

                 std::erase_if(fresh, [&brought](const std::filesystem::path& one) { return brought.contains(one); });

                 if (fresh.empty()) {
                     tell(side_of(from), Lang::instance().get("queue", "held"));

                     return;
                 }

                 (void)open_drop(*on, std::move(fresh), to, moving);
             })
             .recover([this, these, to, action](const std::exception&) {
                 Batch::start(*this, action, these, to);
             }),
         {});
}

// The hint of F5 and F6 about a library's plan for the place `to`, by the rule the queue goes by
// (`delivered`): when the place is a folder in a library that puts films in their places, and no
// source lies in that library, the plan comes first, and the hint says so. Anything else, and a
// place that cannot be looked at, gives no hint (an empty text).
talcite::Promise<std::string> Panels::forewarned(std::vector<std::filesystem::path> these, std::filesystem::path to) {
    if (these.empty() || settings_.get<std::string>("shelf", "drop") != "place") return talcite::ready(std::string{});

    const codecs::Json json = codecs::json();

    return talcite::fs::kind(to)
        .then([to, json](talcite::fs::Kind kind) -> talcite::Promise<std::optional<shelf::Library>> {
            if (kind != talcite::fs::Kind::folder) return talcite::ready(std::optional<shelf::Library>{});

            return shelf::found(to, json);
        })
        .then([these](std::optional<shelf::Library> on) { return on.has_value() ? ahead(*on, these) : std::string{}; })
        .recover([](const std::exception&) { return std::string{}; });
}

// The hint about a library's plan for `these` carried into the library `on`, the one rule of F5 and
// F6 (`forewarned`, and the window's first hint, `Menus::carrying`): the plan comes first when the
// library puts films in their places and nothing of `these` lies in it already; otherwise an empty
// text. Whether the setting asks for plans at all is the caller's to know.
std::string Panels::ahead(const shelf::Library& on, const std::vector<std::filesystem::path>& these) {
    if (!shelf::tidies(on.realm)) return {};

    if (std::any_of(these.begin(), these.end(), [&on](const std::filesystem::path& one) { return held_in(one, on); })) return {};

    return filled(Lang::instance().get("drop", "ahead"), {talcite::fs::to_string(on.root.filename())});
}

// The drop-in plan on the pool, in the background as a looking of its own kind, with the approvals
// the library keeps for what comes in (`with_approvals`) and, for a drop into a series folder, the
// episodes its source does not know let go (`unframed`), and the plan window, which comes by
// itself and asks the sources itself. The plan window has an extra Plain copy button (`offered`): a
// way out to the ordinary queue at any trouble. While another drop-in is being planned this one is
// refused, and the hint line says so; whoever asked learns it from the answer (false) and keeps
// what it held.
bool Panels::open_drop(shelf::Library on, std::vector<std::filesystem::path> these, std::filesystem::path into,
                       bool moving) {
    const Lang& said = Lang::instance();

    const std::string name = talcite::fs::to_string(on.root.filename());
    const std::string title = filled(said.get("drop", "title"), {name});

    if (!look_out(Work::drop, on.root, filled(said.get("looking", "drop"), {name}))) return false;

    shelf::Search search = searched(settings_, sources_, on.realm);

    search.meta = readers_.meta;

    keep_looking(Work::drop, shelf::dropped(on, these, into, moving, readers_)
                                 .then([json = codecs::json()](shelf::Plan made) { return shelf::with_approvals(std::move(made), json, true); })
                                 .then([json = codecs::json(), search](shelf::Plan made) { return shelf::unframed(std::move(made), search, json); })
                                 .here()
                                 .then([this, title, these](shelf::Plan made) { decided(std::move(made), title, these); })
                                 .recover([this](const std::exception& why) { unbidden(failure(why.what())); }));

    return true;
}

// Whether tidying up the realm has any source to ask: the options name one of the realm's list the
// program has. Without one nothing that only a source gives is offered to fill in.
bool Panels::asks(shelf::Realm realm) const { return !searched(settings_, sources_, realm).sources.empty(); }

// A drop-in into the library `on` has ended: its result joins the result window of the library,
// made now when there is none. The window comes when nothing else is to be dropped into the library
// (`due`). Its rest is dropped in by the same road as F5 (`open_drop`), with the window staying
// under the plan; its ticks are undone in the queue (`Revert`), the window waiting for the answer;
// Enter on an item brought in recognizes it. What stayed outside is watched while the window lives
// (`outside_watched`): a file that leaves the disk leaves the rest. Closing the window ends it: the
// next drop-in starts a new one.
void Panels::arrived(const shelf::Library& on, Dropping one) {
    const std::filesystem::path root = on.root;

    auto found = gatherings_.find(root);

    if (found == gatherings_.end()) {
        const auto window = std::make_shared<OutcomeDialog>(root, on.trash_days ? std::chrono::days{*on.trash_days} : trash_period(settings_));
        const std::weak_ptr<OutcomeDialog> held = window;

        window->keep(window->on<talcite::ui::CloseEvent>([this, held, root](talcite::ui::CloseEvent&) {
            const auto mine = gatherings_.find(root);

            if (mine != gatherings_.end() && mine->second.window == held.lock()) gatherings_.erase(mine);

            return false;
        }));

        window->keep(window->on<RestEvent>([this, root](RestEvent& what) {
            const auto mine = gatherings_.find(root);

            if (mine == gatherings_.end()) return false;

            tend(rest_dropped(root, what.rest()), {});

            return true;
        }));

        window->keep(window->on<RevertEvent>([this, held, root](RevertEvent& what) {
            queue_->add(std::make_shared<Revert>(*this, shelf::History{root, codecs::json()}, what.chosen(), held, trash_period(settings_)));

            return true;
        }));

        window->keep(window->on<RecognizeEvent>([this, root](RecognizeEvent& what) {
            const auto mine = gatherings_.find(root);

            if (mine != gatherings_.end()) recognize(mine->second.library, root / what.at());

            return true;
        }));

        found = gatherings_.emplace(root, Gathering{on, window}).first;
    }

    found->second.window->gathered(std::move(one));

    outside_watched(root);
}

// The folders of what stayed outside the library of the window `root` are listened to, each once,
// and those nothing waits in any more are let go; the files are looked at once now.
void Panels::outside_watched(const std::filesystem::path& root) {
    const auto mine = gatherings_.find(root);

    if (mine == gatherings_.end()) return;

    std::set<std::filesystem::path> folders;

    for (const std::filesystem::path& one : mine->second.window->outside()) folders.insert(one.parent_path());

    std::map<std::filesystem::path, talcite::Promise<void>>& heard = mine->second.heard;

    std::erase_if(heard, [&folders](const auto& one) { return !folders.contains(one.first); });

    for (const std::filesystem::path& folder : folders)
        if (!heard.contains(folder)) heard.emplace(folder, outside_listened(root, folder).recover([](const std::exception&) {}));

    outside_checked(root);
}

// Listens to a folder of the rest, batch by batch, as the panels listen to theirs; after a batch
// the files of the rest are looked at again. A folder that cannot be listened to is looked at only
// when the rest is decided on.
talcite::Promise<void> Panels::outside_listened(std::filesystem::path root, std::filesystem::path folder) {

    talcite::fs::Watch watch = co_await talcite::fs::watch(folder).here();

    for (;;) {
        (void)co_await watch.next().here();

        outside_checked(root);

        co_await talcite::later(watch_settling).here();
    }
}

// Which of the files are no longer on the disk; one that cannot be looked at counts as there, so
// that a share asleep does not empty the rest.
talcite::Promise<std::set<std::filesystem::path>> Panels::outside_looked(std::vector<std::filesystem::path> these) {
    std::set<std::filesystem::path> gone;

    for (const std::filesystem::path& one : these) {
        const talcite::fs::Kind kind = co_await talcite::fs::kind(one).here().recover([](const std::exception&) { return talcite::fs::Kind::file; });

        if (kind == talcite::fs::Kind::none) gone.insert(one);
    }

    co_return gone;
}

// Looks at the files of the rest of the window `root` and tells the window which are gone.
void Panels::outside_checked(const std::filesystem::path& root) {
    const auto mine = gatherings_.find(root);

    if (mine == gatherings_.end()) return;

    const std::weak_ptr<OutcomeDialog> held = mine->second.window;

    tend(outside_looked(mine->second.window->outside()).here().then([held](std::set<std::filesystem::path> gone) {
        if (const auto window = held.lock()) window->missing(gone);
    }),
         {});
}

// Decide on the rest: its files are looked at first, since one may have left the disk since the
// window last looked; what is still there goes to the plan of a drop-in, and nothing opens when
// nothing is.
talcite::Promise<void> Panels::rest_dropped(std::filesystem::path root, Rest rest) {
    const std::set<std::filesystem::path> gone = co_await outside_looked(rest.these).here();

    // The window learns of every file gone, these among them.
    if (!gone.empty()) outside_checked(root);

    std::erase_if(rest.these, [&gone](const std::filesystem::path& one) { return gone.contains(one); });

    const auto mine = gatherings_.find(root);

    if (rest.these.empty() || mine == gatherings_.end()) co_return;

    (void)open_drop(mine->second.library, rest.these, rest.into, rest.moving);
}

// The result windows waiting for their turn come now, each when no drop-in into its library runs
// or waits in the queue any more: the last of a chain brings them all at once. A window already on
// the screen has taken in what came.
void Panels::due() {
    for (const auto& [root, one] : gatherings_)
        if (one.window->root() == nullptr && !queue_->brings(root)) unbidden(one.window);
}

// Puts the chosen plan into the queue (`Carriage`), behind the file operations already waiting: the
// plan window that chose it (`host`) has closed and comes back with the result; without one (the
// certain items by themselves) a message brings it. `these` are what the person pointed at for a
// drop-in, dimmed while the plan waits.
void Panels::carry(shelf::Plan plan, std::size_t undecided, std::shared_ptr<ReviewDialog> host,
                   std::vector<std::filesystem::path> these) {
    queue_->add(std::make_shared<Carriage>(*this, std::move(plan), undecided, std::move(host), std::move(these)));
}

}

namespace twa::ui {

// The plan window for a plan (tidying up, drop-in, undo or redo), with a title when one is given.
// Carry out announces the choice (`ChosenEvent`) and closes the window: the run waits its turn in
// the queue with what the person pointed at for a drop-in (`these`), and the window comes back with
// its result (`Carriage`). Tidying up and dropping in get a search from the
// current settings, with the reader of the films' running times, so the window can ask the sources
// and its decisions can search. When a source lacks its key, or refuses it, the window asks for it
// (`KeylessEvent`): it closes, and Options open right on the Keys page; that source was not asked,
// so after entering the key tidying up starts again, and asks it.
std::shared_ptr<ReviewDialog> Panels::windowed(shelf::Plan plan, std::string title, std::vector<std::filesystem::path> these,
                                               std::optional<Resumed> resumed) {
    const bool tidying = plan.cause == shelf::Cause::tidy;
    const bool dropping = plan.cause == shelf::Cause::drop;

    std::optional<shelf::Search> search;

    if (tidying || dropping) {
        search = searched(settings_, sources_, plan.library.realm);
        search->meta = readers_.meta;
    }

    const auto dialog = std::make_shared<ReviewDialog>(settings_, std::move(plan), std::move(search), images_, std::move(resumed));
    const std::weak_ptr<ReviewDialog> held = dialog;

    if (!title.empty()) dialog->title(title);

    dialog->keep(dialog->on<ApartEvent>([this, held, title, these](ApartEvent& what) {
        const auto kept = held.lock();

        if (!kept) return false;

        std::set<std::filesystem::path> apart = kept->plan().apart;

        apart.insert(what.folder());

        redrawn(kept->plan(), std::move(apart), kept->plan().checked, what.resumed(), title, these);

        return true;
    }));

    dialog->keep(dialog->on<RecheckEvent>([this, held, title, these](RecheckEvent& what) {
        const auto kept = held.lock();

        if (!kept) return false;

        // The check covers the folder the window shows: the one asked for, or the whole library.
        const std::filesystem::path every = what.resumed().widened ? std::filesystem::path{} : kept->plan().scope;

        redrawn(kept->plan(), kept->plan().apart, every, what.resumed(), title, these);

        return true;
    }));

    dialog->keep(dialog->on<KeylessEvent>([this, held](KeylessEvent&) {
        if (const auto kept = held.lock()) kept->close();

        open_options("keys");

        return true;
    }));

    dialog->keep(dialog->on<ChosenEvent>([this, held, these = std::move(these)](ChosenEvent&) {
        const auto kept = held.lock();

        if (!kept) return false;

        std::optional<shelf::Plan> chosen = kept->chosen();

        if (!chosen.has_value()) return false;

        carry(std::move(*chosen), 0, kept, these);

        return true;
    }));

    return dialog;
}

// The buttons a plan window gets beside its own: Plain copy, in a drop-in, back to the ordinary
// queue with what the person pointed at (`these`) and the same target.
void Panels::furnished(ReviewDialog& dialog, std::vector<std::filesystem::path> these) {
    const std::weak_ptr<ReviewDialog> held = std::static_pointer_cast<ReviewDialog>(dialog.shared_from_this());
    const shelf::Plan& plan = dialog.plan();

    if (plan.cause != shelf::Cause::drop) return;

    const std::filesystem::path into = plan.library.root / plan.into;
    const bool moving = plan.moving;
    const std::shared_ptr<talcite::ui::Button> plain = buttoned_as(dialog, "drop", "plain");

    dialog.keep_in_phase(plain->on<talcite::ui::PickEvent>([this, held, these, into, moving](talcite::ui::PickEvent&) {
        if (const auto kept = held.lock()) kept->close();

        Batch::start(*this, moving ? Operation::move : Operation::copy, these, into);

        return true;
    }));
}

// The plan window for a ready plan, with its buttons, on the screen. It always comes by itself, at
// the end of a looking in the background, so it opens as such a window does (`unbidden`): for a
// moment it takes no key, and an Enter meant for the command line approves nothing.
void Panels::offered(shelf::Plan plan, std::string title, std::vector<std::filesystem::path> these, std::optional<Resumed> resumed) {
    const auto dialog = windowed(std::move(plan), std::move(title), these, std::move(resumed));

    furnished(*dialog, std::move(these));

    unbidden(dialog);
}

// The plan of a plan window drawn again in the background, after "These are separate films"
// (`ApartEvent`, with the folder among those held apart, `apart`) or "Check the sources for
// changes" (`RecheckEvent`, `checking` every film in order in that folder, empty for the whole
// library): as a tidying up of the same folder (`Plan::scope`) or as the same drop-in (`these`,
// into the same folder, with its framed episodes the source does not know let go, `unframed`), with
// the approvals the ledger keeps and what the films in order lack or what changed in the sources
// (`shelf::rechecked`; a plan checked before stays checked); then what the window before decided
// goes into it, by the paths of the items (`Resumed::changes`, through `shelf::drawn`, which also
// takes episode titles from the sources), and a new window over it takes the ticks, the answers and
// the breadth of the list over. A library with a plan's job in the queue is not planned again
// meanwhile (`busy_with`).
void Panels::redrawn(const shelf::Plan& plan, std::set<std::filesystem::path> apart, std::optional<std::filesystem::path> checking,
                     Resumed resumed, std::string title, std::vector<std::filesystem::path> these) {
    const shelf::Library on = plan.library;
    const bool dropping = plan.cause == shelf::Cause::drop;
    const Work work = dropping ? Work::drop : Work::library;
    const std::string name = talcite::fs::to_string(on.root.filename());

    if (!dropping && busy_with(on.root)) return;

    if (!look_out(work, on.root, filled(Lang::instance().get("looking", dropping ? "drop" : "tidy"), {name}))) return;

    shelf::Search search = searched(settings_, sources_, on.realm);

    search.meta = readers_.meta;

    const shelf::Lacks lacks = lacks_in(lacks_of(settings_, asks(on.realm)), on);

    talcite::Promise<shelf::Plan> drawing = dropping ? shelf::dropped(on, these, on.root / plan.into, plan.moving, readers_, apart)
                                                     : shelf::planned(on, readers_, apart);

    keep_looking(work,
                 std::move(drawing)
                     .then([json = codecs::json(), scope = plan.scope](shelf::Plan made) {
                         made.scope = scope;

                         return shelf::with_approvals(std::move(made), json, true);
                     })
                     .then([json = codecs::json(), search, dropping](shelf::Plan made) {
                         return dropping ? shelf::unframed(std::move(made), search, json) : talcite::ready(std::move(made));
                     })
                     .then([json = codecs::json(), lacks](shelf::Plan made) { return shelf::lacked(std::move(made), lacks, json); })
                     .then([json = codecs::json(), lacks, search, checking](shelf::Plan made) {
                         return shelf::rechecked(std::move(made), search, rechecks_of(lacks, checking), json);
                     })
                     .then([search, resumed](shelf::Plan made) {
                         std::vector<shelf::Change> changes;

                         for (const auto& [from, change] : resumed.changes)
                             for (std::size_t at = 0; at < made.placements.size(); ++at)
                                 if (made.placements[at].from == from) {
                                     shelf::Change moved = change;

                                     moved.item = at;
                                     changes.push_back(std::move(moved));

                                     break;
                                 }

                         return shelf::drawn(std::move(made), std::move(changes), search, codecs::json());
                     })
                     .here()
                     .then([this, title, these, resumed](shelf::Plan made) { offered(std::move(made), title, these, resumed); })
                     .recover([this](const std::exception& why) { unbidden(failure(why.what())); }));
}

// Certain ones by themselves. Tidying up with `certain` (from the library, or without its own
// exception from `shelf.tidy`) does not open the plan window when there is something to carry out:
// the certain items, approved and out of place, go at once, since `carried` carries out only certain
// ones anyway, and the rest waits for Show in the message. Nothing is asked and nothing proposed is
// carried out: only what was approved before. The first time on a library there is a question
// (`Unshown`); "Don't ask again for this library" goes to library.json as `trusted`, by the same
// road as a write from the library window, and the run waits for the write. Drop-ins, undos and
// plans without certain items get the plan window. The question comes by itself, as the plan window
// does (`unbidden`). Of a plan for a folder (`Plan::scope`) only the items of the folder count and
// go (`shelf::narrowed`); the plan window, when it comes, gets the whole plan.
void Panels::decided(shelf::Plan plan, std::string title, std::vector<std::filesystem::path> these) {
    const shelf::Tidy way = way_of(settings_, plan.library);

    const std::size_t sure = shelf::certain(plan);

    if (plan.cause != shelf::Cause::tidy || way != shelf::Tidy::certain || sure == 0) {
        offered(std::move(plan), std::move(title), std::move(these));

        return;
    }

    const std::size_t rest = shelf::undecided(plan);

    if (plan.library.trusted) {
        carry(shelf::narrowed(std::move(plan)), rest);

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
            carry(shelf::narrowed(*held), rest);

            return false;
        }

        shelf::Library trusted = held->library;

        trusted.trusted = true;

        const talcite::SharedPromise<void> written =
            after_library_writes().then([trusted, json = codecs::json()] { return shelf::founded(trusted, json); }).share();

        library_written(written);

        tend(written.view().recover([](const std::exception&) {}).here().then([this, held, rest] { carry(shelf::narrowed(*held), rest); }),
             {});

        return false;
    }));

    unbidden(asked);
}

// Show after tidying up without the plan: the plan window with what is left, planned again in the
// background with the approvals the ledger keeps now, for the folder that tidying up was for
// (`scope`); the window asks the sources itself, and the match memory answers what it already
// knows without the network.
void Panels::remainder(std::filesystem::path root, std::filesystem::path scope) {
    const codecs::Json json = codecs::json();

    if (busy_with(root)) return;

    if (!look_out(Work::library, root, filled(Lang::instance().get("looking", "tidy"), {talcite::fs::to_string(root.filename())})))
        return;

    keep_looking(
        Work::library,
        shelf::found(root, json)
            .here()
            .then([this, json](std::optional<shelf::Library> on) -> talcite::Promise<std::optional<shelf::Plan>> {
                if (!on.has_value()) return talcite::ready(std::optional<shelf::Plan>{});

                const shelf::Lacks lacks = lacks_in(lacks_of(settings_, asks(on->realm)), *on);

                shelf::Search search = searched(settings_, sources_, on->realm);

                search.meta = readers_.meta;

                return shelf::planned(*on, readers_)
                    .then([json](shelf::Plan made) { return shelf::with_approvals(std::move(made), json, true); })
                    .then([json, lacks](shelf::Plan made) { return shelf::lacked(std::move(made), lacks, json); })
                    .then([json, lacks, search](shelf::Plan made) { return shelf::rechecked(std::move(made), search, rechecks_of(lacks, std::nullopt), json); })
                    .then([](shelf::Plan made) { return std::optional{std::move(made)}; });
            })
            .here()
            .then([this, scope](std::optional<shelf::Plan> made) {
                if (!made.has_value()) return;

                made->scope = scope;

                offered(std::move(*made), {});
            })
            .recover([this](const std::exception& why) { unbidden(failure(why.what())); }));
}

// Ctrl+Z: undoes the latest action in the library under the active panel.
void Panels::undo_library() { retraced(false); }

// Ctrl+Y: redoes the latest undo in the library under the active panel.
void Panels::redo_library() { retraced(true); }

// Ctrl+Z and Ctrl+Y: the library under the active panel, its entries, and the first candidate whose
// plan has something to show (`candidates`, `hunted`). The plan window always comes, with a title
// saying which entry and from when, because Ctrl+Z out of habit can hit a tidying up from a week
// ago. Outside a library, and on This computer, the history of the panels takes its place, when
// the program keeps one: the last operation from the panels, wherever it was, with a title saying
// what it was and when. With nothing to undo, a message. The looking for the entry runs in the
// background, as a looking of the library (of the history's folder for the panels), and not while
// a job of the queue works on the library (`busy_with`).
void Panels::retraced(bool again) {
    const bool computer = active_->computer();

    if (computer && panel_history_.empty()) return;

    const std::filesystem::path where = computer ? std::filesystem::path{} : active_->where();
    const std::filesystem::path known = computer ? std::filesystem::path{} : library_root();
    const bool panel = known.empty() && !panel_history_.empty();
    const std::filesystem::path root = panel ? panel_history_ : known.empty() ? where : known;
    const codecs::Json json = codecs::json();

    if (busy_with(root)) return;

    const Lang& said = Lang::instance();
    const std::string looking = panel ? said.get("looking", again ? "redo_panel" : "undo_panel")
                                      : filled(said.get("looking", again ? "redo" : "undo"), {talcite::fs::to_string(root.filename())});

    if (!look_out(Work::library, root, looking)) return;

    talcite::Promise<std::optional<shelf::Library>> library =
        computer ? talcite::ready(std::optional<shelf::Library>{}) : shelf::found(where, json);

    keep_looking(
        Work::library,
        std::move(library)
            .then([json, again, history = panel_history_](std::optional<shelf::Library> on) -> talcite::Promise<Sought> {
                const bool panel = !on.has_value();

                if (panel && history.empty()) return talcite::ready(Sought{});

                const shelf::History kept{panel ? history : on->root, json};

                return kept.entries().then([kept, again, panel](std::vector<shelf::Entry> list) {
                    const auto order = std::make_shared<const std::vector<std::size_t>>(candidates(list, again));

                    return hunted(kept, std::make_shared<const std::vector<shelf::Entry>>(std::move(list)), order, 0, panel);
                });
            })
            .here()
            .then([this, again](Sought got) {
                const Lang& said = Lang::instance();

                if (!got.library) return;

                if (got.running) {
                    unbidden(note(said.get("librarymenu", again ? "redo" : "undo", "text"),
                                  filled(said.get("history", "running"), {std::to_string(got.entry.number)}), nullptr));

                    return;
                }

                if (!got.plan.has_value()) {
                    unbidden(note(said.get("librarymenu", again ? "redo" : "undo", "text"), said.get(again ? "redo" : "undo", "none"),
                                  nullptr));

                    return;
                }

                const shelf::Cause cause = got.plan->cause;

                if (got.panel) {
                    const std::chrono::sys_seconds now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());

                    offered(std::move(*got.plan), filled(said.get(again ? "panelredo" : "panelundo", "title"),
                                                         {again ? told_panel(got.entry) : told(got.entry), cells::ago(got.entry.when, now)}));

                    return;
                }

                offered(std::move(*got.plan), filled(said.get(branch(cause), "title"),
                                                     {std::to_string(got.entry.number), told(got.entry)}));
            })
            .recover([this](const std::exception& why) { unbidden(failure(why.what())); }));
}

// Undoes one chosen entry, from the message after tidying up and from the history window. An undo
// entry is reversed by a redo. The looking for its reversal runs in the background, as a looking of
// the library, and not while a job of the queue works on the library (`busy_with`).
void Panels::undo_entry(std::filesystem::path root, std::uint64_t number) {
    const codecs::Json json = codecs::json();

    if (busy_with(root)) return;

    if (!look_out(Work::library, root, filled(Lang::instance().get("looking", "undo"), {talcite::fs::to_string(root.filename())})))
        return;

    keep_looking(
        Work::library,
        shelf::History{root, json}
            .entry(number)
            .then([root, json](std::optional<shelf::Entry> found) -> talcite::Promise<Sought> {
                if (!found) return talcite::ready(Sought{true, std::nullopt, {}});

                const shelf::Entry one = *found;

                return reversal(shelf::History{root, json}, one).then([one](std::optional<shelf::Plan> plan) {
                    if (!plan) return Sought{true, std::nullopt, one, true};

                    return Sought{true, worth(*plan) ? std::move(plan) : std::nullopt, one};
                });
            })
            .here()
            .then([this](Sought got) {
                const Lang& said = Lang::instance();

                if (!got.plan.has_value()) {
                    const bool again = got.entry.cause == shelf::Cause::undo;

                    unbidden(note(said.get("librarymenu", again ? "redo" : "undo", "text"),
                                  got.running ? filled(said.get("history", "running"), {std::to_string(got.entry.number)})
                                              : said.get(again ? "redo" : "undo", "none"),
                                  nullptr));

                    return;
                }

                const shelf::Cause cause = got.plan->cause;

                offered(std::move(*got.plan), filled(said.get(branch(cause), "title"),
                                                     {std::to_string(got.entry.number), told(got.entry)}));
            })
            .recover([this](const std::exception& why) { unbidden(failure(why.what())); }));
}

// The history window of the library under the active panel; a choice from it goes to undoing an
// entry or to going back to it. Reading the history has a promise of its own (`chronicling_`), so
// opening the window breaks off no looking through the library.
void Panels::open_history() {
    if (active_->computer()) return;

    const std::filesystem::path where = active_->where();
    const codecs::Json json = codecs::json();

    chronicling_.reset();

    chronicling_.emplace(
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
// chosen one. Changes from outside twa are skipped, because they have no reversal. Asks once, and
// the return waits its turn in the queue (`Return`), with the number of the entry being undone in
// the hint line; a plan with a clash stops the chain before running, and the message at the end
// says where it stopped. The entries are read as the history window reads them (`chronicling_`). A
// library with a job of the queue on it takes no return meanwhile (`busy_with`).
void Panels::return_to(std::filesystem::path root, std::uint64_t number) {
    const codecs::Json json = codecs::json();

    if (busy_with(root)) return;

    chronicling_.reset();

    chronicling_.emplace(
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

                asked->keep(asked->on<talcite::ui::CloseEvent>([this, held, root, number, json,
                                                          later = std::move(later)](talcite::ui::CloseEvent&) {
                    const auto kept = held.lock();

                    if (!kept || kept->value() != "yes") return false;

                    queue_->add(std::make_shared<Return>(*this, shelf::History{root, json}, later, number, trash_period(settings_)));

                    return false;
                }));

                modals_->open(asked);
            })
            .recover([this](const std::exception& why) {
                failed(*modals_, why.what());
            }));
}

}
