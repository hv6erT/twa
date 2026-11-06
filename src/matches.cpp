#include "twa/plan.hpp"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "approvals.hpp"
#include "drafts.hpp"
#include "guarded.hpp"
#include "text.hpp"

// Choices about the items of a plan, a manual search in the sources and the details of a
// candidate. Asking the sources about the items themselves, and remembering their answers, lives in
// inquiry.cpp.
namespace twa::shelf {

namespace {

// Whether the text is an IMDb number: "tt" and at least seven digits.
bool imdb_numbered(std::string_view text) {
    return text.size() >= 9 && text.starts_with("tt") &&
           std::all_of(text.begin() + 2, text.end(), [](char one) { return one >= '0' && one <= '9'; });
}

// The IMDb number the text names: the number by itself, or the one in the address of a title page
// on imdb.com, also in another language ("https://www.imdb.com/title/tt0113277/",
// "m.imdb.com/pl/title/tt0113277/?ref_=…"); nothing for anything else.
std::optional<std::string> imdb_in(std::string_view text) {
    if (imdb_numbered(text)) return std::string{text};

    const std::optional<std::vector<std::string>> path = pathed(text, "imdb.com");

    if (!path) return std::nullopt;

    const bool spoken = path->size() >= 3 && (*path)[0].size() == 2 &&
                        std::all_of((*path)[0].begin(), (*path)[0].end(), [](char one) { return one >= 'a' && one <= 'z'; });
    const std::size_t at = spoken ? 1 : 0;

    if (path->size() < at + 2 || (*path)[at] != "title" || !imdb_numbered((*path)[at + 1])) return std::nullopt;

    return (*path)[at + 1];
}

// The candidates of the first source that finds the work by its IMDb number (`identified`), asking
// the sources one after another from `at`; a refusal does not stop the asking. Nothing found with
// a refusal on the way is that refusal, the first one (`refused`): the person learns that a key is
// missing rather than that the work is unknown. Nothing found without one is an empty list.
talcite::Promise<std::vector<Candidate>> numbered_in(std::vector<talcite::Seam<Source>> these, std::size_t at, std::string imdb,
                                                     Tongue tongue, std::exception_ptr refused) {
    if (at >= these.size()) {
        if (refused) return talcite::failed<std::vector<Candidate>>(refused);

        return talcite::ready(std::vector<Candidate>{});
    }

    const talcite::Seam<Source> each = these[at];

    return guarded<std::vector<Candidate>>([&each, &imdb, &tongue] { return each.provider().identified({{"imdb", imdb}}, tongue); })
        .outcome()
        .then([these = std::move(these), at, imdb, tongue, refused](talcite::Outcome<std::vector<Candidate>> got)
                  -> talcite::Promise<std::vector<Candidate>> {
            if (got.cancelled()) throw talcite::Cancelled{};

            if (got.ok() && !got.value().empty()) return talcite::ready(std::move(got).value());

            return numbered_in(these, at + 1, imdb, tongue, refused ? refused : got.error());
        });
}

// What a link brought, with the details of each candidate, as certain as the person's word: it was
// pointed at, not guessed (`Candidate::pointed`). A candidate whose details were refused stands as
// the source gave it when it has a title; without one it is nothing to show, and when nothing is
// left, the first refusal is the answer (a cancelled asking, when there was no refusal).
talcite::Promise<std::vector<Ranked>> pointed_at(Search search, std::vector<Candidate> found) {
    for (Candidate& one : found) one.pointed = true;

    std::vector<talcite::Promise<Candidate>> each;

    for (const Candidate& one : found) each.push_back(detailed(search, one));

    return talcite::settled(std::move(each)).then([found](std::vector<talcite::Outcome<Candidate>> got) {
        std::vector<Ranked> made;
        std::exception_ptr refused;
        bool cancelled = false;

        for (std::size_t at = 0; at < got.size(); ++at) {
            if (got[at].ok()) {
                made.push_back(Ranked{std::move(got[at]).value(), 1, 1});
            } else if (!found[at].card.identity.title.empty()) {
                made.push_back(Ranked{found[at], 1, 1});
            } else if (got[at].cancelled()) {
                cancelled = true;
            } else if (!refused) {
                refused = got[at].error();
            }
        }

        if (made.empty() && refused) std::rethrow_exception(refused);

        if (made.empty() && cancelled) throw talcite::Cancelled{};

        return made;
    });
}

// The sources of the current search, in the order of the settings; this order leads when merging.
std::vector<std::string> ordered(const Search& search) {
    std::vector<std::string> made;

    for (const talcite::Seam<Source>& one : search.sources) made.emplace_back(one.provider().id());

    return made;
}

// The person's answer about a copy of another film (`Placement::twin`), from the window of the
// clash: both stay (`kept`), or this copy stays and the other goes to the library's trash in its
// place (`replacing`). A copy that stays stays as it is, with nothing to do. The other copy becomes
// the copy of this one, with its video to the trash as its only step, and is computed anew with it
// (`fresh`); without an item that holds it, nothing goes. The other copy's other videos, if it has
// versions, stay: only what this one copies goes.
void copies_kept(Plan& plan, std::size_t item, Twinned how, std::set<std::size_t>& fresh) {
    Placement& one = plan.placements[item];

    const std::filesystem::path theirs = *one.twin;

    std::optional<std::filesystem::path> mine;

    for (const Step& step : one.steps)
        if (const auto* gone = std::get_if<Trashed>(&step); gone != nullptr && !mine) mine = gone->from;

    if (how == Twinned::replacing && mine) {
        const auto holder = std::find_if(plan.placements.begin(), plan.placements.end(), [&theirs](const Placement& each) {
            return !each.twin && !each.from.empty() && meets(theirs, each.from);
        });

        if (holder != plan.placements.end()) {
            holder->twin = *mine;
            holder->to = holder->from;
            holder->steps = {Trashed{theirs}};
            holder->rival.reset();
            holder->coming.reset();

            fresh.insert(static_cast<std::size_t>(holder - plan.placements.begin()));
        }
    }

    one.twin.reset();
    one.steps.clear();
    one.to = one.from;

    fresh.insert(item);
}

// Whether a change turns an item with another way to be drawn (`Placement::otherwise`) to that way:
// a dropped file the series' source does not know, a thing of its own now, turns back to the
// episode when the change follows the series that way follows; as an episode it turns into a thing
// of its own when the change follows anything that is no series, or nothing.
bool turning(const Placement& one, const Change& change) {
    if (!one.otherwise) return false;

    const Candidate* wanted = change.chosen ? &change.candidates[*change.chosen].candidate : nullptr;

    if (!one.parts.empty()) return wanted == nullptr || wanted->card.identity.kind != Kind::series;

    const Placement& other = *one.otherwise;

    const Candidate* followed = candidate_of(other);

    return wanted != nullptr && followed != nullptr && keyed(*wanted) == keyed(*followed);
}

// The item drawn the other way (`Placement::otherwise`), with the way it was drawn kept as its
// other way, so the two may turn back and forth.
Placement turned(Placement one) {
    Placement made = *one.otherwise;

    one.otherwise.reset();
    made.otherwise = std::make_shared<const Placement>(std::move(one));

    return made;
}

}

// The person's choice: the candidate the item follows, approved (`approval_of`), or "none of them",
// in which case the item returns to the local recognition, unapproved; the flag says either is the
// person's decision. The place, steps and collisions of the whole plan are computed again;
// collisions ask the disk, so this runs on the pool.
talcite::Promise<Plan> chosen(Plan plan, std::size_t placement, std::optional<std::size_t> candidate) {
    return talcite::run(talcite::io(), [plan = std::move(plan), placement, candidate]() mutable -> Plan {
        if (placement >= plan.placements.size()) throw std::out_of_range{"There is no such placement in the plan."};

        Placement& one = plan.placements[placement];

        if (candidate && *candidate >= one.candidates.size())
            throw std::out_of_range{"There is no such candidate for the placement."};

        one.chosen = candidate;
        one.confirmed = true;

        if (candidate) one.approval = approval_of(one.candidates[*candidate].candidate);
        else one.approval.reset();

        one = redrawn(plan.library, std::move(one));

        // A new identity has a new place, so what stood at the old one or came to it with another
        // item says nothing any more, nor the names given to the versions there, nor the answers
        // about an album's tracks there.
        one.rival.reset();
        one.coming.reset();
        one.suggested.clear();
        one.contests.clear();
        one.rulings.clear();
        one.present = false;
        one.versioned.clear();
        one.displaced.clear();

        settle(plan.library, plan, std::set<std::size_t>{placement});

        return std::move(plan);
    });
}

// The plan computed anew after changes the plan window asks for: each changed item takes its
// candidates, what it follows, whether the person decided, its approval, the person's answer about
// another version (without one, the plain default, so that an answer forgotten in the window does
// not live on in the plan) and whether a dropped item comes in as it is, and gets its place and
// steps anew (`redrawn`); one approved to stay where it lies has none. A new identity has a new
// place, so what stood at the old one or came to it with another item says nothing any more. Then
// the clashes and standings of the plan, asking the disk only about the changed items, and a series
// that follows a candidate takes the years and episode titles from the source. An item with another
// way to be drawn turns to it first when the change asks for what that way follows (`turning`). An
// answer about a copy of another film (`twinned`) only says which copies stay (`copies_kept`).
talcite::Promise<Plan> drawn(Plan plan, std::vector<Change> changes, Search search, codecs::Json codec) {
    Plan made = co_await talcite::run(talcite::io(), [plan = std::move(plan), changes = std::move(changes)]() mutable -> Plan {
        std::set<std::size_t> fresh;

        for (Change& change : changes) {
            if (change.item >= plan.placements.size()) throw std::out_of_range{"There is no such placement in the plan."};

            if (change.twinned) {
                if (plan.placements[change.item].twin) copies_kept(plan, change.item, *change.twinned, fresh);

                continue;
            }

            if (change.chosen && *change.chosen >= change.candidates.size())
                throw std::out_of_range{"There is no such candidate for the placement."};

            Placement& one = plan.placements[change.item];

            if (turning(one, change)) one = turned(std::move(one));

            one.candidates = std::move(change.candidates);
            one.chosen = change.chosen;
            one.confirmed = change.confirmed;
            one.approval = std::move(change.approval);

            one.rivalry = change.rivalry.value_or(Rivalry::version);
            one.versioned = change.rivalry ? std::move(change.versioned) : std::string{};
            one.displaced = change.rivalry ? std::move(change.displaced) : std::string{};
            one.rulings = std::move(change.rulings);
            one.brought = change.brought;

            one = redrawn(plan.library, std::move(one));
            one.rival.reset();
            one.coming.reset();
            one.suggested.clear();
            one.contests.clear();
            one.present = false;

            if (one.approval && one.approval->way == Approval::Way::stays) {
                one.steps.clear();
                one.to = one.from;
            }

            fresh.insert(change.item);
        }

        settle(plan.library, plan, fresh);

        return std::move(plan);
    });

    co_return co_await aired(std::move(made), std::move(search), std::move(codec));
}

// The same from a plan that the window still shows: it is shared, not copied, and the copy the
// computation changes is made on the pool, so a click in a plan of thousands of items does not copy
// them all on the loop's thread.
talcite::Promise<Plan> drawn(std::shared_ptr<const Plan> shown, std::vector<Change> changes, Search search, codecs::Json codec) {
    return talcite::run(talcite::io(), [shown = std::move(shown)]() -> Plan { return *shown; })
        .then([changes = std::move(changes), search = std::move(search), codec = std::move(codec)](Plan plan) mutable {
            return drawn(std::move(plan), std::move(changes), std::move(search), std::move(codec));
        });
}

// The person's answer about a version (`Placement::rival`): beside the old file, or in its place;
// beside it under the name the person gave the new one (`versioned`, the proposal when empty), the
// old one under a new name too when given (`displaced`). The item gets its steps from the layout
// anew, and `settle` faces the library with them the way the answer says.
talcite::Promise<Plan> rivaled(Plan plan, std::size_t placement, Rivalry how, std::string versioned, std::string displaced) {
    return talcite::run(talcite::io(), [plan = std::move(plan), placement, how, versioned = std::move(versioned),
                                        displaced = std::move(displaced)]() mutable -> Plan {
        if (placement >= plan.placements.size()) throw std::out_of_range{"There is no such placement in the plan."};

        Placement& one = plan.placements[placement];

        one = redrawn(plan.library, std::move(one));
        one.rival.reset();
        one.coming.reset();
        one.suggested.clear();
        one.contests.clear();
        one.present = false;
        one.rivalry = how;
        one.versioned = how == Rivalry::version ? std::move(versioned) : std::string{};
        one.displaced = how == Rivalry::version ? std::move(displaced) : std::string{};

        settle(plan.library, plan, std::set<std::size_t>{placement});

        return std::move(plan);
    });
}

// The person's answers about the tracks and files an album meets in the one standing at its place
// (`Placement::contests`), each by the file coming in (`Ruling`): in place of the old one, beside
// it under the names given (the proposal when empty), or skipped. They take the place of the
// answers given before about the same files. The item gets its steps from the layout anew, and
// `settle` merges it with the album there the way the answers say.
talcite::Promise<Plan> ruled(Plan plan, std::size_t placement, std::vector<Ruling> rulings) {
    return talcite::run(talcite::io(), [plan = std::move(plan), placement, rulings = std::move(rulings)]() mutable -> Plan {
        if (placement >= plan.placements.size()) throw std::out_of_range{"There is no such placement in the plan."};

        Placement& one = plan.placements[placement];

        for (Ruling& each : rulings) {
            std::erase_if(one.rulings, [&each](const Ruling& had) { return had.incoming == each.incoming; });
            one.rulings.push_back(std::move(each));
        }

        one = redrawn(plan.library, std::move(one));
        one.contests.clear();
        one.present = false;

        settle(plan.library, plan, std::set<std::size_t>{placement});

        return std::move(plan);
    });
}

namespace {

// The answers of a manual search as they come: the candidates of each source asked, in the order
// they were asked, and the refusal to report when nobody answered.
struct Gathered {
    std::mutex guard;
    std::vector<std::vector<Candidate>> found;
    std::exception_ptr trouble;
    bool keyed = false;
    bool answered = false;
};

// Asks, all at once, the sources that know the kind; each answer goes into its own slot of
// `gathered`. Settles when every one of them has answered or refused.
talcite::Promise<void> gathered_from(const Search& search, const Identity& wanted, const std::shared_ptr<Gathered>& gathered) {
    std::vector<talcite::Promise<void>> asked;

    for (const talcite::Seam<Source>& one : search.sources) {
        if (!one.provider().suits(wanted.kind)) continue;

        std::size_t slot = 0;

        {
            const std::lock_guard<std::mutex> held{gathered->guard};

            slot = gathered->found.size();

            gathered->found.emplace_back();
        }

        asked.push_back(guarded<std::vector<Candidate>>([&one, &wanted, &search] {
                            return one.provider().seek(wanted, search.tongue);
                        })
                            .then([gathered, slot](std::vector<Candidate> got) {
                                const std::lock_guard<std::mutex> held{gathered->guard};

                                gathered->found[slot] = std::move(got);
                                gathered->answered = true;
                            })
                            .recover([gathered](const std::exception& why) {
                                const std::lock_guard<std::mutex> held{gathered->guard};

                                const auto* trouble = dynamic_cast<const SourceTrouble*>(&why);
                                const SourceTrouble::Why cause = trouble != nullptr ? trouble->why() : SourceTrouble::Why::broken;

                                // A key trouble (missing or rejected) tells the user more than a broken
                                // exchange, because there is something to do about it: once present, it
                                // stays; otherwise the latest refusal takes its place.
                                if (gathered->keyed) return;

                                gathered->keyed = cause != SourceTrouble::Why::broken;
                                // A TLS handshake failure with a reason stays as it is, so the dialog can
                                // say why the server did not answer.
                                const talcite::net::TlsTrouble* tls = insecure(why);

                                gathered->trouble = trouble != nullptr ? std::make_exception_ptr(*trouble)
                                                    : tls != nullptr   ? std::make_exception_ptr(*tls)
                                                                       : std::make_exception_ptr(SourceTrouble{cause, why.what()});
                            }));
    }

    return talcite::all(std::move(asked));
}

// The candidates gathered so far, merged into works in the order of the settings and scored
// against what the user seeks, all of them.
std::vector<Ranked> scored(Gathered& gathered, const Identity& wanted, const std::vector<std::string>& order) {
    const std::lock_guard<std::mutex> held{gathered.guard};

    std::vector<Candidate> all;

    for (const std::vector<Candidate>& some : gathered.found)
        for (const Candidate& one : some) all.push_back(one);

    Recognition ours;

    ours.identity = wanted;

    return ranked(ours, merged(std::move(all), order));
}

}

// A manual search: all sources that know the kind, at once; the candidates go into one list, are
// scored against what the user seeks, and cut to `most`. A source that refuses does not spoil the
// others' result; when none answers and some refused, the promise carries the refusal so
// that the dialog can say why there is nothing, preferring a key refusal over a broken exchange.
talcite::Promise<std::vector<Ranked>> sought(Search search, Identity wanted) {
    const auto gathered = std::make_shared<Gathered>();
    const auto kept = std::make_shared<const Search>(std::move(search));

    // The list for the dialog: the refusal when nobody answered, otherwise the best candidates.
    const auto finished = [gathered, kept, wanted] {
        std::vector<Ranked> made = scored(*gathered, wanted, ordered(*kept));

        {
            const std::lock_guard<std::mutex> held{gathered->guard};

            if (!gathered->answered && gathered->trouble) std::rethrow_exception(gathered->trouble);
        }

        if (made.size() > kept->most) made.resize(kept->most);

        return made;
    };

    return gathered_from(*kept, wanted, gathered).then(finished);
}

// The candidates an item already had, joined with the answers of every source: a candidate already
// listed (by its key or one absorbed into it) is not added twice, but what came merged with it from
// other sources joins it (`also`, and the card completed); the rest merges by work in the order of
// the sources (`merged`), and each work keeps the best score among the entries it is made of. The
// list is ordered by score again, equal scores in the order they came.
std::vector<Ranked> joined(std::vector<Ranked> had, std::vector<Ranked> found, const Search& search) {
    std::vector<Ranked> all = std::move(had);

    for (Ranked& one : found) {
        const std::string key = keyed(one.candidate);

        const auto there = std::find_if(all.begin(), all.end(), [&key](const Ranked& each) {
            return keyed(each.candidate) == key ||
                   std::find(each.candidate.also.begin(), each.candidate.also.end(), key) != each.candidate.also.end();
        });

        if (there == all.end()) {
            all.push_back(std::move(one));

            continue;
        }

        for (const std::string& absorbed : one.candidate.also)
            if (absorbed != keyed(there->candidate) &&
                std::find(there->candidate.also.begin(), there->candidate.also.end(), absorbed) == there->candidate.also.end())
                there->candidate.also.push_back(absorbed);

        completed(there->candidate.card, one.candidate.card);
    }

    std::vector<Candidate> pooled;

    for (const Ranked& one : all) pooled.push_back(one.candidate);

    std::vector<std::string> order;

    for (const talcite::Seam<Source>& one : search.sources) order.emplace_back(one.provider().id());

    std::vector<Ranked> made;

    for (Candidate& one : merged(std::move(pooled), order)) {
        Ranked ranked{one, 0.0, 0.0};
        bool first = true;

        for (const Ranked& each : all) {
            const std::string key = keyed(each.candidate);

            if (key != keyed(one) && std::find(one.also.begin(), one.also.end(), key) == one.also.end()) continue;

            if (first || each.score > ranked.score) {
                ranked.score = each.score;
                ranked.coverage = each.coverage;
            }

            first = false;
        }

        made.push_back(std::move(ranked));
    }

    std::stable_sort(made.begin(), made.end(), [](const Ranked& one, const Ranked& two) { return one.score > two.score; });

    return made;
}

// The details of a candidate, assembled from several sources. First the leading source (also one
// the person's list leaves out, when the candidate came from a link, `source_named`), whose refusal
// is a refusal of the details, and whose answer brings the poster's address as the source has it
// now. Then, at once, every other enabled source that knows the candidate:
// one absorbed when merging (`also`) gives its own details, and one that recognizes the card by its
// ids (`knows`) adds what it knows (`added`). They are combined in the order of the settings
// (`completed`), so the result does not depend on who answers first, and an earlier source wins
// over a later one. A refusal of a completing source spoils nothing: the card keeps what arrived. A
// source that added by id something the card did not have yet goes into `filled`, for the
// "Sources:" line of the hint. A series without the counts of its seasons asks the leading source
// for them too (`Source::seasons`), so the window can say how many episodes it has; a refusal there
// leaves the candidate without them and spoils nothing else.
talcite::Promise<Candidate> detailed(Search search, Candidate one) {
    const talcite::Seam<Source>* leader = source_named(search, one.source, one.pointed);

    if (leader == nullptr)
        return talcite::failed<Candidate>(std::make_exception_ptr(std::runtime_error{"There is no source for the candidate."}));

    const talcite::Seam<Source> first = *leader;

    return guarded<Candidate>([&first, &one, &search] { return first.provider().detail(one, search.tongue); })
        .then([search, one](Candidate leading) -> talcite::Promise<Candidate> {
            const Card card = leading.card;

            struct Heard {
                std::mutex guard;
                std::vector<std::optional<Card>> got;
                std::vector<bool> adding;
            };

            const auto heard = std::make_shared<Heard>();

            heard->got.resize(search.sources.size());
            heard->adding.resize(search.sources.size());

            std::vector<talcite::Promise<void>> asked;

            for (std::size_t at = 0; at < search.sources.size(); ++at) {
                const talcite::Seam<Source>& each = search.sources[at];
                const std::string id{each.provider().id()};

                if (id == one.source) continue;

                const auto absorbed = std::find_if(one.also.begin(), one.also.end(),
                                                   [&id](const std::string& key) { return key.starts_with(id + ":"); });

                const auto kept = [heard, at](Card got) {
                    const std::lock_guard<std::mutex> held{heard->guard};

                    heard->got[at] = std::move(got);
                };

                if (absorbed != one.also.end()) {
                    Candidate theirs{one.card, id, absorbed->substr(id.size() + 1), {}, {}, {}, {}, false};

                    asked.push_back(guarded<Candidate>([&each, &theirs, &search] { return each.provider().detail(theirs, search.tongue); })
                                        .then([kept](Candidate got) { kept(std::move(got.card)); }));
                } else if (each.provider().knows(card)) {
                    heard->adding[at] = true;

                    asked.push_back(guarded<Description>([&each, &card, &search] { return each.provider().added(card, search.tongue); })
                                        .then([kept](Description told) {
                                            Card made;

                                            made.description = std::move(told);

                                            kept(std::move(made));
                                        }));
                }
            }

            return settled(std::move(asked)).then([heard, search, leading = std::move(leading)](const std::vector<talcite::Outcome<void>>&) mutable {
                const std::lock_guard<std::mutex> held{heard->guard};

                Candidate made = std::move(leading);

                for (std::size_t at = 0; at < heard->got.size(); ++at) {
                    if (!heard->got[at]) continue;

                    const Card before = made.card;

                    completed(made.card, *heard->got[at]);

                    if (heard->adding[at] && made.card != before) made.filled.emplace_back(search.sources[at].provider().id());
                }

                return made;
            });
        })
        .then([first](Candidate made) -> talcite::Promise<Candidate> {
            if (made.card.identity.kind != Kind::series || !made.seasons.empty()) return talcite::ready(Candidate(std::move(made)));

            return guarded<std::map<int, int>>([&first, &made] { return first.provider().seasons(made); })
                .recover([](const std::exception&) { return std::map<int, int>{}; })
                .then([made](std::map<int, int> counts) mutable {
                    made.seasons = std::move(counts);

                    return made;
                });
        });
}

// The candidate of a work known by its ids, without searching: the first source of the person's
// list that suits the kind and whose own id the ids carry ("tmdb": "949") stands for it at once,
// with the identity and the ids as its card; otherwise the sources are asked one after another by
// the ids (`Source::identified`: TMDB by the IMDb id), and the first candidate of the kind wins. A
// source that refuses is passed over. Nothing when no source knows the work.
talcite::Promise<std::optional<Candidate>> identified(Search search, Identity known, std::map<std::string, std::string> ids) {
    if (ids.empty()) co_return std::nullopt;

    for (const talcite::Seam<Source>& each : search.sources) {
        const std::string id{each.provider().id()};

        if (const auto found = ids.find(id); found != ids.end() && !found->second.empty() && each.provider().suits(known.kind)) {
            Candidate made;

            made.card.identity = known;
            made.card.description.set(Trait::ids, ids);
            made.source = id;
            made.id = found->second;

            co_return made;
        }
    }

    for (const talcite::Seam<Source>& each : search.sources) {
        if (!each.provider().suits(known.kind)) continue;

        std::vector<Candidate> got;

        try {
            got = co_await guarded<std::vector<Candidate>>([&each, &ids, &search] { return each.provider().identified(ids, search.tongue); });
        } catch (const talcite::Cancelled&) {
            throw;
        } catch (const std::exception&) {
            continue;
        }

        for (Candidate& one : got)
            if (one.card.identity.kind == known.kind) co_return std::move(one);
    }

    co_return std::nullopt;
}

// Where the hint comes from: the leading source, those absorbed when merging, and those that
// completed the card, each once, in this order, with the address of the entry if the source knows
// it. A source the program does not have drops out, as there is nobody to ask for the address.
std::vector<Origin> origins(const Search& search, const Candidate& one) {
    std::vector<std::string> named{one.source};

    for (const std::string& key : one.also) named.push_back(key.substr(0, key.find(':')));

    for (const std::string& id : one.filled) named.push_back(id);

    std::vector<Origin> made;

    for (const std::string& id : named) {
        if (std::any_of(made.begin(), made.end(), [&id](const Origin& each) { return each.source == id; })) continue;

        if (const talcite::Seam<Source>* each = source_named(search, id, one.pointed)) made.push_back(Origin{id, each->provider().address(one.card)});
    }

    return made;
}

// The source a candidate names, by its id: from the person's list, and for a candidate the person
// pointed at with a link (`pointed`) also from the sources of the realm the list leaves out
// (`Search::unlisted`). The list says whom to ask; a link is the person's word that its source may
// answer for that one work, for its details, its address, its poster and its episodes. A source
// taken off the list stays silent about everything else, also about candidates it gave before.
// Null when there is no such source to ask.
const talcite::Seam<Source>* source_named(const Search& search, std::string_view id, bool pointed) {
    for (const talcite::Seam<Source>& each : search.sources)
        if (each.provider().id() == id) return &each;

    if (pointed)
        for (const talcite::Seam<Source>& each : search.unlisted)
            if (each.provider().id() == id) return &each;

    return nullptr;
}

// Whether the text is meant as an address and not as a title: it has a scheme, or begins with
// "www.", or is one word with a domain before its first slash ("themoviedb.org/movie/949"), or is
// an IMDb number by itself ("tt0113277"). A title that only looks like that is rare enough; the
// person can always search it without the slash.
bool linkish(std::string_view text) {
    const std::string word = trimmed(text);

    if (word.empty() || word.find_first_of(" \t") != std::string::npos) return word.find("://") != std::string::npos;

    if (word.find("://") != std::string::npos || word.starts_with("www.")) return true;

    if (imdb_in(word)) return true;

    const std::size_t slash = word.find('/');

    return slash != std::string::npos && word.substr(0, slash).find('.') != std::string::npos;
}

// What an address points at, as candidates with their details (`pointed_at`): the first source
// that reads the address as its own (`linked`) says what it points at; an IMDb address or number
// goes to the sources that find a work by its IMDb number (`identified`), one after another in the
// order of the search, the person's list first. Nothing when no source knows the address; an empty
// list when the source that knows it has nothing there.
talcite::Promise<std::optional<std::vector<Ranked>>> followed(Search search, std::string address, Kind wanted) {
    const std::string word{trimmed(address)};

    const auto given = [](std::vector<Ranked> made) { return std::optional<std::vector<Ranked>>{std::move(made)}; };

    for (const std::vector<talcite::Seam<Source>>* group : {&search.sources, &search.unlisted})
        for (const talcite::Seam<Source>& each : *group)
            if (std::optional<talcite::Promise<std::vector<Candidate>>> reading = each.provider().linked(word, wanted))
                return std::move(*reading)
                    .then([search](std::vector<Candidate> found) { return pointed_at(search, std::move(found)); })
                    .then(given);

    const std::optional<std::string> imdb = imdb_in(word);

    if (!imdb) return talcite::ready(std::optional<std::vector<Ranked>>{});

    std::vector<talcite::Seam<Source>> asked = search.sources;

    asked.insert(asked.end(), search.unlisted.begin(), search.unlisted.end());

    return numbered_in(std::move(asked), 0, *imdb, search.tongue, nullptr)
        .then([search](std::vector<Candidate> found) { return pointed_at(search, std::move(found)); })
        .then(given);
}

}
