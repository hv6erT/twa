#include "tidying.hpp"

#include <cmath>
#include <algorithm>
#include <array>
#include <set>
#include <utility>

#include "tal/bytes.hpp"
#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "evidence.hpp"
#include "forms.hpp"
#include "options.hpp"
#include "said.hpp"
#include "searching.hpp"
#include "web.hpp"

namespace twa {

namespace {

// How many candidates of the sources a decision offers, each picked by its digit.
constexpr std::size_t most_offered = 9;

// Whether `one` is a folder or a link to one.
bool folder_entry(const tal::fs::Entry& one) { return one.type == tal::fs::Type::folder || (one.type == tal::fs::Type::link && one.reach == tal::fs::Type::folder); }

// The share of the certainty from which a candidate is the sources' own choice, not one picked by
// hand among several (the threshold of `judged`).
constexpr double certain_share = 0.95;

// The names of `relative`, a path under a root parted by "/".
std::vector<std::string> names_of(const std::string& relative) {
    std::vector<std::string> made;
    std::size_t at = 0;

    while (at <= relative.size()) {
        const std::size_t end = std::min(relative.find('/', at), relative.size());

        if (end > at) made.push_back(relative.substr(at, end - at));

        at = end + 1;
    }

    return made;
}

// `root` with the names of `relative` under it.
tal::Path joined(tal::Path root, const std::string& relative) {
    for (const std::string& one : names_of(relative)) root = root / one;

    return root;
}

// "Title (Year)" of `name`, or the title alone.
std::string titled(const Named& name) { return name.title + (name.year ? " (" + std::to_string(*name.year) + ")" : std::string{}); }

// "Title (Year)" of `one`, a candidate of a source, by the first year it knows.
std::string titled(const Candidate& one) { return one.title + (one.years.empty() ? std::string{} : " (" + std::to_string(one.years.front()) + ")"); }

// `share` of a whole as a percent: "42%".
std::string percent(double share) { return std::to_string(std::lround(share * 100.0)) + "%"; }

// What the line under an item says of what the sources answered of it (`said`), for one to be
// decided: the candidates close to each other, the sources unsure, knowing no such name, or silent;
// nothing when they were not asked.
std::string undecided_said(const std::optional<Consulted>& said) {
    if (!said) return said::tidy::no_year();

    if (said->answered.empty() && !said->silent.empty()) return said::tidy::silent();

    if (said->candidates.empty()) return said::tidy::unknown_to_sources();

    if (said->judged.verdict == Verdict::close) return said::tidy::close(std::to_string(said->candidates.size()));

    return said::tidy::unsure();
}

// What the line under an item to be moved says of where its name comes from: its print (the place
// it had before it was moved outside twa), the disk alone, a source certain of it (with what speaks
// for it), the number in its description, or a candidate chosen by hand.
std::string ready_said(const Recognized& known) {
    if (!known.printed.empty()) return said::prints::from(known.printed);

    const Candidate* best = known.consulted ? known.consulted->best() : nullptr;

    if (best == nullptr || known.consulted->judged.verdict != Verdict::certain) return said::tidy::from_name();

    const std::string source = source_named(best->source) + " " + best->id;

    if (known.consulted->identified) return said::tidy::identified(source);

    const Judged& judged = known.consulted->judged;
    const std::string why = judged.best < judged.weighings.size() ? evidence_said(known.clues(), *best, judged.weighings[judged.best]) : std::string{};

    return judged.certainty >= certain_share ? said::tidy::certain(source, why) : said::tidy::picked(source, why);
}

}

// The candidates of `said` as the decision offers them, the one the most speaks for first, nine at
// most (a digit picks each).
std::vector<std::size_t> ranked(const Consulted& said) {
    std::vector<std::size_t> made;

    for (std::size_t at = 0; at < said.candidates.size(); ++at) made.push_back(at);

    const auto share = [&said](std::size_t at) { return at < said.judged.certainties.size() ? said.judged.certainties[at] : 0.0; };

    std::stable_sort(made.begin(), made.end(), [&share](std::size_t one, std::size_t other) { return share(one) > share(other); });

    if (made.size() > most_offered) made.resize(most_offered);

    return made;
}

// What speaks for or against `candidate` in words, by its weighing `weighing` against what the disk
// says (`clues`): the name, the year against the source's, the length of the file against the
// runtime ("nazwa ✔ · rok 1996, premiera 1995 ✔ · czas 2:43 ≈ 170 min w PAL ✔"); what was not
// weighed is not said.
std::string evidence_said(const Clues& clues, const Candidate& candidate, const Weighing& weighing) {
    std::vector<std::string> parts;

    switch (weighing.name_fit) {
        case NameFit::same: parts.push_back(said::tidy::name_same()); break;
        case NameFit::shortened: parts.push_back(said::tidy::name_shortened()); break;
        case NameFit::near: parts.push_back(said::tidy::name_near()); break;
        case NameFit::far: parts.push_back(said::tidy::name_far()); break;
        case NameFit::numbered: parts.push_back(said::tidy::name_numbered()); break;
        case NameFit::none: break;
    }

    if (clues.year && weighing.year) {
        const std::string mine = std::to_string(*clues.year);
        const std::string theirs = std::to_string(*weighing.year);

        switch (weighing.year_fit) {
            case YearFit::same: parts.push_back(said::tidy::year_same(mine)); break;
            case YearFit::abroad: parts.push_back(said::tidy::year_abroad(mine, theirs)); break;
            case YearFit::late: parts.push_back(said::tidy::year_late(mine, theirs)); break;
            case YearFit::century:
            case YearFit::swapped: parts.push_back(said::tidy::year_slip(mine, theirs)); break;
            case YearFit::other: parts.push_back(said::tidy::year_other(mine, theirs)); break;
            case YearFit::none: break;
        }
    }

    if (clues.length && candidate.runtime) {
        const std::string mine = clock_of(*clues.length);
        const std::string theirs = std::to_string(candidate.runtime->count());

        switch (weighing.length_fit) {
            case LengthFit::same: parts.push_back(said::tidy::length_same(mine, theirs)); break;
            case LengthFit::pal: parts.push_back(said::tidy::length_pal(mine, theirs)); break;
            case LengthFit::cut: parts.push_back(said::tidy::length_cut(mine, theirs)); break;
            case LengthFit::sample: parts.push_back(said::tidy::length_sample(mine)); break;
            case LengthFit::other: parts.push_back(said::tidy::length_other(mine, theirs)); break;
            case LengthFit::none: break;
        }
    }

    std::string made;

    for (const std::string& one : parts) made += (made.empty() ? "" : " · ") + one;

    return made;
}

namespace {

// The steps that put every file of `known` (an album, or the albums of an artist) lying at `where`
// under `root` where its pairs (`inside`) want it: the folders of the targets made first, the
// parents before their folders; then the files moved one by one; then the folders of `where`
// (itself, when `foldered`) the moves left, the deepest first, cleared when nothing stayed in
// them, but never a folder a target lies in.
std::vector<TidyStep> placed_inside(const tal::Path& root, const tal::Path& where, bool foldered, const Recognized& known) {
    std::vector<TidyStep> made;
    std::set<std::string> folders;
    std::set<std::string> left;
    const std::string base = foldered ? under(root, where) : std::string{};

    for (const auto& [from, to] : known.inside) {
        if (from == to) continue;

        const std::vector<std::string> names = names_of(to);
        std::string folder;

        for (std::size_t at = 0; at + 1 < names.size(); ++at) {
            folder += (folder.empty() ? "" : "/") + names[at];
            folders.insert(folder);
        }

        if (!foldered) continue;

        const std::vector<std::string> source = names_of(from);
        std::string up;

        for (std::size_t at = 0; at + 1 < source.size(); ++at) {
            up += (up.empty() ? "" : "/") + source[at];

            if (up.size() >= base.size()) left.insert(up);
        }
    }

    for (const std::string& one : folders) made.push_back(TidyStep{TidyStep::Deed::make, {}, joined(root, one)});

    for (const auto& [from, to] : known.inside)
        if (from != to) made.push_back(TidyStep{TidyStep::Deed::move, joined(root, from), joined(root, to)});

    std::vector<std::string> clearing;

    for (const std::string& one : left)
        if (!folders.contains(one)) clearing.push_back(one);

    std::sort(clearing.begin(), clearing.end(), [](const std::string& one, const std::string& other) { return names_of(one).size() > names_of(other).size(); });

    for (const std::string& one : clearing) made.push_back(TidyStep{TidyStep::Deed::clear, {}, joined(root, one)});

    return made;
}

}

// The steps that put the film `known` lying at `where` under `root` (a folder of it, `foldered`)
// where its layout wants it: a file goes into the folder of its target, made first; a folder is
// moved to the name of the target's folder and its film then renamed, except a series, whose
// episodes keep their names. Music goes file by file (`placed_inside`). Nothing for what is in
// place or has no target.
std::vector<TidyStep> planned(const tal::Path& root, const tal::Path& where, bool foldered, const Recognized& known) {
    if (!known.inside.empty()) return placed_inside(root, where, foldered, known);

    std::vector<TidyStep> made;
    const std::vector<std::string> target = names_of(known.target);

    if (target.empty() || known.now == known.target) return made;

    const tal::Path to = joined(root, known.target);

    if (!foldered) {
        tal::Path folder = root;

        for (std::size_t at = 0; at + 1 < target.size(); ++at) {
            folder = folder / target[at];
            made.push_back(TidyStep{TidyStep::Deed::make, {}, folder});
        }

        made.push_back(TidyStep{TidyStep::Deed::move, where, to});

        return made;
    }

    const tal::Path folder = root / target.front();

    if (!where.same(folder)) made.push_back(TidyStep{TidyStep::Deed::move, where, folder});

    if (known.episodes > 0) return made;

    std::vector<std::string> now = names_of(known.now);

    if (now.empty()) return made;

    now.front() = target.front();

    tal::Path film = root;

    for (const std::string& one : now) film = film / one;

    tal::Path inside = folder;

    for (std::size_t at = 1; at + 1 < target.size(); ++at) {
        inside = inside / target[at];
        made.push_back(TidyStep{TidyStep::Deed::make, {}, inside});
    }

    if (!film.same(to)) made.push_back(TidyStep{TidyStep::Deed::move, film, to});

    return made;
}

// The tidying of the library at `root` of `files`, which holds as `library` says, for the films and
// folders `items` recognized there: those to be moved are chosen, those to be decided and unknown
// wait for a title or for one of the candidates the sources gave (`pick`), those in place are only
// counted; the sources of `inquiry` can be asked again of what is not certain. Running carries out
// the steps of the chosen ones (`planned`) through a log in the library (`carried_out`), then tells
// `Tidied` with their traces, for the journal, and shows what was done; a step that fails stops it,
// and "Undo" takes back what was done.
TidyCard::TidyCard(tal::Port<tal::fs::Files> files, tal::Path root, Library library, std::vector<Item> items, std::shared_ptr<Inquiry> inquiry)
    : files_(std::move(files)), root_(std::move(root)), library_(library), items_(std::move(items)), inquiry_(std::move(inquiry)) {
    for (Item& one : items_) one.chosen = one.known.standing == Standing::moving;
}

// The entries `incoming` coming into the library at `root` of `files` (as `library` says), as
// `recognition` recognizes them in the background: the plan of their coming in. What is certain is
// chosen; once all is recognized, each is compared with what is there already (`clashed`). Running
// tells `ShelveAsked` with the steps of the chosen ones (`shelving_of`) for the queue.
TidyCard::TidyCard(tal::Port<tal::fs::Files> files, tal::Path root, Library library, Incoming incoming, std::shared_ptr<Recognition> recognition)
    : files_(std::move(files)), root_(std::move(root)), library_(library), inquiry_(recognition != nullptr ? recognition->inquiry() : nullptr), incoming_(std::move(incoming)),
      recognition_(std::move(recognition)) {
    if (recognition_ != nullptr) heard_ = recognition_->on<Recognizing>([this](Recognizing&) { arrived(); });

    arrived();
}

// "Tidying: Films", or "Coming in: Films".
std::string TidyCard::title() const {
    const std::string name = root_.name().empty() ? root_.text() : std::string{root_.name()};

    return incoming_ ? said::incoming::title(name) : said::tidy::title(name);
}

// Whether the entries coming in are still recognized or compared with what is there.
bool TidyCard::recognizing() const { return clashing_ > 0 || (recognition_ != nullptr && (recognition_->running() || recognition_->asking())); }

// The items as the recognition has them now: those changed by hand stay as they were; one newly
// recognized to be moved is chosen. Once all is recognized, those to be moved are compared with
// what is there (`clashed`), once.
void TidyCard::arrived() {
    if (recognition_ == nullptr || !incoming_ || stage_ != Stage::planning) return;

    std::vector<Item> made;

    for (const auto& [name, known] : recognition_->all()) {
        const auto was = std::find_if(items_.begin(), items_.end(), [&name](const Item& one) { return one.name == name; });

        if (was != items_.end() && touched_.contains(name)) {
            made.push_back(*was);

            continue;
        }

        Item one;

        one.name = name;
        one.where = recognition_->folder() / name;
        one.known = known;
        one.entry.where = one.where;

        for (const tal::fs::Entry& entry : incoming_->entries)
            if (entry.where.same(one.where)) one.entry = entry;

        one.foldered = folder_entry(one.entry);
        one.chosen = known.standing == Standing::moving;

        if (was != items_.end() && was->known == known) {
            one.clash = was->clash;
            one.chosen = was->chosen;
        }

        made.push_back(std::move(one));
    }

    items_ = std::move(made);

    if (!clashes_asked_ && !recognition_->running() && !recognition_->asking()) {
        std::vector<std::size_t> which;

        clashes_asked_ = true;

        for (std::size_t at = 0; at < items_.size(); ++at)
            if (items_[at].known.standing == Standing::moving) which.push_back(at);

        if (!which.empty()) {
            ++clashing_;
            works_.run(clashed(std::move(which)));
        }
    }

    restated();
}

// Compares the items `which` with what is there in the library (`clash_of`), one after another;
// one that clashes is chosen unless it is to be skipped. An item that changed meanwhile is left.
tal::Task<void> TidyCard::clashed(std::vector<std::size_t> which) {
    const int now = this_year(tal::Port<tal::Clock>{});
    const bool moving = incoming_ && incoming_->kind == Operation::Kind::move;

    for (const std::size_t at : which) {
        if (at >= items_.size()) continue;

        const Item before = items_[at];
        std::optional<Clash> found;

        try {
            found = co_await clash_of(files_, root_, before.entry, before.known, moving, now);
        } catch (const tal::Trouble&) {
        }

        if (at >= items_.size() || items_[at].name != before.name || !(items_[at].known == before.known)) continue;

        items_[at].clash = std::move(found);

        if (items_[at].clash) items_[at].chosen = items_[at].clash->settling != Settling::skip;

        restated();
    }

    --clashing_;
    restated();
}

// The item `item` changed by hand coming in: compared anew with what is there (`clashed`).
void TidyCard::reclashed(std::size_t item) {
    if (!incoming_ || item >= items_.size()) return;

    items_[item].clash.reset();

    std::vector<std::size_t> which{item};

    ++clashing_;
    works_.run(clashed(std::move(which)));
}

// How the item `item` that meets what is there is to be settled, chosen in its window: chosen
// unless it is skipped.
void TidyCard::settle(std::size_t item, Settling how) {
    if (stage_ != Stage::planning || item >= items_.size() || !items_[item].clash) return;

    items_[item].clash->settling = how;
    items_[item].chosen = how != Settling::skip;
    touched_.insert(items_[item].name);
    restated();
}

// "Plain copy": the entries coming in go as a plain copy or move would take them (`PlainAsked`).
void TidyCard::plain() {
    if (!incoming_ || stage_ != Stage::planning) return;

    PlainAsked asked{*this};

    told(asked);
}

// The steps that carry the chosen items into the library (`shelving_of`), told for the queue
// (`ShelveAsked`); the card says then that they wait there.
tal::Task<void> TidyCard::shelved() {
    std::vector<Arrival> arrivals;

    for (const Item& one : items_)
        if (one.chosen) arrivals.push_back(Arrival{one.entry, one.known, one.clash});

    Operation::Shelving made;
    bool went = true;

    try {
        made = co_await shelving_of(files_, root_, library_, incoming_->kind, std::move(arrivals), incoming_->rules, this_year(tal::Port<tal::Clock>{}));
    } catch (const tal::Trouble&) {
        went = false;
    }

    if (!went) {
        stage_ = Stage::planning;
        restated();

        co_return;
    }

    ShelveAsked asked{incoming_->kind, files_, std::move(made)};

    told(asked);
    stage_ = Stage::queued;
    restated();
}

// A view of the card for a pane.
std::shared_ptr<View> TidyCard::viewed() { return std::make_shared<TidyView>(std::static_pointer_cast<TidyCard>(shared_from_this())); }

// How many items are chosen to be tidied.
std::size_t TidyCard::chosen() const { return static_cast<std::size_t>(std::count_if(items_.begin(), items_.end(), [](const Item& one) { return one.chosen; })); }

// Space on the item `item`: one to be moved (coming in, also one unknown) is chosen or not; any
// other stays as it is.
void TidyCard::toggle(std::size_t item) {
    if (stage_ != Stage::planning || item >= items_.size()) return;

    const Standing standing = items_[item].known.standing;

    if (standing != Standing::moving && !(incoming_ && standing == Standing::unknown)) return;

    items_[item].chosen = !items_[item].chosen;
    touched_.insert(items_[item].name);

    Restated made;

    told(made);
}

// Enter on the item `item` to be decided or unknown: asks for the window that searches the sources
// for it (`SearchAsked`); on one coming in that meets what is there, how to settle it
// (`ClashAsked`).
void TidyCard::ask(std::size_t item) {
    if (stage_ != Stage::planning || item >= items_.size()) return;

    if (incoming_ && items_[item].clash) {
        ClashAsked asked{*this, item};

        told(asked);

        return;
    }

    const Standing standing = items_[item].known.standing;

    if (standing != Standing::deciding && standing != Standing::unknown) return;

    SearchAsked asked{items_[item].name};

    told(asked);
}

// The title and year `given` for the item named `item` ("Heat (1995)"; of an album "Artist -
// Album (Year)"): read as a name would be, it is to be moved there and chosen, marked as named by
// hand when typed so (`by_hand`); a title without a year leaves a film to be decided.
void TidyCard::name(const std::string& item, const std::string& given, bool by_hand) {
    const auto found = std::find_if(items_.begin(), items_.end(), [&item](const Item& one) { return one.name == item; });

    if (found == items_.end()) return;

    if (library_.holding == Holding::music) {
        const Recognized before = found->known;

        renamed_album(*found, given);

        if (!(found->known == before)) {
            found->manual = by_hand;
            restated();
        }

        return;
    }

    const std::string extension{found->foldered ? tal::Path{found->known.now}.extension() : found->where.extension()};
    const std::string ending = extension.empty() ? std::string{"mkv"} : extension;
    Named made = named(tal::Path{given + "." + ending}, this_year(tal::Port<tal::Clock>{}));

    if (made.title.empty() || !made.year) return;

    if (found->known.episodes > 0) {
        made.season = found->known.name.season;
        made.episode = found->known.name.episode;
        made.episode_title = found->known.name.episode_title;
    }

    std::string now = found->known.now.empty() ? under(root_, found->where) : found->known.now;

    found->known.name = made;
    found->known.now = now;
    found->known.target = placed(made, library_.server, ending);
    found->known.standing = found->known.now == found->known.target ? Standing::placed : Standing::moving;
    found->chosen = found->known.standing == Standing::moving;
    found->manual = by_hand;
    touched_.insert(found->name);
    reclashed(static_cast<std::size_t>(found - items_.begin()));

    Restated told_on;

    told(told_on);
}

// The album `item` named by hand as `given` ("Artist - Album (Year)", or "Album (Year)" by the
// artist it had; the year may be left out): every file of it goes under the folder of that album
// in place of the one it was to have, and it is to be moved and chosen, or in place. Nothing for
// the albums of an artist, or for a name without an album.
void TidyCard::renamed_album(Item& item, const std::string& given) {
    if (item.known.albums > 0 || item.known.inside.empty() || item.known.target.empty()) return;

    const Named made = named(tal::Path{given + ".flac"}, this_year(tal::Port<tal::Clock>{}));
    const std::size_t dash = made.title.find(" - ");
    const std::string was = item.known.target;
    std::string artist = was.substr(0, was.find('/'));
    std::string album = made.title;

    if (dash != std::string::npos) {
        artist = made.title.substr(0, dash);
        album = made.title.substr(dash + 3);
    }

    if (album.empty() || artist.empty()) return;

    const std::string target = album_folder(artist, album, made.year);
    bool still = item.known.now == target;

    for (auto& [from, to] : item.known.inside) {
        if (to.compare(0, was.size(), was) == 0 && (to.size() == was.size() || to[was.size()] == '/')) to = target + to.substr(was.size());

        still = still && from == to;
    }

    item.known.name.title = album;
    item.known.name.year = made.year;
    item.known.target = target;
    item.known.standing = still ? Standing::placed : Standing::moving;
    item.chosen = item.known.standing == Standing::moving;
    touched_.insert(item.name);

    Restated told_on;

    told(told_on);
}

// The candidate `candidate` of what the sources answered of the item `item`, picked by hand: the
// item named by it (`settled`), to be moved and chosen, or in place; nothing for a candidate there
// is not.
void TidyCard::pick(std::size_t item, std::size_t candidate) {
    if (stage_ != Stage::planning || item >= items_.size()) return;

    Item& one = items_[item];

    if (!one.known.consulted || candidate >= one.known.consulted->candidates.size()) return;

    identify(one.name, settled(one.known, chosen_of(*one.known.consulted, candidate), library_.server));
}

// The item named `item` as the sources name it once one of their candidates was chosen (`made`):
// to be moved there and chosen, or in place; nothing for one that the choice leaves unnamed.
void TidyCard::identify(const std::string& item, Recognized made) {
    const auto found = std::find_if(items_.begin(), items_.end(), [&item](const Item& one) { return one.name == item; });

    if (stage_ != Stage::planning || found == items_.end() || (made.standing != Standing::moving && made.standing != Standing::placed)) return;

    found->known = std::move(made);
    found->chosen = found->known.standing == Standing::moving;
    found->manual = false;
    touched_.insert(found->name);
    reclashed(static_cast<std::size_t>(found - items_.begin()));
    restated();
}

// The item after the one named `after` that is still to be decided or unrecognized, in the order
// of the card and from its start again; none when no other one is.
std::optional<std::string> TidyCard::next_open(const std::string& after) const {
    const auto from = std::find_if(items_.begin(), items_.end(), [&after](const Item& one) { return one.name == after; });
    const std::size_t start = from == items_.end() ? 0 : static_cast<std::size_t>(from - items_.begin()) + 1;

    for (std::size_t step = 0; step < items_.size(); ++step) {
        const Item& one = items_[(start + step) % items_.size()];
        const Standing standing = one.known.standing;

        if (one.name != after && (standing == Standing::deciding || standing == Standing::unknown)) return one.name;
    }

    return std::nullopt;
}

// "Ask the sources again": what is to be decided or not certain asked anew of every source, past
// the answers kept, in the background.
void TidyCard::ask_again() {
    if (!askable()) return;

    asking_ = true;
    restated();
    works_.run(asking_again());
}

// Asks the sources anew of each item to be decided or not certain, one after another, each settled
// by what they say (`settled`) unless it was decided by hand meanwhile; then keeps the answers in
// the library.
tal::Task<void> TidyCard::asking_again() {
    const std::shared_ptr<Inquiry> inquiry = inquiry_;

    for (std::size_t at = 0; at < items_.size(); ++at) {
        const Recognized before = items_[at].known;
        const bool unsure = before.standing == Standing::deciding || (before.standing == Standing::moving && before.consulted && before.consulted->judged.verdict != Verdict::certain);

        if (!unsure || before.name.title.empty()) continue;

        Consulted said;

        try {
            said = co_await inquiry->consulted(before.clues(), before.form(), before.known, true);
        } catch (const tal::Trouble&) {
            continue;
        }

        if (!(items_[at].known == before)) continue;

        items_[at].known = settled(before, std::move(said), library_.server);
        items_[at].chosen = items_[at].known.standing == Standing::moving;
        restated();
    }

    co_await inquiry->kept();
    asking_ = false;
    restated();
}

// Tells `Restated`.
void TidyCard::restated() {
    Restated made;

    told(made);
}

// Carries out the tidying of the chosen items; coming in, once all is recognized, puts their steps
// into the queue (`shelved`).
void TidyCard::run() {
    if (stage_ != Stage::planning || chosen() == 0) return;

    if (incoming_) {
        if (recognizing()) return;

        stage_ = Stage::running;
        restated();
        works_.run(shelved());

        return;
    }

    log_ = std::make_shared<TidyLog>();
    log_->when = std::chrono::system_clock::now();

    for (const Item& one : items_)
        if (one.chosen)
            for (TidyStep& step : planned(root_, one.where, one.foldered, one.known)) log_->steps.push_back(std::move(step));

    stage_ = Stage::running;

    Restated made;

    told(made);
    works_.run(running());
}

// Takes back what a tidying that stopped did.
void TidyCard::undo() {
    if (stage_ != Stage::broken || log_ == nullptr) return;

    stage_ = Stage::running;

    Restated made;

    told(made);
    works_.run(undoing());
}

// Runs the steps of the log; done, tells `Tidied`; stopped, says so.
tal::Task<void> TidyCard::running() {
    std::vector<Operation::Trace> traces;
    bool went = true;

    try {
        traces = co_await carried_out(files_, root_, log_);
    } catch (const tal::Trouble&) {
        went = false;
    }

    stage_ = went ? Stage::done : Stage::broken;

    if (went) {
        Tidied tidied{std::move(traces)};

        told(tidied);
    }

    Restated made;

    told(made);
}

// Takes back the steps done; then the card plans anew from nothing chosen.
tal::Task<void> TidyCard::undoing() {
    co_await taken_back(files_, root_, log_);

    stage_ = Stage::planning;
    log_.reset();

    for (Item& one : items_) one.chosen = false;

    Restated made;

    told(made);
}

// The lines of the item `at` of `card` to be decided (`line`): its name, why it is not settled (an
// album: its tracks disagree, or two would come to one name), then each candidate of the sources,
// the most certain first, with its digit, its number and share, and what speaks for it; `thumbnail`
// is that of the candidate of each line.
template <typename L>
void decided_lines(const TidyCard& card, std::size_t at, const L& line, std::string& thumbnail) {
    const Recognized& known = card.items()[at].known;
    const std::vector<std::size_t> offered = known.consulted ? ranked(*known.consulted) : std::vector<std::size_t>{};

    thumbnail = offered.empty() ? std::string{} : known.consulted->candidates[offered.front()].thumbnail;
    line("[ ] " + card.items()[at].name, {}, at);
    line("    " + (known.inside.empty() ? undecided_said(known.consulted) : said::tidy::album_undecided()), "hint", at);

    for (std::size_t place = 0; place < offered.size(); ++place) {
        const std::size_t which = offered[place];
        const Candidate& candidate = known.consulted->candidates[which];
        const Judged& judged = known.consulted->judged;
        const double share = which < judged.certainties.size() ? judged.certainties[which] : 0.0;

        thumbnail = candidate.thumbnail;
        line("    " + said::tidy::candidate(std::to_string(place + 1), titled(candidate), source_named(candidate.source) + " " + candidate.id, percent(share)), {}, at);

        if (which < judged.weighings.size())
            if (const std::string why = evidence_said(known.clues(), candidate, judged.weighings[which]); !why.empty()) line("       " + why, "hint", at);
    }
}

// The lines of the card, given whole: a group or an item, its note under it.
class TidyView::Lines : public tal::Model {
public:
    [[nodiscard]] std::size_t rows() const override { return rows_.size(); }

    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override { return column == 0 ? rows_.at(row) : tal::Entry{}; }

    // Holds `made` in place of the lines there were.
    void set(std::vector<tal::Entry> made) {
        rows_ = std::move(made);
        told(tal::Changes{tal::Changes::Kind::reset});
    }

private:
    std::vector<tal::Entry> rows_;
};

// The view of the card, in the class "tidy": the items in groups (to be decided, ready, unknown,
// with the count of those in place), each "[x]" when chosen and a note under it of what it is and
// what Enter does; while it runs, how far it is; done, what was done and what is left, and that
// the journal takes it all back at once; stopped, why, with "Undo". Space chooses, Enter asks for a
// title (`TidyCard::ask`), "Carry out" runs. A button taken out as the card changes is kept until
// the view is laid out again, since it may be telling the press that changed it.
TidyView::TidyView(std::shared_ptr<TidyCard> card) : View(card), lines_(std::make_shared<Lines>()) {
    add_class("tidy");

    tal::Column& column = children().add<tal::Column>();

    tal::Row& sides = column.children().add<tal::Row>(1);

    sides.share(tal::Share{1, 0});
    table_ = &sides.children().add<tal::Table>(lines_, std::vector<tal::Heading>{{std::string{}, tal::Share{1, 30}, tal::Edge::start}});
    table_->heading = false;
    table_->share(tal::Share{1, 0});
    picture_ = &sides.children().add<PosterPicture>();
    hint_ = &column.children().add<tal::Label>();
    hint_->add_class("hint");
    hint_->wrap = true;
    answers_ = &column.children().add<tal::Row>(2);
    run_ = std::make_shared<tal::Action>(said::tidy::run("0"));
    undo_ = std::make_shared<tal::Action>(said::tidy::undo());
    again_ = std::make_shared<tal::Action>(said::tidy::ask_again());
    plain_ = std::make_shared<tal::Action>(said::incoming::plain());

    hooks_.add(run_->on<tal::Run>([this](tal::Run&) { tidy().run(); }));
    hooks_.add(undo_->on<tal::Run>([this](tal::Run&) { tidy().undo(); }));
    hooks_.add(again_->on<tal::Run>([this](tal::Run&) { tidy().ask_again(); }));
    hooks_.add(plain_->on<tal::Run>([this](tal::Run&) { tidy().plain(); }));
    hooks_.add(card->on<Restated>([this](Restated&) { shown(); }));
    hooks_.add(on<tal::Arranged>([this](tal::Arranged&) { retired_.clear(); }));
    hooks_.add(table_->on<tal::Picked>([this](tal::Picked& what) {
        what.take();

        if (what.row < items_of_.size() && items_of_[what.row]) tidy().ask(*items_of_[what.row]);
    }));
    hooks_.add(table_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(table_->current)) pictured();
    }));
    hooks_.add(table_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        const std::size_t row = *table_->current;
        const bool held = row < items_of_.size() && items_of_[row].has_value();
        const std::size_t item = held ? items_of_[row].value_or(0) : 0;
        const char32_t letter = what.key.letter();

        if (letter >= U'1' && letter <= U'9' && what.key.mods() == tal::Mods{}) {
            what.take();

            const TidyCard::Item* one = held ? &tidy().items()[item] : nullptr;

            if (one == nullptr || !one->known.consulted) return;

            const std::vector<std::size_t> offered = ranked(*one->known.consulted);
            const std::size_t digit = static_cast<std::size_t>(letter - U'1');

            if (digit < offered.size()) tidy().pick(item, offered[digit]);

            return;
        }

        if (tidy().incoming() && (letter == U'k' || letter == U'K') && !what.key.mods().ctrl && !what.key.mods().alt) {
            what.take();
            tidy().plain();

            return;
        }

        if (what.key != *tal::Key::from_string("Space")) return;

        what.take();

        if (held) tidy().toggle(item);
    }));
    shown();
}

// The focus goes to the lines.
void TidyView::focus_in() { table_->focus(); }

// The card shown.
TidyCard& TidyView::tidy() const { return static_cast<TidyCard&>(card()); }

// Shows the lines, the hint and the answers as the card stands.
void TidyView::shown() {
    if (tidy().incoming()) {
        shown_incoming();

        return;
    }

    const TidyCard& card = tidy();
    std::vector<tal::Entry> made;
    std::vector<std::optional<std::size_t>> items;
    std::vector<std::string> thumbnails;
    std::string thumbnail;
    const auto line = [&made, &items, &thumbnails, &thumbnail](std::string text, std::string part = {}, std::optional<std::size_t> item = std::nullopt) {
        made.push_back(tal::Entry{std::move(text), std::move(part), {}, tal::Elide::end, false});
        items.push_back(item);
        thumbnails.push_back(item ? thumbnail : std::string{});
    };
    const auto group = [&card](Standing one) {
        std::vector<std::size_t> made_of;

        for (std::size_t at = 0; at < card.items().size(); ++at)
            if (card.items()[at].known.standing == one) made_of.push_back(at);

        return made_of;
    };

    while (!answers_->children().empty()) retired_.push_back(answers_->children().remove(*answers_->children().begin()));

    if (card.stage() == TidyCard::Stage::done || card.stage() == TidyCard::Stage::broken || card.stage() == TidyCard::Stage::running) {
        const TidyLog& log = *card.log();
        const std::string count = std::to_string(log.done());
        const std::string all = std::to_string(log.steps.size());

        if (card.stage() == TidyCard::Stage::running) line(said::tidy::running(count, all), "group");
        else if (card.stage() == TidyCard::Stage::broken) line(said::tidy::broken(count, all, log.trouble), "group");
        else line(said::tidy::done(count, all, tal::text::date(log.when, tal::text::Style::time)), "group");

        for (const TidyCard::Item& one : card.items())
            if (one.chosen) {
                line(std::string{card.stage() == TidyCard::Stage::done ? "✔ " : "  "} + titled(one.known.name), {});
                line("    " + one.name, "hint");
            }

        bool left = false;

        for (const TidyCard::Item& one : card.items())
            if (!one.chosen && one.known.standing != Standing::placed) {
                if (!left) line(said::tidy::left(), "group");

                left = true;
                line(std::string{standing_sign(one.known.standing)} + " " + one.name, {});
            }

        if (card.stage() == TidyCard::Stage::done) hint_->text = said::tidy::undo_hint();
        else hint_->text = std::string{};

        if (card.stage() == TidyCard::Stage::broken) (void)answers_->children().add<tal::Button>(undo_);
    } else {
        const std::vector<std::size_t> deciding = group(Standing::deciding);
        const std::vector<std::size_t> moving = group(Standing::moving);
        const std::vector<std::size_t> unknown = group(Standing::unknown);
        const std::vector<std::size_t> placed_ones = group(Standing::placed);

        if (!deciding.empty()) line(said::tidy::deciding(std::to_string(deciding.size())), "group");

        for (const std::size_t at : deciding) decided_lines(card, at, line, thumbnail);

        if (!moving.empty()) line(said::tidy::ready(std::to_string(moving.size())), "group");

        for (const std::size_t at : moving) {
            const TidyCard::Item& one = card.items()[at];
            const Candidate* best = one.known.consulted ? one.known.consulted->best() : nullptr;

            thumbnail = best != nullptr ? best->thumbnail : std::string{};
            line(std::string{one.chosen ? "[x] " : "[ ] "} + (one.manual ? "✎ " : "") + said::tidy::going(one.name, titled(one.known.name)), {}, at);
            line("    " + ready_said(one.known), "hint", at);
        }

        if (!unknown.empty()) line(said::tidy::unknown(std::to_string(unknown.size())), "group");

        thumbnail.clear();

        for (const std::size_t at : unknown) {
            line("    " + card.items()[at].name, {}, at);
            line("    " + said::tidy::says_nothing(), "hint", at);
        }

        line(said::tidy::placed(std::to_string(placed_ones.size())), "group");
        hint_->text = card.asking() ? said::tidy::asking() : card.askable() ? said::tidy::hint_sources() : said::tidy::hint();
        run_->text(said::tidy::run(std::to_string(card.chosen())));
        (void)answers_->children().add<tal::Button>(run_);

        if (card.askable()) (void)answers_->children().add<tal::Button>(again_);
    }

    items_of_ = std::move(items);
    thumbnails_of_ = std::move(thumbnails);
    lines_->set(std::move(made));
    pictured();
}

// The lines of entries coming into the library: the heading with how many, how far the
// recognition is, then those that meet what is there (with how they settle), those coming in, those
// to be decided (with the candidates of the sources) and those not recognized; once queued, that
// they wait in the queue. The hint says where they come from and whether they move.
void TidyView::shown_incoming() {
    const TidyCard& card = tidy();
    const TidyCard::Incoming& incoming = *card.incoming();
    std::vector<tal::Entry> made;
    std::vector<std::optional<std::size_t>> items;
    std::vector<std::string> thumbnails;
    std::string thumbnail;
    const auto line = [&made, &items, &thumbnails, &thumbnail](std::string text, std::string part = {}, std::optional<std::size_t> item = std::nullopt) {
        made.push_back(tal::Entry{std::move(text), std::move(part), {}, tal::Elide::end, false});
        items.push_back(item);
        thumbnails.push_back(item ? thumbnail : std::string{});
    };
    const std::string library = card.root().name().empty() ? card.root().text() : std::string{card.root().name()};

    while (!answers_->children().empty()) retired_.push_back(answers_->children().remove(*answers_->children().begin()));

    if (card.stage() == TidyCard::Stage::queued || card.stage() == TidyCard::Stage::running) {
        line(said::incoming::queued(std::to_string(card.chosen()), library), "group");

        for (const TidyCard::Item& one : card.items())
            if (one.chosen) line("  " + one.name, {});

        hint_->text = said::incoming::queued_hint();
        items_of_ = std::move(items);
        thumbnails_of_ = std::move(thumbnails);
        lines_->set(std::move(made));
        pictured();

        return;
    }

    std::vector<std::size_t> clashes;
    std::vector<std::size_t> coming;
    std::vector<std::size_t> deciding;
    std::vector<std::size_t> unknown;

    for (std::size_t at = 0; at < card.items().size(); ++at) {
        const TidyCard::Item& one = card.items()[at];

        if (one.clash) clashes.push_back(at);
        else if (one.known.standing == Standing::moving || one.known.standing == Standing::placed) coming.push_back(at);
        else if (one.known.standing == Standing::deciding) deciding.push_back(at);
        else if (one.known.standing == Standing::unknown) unknown.push_back(at);
    }

    line(said::incoming::heading(library, std::to_string(card.items().size())), "group");

    if (card.recognizing()) line("  " + said::incoming::recognizing(), "hint");

    if (!clashes.empty()) line(said::incoming::clashes(std::to_string(clashes.size())), "group");

    for (const std::size_t at : clashes) {
        const TidyCard::Item& one = card.items()[at];
        const Candidate* best = one.known.consulted ? one.known.consulted->best() : nullptr;

        thumbnail = best != nullptr ? best->thumbnail : std::string{};
        line(std::string{one.chosen ? "[x] " : "[ ] "} + said::tidy::going(one.name, titled(one.known.name)), {}, at);
        line("    " + clash_said(*one.clash), "hint", at);
    }

    if (!coming.empty()) line(said::incoming::coming(std::to_string(coming.size())), "group");

    for (const std::size_t at : coming) {
        const TidyCard::Item& one = card.items()[at];
        const Candidate* best = one.known.consulted ? one.known.consulted->best() : nullptr;

        thumbnail = best != nullptr ? best->thumbnail : std::string{};
        line(std::string{one.chosen ? "[x] " : "[ ] "} + said::tidy::going(one.name, titled(one.known.name)), {}, at);
        line("    " + ready_said(one.known), "hint", at);
    }

    if (!deciding.empty()) line(said::tidy::deciding(std::to_string(deciding.size())), "group");

    for (const std::size_t at : deciding) decided_lines(card, at, line, thumbnail);

    thumbnail.clear();

    if (!unknown.empty()) line(said::incoming::unknown(std::to_string(unknown.size())), "group");

    for (const std::size_t at : unknown) {
        const TidyCard::Item& one = card.items()[at];

        line(std::string{one.chosen ? "[x] " : "[ ] "} + one.name, {}, at);
        line("    " + said::incoming::unknown_hint(), "hint", at);
    }

    const std::string from = incoming.from.text();

    hint_->text = (incoming.kind == Operation::Kind::move ? said::incoming::from_moving(from) : said::incoming::from_copying(from)) + " · " + said::incoming::hint();
    run_->text(said::incoming::run(std::to_string(card.chosen())));
    (void)answers_->children().add<tal::Button>(run_);
    (void)answers_->children().add<tal::Button>(plain_);
    items_of_ = std::move(items);
    thumbnails_of_ = std::move(thumbnails);
    lines_->set(std::move(made));
    pictured();
}

// Beside the lines, the thumbnail at the source of the candidate of the line under the cursor (of
// an item, its best candidate): fetched here only, once, as the cursor comes to it
// (`thumbnail_fetched`); nothing for a line without one.
void TidyView::pictured() {
    const std::size_t row = *table_->current;
    const std::string address = row < thumbnails_of_.size() ? thumbnails_of_[row] : std::string{};

    if (address == showing_) return;

    showing_ = address;

    const auto held = thumbnails_.find(address);

    if (address.empty() || held == thumbnails_.end() || held->second.empty()) picture_->clear();
    else picture_->hold(held->second);

    if (!address.empty() && held == thumbnails_.end()) {
        thumbnails_.emplace(address, tal::Bytes{});
        fetches_.run(thumbnail_fetched(address));
    }
}

// The thumbnail at `address` fetched and kept; shown when its line is still under the cursor. One
// that fails stays blank.
tal::Task<void> TidyView::thumbnail_fetched(std::string address) {
    tal::Bytes picture;

    try {
        picture = co_await picture_from(tal::Port<Web>{}, address);
    } catch (const tal::Trouble&) {
        co_return;
    }

    thumbnails_[address] = picture;

    if (address == showing_) picture_->hold(std::move(picture));
}

// The window asking the title and year of `name` (in the class "titling"), a field holding `typed`
// and a note of what it wants; Enter or "OK" tells `TitleGiven` with the text, which may be
// refused (`refused`), the window staying open. Opened over the search (`returning`), it goes
// back to it in place of cancelling.
TitleForm::TitleForm(std::string name, std::string typed, bool returning) : Form(said::tidy::ask(name)), name_(std::move(name)) {
    add_class("titling");

    field_ = &body().children().add<tal::Row>().children().add<tal::Field>();
    field_->share(tal::Share{1, 40});
    field_->text = std::move(typed);
    note_ = &body().children().add<tal::Label>(said::tidy::example());
    note_->add_class("hint");
    go_ = std::make_shared<tal::Action>(said::tidy::set(), std::nullopt, tal::Key{tal::Code::enter});
    cancel_ = std::make_shared<tal::Action>(returning ? said::tidy::back() : said::forms::cancel());
    answer(go_);
    answer(cancel_);

    heard_.add(go_->on<tal::Run>([this](tal::Run&) {
        if (field_->text->empty()) return;

        TitleGiven given{*field_->text};

        notified(given);
    }));
    heard_.add(cancel_->on<tal::Run>([this](tal::Run&) { close(); }));
}

// Says why the text was refused; the window stays open.
void TitleForm::refused(std::string why) { note_->text = std::move(why); }

// The focus goes to the field once the window is shown.
void TitleForm::focused() { standing_ = standing(*this, *field_); }

// How the comparison of a clash says the factors `merits`: "resolution, Polish subtitles".
std::string merits_said(const std::vector<Merit>& merits) {
    std::string made;

    for (const Merit one : merits) {
        std::string word;

        switch (one) {
            case Merit::resolution: word = said::incoming::resolution(); break;
            case Merit::hdr: word = said::incoming::hdr(); break;
            case Merit::depth: word = said::incoming::depth(); break;
            case Merit::codec: word = said::incoming::codec(); break;
            case Merit::bitrate: word = said::incoming::bitrate(); break;
            case Merit::polish_sound: word = said::incoming::polish_sound(); break;
            case Merit::polish_subtitles: word = said::incoming::polish_subtitles(); break;
            case Merit::sounds: word = said::incoming::sounds(); break;
        }

        made += (made.empty() ? "" : ", ") + word;
    }

    return made;
}

// What the comparison of `clash` found, in words: the same bytes, another version, what the one
// coming has better and worse, or that they are even.
std::string compared_said(const Clash& clash) {
    const Comparison& one = clash.comparison;

    if (one.same) return said::incoming::same();

    std::string made;

    if (one.version) made = said::incoming::version();

    if (!one.better.empty()) made += (made.empty() ? "" : " · ") + said::incoming::better(merits_said(one.better));

    if (!one.worse.empty()) made += (made.empty() ? "" : " · ") + said::incoming::worse(merits_said(one.worse));

    return made.empty() ? said::incoming::even() : made;
}

// How `how` settles a clash, in words, for a film or a `series`.
std::string settling_said(Settling how, bool series) {
    switch (how) {
        case Settling::replace: return series ? said::incoming::settle_replace_series() : said::incoming::settle_replace();
        case Settling::both: return series ? said::incoming::settle_add() : said::incoming::settle_both();
        case Settling::discard: return said::incoming::settle_discard();
        case Settling::skip: return said::incoming::settle_skip();
    }

    return {};
}

// The note of an item coming in that meets what is there: what is there and how it compares, how
// it settles, and that Enter settles it otherwise.
std::string clash_said(const Clash& clash) {
    if (clash.series)
        return said::incoming::clash_series(std::to_string(clash.episodes_there), std::to_string(clash.episodes_coming), std::to_string(clash.episodes_both), settling_said(clash.settling, true));

    return said::incoming::clash_film(std::string{clash.present.name()}, compared_said(clash), settling_said(clash.settling, false));
}

// What a release is in short: its size, the tier of its picture and its length, those known.
std::string release_said(const Release& one) {
    std::string made = tal::text::size(one.size);

    if (one.wide > 0 && one.high > 0) made += " · " + std::to_string(one.wide) + "×" + std::to_string(one.high);

    if (one.length) made += " · " + clock_of(*one.length);

    return made;
}

// The window of an item `name` coming into the library that meets what is there (`clash`), in the
// class "clash": for a film the two side by side (the one coming and the one there: their names,
// folders, sizes, pictures, lengths and days), what the comparison found and what each answer
// does; for a series, the episodes there, coming and in both. The answers: Replace, Keep both,
// To the trash (only for a move of a film), Skip, the one proposed first and on Enter; each tells
// `ClashSettled`.
ClashForm::ClashForm(std::string name, const Clash& clash, bool moving) : Form(clash.series ? said::incoming::clash_series_title() : said::incoming::clash_title()) {
    add_class("clash");

    if (clash.series) {
        tal::Label& counts = body().children().add<tal::Label>(said::incoming::series_counts(std::to_string(clash.episodes_there), std::to_string(clash.episodes_coming), std::to_string(clash.episodes_both)));

        counts.wrap = true;
        offered_ = {Settling::both, Settling::replace, Settling::skip};
    } else {
        tal::Row& sides = body().children().add<tal::Row>(4);
        tal::Column& coming = sides.children().add<tal::Column>();
        tal::Column& there = sides.children().add<tal::Column>();
        const auto column = [](tal::Column& into, std::string heading, const Release& one, std::string shown_name, std::string when) {
            into.share(tal::Share{1, 30});
            into.children().add<tal::Label>(std::move(heading)).add_class("hint");
            into.children().add<tal::Label>(std::move(shown_name)).elide = tal::Elide::middle;
            into.children().add<tal::Label>(one.where.parent().text()).elide = tal::Elide::middle;
            into.children().add<tal::Label>(release_said(one));
            into.children().add<tal::Label>(std::move(when));
        };

        column(coming, said::incoming::coming_column(), clash.coming, std::move(name), said::incoming::changed(tal::text::date(clash.coming.modified, tal::text::Style::date)));
        column(there, said::incoming::there_column(), clash.there, std::string{clash.present.name()}, said::incoming::changed(tal::text::date(clash.there.modified, tal::text::Style::date)));

        tal::Label& found = body().children().add<tal::Label>(compared_said(clash));

        found.wrap = true;
        offered_ = {Settling::replace, Settling::both};

        if (moving) offered_.push_back(Settling::discard);

        offered_.push_back(Settling::skip);
        body().children().add<tal::Label>(said::incoming::note_replace()).add_class("hint");
        body().children().add<tal::Label>(said::incoming::note_both()).add_class("hint");
    }

    const auto proposed = std::find(offered_.begin(), offered_.end(), clash.settling);

    if (proposed != offered_.end()) std::rotate(offered_.begin(), proposed, proposed + 1);

    for (const Settling one : offered_) {
        std::string text;

        switch (one) {
            case Settling::replace: text = clash.series ? said::incoming::answer_replace_series() : said::incoming::answer_replace(); break;
            case Settling::both: text = clash.series ? said::incoming::answer_add() : said::incoming::answer_both(); break;
            case Settling::discard: text = said::incoming::answer_discard(); break;
            case Settling::skip: text = said::incoming::answer_skip(); break;
        }

        auto made = std::make_shared<tal::Action>(std::move(text), std::nullopt, answers_.empty() ? std::optional<tal::Key>{tal::Key{tal::Code::enter}} : std::nullopt);

        heard_.add(made->on<tal::Run>([this, one](tal::Run&) {
            ClashSettled settled_as{one};

            notified(settled_as);
        }));
        answer(made);
        answers_.push_back(std::move(made));
    }

    cancel_ = std::make_shared<tal::Action>(said::forms::cancel());
    answer(cancel_);
    heard_.add(cancel_->on<tal::Run>([this](tal::Run&) { close(); }));
}

}
