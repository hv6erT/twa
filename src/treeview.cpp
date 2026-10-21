#include "twa/treeview.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/collate.hpp"
#include "talcite/encoding.hpp"
#include "talcite/fs.hpp"
#include "talcite/line.hpp"
#include "talcite/skin.hpp"
#include "talcite/span.hpp"
#include "twa/lang.hpp"
#include "twa/layout.hpp"

#include "unicode.hpp"

// The directory tree as in Midnight Commander: a figure of the folders twa knows (`DirectoryTree`),
// in place of a panel or in a window of its own. In the dynamic navigation, the default, only the
// folder above the cursor, the folders beside it and those below it stand in the figure: Up and
// Down walk among the folders beside, Left goes up, and Right goes down, rescanning a folder whose
// subfolders were never read. In the static navigation every known folder stands, and Up and Down
// walk through them all. Enter, or a double click, announces the folder under the cursor
// (`FolderEvent`): the screen sends the other panel there, or the window's panel. The search starts
// with its key (Ctrl+S): what is typed then jumps to the next folder whose name begins with it, and
// the key again goes on to the next one. The other keys of the tree (`Twig`) are announced with the
// folder under the cursor (`TreeEvent`) for the screen to carry out: Rescan, Forget, copying,
// moving, a new folder and deleting; switching the navigation is the tree's own, and is announced
// too, so that the screen keeps it in the settings.
//
// The tree reads nothing itself: it draws what it is given, and the figure is built again only when
// the tree, the folder under the cursor or the way of showing it changed. A folder that leaves the
// tree under the cursor gives the cursor to the nearest folder above it that stays.
namespace twa::ui {

namespace {

namespace stdfs = std::filesystem;

using talcite::ui::Area;
using talcite::ui::Code;
using talcite::ui::Size;

// One line of the figure: the folder, its name as it stands there, how deep it lies in the figure,
// whether each folder above it below the top still has folders after it (the upright lines, one for
// each level from the first), whether it is the last of its own level, and whether the cursor may
// stand on it while walking (in the dynamic navigation only the folders beside the cursor's).
struct Row {
    stdfs::path where;
    std::string name;
    int depth = 0;
    std::vector<bool> rails;
    bool last = true;
    bool walkable = true;
};

// What the figure was built for, so that it is built again only when one of these changed.
struct Built {
    std::uint64_t version = std::numeric_limits<std::uint64_t>::max();
    stdfs::path selected;
    bool dynamic = true;
    bool hidden = false;

    friend bool operator==(const Built&, const Built&) = default;
};

// The figure itself: the rows, the cursor, the search, and the keys and the mouse that move them.
class Grove final : public talcite::ui::Node {
public:
    // A figure of the tree; the status line under it says where the cursor stands, or what is
    // sought.
    Grove(std::shared_ptr<const DirectoryTree> tree, std::shared_ptr<talcite::ui::Span> status)
        : tree_(std::move(tree)), status_(std::move(status)), collation_(Lang::instance().code(), talcite::CollationShape{.numeric = true, .exact = false}) {}

    // The keys of the tree's actions.
    void keys(Twigs given) { keys_ = std::move(given); }

    // The keys of the tree's actions.
    [[nodiscard]] const Twigs& keys() const { return keys_; }

    // The folder another panel stands in: the cursor goes there, but only when that folder changed,
    // so that walking the tree is not undone by the panel staying where it is.
    void follow(const stdfs::path& folder) {
        if (folder == followed_) return;

        followed_ = folder;

        select(folder);
    }

    // Puts the cursor on the folder.
    void select(const stdfs::path& folder) {
        selected_ = folder.lexically_normal();
        descending_.clear();

        told();
    }

    // The folder under the cursor, as the figure now has it.
    [[nodiscard]] stdfs::path selected() {
        (void)rows();

        return selected_;
    }

    // The dynamic navigation (true) or the static one.
    void dynamic(bool given) {
        dynamic_ = given;

        told();
    }

    // Whether the navigation is the dynamic one.
    [[nodiscard]] bool dynamic() const { return dynamic_; }

    // Whether hidden folders stand in the figure.
    void hidden(bool given) { hidden_ = given; }

    // Whether the search is on.
    [[nodiscard]] bool searching() const { return searching_; }

    // What the search seeks.
    [[nodiscard]] const std::string& sought() const { return sought_; }

    // An action of the tree, from its key or from the key bar: the search and the navigation are
    // the tree's own, the rest goes to the screen with the folder under the cursor.
    void acted(Twig act) {
        const stdfs::path here = selected();

        if (act == Twig::search) {
            if (!searching_) {
                searching_ = true;
                sought_.clear();
            } else {
                seek(true);
            }

            told();

            return;
        }

        if (act == Twig::navigate) {
            dynamic_ = !dynamic_;

            told();
        }

        if (here.empty() && act != Twig::navigate) return;

        (void)trigger(TreeEvent{act, here});
    }

    // The folders of the figure, from the top.
    [[nodiscard]] std::vector<stdfs::path> shown() {
        std::vector<stdfs::path> made;

        for (const Row& one : rows()) made.push_back(one.where);

        return made;
    }

    // The status line again, after the figure has settled.
    void told() {
        if (searching_) {
            status_->text(filled(Lang::instance().get("tree", "search"), {sought_}));

            return;
        }

        status_->text(selected_.empty() ? std::string{" "} : talcite::fs::to_string(selected_));
    }

    // The figure always takes the focus.
    [[nodiscard]] bool focusable() const override { return true; }

    // The figure takes the room it is given.
    [[nodiscard]] Size wants(Size room) const override { return room; }

    // The figure holds no children.
    [[nodiscard]] int capacity() const override { return 0; }

    // The rows of the figure, built again when what they show changed; the cursor settles first on
    // a folder the tree knows.
    const std::vector<Row>& rows() {
        settle();

        const Built now{tree_->version(), selected_, dynamic_, hidden_};

        if (now == built_) return rows_;

        built_ = now;
        rows_ = dynamic_ ? dynamically() : statically();

        // A Right that rescanned a folder goes down into it once its subfolders came.
        if (!descending_.empty() && descending_ == selected_ && tree_->scanned(selected_)) {
            descending_.clear();

            if (const std::optional<std::size_t> at = cursor(); at && *at + 1 < rows_.size() && rows_[*at + 1].depth > rows_[*at].depth) {
                selected_ = rows_[*at + 1].where;

                return rows();
            }
        }

        return rows_;
    }

protected:
    // The rows from the top of the window, the cursor kept in sight; the lines in the color of the
    // rows, the names in the color of folders laid over it, and the cursor's row in the color of
    // the table's cursor while the figure has the focus, of a marked row otherwise.
    talcite::View paint(Size given, Area seen) override {
        talcite::View made{seen.size};

        const talcite::ui::Skin& how = skin();
        const talcite::Style plain = how.style("twa.table");
        const talcite::ui::Lines lines = how.lines(talcite::ui::Border::thin);

        made.fill({{-seen.at.x, -seen.at.y}, given}, plain);

        const std::vector<Row>& all = rows();
        const std::optional<std::size_t> at = cursor();

        high_ = std::max(given.high, 1);

        if (at) {
            const int row = static_cast<int>(*at);

            if (row < top_) top_ = row;
            if (row >= top_ + high_) top_ = row - high_ + 1;
        }

        top_ = std::clamp(top_, 0, std::max(static_cast<int>(all.size()) - high_, 0));

        for (int line = 0; line < high_; ++line) {
            const auto number = static_cast<std::size_t>(top_ + line);

            if (number >= all.size()) break;

            const Row& one = all[number];
            const bool here = at && *at == number;
            const talcite::Style look = !here ? plain : focused() ? how.style("twa.table.focus") : how.style("twa.table.mark");
            const int y = line - seen.at.y;

            made.fill({{-seen.at.x, y}, {given.wide, 1}}, look);

            int x = 1 - seen.at.x;

            for (const bool rail : one.rails) {
                made.put({x, y}, rail ? lines.upright : U' ', look);

                x += 2;
            }

            if (one.depth > 0) {
                made.put({x, y}, one.last ? lines.lower_left : lines.left_joint, look);
                made.put({x + 1, y}, lines.across, look);

                x += 2;
            }

            made.put({x, y}, one.name, talcite::Style::merge(look, how.style("twa.file.directory")));
        }

        return made;
    }

    // The keys of the figure: the search while it is on, the tree's actions (`keys`), Enter, and
    // the walking keys; Left and Right only in the dynamic navigation. Any other key ends the
    // search and goes on.
    bool handle(talcite::ui::KeyEvent& what) override {
        const talcite::ui::Key key = what.key();

        if (searching_ && searched(what)) return true;

        if (const std::optional<Twig> act = keys_.struck(key)) {
            acted(*act);

            return true;
        }

        if (searching_) {
            searching_ = false;

            told();
        }

        if (what.mods().ctrl || what.mods().alt) return false;

        switch (key.code()) {
            case Code::enter: chosen(); return true;
            case Code::up: return walked(-1);
            case Code::down: return walked(1);
            case Code::pageup: return walked(-high_);
            case Code::pagedown: return walked(high_);
            case Code::home: return ended(false);
            case Code::end: return ended(true);
            case Code::left: return dynamic_ && upward();
            case Code::right: return dynamic_ && downward();
            default: return false;
        }
    }

    // A click puts the cursor on the folder clicked, in the dynamic navigation on the folder above
    // or below too, which then becomes the cursor's.
    bool handle(talcite::ui::ClickEvent& what) override {
        focus();

        if (const std::optional<stdfs::path> one = under(what.where())) select(*one);

        return true;
    }

    // A double click is Enter on the folder clicked.
    bool handle(talcite::ui::DoubleClickEvent& what) override {
        const std::optional<stdfs::path> one = under(what.where());

        if (!one) return false;

        select(*one);
        chosen();

        return true;
    }

    // The wheel walks as the arrows do.
    bool handle(talcite::ui::WheelEvent& what) override {
        if (what.axis() != talcite::ui::Axis::vertical) return false;

        return walked(-what.steps());
    }

private:
    // The cursor on a folder the tree knows: the folder itself, or the nearest one above it; on the
    // first root when none is known.
    void settle() {
        stdfs::path at = selected_;

        while (!at.empty() && !tree_->knows(at)) {
            const stdfs::path up = at.parent_path();

            at = up == at ? stdfs::path{} : up;
        }

        if (at.empty()) {
            const std::vector<stdfs::path> roots = tree_->roots();

            at = roots.empty() ? stdfs::path{} : roots.front();
        }

        if (at != selected_) {
            selected_ = at;

            told();
        }
    }

    // The folders of `these` that stand in the figure, in the order of their names: hidden ones
    // only when hidden folders are shown, but the cursor's folder and those above it always.
    [[nodiscard]] std::vector<stdfs::path> sorted(std::vector<stdfs::path> these) const {
        std::erase_if(these, [this](const stdfs::path& one) {
            if (hidden_ || !tree_->hidden(one)) return false;

            const stdfs::path inner = selected_.lexically_relative(one);

            return inner.empty() || *inner.begin() == "..";
        });

        std::stable_sort(these.begin(), these.end(), [this](const stdfs::path& one, const stdfs::path& two) {
            return collation_.compare(talcite::fs::to_string(one.filename()), talcite::fs::to_string(two.filename())) < 0;
        });

        return these;
    }

    // The name a folder stands under: a root as its whole path, any other by its own name.
    [[nodiscard]] static std::string named(const stdfs::path& one) {
        return talcite::fs::to_string(rooted(one) ? one : one.filename());
    }

    // A folder and everything known below it in the figure, depth first.
    void grown(std::vector<Row>& into, const stdfs::path& folder, int depth, std::vector<bool> rails, bool last) const {
        into.push_back(Row{folder, named(folder), depth, rails, last, true});

        const std::vector<stdfs::path> inner = sorted(tree_->children(folder));

        if (depth > 0) rails.push_back(!last);

        for (std::size_t at = 0; at < inner.size(); ++at) grown(into, inner[at], depth + 1, rails, at + 1 == inner.size());
    }

    // The static figure: every root with everything known below it.
    [[nodiscard]] std::vector<Row> statically() const {
        std::vector<Row> made;

        for (const stdfs::path& root : tree_->roots()) grown(made, root, 0, {}, true);

        return made;
    }

    // The dynamic figure: the folder above the cursor's, the folders beside it, and below the
    // cursor's folder its own; only the folders beside are walked. A root has no folder above it:
    // the roots stand beside it then.
    [[nodiscard]] std::vector<Row> dynamically() const {
        std::vector<Row> made;

        if (selected_.empty()) return made;

        const bool top = rooted(selected_);
        const stdfs::path above = selected_.parent_path();
        const int depth = top ? 0 : 1;

        if (!top) made.push_back(Row{above, talcite::fs::to_string(above), 0, {}, true, false});

        const std::vector<stdfs::path> beside = top ? tree_->roots() : sorted(tree_->children(above));

        for (std::size_t at = 0; at < beside.size(); ++at) {
            const bool last = at + 1 == beside.size();

            made.push_back(Row{beside[at], named(beside[at]), depth, {}, last, true});

            if (beside[at] != selected_) continue;

            const std::vector<stdfs::path> inner = sorted(tree_->children(selected_));
            const std::vector<bool> rails = depth > 0 ? std::vector<bool>{!last} : std::vector<bool>{};

            for (std::size_t one = 0; one < inner.size(); ++one)
                made.push_back(Row{inner[one], named(inner[one]), depth + 1, rails, one + 1 == inner.size(), false});
        }

        return made;
    }

    // The row of the cursor, when the figure has it.
    [[nodiscard]] std::optional<std::size_t> cursor() const {
        for (std::size_t at = 0; at < rows_.size(); ++at)
            if (rows_[at].where == selected_) return at;

        return std::nullopt;
    }

    // The folder of the row at a point on the screen, or none.
    [[nodiscard]] std::optional<stdfs::path> under(talcite::ui::Spot where) {
        const std::vector<Row>& all = rows();
        const int line = local(where).y;

        if (line < 0) return std::nullopt;

        const auto number = static_cast<std::size_t>(top_ + line);

        if (number >= all.size()) return std::nullopt;

        return all[number].where;
    }

    // Moves the cursor by `step` walkable rows (a page is a window's height); false when it stays.
    bool walked(int step) {
        const std::vector<Row>& all = rows();
        const std::optional<std::size_t> at = cursor();

        if (!at || step == 0) return false;

        std::vector<std::size_t> walkable;
        std::size_t mine = 0;

        for (std::size_t one = 0; one < all.size(); ++one) {
            if (!all[one].walkable) continue;

            if (one == *at) mine = walkable.size();

            walkable.push_back(one);
        }

        if (walkable.empty()) return false;

        const auto last = static_cast<std::ptrdiff_t>(walkable.size()) - 1;
        const auto to = static_cast<std::size_t>(std::clamp(static_cast<std::ptrdiff_t>(mine) + step, std::ptrdiff_t{0}, last));

        if (walkable[to] == *at) return true;

        select(all[walkable[to]].where);

        return true;
    }

    // Home and End: the first or the last walkable row.
    bool ended(bool last) {
        const std::vector<Row>& all = rows();

        for (std::size_t one = 0; one < all.size(); ++one) {
            const std::size_t at = last ? all.size() - 1 - one : one;

            if (all[at].walkable) {
                select(all[at].where);

                return true;
            }
        }

        return false;
    }

    // Left: the folder above, unless the cursor stands on a root.
    bool upward() {
        const stdfs::path here = selected();

        if (here.empty() || rooted(here)) return true;

        select(here.parent_path());

        return true;
    }

    // Right: the first folder below; a folder never read is rescanned first, and the cursor goes
    // down once its subfolders came (`rows`).
    bool downward() {
        const std::vector<Row>& all = rows();
        const std::optional<std::size_t> at = cursor();

        if (!at) return true;

        if (*at + 1 < all.size() && all[*at + 1].depth > all[*at].depth) {
            select(all[*at + 1].where);

            return true;
        }

        if (!tree_->scanned(selected_)) {
            descending_ = selected_;

            (void)trigger(TreeEvent{Twig::rescan, selected_});
        }

        return true;
    }

    // Enter: the folder under the cursor is announced.
    void chosen() {
        const stdfs::path here = selected();

        if (!here.empty()) (void)trigger(FolderEvent{here});
    }

    // A key of the search: a letter seeks with it, Backspace takes the last one back, Esc ends the
    // search. Anything else is not the search's.
    bool searched(const talcite::ui::KeyEvent& what) {
        if (what.mods().ctrl || what.mods().alt) return false;

        const Code code = what.key().code();

        if (code == Code::escape) {
            searching_ = false;

            told();

            return true;
        }

        if (code == Code::backspace) {
            if (!sought_.empty()) sought_.erase(sought_.size() - 1 - trailing(sought_));

            told();

            return true;
        }

        const char32_t letter = what.key().letter();

        if (letter == 0 || letter < U' ') return false;

        sought_ += talcite::utf8::encode(letter);

        seek(false);
        told();

        return true;
    }

    // How many continuation bytes end a UTF-8 text, so that Backspace takes back a whole letter.
    [[nodiscard]] static std::size_t trailing(const std::string& text) {
        std::size_t made = 0;

        while (made + 1 < text.size() && (static_cast<unsigned char>(text[text.size() - 1 - made]) & 0xC0U) == 0x80U) ++made;

        return made;
    }

    // The next folder whose name begins with what is sought, in the order of the static figure:
    // from the cursor's folder itself while typing, after it when the search goes on (`onward`),
    // and round again from the top. The cursor stays when nothing matches.
    void seek(bool onward) {
        if (sought_.empty()) return;

        const std::vector<Row> all = statically();
        const std::string wanted = unicode::caseless(sought_);

        std::size_t from = 0;

        for (std::size_t at = 0; at < all.size(); ++at)
            if (all[at].where == selected_) from = at;

        for (std::size_t step = onward ? 1 : 0; step <= all.size(); ++step) {
            const Row& one = all[(from + step) % all.size()];

            if (unicode::caseless(talcite::fs::to_string(one.where.filename())).starts_with(wanted)) {
                select(one.where);

                return;
            }
        }
    }

    std::shared_ptr<const DirectoryTree> tree_;
    std::shared_ptr<talcite::ui::Span> status_;
    talcite::Collation collation_;
    Twigs keys_ = Twigs::built();
    std::vector<Row> rows_;
    Built built_;
    stdfs::path selected_;
    stdfs::path followed_;
    stdfs::path descending_;
    std::string sought_;
    int top_ = 0;
    int high_ = 1;
    bool dynamic_ = true;
    bool hidden_ = false;
    bool searching_ = false;
};

}

struct TreeView::Held {
    std::shared_ptr<talcite::ui::Span> status;
    std::shared_ptr<Grove> grove;
    std::shared_ptr<talcite::ui::Line> line;
    std::shared_ptr<talcite::ui::Node> body;
};

// A tree is a frame like a panel: the figure, a rule, and the status line at the bottom with the
// folder under the cursor or what the search seeks. Its role follows the figure's focus, as a
// panel's follows its table's.
TreeView::TreeView(std::shared_ptr<const DirectoryTree> tree) : kept_(std::make_unique<Held>()) {
    kept_->status = std::make_shared<talcite::ui::Span>(" ");
    kept_->grove = std::make_shared<Grove>(std::move(tree), kept_->status);
    kept_->line = std::make_shared<talcite::ui::Line>();
    kept_->body = kept_->grove;

    role("twa.panel");
    kept_->line->role("twa.panel");
    kept_->status->role("twa.panel.status");
    kept_->status->elide(talcite::ui::Elide::left);

    const auto column = std::make_shared<BottomColumn>();
    const auto strip = std::make_shared<Strip>();

    strip->children().add(kept_->status);

    column->children().add(kept_->grove);
    column->children().add(kept_->line);
    column->children().add(strip);

    children().add(column);

    keep(kept_->grove->on<talcite::ui::FocusEvent>([this](talcite::ui::FocusEvent&) {
        role("twa.panel.focus");
        kept_->line->role("twa.panel.focus");

        return false;
    }));

    keep(kept_->grove->on<talcite::ui::UnfocusEvent>([this](talcite::ui::UnfocusEvent&) {
        role("twa.panel");
        kept_->line->role("twa.panel");

        return false;
    }));

    reword();
}

// Nothing to let go of beyond the members.
TreeView::~TreeView() = default;

// The keys of the tree's actions, from the settings.
void TreeView::keys(Twigs given) { kept_->grove->keys(std::move(given)); }

// The keys of the tree's actions.
const Twigs& TreeView::keys() const { return kept_->grove->keys(); }

// The folder the other panel stands in (`Grove::follow`).
void TreeView::follow(const std::filesystem::path& folder) { kept_->grove->follow(folder); }

// Puts the cursor on the folder.
void TreeView::select(const std::filesystem::path& folder) { kept_->grove->select(folder); }

// The folder under the cursor.
std::filesystem::path TreeView::selected() { return kept_->grove->selected(); }

// The dynamic navigation (true) or the static one.
void TreeView::dynamic(bool given) { kept_->grove->dynamic(given); }

// Whether the navigation is the dynamic one.
bool TreeView::dynamic() const { return kept_->grove->dynamic(); }

// Whether hidden folders stand in the figure.
void TreeView::hidden(bool given) { kept_->grove->hidden(given); }

// The focus goes to the figure.
void TreeView::enter() { kept_->grove->focus(); }

// Whether the figure has the focus.
bool TreeView::entered() const { return kept_->grove->focused(); }

// Whether the search is on.
bool TreeView::searching() const { return kept_->grove->searching(); }

// What the search seeks.
const std::string& TreeView::sought() const { return kept_->grove->sought(); }

// An action of the tree, from its key or from the key bar (`Grove::acted`).
void TreeView::acted(Twig act) { kept_->grove->acted(act); }

// The title in the current language, and the status line again.
void TreeView::reword() {
    title(Lang::instance().get("tree", "title"));

    kept_->grove->told();
}

// The folders of the figure, from the top.
std::vector<std::filesystem::path> TreeView::shown() { return kept_->grove->shown(); }

// The figure, which takes the focus.
const std::shared_ptr<talcite::ui::Node>& TreeView::body() const { return kept_->body; }

}
