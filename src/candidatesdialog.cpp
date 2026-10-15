#include "twa/candidatesdialog.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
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

// The candidates window of the card and of the plan. At the top the candidates with how well each
// fits, as many rows as there are candidates, up to ten; below them the details of the candidate
// under the cursor: direction, running time, the sources with their addresses and the start of the
// outline; below those the fields of a manual search (title and year, when there are sources).
// Details are fetched lazily, only when the cursor stops on a candidate, and kept until the window
// closes, so the cursor coming back does not ask the source a second time. The window only chooses:
// `answer()` hands back the chosen candidate with the list it was chosen from (a new list after a
// manual search), or "None of them"; nothing means Cancel.
//
// The plan window offers more than candidates (`Offer`: describe by hand, keep the guess from the
// name, leave the file alone, ask again): those stand as rows under the candidates, each with a
// sentence of what it does in place of the details, and taking one hands back its number. With
// offers the "None of them" button is not there, since the offers say better what happens.
//
// Poster on request: the Poster button fetches the poster of the candidate under the cursor, checks
// it the same way as a poster for the library (`proven`) and puts a thumbnail beside the details.
// Nothing goes to disk; the window keeps the posters until it closes, so the cursor coming back
// shows them at once. Without an image decoder or without sources there is no such button.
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
    std::vector<Offer> offers;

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

    // Alive while the window is: an answer from the pool that reaches the loop after the window
    // closed finds it expired and touches nothing.
    std::shared_ptr<int> life = std::make_shared<int>(0);

    // What stands in the window under the list, for the list's height.
    std::vector<std::weak_ptr<talcite::ui::Node>> below;

    // The keys of the candidates as listed, to keep the cursor on its candidate across a refill.
    std::vector<std::string> shown;

    // Fills the list again, on opening and after a search. The cursor stays on the candidate it
    // stood on when that candidate is still on the list, and otherwise goes to the first.
    void listed() {
        const std::optional<std::size_t> was = table->which();
        const std::string kept_key = was && *was < shown.size() ? shown[*was] : std::string{};

        shown.clear();

        for (const shelf::Ranked& one : candidates) shown.push_back(keyed(one.candidate));

        for (std::size_t at = 0; at < offers.size(); ++at) shown.push_back("offer:" + std::to_string(at));

        const auto rows = std::make_shared<std::vector<talcite::ui::TableRow>>();

        for (const shelf::Ranked& one : candidates)
            rows->push_back(talcite::ui::TableRow{talcite::ui::TableCell{one.candidate.card.identity.title, {}},
                                                  talcite::ui::TableCell{original_of(one.candidate), {}},
                                                  talcite::ui::TableCell{year_of(one.candidate), {}},
                                                  talcite::ui::TableCell{Lang::instance().get("plan", "confidence", confident(shelf::confidence(one))),
                                                                         std::string{"twa.confidence."} + confident(shelf::confidence(one))}});

        for (const Offer& one : offers)
            rows->push_back(talcite::ui::TableRow{talcite::ui::TableCell{one.text, "twa.hint"}, talcite::ui::TableCell{},
                                                  talcite::ui::TableCell{}, talcite::ui::TableCell{}});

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

        pick->enabled(!all->empty());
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

    // The index of the offer under the cursor, or nothing.
    [[nodiscard]] std::optional<std::size_t> offered() const {
        const std::optional<std::size_t> at = table->which();

        if (!at || *at < candidates.size() || *at - candidates.size() >= offers.size()) return std::nullopt;

        return *at - candidates.size();
    }
};

// Builds the window for choosing among `candidates` for `wanted`, with the `offers` under them. The
// manual search and the Search button are there only with sources, the Poster button only with
// sources and an image decoder, and the None button only without offers.
CandidatesDialog::CandidatesDialog(shelf::Identity wanted, std::vector<shelf::Ranked> candidates, shelf::Search search,
                                   talcite::Seam<talcite::ImageProvider> images, std::vector<Offer> offers)
    : Hooked<talcite::ui::Form>(filled(Lang::instance().get("candidates", "title"), {wanted.title})),
      kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.search = std::move(search);
    kept.candidates = std::move(candidates);
    kept.offers = std::move(offers);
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

    // The confidence column is as wide as its longest word, or its heading.
    int fitting = narrow("match");

    for (const shelf::Confidence level : {shelf::Confidence::full, shelf::Confidence::high, shelf::Confidence::medium,
                                          shelf::Confidence::low, shelf::Confidence::minimal})
        fitting = std::max(fitting, talcite::measured(said.get("plan", "confidence", confident(level))).wide);

    kept.table->columns({talcite::ui::TableColumn{said.get("candidates", "named"), 0, talcite::ui::Justify::left},
                         talcite::ui::TableColumn{said.get("candidates", "original"), 24, talcite::ui::Justify::left},
                         talcite::ui::TableColumn{said.get("candidates", "released"), narrow("released"), talcite::ui::Justify::right},
                         talcite::ui::TableColumn{said.get("candidates", "match"), fitting, talcite::ui::Justify::right}});

    // The list is as tall as its candidates (at most ten) and its offers with the heading, at least
    // three rows, and never more than the room leaves for what stands under it (`below`): a single
    // candidate does not stand in a window of empty rows. What stands under it is measured, not
    // guessed: the window is sized by the list's wish, and then the list is drawn in that size, so
    // a reserve larger than what is really below would cut the list at drawing.
    const Held* mine = &kept;

    const auto listing = std::make_shared<talcite::ui::Box>([mine](talcite::ui::Size room) {
        const int rows = static_cast<int>(std::min<std::size_t>(mine->candidates.size(), 10) + mine->offers.size()) + 1;
        int under = 0;

        for (const std::weak_ptr<talcite::ui::Node>& one : mine->below)
            if (const std::shared_ptr<talcite::ui::Node> node = one.lock()) under += node->wants(room).high;

        return talcite::ui::Size{std::min(room.wide, 76), std::min(std::max(rows, 3), std::max(room.high - under, 3))};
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
    kept.below.push_back(telling);

    // The manual search goes under the list; the list takes the focus on opening, because that is
    // what the window is opened for.
    if (searchable) {
        const auto row = std::make_shared<talcite::ui::Row>(1);

        row->children().add(std::make_shared<talcite::ui::Span>(said.get("candidates", "wanted")));
        row->children().add(kept.title);
        row->children().add(std::make_shared<talcite::ui::Span>(said.get("candidates", "year")));
        row->children().add(kept.year);

        body()->children().add(row);
        kept.below.push_back(row);
    }

    kept.status = std::make_shared<talcite::ui::Span>(std::string{" "});
    kept.status->role("twa.hint");
    body()->children().add(kept.status);
    kept.below.push_back(kept.status);

    kept.pick = buttoned_as(*this, said, "pick");

    std::shared_ptr<talcite::ui::Button> none;

    if (kept.offers.empty()) none = buttoned_as(*this, said, "none");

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

        if (const std::optional<std::size_t> offer = mine.offered()) {
            mine.detail->text(mine.offers[*offer].about.empty() ? std::string{" "} : mine.offers[*offer].about);

            return;
        }

        const std::optional<std::size_t> at = mine.current();

        if (!at) {
            mine.detail->text(" ");

            return;
        }

        const shelf::Candidate& one = mine.candidates[*at].candidate;
        const std::string key = keyed(one);

        if (const auto found = mine.details.find(key); found != mine.details.end()) {
            mine.detail->text(outlined(found->second, mine.search, words));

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
                                   .then([this, alive = std::weak_ptr<int>{mine.life}, key](shelf::Candidate got) {
                                       if (alive.expired()) return;

                                       Held& self = *kept_;

                                       self.details[key] = std::move(got);
                                       self.fetching.reset();

                                       if (const std::optional<std::size_t> now = self.current();
                                           now && keyed(self.candidates[*now].candidate) == key)
                                           self.detail->text(outlined(self.details[key], self.search, Lang::instance()));
                                   })
                                   .recover([this, alive = std::weak_ptr<int>{mine.life}, key](const std::exception& why) {
                                       if (alive.expired()) return;

                                       Held& self = *kept_;

                                       self.fetching.reset();

                                       if (const std::optional<std::size_t> now = self.current();
                                           now && keyed(self.candidates[*now].candidate) == key)
                                           self.detail->text(troubled(why, Lang::instance()));
                                   }));
    };

    followed();

    keep(kept.table->on<talcite::ui::ScrollEvent>([followed](talcite::ui::ScrollEvent&) {
        followed();

        return false;
    }));

    const auto picked = [this] {
        Held& mine = *kept_;

        if (const std::optional<std::size_t> offer = mine.offered()) {
            Answer made;

            made.kind = Answer::Kind::offered;
            made.candidates = mine.candidates;
            made.chosen = *offer;

            mine.answer = std::move(made);

            const auto held = shared_from_this();

            close();

            return;
        }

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

    keep(kept.table->on<talcite::ui::KeyEvent>([picked](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::enter) return false;

        picked();

        return true;
    }));

    keep(kept.pick->on<talcite::ui::PickEvent>([picked](talcite::ui::PickEvent&) {
        picked();

        return true;
    }));

    if (none)
        keep(none->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            Answer made;

            made.kind = Answer::Kind::none;
            made.candidates = kept_->candidates;

            kept_->answer = std::move(made);

            const auto held = shared_from_this();

            close();

            return true;
        }));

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
                                 .then([this, alive = std::weak_ptr<int>{mine.life}, followed](std::vector<shelf::Ranked> found) {
                                     if (alive.expired()) return;

                                     Held& self = *kept_;

                                     self.candidates = std::move(found);
                                     self.fetching.reset();
                                     self.detailing.reset();
                                     self.listed();

                                     followed();
                                 })
                                 .recover([this, alive = std::weak_ptr<int>{mine.life}](const std::exception& why) {
                                     if (alive.expired()) return;

                                     kept_->status->text(troubled(why, Lang::instance()));
                                 }));
    };

    if (seek)
        keep(seek->on<talcite::ui::PickEvent>([sought](talcite::ui::PickEvent&) {
            sought();

            return true;
        }));

    // Enter in a search field searches; the fields are in the window only when there are sources.
    keep(on<talcite::ui::SubmitEvent>([sought](talcite::ui::SubmitEvent&) {
        sought();

        return true;
    }));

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
                                   .then([this, alive = std::weak_ptr<int>{mine.life}, key](talcite::Figure figure) {
                                       if (alive.expired()) return;

                                       Held& self = *kept_;

                                       self.posters.emplace(key, std::move(figure));
                                       self.posting.reset();
                                       self.status->text(" ");
                                       self.pictured();
                                   })
                                   .recover([this, alive = std::weak_ptr<int>{mine.life}](const std::exception& why) {
                                       if (alive.expired()) return;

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
    };

    if (pictured) {
        keep(pictured->on<talcite::ui::PickEvent>([fetched](talcite::ui::PickEvent&) {
            fetched();

            return true;
        }));
    }

    keep(cancel->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        close();

        return true;
    }));

    keep(escapable(*this));
    keep(helpful(*this, "candidates"));
}

CandidatesDialog::~CandidatesDialog() = default;

// The user's choice, or nothing when the window was cancelled.
std::optional<CandidatesDialog::Answer> CandidatesDialog::answer() const { return kept_->answer; }

}
