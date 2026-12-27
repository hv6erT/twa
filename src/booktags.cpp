#include "booktags.hpp"

#include <algorithm>
#include <array>
#include <initializer_list>
#include <map>
#include <regex>
#include <utility>
#include <variant>

#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "epubs.hpp"
#include "item.hpp"
#include "said.hpp"

// The tags of the recordings of a book and the packages of its EPUB files against the book as it is
// named: what they say otherwise, and the steps that write it. A server that reads neither names
// nor descriptions beside a book (Plex, Jellyfin for recordings, Kavita) knows it by these alone.

namespace twa {

namespace {

// The fields tags of sound hold a book in, by the scheme of a file: the artist of the album is the
// author and the composer the narrator, as Audiobookshelf and the agents of Plex read them; the
// series and the volume go into fields of their own names.
struct Keys {
    std::vector<std::string_view> title;
    std::vector<std::string_view> author;
    std::vector<std::string_view> artist;
    std::vector<std::string_view> narrator;
    std::vector<std::string_view> year;
    std::vector<std::string_view> number;
    std::string_view series;
    std::string_view volume;
};

const Keys id3_keys{{"TALB"}, {"TPE2"}, {"TPE1"}, {"TCOM"}, {"TDRC", "TYER"}, {"TRCK"}, "TXXX:SERIES", "TXXX:SERIES-PART"};
const Keys itunes_keys{{"\xC2\xA9" "alb"}, {"aART"}, {"\xC2\xA9" "ART"}, {"\xC2\xA9wrt"}, {"\xC2\xA9" "day"}, {"trkn"}, "----:com.apple.iTunes:SERIES", "----:com.apple.iTunes:SERIES-PART"};
const Keys vorbis_keys{{"ALBUM"}, {"ALBUMARTIST", "ALBUM ARTIST"}, {"ARTIST"}, {"COMPOSER"}, {"DATE", "YEAR"}, {"TRACKNUMBER"}, "SERIES", "SERIES-PART"};

// The names fields of their own give the narrator, without the namespace of the scheme.
constexpr std::array<std::string_view, 6> reader_names{"narrator", "narratedby", "narrated by", "reader", "lektor", "\xC2\xA9nrt"};

// How wide the column of what files say now is at most; what is longer goes past it.
constexpr int widest_was = 28;

// The scheme of the tags of the file `name` that twa writes, or none for a file it writes none in.
std::optional<tal::meta::Scheme> scheme_of(std::string_view name) {
    static const std::map<std::string, tal::meta::Scheme, std::less<>> schemes{{"mp3", tal::meta::Scheme::id3v2},    {"m4a", tal::meta::Scheme::itunes},  {"m4b", tal::meta::Scheme::itunes}, {"flac", tal::meta::Scheme::vorbis},
                                                                               {"ogg", tal::meta::Scheme::vorbis}, {"oga", tal::meta::Scheme::vorbis}, {"opus", tal::meta::Scheme::vorbis}};
    const auto found = schemes.find(tal::text::lowered(tal::Path{std::string{name}}.extension()));

    return found != schemes.end() ? std::optional<tal::meta::Scheme>{found->second} : std::nullopt;
}

// The keys of the fields in `scheme`.
const Keys& keys_of(tal::meta::Scheme scheme) { return scheme == tal::meta::Scheme::id3v2 ? id3_keys : scheme == tal::meta::Scheme::itunes ? itunes_keys : vorbis_keys; }

// `key` in small letters without the namespace of a field of its own name ("TXXX:", "----:…:").
std::string bare(std::string_view key) {
    std::string made = tal::text::lowered(key);
    const std::size_t colon = made.starts_with("txxx:") || made.starts_with("----:") ? made.rfind(':') + 1 : 0;

    return made.substr(colon);
}

// The value of `field` as the file writes it.
std::string written_in(const tal::meta::Field& field) {
    if (const auto* text = std::get_if<std::string>(&field.value)) return *text;

    return std::to_string(std::get<std::int64_t>(field.value));
}

// A field of a file: the key it has there, and all its values, none when the file has none.
struct Kept {
    std::string key;
    std::vector<std::string> values;

    // Its first value, or empty.
    [[nodiscard]] std::string first() const { return values.empty() ? std::string{} : values.front(); }
};

// The field of `told` in `scheme` whose key `fits`, of several the one that comes first.
template <typename Fits>
Kept kept_by(const tal::meta::Description& told, tal::meta::Scheme scheme, Fits fits) {
    Kept made;

    for (const tal::meta::Field& one : told.fields) {
        if (one.scheme != scheme || (made.key.empty() ? !fits(one.key) : one.key != made.key)) continue;

        made.key = one.key;
        made.values.push_back(written_in(one));
    }

    return made;
}

// The field of `told` in `scheme` under the first of `keys` it has, in any case of letters.
Kept kept_under(const tal::meta::Description& told, tal::meta::Scheme scheme, const std::vector<std::string_view>& keys) {
    for (const std::string_view key : keys)
        if (Kept made = kept_by(told, scheme, [key](const std::string& one) { return tal::text::lowered(one) == tal::text::lowered(key); }); !made.values.empty()) return made;

    return {};
}

// The field of `told` in `scheme` with a name of its own, `name`, whatever its namespace.
Kept kept_named(const tal::meta::Description& told, tal::meta::Scheme scheme, std::string_view name) {
    return kept_by(told, scheme, [name](const std::string& one) { return bare(one) == name; });
}

// The field of its own that names the narrator, or none.
Kept reader_kept(const tal::meta::Description& told, tal::meta::Scheme scheme) {
    for (const std::string_view name : reader_names)
        if (Kept made = kept_named(told, scheme, name); !made.values.empty()) return made;

    return {};
}

// The whole number at the start of `text`, or none for nought and for no number.
std::optional<int> leading_number(const std::string& text) {
    static const std::regex digits{R"(^\s*0*([1-9]\d{0,8})(?!\d).*$)"};
    std::smatch found;

    return std::regex_match(text, found, digits) ? std::optional<int>{std::stoi(found.str(1))} : std::nullopt;
}

// The year of the date `text` ("1886-01-01"), or none.
std::optional<int> year_of(const std::string& text, int now) {
    static const std::regex date{R"(^\s*(\d{4})(?!\d).*$)"};
    std::smatch found;

    if (!std::regex_match(text, found, date)) return std::nullopt;

    const int made = std::stoi(found.str(1));

    return made > 0 && made <= now ? std::optional<int>{made} : std::nullopt;
}

// The steps of a file that write its tags, gathered field by field with what they were.
class Tagging {
public:
    Tagging(const tal::meta::Description& told, tal::meta::Scheme scheme, const tal::Path& where) : told_(told), scheme_(scheme), trace_{Operation::Deed::altered, where, where, {}, {}, {}} {}

    // The field of the vocabulary `into`, under one of `keys` in the file, takes `value`. One of
    // many values, or under another key than the one it is written by, goes by its key, so that
    // taken back it is what it was.
    void say(std::optional<std::string> tal::meta::Edit::* into, const std::vector<std::string_view>& keys, const std::string& value) {
        const Kept held = kept_under(told_, scheme_, keys);
        const bool other = !held.key.empty() && tal::text::lowered(held.key) != tal::text::lowered(keys.front()) && scheme_ == tal::meta::Scheme::vorbis;
        const bool many = held.values.size() > 1 && held.key != "aART";

        after_.*into = value;
        before_.*into = other || many ? std::string{} : held.first();

        if (other) change(held, {});
        else if (many) change(held, {value});
    }

    // The field `held`, or one of the key `key` when the file has none, takes `value`; empty, it
    // goes.
    void name(Kept held, std::string_view key, const std::string& value) {
        if (held.key.empty()) held.key = std::string{key};

        change(held, value.empty() ? std::vector<std::string>{} : std::vector<std::string>{value});
    }

    // The part takes the numbers `numbers` it has not.
    void number(const Numbered& numbers) {
        after_.track = static_cast<std::uint32_t>(*numbers.number);
        before_.track = 0;

        if (!numbers.disc) return;

        after_.disc = static_cast<std::uint32_t>(*numbers.disc);
        before_.disc = 0;
    }

    // The step of it all.
    [[nodiscard]] Operation::Trace made() {
        if (after_ != tal::meta::Edit{}) {
            trace_.before.tags = before_;
            trace_.after.tags = after_;
        }

        if (!fields_after_.empty()) {
            trace_.before.fields = fields_before_;
            trace_.after.fields = fields_after_;
        }

        return trace_;
    }

private:
    // The field `held` changed to `values` by its key.
    void change(const Kept& held, const std::vector<std::string>& values) {
        tal::meta::Change was{scheme_, held.key, {}};
        tal::meta::Change is{scheme_, held.key, {}};

        for (const std::string& one : held.values) was.values.emplace_back(one);

        for (const std::string& one : values) is.values.emplace_back(one);

        fields_before_.push_back(std::move(was));
        fields_after_.push_back(std::move(is));
    }

    const tal::meta::Description& told_;
    tal::meta::Scheme scheme_;
    Operation::Trace trace_;
    tal::meta::Edit before_;
    tal::meta::Edit after_;
    std::vector<tal::meta::Change> fields_before_;
    std::vector<tal::meta::Change> fields_after_;
};

}

// Whether twa writes tags in the file `name`: MP3, M4B and M4A, FLAC, Ogg Vorbis and Opus.
bool takes_tags(std::string_view name) { return scheme_of(name).has_value(); }

// What the tags `told` of the recording `name` say of its book, word for word as the file has them;
// the year of their date bounded by `now`.
BookTags book_tags(std::string_view name, const tal::meta::Description& told, int now) {
    const std::optional<tal::meta::Scheme> scheme = scheme_of(name);
    BookTags made;

    if (!scheme) return made;

    const Keys& keys = keys_of(*scheme);
    const auto text = [&told, scheme](const std::vector<std::string_view>& under) { return kept_under(told, *scheme, under).first(); };

    made.title = text(keys.title);
    made.author = text(keys.author);
    made.artist = text(keys.artist);
    made.narrator = text(keys.narrator);
    made.reader = reader_kept(told, *scheme).first();
    made.series = kept_named(told, *scheme, "series").first();
    made.volume = kept_named(told, *scheme, "series-part").first();
    made.year = year_of(text(keys.year), now);
    made.numbered = leading_number(text(keys.number)).has_value();

    return made;
}

// What the package `one` of an EPUB says of its book; `sealed` when it cannot be written otherwise.
BookTags book_tags(const BookPackage& one, bool sealed) {
    BookTags made;

    made.title = one.title;
    made.author = one.author;
    made.series = one.series;
    made.volume = one.volume;
    made.package = true;
    made.sealed = sealed;

    return made;
}

// `all`, a file each, with the files that say the same counted together, in the order they come.
std::vector<BookTags> counted_tags(std::vector<BookTags> all) {
    std::vector<BookTags> made;

    for (BookTags& one : all) {
        const auto same = std::find_if(made.begin(), made.end(), [&one](BookTags other) {
            other.files = one.files;

            return other == one;
        });

        if (same != made.end()) same->files += one.files;
        else made.push_back(std::move(one));
    }

    return made;
}

// What a file whose tags say `held` is to say otherwise of the book `as`: only what the book is
// known by; the artist of a part only where there is none or he is the author written otherwise; a
// narrator who stands for many (`said::books::ensemble`) is no name. What servers read from an EPUB
// is its title, its authors and its series, and its date is of its edition, so it stays.
std::vector<BookChange> changes_of(const BookTags& held, const Book& as) {
    std::vector<BookChange> made;
    const auto differ = [&made](BookField field, const std::string& was, const std::string& is) {
        if (!is.empty() && was != is) made.push_back(BookChange{field, was, is});
    };
    const bool named = as.narrator != said::books::ensemble();

    differ(BookField::title, held.title, as.title);
    differ(BookField::author, held.author, as.author);

    if (!held.package) {
        if (held.artist.empty() || author_key(held.artist) == author_key(as.author)) differ(BookField::artist, held.artist, as.author);

        if (named && narrator_tidied(held.narrator) != as.narrator) differ(BookField::narrator, held.narrator, as.narrator);

        if (named && !held.reader.empty() && narrator_tidied(held.reader) != as.narrator) differ(BookField::reader, held.reader, as.narrator);
    }

    if (!as.series.empty()) {
        differ(BookField::series, held.series, as.series);

        if (volume_tidied(held.volume) != as.volume && (!as.volume.empty() || held.series != as.series)) made.push_back(BookChange{BookField::volume, held.volume, as.volume});
    }

    if (held.package) return made;

    if (as.year && held.year != as.year) made.push_back(BookChange{BookField::year, held.year ? std::to_string(*held.year) : std::string{}, std::to_string(*as.year)});

    if (!held.numbered) made.push_back(BookChange{BookField::number, {}, {}});

    return made;
}

// What the files of a book, whose tags say `held`, are to say otherwise of `as` (`changes_of`):
// each field once, with what most of the files that change it say now, how many files change, and
// how many of an EPUB cannot.
BookChanges book_changes(const std::vector<BookTags>& held, const Book& as) {
    BookChanges made;
    std::map<BookField, std::pair<BookChange, std::size_t>> fields;

    for (const BookTags& one : held) {
        const std::vector<BookChange> changes = changes_of(one, as);

        if (changes.empty()) continue;

        if (one.sealed) {
            made.sealed += one.files;

            continue;
        }

        made.files += one.files;

        for (const BookChange& change : changes) {
            auto& [kept, many] = fields[change.field];

            if (one.files > many) {
                kept = change;
                many = one.files;
            }
        }
    }

    for (const auto& [field, one] : fields) made.fields.push_back(one.first);

    return made;
}

// What the field `one` is called.
std::string field_said(BookField one) {
    switch (one) {
        case BookField::title: return said::books::field::title();
        case BookField::author: return said::books::field::author();
        case BookField::artist: return said::books::field::artist();
        case BookField::narrator: return said::books::field::narrator();
        case BookField::reader: return said::books::field::reader();
        case BookField::series: return said::books::field::series();
        case BookField::volume: return said::books::field::volume();
        case BookField::year: return said::books::field::year();
        case BookField::number: return said::books::field::number();
    }

    return {};
}

// `changes` a line each, in columns: the field, what it says now ("—" for nothing) and what it is
// to say, with where each begins and ends in the line, to be marked.
std::vector<ChangeSaid> changes_laid(const std::vector<FieldChange>& changes) {
    const std::string none = "—";
    std::vector<ChangeSaid> made;
    int widest = 0;
    int was_widest = 0;
    const auto said_or_none = [&none](const std::string& text) { return text.empty() ? none : text; };
    const auto padded = [](std::string& text, int wide) { text.append(static_cast<std::size_t>(std::max(wide - tal::text::width(text), 0)), ' '); };

    for (const FieldChange& one : changes) {
        widest = std::max(widest, tal::text::width(one.field));
        was_widest = std::max(was_widest, std::min(tal::text::width(said_or_none(one.was)), widest_was));
    }

    for (const FieldChange& one : changes) {
        ChangeSaid line{one.field};
        std::string was = said_or_none(one.was);

        line.field_end = line.text.size();
        padded(line.text, widest);
        line.text += "  ";
        line.was = line.text.size();
        line.was_end = line.was + was.size();
        padded(was, was_widest);
        line.text += was + "  → ";
        line.as = line.text.size();
        line.text += said_or_none(one.as);
        made.push_back(std::move(line));
    }

    return made;
}

// The changes of a book `changes` a line each (`changes_laid`).
std::vector<ChangeSaid> changes_said(const BookChanges& changes) {
    std::vector<FieldChange> made;

    for (const BookChange& one : changes.fields) made.push_back(FieldChange{field_said(one.field), one.was, one.field == BookField::number ? said::books::numbers() : one.as});

    return changes_laid(made);
}

// The numbers the place `place` in the library gives a part of a recording: that before " - " in
// its name ("07 - Rozdział 7.mp3"), and that of the folder of its disc.
Numbered numbered_so(const std::string& place) {
    static const std::regex part{R"(^0*([1-9]\d{0,3})(?: - .*)?$)"};
    static const std::regex disc{R"(^Disc ([1-9]\d{0,3})$)"};
    const tal::Path where{place};
    const std::string stem{where.stem()};
    const std::string folder{where.parent().name()};
    Numbered made;
    std::smatch found;

    if (std::regex_match(stem, found, part)) made.number = std::stoi(found.str(1));

    if (std::regex_match(folder, found, disc)) made.disc = std::stoi(found.str(1));

    return made;
}

// The step that makes the tags `told` of the recording `where` say the book `as`, with `numbers`
// where it has none; none when they say it, or twa writes no tags in it.
std::optional<Operation::Trace> tagging_of(const tal::Path& where, const tal::meta::Description& told, const Book& as, Numbered numbers, int now) {
    const std::optional<tal::meta::Scheme> scheme = scheme_of(where.name());

    if (!scheme) return std::nullopt;

    const Keys& keys = keys_of(*scheme);
    BookTags held = book_tags(where.name(), told, now);

    held.numbered = held.numbered || !numbers.number;

    const std::vector<BookChange> changes = changes_of(held, as);

    if (changes.empty()) return std::nullopt;

    Tagging made{told, *scheme, where};

    for (const BookChange& one : changes) {
        switch (one.field) {
            case BookField::title: made.say(&tal::meta::Edit::album, keys.title, one.as); break;
            case BookField::author: made.say(&tal::meta::Edit::album_artist, keys.author, one.as); break;
            case BookField::artist: made.say(&tal::meta::Edit::artist, keys.artist, one.as); break;
            case BookField::narrator: made.say(&tal::meta::Edit::composer, keys.narrator, one.as); break;
            case BookField::year: made.say(&tal::meta::Edit::date, keys.year, one.as); break;
            case BookField::reader: made.name(reader_kept(told, *scheme), {}, one.as); break;
            case BookField::series: made.name(kept_named(told, *scheme, "series"), keys.series, one.as); break;
            case BookField::volume: made.name(kept_named(told, *scheme, "series-part"), keys.volume, one.as); break;
            case BookField::number: made.number(numbers); break;
        }
    }

    return made.made();
}

// The steps that make the files `inside` of a book, each with its place in the library, say the
// book `as`: the tags of its recordings, their numbers from their places when it has many, and the
// packages of its EPUB files that are not sealed (where their files go in the trash is still to be
// said, `keep_packages`). A file that cannot be read is passed.
tal::Task<std::vector<Operation::Trace>> book_tagging(tal::Port<tal::fs::Files> files, std::vector<std::pair<tal::Path, std::string>> inside, Book as, int now) {
    std::vector<Operation::Trace> made;
    const auto parts = std::count_if(inside.begin(), inside.end(), [](const auto& one) { return spoken(one.first.name()); });

    for (const auto& [where, place] : inside) {
        if (takes_tags(where.name())) {
            try {
                const tal::meta::Description told = co_await tal::meta::described(where, files);

                if (std::optional<Operation::Trace> step = tagging_of(where, told, as, parts > 1 ? numbered_so(place) : Numbered{}, now)) made.push_back(std::move(*step));
            } catch (const tal::Trouble&) {
            }
        } else if (tal::text::lowered(where.extension()) == "epub") {
            const std::optional<Epub> opened = co_await epub_opened(files, where, now);

            if (!opened || opened->sealed) continue;

            const BookPackage was = package_of(*opened);
            const std::vector<BookChange> changes = changes_of(book_tags(was, false), as);

            if (changes.empty()) continue;

            BookPackage is = was;

            for (const BookChange& one : changes) (one.field == BookField::title ? is.title : one.field == BookField::author ? is.author : one.field == BookField::series ? is.series : is.volume) = one.as;

            Operation::Trace step{Operation::Deed::altered, where, where, {}, {}, {}};

            step.before.package = was;
            step.after.package = is;
            made.push_back(std::move(step));
        }
    }

    co_return made;
}

// Gives each EPUB the `steps` write anew its places in the trash of the library at `root`, at the
// moment of `clock`, none among those `taken`: of the file it was, and of the new one until it
// takes its place.
void keep_packages(std::vector<Operation::Trace>& steps, const tal::Path& root, const tal::Port<tal::Clock>& clock, std::set<std::string>& taken) {
    for (Operation::Trace& one : steps) {
        if (!one.before.package || !one.after.package) continue;

        const auto free = [&](const std::string& stem) {
            const std::string ending = "." + std::string{one.from.extension()};
            tal::Path made = put_aside(root, stem + ending, clock);

            for (int number = 2; !taken.insert(made.text()).second; ++number) made = put_aside(root, stem + " (" + std::to_string(number) + ")" + ending, clock);

            return made;
        };

        one.before.package->kept = free(std::string{one.from.stem()});
        one.after.package->kept = free("rewritten-" + std::string{one.from.stem()});
    }
}

}
