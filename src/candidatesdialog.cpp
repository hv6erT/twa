#include "twa/candidatesdialog.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <exception>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/image.hpp"
#include "talcite/promise.hpp"
#include "talcite/row.hpp"
#include "talcite/span.hpp"
#include "talcite/table.hpp"
#include "twa/lang.hpp"
#include "twa/source.hpp"

#include "dialogs.hpp"
#include "pictures.hpp"
#include "promises.hpp"

// The candidates window, shared by the plan window and the card. At the top the candidates with
// their scores, as many rows as there are candidates, up to ten; below them the details of the candidate under the cursor: direction, running time,
// the sources with their addresses and the start of the outline; below those the fields of a manual
// search (title and year, when there are sources). Details are fetched lazily, only when the cursor
// stops on a candidate, and kept until the window closes, so the cursor coming back does not ask
// the source a second time. The window only chooses: `answer()` hands back the chosen candidate
// with the list it was chosen from (a new list after a manual search), or "None of them"; nothing
// means Cancel.
//
// Poster on request: the Poster button fetches the poster of the candidate under the cursor, checks
// it the same way as a poster for the library (`proven`) and puts a thumbnail beside the details.
// Nothing goes to disk; the window keeps the posters until it closes, so the cursor coming back
// shows them at once. Without an image decoder or without sources there is no such button.
//
// Widened on request (the plan window asks for it): the sources are asked in turn while planning,
// and the asking stops once the candidates decide, so an item may know the candidates of the first
// source alone. On opening, the window asks every source that knows the kind at once, the way a
// manual search does, and joins the answers with the list it was given; a candidate the list
// already has stays with its score, and the same work from another source merges into it. A
// manual search started meanwhile takes the place of the widening.
namespace twa::ui {

namespace {

constexpr int lettering = 40;
constexpr int yearly = 6;

// The details under the list: enough rows for the direction with the running time and two or three
// lines of the outline.
constexpr int described = 4;

// The room for a poster thumbnail: the image takes as much of it as its shape allows. With a poster
// the details grow to its height.
constexpr talcite::ui::Size thumbnail{16, 10};

// A score from 0 to 1 as a rounded percentage.
std::string percent(double score) { return std::to_string(std::lround(score * 100.0)) + "%"; }

// The candidate's original title, or an empty string when it is the same as the shown title.
std::string original_of(const shelf::Candidate& one) {
    const std::string* original = one.card.description.get<std::string>(shelf::Trait::original);

    return original != nullptr && *original != one.card.identity.title ? *original : std::string{};
}

// The candidate's first year, or an empty string.
std::string year_of(const shelf::Candidate& one) {
    return one.card.identity.years.from ? std::to_string(*one.card.identity.years.from) : std::string{};
}

// The candidate's key in the cache of details, the same shape as in the matching cache.
std::string keyed(const shelf::Candidate& one) { return one.source + ":" + one.id; }

// The details as one text: direction and running time on the first line, the sources with their
// addresses below it, and the outline (or the plot) below those. The sources come before the
// outline, because the outline can be longer than the room under the list.
std::string told(const shelf::Candidate& one, const shelf::Search& search, const Lang& said) {
    const shelf::Card& card = one.card;

    std::string head;

    if (const auto* directors = card.description.get<std::vector<std::string>>(shelf::Trait::director);
        directors != nullptr && !directors->empty()) {
        std::string names;

        for (const std::string& one : *directors) names += (names.empty() ? "" : ", ") + one;

        head = filled(said.get("candidates", "directed"), {names});
    }

    if (const auto* runtime = card.description.get<std::chrono::minutes>(shelf::Trait::runtime)) {
        if (!head.empty()) head += "  ·  ";

        head += filled(said.get("candidates", "minutes"), {std::to_string(runtime->count())});
    }

    std::string story;

    if (const auto* outline = card.description.get<std::string>(shelf::Trait::outline); outline != nullptr && !outline->empty())
        story = *outline;
    else if (const auto* plot = card.description.get<std::string>(shelf::Trait::plot))
        story = *plot;

    std::string made = head;

    for (const std::string& line : {credited(shelf::origins(search, one), said), story}) {
        if (line.empty()) continue;

        if (!made.empty()) made += "\n";

        made += line;
    }

    return made;
}

// Adds a button with the text and the hot key of the candidates.KEY entry of the language file.
std::shared_ptr<talcite::ui::Button> buttoned_as(talcite::ui::Form& form, const Lang& said, const char* key) {
    const std::shared_ptr<talcite::ui::Button> made = form.buttons().add(said.get("candidates", key, "text"));

    std::size_t at = 0;

    const std::string& letter = said.get("candidates", key, "key");

    if (!letter.empty()) made->keys().add(talcite::ui::Key{talcite::utf8::decode(letter, at)});

    return made;
}

}

struct CandidatesDialog::Held {
    shelf::Search search;
    std::vector<shelf::Ranked> candidates;

    std::shared_ptr<talcite::ui::Field> title;
    std::shared_ptr<talcite::ui::Field> year;
    std::shared_ptr<talcite::ui::Table> table;
    std::shared_ptr<talcite::ui::Span> detail;
    std::shared_ptr<talcite::ui::Span> status;
    std::shared_ptr<talcite::ui::Button> pick;

    talcite::Seam<talcite::ImageProvider> images;
    std::shared_ptr<talcite::ui::Image> poster;
    std::map<std::string, talcite::Figure> posters;
    std::optional<std::string> posting;
    std::optional<talcite::Promise<void>> picturing;

    std::map<std::string, shelf::Candidate> details;
    std::optional<std::string> fetching;
    std::optional<talcite::Promise<void>> detailing;
    std::optional<talcite::Promise<void>> seeking;

    std::optional<Answer> answer;

    // The keys of the candidates as listed, to keep the cursor on its candidate across a refill.
    std::vector<std::string> shown;

    // Joins the answers of every source with the list: a candidate already listed (by its key or
    // one absorbed into it) is not added twice, but what came merged with it from other sources
    // joins it (`also`, and the card completed); the rest merges by work in the order of the
    // sources (`merged`), and each work keeps the best score among the entries it is made of. The
    // list is ordered by score again, equal scores in the order they came.
    void joined(std::vector<shelf::Ranked> found) {
        std::vector<shelf::Ranked> all = candidates;

        for (shelf::Ranked& one : found) {
            const std::string key = keyed(one.candidate);

            const auto there = std::find_if(all.begin(), all.end(), [&key](const shelf::Ranked& each) {
                return keyed(each.candidate) == key ||
                       std::find(each.candidate.also.begin(), each.candidate.also.end(), key) != each.candidate.also.end();
            });

            if (there == all.end()) {
                all.push_back(std::move(one));

                continue;
            }

            for (const std::string& absorbed : one.candidate.also)
                if (absorbed != keyed(there->candidate) &&
                    std::find(there->candidate.also.begin(), there->candidate.also.end(), absorbed) == there->candidate.also.end())
                    there->candidate.also.push_back(absorbed);

            shelf::completed(there->candidate.card, one.candidate.card);
        }

        std::vector<shelf::Candidate> pooled;

        for (const shelf::Ranked& one : all) pooled.push_back(one.candidate);

        std::vector<std::string> order;

        for (const talcite::Seam<shelf::Source>& one : search.sources) order.emplace_back(one.provider().id());

        std::vector<shelf::Ranked> made;

        for (shelf::Candidate& one : shelf::merged(std::move(pooled), order)) {
            shelf::Ranked ranked{one, 0.0, 0.0};
            bool first = true;

            for (const shelf::Ranked& each : all) {
                const std::string key = keyed(each.candidate);

                if (key != keyed(one) && std::find(one.also.begin(), one.also.end(), key) == one.also.end()) continue;

                if (first || each.score > ranked.score) {
                    ranked.score = each.score;
                    ranked.coverage = each.coverage;
                }

                first = false;
            }

            made.push_back(std::move(ranked));
        }

        std::stable_sort(made.begin(), made.end(), [](const shelf::Ranked& one, const shelf::Ranked& two) { return one.score > two.score; });

        candidates = std::move(made);
    }

    // Fills the list again, on opening and after a search. The cursor stays on the candidate it
    // stood on when that candidate is still on the list, and otherwise goes to the first.
    void listed() {
        const std::optional<std::size_t> was = table->which();
        const std::string kept_key = was && *was < shown.size() ? shown[*was] : std::string{};

        shown.clear();

        for (const shelf::Ranked& one : candidates) shown.push_back(keyed(one.candidate));

        const auto rows = std::make_shared<std::vector<talcite::ui::TableRow>>();

        for (const shelf::Ranked& one : candidates)
            rows->push_back(talcite::ui::TableRow{talcite::ui::TableCell{one.candidate.card.identity.title, {}},
                                                  talcite::ui::TableCell{original_of(one.candidate), {}},
                                                  talcite::ui::TableCell{year_of(one.candidate), {}},
                                                  talcite::ui::TableCell{percent(one.score), {}}});

        const std::shared_ptr<const std::vector<talcite::ui::TableRow>> all = rows;

        table->source(
            [all](std::size_t from, std::size_t most) {
                std::vector<talcite::ui::TableRow> made;

                for (std::size_t at = from; at < all->size() && made.size() < most; ++at) made.push_back((*all)[at]);

                return made;
            },
            all->size());

        if (!all->empty()) {
            const auto found = std::find(shown.begin(), shown.end(), kept_key);

            table->which(found == shown.end() ? 0 : static_cast<std::size_t>(found - shown.begin()));
        }

        pick->enabled(!candidates.empty());
        status->text(candidates.empty() ? Lang::instance().get("candidates", "empty") : std::string{" "});
    }

    // Shows the thumbnail of the candidate under the cursor when the window already has it;
    // otherwise its room disappears.
    void pictured() {
        const std::optional<std::size_t> at = current();

        if (const auto found = at ? posters.find(keyed(candidates[*at].candidate)) : posters.end();
            found != posters.end())
            poster->hold(found->second);
        else
            poster->clear();
    }

    // The index of the candidate under the cursor, or nothing.
    [[nodiscard]] std::optional<std::size_t> current() const {
        const std::optional<std::size_t> at = table->which();

        if (!at || *at >= candidates.size()) return std::nullopt;

        return at;
    }
};

// Builds the window for choosing among `candidates` for `wanted`. The manual search and the
// Search button are there only with sources, and the Poster button only with sources and an image
// decoder.
CandidatesDialog::CandidatesDialog(shelf::Identity wanted, std::vector<shelf::Ranked> candidates, shelf::Search search,
                                   talcite::Seam<talcite::ImageProvider> images, bool widened)
    : talcite::ui::Form(filled(Lang::instance().get("candidates", "title"), {wanted.title})),
      kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.search = std::move(search);
    kept.candidates = std::move(candidates);
    kept.images = std::move(images);

    const bool searchable = !kept.search.sources.empty();
    const bool picturable = searchable && kept.images.bound();

    kept.title = std::make_shared<talcite::ui::Field>(lettering, wanted.title);
    kept.year = std::make_shared<talcite::ui::Field>(yearly, wanted.years.from ? std::to_string(*wanted.years.from) : std::string{});

    kept.table = std::make_shared<talcite::ui::Table>(talcite::ui::TableShape{true, true});
    // The narrow columns are as wide as their values, but never narrower than their headings, so a
    // heading longer than six cells in some language is not cut.
    const auto narrow = [&said](const char* key) {
        return std::max(yearly, talcite::measured(said.get("candidates", key)).wide);
    };

    kept.table->columns({talcite::ui::TableColumn{said.get("candidates", "named"), 0, talcite::ui::Justify::left},
                         talcite::ui::TableColumn{said.get("candidates", "original"), 24, talcite::ui::Justify::left},
                         talcite::ui::TableColumn{said.get("candidates", "released"), narrow("released"), talcite::ui::Justify::right},
                         talcite::ui::TableColumn{said.get("candidates", "match"), narrow("match"), talcite::ui::Justify::right}});

    // The list is as tall as its candidates with the heading, at least three rows and at most ten,
    // and never more than the room leaves beside the details and the search: a single candidate
    // does not stand in a window of empty rows.
    const Held* mine = &kept;

    const auto listing = std::make_shared<talcite::ui::Box>([mine](talcite::ui::Size room) {
        const int rows = static_cast<int>(std::min<std::size_t>(mine->candidates.size(), 10)) + 1;

        return talcite::ui::Size{std::min(room.wide, 76), std::min(std::max(rows, 3), std::max(room.high - described - 4, 3))};
    });

    listing->children().add(kept.table);
    body()->children().add(listing);

    kept.detail = std::make_shared<talcite::ui::Span>(std::string{" "});
    kept.detail->wrapped(true);

    kept.poster = std::make_shared<talcite::ui::Image>();
    kept.poster->role("twa.image");

    const std::weak_ptr<talcite::ui::Image> shown = kept.poster;

    // The thumbnail takes room only when it is visible (an empty image asks for nothing); the
    // details get the rest of the row.
    const auto framed = std::make_shared<talcite::ui::Box>([shown](talcite::ui::Size room) {
        const auto image = shown.lock();

        if (!image) return talcite::ui::Size{};

        return image->wants({std::min(thumbnail.wide, room.wide), std::min(thumbnail.high, room.high)});
    });

    framed->children().add(kept.poster);

    const auto beside = std::make_shared<talcite::ui::Row>(1);

    beside->children().add(framed);
    beside->children().add(kept.detail);

    const auto telling = std::make_shared<talcite::ui::Box>([shown](talcite::ui::Size room) {
        const auto image = shown.lock();
        const int high = image && image->held() ? thumbnail.high : described;

        return talcite::ui::Size{std::min(room.wide, 76), std::min(high, room.high)};
    });

    telling->children().add(beside);
    body()->children().add(telling);

    // The manual search goes under the list; the list takes the focus on opening, because that is
    // what the window is opened for.
    if (searchable) {
        const auto row = std::make_shared<talcite::ui::Row>(1);

        row->children().add(std::make_shared<talcite::ui::Span>(said.get("candidates", "wanted")));
        row->children().add(kept.title);
        row->children().add(std::make_shared<talcite::ui::Span>(said.get("candidates", "year")));
        row->children().add(kept.year);

        body()->children().add(row);
    }

    kept.status = std::make_shared<talcite::ui::Span>(std::string{" "});
    kept.status->role("twa.hint");
    body()->children().add(kept.status);

    kept.pick = buttoned_as(*this, said, "pick");

    const auto none = buttoned_as(*this, said, "none");

    std::shared_ptr<talcite::ui::Button> seek;

    if (searchable) seek = buttoned_as(*this, said, "search");

    std::shared_ptr<talcite::ui::Button> pictured;

    if (picturable) pictured = buttoned_as(*this, said, "poster");

    const auto cancel = buttons().add(said.get("dialog", "cancel", "text"));

    if (std::size_t at = 0; !said.get("dialog", "cancel", "key").empty())
        cancel->keys().add(talcite::ui::Key{talcite::utf8::decode(said.get("dialog", "cancel", "key"), at)});

    kept.pick->primary(true);

    kept.listed();

    // The details follow the cursor: from the window's cache at once, and without it a question to
    // the candidate's source. The result is shown if the cursor is still on that candidate;
    // otherwise it waits in the cache for the cursor to come back.
    const auto followed = [this] {
        Held& mine = *kept_;
        const Lang& words = Lang::instance();

        mine.pictured();

        const std::optional<std::size_t> at = mine.current();

        if (!at) {
            mine.detail->text(" ");

            return;
        }

        const shelf::Candidate& one = mine.candidates[*at].candidate;
        const std::string key = keyed(one);

        if (const auto found = mine.details.find(key); found != mine.details.end()) {
            mine.detail->text(told(found->second, mine.search, words));

            return;
        }

        if (mine.search.sources.empty()) {
            mine.detail->text(" ");

            return;
        }

        if (mine.fetching == key) return;

        mine.detail->text(words.get("candidates", "fetching"));
        mine.fetching = key;

        mine.detailing.emplace(shelf::detailed(mine.search, one)
                                   .here()
                                   .then([this, key](shelf::Candidate got) {
                                       Held& self = *kept_;

                                       self.details[key] = std::move(got);
                                       self.fetching.reset();

                                       if (const std::optional<std::size_t> now = self.current();
                                           now && keyed(self.candidates[*now].candidate) == key)
                                           self.detail->text(told(self.details[key], self.search, Lang::instance()));
                                   })
                                   .fail([this, key](const std::exception& why) {
                                       if (cancelled(why)) return;

                                       Held& self = *kept_;

                                       self.fetching.reset();

                                       if (const std::optional<std::size_t> now = self.current();
                                           now && keyed(self.candidates[*now].candidate) == key)
                                           self.detail->text(troubled(why, Lang::instance()));
                                   }));

        mine.detailing->start();
    };

    followed();

    (void)kept.table->on<talcite::ui::ScrollEvent>([followed](talcite::ui::ScrollEvent&) {
        followed();

        return false;
    });

    const auto picked = [this] {
        Held& mine = *kept_;

        const std::optional<std::size_t> at = mine.current();

        if (!at) return;

        Answer made;

        made.kind = Answer::Kind::picked;
        made.candidates = mine.candidates;
        made.chosen = *at;

        if (const auto found = mine.details.find(keyed(mine.candidates[*at].candidate)); found != mine.details.end())
            made.detail = found->second;

        mine.answer = std::move(made);

        const auto held = shared_from_this();

        close();
    };

    (void)kept.table->on<talcite::ui::KeyEvent>([picked](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::enter) return false;

        picked();

        return true;
    });

    (void)kept.pick->on<talcite::ui::PickEvent>([picked](talcite::ui::PickEvent&) {
        picked();

        return true;
    });

    (void)none->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        Answer made;

        made.kind = Answer::Kind::none;
        made.candidates = kept_->candidates;

        kept_->answer = std::move(made);

        const auto held = shared_from_this();

        close();

        return true;
    });

    // A manual search: title and year from the fields, the kind from what was searched for at the
    // start. A year that is not a number stops the search with a sentence; an empty one means no
    // year.
    const auto sought = [this, kind = wanted.kind, followed] {
        Held& mine = *kept_;
        const Lang& words = Lang::instance();

        shelf::Identity asked;

        asked.kind = kind;
        asked.title = mine.title->text();

        if (const std::string& text = mine.year->text(); !text.empty()) {
            int year = 0;

            const auto [end, why] = std::from_chars(text.data(), text.data() + text.size(), year);

            if (why != std::errc{} || end != text.data() + text.size()) {
                mine.status->text(words.get("candidates", "badyear"));

                return;
            }

            asked.years.from = year;
        }

        mine.status->text(words.get("candidates", "searching"));

        mine.seeking.emplace(shelf::sought(mine.search, asked)
                                 .here()
                                 .then([this, followed](std::vector<shelf::Ranked> found) {
                                     Held& self = *kept_;

                                     self.candidates = std::move(found);
                                     self.fetching.reset();
                                     self.detailing.reset();
                                     self.listed();

                                     followed();
                                 })
                                 .fail([this](const std::exception& why) {
                                     if (cancelled(why)) return;

                                     kept_->status->text(troubled(why, Lang::instance()));
                                 }));

        mine.seeking->start();
    };

    if (seek)
        (void)seek->on<talcite::ui::PickEvent>([sought](talcite::ui::PickEvent&) {
            sought();

            return true;
        });

    // Enter in a search field searches; the fields are in the window only when there are sources.
    (void)on<talcite::ui::SubmitEvent>([sought](talcite::ui::SubmitEvent&) {
        sought();

        return true;
    });

    // The poster of the candidate under the cursor (or an album's cover): from the window's cache
    // at once, otherwise from its source or from a source that has a picture for its card. The pool
    // checks and decodes the bytes; the result always goes into the cache, and onto the screen when
    // the cursor is still on that candidate.
    const auto fetched = [this] {
        Held& mine = *kept_;

        const std::optional<std::size_t> at = mine.current();

        if (!at || !shelf::picturable(mine.search, mine.candidates[*at].candidate)) {
            mine.status->text(Lang::instance().get("candidates", "posterless"));

            return;
        }

        const shelf::Candidate& one = mine.candidates[*at].candidate;
        const std::string key = keyed(one);

        if (mine.posters.contains(key) || mine.posting == key) return;

        mine.status->text(Lang::instance().get("candidates", "posting"));
        mine.posting = key;

        const talcite::Seam<talcite::ImageProvider> images = mine.images;

        mine.picturing.emplace(shelf::posted(mine.search, one)
                                   .then([images](talcite::Bytes got) {
                                       (void)shelf::proven(got, images);

                                       return talcite::figured(std::move(got), images);
                                   })
                                   .here()
                                   .then([this, key](talcite::Figure figure) {
                                       Held& self = *kept_;

                                       self.posters.emplace(key, std::move(figure));
                                       self.posting.reset();
                                       self.status->text(" ");
                                       self.pictured();
                                   })
                                   .fail([this](const std::exception& why) {
                                       if (cancelled(why)) return;

                                       Held& self = *kept_;

                                       self.posting.reset();

                                       // Trouble with the source, a TLS handshake with a reason
                                       // included, is reported as for the details; a file that
                                       // arrived but failed the check has its own sentence.
                                       self.status->text(dynamic_cast<const shelf::SourceTrouble*>(&why) != nullptr ||
                                                                 shelf::insecure(why) != nullptr
                                                             ? troubled(why, Lang::instance())
                                                             : Lang::instance().get("candidates", "unpictured"));
                                   }));

        mine.picturing->start();
    };

    if (pictured) {
        (void)pictured->on<talcite::ui::PickEvent>([fetched](talcite::ui::PickEvent&) {
            fetched();

            return true;
        });
    }

    (void)cancel->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        close();

        return true;
    });

    // Widening: every source at once, joined with the given list. The given candidates stay on
    // the screen meanwhile and can be picked; a manual search takes the slot and so its place.
    if (widened && searchable) {
        kept.status->text(said.get("candidates", "widening"));

        kept.seeking.emplace(shelf::sought(kept.search, wanted)
                                 .here()
                                 .then([this, followed](std::vector<shelf::Ranked> found) {
                                     Held& self = *kept_;

                                     self.joined(std::move(found));
                                     self.listed();

                                     followed();
                                 })
                                 .fail([this](const std::exception& why) {
                                     if (cancelled(why)) return;

                                     Held& self = *kept_;

                                     // The given list is still worth choosing from; the sentence says
                                     // what is missing from it.
                                     self.status->text(troubled(why, Lang::instance()));
                                 }));

        kept.seeking->start();
    }

    escapable(*this);
    helpful(*this, "candidates");
}

CandidatesDialog::~CandidatesDialog() = default;

// The user's choice, or nothing when the window was cancelled.
std::optional<CandidatesDialog::Answer> CandidatesDialog::answer() const { return kept_->answer; }

}
