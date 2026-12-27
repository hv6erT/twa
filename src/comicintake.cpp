#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/task.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "books.hpp"
#include "comics.hpp"
#include "comicshelf.hpp"
#include "decisions.hpp"
#include "evidence.hpp"
#include "intake.hpp"

// The comics coming into a library, gathered by their series: all the new ones of a series are one
// item, however many files and folders they come in, and each one the library has already is an
// item of its own, to be settled apart.

namespace twa {

namespace {

// A comic coming in, and the item it was found in.
struct Coming {
    std::size_t origin = 0;
    ShelvedVolume volume{};
};

// Whether `one` is a folder or a link to one.
bool folder_like(const tal::fs::Entry& one) { return one.type == tal::fs::Type::folder || (one.type == tal::fs::Type::link && one.reach == tal::fs::Type::folder); }

}

// Starts to gather the comics once each entry coming in is recognized (`gather_comics`), once.
void Intake::take_comics() {
    if (gathered_) return;

    for (const Item& one : items_) {
        if (one.kept != Kept::none || !recognizable_in(one.entry, library_.holding)) continue;

        const Recognized* said = recognition_->of(one.name);

        if (said == nullptr || said->standing == Standing::waiting) return;
    }

    gathered_ = true;
    ++inquiring_;
    works_.run(gather_comics());
}

// The entries coming in as items: the new comics that go into one folder of the library, wherever
// they come from, are one; each that is there already by its number is one of its own, and so is
// each to be decided. An entry whose comics are all in one item is that item; one whose comics part
// is none any more (`Item::container`). What else lies in a folder goes with the new comics of its
// series.
tal::Task<void> Intake::gather_comics() {
    const int now = this_year(clock_);
    const std::size_t many = items_.size();
    std::map<std::string, std::vector<Coming>> series;
    std::vector<std::vector<Coming>> parcels;
    std::vector<std::size_t> shares(many, 0);
    // What the items are to say, given to them all at once: the disk is read in between, and the
    // pane is not to show an item half made.
    std::map<std::size_t, Recognized> told;
    std::set<std::size_t> emptied;

    for (std::size_t at = 0; at < many; ++at) {
        const Item& one = items_[at];

        if (one.kept != Kept::none || !recognizable_in(one.entry, library_.holding)) continue;

        Recognized& found = told[at] = *recognition_->of(one.name);

        if (!found.comics) continue;

        for (ShelvedVolume& volume : found.comics->all) {
            // Which of its series a comic is of which only the title is known, nothing says yet.
            if (volume.comic.form == ComicForm::alone && !volume.comic.title.empty() && words_key(volume.comic.title) != words_key(volume.comic.series)) volume.guessed = true;

            if (volume.to.empty() || volume.guessed || volume.broken) parcels.push_back({Coming{at, volume}});
            else series[tal::text::folded(volume.to.substr(0, volume.to.find('/')))].push_back(Coming{at, volume});
        }
    }

    for (auto& [key, all] : series) {
        const std::string folder = all.front().volume.to.substr(0, all.front().volume.to.find('/'));
        const std::vector<ShelvedVolume> there = co_await volumes_there(files_, root_, folder, now);
        std::vector<Coming> fresh;
        std::set<std::string> taken;

        for (Coming& one : all) {
            const auto present = std::find_if(there.begin(), there.end(), [&one](const ShelvedVolume& other) { return same_number(one.volume.comic, other.comic); });

            if (present != there.end()) {
                // A title the library knows is not lost when the one coming in says none.
                if (one.volume.comic.title.empty() && !present->comic.title.empty()) {
                    one.volume.comic.title = present->comic.title;
                    one.volume.to = folder + "/" + comic_placed(one.volume.comic, folder).stem + one.volume.to.substr(one.volume.to.rfind('.'));
                }

                parcels.push_back({std::move(one)});

                continue;
            }

            one.volume.to = untaken(std::move(one.volume.to), taken);
            fresh.push_back(std::move(one));
        }

        if (!fresh.empty()) parcels.push_back(std::move(fresh));
    }

    for (const std::vector<Coming>& parcel : parcels) {
        std::set<std::size_t> origins;

        for (const Coming& one : parcel) origins.insert(one.origin);

        for (const std::size_t origin : origins) ++shares[origin];
    }

    std::vector<Item> parted;

    for (std::vector<Coming>& parcel : parcels) {
        std::set<std::size_t> origins;
        ShelvedComics comics;

        for (const Coming& one : parcel) origins.insert(one.origin);

        const std::size_t first = *origins.begin();

        if (origins.size() == 1 && shares[first] == 1) {
            Recognized& whole = told.at(first);

            comics = std::move(*whole.comics);
            comics.all.clear();

            for (Coming& one : parcel) comics.all.push_back(std::move(one.volume));

            const bool scans = !comics.all.empty() && comics.all.front().scans;

            whole = comics_shelved(whole.now, !scans && folder_like(items_[first].entry), std::move(comics));

            continue;
        }

        const std::string home = parcel.front().volume.to.substr(0, parcel.front().volume.to.find('/'));
        Item made;

        for (Coming& one : parcel) comics.all.push_back(std::move(one.volume));

        const bool settled = !comics.all.front().guessed && !comics.all.front().broken;
        const std::string from = comics.all.front().from;

        made.entry = items_[first].entry;

        for (const std::size_t origin : origins) {
            const tal::fs::Entry& entry = items_[origin].entry;
            Recognized& held = told.at(origin);

            emptied.insert(origin);

            if (folder_like(entry)) made.leaving.push_back(entry.where);

            if (!settled || !held.comics) continue;

            // What lies beside them goes once, with the first of them that goes into its folder.
            std::vector<std::pair<std::string, std::string>>& rest = held.comics->rest;

            for (auto& [here, to] : rest)
                if (to.starts_with(home + "/")) comics.rest.emplace_back(std::move(here), std::move(to));

            std::erase_if(rest, [](const auto& pair) { return pair.first.empty(); });
        }

        if (comics.all.size() == 1 && folder_like(made.entry)) {
            const tal::Path whole{from};
            const tal::Path where = whole.absolute() ? whole : root_ / from;
            std::optional<tal::fs::Entry> file;

            try {
                file = co_await files_->look(where);
            } catch (const tal::Trouble&) {
            }

            if (!file) {
                file.emplace();
                file->where = where;
                file->type = tal::fs::Type::file;
            }

            made.entry = std::move(*file);
        }

        const bool several = comics.all.size() > 1;

        made.name = std::string{made.entry.where.name()};
        made.foldered = folder_like(made.entry);
        made.found = comics_shelved(several ? told.at(first).now : from, several, std::move(comics));
        parted.push_back(std::move(made));
    }

    for (auto& [at, found] : told) items_[at].found = std::move(found);

    for (const std::size_t at : emptied) items_[at].container = true;

    for (Item& one : parted) items_.push_back(std::move(one));

    for (std::size_t at = 0; at < items_.size(); ++at) {
        Item& one = items_[at];

        if (one.container || one.kept != Kept::none || one.found.standing == Standing::waiting) continue;

        one.known = one.found;
        one.examined = true;
        one.undecided = one.found.standing == Standing::deciding || one.found.standing == Standing::unknown;
        one.chosen = one.found.standing == Standing::moving;
        examine(at);
        ask_comic(at);
    }

    --inquiring_;
    tell_changed();
}

// Whether the sources are asked of the comics `one`: of one series, all of which open. Under review
// only where their answer is of use: they are to be decided or moved.
bool Intake::asks_comic(const Item& one) const {
    if (item_sources_.empty() || one.comic || one.container || one.kept != Kept::none || !one.found.comics || one.found.albums > 0) return false;

    const std::vector<ShelvedVolume>& all = one.found.comics->all;

    if (all.empty() || all.front().comic.series.empty() || std::any_of(all.begin(), all.end(), [](const ShelvedVolume& volume) { return volume.broken; })) return false;

    // Files that say nothing of themselves are to be told who made them.
    const bool bare = library_.retag && std::any_of(all.begin(), all.end(), [](const ShelvedVolume& volume) { return !volume.told && !volume.sealed; });

    return !reviewing_ || one.undecided || one.known.standing == Standing::moving || bare;
}

// Notes what the files of the comics `item` are to say of them otherwise, where the library writes
// that (`Library::retag`): of each that is a CBZ or goes as one, by what it is named and by the
// series it is of at the sources, chosen or certain (`comic_described`). And how many of them say
// nothing (`ComicDescribing::bare`), and how many are archives nothing can be written into.
void Intake::describe(std::size_t item) {
    Item& one = items_[item];

    one.describing = ComicDescribing{};

    if (one.kept != Kept::none || !one.known.comics || one.known.albums > 0) return;

    std::vector<const ComicEdition*> known;
    const bool chosen = one.comic && one.comic->edition && one.comic->chosen;

    if (one.comic && one.comic->done && !one.comic->heard.editions.empty()) {
        std::optional<std::size_t> its = one.comic->edition;

        if (!its && one.comic->judged.verdict == Verdict::certain && !one.manual) its = one.comic->judged.best;

        if (its) known = same_series(one.comic->heard.editions, one.comic->judged, *its);
    }

    for (const ShelvedVolume& volume : one.known.comics->all) {
        const bool pdf = volume.format == "PDF";

        if (!volume.told && !volume.scans && !volume.broken && !pdf) ++one.describing.bare;

        if (!library_.retag || volume.guessed || volume.broken || pdf || volume.comic.series.empty()) continue;

        if (volume.sealed || (volume.format != "CBZ" && !volume.cbz)) {
            ++one.describing.sealed;

            continue;
        }

        const ComicTold told = volume.told.value_or(ComicTold{});
        std::vector<ComicChange> changes = comic_changes(told, comic_described(volume.comic, told, library_.server, known, chosen));

        if (!changes.empty()) one.describing.says.emplace(volume.from, std::move(changes));
    }
}

// How many bytes come into the trash of the library as comics chosen are written anew, what they
// were kept there; none in a copy, where that stays where it was.
std::uint64_t Intake::kept_bytes() const {
    std::uint64_t made = 0;

    if (kind_ != Operation::Kind::move && !reviewing_) return made;

    for (const Item& one : items_) {
        if (!one.chosen || one.kept != Kept::none || !one.known.comics) continue;

        for (const ShelvedVolume& volume : one.known.comics->all)
            if (volume.cbz || one.describing.says.contains(volume.from)) made += volume.size;
    }

    return made;
}

// The comics of the item `item` put among those to be asked of (`inquire_comics`), when they are
// (`asks_comic`).
void Intake::ask_comic(std::size_t item) {
    if (!asks_comic(items_[item])) return;

    items_[item].comic.emplace();
    ++inquiring_;
    comics_asked_.push_back(item);

    if (asking_comics_) return;

    asking_comics_ = true;
    works_.run(inquire_comics());
}

// Asks the sources of the comics that wait for it, one item after another, so that each series is
// asked once however many items it has: the series of their name, weighed by what the disk says
// (`comics_judged`). The item, still there, takes them (`take_series`).
tal::Task<void> Intake::inquire_comics() {
    constexpr std::size_t answers_between = 10;
    std::size_t answers = 0;

    while (!comics_asked_.empty()) {
        co_await gate_->pass();

        const std::size_t item = comics_asked_.front();

        comics_asked_.pop_front();

        const std::shared_ptr<Inquiry> inquiry = item_inquiry();
        ComicInquired made;

        made.clues = comic_clues(items_[item].found);

        try {
            made.heard = co_await inquiry->comics(made.clues.series);
        } catch (const tal::Trouble& why) {
            made.heard.why = why.what();
        }

        if (comics_asked_.empty() || ++answers % answers_between == 0) {
            try {
                co_await inquiry->keep();
            } catch (const tal::Trouble&) {
            }
        }

        made.judged = comics_judged(made.clues, made.heard.editions);
        made.done = true;

        const bool there = items_[item].comic.has_value();

        if (there) {
            take_series(item, std::move(made));
            describe(item);

            if (reviewing_ && !running_) note_flaws(item);
        }

        --inquiring_;

        if (there) recall(item);

        tell_changed();
    }

    asking_comics_ = false;
}

// The item `item` takes what was inquired of its comics, `made`. One the person chose a series for
// meanwhile takes it (`choose_series`); else one nobody touched that goes somewhere, or is still to
// be decided, is completed by the best one when it is certain, or, to be decided, close: then it
// stays to be decided unless it chooses alone (`alone_at`). One of which the sources do not say
// either which of its series it is stays to be decided.
void Intake::take_series(std::size_t item, ComicInquired made) {
    Item& one = items_[item];
    std::optional<ComicEdition> wanted = std::move(one.comic->wanted);

    made.wanted.reset();
    one.comic = std::move(made);

    if (wanted) {
        (void)choose_series(item, std::move(*wanted));

        return;
    }

    if (running_ || one.touched || one.kept != Kept::none || (!one.undecided && one.known.standing != Standing::moving)) return;

    const ComicsJudged judged = one.comic->judged;
    const Verdict verdict = one.comic->heard.editions.empty() ? Verdict::none : judged.verdict;
    const bool undecided = one.undecided;

    if (verdict != Verdict::certain && (verdict != Verdict::close || !undecided)) return;

    if (!apply_series(item, judged.best, false)) return;

    // Named by twa's own choice, not the person's: a decision of theirs from before still goes over
    // it (`recall`).
    Item& after = items_[item];

    after.touched = false;
    after.automatic = true;

    const bool known = after.known.standing != Standing::deciding && after.known.standing != Standing::unknown;

    if (undecided && known && verdict == Verdict::certain) after.undecided = false;

    if (after.undecided && known) after.alone = alone_at(judged.series, library_.choosing);

    if (after.alone) after.undecided = false;

    if (after.undecided) after.chosen = false;
}

// The series `edition` of those of the item `item` completes its comics, from what the disk says of
// them, and after it the same series at the other sources (`comics_by`), laid out anew
// (`comics_renamed`). The name of the series goes over theirs when the National Library gives it,
// or that of the one the person chose (`chosen`), and so does the year it began when it was chosen
// or Comic Vine says it. False, nothing changed, without such a series.
bool Intake::apply_series(std::size_t item, std::size_t edition, bool chosen) {
    Item& one = items_[item];

    if (!one.comic || edition >= one.comic->heard.editions.size() || !one.found.comics) return false;

    const std::vector<ComicEdition>& all = one.comic->heard.editions;
    const std::vector<std::size_t>& groups = one.comic->judged.groups;
    const SeriesFolders folders = recognition_->series() != nullptr ? *recognition_->series() : SeriesFolders{};
    std::vector<Comic> as = comics_of(one.found);

    if (chosen) as = comics_by(std::move(as), all[edition], true);

    for (std::size_t at = 0; at < all.size(); ++at) {
        if ((chosen && at == edition) || groups[at] != groups[edition]) continue;

        as = comics_by(std::move(as), all[at], !chosen && all[at].source == "bn-comics");

        // The one the pane shows as chosen is the one that names them.
        if (!chosen && all[at].source == "bn-comics") edition = at;
    }

    if (all[edition].began && (chosen || all[edition].source == "comicvine"))
        for (Comic& comic : as)
            if (chosen || !comic.began) comic.began = all[edition].began;

    Recognized made = comics_renamed(one.found, std::move(as), folders);

    one.comic->edition = edition;
    one.comic->chosen = chosen;

    // A folder of scans the person named by a series is named, unless which volume of it is not
    // said.
    if (chosen)
        for (ShelvedVolume& volume : made.comics->all) volume.guessed = volume.guessed && !(volume.scans && (volume.comic.form != ComicForm::alone || all[edition].volumes.size() < 2));

    if (chosen && std::none_of(made.comics->all.begin(), made.comics->all.end(), [](const ShelvedVolume& volume) { return volume.guessed || volume.broken; }) && made.standing == Standing::deciding) made.standing = Standing::moving;

    if (made == one.known && !chosen) return true;

    one.known = std::move(made);
    one.picked.reset();
    one.manual = false;
    one.chosen = one.known.standing == Standing::moving;
    one.touched = true;
    one.automatic = false;
    one.toggled = false;
    one.clash.reset();
    examine(item);

    return true;
}

// The series `edition` chosen in the pane of the comics `item`, decided now by the person: it names
// them all, whatever the disk says of them. Before the sources answered it waits for them. False
// when it cannot be taken. A comic whose number nothing tells stays to be decided under it.
bool Intake::choose_series(std::size_t item, ComicEdition edition) {
    if (running_ || item >= items_.size() || items_[item].kept != Kept::none || !items_[item].found.comics || items_[item].found.comics->all.empty()) return false;

    Item& one = items_[item];

    if (!one.comic || !one.comic->done) {
        if (!one.comic) {
            one.comic.emplace();
            ++inquiring_;
            comics_asked_.push_back(item);

            if (!asking_comics_) {
                asking_comics_ = true;
                works_.run(inquire_comics());
            }
        }

        one.comic->wanted = std::move(edition);
        one.touched = true;
        one.automatic = false;
        tell_changed();

        return true;
    }

    std::vector<ComicEdition>& all = one.comic->heard.editions;
    const auto found = std::find_if(all.begin(), all.end(), [&edition](const ComicEdition& other) { return other.source == edition.source && other.id == edition.id; });
    const auto at = static_cast<std::size_t>(found - all.begin());

    if (found == all.end()) {
        all.push_back(std::move(edition));
        one.comic->judged = comics_judged(one.comic->clues, all);
    }

    if (!apply_series(item, at, true)) return false;

    const std::vector<ShelvedVolume>& volumes = one.known.comics->all;

    one.undecided = one.known.standing == Standing::deciding || one.known.standing == Standing::unknown;
    one.alone.reset();
    one.decided = Decision{all[at].source, all[at].id, volumes.size() == 1 ? comic_written(volumes.front().comic) : volumes.front().comic.series + " |", false, {}};
    one.remembered = false;
    tell_changed();

    return true;
}

// What the person decided of the comics of the item `one`, kept by the place of each in the
// library, there now and where it goes, so that it is not named by its file again.
void Intake::note_comic_decision(const Item& one) {
    if (!one.decided || !one.known.comics) return;

    if (!reviewing_)
        if (const std::optional<std::string> key = decision_key_of(one)) keep_decision(*key, *one.decided);

    const bool going = one.known.standing == Standing::moving && (running_ || one.chosen);

    for (const ShelvedVolume& volume : one.known.comics->all) {
        Decision decision = *one.decided;

        decision.title = comic_written(volume.comic);

        if (reviewing_) keep_decision(comic_decision_key(volume.from), decision);

        if (going) keep_decision(comic_decision_key(volume.to), decision);
    }
}

}
