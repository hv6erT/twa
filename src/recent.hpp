#pragma once

#include <cstddef>
#include <functional>
#include <utility>
#include <vector>

namespace twa {

// Puts `one` at the front of a list of recent things, newest first. An earlier copy, by `same`,
// leaves its place, so nothing repeats, and the list keeps at most `most` entries, the oldest
// leaving first. The shares and the libraries "This computer" knows, the "Go to..." history and
// the command line's history all keep this one rule.
template <typename T, typename Same = std::equal_to<>>
void recent(std::vector<T>& list, T one, std::size_t most, Same same = {}) {
    std::erase_if(list, [&one, &same](const T& each) { return same(each, one); });

    list.insert(list.begin(), std::move(one));

    if (list.size() > most) list.resize(most);
}

}
