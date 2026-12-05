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

// The item at `where` under `root` (a folder when `foldered`) of `library`, recognized as `known`,
// named by hand `given` ("Heat (1995)"; of an album "Artist - Album (Year)", or "Album (Year)" by
// the artist it had, the year may be left out): to be moved where that name lays it out, or in
// place there already. A film keeps the season and the episode it had. None for a title without a
// year of a film, and for an album without one, the albums of an artist, or what has no target.
std::optional<Recognized> retitled(const tal::Path& root, const Library& library, const tal::Path& where, bool foldered, Recognized known, const std::string& given, int now) {
    if (library.holding == Holding::music) {
        if (known.albums > 0 || known.inside.empty() || known.target.empty()) return std::nullopt;

        const Named made = named(tal::Path{given + ".flac"}, now);
        const std::size_t dash = made.title.find(" - ");
        const std::string was = known.target;
        std::string artist = was.substr(0, was.find('/'));
        std::string album = made.title;

        if (dash != std::string::npos) {
            artist = made.title.substr(0, dash);
            album = made.title.substr(dash + 3);
        }

        if (album.empty() || artist.empty()) return std::nullopt;

        const std::string target = album_folder(artist, album, made.year);
        bool still = known.now == target;

        for (auto& [from, to] : known.inside) {
            if (to.compare(0, was.size(), was) == 0 && (to.size() == was.size() || to[was.size()] == '/')) to = target + to.substr(was.size());

            still = still && from == to;
        }

        known.name.title = album;
        known.name.year = made.year;
        known.target = target;
        known.standing = still ? Standing::placed : Standing::moving;

        return known;
    }

    const std::string extension{foldered ? tal::Path{known.now}.extension() : where.extension()};
    const std::string ending = extension.empty() ? std::string{"mkv"} : extension;
    Named made = named(tal::Path{given + "." + ending}, now);

    if (made.title.empty() || !made.year) return std::nullopt;

    if (known.episodes > 0) {
        made.season = known.name.season;
        made.episode = known.name.episode;
        made.episode_title = known.name.episode_title;
    }

    if (known.now.empty()) known.now = under(root, where);

    known.name = made;
    known.target = placed(made, library.server, ending);
    known.standing = known.now == known.target ? Standing::placed : Standing::moving;

    return known;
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

}
