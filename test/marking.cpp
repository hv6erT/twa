#include "twa/marks.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>

#include "talcite/fs.hpp"

#include "tal/testing.hpp"

namespace {

// An entry of /dom with the given name and size.
talcite::fs::Entry entry(const char* name, std::uintmax_t size) {
    talcite::fs::Entry one;

    one.where = std::filesystem::path{"/dom"} / name;
    one.kind = talcite::fs::Kind::file;
    one.size = size;

    return one;
}

}

// Marks are kept by path, and the count and total move with every mark set or taken; setting a
// mark twice counts it once, and taking an unmarked entry changes nothing.
TRIAL("Marks: by path, with the count and total of the shown ones") {
    twa::ui::Marks one;

    const auto a = entry("a.txt", 100);
    const auto b = entry("b.txt", 2000);

    OUGHT(!one.holds(a.where));

    one.set(a, true);
    one.set(b, true);
    one.set(b, true);

    OUGHT(one.holds(a.where) && one.holds(b.where));
    SAME(one.many(), std::size_t{2});
    SAME(one.bytes(), std::uintmax_t{2100});

    one.set(a, false);
    one.take(a.where);
    one.take(entry("c.txt", 7).where);

    OUGHT(!one.holds(a.where));
    SAME(one.many(), std::size_t{1});
    SAME(one.bytes(), std::uintmax_t{2000});
}

// A sift says what the folder holds and what passes the filter: a mark the filter hides stays, out
// of the count and total, and comes back with its entry, with the size the entry has now; the mark
// of an entry gone from the folder goes. A hidden mark can be taken too.
TRIAL("Marks: a sift keeps hidden marks out of the count and drops those of entries gone") {
    twa::ui::Marks one;

    const auto a = entry("a.txt", 100);
    const auto b = entry("b.mkv", 2000);
    const auto c = entry("c.txt", 30);

    one.set(a, true);
    one.set(b, true);
    one.set(c, true);

    one.sifted({a, b, c}, {0, 2});

    OUGHT(one.holds(b.where));
    SAME(one.many(), std::size_t{2});
    SAME(one.bytes(), std::uintmax_t{130});

    one.sifted({a, entry("b.mkv", 5), c}, {0, 1, 2});

    SAME(one.many(), std::size_t{3});
    SAME(one.bytes(), std::uintmax_t{135});

    one.sifted({a, c}, {0, 1});

    OUGHT(!one.holds(b.where));
    SAME(one.many(), std::size_t{2});

    one.sifted({a, c}, {0});
    one.take(c.where);

    OUGHT(!one.holds(c.where));
    SAME(one.many(), std::size_t{1});
    SAME(one.bytes(), std::uintmax_t{100});

    one.sifted({a, c}, {0, 1});

    SAME(one.many(), std::size_t{1});
}

// Another folder forgets every mark, but not the queue: an entry waits until the last job holding
// it lets go, and a job that never held it changes nothing.
TRIAL("Marks: clearing forgets the marks, the queue counts its jobs") {
    twa::ui::Marks one;

    const auto a = entry("a.txt", 100);

    one.set(a, true);
    one.waiting(a.where, true);
    one.waiting(a.where, true);
    one.waiting(entry("b.txt", 1).where, false);

    one.clear();

    OUGHT(!one.holds(a.where));
    SAME(one.many(), std::size_t{0});
    SAME(one.bytes(), std::uintmax_t{0});
    OUGHT(one.waits(a.where));

    one.waiting(a.where, false);

    OUGHT(one.waits(a.where));

    one.waiting(a.where, false);

    OUGHT(!one.waits(a.where));
}
