#include "intakeform.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <utility>

#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "albumsaid.hpp"
#include "forms.hpp"
#include "mediasaid.hpp"
#include "options.hpp"
#include "episodesform.hpp"
#include "said.hpp"
#include "tidying.hpp"
#include "web.hpp"

// The window of what comes into a library (`Intake`): the items in groups at the left, the one
// under the cursor in detail at the right, how many go in and what stays behind at the foot.
namespace twa {

// "Title (Year)" of `name`, or the title alone.
std::string titled_of(const Named& name) { return name.title + (name.year ? " (" + std::to_string(*name.year) + ")" : std::string{}); }

namespace {

// Whether the item `one` is a whole series coming in: a folder of seasons with their episodes,
// recognized by its first episode (`Recognition::foldered`).
bool whole_series(const Intake::Item& one) { return one.kept == Kept::none && one.foldered && one.known.episodes > 0; }

// The name of the item `one` in the list (over its detail, `detailed`): the title and the year it
// is known by, a whole series by them alone, an episode with its code ("S01E05"; over the detail
// its title too); an episode without both its numbers, and what is kept out or has no title, by its
// own name, which tells it from the others.
std::string named_of(const Intake::Item& one, bool detailed) {
    const Named& name = one.known.name;

    if (one.kept != Kept::none || name.title.empty() || (name.serial() && !name.numbered())) return one.name;

    if (!name.numbered() || whole_series(one)) return titled_of(name);

    const std::string code = episode_code(*name.season, *name.episode);

    return titled_of(name) + " · " + code + (detailed && !name.episode_title.empty() ? " · " + name.episode_title : std::string{});
}

// The names of `relative`, a path under a root parted by "/".
std::vector<std::string> parts_of(const std::string& relative) {
    std::vector<std::string> made;
    std::size_t at = 0;

    while (at <= relative.size()) {
        const std::size_t end = std::min(relative.find('/', at), relative.size());

        if (end > at) made.push_back(relative.substr(at, end - at));

        at = end + 1;
    }

    return made;
}

// `text` in capital letters, of the Latin ones.
std::string upper(std::string text) {
    for (char& one : text)
        if (one >= 'a' && one <= 'z') one = static_cast<char>(one - 'a' + 'A');

    return text;
}

// `text` at most `wide` cells wide: as it is, or its start and its end with "…" between them.
std::string fitted(const std::string& text, int wide) {
    if (tal::text::width(text) <= wide || wide < 3) return text;

    std::vector<std::string> letters;

    for (std::size_t at = 0; at < text.size();) {
        const std::size_t from = at;

        if (!tal::text::decoded(text, at)) break;

        letters.push_back(text.substr(from, at - from));
    }

    const std::size_t head = static_cast<std::size_t>(wide - 1) / 2;
    const std::size_t tail = static_cast<std::size_t>(wide - 1) - head;
    std::string made;

    for (std::size_t at = 0; at < head && at < letters.size(); ++at) made += letters[at];

    made += "…";

    for (std::size_t at = letters.size() > tail ? letters.size() - tail : 0; at < letters.size(); ++at) made += letters[at];

    return made;
}

// `text` and spaces after it, `wide` cells in all.
std::string padded(std::string text, int wide) {
    const int now = tal::text::width(text);

    if (now < wide) text.append(static_cast<std::size_t>(wide - now), ' ');

    return text;
}

// The share of the candidate `which` of what the sources said, in hundredths: "84%".
std::string share_said(const Consulted& said, std::size_t which) {
    const double share = which < said.judged.certainties.size() ? said.judged.certainties[which] : 0.0;

    return std::to_string(std::lround(share * 100.0)) + "%";
}

// How wide the names of files go in the detail, at most.
constexpr int most_named = 28;

// How many files the detail lists, at most; and how high the picture of its head goes.
constexpr std::size_t most_files = 8;
constexpr int head_high = 8;

// The endings of pictures shown as an item's own.
constexpr std::array<std::string_view, 4> picture_endings{"jpg", "jpeg", "png", "webp"};

// The name of the library of the other kind: of music for one of films, and back.
std::string other_library(Holding holding) { return holding == Holding::films ? said::intake::music_library() : said::intake::films_library(); }

// The library at `root` by its name, or its path when it has none.
std::string library_name(const tal::Path& root) { return root.name().empty() ? root.text() : std::string{root.name()}; }

// What the file named `name` an item lacks says as a chip: "brak plakatu", "brak opisu".
std::string lacking_said(const std::string& name) {
    if (name == "poster.jpg") return said::review::lacks_poster();

    if (name == "fanart.jpg") return said::review::lacks_fanart();

    if (name == "cover.jpg") return said::review::lacks_cover();

    if (name == "album.nfo") return said::review::lacks_album();

    if (name == "artist.nfo") return said::review::lacks_artist();

    return said::review::lacks_description();
}

// The folders of the item `one` that are not needed, as "Subs/", each once: those that go whole and
// those its subtitles leave, under the item's folder.
std::vector<std::string> nested_folders(const Intake::Item& one) {
    std::vector<std::string> made;

    const auto named = [&made, &one](const tal::Path& folder) {
        const std::string name = under(one.entry.where, folder) + "/";

        if (std::find(made.begin(), made.end(), name) == made.end()) made.push_back(name);
    };

    for (const tal::Path& folder : one.nested.aside) named(folder);

    for (const auto& [from, to] : one.nested.subtitles) named(from.parent());

    return made;
}

// The chips of the item `one` of a library holding `holding`: under review first what it is out of
// the rules by (`Flaw`, each saying what is wrong); of a film its picture (the tier and the codec),
// HDR (standing out), its sound and subtitles by language, its length, and the source that named
// it with its share; of an album its format and its tracks; of an item kept out, why. Of an episode
// first that it is one of a series, and that its number is unknown; of a whole series that it is
// one with how many episodes, its picture by its first episode but no length; of an item going
// where another goes (`twinned`), that it does.
std::vector<SheetChip> chips_of(const Intake::Item& one, Holding holding, bool twinned) {
    std::vector<SheetChip> made;

    if (one.kept == Kept::none && one.known.form() == twa::Form::series && holding == Holding::films) made.push_back({said::intake::series_chip()});

    if (whole_series(one)) made.push_back({said::shelf::episodes(one.known.episodes, std::to_string(one.known.episodes))});

    if (one.kept == Kept::none && one.known.name.serial() && !one.known.name.numbered()) made.push_back({said::intake::unnumbered_chip(), false, true});

    if (twinned) made.push_back({said::intake::twin_chip(), false, true});

    if (one.flaws.empty() && !one.known.misdescribed.empty()) made.push_back({said::review::misdescribed(), false, true});

    for (const Flaw flaw : one.flaws) {
        switch (flaw) {
            case Flaw::misplaced: made.push_back({said::review::misplaced(), false, true}); break;
            case Flaw::misdescribed: made.push_back({said::review::misdescribed(), false, true}); break;
            case Flaw::junk:
                if (one.kept == Kept::none) made.push_back({said::review::junk(), false, true});
                break;
            case Flaw::nested:
                for (const std::string& folder : nested_folders(one)) made.push_back({said::review::nested(folder), false, true});
                break;
            case Flaw::copy: made.push_back({said::review::copy(), false, true}); break;
            case Flaw::narrow:
                made.push_back({holding == Holding::films ? said::review::small_poster(std::to_string(one.narrowest)) : said::review::small_cover(std::to_string(one.narrowest)), false, true});
                break;
            case Flaw::missing:
                for (const std::string& name : one.lacking) made.push_back({lacking_said(name), false, true});
                break;
        }
    }

    switch (one.kept) {
        case Kept::blocked:
        case Kept::junk: made.push_back({ground_said(one.vetted.ground), true}); return made;
        case Kept::kind: made.push_back({holding == Holding::films ? said::intake::not_film() : said::intake::not_album(), true}); return made;
        case Kept::loose: made.push_back({ground_said(one.vetted.ground)}); return made;
        case Kept::none: break;
    }

    if (one.release) {
        const Release& release = *one.release;
        const std::string tier = resolution_tier(release) >= 0 ? resolution_said(release) : std::string{};
        const std::string codec = upper(release.codec);
        const auto languages = [](const std::vector<std::string>& all) {
            std::string joined;

            for (const std::string& language : all)
                if (!language.empty()) joined += (joined.empty() ? "" : ", ") + upper(language);

            return joined;
        };

        if (!tier.empty() || !codec.empty()) made.push_back({tier + (tier.empty() || codec.empty() ? "" : " ") + codec});

        if (release.hdr) made.push_back({"HDR", true});

        if (const std::string sounds = languages(release.sounds); !sounds.empty()) made.push_back({said::intake::sound_chip(sounds)});

        if (const std::string subtitles = languages(release.subtitles); !subtitles.empty()) made.push_back({said::intake::subtitles_chip(subtitles)});

        if (release.length && !whole_series(one)) made.push_back({clock_of(*release.length)});
    }

    if (!one.known.format.empty()) made.push_back({one.known.format});

    if (!one.known.inside.empty()) made.push_back({said::shelf::tracks(one.known.inside.size(), std::to_string(one.known.inside.size()))});

    if (one.album && !one.album->clues.tracks.empty()) {
        const std::vector<Track>& tracks = one.album->clues.tracks;
        std::chrono::milliseconds length{};

        for (const Track& track : tracks) length += track.length.value_or(std::chrono::milliseconds{});

        if (std::all_of(tracks.begin(), tracks.end(), [](const Track& track) { return track.length.has_value(); })) made.push_back({clocked(length)});

        if (std::all_of(tracks.begin(), tracks.end(), [](const Track& track) { return track.album.empty(); })) made.push_back({said::intake::untagged(), false, true});

        if (one.album->release) {
            for (const AlbumGroup& group : one.album->judged.groups)
                if (std::find(group.editions.begin(), group.editions.end(), *one.album->release) != group.editions.end())
                    made.push_back({source_named(one.album->releases[*one.album->release].source) + " " + std::to_string(std::lround(group.share * 100.0)) + "%"});
        }
    }

    if (one.found.consulted) {
        const std::size_t which = one.picked.value_or(one.found.consulted->judged.best);

        if (which < one.found.consulted->candidates.size()) {
            const Candidate& candidate = one.found.consulted->candidates[which];

            made.push_back({source_named(candidate.source) + " " + share_said(*one.found.consulted, which)});
        }
    }

    return made;
}

// The line under the chips of the item `one` (where it stands, `bound`) coming from `from` into the
// library at `root` (holding `holding`): where it goes (a whole series, the folder of the series),
// what is there already, what it waits for, or why it stays out and where. Under review
// (`reviewing`): where it lies, and where it moves to, that it is in its place, the copy it is the
// second of, or that it goes into the trash. An episode without its number says how to give it one,
// to it and the `unnumbered` files like it; an item going where the item named `twin` goes says so.
std::string standing_of(const Intake::Item& one, Bound bound, const tal::Path& root, Holding holding, const std::string& from, bool reviewing, std::size_t unnumbered,
                        const std::string& twin) {
    if (reviewing && one.kept != Kept::none) return said::review::junk_said(ground_said(one.vetted.ground));

    if (reviewing && one.kept == Kept::none && bound != Bound::deciding && one.found.standing != Standing::waiting) {
        const std::string here = one.entry.where.text();

        if (one.copy && one.clash) return said::review::copy_said(here, one.clash->present.parent().text());

        if (one.known.standing == Standing::placed) return one.known.misdescribed.empty() ? said::review::in_place(here) : said::review::in_place_misdescribed(here);
    }

    switch (one.kept) {
        case Kept::blocked: return said::intake::blocked_said(from);
        case Kept::kind: return holding == Holding::films ? said::intake::album_said(library_name(root), from, other_library(holding)) : said::intake::film_said(library_name(root), from, other_library(holding));
        case Kept::junk: return said::intake::junk_said(ground_said(one.vetted.ground), from);
        case Kept::loose: return holding == Holding::films ? said::intake::loose_film(from) : said::intake::loose_album(from);
        case Kept::none: break;
    }

    if (one.found.standing == Standing::waiting) return said::incoming::recognizing();

    if (!twin.empty()) return said::intake::twin_said(twin);

    if (unnumbered > 0) return said::intake::unnumbered_said(unnumbered, std::to_string(unnumbered));

    if (bound == Bound::clash && one.clash) {
        const Clash& clash = *one.clash;

        if (clash.series) return said::incoming::series_counts(std::to_string(clash.episodes_there), std::to_string(clash.episodes_coming), std::to_string(clash.episodes_both));

        return said::intake::clash_said(std::string{clash.present.name()});
    }

    if (bound == Bound::deciding && !one.picked && !one.manual && one.known.target.empty()) return said::intake::unknown_said();

    std::string going;

    if (one.known.target.empty() || one.known.standing == Standing::unknown) {
        going = said::intake::to_root(root.text());
    } else {
        std::vector<std::string> parts = parts_of(one.known.target);
        tal::Path folder = root;

        if (whole_series(one)) parts.resize(1);
        else if (holding == Holding::films && parts.size() > 1) parts.pop_back();

        for (const std::string& part : parts) folder = folder / part;

        going = reviewing ? said::review::moves(one.entry.where.text(), folder.text()) : said::intake::going_to(folder.text());
    }

    if (bound == Bound::deciding) return said::intake::deciding_said() + " · " + going;

    return (one.manual ? "✎ " : "") + going;
}

// The picture that the head keeps room for the item `one` of a library holding `holding`: a poster
// for a film, a square cover for an album or a track (also of the other library's kind); none for
// what is neither.
Cover cover_of(const Intake::Item& one, Holding holding) {
    switch (one.kept) {
        case Kept::none: return holding == Holding::films ? Cover::poster : Cover::square;
        case Kept::kind: return holding == Holding::films ? Cover::square : Cover::poster;
        case Kept::blocked:
        case Kept::junk:
        case Kept::loose: break;
    }

    return Cover::none;
}

// The settlings offered to the item `one` that meets what is there: replace, keep both (of a
// series, add what it misses), throw the one coming away (only for a film moved in), skip.
std::vector<Settling> settlings_of(const Intake::Item& one, bool moving) {
    if (!one.clash) return {};

    if (one.clash->series) return {Settling::replace, Settling::both, Settling::skip};

    if (moving) return {Settling::replace, Settling::both, Settling::discard, Settling::skip};

    return {Settling::replace, Settling::both, Settling::skip};
}

// The words of the answer `how` to a clash, of a film or a `series` (its button says its key before
// them: "Z  Replace").
std::string answer_said(Settling how, bool series) {
    switch (how) {
        case Settling::replace: return series ? said::incoming::answer_replace_series() : said::incoming::answer_replace();
        case Settling::both: return series ? said::incoming::answer_add() : said::intake::answer_both();
        case Settling::discard: return said::incoming::answer_discard();
        case Settling::skip: return said::incoming::answer_skip();
    }

    return {};
}

// The letter that answers a clash `how`, as the language has them (`said::intake::letters`, in the
// order replace, keep both, throw away, skip: "zokp" in Polish).
char32_t answer_letter(Settling how) {
    const std::string letters = said::intake::letters();
    std::size_t at = 0;

    for (std::size_t place = 0; at < letters.size(); ++place) {
        const std::optional<char32_t> one = tal::text::decoded(letters, at);

        if (!one) break;

        if (place == static_cast<std::size_t>(how)) return *one;
    }

    return U'?';
}

}

// The sign of the item `item` where it stands (`bound`): ✔ coming in, ⇄ meeting what is there, ?
// to be decided, ✗ blocked, ↷ of the other library, – junk or a file on its own; under review, to be
// put right: → out of its place, ! for anything else.
std::string bound_sign(const Intake::Item& item, Bound bound) {
    switch (bound) {
        case Bound::coming:
            if (item.flaws.empty()) return "✔";

            return std::find(item.flaws.begin(), item.flaws.end(), Flaw::misplaced) != item.flaws.end() ? "→" : "!";
        case Bound::clash: return "⇄";
        case Bound::deciding: return "?";
        case Bound::out:
        case Bound::fine: break;
    }

    return item.kept == Kept::blocked ? "✗" : item.kept == Kept::kind ? "↷" : "–";
}

// The lines of the list: a group, or an item (its box, its sign, its name).
class IntakeForm::Rows : public tal::Model {
public:
    [[nodiscard]] std::size_t rows() const override { return rows_.size(); }

    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override {
        const std::vector<tal::Entry>& one = rows_.at(row);

        return column < one.size() ? one[column] : tal::Entry{};
    }

    // Holds `made` in place of the lines there were.
    void set(std::vector<std::vector<tal::Entry>> made) {
        if (made == rows_) return;

        rows_ = std::move(made);
        told(tal::Changes{tal::Changes::Kind::reset});
    }

private:
    std::vector<std::vector<tal::Entry>> rows_;
};

// The window of the entries `intake` weighs, in the class "intake", titled with the library they go
// into. Under the title where they come from and whether they are copied or moved, and while they
// are weighed, that it is so. At the left the items in groups (coming in, there already, to be
// decided, not going in), each with its box (■ in, □ not, none for one that cannot go in), its sign
// (`bound_sign`) and its name (faint when it does not go in). At the right the item under the
// cursor: its picture (its own artwork, else the source's), its title, its chips (`chips_of`) and
// where it stands (`standing_of`); then the candidates of the sources (a digit picks one), what is
// there already compared with what comes (the answers Z, O, K, P), and every file with what the
// sieve says of it. At the foot how many go in and how many files stay behind, "Cancel" and "Carry
// in N" (Ctrl+Enter), and the line of the keys. Space turns the item in or out, Enter (as Ctrl+F)
// searches the sources for it, the title typed by hand in that window (`SearchAsked`); the window
// closes as "Carry in" starts (`Intake::run`).
IntakeForm::IntakeForm(std::shared_ptr<Intake> intake)
    : Form(intake->reviewing() ? said::review::title(library_name(intake->root())) : said::intake::title(library_name(intake->root()))), intake_(std::move(intake)), rows_(std::make_shared<Rows>()) {
    add_class("intake");

    tal::Row& top = body().children().add<tal::Row>(2);

    from_ = &top.children().add<tal::Label>();
    from_->elide = tal::Elide::middle;
    from_->share(tal::Share{1, 10});
    busy_ = &top.children().add<tal::Label>();
    busy_->add_class("busy");

    tal::Label& sieve = top.children().add<tal::Label>(said::intake::sieve());

    sieve.add_class("hint");
    (void)body().children().add<tal::Rule>();

    tal::Row& sides = body().children().add<tal::Row>(1);

    sides.share(tal::Share{1, 0});
    list_ = &sides.children().add<tal::Table>(rows_, std::vector<tal::Heading>{{std::string{}, tal::Share{0, 1}}, {std::string{}, tal::Share{0, 1}}, {std::string{}, tal::Share{1, 20}}});
    list_->heading = false;
    list_->share(tal::Share{2, 28});
    (void)sides.children().add<tal::Rule>(tal::Axis::vertical);
    detail_column_ = &sides.children().add<tal::Column>();
    detail_column_->share(tal::Share{3, 36});

    tal::Row& head = detail_column_->children().add<tal::Row>(1);

    picture_ = &head.children().add<HeadPicture>();
    picture_->tallest = head_high;

    tal::Column& words = head.children().add<tal::Column>();

    words.share(tal::Share{1, 10});
    title_ = &words.children().add<tal::Label>();
    title_->add_class("title");
    title_->elide = tal::Elide::end;
    chips_ = &words.children().add<ChipFlow>();
    standing_ = &words.children().add<tal::Label>();
    standing_->add_class("hint");
    standing_->wrap = true;
    sections_ = &detail_column_->children().add<tal::Column>();
    sections_->share(tal::Share{1, 0});
    (void)body().children().add<tal::Rule>();

    tal::Row& foot = body().children().add<tal::Row>(2);

    summary_ = &foot.children().add<tal::Label>();
    summary_->elide = tal::Elide::end;
    summary_->share(tal::Share{1, 10});
    cancel_ = std::make_shared<tal::Action>(said::forms::cancel());
    go_ = std::make_shared<tal::Action>(said::intake::go("0"), std::nullopt, *tal::Key::from_string("Ctrl+Enter"));
    (void)foot.children().add<tal::Button>(cancel_);
    foot.children().add<tal::Button>(go_).primary = true;

    tal::Label& keys = body().children().add<tal::Label>(intake_->reviewing() ? said::review::keys() : said::intake::keys());

    keys.add_class("hint");
    keys.elide = tal::Elide::end;

    for (const Settling one : {Settling::replace, Settling::both, Settling::discard, Settling::skip}) {
        auto made = std::make_shared<tal::Action>(answer_said(one, false), answer_letter(one));

        heard_.add(made->on<tal::Run>([this, one](tal::Run&) {
            if (const std::optional<std::size_t> at = item()) intake_->settle(*at, one);
        }));
        bind(made);
        settles_.emplace_back(one, std::move(made));
    }

    bind(go_);
    bind(cancel_);
    heard_.add(go_->on<tal::Run>([this](tal::Run&) {
        if (intake_->running() || intake_->recognizing() || intake_->chosen() == 0) return;

        intake_->run();
        close();
    }));
    heard_.add(cancel_->on<tal::Run>([this](tal::Run&) { close(); }));
    heard_.add(on<tal::Arranged>([this](tal::Arranged&) { retired_.clear(); }));
    heard_.add(list_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(list_->current)) stepped(*list_->current);
    }));
    heard_.add(list_->on<tal::Picked>([this](tal::Picked& what) {
        what.take();

        const std::optional<std::size_t> at = item();

        if (!at || intake_->items()[*at].kept != Kept::none) return;

        SearchAsked asked{*at};

        notified(asked);
    }));
    heard_.add(list_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        const std::optional<std::size_t> at = item();
        const char32_t letter = what.key.letter();

        if (what.key == *tal::Key::from_string("Ctrl+F")) {
            what.take();

            if (at && intake_->items()[*at].kept == Kept::none) {
                SearchAsked asked{*at};

                notified(asked);
            }

            return;
        }

        if (letter >= U'1' && letter <= U'9' && what.key.mods() == tal::Mods{}) {
            what.take();

            if (at) intake_->pick(*at, static_cast<std::size_t>(letter - U'1'));

            return;
        }

        if (what.key == tal::Key{tal::Code::tab} && at && intake_->items()[*at].album && intake_->items()[*at].album->release) {
            what.take();
            intake_->edition(*at);

            return;
        }

        if (what.key != *tal::Key::from_string("Space")) return;

        what.take();

        if (at) intake_->toggle(*at);
    }));
    changed_ = intake_->on<IntakeChanged>([this](IntakeChanged&) { shown(); });
    shown();
}

// The item under the cursor, or none.
std::optional<std::size_t> IntakeForm::item() const {
    const std::size_t row = *list_->current;

    return row < items_of_.size() ? items_of_[row] : std::nullopt;
}

// The cursor on the item `item`.
void IntakeForm::point(std::size_t item) {
    const auto found = std::find(items_of_.begin(), items_of_.end(), std::optional<std::size_t>{item});

    if (found != items_of_.end()) list_->current = static_cast<std::size_t>(found - items_of_.begin());
}

// The focus goes to the list once the window is shown.
void IntakeForm::focused() { standing_focus_ = twa::standing(*this, *list_); }

// Most of the room: nine tenths across, all but four rows down.
tal::Size IntakeForm::measure(tal::Limits room) const {
    const int wide = std::max(80, room.most.wide * 9 / 10);
    const int high = std::max(20, room.most.high - 4);

    return tal::Size{std::clamp(wide, room.least.wide, std::max(room.most.wide, room.least.wide)), std::clamp(high, room.least.high, std::max(room.most.high, room.least.high))};
}

// The list, the foot and the detail as the intake stands: the items by group in their order, the
// cursor staying on the item it was on.
void IntakeForm::shown() {
    const Intake& intake = *intake_;
    const std::optional<std::size_t> was = item();
    const std::string from = intake.from().name().empty() ? intake.from().text() : std::string{intake.from().name()};
    std::vector<std::vector<tal::Entry>> made;
    std::vector<std::optional<std::size_t>> items;

    for (const Bound group : {Bound::coming, Bound::clash, Bound::deciding, Bound::out}) {
        bool headed = false;

        for (std::size_t at = 0; at < intake.items().size(); ++at) {
            if (intake.bound(at) != group) continue;

            if (!headed) {
                std::string named;

                switch (group) {
                    case Bound::coming: named = intake.reviewing() ? said::review::fix() : said::intake::coming(); break;
                    case Bound::clash: named = said::intake::clashing(); break;
                    case Bound::deciding: named = said::intake::deciding(); break;
                    case Bound::out:
                    case Bound::fine: named = said::intake::out(); break;
                }

                made.push_back({tal::Entry{"── " + named + " ──", "group", {}, tal::Elide::end, true}});
                items.push_back(std::nullopt);
                headed = true;
            }

            const Intake::Item& one = intake.items()[at];
            const std::string sign = bound_sign(one, group);
            const std::string sign_part = sign == "!" ? "clash" : sign == "→" ? "decide" : group == Bound::coming ? "ok" : group == Bound::clash ? "clash" : group == Bound::deciding ? "decide" : one.kept == Kept::blocked ? "bad" : "out";
            const std::string named_as = named_of(one, false);
            const bool boxed = one.kept == Kept::none || (intake.reviewing() && !one.flaws.empty());

            made.push_back({tal::Entry{!boxed ? " " : one.chosen ? "■" : "□", {}, {}, tal::Elide::none, false},
                            tal::Entry{sign, sign_part, {}, tal::Elide::none, false},
                            tal::Entry{named_as, {}, one.chosen ? std::vector<tal::Mark>{} : std::vector<tal::Mark>{tal::Mark{0, named_as.size(), "off", {}}}, tal::Elide::end, false}});
            items.push_back(at);
        }
    }

    items_of_ = std::move(items);
    rows_->set(std::move(made));

    if (was) point(*was);
    else if (*list_->current < items_of_.size() && !items_of_[*list_->current] && *list_->current + 1 < items_of_.size()) list_->current = *list_->current + 1;

    if (intake.reviewing()) {
        from_->text = intake.surveying() ? said::review::surveying(std::to_string(intake.reviewed())) : said::review::deviating(std::to_string(intake.deviating()), std::to_string(intake.reviewed()));
        summary_->text = said::review::summary(std::to_string(intake.chosen()), std::to_string(intake.trashed()), std::to_string(intake.added()));
        go_->text(said::review::go(std::to_string(intake.chosen())));
    } else {
        from_->text = intake.kind() == Operation::Kind::move ? said::intake::from_moving(intake.from().text()) : said::intake::from_copying(intake.from().text());
        summary_->text = intake.kind() == Operation::Kind::move ? said::intake::summary_moving(std::to_string(intake.chosen()), std::to_string(intake.discarded()), from, std::to_string(intake.left()), std::to_string(intake.added()))
                                                                : said::intake::summary(std::to_string(intake.chosen()), from, std::to_string(intake.junk()), std::to_string(intake.blocked()), std::to_string(intake.added()));
        go_->text(said::intake::go(std::to_string(intake.chosen())));
    }

    busy_->text = intake.recognizing() ? said::incoming::recognizing() : std::string{};
    go_->enable(!intake.recognizing() && intake.chosen() > 0);
    detailed();
}

// The cursor came to the line `row`: past a group, to the item after it (before it, when it came
// up), and the item in detail.
void IntakeForm::stepped(std::size_t row) {
    const bool up = row < last_row_;

    last_row_ = row;

    if (row < items_of_.size() && !items_of_[row]) {
        if (up && row > 0) list_->current = row - 1;
        else if (row + 1 < items_of_.size()) list_->current = row + 1;

        return;
    }

    detailed();
}

// Starts a section of the detail named `name`, a line apart from what is above it: "── Files ──",
// in the class "section".
void IntakeForm::section(const std::string& name) {
    (void)sections_->children().add<tal::Label>();
    (void)line(*sections_, "── " + name + " ──", "section");
}

// The albums the sources offer the item `one` (at `item`): each in two lines, a digit and the
// album with its share (the one chosen marked "●", in the class "picked"), then the edition of it
// that stands for it (the one chosen, else its best); a click picks it. Then what speaks for the
// edition chosen, else for the best one, each piece with its arrow (`album_evidence`).
void IntakeForm::albums_listed(const Intake::Item& one, std::size_t item) {
    const AlbumInquired& album = *one.album;
    const std::vector<std::size_t> order = intake_->album_offered(item);
    std::optional<std::size_t> shown_group;

    section(said::intake::album_candidates());

    for (std::size_t place = 0; place < order.size(); ++place) {
        const AlbumGroup& group = album.judged.groups[order[place]];
        const bool picked = album.release && std::find(group.editions.begin(), group.editions.end(), *album.release) != group.editions.end();
        const std::size_t edition = picked ? *album.release : group.editions.front();
        const AlbumRelease& release = album.releases[edition];
        const std::string share = std::to_string(std::lround(group.share * 100.0)) + "%";
        tal::Label& head = line(*sections_, std::string{picked ? "●" : " "} + std::to_string(place + 1) + "  " + group_said(group) + " · " + (place == 0 ? source_named(release.source) + " " : std::string{}) + share,
                                picked ? "picked" : "");
        tal::Label& under = line(*sections_, "    " + said::intake::edition(edition_said(release, album.judged.weighings[edition])), picked ? "picked" : "hint");

        if (picked) shown_group = place;

        for (tal::Label* clicked : {&head, &under})
            picks_.add(clicked->on<tal::MouseEvent>([this, item, place](tal::MouseEvent& what) {
                if (what.press != tal::Press::click || what.button != tal::MouseButton::left) return;

                what.take();
                intake_->pick(item, place);
            }));
    }

    line(*sections_, said::intake::album_hint(), "hint");

    const std::size_t place = shown_group.value_or(0);
    const std::size_t edition = album.release.value_or(album.judged.groups[order[place]].editions.front());
    const std::vector<Evidence> evidence = album_evidence(album.clues, album.releases[edition], album.judged.weighings[edition]);
    int widest = 0;

    section(said::intake::evidence(std::to_string(place + 1)));

    for (const Evidence& piece : evidence) widest = std::max(widest, tal::text::width(piece.what));

    for (const Evidence& piece : evidence) {
        const std::string start = padded(piece.what, widest + 2) + piece.said + "  ";
        const std::string arrow = weight_said(piece.weight);
        tal::Label& made = line(*sections_, start + arrow);

        const std::string lit = piece.weight > 0 ? "better" : piece.weight < 0 ? "worse" : "why";

        made.marks = std::vector<tal::Mark>{tal::Mark{0, piece.what.size(), "why", {}}, tal::Mark{start.size(), start.size() + arrow.size(), lit, {}}};
    }
}

// Adds to `into` a line `text` in the class `kind`; the line made.
tal::Label& IntakeForm::line(tal::Column& into, std::string text, std::string kind) {
    detail_.push_back(text);

    tal::Label& made = into.children().add<tal::Label>(std::move(text));

    made.elide = tal::Elide::end;

    if (!kind.empty()) made.add_class(kind);

    return made;
}

// The item under the cursor in detail: its head, then its sections (candidates, the clash, the
// files); the answers to a clash enabled only for one that has it.
void IntakeForm::detailed() {
    const Intake& intake = *intake_;
    const std::optional<std::size_t> at = item();
    const std::string from = intake.from().name().empty() ? intake.from().text() : std::string{intake.from().name()};
    const bool moving = intake.kind() == Operation::Kind::move;

    while (!sections_->children().empty()) retired_.push_back(sections_->children().remove(*sections_->children().begin()));

    detail_.clear();
    picks_ = tal::Hooks{};

    const Intake::Item* one = at ? &intake.items()[*at] : nullptr;
    const std::vector<Settling> offered = one != nullptr && one->kept == Kept::none ? settlings_of(*one, moving) : std::vector<Settling>{};

    for (auto& [how, action] : settles_) {
        action->enable(std::find(offered.begin(), offered.end(), how) != offered.end());
        std::string key;

        tal::text::encoded(key, answer_letter(how));
        action->text(upper(key) + "  " + answer_said(how, one != nullptr && one->clash && one->clash->series));
    }

    if (one == nullptr) {
        heading_.clear();
        title_->text = std::string{};
        chips_->set({});
        standing_->text = std::string{};
        picture_->clear();
        picture_->loading(false);
        picture_->vacant = Cover::none;
        picture_key_.clear();

        return;
    }

    const Bound bound = intake.bound(*at);

    heading_ = named_of(*one, true);

    if (one->kept == Kept::none && intake.library().holding == Holding::music && one->known.albums == 0 && !one->known.name.title.empty() && !one->known.artist.empty() && one->known.artist != various_artists)
        heading_ = one->known.artist + " – " + heading_;
    title_->text = heading_;
    const std::optional<std::size_t> twin = intake.twin(*at);

    chips_->set(chips_of(*one, intake.library().holding, twin.has_value()));
    standing_->text = standing_of(*one, bound, intake.root(), intake.library().holding, from, intake.reviewing(), intake.unnumbered(*at).size(),
                                  twin ? intake.items()[*twin].name : std::string{});
    pictured(*one);
    picture_->vacant = cover_of(*one, intake.library().holding);

    if (one->kept == Kept::none && one->found.consulted && (one->undecided || one->picked)) {
        const std::vector<std::size_t> order = intake.offered(*at);

        if (!order.empty()) {
            section(said::intake::candidates());

            for (std::size_t place = 0; place < order.size(); ++place) {
                const Candidate& candidate = one->found.consulted->candidates[order[place]];
                const bool picked = one->picked == order[place];
                std::string text = std::to_string(place + 1) + "  " + candidate.title + (candidate.years.empty() ? std::string{} : " (" + std::to_string(candidate.years.front()) + ")");

                if (candidate.runtime) text += " · " + said::intake::minutes(std::to_string(candidate.runtime->count()));

                text += " · " + source_named(candidate.source) + " " + share_said(*one->found.consulted, order[place]);
                tal::Label& made = line(*sections_, (picked ? "● " : "  ") + text, picked ? "picked" : "");
                const std::size_t item_at = *at;

                picks_.add(made.on<tal::MouseEvent>([this, item_at, place](tal::MouseEvent& what) {
                    if (what.press != tal::Press::click || what.button != tal::MouseButton::left) return;

                    what.take();
                    intake_->pick(item_at, place);
                }));
            }

            line(*sections_, said::intake::type_hint(), "hint");
        }
    }

    if (one->kept == Kept::none && one->album && !one->album->done) {
        section(said::intake::album_candidates());
        line(*sections_, said::intake::asking_album(), "hint");
    } else if (one->kept == Kept::none && one->album && (one->undecided || one->album->release) && !one->album->judged.groups.empty()) {
        albums_listed(*one, *at);
    }

    if (one->kept == Kept::none && one->clash) {
        const Clash& clash = *one->clash;

        section(one->copy ? said::review::copies() : said::intake::there_already());

        if (!clash.series) {
            const auto picture = [](const Release& release) {
                const std::string tier = resolution_tier(release) >= 0 ? resolution_said(release) : std::string{};
                const std::string codec = upper(release.codec);

                const std::string made = tier + (tier.empty() || codec.empty() ? "" : " ") + codec + (release.hdr ? " HDR" : "");

                return made.empty() ? std::string{"—"} : made;
            };
            const auto languages = [](const std::vector<std::string>& all) {
                std::string joined;

                for (const std::string& language : all) joined += (joined.empty() ? "" : ", ") + (language.empty() ? std::string{"?"} : language);

                return joined.empty() ? std::string{"—"} : joined;
            };
            const auto has = [&clash](std::initializer_list<Merit> merits, bool better) {
                const std::vector<Merit>& all = better ? clash.comparison.better : clash.comparison.worse;

                return std::any_of(merits.begin(), merits.end(), [&all](Merit one_merit) { return std::find(all.begin(), all.end(), one_merit) != all.end(); });
            };
            struct Compared {
                std::string what;
                std::string there;
                std::string coming;
                std::initializer_list<Merit> merits;
            };
            const std::array<Compared, 5> rows{{
                {said::intake::picture_row(), picture(clash.there), picture(clash.coming), {Merit::resolution, Merit::hdr, Merit::depth, Merit::codec, Merit::bitrate}},
                {said::intake::sound_row(), languages(clash.there.sounds), languages(clash.coming.sounds), {Merit::polish_sound, Merit::sounds}},
                {said::intake::subtitles_row(), languages(clash.there.subtitles), languages(clash.coming.subtitles), {Merit::polish_subtitles}},
                {said::intake::length_row(), clash.there.length ? clock_of(*clash.there.length) : std::string{"—"}, clash.coming.length ? clock_of(*clash.coming.length) : std::string{"—"}, {}},
                {said::intake::size_row(), tal::text::size(clash.there.size), tal::text::size(clash.coming.size), {}},
            }};
            const std::string there_column = one->copy ? said::review::other_column() : said::intake::there_column();
            const std::string coming_column = one->copy ? said::review::this_column() : said::intake::coming_column();
            int first = 0;
            int second = tal::text::width(there_column);

            for (const Compared& row : rows) {
                first = std::max(first, tal::text::width(row.what));
                second = std::max(second, tal::text::width(row.there));
            }

            line(*sections_, padded({}, first + 2) + padded(there_column, second + 2) + coming_column, "hint");

            for (const Compared& row : rows) {
                const std::string start = padded(row.what, first + 2);
                const std::string middle = padded(row.there, second + 2);
                std::string text = start + middle + row.coming;

                tal::Label& made = line(*sections_, text);
                std::vector<tal::Mark> marks;

                if (has(row.merits, true)) {
                    marks.push_back(tal::Mark{start.size(), start.size() + row.there.size(), "worse", {}});
                    marks.push_back(tal::Mark{start.size() + middle.size(), text.size(), "better", {}});
                } else if (has(row.merits, false)) {
                    marks.push_back(tal::Mark{start.size(), start.size() + row.there.size(), "better", {}});
                    marks.push_back(tal::Mark{start.size() + middle.size(), text.size(), "worse", {}});
                }

                made.marks = std::move(marks);
            }

            line(*sections_, said::intake::proposed(compared_said(clash), settling_said(clash.comparison.proposed, false)), "hint");
        } else {
            line(*sections_, said::incoming::series_counts(std::to_string(clash.episodes_there), std::to_string(clash.episodes_coming), std::to_string(clash.episodes_both)));
        }

        tal::Row& answers = sections_->children().add<tal::Row>(1);

        for (auto& [how, action] : settles_) {
            if (std::find(offered.begin(), offered.end(), how) == offered.end()) continue;

            tal::Button& made = answers.children().add<tal::Button>(action);

            if (clash.settling == how) made.add_class("chosen");
        }

        detail_.push_back(said::intake::now_settled(settling_said(clash.settling, clash.series)));
    }

    redescribed(*one);
    section(said::intake::files());

    const bool sweeping = intake.reviewing() && intake.reports().junk;

    if (one->kept == Kept::kind) {
        const std::string start = "– " + one->name + (one->foldered ? "/" : "") + "  ";
        const std::string where = said::intake::belongs(from, other_library(intake.library().holding));

        const std::size_t sign = std::string{"– "}.size();

        line(*sections_, start + where).marks = std::vector<tal::Mark>{tal::Mark{0, sign - 1, "junk", {}}, tal::Mark{sign, start.size() - 2, "junkname", {}}, tal::Mark{start.size(), start.size() + where.size(), "why", {}}};

        return;
    }

    if (one->files.empty()) {
        line(*sections_, intake.recognizing() ? said::intake::sifting() : said::intake::no_files(), "hint");

        return;
    }

    const Settling settling = one->clash ? one->clash->settling : Settling::both;
    const bool discarding = intake.discarding(*one);
    int widest = 0;

    for (const Sifted& file : one->files) widest = std::max(widest, tal::text::width(file.place));

    widest = std::min(widest, most_named);

    std::size_t listed = 0;

    for (const Sifted& file : one->files) {
        if (listed++ == most_files) {
            line(*sections_, said::intake::more_files(std::to_string(one->files.size() - most_files)), "hint");

            break;
        }

        std::string sign;
        std::string where;
        std::string part;

        const bool replaced = std::any_of(one->adds.begin(), one->adds.end(), [&file](const Furnishing& add) { return add.aside.same(file.from) || add.replacing.same(file.from); });

        if (replaced) {
            sign = "–";
            where = intake.reviewing() || intake.kind() == Operation::Kind::move ? said::review::to_trash(said::review::misdescribed_said()) : said::intake::stays(from, said::review::misdescribed_said());
            part = "junk";
        } else if (intake.reviewing() && file.said.lot != Lot::kept) {
            sign = file.said.lot == Lot::blocked ? "✗" : "–";
            where = sweeping ? said::review::to_trash(ground_said(file.said.ground)) : said::review::kept_junk(ground_said(file.said.ground));
            part = file.said.lot == Lot::blocked ? "bad" : "junk";
        } else if (intake.reviewing() && one->kept == Kept::none && !file.to.empty() && file.to.same(file.from)) {
            sign = "✔";
            where = said::review::unchanged();
            part = "keep";
        } else if (file.said.lot != Lot::kept && discarding) {
            sign = file.said.lot == Lot::blocked ? "✗" : "–";
            where = said::review::to_trash(ground_said(file.said.ground));
            part = file.said.lot == Lot::blocked ? "bad" : "junk";
        } else if (file.said.lot == Lot::blocked) {
            sign = "✗";
            where = said::intake::blocked_file(from, ground_said(file.said.ground));
            part = "bad";
        } else if (file.said.lot == Lot::junk) {
            sign = "–";
            where = said::intake::stays(from, ground_said(file.said.ground));
            part = "junk";
        } else if (one->kept != Kept::none || file.to.empty()) {
            sign = "–";
            where = said::intake::stays(from, ground_said(file.said.ground));
            part = "junk";
        } else if (one->clash && settling == Settling::skip) {
            sign = "–";
            where = said::intake::stays(from, said::incoming::settle_skip());
            part = "junk";
        } else if (one->clash && settling == Settling::discard) {
            sign = "–";
            where = said::incoming::settle_discard();
            part = "junk";
        } else {
            std::vector<std::string> parts = parts_of(under(intake.root(), file.to));
            std::string shown_as;

            if (parts.size() > 1) parts.erase(parts.begin());

            for (const std::string& part_of : parts) shown_as += (shown_as.empty() ? "" : "/") + part_of;

            sign = "✔";
            where = "→ " + shown_as;
            part = "keep";
        }

        const std::string start = sign + " " + padded(fitted(file.place, widest), widest) + "  ";

        tal::Label& made = line(*sections_, start + where);

        std::vector<tal::Mark> marks{tal::Mark{0, sign.size(), part, {}}};

        if (part == "junk") marks.push_back(tal::Mark{sign.size() + 1, sign.size() + 1 + fitted(file.place, widest).size(), "junkname", {}});

        if (part != "keep") marks.push_back(tal::Mark{start.size(), start.size() + where.size(), "why", {}});

        made.marks = std::move(marks);
    }

    if (intake.reviewing()) folders_listed(*one, widest);

    added(*one);
}

// Under the files of the item `one` under review, the folders in it that are not needed
// (`Intake::Item::nested`, found only when junk is reported): each that goes whole into the
// library's trash, and each that goes once its subtitles are beside the film.
void IntakeForm::folders_listed(const Intake::Item& one, int widest) {
    const auto listed = [this, &one, widest](const tal::Path& folder, const std::string& where) {
        const std::string place = fitted(under(one.entry.where, folder) + "/", widest);
        const std::string start = "– " + padded(place, widest) + "  ";
        tal::Label& made = line(*sections_, start + where);

        made.marks = std::vector<tal::Mark>{tal::Mark{0, std::string_view{"–"}.size(), "junk", {}}, tal::Mark{std::string_view{"– "}.size(), std::string_view{"– "}.size() + place.size(), "junkname", {}},
                                            tal::Mark{start.size(), start.size() + where.size(), "why", {}}};
    };

    for (const tal::Path& folder : one.nested.aside) listed(folder, said::review::to_trash(said::review::nested_folder()));

    for (const tal::Path& folder : one.nested.emptied) listed(folder, said::review::emptied());
}

// The section of the description of another film beside the item `one` (`Intake::Item::redescribed`):
// each field as it says it and as the source does, the first faint, those that differ standing out.
void IntakeForm::redescribed(const Intake::Item& one) {
    if (one.redescribed.empty()) return;

    section(said::review::redescribed(one.known.misdescribed));

    int widest = 0;
    int was_widest = 0;

    for (const Redescribed& row : one.redescribed) {
        widest = std::max(widest, tal::text::width(row.field));
        was_widest = std::max(was_widest, tal::text::width(row.was));
    }

    for (const Redescribed& row : one.redescribed) {
        const std::string start = padded(row.field, widest) + "  ";
        const std::string was = padded(row.was, was_widest);
        const std::string text = start + was + "  → " + row.now;
        tal::Label& made = line(*sections_, text);
        std::vector<tal::Mark> marks{tal::Mark{0, row.field.size(), "why", {}}};

        if (row.was != row.now) {
            marks.push_back(tal::Mark{start.size(), start.size() + row.was.size(), "bad", {}});
            marks.push_back(tal::Mark{text.size() - row.now.size(), text.size(), "add", {}});
        }

        made.marks = std::move(marks);
    }
}

// The section of what the item `one` is furnished with (`Intake::Item::adds`): each file, where it
// goes and where it comes from; while it is being fetched, that it is; what could not be had.
void IntakeForm::added(const Intake::Item& one) {
    if (one.kept != Kept::none || (one.adds.empty() && one.unfurnished.empty() && !intake_->recognizing())) return;

    section(said::intake::adds());

    int widest = 0;

    for (const Furnishing& add : one.adds) widest = std::max(widest, tal::text::width(std::string{add.to.name()}));

    for (const Furnishing& add : one.adds) {
        const std::string start = "+ " + padded(std::string{add.to.name()}, widest) + "  ";

        line(*sections_, start + add.from).marks = std::vector<tal::Mark>{tal::Mark{0, 1, "add", {}}, tal::Mark{start.size(), start.size() + add.from.size(), "why", {}}};
    }

    if (!one.unfurnished.empty()) line(*sections_, said::intake::unfurnished(one.unfurnished), "hint");
    else if (one.adds.empty()) line(*sections_, said::intake::furnishing(), "hint");
}

// The picture of the item `one` beside its head: its own artwork (a picture of its files that
// goes in), else the poster or cover it is furnished with, else the thumbnail of the candidate it
// is named by; none without any. Each fetched once (`picture_fetched`).
void IntakeForm::pictured(const Intake::Item& one) {
    std::string key;
    bool disk = false;

    for (const Sifted& file : one.files) {
        const std::string ending = tal::text::lowered(file.from.extension());

        if (file.said.lot == Lot::kept && !file.to.empty() && std::find(picture_endings.begin(), picture_endings.end(), ending) != picture_endings.end()) {
            key = file.from.text();
            disk = true;

            break;
        }
    }

    for (const Furnishing& add : one.adds) {
        const std::string name = tal::text::lowered(add.to.name());

        if (!key.empty() || (name != "poster.jpg" && name != "cover.jpg")) continue;

        key = "add:" + add.to.text();

        if (!pictures_.contains(key)) pictures_.emplace(key, add.content);
    }

    if (key.empty() && one.kept == Kept::none && one.found.consulted) {
        const std::size_t which = one.picked.value_or(one.found.consulted->judged.best);

        if (which < one.found.consulted->candidates.size()) key = one.found.consulted->candidates[which].thumbnail;
    }

    if (key == picture_key_) return;

    picture_key_ = key;

    const auto held = pictures_.find(key);

    if (key.empty() || held == pictures_.end() || held->second.empty()) picture_->clear();
    else picture_->hold(held->second);

    if (!key.empty() && held == pictures_.end()) {
        pictures_.emplace(key, tal::Bytes{});
        fetching_.insert(key);
        fetches_.run(picture_fetched(key, disk));
    }

    picture_->loading(fetching_.contains(key));
}

// The picture `key` (a file of the disk, when `disk`, else an address on the web) fetched and
// kept; shown when it is still the one wanted, which loads till then. One that fails stays blank.
tal::Task<void> IntakeForm::picture_fetched(std::string key, bool disk) {
    tal::Bytes picture;

    try {
        if (disk) picture = (co_await intake_->files()->read(tal::Path{key})).value_or(tal::Bytes{});
        else picture = co_await picture_from(tal::Port<Web>{}, key);
    } catch (const tal::Trouble&) {
        picture.clear();
    }

    fetching_.erase(key);
    pictures_[key] = picture;

    if (key != picture_key_) co_return;

    picture_->loading(false);

    if (!picture.empty()) picture_->hold(std::move(picture));
}

}
