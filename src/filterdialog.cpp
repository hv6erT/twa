#include "filterdialog.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/encoding.hpp"
#include "talcite/field.hpp"
#include "talcite/float.hpp"
#include "talcite/inset.hpp"
#include "talcite/line.hpp"
#include "talcite/modals.hpp"
#include "talcite/row.hpp"
#include "talcite/select.hpp"
#include "talcite/span.hpp"
#include "talcite/tick.hpp"
#include "twa/event.hpp"
#include "twa/lang.hpp"
#include "twa/layout.hpp"
#include "dialogs.hpp"
#include "text.hpp"

// The filter window, Filter... in the Left and Right menus and a click on the footer of a filtered
// panel. Its top is the window of Midnight Commander: the name pattern (several separated by
// semicolons, an exclamation mark in front leaving out what it matches), Files only and Case.
// In a library root a second part asks the card (`carded`): the marks of the lens to keep, the
// genres (any of the chosen ones), the years, the running time and the age rating. The window
// says how many entries pass, and every change sifts the panel at once (`SiftEvent`, which the
// screen gives to the panel and answers with the new tally), so that the person sees the filter
// work. OK keeps it, Clear takes the whole filter off, Cancel and Esc bring back the one from
// before; the screen does both, by `answered` and `value`.
namespace twa::ui {

namespace {

// A text padded with spaces to the width of the screen given, so that the fields after labels of
// several lengths stand in one column.
std::string padded(const std::string& text, int wide) {
    return text + std::string(static_cast<std::size_t>(std::max(wide - talcite::width(text), 0)), ' ');
}

// The cells between two things side by side in a row of the window: the switches, the two columns
// of marks, the genres and their button.
constexpr int across = 3;

// A field of digits, for years and minutes.
std::shared_ptr<talcite::ui::Field> numeric(int wide, const std::optional<int>& given) {
    const auto made = std::make_shared<talcite::ui::Field>(wide, given ? std::to_string(*given) : std::string{});

    made->allows([](char32_t one) { return one >= U'0' && one <= U'9'; });

    return made;
}

// The number in a field of digits; nothing when it is empty.
std::optional<int> number_in(const talcite::ui::Field& one) {
    if (one.text().empty() || one.text().size() > 6) return std::nullopt;

    return std::stoi(one.text());
}

// A button with its hot key from `Lang` (section.key.text and section.key.key). The window's
// buttons stand in its own last row in the form's footer, beside the count, not in the centered row
// of the form.
std::shared_ptr<talcite::ui::Button> keyed(const Lang& said, const char* section, const char* key) {
    const auto made = std::make_shared<talcite::ui::Button>(said.get(section, key, "text"));

    std::size_t at = 0;

    if (const std::string& letter = said.get(section, key, "key"); !letter.empty())
        made->keys().add(talcite::ui::Key{talcite::utf8::decode(letter, at)});

    return made;
}

}

// What the window is made of; the card part exists only in a library root (`Sieving::shelved`).
struct FilterDialog::Held {
    Sieving sieving;
    Filter value;
    bool answered = false;
    std::shared_ptr<talcite::ui::Field> pattern;
    std::shared_ptr<talcite::ui::Tick> only;
    std::shared_ptr<talcite::ui::Tick> exact;
    std::array<std::shared_ptr<talcite::ui::Tick>, 6> marks{};
    std::vector<std::string> genres;
    int column = 0;
    std::shared_ptr<talcite::ui::Span> genres_shown;
    std::shared_ptr<talcite::ui::Button> choose;
    std::shared_ptr<talcite::ui::Field> since;
    std::shared_ptr<talcite::ui::Field> until;
    std::shared_ptr<talcite::ui::Field> shortest;
    std::shared_ptr<talcite::ui::Field> longest;
    std::shared_ptr<talcite::ui::Select> rated;
    std::vector<std::string> ratings;
    std::shared_ptr<talcite::ui::Span> count;

    // The filter the window shows: the name part always, the card part from the fields in a library
    // root, and outside one as it came, since there is no card to ask here but the filter keeps it.
    [[nodiscard]] Filter read() const {
        Filter made = sieving.given;

        made.pattern = pattern->text();
        made.only = only->ticked();
        made.exact = exact->ticked();

        if (!sieving.shelved) return made;

        made.dropped.clear();

        for (std::size_t at = 0; at < marks.size(); ++at)
            if (!marks[at]->ticked()) made.dropped.insert(mark_words()[at].first);

        made.genres = genres;
        made.years = Bounds{number_in(*since), number_in(*until)};
        made.minutes = Bounds{number_in(*shortest), number_in(*longest)};

        const std::size_t which = rated->which().value_or(0);

        made.rated = which == 0 || which > ratings.size() ? std::string{} : ratings[which - 1];

        return made;
    }

    // The chosen genres as the window shows them; "any" without one.
    [[nodiscard]] std::string genres_said() const {
        return genres.empty() ? Lang::instance().get("filter", "genres", "any") : joined(genres);
    }

    // The chosen genres as wide as the first column of marks, so that the button after them stands
    // under the second one; a longer list pushes it to the right.
    [[nodiscard]] std::string genres_line() const { return padded(genres_said(), column); }

    // The tally in words.
    void counted(const Tally& given) const {
        count->text(filled(Lang::instance().get("filter", "count"), {std::to_string(given.shown), std::to_string(given.of)}));
    }
};

// Builds the window from what the screen knows of the panel (`Sieving`): the filter it has, whether
// it stands in a library root, the genres and age ratings its cards hold, the glyphs of the marks
// and how many entries pass now.
FilterDialog::FilterDialog(Sieving given)
    : Hooked<talcite::ui::Form>(Lang::instance().get("filter", "title")), kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.sieving = std::move(given);
    kept.value = kept.sieving.given;

    const Filter& now = kept.sieving.given;

    // Every label stands in one column and every value starts in the next one, two cells after the
    // widest label, so that the eye goes down one edge; the window counts it from the texts of the
    // language it speaks.
    std::vector<std::string> labels{said.get("filter", "pattern")};

    if (kept.sieving.shelved)
        for (const std::string& one : {said.get("filter", "state"), said.get("filter", "genres", "text"), said.get("filter", "years"),
                                       said.get("filter", "minutes", "text"), said.get("filter", "rated", "text")})
            labels.push_back(one);

    int wide = 0;

    for (const std::string& one : labels) wide = std::max(wide, talcite::width(one) + 2);

    const auto label = [&wide](const std::string& text) { return std::make_shared<talcite::ui::Span>(padded(text, wide)); };
    const auto blank = [](int cells) { return std::make_shared<talcite::ui::Span>(std::string(static_cast<std::size_t>(cells), ' ')); };

    kept.only = ticked(said, "filter", "only", now.only);
    kept.exact = ticked(said, "filter", "exact", now.exact);

    const talcite::ui::Size room{1000, 1};
    const auto hint = std::make_shared<talcite::ui::Span>(said.get("filter", "hint"));

    hint->role("twa.hint");

    // The values are as wide as the widest of them: the hint, the two switches, in a library the
    // two columns of marks, which the genres and their button follow.
    int values = std::max(hint->wants(room).wide, kept.only->wants(room).wide + across + kept.exact->wants(room).wide);

    std::vector<std::shared_ptr<talcite::ui::Row>> card;

    if (kept.sieving.shelved) {
        // The marks of the lens in two columns, the settled ones first, each with its glyph from
        // the skin.
        const auto first = std::make_shared<talcite::ui::Column>();
        const auto second = std::make_shared<talcite::ui::Column>();

        for (std::size_t at = 0; at < kept.marks.size(); ++at) {
            const auto& [mark, word] = mark_words()[at];

            kept.marks[at] = std::make_shared<talcite::ui::Tick>(kept.sieving.signs[at] + " " + said.get("filter", "marks", word),
                                                                 !now.dropped.contains(mark));

            (at < kept.marks.size() / 2 ? first : second)->children().add(kept.marks[at]);
        }

        kept.column = first->wants({1000, 10}).wide;
        values = std::max(values, kept.column + across + second->wants({1000, 10}).wide);

        const auto states = std::make_shared<talcite::ui::Row>();

        states->children().add(label(labels[1]));
        states->children().add(first);
        states->children().add(blank(across));
        states->children().add(second);

        // The genres chosen in a window of their own (`GenresDialog`), any of them letting an item
        // through: first what is chosen, as wide as the first column of marks, then the button
        // under the second one.
        kept.genres = now.genres;
        kept.genres_shown = std::make_shared<talcite::ui::Span>(kept.genres_line());
        kept.choose = std::make_shared<talcite::ui::Button>(said.get("filter", "genres", "pick", "text"));

        std::size_t at = 0;

        if (const std::string& letter = said.get("filter", "genres", "pick", "key"); !letter.empty())
            kept.choose->keys().add(talcite::ui::Key{talcite::utf8::decode(letter, at)});

        const auto genres = std::make_shared<talcite::ui::Row>();

        genres->children().add(label(labels[2]));
        genres->children().add(kept.genres_shown);
        genres->children().add(blank(across));
        genres->children().add(kept.choose);

        // The years and the running time, each from and to, either one may stay empty; the fields
        // of both rows are as wide, so "to" stands in one column.
        kept.since = numeric(6, now.years.from);
        kept.until = numeric(6, now.years.upto);
        kept.shortest = numeric(6, now.minutes.from);
        kept.longest = numeric(6, now.minutes.upto);

        const auto bounds = [&](const std::string& text, const std::shared_ptr<talcite::ui::Field>& from,
                                const std::shared_ptr<talcite::ui::Field>& upto, const std::string& unit) {
            const auto made = std::make_shared<talcite::ui::Row>();

            made->children().add(label(text));
            made->children().add(std::make_shared<talcite::ui::Span>(said.get("filter", "since") + " "));
            made->children().add(from);
            made->children().add(std::make_shared<talcite::ui::Span>("  " + said.get("filter", "until") + " "));
            made->children().add(upto);

            if (!unit.empty()) made->children().add(std::make_shared<talcite::ui::Span>(" " + unit));

            return made;
        };

        // The age ratings the folder holds; a rating asked for that no card holds here stays
        // offered.
        kept.ratings = kept.sieving.ratings;

        if (!now.rated.empty() && std::find(kept.ratings.begin(), kept.ratings.end(), now.rated) == kept.ratings.end())
            kept.ratings.push_back(now.rated);

        std::vector<std::string> options{said.get("filter", "rated", "any")};

        options.insert(options.end(), kept.ratings.begin(), kept.ratings.end());

        const auto chosen = std::find(kept.ratings.begin(), kept.ratings.end(), now.rated);
        const std::size_t which = now.rated.empty() ? 0 : static_cast<std::size_t>(chosen - kept.ratings.begin()) + 1;

        kept.rated = std::make_shared<talcite::ui::Select>(std::move(options), which);

        const auto rated = std::make_shared<talcite::ui::Row>();

        rated->children().add(label(labels[5]));
        rated->children().add(kept.rated);

        card = {states, genres, bounds(labels[3], kept.since, kept.until, {}),
                bounds(labels[4], kept.shortest, kept.longest, said.get("filter", "minutes", "unit")), rated};
    }

    // The pattern in one row with its label and as wide as the values; the hint and the switches
    // under it, in the column of the values.
    kept.pattern = std::make_shared<talcite::ui::Field>(values, now.pattern);

    const auto named = std::make_shared<talcite::ui::Row>();
    const auto hinted = std::make_shared<talcite::ui::Row>();
    const auto switches = std::make_shared<talcite::ui::Row>();

    named->children().add(label(labels[0]));
    named->children().add(kept.pattern);
    hinted->children().add(blank(wide));
    hinted->children().add(hint);
    switches->children().add(blank(wide));
    switches->children().add(kept.only);
    switches->children().add(blank(across));
    switches->children().add(kept.exact);

    // Room around the content: two cells from the side frames and an empty row under the title and
    // above the card part; the form's footer stands an empty row under the content by itself. Only
    // the line of the card part runs from frame to frame.
    const auto block = [](std::vector<std::shared_ptr<talcite::ui::Row>> rows, int top) {
        const auto column = std::make_shared<talcite::ui::Column>();

        for (const std::shared_ptr<talcite::ui::Row>& one : rows) column->children().add(one);

        const auto made = std::make_shared<talcite::ui::Inset>(2, top);

        made->children().add(column);

        return made;
    };

    body()->children().add(block({named, hinted, switches}, 1));

    if (kept.sieving.shelved) {
        const auto ruled = std::make_shared<talcite::ui::Inset>(0, 1);

        ruled->children().add(std::make_shared<talcite::ui::Line>(said.get("filter", "card")));

        body()->children().add(ruled);
        body()->children().add(block(card, 0));
    }

    // The last row, in the form's footer, so the content cannot push it out of the window: how many
    // entries pass on the left, OK, Clear and Cancel on the right, in that order (a right float
    // takes the room the row does not need); Enter in a field is OK, Esc is Cancel.
    kept.count = std::make_shared<talcite::ui::Span>(" ");
    kept.counted(kept.sieving.tally);

    const std::shared_ptr<talcite::ui::Button> ok = keyed(said, "dialog", "ok");
    const std::shared_ptr<talcite::ui::Button> clear = keyed(said, "filter", "clear");
    const std::shared_ptr<talcite::ui::Button> cancel = keyed(said, "dialog", "cancel");

    const auto buttons = std::make_shared<talcite::ui::Row>(1);

    buttons->children().add(ok);
    buttons->children().add(clear);
    buttons->children().add(cancel);

    const auto right = std::make_shared<talcite::ui::Right>();

    right->children().add(buttons);

    const auto last = std::make_shared<talcite::ui::Row>(1);

    last->children().add(kept.count);
    last->children().add(right);

    footer()->children().add(block({last}, 0));

    ok->primary(true);

    keep(on<talcite::ui::SubmitEvent>([ok](talcite::ui::SubmitEvent&) {
        ok->pick();

        return true;
    }));

    keep(escapable(*this));

    keep(ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        stirred();

        kept_->answered = true;

        close();

        return true;
    }));

    // Clear: no pattern and nothing asked of the card; the switches stay as they are.
    keep(clear->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();
        Held& mine = *kept_;

        mine.pattern->text({});

        if (mine.sieving.shelved) {
            for (const std::shared_ptr<talcite::ui::Tick>& one : mine.marks) one->ticked(true);

            mine.genres.clear();
            mine.genres_shown->text(mine.genres_line());

            for (const auto& one : {mine.since, mine.until, mine.shortest, mine.longest}) one->text({});

            mine.rated->which(0);
        }

        mine.sieving.given.dropped.clear();
        mine.sieving.given.genres.clear();
        mine.sieving.given.years = {};
        mine.sieving.given.minutes = {};
        mine.sieving.given.rated.clear();

        stirred();

        mine.answered = true;

        close();

        return true;
    }));

    keep(cancel->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        close();

        return true;
    }));

    // Every change sifts the panel: a key or a paste in a field, a switch, a rating.
    keep(on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent&) {
        stirred();

        return false;
    }));

    keep(on<talcite::ui::PasteEvent>([this](talcite::ui::PasteEvent&) {
        stirred();

        return false;
    }));

    std::vector<std::shared_ptr<talcite::ui::Tick>> switches_all{kept.only, kept.exact};

    if (kept.sieving.shelved) switches_all.insert(switches_all.end(), kept.marks.begin(), kept.marks.end());

    for (const std::shared_ptr<talcite::ui::Tick>& one : switches_all)
        keep(one->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            stirred();

            return false;
        }));

    if (kept.sieving.shelved) {
        keep(kept.rated->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            stirred();

            return false;
        }));

        keep(kept.choose->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            chose_genres();

            return true;
        }));
    }
}

FilterDialog::~FilterDialog() = default;

// The filter the window holds: the one it came with until something changes.
const Filter& FilterDialog::value() const { return kept_->value; }

// Whether the window closed with OK or Clear; otherwise the filter from before comes back.
bool FilterDialog::answered() const { return kept_->answered; }

// The panel's tally after a sift, which the window shows.
void FilterDialog::tallied(const Tally& given) { kept_->counted(given); }

// A change in the window: the filter it shows now, when it differs from the last one, goes to the
// screen, which sifts the panel and gives the tally back.
void FilterDialog::stirred() {
    Filter now = kept_->read();

    if (now == kept_->value) return;

    kept_->value = std::move(now);

    SiftEvent told{kept_->value};

    (void)trigger(told);
}

// The genres window over this one; its OK takes the genres ticked there and sifts.
void FilterDialog::chose_genres() {
    talcite::ui::Modals* modals = layered(*this);

    if (modals == nullptr) return;

    std::vector<std::string> offered = kept_->sieving.genres;

    for (const std::string& one : kept_->genres)
        if (std::find(offered.begin(), offered.end(), one) == offered.end()) offered.push_back(one);

    const auto window = std::make_shared<GenresDialog>(offered, kept_->genres);
    const std::weak_ptr<GenresDialog> weak = window;

    window->keep(window->on<talcite::ui::CloseEvent>([this, weak, alive = std::weak_ptr<talcite::ui::Node>{shared_from_this()}](talcite::ui::CloseEvent&) {
        const auto kept = weak.lock();

        if (!kept || alive.expired() || !kept->answered()) return false;

        kept_->genres = kept->chosen();
        kept_->genres_shown->text(kept_->genres_line());

        stirred();

        return false;
    }));

    modals->open(window);
}

// What the genres window is made of: a switch for every genre offered, in columns.
struct GenresDialog::Held {
    std::vector<std::shared_ptr<talcite::ui::Tick>> ticks;
    std::vector<std::string> offered;
    std::vector<std::string> chosen;
    bool answered = false;
};

// The genres the cards of the folder hold, the chosen ones ticked, at most twelve to a column; OK
// takes what is ticked.
GenresDialog::GenresDialog(const std::vector<std::string>& offered, const std::vector<std::string>& chosen)
    : Hooked<talcite::ui::Form>(Lang::instance().get("filter", "genres", "title")), kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.offered = offered;

    constexpr std::size_t tall = 12;

    const auto columns = std::make_shared<talcite::ui::Row>(3);

    for (std::size_t at = 0; at < offered.size(); ++at) {
        if (at % tall == 0) columns->children().add(std::make_shared<talcite::ui::Column>());

        const auto one = std::make_shared<talcite::ui::Tick>(offered[at],
                                                             std::find(chosen.begin(), chosen.end(), offered[at]) != chosen.end());

        kept.ticks.push_back(one);
        columns->children()[columns->children().many() - 1]->children().add(one);
    }

    if (offered.empty()) body()->children().add(std::make_shared<talcite::ui::Span>(said.get("filter", "genres", "none")));
    else body()->children().add(columns);

    Okayed buttons = okayed(*this, said);

    keep(std::move(buttons.heard));

    keep(buttons.ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();
        Held& mine = *kept_;

        mine.chosen.clear();

        for (std::size_t at = 0; at < mine.ticks.size(); ++at)
            if (mine.ticks[at]->ticked()) mine.chosen.push_back(mine.offered[at]);

        mine.answered = true;

        close();

        return true;
    }));
}

GenresDialog::~GenresDialog() = default;

// The genres ticked when OK closed the window.
const std::vector<std::string>& GenresDialog::chosen() const { return kept_->chosen; }

// Whether OK closed the window.
bool GenresDialog::answered() const { return kept_->answered; }

}
