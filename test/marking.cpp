#include "twa/marks.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>

#include "talcite/fs.hpp"

#include "proving.hpp"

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

    ought(!one.holds(a.where));

    one.set(a, true);
    one.set(b, true);
    one.set(b, true);

    ought(one.holds(a.where) && one.holds(b.where));
    same(one.many(), std::size_t{2});
    same(one.bytes(), std::uintmax_t{2100});

    one.set(a, false);
    one.take(a.where);
    one.take(entry("c.txt", 7).where);

    ought(!one.holds(a.where));
    same(one.many(), std::size_t{1});
    same(one.bytes(), std::uintmax_t{2000});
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

    one.sifted({a, b, c}, {a, c});

    ought(one.holds(b.where));
    same(one.many(), std::size_t{2});
    same(one.bytes(), std::uintmax_t{130});

    one.sifted({a, b, c}, {a, entry("b.mkv", 5), c});

    same(one.many(), std::size_t{3});
    same(one.bytes(), std::uintmax_t{135});

    one.sifted({a, c}, {a, c});

    ought(!one.holds(b.where));
    same(one.many(), std::size_t{2});

    one.sifted({a, c}, {a});
    one.take(c.where);

    ought(!one.holds(c.where));
    same(one.many(), std::size_t{1});
    same(one.bytes(), std::uintmax_t{100});

    one.sifted({a, c}, {a, c});

    same(one.many(), std::size_t{1});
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

    ought(!one.holds(a.where));
    same(one.many(), std::size_t{0});
    same(one.bytes(), std::uintmax_t{0});
    ought(one.waits(a.where));

    one.waiting(a.where, false);

    ought(one.waits(a.where));

    one.waiting(a.where, false);

    ought(!one.waits(a.where));
}
