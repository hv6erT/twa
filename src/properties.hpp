#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "tal/action.hpp"
#include "tal/bytes.hpp"
#include "tal/controls.hpp"
#include "tal/document.hpp"
#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/geometry.hpp"
#include "tal/image.hpp"
#include "tal/json.hpp"
#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/meta.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"
#include "tal/views.hpp"
#include "tal/window.hpp"

#include "brainz.hpp"
#include "chips.hpp"
#include "edits.hpp"
#include "folder.hpp"
#include "following.hpp"
#include "info.hpp"
#include "inquiry.hpp"
#include "itemforms.hpp"
#include "sheet.hpp"
#include "sieve.hpp"
#include "card.hpp"

namespace twa {

struct ReturnAsked : tal::Event {
    explicit ReturnAsked(Card& from) : card(from) {}

    Card& card;
};

class PropertiesCard;

struct SaveOutcome {
    bool begun = true;
    std::vector<std::size_t> done;
    std::string trouble;
};

struct SaveAsked : tal::Event {
    SaveAsked(PropertiesCard& from, std::vector<Change> given) : card(from), changes(std::move(given)) {}

    PropertiesCard& card;
    std::vector<Change> changes;
    tal::Pending<SaveOutcome> outcome;
};

struct LinkGiven : tal::Event {
    LinkGiven(PropertiesCard& from, tal::Path at, std::string given) : card(from), where(std::move(at)), typed(std::move(given)) {}

    PropertiesCard& card;
    tal::Path where;
    std::string typed;
};

struct SaveEnded : tal::Event {
    SaveEnded(PropertiesCard& from, bool whole) : card(from), done(whole) {}

    PropertiesCard& card;
    bool done;
};

struct ValuesAsked : tal::Event {
    ValuesAsked(PropertiesCard& from, std::string row) : card(from), key(std::move(row)) {}

    PropertiesCard& card;
    std::string key;
};

struct CheckAsked : tal::Event {
    explicit CheckAsked(PropertiesCard& from) : card(from) {}

    PropertiesCard& card;
};

struct ChecksAsked : tal::Event {
    explicit ChecksAsked(PropertiesCard& from) : card(from) {}

    PropertiesCard& card;
};

struct ReportOutcome {
    std::string said;
    bool good = false;
    std::optional<tal::Path> asking{};
};

struct ReportAsked : tal::Event {
    ReportAsked(PropertiesCard& from, std::optional<tal::Spot> spot) : card(from), at(spot) {}

    PropertiesCard& card;
    std::optional<tal::Spot> at;
    tal::Pending<ReportOutcome> outcome;
};

struct SideShowAsked : tal::Event {
    SideShowAsked(PropertiesCard& from, tal::fs::Entry side) : card(from), entry(std::move(side)) {}

    PropertiesCard& card;
    tal::fs::Entry entry;
};

struct SideTrashAsked : tal::Event {
    SideTrashAsked(PropertiesCard& from, tal::fs::Entry side) : card(from), entry(std::move(side)) {}

    PropertiesCard& card;
    tal::fs::Entry entry;
};

struct ReleasesAsked : tal::Event {
    ReleasesAsked(PropertiesCard& from, bool anew) : card(from), again(anew) {}

    PropertiesCard& card;
    bool again;
};

enum class RowState { read, editable, changed, saving, saved, locked };

class PropertiesCard : public Following {
public:
    explicit PropertiesCard(tal::Port<tal::fs::Files> files, std::optional<tal::fs::Entry> entry = std::nullopt);

    PropertiesCard(tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries);

    ~PropertiesCard() override;

    [[nodiscard]] static std::shared_ptr<PropertiesCard> restored(tal::Port<tal::fs::Files> files, const tal::json::Value& record);

    [[nodiscard]] std::string kind() const override { return "properties"; }

    [[nodiscard]] std::string title() const override;

    [[nodiscard]] tal::json::Value saved() const override;

    [[nodiscard]] std::shared_ptr<View> viewed() override;

    [[nodiscard]] bool busy() const override { return !pending_.empty() || saving_; }

    [[nodiscard]] bool lasting() const override { return !passing_; }

    void make_passing();

    [[nodiscard]] const tal::Port<tal::fs::Files>& files() const { return files_; }

    [[nodiscard]] const std::vector<tal::fs::Entry>& entries() const { return entries_; }

    [[nodiscard]] const std::vector<std::optional<tal::meta::Description>>& described() const { return described_; }

    [[nodiscard]] const std::optional<Item>& item() const { return item_; }

    [[nodiscard]] const std::vector<Telecast>& telecasts() const { return telecasts_; }

    [[nodiscard]] bool reading() const;

    [[nodiscard]] const PropertySheet& sheet() const { return sheet_; }

    [[nodiscard]] SievedSheet sifted() const;

    [[nodiscard]] const PropertyFilter& filter() const { return filter_; }

    void filter(PropertyFilter one);

    [[nodiscard]] const Sieving& sieving() const { return sieving_; }

    void set_sieving(Sieving how);

    [[nodiscard]] bool pinned() const { return pinned_; }

    void pin(bool on);

    [[nodiscard]] const std::set<std::string>& changed() const { return changed_; }

    [[nodiscard]] const tal::Bytes& poster_picture() const { return poster_picture_; }

    [[nodiscard]] std::uint64_t pictured() const { return pictured_; }

    [[nodiscard]] bool poster_loading() const { return poster_loading_; }

    [[nodiscard]] std::vector<std::string> lines() const;

    void back();

    [[nodiscard]] std::shared_ptr<Inquiry> inquiry() const;

    [[nodiscard]] std::vector<Identity> identities() const;

    void toggle_season(int season);

    void open(const std::string& path);

    [[nodiscard]] const std::set<std::string>& picked() const { return picked_; }

    void pick(const std::string& key);

    [[nodiscard]] std::string copied() const;

    [[nodiscard]] const std::vector<Change>& pending() const { return pending_; }

    [[nodiscard]] std::size_t files_pending() const;

    [[nodiscard]] bool saving() const { return saving_; }

    [[nodiscard]] const std::string& trouble() const { return trouble_; }

    [[nodiscard]] bool refused() const { return refused_; }

    [[nodiscard]] std::size_t saved_count() const { return saved_.size(); }

    [[nodiscard]] RowState state_of(const SheetRow& row) const;

    [[nodiscard]] std::string locked_of(const SheetRow& row) const;

    [[nodiscard]] std::optional<std::string> give(const SheetRow& row, std::string raw);

    [[nodiscard]] std::optional<std::string> give_each(const SheetRow& row, std::vector<std::string> raws);

    [[nodiscard]] bool take_back();

    void discard();

    void save();

    void ask_values(const std::string& key);

    [[nodiscard]] bool carry();

    void calm();

    [[nodiscard]] std::vector<Edited> targets() const;

    void relook();

    void look(tal::Path where);

    void check();

    [[nodiscard]] bool printable() const { return printable_.has_value(); }

    [[nodiscard]] bool printing() const { return printing_; }

    [[nodiscard]] bool counted() const;

    void print_whole();

    [[nodiscard]] std::vector<bool> sounds() const;

    void take_checks(std::vector<std::optional<Checked>> found, std::vector<std::vector<Beside>> beside, bool album_whole);

    void set_checking(std::optional<int> percent);

    [[nodiscard]] const std::optional<int>& checking() const { return checking_; }

    [[nodiscard]] const std::vector<std::optional<Checked>>& checks() const { return checked_; }

    [[nodiscard]] const std::string& compared() const { return compared_; }

    void toggle_others();

    void toggle_best();

    [[nodiscard]] const std::optional<bool>& best() const { return best_; }

    [[nodiscard]] bool take_measured(bool album);

    [[nodiscard]] std::vector<std::optional<Track>> released_tracks() const;

    void take_releases(std::vector<Brainz> found);

    [[nodiscard]] const std::vector<Brainz>& brainz() const { return brainz_; }

    [[nodiscard]] std::vector<Change> brainz_changes(const std::string& key) const;

    [[nodiscard]] bool take_brainz(const std::string& key);

    void refresh();

    void report(std::optional<tal::Spot> at = std::nullopt);

    [[nodiscard]] const std::string& reported() const { return reported_; }

    [[nodiscard]] bool reported_good() const { return reported_good_; }

    [[nodiscard]] bool overwrites(const tal::Path& where) const { return overwriting_ && overwriting_->same(where); }

    [[nodiscard]] bool comparing() const;

    [[nodiscard]] bool comparable() const;

    [[nodiscard]] bool toggle_comparison();

    [[nodiscard]] std::size_t side() const { return side_; }

    void choose(std::size_t side);

    void show_side();

    void discard_side();

protected:
    void show(std::optional<tal::fs::Entry> entry) override;

    void follow_marks() override;

    [[nodiscard]] bool fitting(const FolderCard& source) const override;

private:
    void hold(std::vector<tal::fs::Entry> entries);

    void release();

    [[nodiscard]] tal::Task<void> show_looked(std::vector<tal::Path> where, std::uint64_t generation);

    [[nodiscard]] tal::Task<void> read(std::uint64_t generation);

    [[nodiscard]] tal::Task<void> take_save(tal::Pending<SaveOutcome> outcome, std::size_t total);

    [[nodiscard]] tal::Task<void> take_report(tal::Pending<ReportOutcome> outcome);

    [[nodiscard]] tal::Task<void> read_item(tal::fs::Entry entry, std::uint64_t generation);

    [[nodiscard]] tal::Task<void> look_up_best(Item item, std::uint64_t generation);

    [[nodiscard]] tal::Task<void> switch_best(Item item, std::uint64_t generation);

    [[nodiscard]] tal::Task<void> read_rating(std::shared_ptr<Inquiry> asking, std::uint64_t generation);

    [[nodiscard]] tal::Task<void> compare_bytes(tal::Path one, tal::Path other, std::uint64_t generation);

    [[nodiscard]] std::string row_said(const SheetRow& row) const;

    [[nodiscard]] tal::Task<void> carry_values(tal::fs::Entry from, std::vector<tal::fs::Entry> onto, std::vector<std::string> keys);

    void pend(std::vector<Change> changes);

    void make_sheet();

    [[nodiscard]] std::vector<tal::Path> paths() const;

    [[nodiscard]] tal::Task<void> print_bytes(tal::Path root, std::string place);

    tal::Port<tal::fs::Files> files_;
    std::vector<tal::fs::Entry> entries_;
    std::vector<std::optional<tal::meta::Description>> described_;
    std::vector<std::optional<tal::fs::Binned>> binned_;
    std::size_t read_ = 0;
    std::optional<Item> item_;
    std::vector<Telecast> telecasts_;
    std::string imdb_rating_;
    std::set<int> open_seasons_;
    PropertySheet base_;
    PropertySheet sheet_;
    PropertyFilter filter_;
    Sieving sieving_{.editable = true};
    bool pinned_ = false;
    std::set<std::string> changed_;
    std::set<std::string> picked_;
    std::vector<Change> pending_;
    std::vector<Edited> carried_;
    std::size_t batch_ = 0;
    bool saving_ = false;
    std::set<std::string> saved_;
    std::string trouble_;
    bool refused_ = false;
    bool waiting_ = false;
    tal::Bytes poster_picture_;
    std::uint64_t pictured_ = 0;
    bool poster_loading_ = false;
    std::uint64_t generation_ = 0;
    std::vector<std::optional<Checked>> checked_;
    std::vector<std::vector<Beside>> beside_;
    std::optional<int> checking_;
    std::string compared_;
    bool others_open_ = false;
    bool album_whole_ = false;
    std::vector<Brainz> brainz_;
    bool refreshing_ = false;
    bool merged_ = false;
    std::size_t side_ = 0;
    std::optional<bool> same_bytes_;
    bool passing_ = false;
    std::string reported_;
    bool reported_good_ = true;
    std::optional<tal::Path> overwriting_;
    std::optional<std::pair<tal::Path, std::string>> printable_;
    std::optional<Print> kept_print_;
    std::optional<Printed> counted_;
    bool printing_ = false;
    std::optional<bool> best_;
    tal::Scope looks_;
    tal::Scope saves_;
    tal::Scope reports_;
    tal::Scope wholes_;
    tal::Scope bests_;
};

class PropertiesView : public View {
public:
    explicit PropertiesView(std::shared_ptr<PropertiesCard> card);

    [[nodiscard]] PropertiesCard& properties() const;

    void focus_in() override;

    void focus_filter();

    [[nodiscard]] tal::Table& table() const;

    [[nodiscard]] tal::Table& sections() const;

    [[nodiscard]] tal::Table& actions() const;

    [[nodiscard]] std::vector<std::string> acts() const;

    [[nodiscard]] bool spinning() const { return spinner_.waiting(); }

    [[nodiscard]] tal::Field& field() const { return *field_; }

    [[nodiscard]] const std::vector<FilterSwitch*>& switches() const { return switches_; }

    [[nodiscard]] const ChipFlow& chips() const { return *chips_; }

    [[nodiscard]] const tal::Label& standing() const { return *standing_; }

    [[nodiscard]] const tal::Label& bar() const { return *bar_; }

    [[nodiscard]] bool saving_shown() const { return save_kept_ == nullptr; }

    [[nodiscard]] const tal::Button& save_button() const { return *save_button_; }

    [[nodiscard]] bool counting_shown() const { return whole_kept_ == nullptr; }

    [[nodiscard]] std::size_t section() const { return section_; }

    [[nodiscard]] std::string count() const;

    [[nodiscard]] std::vector<std::string> head() const;

    [[nodiscard]] std::vector<std::string> lines() const;

    [[nodiscard]] tal::Field* editor() const { return editor_; }

    [[nodiscard]] std::string editing() const;

    [[nodiscard]] std::string note() const;

    [[nodiscard]] bool wrong() const { return !wrong_.empty(); }

    void go_to(const std::string& key);

    [[nodiscard]] bool take_brainz();

private:
    class Rows;
    class Parts;
    class Sheet;
    class Acts;
    class Fitted;

    void show_again();

    void set_columns();

    void show_acts();

    void act(std::size_t row, std::optional<tal::Spot> at);

    void spin(bool loading);

    void turn_spinner();

    [[nodiscard]] std::string spinning_after(const std::string& text) const;

    void show_standing(const std::string& said);

    void show_bar();

    void turn_switch(std::size_t which);

    void step_section(bool forward);

    void reach(std::size_t section, bool focusing);

    void answer_key(tal::KeyEvent& what);

    void enter();

    [[nodiscard]] bool act_on_cursor(const SheetRow& row);

    void edit(const SheetRow& row);

    void answer_field_key(tal::KeyEvent& what);

    [[nodiscard]] bool take_given();

    void end_change();

    void show_notes();

    void step_date(bool up);

    [[nodiscard]] const SheetRow* row_under() const;

    [[nodiscard]] bool narrowed() const;

    std::shared_ptr<Rows> rows_;
    std::shared_ptr<Parts> parts_;
    std::shared_ptr<Acts> acts_;
    Sheet* table_ = nullptr;
    Fitted* sections_ = nullptr;
    Fitted* actions_ = nullptr;
    HeadPicture* poster_ = nullptr;
    tal::Label* title_ = nullptr;
    tal::Label* line_ = nullptr;
    ChipFlow* chips_ = nullptr;
    tal::Label* standing_ = nullptr;
    tal::Column* head_ = nullptr;
    std::shared_ptr<tal::Node> standing_kept_;
    tal::Field* field_ = nullptr;
    tal::Label* count_ = nullptr;
    tal::Row* bottom_ = nullptr;
    tal::Label* bar_ = nullptr;
    tal::Button* save_button_ = nullptr;
    std::shared_ptr<tal::Node> save_kept_;
    std::shared_ptr<tal::Action> save_;
    tal::Button* whole_button_ = nullptr;
    std::shared_ptr<tal::Node> whole_kept_;
    std::shared_ptr<tal::Action> whole_;
    std::vector<FilterSwitch*> switches_;
    std::size_t section_ = 0;
    std::uint64_t pictured_ = 0;
    bool focusing_ = false;
    bool reshowing_ = false;
    std::vector<std::string> paired_;
    tal::Field* editor_ = nullptr;
    std::shared_ptr<tal::Node> gone_;
    std::string key_;
    std::string first_;
    std::string wrong_;
    std::size_t chosen_ = 0;
    std::size_t spin_ = 0;
    tal::Timer spinner_;
    tal::Hooks hooks_;
    tal::Hooks editing_;
};

struct ValuesGiven : tal::Event {
    explicit ValuesGiven(std::vector<std::string> given) : values(std::move(given)) {}

    std::vector<std::string> values;
};

class ValuesForm : public tal::Form {
public:
    ValuesForm(std::string label, std::vector<std::string> names, std::vector<std::string> values, bool numbering);

    [[nodiscard]] tal::Table& table() const { return *table_; }

    [[nodiscard]] tal::Field& field() const { return *field_; }

    [[nodiscard]] const std::vector<std::string>& values() const;

    void refuse(std::string why);

    void focus_first();

private:
    class Rows;

    void take_cursor_value();

    std::shared_ptr<Rows> rows_;
    tal::Table* table_ = nullptr;
    tal::Field* field_ = nullptr;
    tal::Label* note_ = nullptr;
    std::shared_ptr<tal::Action> number_;
    std::shared_ptr<tal::Action> go_;
    std::shared_ptr<tal::Action> cancel_;
    bool choosing_ = false;
    tal::Hook standing_;
    tal::Hooks heard_;
};

}
