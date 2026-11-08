#include "drafts.hpp"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <system_error>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/match.hpp"
#include "twa/plan.hpp"

#include "approvals.hpp"
#include "xml.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// A choice in the plan window settles the plan again, and asks the disk only about the item it
// changed: the rest comes from what the last settling found (`Placement::findings`). The trials
// compare that plan with one settled anew from the disk, after every kind of choice and after a
// chain of them.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

// A path from UTF-8 text.
stdfs::path pathed(const std::string& one) { return talcite::fs::from_string(one); }

// The path as UTF-8 text with forward slashes, the same on every system.
std::string slashed(const stdfs::path& one) {
    std::string made = talcite::fs::to_string(one);

    std::replace(made.begin(), made.end(), '\\', '/');

    return made;
}

// The XML codec over pugixml, for NFO files.
twa::codecs::Xml coded() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

// Writes a file under `root`, creating its folders, and gives its path.
stdfs::path put(const stdfs::path& root, const std::string& relative, const std::string& content = "x") {
    const stdfs::path where = root / pathed(relative);

    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << content;

    return where;
}

// The steps as one line of text: "made X", "X -> Y", "trash X", separated by " | ".
std::string told(const std::vector<Step>& steps) {
    std::string made;

    for (const Step& one : steps) {
        if (!made.empty()) made += " | ";

        if (const auto* step = std::get_if<Made>(&one)) made += "made " + slashed(step->at);
        else if (const auto* moved = std::get_if<Moved>(&one)) made += slashed(moved->from) + " -> " + slashed(moved->to);
        else if (const auto* trashed = std::get_if<Trashed>(&one)) made += "trash " + slashed(trashed->from);
        else if (const auto* brought = std::get_if<Brought>(&one)) made += slashed(brought->origin) + " => " + slashed(brought->at);
        else if (const auto* wrote = std::get_if<Wrote>(&one)) made += "nfo " + slashed(wrote->at);
        else made += "?";
    }

    return made;
}

// The plan's item that comes from this relative path, or null.
const Placement* at(const Plan& from, const std::string& relative) {
    for (const Placement& one : from.placements)
        if (slashed(one.from) == relative) return &one;

    return nullptr;
}


// A film candidate from TMDB with a title and a year.
Candidate filmed(const std::string& title, int year, const std::string& id) {
    Candidate made;

    made.source = "tmdb";
    made.id = id;
    made.card.identity.kind = Kind::movie;
    made.card.identity.title = title;
    made.card.identity.years.from = year;

    return made;
}

// A series candidate from TVmaze with a title and its first year.
Candidate shown(const std::string& title, int year, const std::string& id) {
    Candidate made = filmed(title, year, id);

    made.source = "tvmaze";
    made.card.identity.kind = Kind::series;

    return made;
}

// The plan in words: every item with its target, standing, steps, rival and presence, and every
// clash with its sources, in their order.
std::string written(const Plan& one) {
    std::string made;

    for (const Placement& each : one.placements)
        made += slashed(each.from) + " => " + slashed(each.to) + " [" + std::to_string(static_cast<int>(each.standing)) + "] " +
                told(each.steps) + (each.rival ? " rival " + slashed(*each.rival) : "") + (each.present ? " present" : "") + "\n";

    for (const Clash& each : one.clashes) {
        made += "clash " + slashed(each.at) + " <-";

        for (const stdfs::path& from : each.from) made += " " + slashed(from);

        made += "\n";
    }

    return made;
}

// The same plan settled anew from the disk, as if nothing had been learned before.
Plan resettled(Plan one) {
    for (Placement& each : one.placements) each.findings.reset();

    settle(one.library, one);

    return one;
}

}

// A choice about one item asks the disk only about that item; everything else comes from what the
// last settling found. Whatever the choice (onto a free place, onto a place another item aims at,
// onto a folder that stands, away from a clash, a series with an episode whose place is taken), and
// after a chain of choices, the plan is the one a settling of everything from the disk gives.
TRIAL("Plan: a choice settles as the whole plan settled anew would") {
    const stdfs::path root = nooked("twa-plan-wybor-czesciowy");

    put(root, "Heat.1995.720p.mkv");
    put(root, "Heat.1995.1080p.mkv");
    put(root, "Heat (1995)/Heat (1995).mkv");
    put(root, "Solaris.mkv");
    put(root, "Alien.mkv");
    put(root, "Zodiac (2007)/notes.txt");
    put(root, "Alien.1979/Alien.1979.mkv");
    put(root, "Alien (1979)/notes.txt");
    put(root, "Up.2009.mkv");
    put(root, "Dune/Dune.mkv");
    put(root, "Show.2005.S01E01.mkv");
    put(root, "Show.2005.S01E02.mkv");
    put(root, "Show (2005)/Season 01/Show S01E01.mkv", "other bytes");

    Library on{root, Layout::jellyfin, Realm::film};

    on.described = false;

    Plan made = planned(on, coded()).get();

    const std::vector<Ranked> offered{Ranked{filmed("Heat", 1995, "949"), 0.9}, Ranked{filmed("Zodiac", 2007, "1949"), 0.9},
                                      Ranked{filmed("Alien", 1979, "348"), 0.9}, Ranked{filmed("Up", 2009, "14160"), 0.9},
                                      Ranked{filmed("Solaris", 1972, "593"), 0.9}, Ranked{shown("Show", 2005, "77"), 0.9}};

    for (Placement& one : made.placements) one.candidates = offered;

    // Every item, every candidate, each from the plan as it came.
    for (std::size_t item = 0; item < made.placements.size(); ++item)
        for (std::size_t candidate = 0; candidate < offered.size(); ++candidate) {
            const Plan picked = chosen(made, item, candidate).get();

            SAME(written(picked), written(resettled(picked)));
        }

    // A chain of choices, each on the plan the last one left.
    Plan chain = made;

    for (std::size_t step = 0; step < 12; ++step) {
        chain = chosen(chain, (step * 5) % chain.placements.size(), (step * 3) % offered.size()).get();

        SAME(written(chain), written(resettled(chain)));
    }

    // The disk is asked about the chosen item alone: the folder that stands where Alien.1979 goes,
    // taken away after the plan, goes unseen by a choice about another item, and is seen by a
    // settling anew.
    const Placement* alien = at(made, "Alien.1979");
    const Placement* solaris = at(made, "Solaris.mkv");

    OUGHT(alien != nullptr && solaris != nullptr);

    if (alien == nullptr || solaris == nullptr) return;

    SAME(alien->standing, Standing::clashing);

    std::error_code why;

    stdfs::remove_all(root / "Alien (1979)", why);

    const Plan later = chosen(made, static_cast<std::size_t>(solaris - made.placements.data()), 4).get();

    SAME(at(later, "Alien.1979")->standing, Standing::clashing);
    OUGHT(at(resettled(later), "Alien.1979")->standing != Standing::clashing);
}

namespace {

// What a choice does to its item before it settles the plan (`chosen`): the candidate it
// follows, approved, or none and no approval; then a settling of everything from the disk.
Plan chosen_slowly(Plan plan, std::size_t item, std::optional<std::size_t> candidate) {
    Placement& one = plan.placements[item];

    one.chosen = candidate;
    one.confirmed = true;

    if (candidate) one.approval = approval_of(one.candidates[*candidate].candidate);
    else one.approval.reset();

    one = redrawn(plan.library, std::move(one));
    one.rival.reset();
    one.coming.reset();
    one.present = false;

    return resettled(std::move(plan));
}

// What an answer about a version does to its item (`rivaled`), then a settling of everything
// from the disk.
Plan rivaled_slowly(Plan plan, std::size_t item, Rivalry how) {
    Placement& one = plan.placements[item];

    one = redrawn(plan.library, std::move(one));
    one.rival.reset();
    one.coming.reset();
    one.present = false;
    one.rivalry = how;

    return resettled(std::move(plan));
}

// How many choices about the plan gave something else than the plan settled from the disk after
// the same choice: every candidate and "none of them" for every item, both answers about a version,
// and six chains of 25 mixed choices, each on the plan the last one left.
std::size_t differing(const Plan& made, const std::vector<Ranked>& offered) {
    std::size_t made_wrong = 0;

    const auto compared = [&made_wrong](const Plan& fast, const Plan& slow) {
        if (written(fast) != written(slow)) ++made_wrong;
    };

    for (std::size_t item = 0; item < made.placements.size(); ++item) {
        compared(chosen(made, item, std::nullopt).get(), chosen_slowly(made, item, std::nullopt));

        for (std::size_t candidate = 0; candidate < offered.size(); ++candidate)
            compared(chosen(made, item, candidate).get(), chosen_slowly(made, item, candidate));

        for (const Rivalry how : {Rivalry::version, Rivalry::replace})
            compared(rivaled(made, item, how).get(), rivaled_slowly(made, item, how));
    }

    for (unsigned seed = 1; seed <= 6; ++seed) {
        Plan chain = made;
        unsigned state = seed * 2654435761U;

        for (std::size_t step = 0; step < 25; ++step) {
            state = state * 1664525U + 1013904223U;

            const std::size_t item = (state >> 8) % chain.placements.size();
            const std::size_t kind = (state >> 20) % (offered.size() + 3);

            Plan next;
            Plan slow;

            if (kind < offered.size()) {
                next = chosen(chain, item, kind).get();
                slow = chosen_slowly(chain, item, kind);
            } else if (kind == offered.size()) {
                next = chosen(chain, item, std::nullopt).get();
                slow = chosen_slowly(chain, item, std::nullopt);
            } else {
                const Rivalry how = kind == offered.size() + 1 ? Rivalry::version : Rivalry::replace;

                next = rivaled(chain, item, how).get();
                slow = rivaled_slowly(chain, item, how);
            }

            compared(next, slow);
            chain = std::move(next);
        }
    }

    return made_wrong;
}

}

// The same, measured against the plan before the choice rather than after it: what the choice does
// to its item, then everything settled from the disk. A library with another version of a film, a
// copy byte for byte, a series with a taken episode, a target spelled otherwise and two items aiming
// at one folder.
TRIAL("Plan: choices and answers about versions settle as a settling from the disk would") {
    const stdfs::path root = nooked("twa-plan-wybor-porownanie");
    const std::string big(2U << 20, 'b');

    put(root, "Heat (1995)/Heat (1995).mkv", "old bytes");
    put(root, "Heat.1995.1080p.mkv", "new bytes");
    put(root, "Heat.1995.720p.mkv", "third bytes");
    put(root, "Big (2001)/Big (2001).mkv", big);
    put(root, "Big.2001.mkv", big);
    put(root, "Solaris.mkv");
    put(root, "Alien.mkv");
    put(root, "zodiac (2007)/notes.txt");
    put(root, "Zodiac.2007.mkv");
    put(root, "Up.2009.mkv");
    put(root, "Dune/Dune.mkv");
    put(root, "Show.2005.S01E01.mkv");
    put(root, "Show.2005.S01E02.mkv");
    put(root, "Show (2005)/Season 01/Show S01E01.mkv", "other bytes");

    Library on{root, Layout::jellyfin, Realm::film};

    on.described = false;

    Plan made = planned(on, coded()).get();

    const std::vector<Ranked> offered{Ranked{filmed("Heat", 1995, "949"), 0.9}, Ranked{filmed("Zodiac", 2007, "1949"), 0.9},
                                      Ranked{filmed("Alien", 1979, "348"), 0.9}, Ranked{filmed("Big", 2001, "1"), 0.9},
                                      Ranked{filmed("Up", 2009, "14160"), 0.9}, Ranked{shown("Show", 2005, "77"), 0.9}};

    for (Placement& one : made.placements) one.candidates = offered;

    SAME(differing(made, offered), std::size_t{0});
}

// The same for a drop: another version of a film in the library, a film already there byte for
// byte, things that are no films laid down as they are, a clash with a loose file, an episode and a
// folder.
TRIAL("Drop in: choices and answers about versions settle as a settling from the disk would") {
    const stdfs::path root = nooked("twa-wrzut-wybor-porownanie-lib");
    const stdfs::path down = nooked("twa-wrzut-wybor-porownanie-dl");
    const std::string big(2U << 20, 'b');

    Library on{root, Layout::jellyfin, Realm::film, true};

    founded(on, twa::codecs::json()).get();

    put(root, "Heat (1995)/Heat (1995).mkv", "old bytes");
    put(root, "Zodiac (2007)/notes.txt");
    put(root, "Big (2001)/Big (2001).mkv", big);
    put(root, "Up (2009)/Up (2009).mkv", "same up");
    put(root, "alien.mkv", "standing loose");

    const std::vector<stdfs::path> things{put(down, "heat.1995.1080p.mkv", "new bytes"),
                                          put(down, "heat.1995.720p.mkv", "third bytes"),
                                          put(down, "zodiac.mkv"),
                                          put(down, "alien.mkv"),
                                          put(down, "notes.txt"),
                                          put(down, "readme.txt"),
                                          put(down, "Up.2009/Up.2009.mkv", "same up").parent_path(),
                                          put(down, "big.mkv", big),
                                          put(down, "Show.2005.S01E01.mkv"),
                                          put(down, "Dune/Dune.mkv").parent_path()};

    Plan made = dropped(on, things, root, false, coded()).get();

    const std::vector<Ranked> offered{Ranked{filmed("Heat", 1995, "949"), 0.9}, Ranked{filmed("Zodiac", 2007, "1949"), 0.9},
                                      Ranked{filmed("Alien", 1979, "348"), 0.9}, Ranked{filmed("Up", 2009, "14160"), 0.9},
                                      Ranked{filmed("Big", 2001, "1"), 0.9}, Ranked{shown("Show", 2005, "77"), 0.9}};

    for (Placement& one : made.placements) one.candidates = offered;

    SAME(differing(made, offered), std::size_t{0});
}
