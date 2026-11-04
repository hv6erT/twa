#include "twa/treeview.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/collate.hpp"
#include "talcite/encoding.hpp"
#include "talcite/footed.hpp"
#include "talcite/fs.hpp"
#include "talcite/line.hpp"
#include "talcite/skin.hpp"
#include "talcite/span.hpp"
#include "talcite/status.hpp"
#include "twa/lang.hpp"
#include "twa/layout.hpp"
#include "twa/places.hpp"

#include "pathtree.hpp"
#include "unicode.hpp"

// The directory tree as in Midnight Commander: a figure of the folders twa knows (`DirectoryTree`),
// in place of a panel or in a window of its own. In the dynamic navigation, the default, only the
// folder above the cursor, the folders beside it and those below it stand in the figure: Up and
// Down walk among the folders beside, Left goes up, and Right goes down, rescanning a folder whose
// subfolders were never read. In the static navigation every known folder stands, and Up and Down
// walk through them all. The wheel moves the cursor through every row of the figure as it stands.
// Enter, or a double click, announces the folder under the cursor (`FolderEvent`): the screen sends
// the other panel there, or the window's panel. The search starts with its key (Ctrl+S): what is
// typed then jumps to the next folder whose name begins with it, and the key again goes on to the
// next one. The other keys of the tree (`Twig`) are announced with the folder under the cursor
// (`TreeEvent`) for the screen to carry out: Rescan, Forget, copying, moving, a new folder and
// deleting; switching the navigation is the tree's own, and is announced too, so that the screen
// keeps it in the settings.
//
// A tree that chooses a place (`aimed`), for the Browse... button of F5, F6 and Go to, asks for
// the place in its title and says in its status line where the place leads.
//
// A tree that chooses a program (`programs`), for Browse... beside the field of a program, shows
// the programs of a folder too, as leaves under its subfolders: the cursor walks folders and
// programs alike, Enter on a folder goes into it and Enter on a program announces it (`FileEvent`).
// The tree asks the screen for the programs of the folders it shows (`ListingEvent`) and is given
// them (`files`); they are not the tree's to keep, which knows only folders. A folder that is a
// program (an .app bundle on macOS) stands as a program only.
//
// The tree reads nothing itself: it draws what it is given. A folder that leaves the tree under the
// cursor gives the cursor to the nearest folder above it that stays.
namespace twa::ui {

namespace {

namespace stdfs = std::filesystem;

using talcite::ui::Area;
using talcite::ui::Code;
using talcite::ui::Size;

// One line of the figure: the folder, its name as it stands there, how deep it lies in the figure,
// whether each folder above it below the top still has folders after it (the upright lines, one for
// each level from the first), whether it is the last of its own level, whether the cursor may
// stand on it while walking (in the dynamic navigation only the folders beside the cursor's), and
// whether it is a program rather than a folder.
struct Row {
    stdfs::path where;
    std::string name;
    int depth = 0;
    std::vector<bool> rails;
    bool last = true;
    bool walkable = true;
    bool file = false;

    friend bool operator==(const Row&, const Row&) = default;
};

// A subfolder (or a program) as the figure orders it: its path, its name, the name's key in the
// order of the language, and whether it is hidden.
struct Named {
    stdfs::path where;
    std::string name;
    std::string key;
    bool hidden = false;
};

// The subfolders of a folder in the order of their names, worked out for an edition of the folder
// (`DirectoryTree::edition`) and good until the next.
struct Sorted {
    std::uint64_t edition = 0;
    std::vector<Named> all;
};

// What a figure was built for, so that it is built again only when one of these changed: the
// version of the tree, the folder it is built around, whether hidden folders are shown, and how
// many lists of programs have come.
struct Built {
    std::uint64_t version = std::numeric_limits<std::uint64_t>::max();
    stdfs::path around;
    bool hidden = false;
    std::uint64_t files = 0;

    friend bool operator==(const Built&, const Built&) = default;
};

// The figure itself: the rows, the cursor, the search, and the keys and the mouse that move them.
//
// A tree may hold tens of thousands of folders, so nothing is worked out again that did not change.
// The order of the subfolders of a folder is kept until the folder's edition changes (`ordered`).
// The static figure is built around the deepest hidden folder at or above the folder the figure
// stands around, all it takes from it, so walking does not build it again; the dynamic one is built
// around that folder, from the two orders it needs. The cursor's row is looked up once a figure or
// the cursor changed (`cursor`), and a walk that knows the row it goes to says it (`moved`).
//
// The figure stands around the cursor's folder (`around_`), except while the wheel moves the
// cursor: then it stays as it was, the cursor going through its rows, into the subfolders and up
// to the folder above, without a folder opening under the mouse (`glided`). The next key or click
// builds the figure around the cursor again (`centered`).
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

    // Puts the cursor on the folder (or the program), and the figure around it. A tree choosing a
    // program asks for the programs of the folder and of the one above it.
    void select(const stdfs::path& folder) {
        selected_ = shaped(folder);
        around_ = selected_;
        placed_ = false;
        descending_.clear();

        if (filing_ && !selected_.empty()) {
            if (!is_file(selected_)) wanted(selected_);

            if (!rooted(selected_)) wanted(selected_.parent_path());
        }

        told();
    }

    // The tree chooses a program: the programs of the folders shown stand among them.
    void programs() {
        filing_ = true;

        select(selected_);
    }

    // Whether the tree chooses a program.
    [[nodiscard]] bool filing() const { return filing_; }

    // The programs of a folder, as the screen read them; the figure is built again with them.
    void files(const stdfs::path& folder, const std::vector<DirectoryTree::Child>& found) {
        std::vector<Named> made;

        for (const DirectoryTree::Child& one : found) {
            std::string name = talcite::fs::to_string(one.where.filename());
            std::string key = collation_.key(name);

            made.push_back(Named{one.where, std::move(name), std::move(key), one.hidden});
        }

        std::stable_sort(made.begin(), made.end(), [](const Named& one, const Named& two) { return one.key < two.key; });

        files_[shaped(folder).native()] = std::move(made);
        ++filed_;
        placed_ = false;

        told();
    }

    // The program under the cursor; nothing on a folder.
    [[nodiscard]] std::optional<stdfs::path> file() {
        const stdfs::path here = selected();

        if (!is_file(here)) return std::nullopt;

        return here;
    }

    // Enter on what is under the cursor (`chosen`).
    void opened() {
        centered();
        chosen();
    }

    // The folder under the cursor, as the figure now has it.
    [[nodiscard]] stdfs::path selected() {
        (void)rows();

        return selected_;
    }

    // The dynamic navigation (true) or the static one.
    void dynamic(bool given) {
        dynamic_ = given;
        placed_ = false;

        told();
    }

    // Whether the navigation is the dynamic one.
    [[nodiscard]] bool dynamic() const { return dynamic_; }

    // Whether hidden folders stand in the figure.
    [[nodiscard]] bool hidden() const { return hidden_; }

    // Lets hidden folders into the figure, or keeps them out.
    void hidden(bool given) {
        if (hidden_ == given) return;

        hidden_ = given;

        changed();
    }

    // Whether the search is on.
    [[nodiscard]] bool searching() const { return searching_; }

    // What the search seeks.
    [[nodiscard]] const std::string& sought() const { return sought_; }

    // An action of the tree, from its key or from the key bar: the search and the navigation are
    // the tree's own, the rest goes to the screen with the folder under the cursor.
    void acted(Twig act) {
        centered();

        stdfs::path here = selected();

        // A program stands for its folder.
        if (is_file(here)) here = here.parent_path();

        // Rescan reads the programs of the folder again too.
        if (act == Twig::rescan && filing_) {
            files_.erase(here.native());
            asked_.erase(here.native());
            wanted(here);
        }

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

        if (act == Twig::navigate) dynamic(!dynamic_);

        if (here.empty() && act != Twig::navigate) return;

        (void)trigger(TreeEvent{act, here});
    }

    // The folders of the figure, from the top.
    [[nodiscard]] std::vector<stdfs::path> shown() {
        std::vector<stdfs::path> made;

        for (const Row& one : rows()) made.push_back(one.where);

        return made;
    }

    // The tree chooses a place for what keeps `rest` after it: the status line says where the
    // chosen place leads, the folder under the cursor with the rest.
    void aimed(stdfs::path rest) {
        aiming_ = true;
        rest_ = std::move(rest);

        told();
    }

    // Whether the tree chooses a place.
    [[nodiscard]] bool aiming() const { return aiming_; }

    // The status line again, after the figure has settled.
    void told() {
        if (searching_) {
            status_->text(filled(Lang::instance().get("tree", "search"), {sought_}));

            return;
        }

        if (selected_.empty()) {
            status_->text(std::string{});

            return;
        }

        if (aiming_) {
            status_->text(filled(Lang::instance().get("tree", "to"), {talcite::fs::to_string(rest_.empty() ? selected_ : selected_ / rest_)}));

            return;
        }

        status_->text(talcite::fs::to_string(selected_));
    }

    // The figure always takes the focus.
    [[nodiscard]] bool focusable() const override { return true; }

    // The figure takes the room it is given.
    [[nodiscard]] Size wants(Size room) const override { return room; }

    // The figure holds no children.
    [[nodiscard]] int capacity() const override { return 0; }

    // The rows of the figure in the navigation in use; the cursor settles first on a folder the
    // tree knows. A Right that rescanned a folder goes down into it once its subfolders came.
    const std::vector<Row>& rows() {
        settle();

        const std::vector<Row>& all = dynamic_ ? dynamically() : statically();

        if (descending_.empty() || descending_ != selected_ || !tree_->scanned(selected_) || awaited(selected_)) return all;

        descending_.clear();

        if (const std::optional<std::size_t> at = cursor(); at && *at + 1 < all.size() && all[*at + 1].depth > all[*at].depth) {
            moved(*at + 1);

            return rows();
        }

        return all;
    }

protected:
    // The rows from the top of the window, the cursor kept in sight: the rows the window shows and
    // the cursor among them, for painting. The figure is built from the tree and the cursor, so a
    // window other than the last one is a change of what the node shows.
    void layout(Size given) override {
        const std::vector<Row>& all = rows();
        const std::optional<std::size_t> at = cursor();

        high_ = std::max(given.high, 1);

        if (at) {
            const int row = static_cast<int>(*at);

            if (row < top_) top_ = row;
            if (row >= top_ + high_) top_ = row - high_ + 1;
        }

        top_ = std::clamp(top_, 0, std::max(static_cast<int>(all.size()) - high_, 0));

        const auto from = static_cast<std::size_t>(top_);
        const std::size_t upto = std::min(all.size(), from + static_cast<std::size_t>(high_));

        std::vector<Row> window(all.begin() + static_cast<std::ptrdiff_t>(std::min(from, upto)), all.begin() + static_cast<std::ptrdiff_t>(upto));
        const std::optional<std::size_t> here = at && *at >= from && *at < upto ? std::optional<std::size_t>{*at - from} : std::nullopt;

        if (window == window_ && here == here_) return;

        window_ = std::move(window);
        here_ = here;

        changed();
    }

    // The rows of the window: the lines in the color of the rows, the names in the color of folders
    // laid over it, and the cursor's row in the color of the table's cursor while the figure has
    // the focus, of a marked row otherwise.
    void paint(talcite::Canvas& onto) const override {
        const Size given = onto.size();

        const talcite::ui::Skin& how = skin();
        const talcite::Style plain = how.style("twa.table");
        const talcite::ui::Lines lines = how.lines(talcite::ui::Border::thin);

        onto.fill({{0, 0}, given}, plain);

        for (std::size_t line = 0; line < window_.size(); ++line) {
            const Row& one = window_[line];
            const bool here = here_ == line;
            const talcite::Style look = !here ? plain : focused() ? how.style("twa.table.focus") : how.style("twa.table.mark");
            const int y = static_cast<int>(line);

            onto.fill({{0, y}, {given.wide, 1}}, look);

            int x = 1;

            for (const bool rail : one.rails) {
                onto.put({x, y}, rail ? lines.upright : U' ', look);

                x += 2;
            }

            // A program hangs on the line without the stroke that leads to a folder.
            if (one.depth > 0) {
                onto.put({x, y}, one.last ? lines.lower_left : lines.left_joint, look);

                if (!one.file) onto.put({x + 1, y}, lines.across, look);

                x += 2;
            }

            onto.put({x, y}, one.name, talcite::Style::merge(look, how.style(one.file ? "twa.file.executable" : "twa.file.directory")));
        }
    }

    // The keys of the figure: the search while it is on, the tree's actions (`keys`), Enter, and
    // the walking keys; Left and Right only in the dynamic navigation. Any other key ends the
    // search and goes on.
    bool handle(talcite::ui::KeyEvent& what) override {
        const talcite::ui::Key key = what.key();

        centered();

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

        if (const std::optional<std::size_t> one = under(what.where())) moved(*one);

        return true;
    }

    // A double click is Enter on the folder clicked.
    bool handle(talcite::ui::DoubleClickEvent& what) override {
        const std::optional<std::size_t> one = under(what.where());

        if (!one) return false;

        moved(*one);
        chosen();

        return true;
    }

    // The wheel moves the cursor a row a step through the figure as it stands (`glided`). The wheel
    // over the figure is the figure's, also at its ends.
    bool handle(talcite::ui::WheelEvent& what) override {
        if (what.axis() != talcite::ui::Axis::vertical) return false;

        const std::vector<Row>& all = rows();
        const std::optional<std::size_t> at = cursor();

        if (!at || all.empty()) return true;

        const auto to = std::clamp<std::ptrdiff_t>(static_cast<std::ptrdiff_t>(*at) - what.steps(), 0,
                                                   static_cast<std::ptrdiff_t>(all.size()) - 1);

        if (static_cast<std::size_t>(to) != *at) glided(static_cast<std::size_t>(to));

        return true;
    }

private:
    // The figure around the cursor again, after the wheel moved the cursor through it.
    void centered() {
        if (around_.native() == selected_.native()) return;

        around_ = selected_;
        placed_ = false;
    }

    // The cursor goes to a row of the figure, which stays as it stands: the wheel's step.
    void glided(std::size_t row) {
        selected_ = rows()[row].where;
        at_ = row;
        placed_ = true;
        descending_.clear();

        told();
    }

    // The cursor on a folder the tree knows: the folder itself, or the nearest one above it; on the
    // first root when none is known. A figure standing around a folder that left the tree stands
    // around the cursor again.
    void settle() {
        stdfs::path at = selected_;

        while (!at.empty() && !tree_->knows(at) && !is_file(at) && !awaited(at.parent_path())) {
            const stdfs::path up = at.parent_path();

            at = up == at ? stdfs::path{} : up;
        }

        if (at.empty()) {
            const std::vector<stdfs::path> roots = tree_->roots();

            at = roots.empty() ? stdfs::path{} : roots.front();
        }

        if (at != selected_) select(at);

        if (!tree_->knows(around_) && !is_file(around_)) centered();
    }

    // The subfolders of a folder in the order of their names, with their keys worked out once per
    // edition of the folder. They come from the store `into` when it has them for this edition,
    // else from the kept ones (`sorted_`), else they are sorted anew; either way they end up in
    // `into`, found by the text of the path. A reference to an element of a hash map stays good
    // while other folders join it.
    const std::vector<Named>& ordered(const stdfs::path& folder, std::unordered_map<stdfs::path::string_type, Sorted>& into) {
        const std::uint64_t edition = tree_->edition(folder);

        if (const auto found = into.find(folder.native()); found != into.end() && found->second.edition == edition) return found->second.all;

        if (&into != &sorted_)
            if (const auto kept = sorted_.find(folder.native()); kept != sorted_.end() && kept->second.edition == edition)
                return (into[folder.native()] = std::move(kept->second)).all;

        Sorted made{edition, {}};

        for (const stdfs::path& one : tree_->children(folder)) {
            std::string name = talcite::fs::to_string(one.filename());
            std::string key = collation_.key(name);

            made.all.push_back(Named{one, std::move(name), std::move(key), tree_->hidden(one)});
        }

        std::stable_sort(made.all.begin(), made.all.end(), [](const Named& one, const Named& two) { return one.key < two.key; });

        return (into[folder.native()] = std::move(made)).all;
    }

    // Whether a subfolder (or a program) stands in the figure: hidden ones only when hidden folders
    // are shown, but the folder the figure stands around and those above it always.
    [[nodiscard]] bool visible(const Named& one) const { return !one.hidden || hidden_ || twa::within(around_, one.where); }

    // Whether a subfolder stands in the figure as a folder: visible, and no program of its folder.
    [[nodiscard]] bool foldered(const Named& one) const { return visible(one) && !is_file(one.where); }

    // The programs of a folder in the order of their names, once they came; none before, and none
    // in a tree that chooses no program.
    [[nodiscard]] const std::vector<Named>* filed_in(const stdfs::path& folder) const {
        if (!filing_) return nullptr;

        const auto found = files_.find(folder.native());

        return found == files_.end() ? nullptr : &found->second;
    }

    // Whether the path is one of the programs the figure was given for its folder.
    [[nodiscard]] bool is_file(const stdfs::path& one) const {
        const std::vector<Named>* in = filed_in(one.parent_path());

        return in != nullptr && std::any_of(in->begin(), in->end(), [&one](const Named& each) { return each.where.native() == one.native(); });
    }

    // Whether the programs of a folder were asked for and have not come yet.
    [[nodiscard]] bool awaited(const stdfs::path& folder) const {
        return filing_ && asked_.contains(folder.native()) && !files_.contains(folder.native());
    }

    // Asks the screen once for the programs of the folder.
    void wanted(const stdfs::path& folder) {
        if (!filing_ || folder.empty() || !asked_.insert(folder.native()).second) return;

        (void)trigger(ListingEvent{folder});
    }

    // The deepest hidden folder at or above the folder the figure stands around, when hidden
    // folders are not shown: the static figure shows the hidden folders on the way to that folder,
    // and only these.
    [[nodiscard]] stdfs::path exposed() const {
        if (hidden_) return {};

        for (stdfs::path at = around_; !at.empty(); at = at.parent_path()) {
            if (tree_->hidden(at)) return at;

            if (rooted(at)) break;
        }

        return {};
    }

    // The name a folder stands under: a root as its whole path, any other by its own name.
    [[nodiscard]] static std::string named(const stdfs::path& one) {
        return talcite::fs::to_string(rooted(one) ? one : one.filename());
    }

    // A folder and everything known below it in the figure, depth first, its programs after its
    // subfolders, the orders kept in `into`.
    void grown(std::unordered_map<stdfs::path::string_type, Sorted>& into, const stdfs::path& folder, std::string name, int depth, std::vector<bool> rails,
               bool last) {
        static_rows_.push_back(Row{folder, std::move(name), depth, rails, last, true});

        std::vector<const Named*> folders;
        std::vector<const Named*> leaves;

        for (const Named& one : ordered(folder, into))
            if (foldered(one)) folders.push_back(&one);

        if (const std::vector<Named>* in = filed_in(folder))
            for (const Named& one : *in)
                if (visible(one)) leaves.push_back(&one);

        const std::size_t many = folders.size() + leaves.size();

        if (depth > 0) rails.push_back(!last);

        std::size_t at = 0;

        for (const Named* one : folders) grown(into, one->where, one->name, depth + 1, rails, ++at == many);

        for (const Named* one : leaves) static_rows_.push_back(Row{one->where, one->name, depth + 1, rails, ++at == many, true, true});
    }

    // The static figure: every root with everything known below it, built again only when the tree
    // or the hidden folders on the way to the cursor changed. The orders it used are the ones kept
    // from then on, so that what left the tree leaves them too.
    const std::vector<Row>& statically() {
        const Built now{tree_->version(), exposed(), hidden_, filed_};

        if (now == static_built_) return static_rows_;

        static_built_ = now;
        static_rows_.clear();
        placed_ = false;

        std::unordered_map<stdfs::path::string_type, Sorted> into;

        for (const stdfs::path& root : tree_->roots()) grown(into, root, named(root), 0, {}, true);

        sorted_ = std::move(into);

        return static_rows_;
    }

    // The dynamic figure: the folder above the cursor's, the folders beside it, and below the
    // cursor's folder its own; only the folders beside are walked. A root has no folder above it:
    // the roots stand beside it then. The programs of a folder stand after its subfolders.
    const std::vector<Row>& dynamically() {
        const Built now{tree_->version(), around_, hidden_, filed_};

        if (now == dynamic_built_) return dynamic_rows_;

        dynamic_built_ = now;
        dynamic_rows_.clear();
        placed_ = false;

        if (around_.empty()) return dynamic_rows_;

        const bool top = rooted(around_);
        const stdfs::path above = around_.parent_path();
        const int depth = top ? 0 : 1;

        if (!top) dynamic_rows_.push_back(Row{above, talcite::fs::to_string(above), 0, {}, true, false});

        std::vector<Named> roots;

        if (top)
            for (const stdfs::path& one : tree_->roots()) roots.push_back(Named{one, named(one), {}, false});

        std::vector<const Named*> beside;
        std::size_t folders = 0;

        for (const Named& one : top ? roots : ordered(above, sorted_))
            if (foldered(one)) beside.push_back(&one);

        folders = beside.size();

        if (const std::vector<Named>* in = top ? nullptr : filed_in(above))
            for (const Named& one : *in)
                if (visible(one)) beside.push_back(&one);

        for (std::size_t at = 0; at < beside.size(); ++at) {
            const bool last = at + 1 == beside.size();
            const bool file = at >= folders;

            dynamic_rows_.push_back(Row{beside[at]->where, beside[at]->name, depth, {}, last, true, file});

            if (file || beside[at]->where.native() != around_.native()) continue;

            std::vector<const Named*> inner;
            std::size_t subfolders = 0;

            for (const Named& one : ordered(around_, sorted_))
                if (foldered(one)) inner.push_back(&one);

            subfolders = inner.size();

            if (const std::vector<Named>* in = filed_in(around_))
                for (const Named& one : *in)
                    if (visible(one)) inner.push_back(&one);

            const std::vector<bool> rails = depth > 0 ? std::vector<bool>{!last} : std::vector<bool>{};

            for (std::size_t one = 0; one < inner.size(); ++one)
                dynamic_rows_.push_back(Row{inner[one]->where, inner[one]->name, depth + 1, rails, one + 1 == inner.size(), false, one >= subfolders});
        }

        return dynamic_rows_;
    }

    // The row of the cursor in the figure in use, looked up once after the figure or the cursor
    // changed.
    [[nodiscard]] std::optional<std::size_t> cursor() {
        if (placed_) return at_;

        const std::vector<Row>& all = dynamic_ ? dynamic_rows_ : static_rows_;

        at_.reset();

        for (std::size_t one = 0; one < all.size() && !at_; ++one)
            if (all[one].where.native() == selected_.native()) at_ = one;

        placed_ = true;

        return at_;
    }

    // The cursor goes to a row of the figure in use. The static figure does not change with the
    // cursor as long as no hidden folder comes or goes on its way, so its row is known then; the
    // dynamic one is built around the cursor and finds it again.
    void moved(std::size_t row) {
        const std::vector<Row>& all = rows();

        if (row >= all.size()) return;

        select(all[row].where);

        if (!dynamic_ && static_built_ == Built{tree_->version(), exposed(), hidden_, filed_}) {
            at_ = row;
            placed_ = true;
        }
    }

    // The row at a point on the screen, or none.
    [[nodiscard]] std::optional<std::size_t> under(talcite::ui::Spot where) {
        const std::vector<Row>& all = rows();
        const int line = local(where).y;

        if (line < 0) return std::nullopt;

        const auto number = static_cast<std::size_t>(top_ + line);

        if (number >= all.size()) return std::nullopt;

        return number;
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

        if (walkable[to] != *at) moved(walkable[to]);

        return true;
    }

    // Home and End: the first or the last walkable row.
    bool ended(bool last) {
        const std::vector<Row>& all = rows();

        for (std::size_t one = 0; one < all.size(); ++one) {
            const std::size_t at = last ? all.size() - 1 - one : one;

            if (all[at].walkable) {
                moved(at);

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

        if (!at || is_file(selected_)) return true;

        if (*at + 1 < all.size() && all[*at + 1].depth > all[*at].depth) {
            moved(*at + 1);

            return true;
        }

        if (!tree_->scanned(selected_) || awaited(selected_)) {
            descending_ = selected_;

            if (!tree_->scanned(selected_)) (void)trigger(TreeEvent{Twig::rescan, selected_});
        }

        return true;
    }

    // Enter: the folder under the cursor is announced; in a tree choosing a program, a program is
    // announced, and a folder is gone into.
    void chosen() {
        const stdfs::path here = selected();

        if (here.empty()) return;

        if (!filing_) {
            (void)trigger(FolderEvent{here});

            return;
        }

        if (is_file(here)) (void)trigger(FileEvent{here});
        else (void)downward();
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

    // The next folder (or program) whose name begins with what is sought, in the order of the
    // static figure: from the cursor's folder itself while typing, after it when the search goes on
    // (`onward`), and round again from the top. The cursor stays when nothing matches.
    void seek(bool onward) {
        if (sought_.empty()) return;

        settle();

        const std::vector<Row>& all = statically();

        if (all.empty()) return;

        const std::string wanted = unicode::caseless(sought_);

        std::size_t from = 0;

        for (std::size_t at = 0; at < all.size(); ++at)
            if (all[at].where.native() == selected_.native()) from = at;

        for (std::size_t step = onward ? 1 : 0; step <= all.size(); ++step) {
            const std::size_t at = (from + step) % all.size();

            if (unicode::caseless(talcite::fs::to_string(all[at].where.filename())).starts_with(wanted)) {
                if (dynamic_) select(all[at].where);
                else moved(at);

                return;
            }
        }
    }

    std::shared_ptr<const DirectoryTree> tree_;
    std::shared_ptr<talcite::ui::Span> status_;
    talcite::Collation collation_;
    Twigs keys_ = Twigs::built();
    std::unordered_map<stdfs::path::string_type, Sorted> sorted_;
    std::unordered_map<stdfs::path::string_type, std::vector<Named>> files_;
    std::unordered_set<stdfs::path::string_type> asked_;
    std::vector<Row> static_rows_;
    std::vector<Row> dynamic_rows_;
    Built static_built_;
    Built dynamic_built_;
    stdfs::path selected_;
    stdfs::path around_;
    stdfs::path followed_;
    stdfs::path descending_;
    stdfs::path rest_;
    std::string sought_;
    std::optional<std::size_t> at_;
    std::uint64_t filed_ = 0;
    int top_ = 0;
    int high_ = 1;
    std::vector<Row> window_;
    std::optional<std::size_t> here_;
    bool placed_ = false;
    bool dynamic_ = true;
    bool hidden_ = false;
    bool searching_ = false;
    bool aiming_ = false;
    bool filing_ = false;
};

}

struct TreeView::Held {
    std::shared_ptr<talcite::ui::Span> status;
    std::shared_ptr<Strip> strip;
    std::shared_ptr<Grove> grove;
    std::shared_ptr<talcite::ui::Line> line;
    std::shared_ptr<talcite::ui::Node> body;
};

// A tree is a frame like a panel: the figure, a rule, and the status line at the bottom with the
// folder under the cursor or what the search seeks. Its role follows the figure's focus, as a
// panel's follows its table's.
TreeView::TreeView(std::shared_ptr<const DirectoryTree> tree) : kept_(std::make_unique<Held>()) {
    kept_->status = std::make_shared<talcite::ui::Status>();
    kept_->grove = std::make_shared<Grove>(std::move(tree), kept_->status);
    kept_->line = std::make_shared<talcite::ui::Line>();
    kept_->body = kept_->grove;

    role("twa.panel");
    kept_->line->role("twa.panel");
    kept_->status->role("twa.panel.status");
    kept_->status->elide(talcite::ui::Elide::left);

    const auto column = std::make_shared<talcite::ui::Footed>();
    const auto strip = std::make_shared<Strip>();

    strip->children().add(kept_->status);

    kept_->strip = strip;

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

// Whether hidden folders stand in the figure.
bool TreeView::hidden() const { return kept_->grove->hidden(); }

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

// The tree chooses a place for what keeps `rest` after it (`Grove::aimed`): the title asks for the
// place, and the status line says where it leads.
void TreeView::aimed(std::filesystem::path rest) {
    kept_->grove->aimed(std::move(rest));

    reword();
}

// Whether the tree chooses a place.
bool TreeView::aiming() const { return kept_->grove->aiming(); }

// The tree chooses a program (`Grove::programs`): the title asks for one.
void TreeView::programs() {
    kept_->grove->programs();

    reword();
}

// Whether the tree chooses a program.
bool TreeView::filing() const { return kept_->grove->filing(); }

// The programs of a folder, as the screen read them.
void TreeView::files(const std::filesystem::path& folder, const std::vector<DirectoryTree::Child>& found) { kept_->grove->files(folder, found); }

// The program under the cursor; nothing on a folder.
std::optional<std::filesystem::path> TreeView::file() { return kept_->grove->file(); }

// Enter on what is under the cursor.
void TreeView::open() { kept_->grove->opened(); }

// The title in the current language, and the status line again.
void TreeView::reword() {
    const Grove& grove = *kept_->grove;

    title(Lang::instance().get("tree", grove.aiming() ? "choose" : grove.filing() ? "program" : "title"));

    kept_->grove->told();
}

// The folders of the figure, from the top.
std::vector<std::filesystem::path> TreeView::shown() { return kept_->grove->shown(); }

// The figure, which takes the focus.
const std::shared_ptr<talcite::ui::Node>& TreeView::body() const { return kept_->body; }

// A node at the right end of the status line, such as the window's Close button, with the width it
// asks for (`Strip`); the folder under the cursor gives way to it when the line is narrow.
void TreeView::aside(std::shared_ptr<talcite::ui::Node> one) { kept_->strip->children().add(std::move(one)); }

}
