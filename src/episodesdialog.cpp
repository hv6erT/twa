#include "twa/episodesdialog.hpp"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/button.hpp"
#include "talcite/bytes.hpp"
#include "talcite/column.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/fs.hpp"
#include "talcite/modals.hpp"
#include "talcite/promise.hpp"
#include "talcite/row.hpp"
#include "talcite/span.hpp"
#include "talcite/table.hpp"
#include "twa/lang.hpp"
#include "twa/nfo.hpp"
#include "twa/rewrite.hpp"
#include "dialogs.hpp"
#include "messages.hpp"
#include "text.hpp"
#include "troubles.hpp"

namespace twa::ui {

// The episodes of a series in one window, for correcting their titles all at once: a series that no
// source knows has its episodes named after the files, and one card per episode would mean sixty
// trips for sixty episodes. The window lists every episode in the series folder (`shelf::episodes`,
// read on the pool, the window open meanwhile): season, number, a mark for a changed title, and the
// title. The list is a table, not a field per episode, since a table draws only the rows in view.
// Enter on an episode puts its title into the field under the list; Enter in
// the field takes it back into the row and goes on to the next episode, with the field still open,
// so a series is corrected one title after another; Esc in the field leaves the title as it was. A
// title cannot be empty, since an NFO without one is not an episode with no title but one whose
// title stayed as it was.
//
// Write writes the NFO of the changed episodes only, the way the card does: the file read when it
// is there, the episode described in it with its new title and the rest left as it stood, and the
// file written through `Rewrite`. A file holding several episodes gets each under its own number
// (`Nfo::aim`), in one write. A file that cannot be written does not hold back the others: the
// window stays with the name of the first such file and the reason, and the titles that did reach
// the disk are no longer marked as changed. Cancel, and Esc outside the field, with changed titles
// ask whether to let them go.

namespace {

constexpr int lettering = 48;

// One NFO file to write, the episodes in it whose titles changed, their rows in the list, and
// whether the file holds several episodes, each in a root of its own; for such a file, also its
// first episode as the disk has it.
struct Sheet {
    std::filesystem::path nfo;
    std::vector<shelf::Identity> episodes;
    std::vector<std::size_t> rows;
    bool several = false;
    std::optional<shelf::Identity> first;
};

// The identity that numbers a root and changes nothing else in it: the episode's season and number,
// without a title (an empty one is not written) and without the show (no parent above the season).
shelf::Identity stamp(const shelf::Identity& episode) {
    shelf::Identity made = episode;

    made.title.clear();

    if (made.parent) {
        shelf::Identity season = *made.parent;

        season.parent.reset();
        made.parent = std::make_shared<const shelf::Identity>(std::move(season));
    }

    return made;
}

// What became of a writing: which sheets reached the disk, and what went wrong with the first one
// that did not.
struct Outcome {
    std::vector<bool> sealed;
    std::string missed;
};

// Writes one sheet: the NFO read when it is there, every changed episode described in it with its
// new title (under its number in a file with several), and the file written through `Rewrite`; a
// write that did not seal leaves nothing beside the file. In a file with several episodes a single
// root without a number is the first episode's, so it gets that number before the others are
// described; otherwise a later episode would take that root over and the first would lose its title.
talcite::Promise<void> sheeted(const Sheet& one, codecs::Xml xml, shelf::Layout layout) {
    const Rewrite put{one.nfo, Rewrite::Way::automatic};

    return talcite::fs::exists(one.nfo)
        .then([nfo = one.nfo](bool there) -> talcite::Promise<talcite::Bytes> {
            if (there) return talcite::fs::read(nfo);

            return talcite::ready(talcite::Bytes{});
        })
        .then([xml, layout, episodes = one.episodes, several = one.several, first = one.first](talcite::Bytes got) {
            shelf::Nfo made{xml};

            if (!got.empty()) made.bytes(got);

            if (several && first) {
                made.aim(first->number.value_or(0));

                if (made.unnumbered()) made.describe(shelf::Card{stamp(*first), shelf::Description{}}, layout);
            }

            for (const shelf::Identity& each : episodes) {
                if (several) made.aim(each.number.value_or(0));

                made.describe(shelf::Card{each, shelf::Description{}}, layout);
            }

            return made.bytes();
        })
        .then([put](talcite::Bytes made) { return put.open().then([put, made] { return put.write(made); }); })
        .then([put] { return put.seal(); })
        .finally([put] { put.drop(); });
}

// Writes the sheets one after another, from `at`. Each one's ending is noted on the main thread in
// `outcome`, and a failed one does not stop the rest.
talcite::Promise<void> entitled(std::shared_ptr<const std::vector<Sheet>> sheets, std::size_t at, codecs::Xml xml,
                                shelf::Layout layout, std::shared_ptr<Outcome> outcome) {
    if (at >= sheets->size()) return talcite::ready();

    const std::string name = talcite::fs::to_string((*sheets)[at].nfo.filename());

    return sheeted((*sheets)[at], xml, layout)
        .here()
        .then([outcome, at] { outcome->sealed[at] = true; })
        .recover([outcome, name](const std::exception& why) {
            const Lang& said = Lang::instance();

            if (outcome->missed.empty()) outcome->missed = filled(said.get("episodes", "missed"), {name, explained(why, said)});
        })
        .then([sheets, at, xml, layout, outcome] { return entitled(sheets, at + 1, xml, layout, outcome); });
}

}

struct EpisodesDialog::Held {
    shelf::Item series;
    shelf::Library library;
    codecs::Readers readers;

    // The episodes as the disk has them, and their titles as they stand in the window.
    std::vector<shelf::Episode> episodes;
    std::vector<std::string> titles;

    std::shared_ptr<talcite::ui::Table> table;
    std::shared_ptr<talcite::ui::Field> field;
    std::shared_ptr<talcite::ui::Row> editor;
    std::shared_ptr<talcite::ui::Column> slot;
    std::shared_ptr<talcite::ui::Span> status;
    std::shared_ptr<talcite::ui::Button> write;

    // What the status line says between edits: nothing, why Write is not there, or which file a
    // writing missed; a refused title says its piece over it until the next one is taken.
    std::string resting = " ";

    std::optional<std::size_t> editing;
    std::optional<talcite::Promise<void>> reading;
    std::optional<talcite::Promise<void>> writing;
    bool changed = false;

    // Whether the title of an episode differs from the one on the disk.
    [[nodiscard]] bool altered(std::size_t at) const { return titles[at] != episodes[at].identity.title; }

    // Whether any title differs from the one on the disk.
    [[nodiscard]] bool any() const {
        for (std::size_t at = 0; at < titles.size(); ++at)
            if (altered(at)) return true;

        return false;
    }

    // Whether the open field holds a title other than the one in its row.
    [[nodiscard]] bool pending() const { return editing && trimmed(field->text()) != titles[*editing]; }

    // The row of an episode: its season, its number, the mark of a changed title and the title.
    [[nodiscard]] talcite::ui::TableRow row(std::size_t at) const {
        const shelf::Identity& one = episodes[at].identity;
        const std::string season = one.parent && one.parent->number ? std::to_string(*one.parent->number) : std::string{};

        return talcite::ui::TableRow{talcite::ui::TableCell{season, {}},
                                     talcite::ui::TableCell{one.number ? std::to_string(*one.number) : std::string{}, {}},
                                     talcite::ui::TableCell{altered(at) ? "•" : "", {}},
                                     talcite::ui::TableCell{titles[at], {}}};
    }

    // Puts the episodes into the table, from the start.
    void listed() {
        table->source(
            [this](std::size_t from, std::size_t most) {
                std::vector<talcite::ui::TableRow> made;

                for (std::size_t at = from; at < episodes.size() && made.size() < most; ++at) made.push_back(row(at));

                return made;
            },
            episodes.size());
    }

    // Opens the field under the list with the title of the episode at `at`.
    void edit(std::size_t at) {
        editing = at;
        table->which(at);
        field->text(titles[at]);

        if (!slot->children().contains(editor.get())) slot->children().add(editor);

        field->focus();
    }

    // Closes the field and gives the list the cursor back.
    void left() {
        editing.reset();

        if (slot->children().contains(editor.get())) (void)slot->children().remove(editor.get());

        table->focus();
    }

    // Takes the title from the field into the row of the episode being edited; an empty one is
    // refused, the field staying open, and the status line says why.
    [[nodiscard]] bool kept() {
        if (!editing) return true;

        std::string title = trimmed(field->text());

        if (title.empty()) {
            status->text(Lang::instance().get("plan", "entering", "untitled"));

            return false;
        }

        titles[*editing] = std::move(title);
        status->text(resting);

        table->refresh();

        return true;
    }

    // Takes the title from the field and goes on to the next episode, with the field still open;
    // after the last one the field closes.
    void took() {
        if (!editing) return;

        const std::size_t at = *editing;

        if (!kept()) return;

        if (at + 1 < episodes.size()) edit(at + 1);
        else left();
    }

    // The changed episodes grouped by their NFO file, in the order of the list. A file holds several
    // episodes when the list has more than one from it, changed or not; its first is the one with
    // the lowest number.
    [[nodiscard]] std::vector<Sheet> sheets() const {
        std::vector<Sheet> made;
        std::map<std::filesystem::path, std::size_t> by;
        std::map<std::filesystem::path, std::size_t> sharing;
        std::map<std::filesystem::path, std::size_t> firsts;

        for (std::size_t at = 0; at < episodes.size(); ++at) {
            const shelf::Episode& one = episodes[at];

            ++sharing[one.nfo];

            const auto [found, fresh] = firsts.try_emplace(one.nfo, at);

            if (!fresh && one.identity.number.value_or(0) < episodes[found->second].identity.number.value_or(0))
                found->second = at;
        }

        for (std::size_t at = 0; at < episodes.size(); ++at) {
            if (!altered(at) || episodes[at].nfo.empty()) continue;

            const auto [found, fresh] = by.try_emplace(episodes[at].nfo, made.size());

            if (fresh) {
                const bool several = sharing[episodes[at].nfo] > 1;

                made.push_back(Sheet{episodes[at].nfo, {}, {}, several,
                                     several ? std::optional{episodes[firsts[episodes[at].nfo]].identity} : std::nullopt});
            }

            shelf::Identity one = episodes[at].identity;

            one.title = titles[at];

            made[found->second].episodes.push_back(std::move(one));
            made[found->second].rows.push_back(at);
        }

        return made;
    }

    // Takes the titles of the sheets that reached the disk as the disk has them now, so that they
    // no longer count as changed.
    void settled(const std::vector<Sheet>& sheets, const std::vector<bool>& sealed) {
        for (std::size_t at = 0; at < sheets.size() && at < sealed.size(); ++at) {
            if (!sealed[at]) continue;

            for (std::size_t one = 0; one < sheets[at].rows.size(); ++one)
                episodes[sheets[at].rows[one]].identity = sheets[at].episodes[one];

            changed = true;
        }

        table->refresh();
    }
};

// Builds the window for the series: the heading, the list of episodes, the field row (shown while
// a title is being changed), the line of keys and the status, then Write and Cancel; and sends the
// pool to read the episodes.
EpisodesDialog::EpisodesDialog(shelf::Item series, shelf::Library library, codecs::Readers readers)
    : Hooked<talcite::ui::Form>(filled(Lang::instance().get("episodes", "title"), {series.card.identity.title})),
      kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.series = std::move(series);
    kept.library = std::move(library);
    kept.readers = std::move(readers);

    // The number columns are as wide as their headings, which differ by language.
    const std::string& seasoned = said.get("kind", "season");
    const std::string& numbered = said.get("kind", "episode");

    kept.table = std::make_shared<talcite::ui::Table>(talcite::ui::TableShape{true, true});
    kept.table->columns({talcite::ui::TableColumn{seasoned, std::max(talcite::width(seasoned), 3), talcite::ui::Justify::right},
                         talcite::ui::TableColumn{numbered, std::max(talcite::width(numbered), 3), talcite::ui::Justify::right},
                         talcite::ui::TableColumn{" ", 1, talcite::ui::Justify::left},
                         talcite::ui::TableColumn{said.get("card", "name"), 0, talcite::ui::Justify::left}});
    kept.listed();

    kept.field = std::make_shared<talcite::ui::Field>(lettering);
    kept.editor = std::make_shared<talcite::ui::Row>(1);
    kept.editor->children().add(std::make_shared<talcite::ui::Span>(said.get("plan", "entering", "title")));
    kept.editor->children().add(kept.field);
    kept.slot = std::make_shared<talcite::ui::Column>();

    const auto heading = std::make_shared<talcite::ui::Span>(talcite::fs::to_string(kept.series.path.filename()));

    heading->role("twa.hint");

    const auto keys = std::make_shared<talcite::ui::Span>(said.get("episodes", "hint"));

    keys->role("twa.hint");
    keys->wrapped(true);

    kept.status = std::make_shared<talcite::ui::Span>(said.get("episodes", "reading"));
    kept.status->role("twa.hint");

    // The list takes what the rest leaves: the heading above, and below it the field row (kept free
    // whether it is shown or not, so that opening it does not move the list), the keys in as many
    // rows as they wrap to, and the status.
    const std::weak_ptr<talcite::ui::Span> told = keys;

    const auto boxed = std::make_shared<talcite::ui::Box>([told](talcite::ui::Size room) {
        const auto said = told.lock();
        const int wrapped = said ? said->wants({room.wide, room.high}).high : 2;

        return talcite::ui::Size{room.wide, std::max(room.high - 3 - wrapped, 3)};
    });

    boxed->children().add(kept.table);

    body()->children().add(heading);
    body()->children().add(boxed);
    body()->children().add(kept.slot);
    body()->children().add(keys);
    body()->children().add(kept.status);

    spare(*this);
    keep(helpful(*this, "card"));

    kept.write = buttons().add(said.get("card", "write", "text"));

    const auto cancel = buttons().add(said.get("dialog", "cancel", "text"));

    for (const auto& [button, branch, key] : {std::tuple{kept.write, "card", "write"}, std::tuple{cancel, "dialog", "cancel"}}) {
        std::size_t at = 0;

        const std::string& letter = said.get(branch, key, "key");

        if (!letter.empty()) button->keys().add(talcite::ui::Key{talcite::utf8::decode(letter, at)});
    }

    kept.write->primary(true);

    // Write waits for the list; without an XML provider it never comes, and the status line says
    // why once the list is read.
    kept.write->enabled(false);

    const bool bound = kept.readers.xml.bound();

    // Write: the title still in the field is taken first (an empty one stops here); with nothing
    // changed the window just closes. Otherwise the changed episodes are written file by file. The
    // window closes when all are on disk, and otherwise stays with the first file that is not.
    const auto writes = [this] {
        Held& mine = *kept_;

        if (mine.writing || mine.reading || !mine.readers.xml.bound()) return;

        if (mine.editing) {
            if (!mine.kept()) return;

            mine.left();
        }

        if (!mine.any()) {
            const auto held = shared_from_this();

            close();

            return;
        }

        const auto sheets = std::make_shared<const std::vector<Sheet>>(mine.sheets());
        const auto outcome = std::make_shared<Outcome>();
        const std::weak_ptr<EpisodesDialog> weak = std::static_pointer_cast<EpisodesDialog>(shared_from_this());

        outcome->sealed.assign(sheets->size(), false);

        mine.status->text(Lang::instance().get("episodes", "writing"));

        mine.writing.emplace(entitled(sheets, 0, mine.readers.xml, mine.library.layout, outcome)
                                 .here()
                                 .then([weak, sheets, outcome] {
                                     const auto self = weak.lock();

                                     if (!self) return;

                                     self->kept_->settled(*sheets, outcome->sealed);
                                     self->kept_->writing.reset();

                                     if (outcome->missed.empty()) {
                                         self->close();

                                         return;
                                     }

                                     self->kept_->resting = outcome->missed;
                                     self->kept_->status->text(outcome->missed);
                                 })
                                 .recover([weak, sheets, outcome](const std::exception& why) {
                                     const auto self = weak.lock();

                                     if (!self) return;

                                     self->kept_->settled(*sheets, outcome->sealed);
                                     self->kept_->writing.reset();
                                     self->kept_->status->text(explained(why, Lang::instance()));
                                 }));
    };

    // Cancel: with changed titles, the one in the open field included, the window asks whether to
    // let them go; nothing changed, it closes. A writing in progress cannot be cancelled.
    const auto cancels = [this] {
        Held& mine = *kept_;

        if (mine.writing) return;

        if (!mine.any() && !mine.pending()) {
            const auto held = shared_from_this();

            close();

            return;
        }

        talcite::ui::Modals* modals = layered(*this);

        if (modals == nullptr) return;

        const Lang& said = Lang::instance();
        const auto asked = std::make_shared<Question>(filled(said.get("episodes", "title"), {mine.series.card.identity.title}),
                                                      said.get("episodes", "discard"), true, std::vector<const char*>{"yes", "no"});
        const std::weak_ptr<Question> weak = asked;
        const std::weak_ptr<EpisodesDialog> self = std::static_pointer_cast<EpisodesDialog>(shared_from_this());

        asked->keep(asked->on<talcite::ui::CloseEvent>([weak, self](talcite::ui::CloseEvent&) {
            const auto one = weak.lock();
            const auto window = self.lock();

            if (one && window && one->changed() && one->value() == "yes") window->close();

            return false;
        }));

        modals->open(asked);
    };

    // Enter on an episode opens the field with its title; a title still in the field from another
    // episode is taken first, so that it is not lost (an empty one stops here).
    keep(kept.table->on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        Held& mine = *kept_;

        if (what.key().code() != talcite::ui::Code::enter) return false;

        if (mine.writing || mine.episodes.empty()) return true;

        if (mine.pending() && !mine.kept()) return true;

        if (const std::optional<std::size_t> at = mine.table->which()) mine.edit(*at);

        return true;
    }));

    // Enter in the field takes the title and goes on; Esc there leaves the title as it was.
    keep(kept.editor->on<talcite::ui::SubmitEvent>([this](talcite::ui::SubmitEvent&) {
        kept_->took();

        return true;
    }));

    keep(kept.field->on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::escape) return false;

        kept_->left();
        kept_->status->text(kept_->resting);

        return true;
    }));

    keep(kept.write->on<talcite::ui::PickEvent>([writes](talcite::ui::PickEvent&) {
        writes();

        return true;
    }));

    keep(cancel->on<talcite::ui::PickEvent>([cancels](talcite::ui::PickEvent&) {
        cancels();

        return true;
    }));

    keep(on<talcite::ui::KeyEvent>([cancels](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::escape) return false;

        cancels();

        return true;
    }));

    // The promise lives in the window, so its links never outlive it; it is released in the last
    // link, so that a problem before it still reaches `recover`.
    kept.reading.emplace(shelf::episodes(kept.series, kept.library, kept.readers)
                             .here()
                             .then([this, bound](std::vector<shelf::Episode> got) {
                                 Held& mine = *kept_;
                                 const Lang& said = Lang::instance();

                                 mine.episodes = std::move(got);
                                 mine.titles.clear();

                                 for (const shelf::Episode& one : mine.episodes) mine.titles.push_back(one.identity.title);

                                 mine.listed();
                                 mine.write->enabled(bound);

                                 if (mine.episodes.empty()) mine.resting = said.get("episodes", "none");
                                 else if (!bound) mine.resting = said.get("card", "unbound");

                                 mine.status->text(mine.resting);

                                 mine.reading.reset();
                             })
                             .recover([this](const std::exception& why) {
                                 kept_->reading.reset();
                                 kept_->status->text(explained(why, Lang::instance()));
                             }));
}

EpisodesDialog::~EpisodesDialog() = default;

// Whether a writing is in progress; meanwhile the window cannot be closed.
bool EpisodesDialog::busy() const { return kept_->writing.has_value(); }

// Whether some titles went to disk.
bool EpisodesDialog::changed() const { return kept_->changed; }

}
