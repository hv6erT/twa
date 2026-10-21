#include "census.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <set>
#include <string_view>
#include <utility>

// The statistics of a library, for Info on its root: how many items of every kind it holds, how
// many seasons and episodes its series have, how many items have their description file, their
// poster and an id in a database, from which decades they come, how large the files of every kind
// are on average, how the lens judges the items, how many entries the history of the library has
// and when the last one was, and what the pictures of the videos are (`Pictures`: the rungs of
// resolution, HDR, the proportions of the frame, the running time). Each `counted` adds one thing
// to the sums, so the window shows the census while it grows: the items first, then the pictures
// one file after another.
namespace twa::ui {

namespace {

// The proportions of a frame that have a name, by their ratio, as the census groups them; a
// frame within three per cent of one of them belongs to it.
constexpr std::array<std::pair<double, std::string_view>, 9> proportions{{{4.0 / 3.0, "4:3"},
                                                                          {1.375, "1.37:1"},
                                                                          {1.66, "1.66:1"},
                                                                          {16.0 / 9.0, "16:9"},
                                                                          {1.85, "1.85:1"},
                                                                          {2.0, "2:1"},
                                                                          {2.2, "2.20:1"},
                                                                          {2.39, "2.39:1"},
                                                                          {2.76, "2.76:1"}}};

}

// The proportions of a frame by name: the nearest named one within three per cent, otherwise the
// ratio with two decimals ("1.50:1"), always with a point; the window puts the language's mark.
std::string aspect_of(std::uint32_t wide, std::uint32_t high) {
    if (wide == 0 || high == 0) return {};

    const double ratio = static_cast<double>(wide) / static_cast<double>(high);

    std::string_view best;
    double nearest = 0.03;

    for (const auto& [value, name] : proportions) {
        const double off = std::abs(ratio - value) / value;

        if (off <= nearest) {
            nearest = off;
            best = name;
        }
    }

    if (!best.empty()) return std::string{best};

    char made[16];

    (void)std::snprintf(made, sizeof made, "%.2f:1", ratio);

    return made;
}

// One video file more: its rung, its light, its proportions and its running time, when it has a
// picture; a file that could not be read or has no picture counts as looked at, and adds nothing.
void counted(Pictures& into, const shelf::Look& one) {
    ++into.looked;

    const talcite::meta::Stream* picture = shelf::picture_of(one);

    if (picture == nullptr) return;

    if (const std::optional<std::string> rung = shelf::rung(*picture)) ++into.rungs[*rung];

    if (picture->transfer == talcite::meta::Transfer::pq) ++into.pq;
    else if (picture->transfer == talcite::meta::Transfer::hlg) ++into.hlg;

    if (picture->width && picture->height) {
        const std::string aspect = aspect_of(*picture->width, *picture->height);

        if (!aspect.empty()) ++into.aspects[aspect];
    }

    if (const std::optional<std::chrono::milliseconds> lasting = shelf::lasting(one)) into.lasting += *lasting;
}

// One item of the library: its kind, its description file, its poster, its ids, its decade.
void counted(Census& into, const shelf::Item& one) {
    ++into.items;
    ++into.kinds[one.card.identity.kind];

    if (!one.nfo.empty()) ++into.nfo;
    if (!one.poster.empty()) ++into.posters;

    if (const auto* ids = one.card.description.get<std::map<std::string, std::string>>(shelf::Trait::ids); ids != nullptr && !ids->empty())
        ++into.identified;

    if (const std::optional<int> year = one.card.identity.years.from) ++into.decades[*year / 10 * 10];
}

// The episodes of one series: how many, and in how many seasons (an episode without a season
// counts into none).
void counted(Census& into, const std::vector<shelf::Episode>& series) {
    std::set<int> seasons;

    for (const shelf::Episode& one : series)
        if (one.identity.parent && one.identity.parent->number) seasons.insert(*one.identity.parent->number);

    into.kinds[shelf::Kind::episode] += series.size();
    into.seasons += seasons.size();
}

// A video file of an item of the kind (a film, an episode): its picture, and its size into the
// average of the kind.
void counted(Census& into, const shelf::Look& one, shelf::Kind kind) {
    counted(into.pictures, one);

    into.bytes[kind] += one.size;
    ++into.sized[kind];
}

// The history of the library: how many entries, and when the last one was and what made it.
void counted(Census& into, const std::vector<shelf::Entry>& history) {
    into.entries = history.size();

    for (const shelf::Entry& one : history) {
        if (into.last && one.when < *into.last) continue;

        into.last = one.when;
        into.last_cause = one.cause;
    }
}

}
