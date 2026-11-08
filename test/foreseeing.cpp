#include "future.hpp"

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <iterator>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "pathtree.hpp"
#include "tal/testing.hpp"

// The map of the future that undoing plans against: for a place on tomorrow's disk, where its thing
// lies today and whether it leaves before the step. It is checked against the plain way of asking
// the same, which goes through every planned move from the last for every question: slow, but
// obviously right. Thousands of random sequences of moves, as a disk allows them (renames of folders,
// moves in and out, the trash, moves back), must give the same answers.

namespace {

namespace stdfs = std::filesystem;

using twa::shelf::Future;

struct Shift {
    stdfs::path from;
    stdfs::path to;
};

// Whether `one` lies under `folder`, the folder itself included.
bool under(const stdfs::path& one, const stdfs::path& folder) {
    const stdfs::path inner = one.lexically_normal().lexically_relative(folder.lexically_normal());

    return !inner.empty() && *inner.begin() != "..";
}

// Where the thing that will be at `relative` lies today, asked of every planned move from the last.
stdfs::path located(stdfs::path relative, const std::vector<Shift>& planned) {
    for (auto one = planned.rbegin(); one != planned.rend(); ++one) {
        const stdfs::path inner = relative.lexically_normal().lexically_relative(one->to.lexically_normal());

        if (inner.empty() || *inner.begin() == "..") continue;

        relative = inner == "." ? one->from : one->from / inner;
    }

    return relative.lexically_normal();
}

// Whether what lies at `relative` today leaves before the step, asked of every planned move from the
// last: a move that brought something here shifts the question to its source, one that takes it
// away decides.
bool vacated(stdfs::path relative, const std::vector<Shift>& planned) {
    for (auto one = planned.rbegin(); one != planned.rend(); ++one) {
        if (under(relative, one->to)) {
            relative = located(relative, {*one});

            continue;
        }

        if (under(relative, one->from)) return true;
    }

    return false;
}

// A disk of folders and files as a set of relative paths, changed by moves the way a disk allows
// them: the source stands, the target does not, the target's folder does, and nothing moves into
// itself.
class Disk {
public:
    // The same small tree to start from in every round.
    explicit Disk(std::mt19937& random) : random_(random) {
        for (const char* one : {"a", "a/x", "a/y", "a/y/f", "b", "b/z", "c", "d", "d/e", "d/e/g", "h", ".twa", ".twa/trash"})
            here_.insert(one);
    }

    // A random move the disk allows, or nothing after a few failed tries.
    std::optional<Shift> drawn() {
        static const std::vector<std::string> names{"a", "b", "c", "d", "e", "f", "g", "x", "y", "z", "n", "m"};

        for (int tries = 0; tries < 50; ++tries) {
            std::vector<stdfs::path> all;

            for (const stdfs::path& one : here_)
                if (!under(one, ".twa")) all.push_back(one);

            if (all.empty()) return std::nullopt;

            const stdfs::path from = all[pick(all.size())];

            std::vector<stdfs::path> folders{stdfs::path{}};

            for (const stdfs::path& one : here_)
                if (!under(one, from) && !leaf(one)) folders.push_back(one);

            const stdfs::path into = folders[pick(folders.size())];
            const stdfs::path to = pick(5) == 0 ? stdfs::path{".twa"} / "trash" / std::to_string(++trashed_)
                                                : (into.empty() ? stdfs::path{names[pick(names.size())]} : into / names[pick(names.size())]);

            if (here_.contains(to) || under(to, from)) continue;

            moved(from, to);

            return Shift{from, to};
        }

        return std::nullopt;
    }

    // Every path that stands, and a few that do not.
    [[nodiscard]] std::vector<stdfs::path> asked() const {
        std::vector<stdfs::path> made(here_.begin(), here_.end());

        for (const char* one : {"a", "a/x", "q", "q/r", "b/z/w", "d/e/g/k"}) made.emplace_back(one);

        return made;
    }

private:
    // A path that cannot hold anything: a file by its name.
    static bool leaf(const stdfs::path& one) { return one.filename() == "f" || one.filename() == "g" || one.filename() == "z"; }

    // A number below `many`.
    std::size_t pick(std::size_t many) { return std::uniform_int_distribution<std::size_t>{0, many - 1}(random_); }

    // Moves a thing with everything under it.
    void moved(const stdfs::path& from, const stdfs::path& to) {
        std::vector<stdfs::path> going;

        for (const stdfs::path& one : here_)
            if (under(one, from)) going.push_back(one);

        for (const stdfs::path& one : going) {
            here_.erase(one);

            const stdfs::path inner = one.lexically_relative(from);

            here_.insert(inner == "." ? to : (to / inner).lexically_normal());
        }
    }

    std::mt19937& random_;
    std::set<stdfs::path> here_;
    std::size_t trashed_ = 0;
};

}

TRIAL("Future: the map of the future answers as every planned move asked one by one") {
    std::mt19937 random{20261012};

    std::size_t asked = 0;

    for (int round = 0; round < 2000; ++round) {
        Disk disk{random};
        Future future;
        std::vector<Shift> planned;

        const int many = 1 + static_cast<int>(random() % 12);

        for (int at = 0; at < many; ++at) {
            const std::optional<Shift> one = disk.drawn();

            if (!one) break;

            planned.push_back(*one);
            future.moved(one->from, one->to);

            for (const stdfs::path& where : disk.asked()) {
                const bool gone = vacated(where, planned);

                ++asked;

                if (future.vacated(where) != gone) {
                    OUGHT(false);

                    return;
                }

                if (!gone && future.today(where) != located(where, planned)) {
                    OUGHT(false);

                    return;
                }
            }
        }
    }

    OUGHT(asked > 100000);
}

// A thing sent back outside the library leaves its place, while the folder it lay in stays; a thing
// that comes in from outside lies today where it came from, also after a later move inside the
// library, and its place outside is never looked up.
TRIAL("Future: a thing that leaves the library leaves its place, one that comes from outside lies there today") {
    Future future;

    future.moved("A", "B");
    future.left(stdfs::path{"B"} / "film.mkv");

    OUGHT(future.vacated(stdfs::path{"B"} / "film.mkv"));
    OUGHT(!future.vacated("B"));
    SAME(future.today(stdfs::path{"B"} / "film.srt"), stdfs::path{"A"} / "film.srt");

    const stdfs::path outside = stdfs::path{"/pendrive"} / "film.mkv";

    future.came(stdfs::path{"C"} / "film.mkv", outside);

    OUGHT(!future.vacated(stdfs::path{"C"} / "film.mkv"));
    SAME(future.today(stdfs::path{"C"} / "film.mkv"), outside);

    future.moved(stdfs::path{"C"} / "film.mkv", stdfs::path{"D"} / "film.mkv");

    OUGHT(future.vacated(stdfs::path{"C"} / "film.mkv"));
    SAME(future.today(stdfs::path{"D"} / "film.mkv"), outside);
}

// How long the four thousand moves may take: a fraction of a second, and under a sanitizer, which
// checks every access and makes the same work several times slower, longer, but still far below the
// minutes of asking every planned move.
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
constexpr std::chrono::seconds planning{20};
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
constexpr std::chrono::seconds planning{20};
#else
constexpr std::chrono::seconds planning{2};
#endif
#else
constexpr std::chrono::seconds planning{2};
#endif

// Planning an undo of four thousand steps asks the map tens of thousands of times; asking every
// planned move instead would take minutes.
TRIAL("Future: four thousand planned moves take a fraction of a second") {
    Future future;

    const auto began = std::chrono::steady_clock::now();

    for (int at = 0; at < 4000; ++at) {
        const stdfs::path folder = "Film " + std::to_string(at);

        future.moved(folder / "film.mkv", stdfs::path{"Stare"} / ("film " + std::to_string(at) + ".mkv"));
        future.moved(folder, stdfs::path{".twa"} / "trash" / folder);

        for (int question = 0; question < 8; ++question) {
            (void)future.vacated(folder / "film.nfo");
            (void)future.today(stdfs::path{"Stare"} / ("film " + std::to_string(at) + ".mkv"));
        }
    }

    OUGHT(std::chrono::steady_clock::now() - began < planning);
    OUGHT(future.vacated(stdfs::path{"Film 17"} / "film.nfo"));
    OUGHT(future.today(stdfs::path{"Stare"} / "film 17.mkv") == stdfs::path{"Film 17"} / "film.mkv");
}

// The ranges of the path tree: a folder's subtree is one range of the map, also when other names
// start with the folder's name and sort between the folder and its children in a plain string order.
TRIAL("Future: a folder's subtree is one range of the path tree, whatever names lie beside it") {
    std::map<stdfs::path, int> tree;

    for (const char* one : {"a", "a-b", "a.b", "a/b", "a/b/c", "a/z", "ab", "b"}) tree.emplace(one, 0);

    twa::shelf::tree::erase_below(tree, "a");

    std::vector<stdfs::path> left;

    for (const auto& [at, value] : tree) left.push_back(at);

    OUGHT(left == std::vector<stdfs::path>{"a", "a-b", "a.b", "ab", "b"});

    tree.emplace("a/b", 1);
    tree.emplace("a/b/c", 2);

    twa::shelf::tree::move_below(tree, "a", "n");

    OUGHT(tree.contains("n/b") && tree.contains("n/b/c") && !tree.contains("a/b"));

    twa::shelf::tree::erase_under(tree, "n");

    OUGHT(!tree.contains("n/b"));
    OUGHT(twa::shelf::tree::spelled_within("a/b", "a") && !twa::shelf::tree::spelled_within("a-b", "a") && !twa::shelf::tree::spelled_within("ab", "a"));
}
