#include "twa/clashdialog.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/fs.hpp"
#include "talcite/root.hpp"
#include "talcite/row.hpp"
#include "talcite/select.hpp"
#include "talcite/span.hpp"
#include "talcite/status.hpp"
#include "talcite/tick.hpp"
#include "twa/lang.hpp"
#include "twa/layout.hpp"
#include "twa/sizes.hpp"
#include "cells.hpp"
#include "dialogs.hpp"
#include "mediawords.hpp"
#include "messages.hpp"
#include "text.hpp"
#include "unicode.hpp"

// The window of a name clash: a file is to go where another one already stands. It shows both side
// by side (`Ledger`): what each one is, with the better side of every row lit and marked, and under
// them one sentence of the weighing (`shelf::judged`). Then the choices: Replace, Keep both…, Skip
// and Abort. Below the comparison stands what the choice under the cursor will do, and Keep both…
// tells already the name the new file would get.
//
// Keep both… does nothing yet: the lower part of the window turns into the second step, the names
// of both files as fields, a line that checks them as they are typed (`shelf::flaws`), and Keep
// both and Back. The comparison stays above and the window keeps its size. Back (or Esc outside a
// field) returns to the choices, and the names stay as they were typed until the window closes; Esc
// in a field brings back the proposal of that field.
//
// The recommended choice carries a mark. Enter stands on it when it can be undone (Skip, Keep both,
// Replace in a library, where the old file goes to the library's trash); outside a library Replace
// is final, as in Windows Explorer, so Enter stands on Skip then. When more clashes may follow, the
// window asks what to do with them (ask, the same, keep the better) and whether identical files
// are skipped without asking.
//
// In a library the window asks about another version of a film at its place, or about a track at
// the seat an album already fills (`Setting::seat`: the same disc and number, whatever the
// extension) or another file of the album. The rest is then the rest of the album, counted, and
// the window warns that keeping both tracks leaves a duplicate: no music server knows versions of
// a track. An episode a season already holds (`Setting::episode`) is asked about the same way,
// with the rest of the series counted; Replace there also gives the old episode's NFO to the new
// one, and Keep both is offered only where the server shows versions of an episode
// (`Setting::versions`, Plex), the opening sentence saying why it is dim elsewhere.
namespace twa::ui {

namespace {

namespace meta = talcite::meta;

using shelf::Ground;
using shelf::Look;
using shelf::Side;
using shelf::Weighing;

// The widest the comparison grows on a wide screen: past this the two columns only grow emptier.
constexpr int widest = 96;

// The rows of the lower part: the choice's sentence in the first step, the two names and the check
// in the second; the same height for both, so that the window does not jump.
constexpr int lower = 3;

// At most so many sound rows: a film with more tracks says how many more on the last one.
constexpr std::size_t voiced = 2;

// One row of the comparison: the label, the value of each side, which side leads, and a word for
// the lead ("newer").
struct Line {
    // A row of the label and both values; the side that leads and its word, when one does.
    Line(std::string label, std::string mine, std::string theirs, Side lead = Side::neither, std::string note = {})
        : label(std::move(label)), mine(std::move(mine)), theirs(std::move(theirs)), lead(lead), note(std::move(note)) {}

    std::string label;
    std::string mine;
    std::string theirs;
    Side lead;
    std::string note;
};

// The sentence of the weighing, with its mark and the role of the mark; the lead's mark is the
// skin's glyph, so it is drawn by the comparison and not held here.
struct Said {
    std::string mark;
    std::string role;
    std::string text;
};

// Words of the text, wrapped to `wide` cells; a word longer than the line is cut.
std::vector<std::string> wrapped_to(const std::string& text, int wide) {
    std::vector<std::string> made;
    std::string line;

    for (const std::string& word : split(text, ' ')) {
        if (word.empty()) continue;

        const std::string tried = line.empty() ? word : line + " " + word;

        if (talcite::width(tried) <= wide) {
            line = tried;

            continue;
        }

        if (!line.empty()) made.push_back(line);

        line = cut_to(word, wide, U'…');
    }

    if (!line.empty()) made.push_back(line);

    return made;
}

// The comparison: a head row (NEW from where, THERE in where), a row per measure with the leading
// side lit and marked, and the sentence of the weighing under the label "Weighing", wrapped across
// both columns. The roles lie on the window's ground, so the window's background stays under them.
class Ledger final : public talcite::ui::Node {
public:
    // A comparison of the given rows under the given heads.
    Ledger(std::string mine, std::string mine_from, std::string theirs, std::string theirs_from, std::vector<Line> lines, Said said)
        : mine_(std::move(mine)),
          mine_from_(std::move(mine_from)),
          theirs_(std::move(theirs)),
          theirs_from_(std::move(theirs_from)),
          lines_(std::move(lines)),
          said_(std::move(said)) {}

    // No children.
    [[nodiscard]] int capacity() const override { return 0; }

    // As wide as the room allows up to `widest`; as tall as the head, the rows and the sentence
    // wrapped at that width.
    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size room) const override {
        const int wide = std::min(room.wide, widest);

        return {wide, std::min(room.high, 1 + static_cast<int>(lines_.size()) + std::max(1, static_cast<int>(verdict_lines(wide).size())))};
    }

protected:
    // The head, the rows and the sentence, in the columns of `columns`.
    void paint(talcite::Canvas& onto) const override {
        const talcite::ui::Size given = onto.size();

        const talcite::ui::Skin& look = skin();
        const auto [label, value] = columns(given.wide);
        const auto at = [](int x, int y) { return talcite::ui::Spot{x, y}; };
        const std::string lead = talcite::utf8::encode(look.glyph("twa.clash.lead"));

        onto.put(at(label, 0), mine_, look.style("twa.clash.head"));
        onto.put(at(label + talcite::width(mine_) + 1, 0), cut_to(mine_from_, value - talcite::width(mine_) - 2, U'…'), look.style("twa.clash.whence"));
        onto.put(at(label + value, 0), theirs_, look.style("twa.clash.head"));
        onto.put(at(label + value + talcite::width(theirs_) + 1, 0), cut_to(theirs_from_, given.wide - label - value - talcite::width(theirs_) - 1, U'…'),
                 look.style("twa.clash.whence"));

        int y = 1;

        for (const Line& one : lines_) {
            onto.put(at(0, y), cut_to(one.label, label - 1, U'…'), look.style("twa.clash.label"));

            for (const auto& [text, x, side, room] :
                 {std::tuple{one.mine, label, Side::incoming, value - 1}, std::tuple{one.theirs, label + value, Side::present, given.wide - label - value}}) {
                const bool lit = one.lead == side;
                const std::string shown = cut_to(text, room - (lit ? 2 : 0), U'…');

                onto.put(at(x, y), shown, look.style(lit ? "twa.clash.better" : one.lead == Side::neither ? "twa.clash.value" : "twa.clash.worse"));

                if (!lit) continue;

                const int after = x + talcite::width(shown) + 1;

                onto.put(at(after, y), lead, look.style("twa.clash.lead"));

                if (!one.note.empty() && after + 2 + talcite::width(one.note) < x + room)
                    onto.put(at(after + 2, y), one.note, look.style("twa.clash.lead"));
            }

            ++y;
        }

        onto.put(at(0, y), cut_to(Lang::instance().get("clash", "row", "verdict"), label - 1, U'…'), look.style("twa.clash.label"));

        const std::string mark = said_.role == "twa.clash.lead" ? lead : said_.mark;

        if (!mark.empty()) onto.put(at(label, y), mark, look.style(said_.role));

        for (const std::string& line : verdict_lines(given.wide)) onto.put(at(label + 2, y++), line, look.style("twa.clash.said"));
    }

private:
    // The width of the label column and of one value column at the given width: the labels' widest
    // and two cells, then two halves of the rest.
    [[nodiscard]] std::pair<int, int> columns(int wide) const {
        int label = talcite::width(Lang::instance().get("clash", "row", "verdict"));

        for (const Line& one : lines_) label = std::max(label, talcite::width(one.label));

        label = std::clamp(label + 2, 10, 18);

        return {label, std::max((wide - label) / 2, 1)};
    }

    // The sentence of the weighing wrapped to the room right of its mark.
    [[nodiscard]] std::vector<std::string> verdict_lines(int wide) const {
        return wrapped_to(said_.text, std::max(wide - columns(wide).first - 2, 8));
    }

    std::string mine_;
    std::string mine_from_;
    std::string theirs_;
    std::string theirs_from_;
    std::vector<Line> lines_;
    Said said_;
};

// A difference of running times: minutes, or seconds under a minute.
std::string gap_shown(std::chrono::seconds gap) {
    if (gap.count() >= 60) return std::to_string(gap.count() / 60) + " min";

    return std::to_string(gap.count()) + " s";
}

// A moment as year, month, day, hour and minute, in local time: unambiguous in every language.
std::string moment_shown(std::chrono::sys_seconds when) {
    const std::chrono::sys_seconds local = cells::localized(when);
    const auto day = std::chrono::floor<std::chrono::days>(local);
    const std::chrono::year_month_day date{day};
    const std::chrono::hh_mm_ss clock{local - day};

    char made[32];

    std::snprintf(made, sizeof made, "%04d-%02u-%02u %02d:%02d", static_cast<int>(date.year()), static_cast<unsigned>(date.month()),
                  static_cast<unsigned>(date.day()), static_cast<int>(clock.hours().count()), static_cast<int>(clock.minutes().count()));

    return made;
}

// A picture: size, codec, depth, HDR.
std::string picture_shown(const meta::Stream& one) {
    std::string made;

    if (one.width && one.height) made = std::to_string(*one.width) + "×" + std::to_string(*one.height) + " ";

    made += codec_name(one.codec);

    if (one.depth && *one.depth > 8) made += " " + filled(Lang::instance().get("clash", "bit"), {std::to_string(*one.depth)});

    if (one.transfer == meta::Transfer::pq) made += " HDR10";

    if (one.transfer == meta::Transfer::hlg) made += " HLG";

    return made;
}

// A sound track: codec, channels, language.
std::string voice_shown(const meta::Stream& one) {
    std::string made = codec_name(one.codec);

    if (one.channels) made += " " + channels_of(*one.channels);

    if (const std::string language = shelf::tongue(one.language); !language.empty()) made += " " + language;

    return made;
}

// The languages of the subtitles, those in files beside marked so.
std::string subtitles_shown(const Look& one) {
    const Lang& said = Lang::instance();

    std::string inside;
    std::string beside;

    if (one.told)
        for (const meta::Stream& each : one.told->streams)
            if (const std::string language = shelf::tongue(each.language); each.kind == meta::Stream::Kind::subtitle && !language.empty())
                inside += (inside.empty() ? "" : ", ") + language;

    for (const std::string& each : one.beside) beside += (beside.empty() ? "" : ", ") + each;

    if (beside.empty()) return inside.empty() ? std::string{"—"} : inside;

    return (inside.empty() ? "" : inside + ", ") + filled(said.get("clash", "beside"), {beside});
}

// The title and the artist of a sound file joined, or empty.
std::string tags_shown(const Look& one) {
    const std::string title = shelf::title_of(one);
    const std::string artist = shelf::artist_of(one);

    if (title.empty() || artist.empty()) return title + artist;

    return title + " · " + artist;
}

// The cover of a sound file: its type and size, or none.
std::string cover_shown(const Look& one) {
    if (!one.told || one.told->pictures.empty()) return Lang::instance().get("clash", "none");

    const meta::Picture& front = one.told->pictures.front();
    const std::string type = front.type.starts_with("image/") ? front.type.substr(6) : front.type;

    std::string upper = type;

    for (char& sign : upper)
        if (sign >= 'a' && sign <= 'z') sign = static_cast<char>(sign - 'a' + 'A');

    return upper + " · " + spoken(front.size);
}

// The first side that leads on any of the grounds, in their order.
Side first_lead(std::initializer_list<Ground> grounds, const Look& mine, const Look& theirs) {
    for (const Ground one : grounds)
        if (const Side side = shelf::ahead(one, mine, theirs); side != Side::neither) return side;

    return Side::neither;
}

// The rows of the comparison, by what the files are: a video by its picture, bitrate, sounds and
// subtitles; a sound by its format, sampling, depth, bitrate, channels, tags and cover; anything
// else by its size and date. The content row stands when the bytes were compared and differ.
std::vector<Line> lines_of(const Look& mine, const Look& theirs, std::optional<bool> same, bool kinds) {
    const Lang& said = Lang::instance();
    const auto label = [&said](const char* key) { return said.get("clash", "row", key); };
    const std::string none = said.get("clash", "none");

    std::vector<Line> made;

    // Identical bytes are the verdict itself; other bytes are news only beside equal sizes and
    // dates, and the bytes are compared only for equal sizes.
    const auto content = [&] {
        if (same == false) made.push_back(Line{label("content"), said.get("clash", "other"), said.get("clash", "other")});
    };

    const auto dated = [&] {
        made.push_back(Line{label("changed"), moment_shown(mine.changed), moment_shown(theirs.changed), shelf::ahead(Ground::newer, mine, theirs),
                            said.get("clash", "newer")});
    };

    if (kinds) {
        const auto kind = [&said](const Look& one) { return said.get("clash", "kind", one.folder ? "folder" : "file"); };

        made.push_back(Line{label("kind"), kind(mine), kind(theirs)});
        dated();

        return made;
    }

    const shelf::Medium medium = shelf::medium_of(mine);

    if (medium != shelf::medium_of(theirs) || medium == shelf::Medium::other) {
        made.push_back(Line{label("size"), spoken(mine.size), spoken(theirs.size), shelf::ahead(Ground::larger, mine, theirs)});
        dated();
        content();

        return made;
    }

    const auto length = [&none](const Look& one) {
        const std::optional<std::chrono::milliseconds> time = shelf::lasting(one);

        return time ? clocked(*time) : none;
    };

    const auto pace = [&none](const Look& one) {
        const std::optional<std::uint64_t> bits = shelf::pace_of(one);

        return bits ? paced(*bits) : none;
    };

    if (medium == shelf::Medium::video) {
        made.push_back(Line{label("size"), spoken(mine.size), spoken(theirs.size)});
        dated();
        made.push_back(Line{label("length"), length(mine), length(theirs)});
        made.push_back(Line{label("picture"), picture_shown(*shelf::picture_of(mine)), picture_shown(*shelf::picture_of(theirs)),
                            first_lead({Ground::resolution, Ground::light, Ground::depth}, mine, theirs)});
        made.push_back(Line{label("pace"), pace(mine), pace(theirs), shelf::ahead(Ground::pace, mine, theirs)});

        const std::vector<const meta::Stream*> heard = shelf::voices_of(mine);
        const std::vector<const meta::Stream*> other = shelf::voices_of(theirs);
        const std::size_t rows = std::min(std::max(heard.size(), other.size()), voiced);
        const Side sound = first_lead({Ground::lossless, Ground::channels, Ground::voices}, mine, theirs);

        for (std::size_t at = 0; at < rows; ++at) {
            const auto shown = [&none, &said, at, rows](const std::vector<const meta::Stream*>& all) {
                if (at == rows - 1 && all.size() > rows) return filled(said.get("clash", "more"), {std::to_string(all.size() - rows + 1)});

                return at < all.size() ? voice_shown(*all[at]) : none;
            };

            made.push_back(Line{at == 0 ? label("sound") : std::string{}, shown(heard), shown(other), at == 0 ? sound : Side::neither});
        }

        made.push_back(Line{label("subtitles"), subtitles_shown(mine), subtitles_shown(theirs), shelf::ahead(Ground::subtitles, mine, theirs)});
        content();

        return made;
    }

    const meta::Stream& heard = *shelf::voices_of(mine).front();
    const meta::Stream& other = *shelf::voices_of(theirs).front();

    const auto format = [&said](const meta::Stream& one) {
        return codec_name(one.codec) + ", " + said.get("clash", shelf::lossless(one.codec) ? "lossless" : "lossy");
    };

    const auto rate = [&none, &said](const meta::Stream& one) {
        if (!one.rate) return none;

        const std::uint32_t hundreds = (*one.rate + 50) / 100;
        const std::string tenth = hundreds % 10 == 0 ? std::string{} : said.get("meta", "decimal") + std::to_string(hundreds % 10);

        return std::to_string(hundreds / 10) + tenth + " kHz";
    };

    const auto depth = [&none](const meta::Stream& one) { return one.depth ? std::to_string(*one.depth) : none; };
    const auto channels = [&none](const meta::Stream& one) { return one.channels ? channels_of(*one.channels) : none; };

    const std::string tags = tags_shown(mine);
    const std::string their_tags = tags_shown(theirs);

    made.push_back(Line{label("format"), format(heard), format(other), shelf::ahead(Ground::lossless, mine, theirs)});
    made.push_back(Line{label("sampling"), rate(heard), rate(other), shelf::ahead(Ground::sampling, mine, theirs)});

    if (heard.depth || other.depth) made.push_back(Line{label("depth"), depth(heard), depth(other), shelf::ahead(Ground::depth, mine, theirs)});

    made.push_back(Line{label("pace"), pace(mine), pace(theirs), shelf::ahead(Ground::pace, mine, theirs)});
    made.push_back(Line{label("channels"), channels(heard), channels(other), shelf::ahead(Ground::channels, mine, theirs)});
    made.push_back(Line{label("length"), length(mine), length(theirs)});

    if (!tags.empty() || !their_tags.empty())
        made.push_back(Line{label("tags"), tags.empty() ? none : tags,
                            !tags.empty() && unicode::caseless(tags) == unicode::caseless(their_tags) ? said.get("clash", "same_tags")
                            : their_tags.empty()                                                       ? none
                                                                                                       : their_tags});

    made.push_back(Line{label("cover"), cover_shown(mine), cover_shown(theirs), shelf::ahead(Ground::cover, mine, theirs)});
    made.push_back(Line{label("size"), spoken(mine.size), spoken(theirs.size)});
    content();

    return made;
}

// One ground in words, from the side of the one that leads on it (`winner`) against the other.
std::string ground_said(Ground ground, const Look& winner, const Look& other) {
    const Lang& said = Lang::instance();
    const auto word = [&said](const char* key) { return said.get("clash", "ground", key); };
    const meta::Stream* picture = shelf::picture_of(winner);
    const meta::Stream* their_picture = shelf::picture_of(other);
    const std::vector<const meta::Stream*> heard = shelf::voices_of(winner);
    const std::vector<const meta::Stream*> their_heard = shelf::voices_of(other);

    const auto extra = [](const std::vector<std::string>& mine, const std::vector<std::string>& theirs) {
        std::string made;

        for (const std::string& one : mine)
            if (std::find(theirs.begin(), theirs.end(), one) == theirs.end()) made += (made.empty() ? "" : ", ") + one;

        return made;
    };

    const auto tongues = [](const std::vector<const meta::Stream*>& all) {
        std::vector<std::string> made;

        for (const meta::Stream* one : all)
            if (std::string language = shelf::tongue(one->language); !language.empty()) made.push_back(std::move(language));

        return made;
    };

    switch (ground) {
        case Ground::resolution:
            return filled(word("against"), {shelf::rung(*picture).value_or("?"), shelf::rung(*their_picture).value_or("?")});
        case Ground::light: return picture->transfer == meta::Transfer::hlg ? "HLG" : "HDR10";
        case Ground::depth: {
            const meta::Stream& one = picture != nullptr ? *picture : *heard.front();
            const meta::Stream& two = their_picture != nullptr ? *their_picture : *their_heard.front();

            return filled(word("depth"), {std::to_string(one.depth.value_or(0)), std::to_string(two.depth.value_or(0))});
        }
        case Ground::pace:
            return filled(word("pace"), {paced(shelf::pace_of(winner).value_or(0)), paced(shelf::pace_of(other).value_or(0))});
        case Ground::lossless:
            if (picture != nullptr) return word("lossless_sound");

            return filled(word("lossless"), {codec_name(their_heard.empty() ? std::string{} : their_heard.front()->codec)});
        case Ground::sampling:
            return filled(word("sampling"), {std::to_string(heard.front()->rate.value_or(0) / 1000), std::to_string(their_heard.front()->rate.value_or(0) / 1000)});
        case Ground::channels: {
            const auto most = [](const std::vector<const meta::Stream*>& all) {
                std::uint16_t made = 0;

                for (const meta::Stream* one : all) made = std::max<std::uint16_t>(made, one->channels.value_or(0));

                return made;
            };

            return filled(word("channels"), {channels_of(most(heard)), channels_of(most(their_heard))});
        }
        case Ground::voices: return filled(word("voices"), {extra(tongues(heard), tongues(their_heard))});
        case Ground::subtitles: return filled(word("subtitles"), {extra(shelf::subtitles_of(winner), shelf::subtitles_of(other))});
        case Ground::cover: return word("cover");
        case Ground::newer:
        case Ground::larger: return {};
    }

    return {};
}

// The grounds in words, at most `most` of them, joined with commas.
std::string grounds_said(const std::vector<Ground>& grounds, const Look& winner, const Look& other, std::size_t most) {
    std::string made;

    for (std::size_t at = 0; at < grounds.size() && at < most; ++at) made += (made.empty() ? "" : ", ") + ground_said(grounds[at], winner, other);

    return made;
}

// The sentence of the weighing with its mark. Of two files that both stand in the library
// (`beside`) neither is new: the sentences speak of this file and the other one.
Said verdict_said(const Weighing& verdict, const Look& mine, const Look& theirs, ClashDialog::Place place, bool beside) {
    const Lang& said = Lang::instance();
    const auto word = [&said, beside](const char* key) {
        const std::string_view plain{key};
        const bool own = plain == "incoming" || plain == "present" || plain.starts_with("newer") ||
                         plain.starts_with("older") || plain == "larger" || plain == "smaller";

        if (!beside || !own) return said.get("clash", "verdict", key);

        const std::string mine = plain == "incoming" ? "this" : plain == "present" ? "other" : "this_" + std::string{plain};

        return said.get("clash", "verdict", mine.c_str());
    };
    switch (verdict.way) {
        case Weighing::Way::identical:
            return Said{"=", "twa.clash.good", word(place == ClashDialog::Place::move ? "identical_move" : "identical")};
        case Weighing::Way::equal: return Said{"=", "twa.clash.said", word("equal")};
        case Weighing::Way::apart:
            if (verdict.retagged) return Said{"≠", "twa.clash.warning", word("retagged")};

            return Said{"≠", "twa.clash.warning", filled(word("apart"), {gap_shown(verdict.gap)})};
        case Weighing::Way::better: {
            const bool coming = verdict.side == Side::incoming;
            const Look& winner = coming ? mine : theirs;
            const Look& loser = coming ? theirs : mine;

            std::string text = filled(word(coming ? "incoming" : "present"), {grounds_said(verdict.grounds, winner, loser, 3)});

            // What the loser has all the same: the other one's, or, beside, this file's when the
            // other one wins.
            const std::string against = beside && !coming ? said.get("clash", "verdict", "this_against") : word("against");

            if (!verdict.against.empty()) text += " " + filled(against, {grounds_said(verdict.against, loser, winner, 2)});

            return Said{{}, "twa.clash.lead", text};
        }
        case Weighing::Way::facts: {
            const Side newer = shelf::ahead(Ground::newer, mine, theirs);
            const Side larger = shelf::ahead(Ground::larger, mine, theirs);
            const char* when = newer == Side::incoming ? "newer" : newer == Side::present ? "older" : "";
            const char* size = larger == Side::incoming ? "larger" : larger == Side::present ? "smaller" : "";
            const std::string key = std::string{when} + (*when != 0 && *size != 0 ? "_" : "") + size;

            return Said{"·", "twa.clash.said", word(key.empty() ? "alike" : key.c_str())};
        }
    }

    return Said{};
}

// An episode's code as the names write it: "S01E03".
std::string coded(const ClashDialog::Episode& one) {
    const auto two = [](int number) { return (number < 10 ? "0" : "") + std::to_string(number); };

    return "S" + two(one.season) + "E" + two(one.number);
}

// The `Lang` key of what Replace does: deletes the file there for good, or in a library sends it to
// the library's trash; another version that comes with the new file, or one that stands beside it
// in its folder, goes to the trash too, or, coming from outside, stays outside.
const char* replacing(const ClashDialog::Setting& setting) {
    if (setting.place != ClashDialog::Place::library) return "replace";

    switch (setting.present) {
        case ClashDialog::There::stands: return "replace_library";
        case ClashDialog::There::comes:
        case ClashDialog::There::beside: return "replace_coming";
        case ClashDialog::There::comes_from_outside: return "replace_outside";
    }

    return "replace_library";
}

}

struct ClashDialog::Held {
    Setting setting;
    Look mine;
    Look theirs;
    std::optional<bool> same;
    std::vector<std::string> taken;
    Weighing verdict;

    // The recommended choice, when there is one, and whether the window is in its second step.
    std::optional<Answer::Way> recommended;
    bool both = false;
    bool opening = true;

    std::shared_ptr<talcite::ui::Span> about;
    std::shared_ptr<talcite::ui::Column> low;
    std::shared_ptr<talcite::ui::Field> incoming;
    std::shared_ptr<talcite::ui::Field> present;
    std::shared_ptr<talcite::ui::Span> check;
    std::shared_ptr<talcite::ui::Span> keys;
    std::shared_ptr<talcite::ui::Select> rest;
    std::shared_ptr<talcite::ui::Tick> identical;

    // The buttons of the step on screen, with their choices, and the hooks of their presses, which
    // go when the step changes.
    std::vector<std::pair<std::shared_ptr<talcite::ui::Button>, std::optional<Answer::Way>>> shown;
    std::shared_ptr<talcite::ui::Button> keep;
    std::shared_ptr<talcite::ui::Button> stand;
    Hooks pressed;

    std::optional<Answer> answer;

    // The answer for a choice, with the names of the fields and the settings of the rest row.
    [[nodiscard]] Answer answered(Answer::Way way) const {
        Answer made;

        made.way = way;
        made.incoming = incoming->text();
        made.present = present->text();

        made.rest = rest ? static_cast<Answer::Rest>(rest->which().value_or(0)) : setting.rest;
        made.identical = identical ? identical->ticked() : setting.identical;

        return made;
    }

    // The word of the choice for its key in `Lang`.
    [[nodiscard]] static const char* worded(Answer::Way way) {
        switch (way) {
            case Answer::Way::replace: return "replace";
            case Answer::Way::both: return "both";
            case Answer::Way::skip: return "skip";
            case Answer::Way::abort: return "abort";
            case Answer::Way::identity: return "identity";
            case Answer::Way::trash: return "trash";
        }

        return "skip";
    }

    // What the choice will do, said in the first step for the button under the cursor; for the
    // default button the recommendation follows, when it is another choice. Replace of a track
    // warns that keeping both would leave a duplicate, unless a recommendation takes that room: the
    // sentence of Keep both says it anyway.
    void told(std::optional<Answer::Way> way) {
        const Lang& said = Lang::instance();

        if (!way) return;

        std::string text;

        switch (*way) {
            case Answer::Way::replace:
                text = said.get("clash", "about",
                                setting.copy                                                 ? "replace_copy"
                                : setting.episode && setting.present == There::beside ? "replace_beside_episode"
                                : setting.episode                                      ? "replace_episode"
                                                                                       : replacing(setting));

                if (setting.seat && (!recommended || *recommended == Answer::Way::replace)) text += " " + said.get("clash", "about", "doubled");

                break;
            case Answer::Way::both:
                if (setting.copy) {
                    text = said.get("clash", "about", "copies");

                    break;
                }

                text = filled(said.get("clash", "about",
                                       setting.seat                                          ? "both_track"
                                       : setting.episode && setting.present == There::beside ? "both_beside_episode"
                                       : setting.episode                                      ? "both_episode"
                                       : edition(incoming->text()) ? "both_edition"
                                                                   : "both"),
                              {incoming->text()});
                break;
            case Answer::Way::skip: text = said.get("clash", "about", setting.place == Place::move ? "skip_move" : "skip"); break;
            case Answer::Way::abort: text = said.get("clash", "about", "abort"); break;
            case Answer::Way::identity: text = said.get("clash", "about", "identity"); break;
            case Answer::Way::trash: text = said.get("clash", "about", setting.copy ? "trash" : "trash_episode"); break;
        }

        if (recommended && *recommended != *way) {
            const char* reason = *recommended == Answer::Way::replace && setting.place != Place::library ? "final" : "advised";

            text += " " + filled(said.get("clash", "about", reason), {said.get("clash", worded(*recommended), "text")});
        }

        about->text(text);
    }

    // Checks both names as they stand and says the worst of what is wrong with them; Keep both is
    // enabled only when nothing keeps the names from being used. The old name, when unchanged,
    // needs no check.
    void checked() {
        const Lang& said = Lang::instance();
        const std::string mine_name = incoming->text();
        const std::string their_name = present->text();
        const bool moved = their_name != theirs_original();

        std::vector<std::string> for_mine;
        std::vector<std::string> for_theirs;

        for (const std::string& one : taken) {
            const bool own = unicode::caseless(one) == unicode::caseless(theirs_original());

            if (!own || !moved) for_mine.push_back(one);

            if (!own) for_theirs.push_back(one);
        }

        if (moved) for_mine.push_back(their_name);

        for_theirs.push_back(mine_name);

        shelf::Naming coming = setting.naming;

        coming.original = mine_original();
        coming.present = false;

        shelf::Naming standing = setting.naming;

        standing.original = theirs_original();
        standing.present = true;

        const std::vector<shelf::Flaw> mine_flaws = shelf::flaws(mine_name, coming, for_mine);
        const std::vector<shelf::Flaw> their_flaws = moved ? shelf::flaws(their_name, standing, for_theirs) : std::vector<shelf::Flaw>{};

        const bool blocked = std::any_of(mine_flaws.begin(), mine_flaws.end(), shelf::blocking) ||
                             std::any_of(their_flaws.begin(), their_flaws.end(), shelf::blocking);

        // One line, so that the window keeps its size: the first flaw that blocks, otherwise the
        // first warning, the new name's before the old one's.
        std::optional<std::string> worst;
        bool stopping = false;

        for (const auto& [flaws, word, naming] : {std::tuple{&mine_flaws, "incoming", &coming}, std::tuple{&their_flaws, "present", &standing}})
            for (const shelf::Flaw one : *flaws)
                if (!worst || (shelf::blocking(one) && !stopping)) {
                    worst = said.get("clashnames", "flaw", word) + " " + flaw_said(one, *naming);
                    stopping = shelf::blocking(one);
                }

        if (!worst) {
            check->role("twa.clash.good");
            check->text(said.get("clashnames", fine_word()));
        } else {
            check->role(blocked ? "twa.clash.bad" : "twa.clash.warning");
            check->text(*worst);
        }

        if (keep) keep->enabled(!blocked);
    }

    // A flaw in words for a name of these rules.
    [[nodiscard]] std::string flaw_said(shelf::Flaw one, const shelf::Naming& naming) const {
        const Lang& said = Lang::instance();
        const std::string server = server_named(naming.layout);

        switch (one) {
            case shelf::Flaw::empty: return said.get("clashnames", "flaw", "empty");
            case shelf::Flaw::unportable: return said.get("clashnames", "flaw", "unportable");
            case shelf::Flaw::taken: return said.get("clashnames", "flaw", "taken");
            case shelf::Flaw::ending: {
                const auto ending = [](const std::string& name) { return talcite::fs::to_string(talcite::fs::from_string(name).extension()); };

                return filled(said.get("clashnames", "flaw", "ending"), {ending(naming.original), ending(naming.present ? present->text() : incoming->text())});
            }
            case shelf::Flaw::extra: return filled(said.get("clashnames", "flaw", "extra"), {server});
            case shelf::Flaw::part: return filled(said.get("clashnames", "flaw", "part"), {server});
            case shelf::Flaw::unprefixed: return filled(said.get("clashnames", "flaw", "unprefixed"), {naming.folder, server});
            case shelf::Flaw::forgetful: return said.get("clashnames", "flaw", "forgetful");
        }

        return {};
    }

    // The server a library is laid out for, by name; Jellyfin for a library without one, since its
    // rules are the strictest of those that keep versions.
    [[nodiscard]] static std::string server_named(shelf::Layout layout) {
        switch (layout) {
            case shelf::Layout::plex: return "Plex";
            case shelf::Layout::emby: return "Emby";
            case shelf::Layout::kodi: return "Kodi";
            case shelf::Layout::jellyfin:
            case shelf::Layout::neutral: return "Jellyfin";
        }

        return "Jellyfin";
    }

    // The mark of the recommended choice on its button, in the glyph of the skin the window stands
    // in; until the window stands somewhere, the buttons carry their words alone.
    void marked(const talcite::ui::Skin& look) {
        const Lang& said = Lang::instance();

        for (const auto& [button, way] : shown)
            if (way && way == recommended) button->text(talcite::utf8::encode(look.glyph("twa.clash.lead")) + " " + said.get("clash", worded(*way), "text"));
    }

    // Puts the cursor of a name before its extension, as when a name is changed in Explorer.
    static void poised(talcite::ui::Field& name) {
        const std::string text = name.text();
        const std::size_t dot = talcite::fs::to_string(talcite::fs::from_string(text).stem()).size();

        std::size_t clusters = 0;

        for (std::size_t at = 0; at < dot && at < text.size(); at = talcite::cluster_after(text, at)) ++clusters;

        name.cursor(clusters);
    }

    // Whether a name is an edition of Plex, which goes into a folder of its own.
    [[nodiscard]] bool edition(const std::string& name) const {
        return setting.naming.library && setting.naming.layout == shelf::Layout::plex && name.find("{edition-") != std::string::npos;
    }

    // What the check says of names with no flaw: free names outside a library; in a film library
    // how the servers show the two versions, by the layout and the new name; for a track, that the
    // album will hold it twice; for an episode, that Plex shows the two as its versions.
    [[nodiscard]] const char* fine_word() const {
        if (setting.seat) return "doubled";

        if (setting.episode) return "episode";

        if (!setting.naming.library || !setting.naming.film) return "free";

        if (edition(incoming->text())) return "edition";

        return setting.naming.layout == shelf::Layout::kodi ? "kodi" : "versions";
    }

    // The name of the new file as it was.
    [[nodiscard]] std::string mine_original() const { return talcite::fs::to_string(mine.name.filename()); }

    // The name of the file there as it was.
    [[nodiscard]] std::string theirs_original() const { return talcite::fs::to_string(theirs.name.filename()); }
};

// Builds the window: the sentence of the clash, the comparison with the weighing, the lower part
// (the first step), the rest row when more clashes may come, the keys, and the buttons of the first
// step. The recommendation follows from the weighing: identical, equal or worse files are skipped,
// a better one replaces, unless the other one leads on some ground too, then both stay, as they do
// for other material.
ClashDialog::ClashDialog(Setting setting, shelf::Look incoming, shelf::Look present, std::optional<bool> same, std::vector<std::string> taken)
    : Hooked<talcite::ui::Form>(setting.counter.empty() ? setting.title : setting.title + " · " + setting.counter),
      kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.setting = std::move(setting);
    kept.mine = std::move(incoming);
    kept.theirs = std::move(present);
    kept.same = same;
    kept.taken = std::move(taken);
    kept.verdict = shelf::judged(kept.mine, kept.theirs, same);

    const Setting& how = kept.setting;

    // The window recommends what keep the better would do (`kept_better`), and where that is not
    // clear but both are worth having, Keep both: two identical files are one, two apart are two,
    // and a better new one that loses on something still has its place beside the old.
    if (!how.kinds) {
        const Weighing& verdict = kept.verdict;
        const bool rival = verdict.way == Weighing::Way::better && verdict.side != Side::present && !verdict.against.empty();

        if (verdict.way == Weighing::Way::identical) kept.recommended = Answer::Way::skip;
        else if (verdict.way == Weighing::Way::apart || rival) kept.recommended = Answer::Way::both;
        else kept.recommended = kept_better(verdict);
    }

    // Where Keep both is not offered, it is not recommended either: the person decides.
    if (!how.versions && kept.recommended == Answer::Way::both) kept.recommended.reset();

    // Of two files of one episode in the library, the one asked about goes to the trash when it is
    // the same or the worse one: Skip would keep the duplicate.
    if (how.episode && how.present == There::beside && kept.recommended == Answer::Way::skip &&
        (kept.verdict.way == Weighing::Way::identical || (kept.verdict.way == Weighing::Way::better && kept.verdict.side == Side::present)))
        kept.recommended = Answer::Way::trash;

    // Of a film and its copy in the library, an identical copy is best in the trash; otherwise the
    // person decides.
    if (how.copy) {
        if (kept.verdict.way == Weighing::Way::identical) kept.recommended = Answer::Way::trash;
        else kept.recommended.reset();
    }

    // The sentence of the clash: another version of a film, there, coming with the new file or
    // standing beside it in its folder, a track at the seat the album already fills, an episode the
    // season already holds (and why Keep both is dim, when it is), or a name taken.
    const char* versioned = how.copy                        ? "copy"
                            : how.present == There::stands ? "version"
                            : how.present == There::beside ? "beside"
                                                           : "coming";

    std::string sentence =
        how.seat ? filled(said.get("clash", "lead", "track"), {std::to_string(how.seat->number), std::to_string(how.seat->disc), kept.theirs_original()})
        : how.episode && how.present == There::beside
            ? filled(said.get("clash", "lead", "beside_episode"), {how.target, coded(*how.episode), kept.theirs_original()})
        : how.episode ? filled(said.get("clash", "lead", "episode"), {coded(*how.episode), kept.theirs_original()})
        : how.copy ? filled(said.get("clash", "lead", versioned), {how.target})
        : how.place == Place::library && how.naming.film ? filled(said.get("clash", "lead", versioned), {how.target, kept.theirs_original()})
                                                         : filled(said.get("clash", "lead", kept.theirs.folder ? "folder" : "file"), {how.target, kept.theirs_original()});

    if (how.episode && !how.versions) sentence += " " + filled(said.get("clash", "about", "no_versions"), {Held::server_named(how.naming.layout)});

    const auto lead = std::make_shared<talcite::ui::Span>(sentence);

    lead->wrapped(true);
    body()->children().add(lead);

    Said verdict = how.kinds ? Said{"·", "twa.clash.said", said.get("clash", "verdict", "kinds")} : verdict_said(kept.verdict, kept.mine, kept.theirs, how.place, how.present == There::beside);

    // The other side is the file there, or the version that comes with the new file, from where it
    // comes. Two files that stand in one folder both stand in the library: this file and the other.
    const bool beside = how.present == There::beside;
    const bool coming = how.present != There::stands && !beside;

    const std::string where = coming                                   ? filled(said.get("clash", "from"), {how.present_from})
                              : beside || how.place == Place::library ? said.get("clash", "shelved")
                                                                      : filled(said.get("clash", "in"), {how.target});

    // A film and its copy in the library: this copy and the other one, each in its folder.
    if (how.copy)
        body()->children().add(std::make_shared<Ledger>(said.get("clash", "this_copy"), filled(said.get("clash", "in"), {how.source}),
                                                        said.get("clash", "other_copy"), filled(said.get("clash", "in"), {how.present_from}),
                                                        lines_of(kept.mine, kept.theirs, same, how.kinds), std::move(verdict)));
    else
        body()->children().add(std::make_shared<Ledger>(said.get("clash", beside ? "this_file" : "incoming"),
                                                        beside ? said.get("clash", "shelved") : filled(said.get("clash", "from"), {how.source}),
                                                        said.get("clash", beside ? "other_file" : coming ? "coming" : "present"), where,
                                                        lines_of(kept.mine, kept.theirs, same, how.kinds), std::move(verdict)));
    body()->children().add(std::make_shared<talcite::ui::Blank>(talcite::ui::Size{0, 1}));

    // The lower part: one height for both steps.
    kept.low = std::make_shared<talcite::ui::Column>();

    const auto room = std::make_shared<talcite::ui::Box>([](talcite::ui::Size given) { return talcite::ui::Size{given.wide, std::min(given.high, lower)}; });

    room->children().add(kept.low);
    body()->children().add(room);

    kept.about = std::make_shared<talcite::ui::Status>();
    kept.about->wrapped(true);
    kept.check = std::make_shared<talcite::ui::Status>();
    kept.incoming = std::make_shared<talcite::ui::Field>(widest, how.proposed);
    kept.present = std::make_shared<talcite::ui::Field>(widest, kept.theirs_original());

    // The row of the rest starts from what the job holds now, so a choice made at an earlier clash
    // stands until the person changes it.
    if (how.more) {
        const auto line = std::make_shared<talcite::ui::Row>(1);

        // In a library the rest is the rest of the album, counted; its identical files the plan
        // already leaves out, so there is nothing to tick about them.
        const bool album = how.place == Place::library;

        line->children().add(std::make_shared<talcite::ui::Span>(
            album ? filled(said.get("clash", "rest", how.episode ? "series" : "album"), {std::to_string(how.remaining)}) : said.get("clash", "rest", "text")));

        kept.rest = std::make_shared<talcite::ui::Select>(
            std::vector<std::string>{said.get("clash", "rest", "ask"), said.get("clash", "rest", "same"), said.get("clash", "rest", "better")},
            static_cast<std::size_t>(how.rest));
        line->children().add(kept.rest);

        if (!album) {
            kept.identical = ticked(said, "clash", "identical", how.identical);
            line->children().add(kept.identical);
        }

        body()->children().add(line);
    }

    kept.keys = std::make_shared<HintStatus>();
    body()->children().add(kept.keys);

    choices();

    // The first focus inside goes to the button Enter stands on, not to the first stop in the
    // window (the rest row). The window stands in its screen by then, so the recommended button
    // gets its mark in that screen's skin.
    keep(on<talcite::ui::FocusEvent>([this](talcite::ui::FocusEvent&) {
        Held& held = *kept_;

        if (!held.opening) return false;

        talcite::ui::Root* top = root();
        talcite::ui::Node* now = top != nullptr ? top->focused_node() : nullptr;

        if (now != nullptr && now != this) {
            held.opening = false;

            if (!held.both) held.marked(skin());

            if (held.stand && now != held.stand.get()) held.stand->focus();
        }

        return false;
    }));

    // The names are checked as they are typed or pasted.
    for (const auto& field : {kept.incoming, kept.present}) {
        keep(field->on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent&) {
            kept_->checked();

            return false;
        }));
        keep(field->on<talcite::ui::PasteEvent>([this](talcite::ui::PasteEvent&) {
            kept_->checked();

            return false;
        }));
    }

    // Enter in a name is Keep both, as Enter in the field of any other window of ours is its OK; a
    // blocked name keeps the button dimmed, and then Enter does nothing.
    keep(on<talcite::ui::SubmitEvent>([this](talcite::ui::SubmitEvent&) {
        Held& held = *kept_;

        if (held.both && held.keep && held.keep->enabled()) held.keep->pick();

        return true;
    }));

    // Esc: in a changed field of the second step, the field's proposal comes back, with the cursor
    // before the extension; elsewhere in the second step, Back; in the first step, the window
    // closes without an answer (Abort, or no decision in a library).
    keep(on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::escape) return false;

        Held& held = *kept_;
        talcite::ui::Root* top = root();
        talcite::ui::Node* now = top != nullptr ? top->focused_node() : nullptr;

        if (held.both) {
            const std::string mine = held.setting.proposed;
            const std::string theirs = held.theirs_original();

            if (now == held.incoming.get() && held.incoming->text() != mine) {
                held.incoming->text(mine);
                Held::poised(*held.incoming);
                held.checked();

                return true;
            }

            if (now == held.present.get() && held.present->text() != theirs) {
                held.present->text(theirs);
                Held::poised(*held.present);
                held.checked();

                return true;
            }

            choices();

            if (held.stand) held.stand->focus();

            return true;
        }

        const auto self = shared_from_this();

        close();

        return true;
    }));

    keep(helpful(*this, "clash"));
}

ClashDialog::~ClashDialog() = default;

// The first step: the sentence of the choice under the cursor in the lower part, and the choices as
// buttons, the recommended one marked. Replace is missing between a file and a folder, Abort in a
// library, where the window closes without a decision instead. A press answers, and Keep both…
// opens the second step.
void ClashDialog::choices() {
    Held& held = *kept_;
    const Lang& said = Lang::instance();

    held.both = false;
    held.pressed.clear();
    held.shown.clear();
    held.keep.reset();
    held.stand.reset();
    buttons().clear();

    held.low->children().clear();
    held.low->children().add(held.about);

    std::vector<Answer::Way> ways;

    // A film and its copy in the library: To the trash, Replace, Keep both, Skip; two files of one
    // episode in the library the same, and What is it… after them.
    if (held.setting.copy || (held.setting.episode && held.setting.present == There::beside)) ways.push_back(Answer::Way::trash);

    if (!held.setting.kinds) ways.push_back(Answer::Way::replace);

    ways.push_back(Answer::Way::both);
    ways.push_back(Answer::Way::skip);

    if (!held.setting.copy) ways.push_back(held.setting.place == Place::library ? Answer::Way::identity : Answer::Way::abort);

    // Enter stands on the recommendation when it can be undone, otherwise on Skip.
    const bool final = held.recommended == Answer::Way::replace && held.setting.place != Place::library;
    const Answer::Way standing = held.recommended && !final ? *held.recommended : Answer::Way::skip;

    for (const Answer::Way way : ways) {
        const auto made = buttoned_as(*this, "clash", held.setting.copy && way == Answer::Way::both ? "copies" : Held::worded(way));

        if (way == Answer::Way::both && !held.setting.versions) made->enabled(false);

        if (way == Answer::Way::replace && held.setting.copy && !held.setting.swappable) made->enabled(false);

        if (way == standing) held.stand = made;

        held.shown.emplace_back(made, way);

        held.pressed.push_back(made->on<talcite::ui::FocusEvent>([this, way](talcite::ui::FocusEvent&) {
            kept_->told(way);

            return false;
        }));
        held.pressed.push_back(made->on<talcite::ui::PickEvent>([this, way](talcite::ui::PickEvent&) {
            chosen(way);

            return true;
        }));
    }

    if (root() != nullptr) held.marked(skin());

    held.keys->text(filled(said.get("clash", "keys", "first"),
                           {said.get("clash", "keys", held.setting.place == Place::library ? "undecided" : "abort")}));

    held.told(standing);
}

// The second step: the names of both files as fields, the line of their check, and Keep both and
// Back. The cursor stands in the new name before its extension (`Held::poised`).
void ClashDialog::names() {
    Held& held = *kept_;
    const Lang& said = Lang::instance();

    held.both = true;
    held.pressed.clear();
    held.shown.clear();
    buttons().clear();

    held.low->children().clear();

    for (const auto& [word, field] : {std::pair{"incoming", held.incoming}, std::pair{"present", held.present}}) {
        const auto line = std::make_shared<talcite::ui::Row>(1);
        const auto box = std::make_shared<talcite::ui::Box>(talcite::ui::Size{12, 1});

        box->children().add(std::make_shared<talcite::ui::Span>(said.get("clashnames", word)));
        line->children().add(box);
        line->children().add(field);
        held.low->children().add(line);
    }

    held.low->children().add(held.check);

    held.keep = buttoned_as(*this, "clashnames", "keep");
    held.stand = buttoned_as(*this, "clashnames", "back");

    held.keep->primary(true);

    held.pressed.push_back(held.keep->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto self = shared_from_this();

        kept_->answer = kept_->answered(Answer::Way::both);

        close();

        return true;
    }));
    held.pressed.push_back(held.stand->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        choices();

        if (kept_->stand) kept_->stand->focus();

        return true;
    }));

    held.keys->text(said.get("clashnames", "keys"));
    held.checked();

    held.incoming->focus();

    Held::poised(*held.incoming);
}

// A choice closes the window with its answer; Keep both… opens the second step instead, except for
// a film and its copy, where both stay under the names they have.
void ClashDialog::chosen(Answer::Way way) {
    if (way == Answer::Way::both && !kept_->setting.copy) {
        names();

        return;
    }

    const auto self = shared_from_this();

    kept_->answer = kept_->answered(way);

    close();
}

// The person's answer, or nothing when the window closed without one (Esc in the first step).
std::optional<ClashDialog::Answer> ClashDialog::answer() const { return kept_->answer; }

// What keep the better makes of a weighing: Skip when the two are equal or the file already there
// is better, Replace when the new one is better and the old one leads on nothing; nothing when it
// is not clear, and the person is asked. Copying, the clashes of an album and this window go by it
// alike.
std::optional<ClashDialog::Answer::Way> ClashDialog::kept_better(const shelf::Weighing& weighing) {
    switch (weighing.way) {
        case shelf::Weighing::Way::equal: return Answer::Way::skip;
        case shelf::Weighing::Way::better:
            if (weighing.side == shelf::Side::present) return Answer::Way::skip;

            if (weighing.against.empty()) return Answer::Way::replace;

            return std::nullopt;
        case shelf::Weighing::Way::identical:
        case shelf::Weighing::Way::apart:
        case shelf::Weighing::Way::facts: return std::nullopt;
    }

    return std::nullopt;
}

}
