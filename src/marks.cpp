#include "twa/marks.hpp"

#include <unordered_set>

// What a panel knows about the entries of its folder besides their listing: which are marked, and
// which wait in the queue of file operations. Both are kept by path, not by row, so a new order, a
// filter or a refresh, which give the rows other numbers, cannot move them onto other entries.
//
// A mark belongs to the folder: it survives a sift and a refresh of the same folder, also on an
// entry the filter hides, as in Midnight Commander, and goes with a change of folder (`clear`) and
// with its entry, once a refresh no longer finds it. The panel acts on the marked entries it
// shows, so the count and total of the footer are those of the shown marks (`many`, `bytes`); a
// hidden mark comes back with its entry when the filter lets it through again.
//
// Waiting in the queue outlives the folder: an entry waits until the last job holding it takes it,
// whatever folder the panel shows meanwhile, so coming back finds it still dimmed. One entry may
// wait in several jobs (copied to two places), so the jobs are counted. An entry a job has taken
// and still works on is under way, counted the same way; it is busy, as one that waits, until the
// job is done with it, and no new action takes a busy entry.
//
// The block holds no table: the panel marks the rows of its table from it after every sift, and
// tells it every change of a mark it makes itself.
namespace twa::ui {

// Whether the entry at `where` is marked, shown or not.
bool Marks::holds(const std::filesystem::path& where) const { return marked_.contains(where); }

// The folder was sifted: `whole` is everything it holds now, `shown` the places in it of what
// passes the filter. The marks of entries that are gone go too, and the count and total are those
// of the shown marks again, with the sizes the entries have now. Without marks there is nothing to
// look for, and a large folder is not walked; with them the entries are found by path without
// copying the paths.
void Marks::sifted(const std::vector<talcite::fs::Entry>& whole, const std::vector<std::size_t>& shown) {
    many_ = 0;
    bytes_ = 0;

    if (marked_.empty()) return;

    const auto hashed = [](const std::filesystem::path* one) { return PathHash{}(*one); };
    const auto same = [](const std::filesystem::path* one, const std::filesystem::path* two) { return *one == *two; };

    std::unordered_set<const std::filesystem::path*, decltype(hashed), decltype(same)> there(whole.size(), hashed, same);

    for (const talcite::fs::Entry& one : whole) there.insert(&one.where);

    std::erase_if(marked_, [&there](const auto& one) { return !there.contains(&one.first); });

    for (auto& [where, mark] : marked_) mark.shown = false;

    for (const std::size_t at : shown) {
        const talcite::fs::Entry& one = whole[at];
        const auto found = marked_.find(one.where);

        if (found == marked_.end()) continue;

        found->second = Mark{one.size, true};

        ++many_;
        bytes_ += one.size;
    }
}

// Marks a shown entry (`on`) or takes its mark off; the count and total move by this one entry, so
// holding Insert down a long folder costs a row per row.
void Marks::set(const talcite::fs::Entry& one, bool on) {
    if (!on) {
        take(one.where);

        return;
    }

    if (!marked_.emplace(one.where, Mark{one.size, true}).second) return;

    ++many_;
    bytes_ += one.size;
}

// Takes the mark off the entry at `where`, shown or hidden; an unmarked entry stays as it is.
void Marks::take(const std::filesystem::path& where) {
    const auto found = marked_.find(where);

    if (found == marked_.end()) return;

    if (found->second.shown) {
        --many_;
        bytes_ -= found->second.size;
    }

    marked_.erase(found);
}

// Forgets every mark, for another folder; what waits in the queue stays.
void Marks::clear() {
    marked_.clear();
    many_ = 0;
    bytes_ = 0;
}

// Counts the entry at `where` in (`on`) or out of one more job in `among`.
void Marks::counted(Counts& among, const std::filesystem::path& where, bool on) {
    if (on) {
        ++among[where];

        return;
    }

    const auto found = among.find(where);

    if (found == among.end()) return;

    if (--found->second == 0) among.erase(found);
}

// Counts the entry at `where` in (`on`) or out of one more job of the queue that waits for its
// turn.
void Marks::waiting(const std::filesystem::path& where, bool on) { counted(waiting_, where, on); }

// Whether the entry at `where` waits in some job of the queue.
bool Marks::waits(const std::filesystem::path& where) const { return waiting_.contains(where); }

// Counts the entry at `where` in (`on`) or out of one more job that has taken it and works on it.
void Marks::underway(const std::filesystem::path& where, bool on) { counted(underway_, where, on); }

// Whether a job of the queue waits with the entry at `where` or works on it.
bool Marks::busy(const std::filesystem::path& where) const { return waiting_.contains(where) || underway_.contains(where); }

}
