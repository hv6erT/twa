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

    for (std::size_t at = 0; at < many; ++at) {
        Item& one = items_[at];

        if (one.kept != Kept::none || !recognizable_in(one.entry, library_.holding)) continue;

        one.found = *recognition_->of(one.name);

        if (!one.found.comics) continue;

        for (const ShelvedVolume& volume : one.found.comics->all) {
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
            Item& whole = items_[first];

            comics = std::move(*whole.found.comics);
            comics.all.clear();

            for (Coming& one : parcel) comics.all.push_back(std::move(one.volume));

            whole.found = comics_shelved(whole.found.now, folder_like(whole.entry), std::move(comics));

            continue;
        }

        const std::string home = parcel.front().volume.to.substr(0, parcel.front().volume.to.find('/'));
        Item made;

        for (Coming& one : parcel) comics.all.push_back(std::move(one.volume));

        const bool settled = !comics.all.front().guessed && !comics.all.front().broken;
        const std::string from = comics.all.front().from;

        made.entry = items_[first].entry;

        for (const std::size_t origin : origins) {
            Item& held = items_[origin];

            held.container = true;

            if (folder_like(held.entry)) made.leaving.push_back(held.entry.where);

            if (!settled || !held.found.comics) continue;

            // What lies beside them goes once, with the first of them that goes into its folder.
            std::vector<std::pair<std::string, std::string>>& rest = held.found.comics->rest;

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
        made.found = comics_shelved(several ? items_[first].found.now : from, several, std::move(comics));
        parted.push_back(std::move(made));
    }

    for (Item& one : parted) items_.push_back(std::move(one));

    for (std::size_t at = 0; at < items_.size(); ++at) {
        Item& one = items_[at];

        if (one.container || one.kept != Kept::none || one.found.standing == Standing::waiting) continue;

        one.known = one.found;
        one.examined = true;
        one.undecided = one.found.standing == Standing::deciding || one.found.standing == Standing::unknown;
        one.chosen = one.found.standing == Standing::moving;
        examine(at);
    }

    --inquiring_;
    tell_changed();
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
