#pragma once

#include <filesystem>
#include <iterator>
#include <map>
#include <utility>

// Paths kept in a map ordered by `std::filesystem::path`, which compares name by name. A folder's
// descendants then follow right after it, before anything that only starts with the same letters
// ("a" < "a/b" < "a/z" < "a-b" < "a.b"), so the subtree of a folder is one range of the map, found
// with one lookup.
namespace twa::shelf::tree {

// Whether `at` is `folder` or lies under it, comparing whole names spelled exactly as the map
// orders them. Only for the ranges of a map, or a sorted list, of the program's own normal paths:
// whether a place lies in a folder is otherwise asked of `twa::inside`, the one rule, which
// normalizes and compares names as the system does, and could then disagree with the order of the
// keys.
[[nodiscard]] inline bool spelled_within(const std::filesystem::path& at, const std::filesystem::path& folder) {
    auto one = at.begin();

    for (auto two = folder.begin(); two != folder.end(); ++two, ++one)
        if (one == at.end() || *one != *two) return false;

    return true;
}

// The range of the map holding `at` and everything under it.
template <typename Map>
[[nodiscard]] std::pair<typename Map::iterator, typename Map::iterator> under(Map& map, const std::filesystem::path& at) {
    auto from = map.lower_bound(at);
    auto upto = from;

    while (upto != map.end() && spelled_within(upto->first, at)) ++upto;

    return {from, upto};
}

// The range of the map holding everything under `at`, without `at` itself.
template <typename Map>
[[nodiscard]] std::pair<typename Map::iterator, typename Map::iterator> below(Map& map, const std::filesystem::path& at) {
    auto [from, upto] = under(map, at);

    if (from != upto && from->first == at) ++from;

    return {from, upto};
}

// Removes `at` and everything under it.
template <typename Map>
void erase_under(Map& map, const std::filesystem::path& at) {
    const auto [from, upto] = under(map, at);

    map.erase(from, upto);
}

// Removes everything under `at`, keeping `at` itself.
template <typename Map>
void erase_below(Map& map, const std::filesystem::path& at) {
    const auto [from, upto] = below(map, at);

    map.erase(from, upto);
}

// Moves everything under `from`, without `from` itself, to the same places under `to`. What lay
// under `to` before is replaced.
template <typename Map>
void move_below(Map& map, const std::filesystem::path& from, const std::filesystem::path& to) {
    if (from == to) return;

    Map moved;

    const auto [first, last] = below(map, from);

    for (auto one = first; one != last; ++one) moved.emplace(to / one->first.lexically_relative(from), std::move(one->second));

    map.erase(first, last);

    erase_below(map, to);

    map.merge(moved);
}

// The deepest of `at` and its ancestors that has an entry in the map and satisfies `wanted`, or
// `nullptr`.
template <typename Map, typename Wanted>
[[nodiscard]] const typename Map::value_type* deepest(const Map& map, const std::filesystem::path& at, Wanted wanted) {
    for (std::filesystem::path up = at; !up.empty(); up = up.parent_path()) {
        const auto found = map.find(up);

        if (found != map.end() && wanted(found->second)) return &*found;

        if (!up.has_parent_path()) break;
    }

    return nullptr;
}

}
