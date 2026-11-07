#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <chrono>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "talcite/archive.hpp"
#include "talcite/button.hpp"
#include "talcite/event.hpp"
#include "talcite/frame.hpp"
#include "talcite/fs.hpp"
#include "talcite/inset.hpp"
#include "talcite/line.hpp"
#include "talcite/skin.hpp"
#include "talcite/span.hpp"
#include "talcite/table.hpp"
#include "talcite/timer.hpp"
#include "twa/gesture.hpp"
#include "twa/history.hpp"
#include "twa/hooked.hpp"
#include "twa/layout.hpp"
#include "twa/marks.hpp"
#include "twa/order.hpp"
#include "twa/pathhash.hpp"
#include "twa/plan.hpp"
#include "twa/places.hpp"
#include "twa/quickfilter.hpp"
#include "twa/quicksearch.hpp"
#include "twa/recall.hpp"
#include "twa/shelf.hpp"
#include "twa/trail.hpp"

namespace twa::ui {

struct Inside {
    talcite::archive::Archive archive;
    std::filesystem::path inner;
    std::filesystem::path place;
    std::shared_ptr<const Inside> above;

    [[nodiscard]] const Inside& outermost() const { return above ? above->outermost() : *this; }

    [[nodiscard]] std::filesystem::path location() const { return inner.empty() ? place : place / inner; }
};

struct Bin {
    std::filesystem::path top;
    std::string library;
    std::map<std::filesystem::path, shelf::Binned> entries;
    std::chrono::days keep{};
};

struct Pointed {
    std::optional<talcite::fs::Entry> entry;
    std::optional<shelf::Item> item;
    std::optional<Place> place;
    std::string state;
    bool upward = false;
    std::filesystem::path folder{};
    std::optional<shelf::Judgment> judgment{};
    std::vector<shelf::Verdict> verdicts{};
    std::shared_ptr<const std::vector<shelf::Item>> items{};
    bool scanning = false;
    std::optional<Inside> archived{};
    std::optional<talcite::archive::Member> member{};
};

struct Tally {
    std::size_t shown = 0;
    std::size_t of = 0;

    friend bool operator==(const Tally&, const Tally&) = default;
};

class Panel : public Hooked<talcite::ui::Frame> {
public:
    explicit Panel(std::filesystem::path where = {});

    [[nodiscard]] static std::vector<std::string> columns();

    void columns(std::vector<std::string> plain, std::vector<std::string> shelved);

    void reword();

    void tidied_by(std::string shown);

    [[nodiscard]] std::string tidied_by() const;

    [[nodiscard]] const std::filesystem::path& where() const { return inside_ ? nowhere_ : where_; }

    [[nodiscard]] const std::filesystem::path& location() const { return where_; }

    void hold(std::filesystem::path where, std::vector<talcite::fs::Entry> given,
              std::optional<std::vector<shelf::Item>> items = std::nullopt,
              std::map<std::filesystem::path, shelf::Identity> remembered = {});

    void hold(std::vector<Place> given, const std::filesystem::path& focus = {});

    void hold(Inside given);

    void bin(std::optional<Bin> given);

    void bare(std::optional<std::filesystem::path> root);

    [[nodiscard]] const std::filesystem::path* bare() const { return bare_ ? &*bare_ : nullptr; }

    [[nodiscard]] const Bin* bin() const { return bin_ ? &*bin_ : nullptr; }

    [[nodiscard]] bool bin_top() const;

    [[nodiscard]] const Inside* inside() const { return inside_ ? &*inside_ : nullptr; }

    [[nodiscard]] const talcite::archive::Member* member() const;

    [[nodiscard]] const talcite::archive::Member* member(const std::filesystem::path& where) const;

    void shelve(std::vector<shelf::Item> items);

    void remember(std::filesystem::path name, shelf::Identity identity);

    void shelved(std::vector<shelf::Item> more);

    [[nodiscard]] std::vector<std::filesystem::path> ahead(const std::map<std::filesystem::path, std::size_t>& pending,
                                                         std::size_t most) const;

    [[nodiscard]] std::size_t high() const;

    [[nodiscard]] std::vector<shelf::Recalled> recalled() const;

    [[nodiscard]] const shelf::Identity* remembered(const std::filesystem::path& where) const;

    [[nodiscard]] const std::map<std::filesystem::path, shelf::Identity>& remembered() const { return remembered_; }

    void shelving(bool given);

    [[nodiscard]] bool shelving() const;

    void detailed(const Place& one);

    [[nodiscard]] bool computer() const { return computer_; }

    [[nodiscard]] const std::vector<Place>& places() const { return places_; }

    [[nodiscard]] const Place* place() const;

    void expect(const std::filesystem::path& where);

    void reading(std::optional<std::string> folder);

    [[nodiscard]] bool reading() const { return reading_.has_value(); }

    [[nodiscard]] std::size_t beat() const { return beat_; }

    [[nodiscard]] std::size_t waiting() const { return waiting_; }

    void waiting(std::size_t much);

    [[nodiscard]] std::vector<talcite::fs::Entry> entries() const;

    [[nodiscard]] std::span<const talcite::fs::Entry> listing() const;

    [[nodiscard]] const talcite::fs::Entry& entry(std::size_t at) const { return whole_[shown_[at]]; }

    [[nodiscard]] const talcite::fs::Entry* current() const;

    [[nodiscard]] Pointed pointed() const;

    [[nodiscard]] bool upward() const;

    [[nodiscard]] const std::vector<shelf::Item>& items() const { return items_; }

    [[nodiscard]] const shelf::Item* item() const;

    void weighed(const std::filesystem::path& item, std::uintmax_t size);

    void lensed();

    [[nodiscard]] bool lens_due() const { return lens_due_; }

    [[nodiscard]] char32_t sign(std::string_view key) const;

    [[nodiscard]] const talcite::ui::Skin& worn() const;

    void judged(std::vector<shelf::Judgment> given);

    [[nodiscard]] const shelf::Judgment* judgment() const;

    [[nodiscard]] const shelf::Judgment* judgment(const std::filesystem::path& where) const;

    [[nodiscard]] bool shelved() const { return shelved_; }

    void library_root(std::filesystem::path given);

    [[nodiscard]] const std::filesystem::path& library_root() const { return library_root_; }

    [[nodiscard]] bool only() const { return only_; }

    void only(bool given);

    void pick();

    [[nodiscard]] const std::shared_ptr<talcite::ui::Table>& table() const { return table_; }

    [[nodiscard]] const Sort& sort() const { return sort_; }

    void sort(Sort given);

    [[nodiscard]] const Filter& filter() const { return filter_; }

    void filter(Filter given);

    [[nodiscard]] bool filtered() const;

    [[nodiscard]] const Tally& tally() const { return tally_; }

    [[nodiscard]] std::vector<std::string> values_of(Order order) const;

    [[nodiscard]] Trail& trail() { return trail_; }

    [[nodiscard]] const Trail& trail() const { return trail_; }

    void trail(std::vector<std::filesystem::path> given);

    [[nodiscard]] bool hidden() const { return hidden_; }

    void hidden(bool given);

    void scrollbar(bool given);

    [[nodiscard]] bool scrollbar() const { return table_->scrollbar(); }

    [[nodiscard]] const std::string& search() const { return searching_.text(); }

    void search(std::string given);

    [[nodiscard]] bool seeking() const { return searching_.active(); }

    void seek();

    [[nodiscard]] bool narrowing() const { return narrowing_.active(); }

    [[nodiscard]] const std::string& narrowed() const { return narrowing_.text(); }

    void narrow();

    void narrow(std::string given);

    void widen();

    [[nodiscard]] std::vector<const talcite::fs::Entry*> marked() const;

    [[nodiscard]] std::vector<const talcite::fs::Entry*> targets() const;

    void mark(const Filter& how, bool on);

    void unmark(const std::filesystem::path& where);

    void queued(const std::filesystem::path& where, bool on);

    [[nodiscard]] bool queued(const std::filesystem::path& where) const;

    void underway(const std::filesystem::path& where, bool on);

    [[nodiscard]] bool busy(const std::filesystem::path& where) const;

    void invert();

    void flip();

    void marking(std::vector<Gesture> given);

    [[nodiscard]] bool marks_with(const Gesture& made) const;

    void mark_all();

    bool stretched(const talcite::ui::KeyEvent& what);

protected:
    bool handle(talcite::ui::KeyEvent& what) override;

    bool handle(talcite::ui::DoubleClickEvent& what) override;

    bool handle(talcite::ui::ClickEvent& what) override;

    void layout(talcite::ui::Size given) override;

private:
    void toggled(std::size_t at);

    void spread_marks(std::size_t from, std::size_t to, bool on);

    void marked_at(std::size_t at, bool on);

    void counted();

    [[nodiscard]] std::optional<std::size_t> row_at(talcite::ui::Spot where) const;

    enum class Keep : std::uint8_t { nothing, offset, view };

    struct Standing {
        std::filesystem::path where;
        std::string name;
        std::filesystem::path top;
        bool upmost = true;
        std::size_t offset = 0;
        std::size_t at = 0;
        bool upward = false;
        std::vector<talcite::fs::Entry> entries;
        std::vector<std::size_t> rows;
    };

    void held(std::filesystem::path where, std::vector<talcite::fs::Entry> given, std::optional<std::vector<shelf::Item>> items,
              std::map<std::filesystem::path, shelf::Identity> remembered);

    void sift();

    [[nodiscard]] std::vector<std::string> keyed() const;

    void resorted();

    [[nodiscard]] Standing standing() const;

    void sift_to(const Standing& was, Keep keep);

    [[nodiscard]] std::string pointed_name() const;

    void ordered(std::vector<talcite::fs::Entry>::iterator from, std::vector<talcite::fs::Entry>::iterator upto);

    void entitle();

    void told();

    void spread(const std::filesystem::path& focus);

    [[nodiscard]] std::vector<std::string> spoken() const;

    [[nodiscard]] const shelf::Item* placed(const std::filesystem::path& where) const;

    [[nodiscard]] Carded carded_of(const talcite::fs::Entry& one) const;

    [[nodiscard]] const shelf::Identity* known(const talcite::fs::Entry& one) const;

    void narrowed_to(bool keep);

    void readout();

    void paced();

    inline static const std::filesystem::path nowhere_{};

    std::filesystem::path where_;
    std::optional<Inside> inside_;
    std::optional<Bin> bin_;
    std::optional<std::filesystem::path> bare_;
    std::unordered_map<std::filesystem::path, std::size_t, PathHash> membered_;
    std::filesystem::path library_root_;
    std::vector<talcite::fs::Entry> whole_;
    std::vector<std::size_t> shown_;
    std::chrono::steady_clock::time_point resifted_{};
    std::vector<shelf::Item> items_;
    std::shared_ptr<const std::vector<shelf::Item>> scanned_;
    std::vector<Place> places_;
    std::unordered_map<std::filesystem::path, std::size_t, PathHash> placed_;
    std::unordered_map<const std::filesystem::path*, std::size_t, PathPointerHash, PathPointerEqual> rows_;
    std::unordered_map<std::string, shelf::Judgment> judgments_;
    std::map<std::filesystem::path, shelf::Identity> remembered_;
    std::vector<std::string> lows_;
    std::shared_ptr<talcite::ui::Table> table_;
    std::shared_ptr<talcite::ui::Line> line_;
    std::shared_ptr<talcite::ui::Span> status_;
    std::shared_ptr<Strip> strip_;
    std::shared_ptr<talcite::ui::Button> widening_;
    std::shared_ptr<talcite::ui::Inset> aside_;
    std::shared_ptr<talcite::ui::Button> halting_;
    std::shared_ptr<talcite::ui::Inset> halt_;
    std::optional<std::string> reading_;
    talcite::ui::Timer beating_;
    std::size_t beat_ = 0;
    Sort sort_;
    Filter filter_;
    Trail trail_;
    QuickSearch searching_;
    QuickFilter narrowing_;
    Marks marks_;
    SortKeys keys_;
    Tally tally_;
    std::optional<std::string> tidied_by_;
    std::optional<std::size_t> painted_;
    bool painting_ = false;
    std::vector<Gesture> marking_{Gesture{talcite::ui::Mouse::right, false, {}}, Gesture{talcite::ui::Mouse::left, false, talcite::ui::Mods{.ctrl = true}}};
    std::vector<std::string> columns_;
    std::vector<std::string> shelf_columns_;
    bool hidden_ = false;
    bool shelved_ = false;
    bool shelving_ = false;
    bool only_ = false;
    bool upward_ = false;
    bool computer_ = false;
    bool lens_due_ = false;
    std::size_t waiting_ = 0;
};

}
