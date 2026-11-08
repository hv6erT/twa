#include "recent.hpp"

#include <filesystem>
#include <string>
#include <vector>

#include "twa/places.hpp"

#include "tal/testing.hpp"

// One rule for the lists of recent things: the shares and libraries of "This computer", the
// "Go to..." history and the command line's history.

TRIAL("Recent: the newest goes to the front, and an earlier copy leaves its place") {
    std::vector<std::string> list{"pwd", "ls", "make"};

    twa::recent(list, std::string{"ls"}, 10);

    OUGHT(list == (std::vector<std::string>{"ls", "pwd", "make"}));

    twa::recent(list, std::string{"echo"}, 10);

    OUGHT(list == (std::vector<std::string>{"echo", "ls", "pwd", "make"}));
}

TRIAL("Recent: the list keeps at most the given number, the oldest leaving first") {
    std::vector<std::string> list;

    for (const char* one : {"a", "b", "c", "d"}) twa::recent(list, std::string{one}, 3);

    OUGHT(list == (std::vector<std::string>{"d", "c", "b"}));

    // A copy brought forward does not push anything out.
    twa::recent(list, std::string{"b"}, 3);

    OUGHT(list == (std::vector<std::string>{"b", "d", "c"}));
}

// Paths are compared by the rule they are given: "x/y/../z" is the place "x/z" already listed.
TRIAL("Recent: copies are found by the given rule") {
    namespace stdfs = std::filesystem;

    std::vector<stdfs::path> list{stdfs::path{"x"} / "z", stdfs::path{"w"}};

    twa::recent(list, stdfs::path{"x"} / "y" / ".." / "z", 8, twa::same);

    SAME(list.size(), std::size_t{2});
    SAME(list.back(), stdfs::path{"w"});
}
