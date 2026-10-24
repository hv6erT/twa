#include "twa/nfo.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <ctime>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "text.hpp"
#include "titles.hpp"
#include "twa/codecs.hpp"


namespace twa::shelf {

using talcite::xml::Document;
using talcite::xml::Node;

// The document is a talcite tree (`xml::Document`), and the seam given to the constructor turns the
// bytes on disk into it; neither pugixml nor any other library is named here. twa does not know the
// parser: it knows the tree and the handle through which it gets it. Whoever assembles the program
// chooses the provider.
struct Nfo::Held {
    codecs::Xml codec;
    Document document;
    bool refused = false;
    std::optional<int> aimed;
};

namespace {

// The tag of a trait depends on the kind in a single place: Kodi calls an album's plot "review" and
// an album's premiere "releasedate". Two rows of exceptions make a table here, not a column in the
// model.
std::string_view tagged(const Rule& rule, Kind kind) {
    if (kind == Kind::album && rule.trait == Trait::plot) return "review";
    if (kind == Kind::album && rule.trait == Trait::premiered) return "releasedate";

    return rule.tag;
}

// Old Jellyfin files carry the identifiers as separate elements, without uniqueid.
constexpr std::array<std::pair<std::string_view, std::string_view>, 3> aged{{
    {"tmdbid", "tmdb"}, {"imdbid", "imdb"}, {"tvdbid", "tvdb"}}};

// Kodi wants one default identifier; we take the first present in this order, or, when none is,
// the first in the map.
constexpr std::array<std::string_view, 6> preferred{"tmdb",           "imdb",
                                                    "tvdb",           "musicbrainzalbum",
                                                    "musicbrainzreleasegroup", "tvmaze"};

constexpr std::string_view signature = "Twilight Archivist";

// The kind whose NFO root element has this name, or nothing for a root twa does not know.
std::optional<Kind> kinded(std::string_view root) {
    for (const Kind kind : {Kind::movie, Kind::series, Kind::season, Kind::episode, Kind::album,
                            Kind::track, Kind::book, Kind::cycle}) {
        const Nature& one = nature(kind);

        if (!one.root.empty() && one.root == root) return kind;
    }

    return std::nullopt;
}

// The text of the named child, empty when there is no such child.
std::string texted(const Node& node, std::string_view name) {
    const Node* found = talcite::xml::child(node, name);

    return found == nullptr ? std::string{} : talcite::xml::text(*found);
}

// A new element with the name and, unless it is empty, the text.
Node element(std::string name, std::string text = {}) {
    Node made;

    made.name = std::move(name);

    if (!text.empty()) talcite::xml::text(made, std::move(text));

    return made;
}

// --- Reading ---------------------------------------------------------------------------------

// One trait from the document, read in the form its type gives. A value that cannot be read (a bad
// number, a bad date, an actor without a name) is skipped, not reported: someone else wrote the
// file, and reading must return what it can rather than refuse the whole because of one line.
std::optional<Value> gathered(Node& root, const Rule& rule, Kind kind) {
    const std::string_view tag = tagged(rule, kind);
    const std::vector<Node*> all = talcite::xml::children(root, tag);

    if (all.empty() && rule.trait == Trait::ids) {
        std::map<std::string, std::string> made;

        for (const auto& [old, type] : aged)
            if (const std::string said = texted(root, old); !said.empty())
                made.try_emplace(std::string{type}, said);

        if (made.empty()) return std::nullopt;

        return Value{std::move(made)};
    }

    if (all.empty()) return std::nullopt;

    const Node& first = *all.front();

    if (rule.holds<std::string>()) {
        const std::string said = rule.trait == Trait::collection && talcite::xml::child(first, "name") != nullptr
                                     ? texted(first, "name")
                                     : talcite::xml::text(first);

        if (said.empty()) return std::nullopt;

        return Value{said};
    }

    if (rule.holds<bool>()) {
        const std::string said = talcite::xml::text(first);

        return Value{said == "true" || said == "1" || said == "yes"};
    }

    if (rule.holds<std::chrono::minutes>()) {
        const std::optional<int> got = counted(talcite::xml::text(first));

        if (!got || *got < 0) return std::nullopt;

        return Value{std::chrono::minutes{*got}};
    }

    if (rule.holds<std::chrono::year_month_day>()) {
        const std::optional<std::chrono::year_month_day> got = undated(talcite::xml::text(first));

        if (!got) return std::nullopt;

        return Value{*got};
    }

    if (rule.holds<std::vector<std::string>>()) {
        std::vector<std::string> made;

        for (const Node* one : all)
            if (const std::string said = talcite::xml::text(*one); !said.empty()) made.push_back(said);

        if (made.empty()) return std::nullopt;

        return Value{std::move(made)};
    }

    if (rule.holds<std::vector<Actor>>()) {
        std::vector<Actor> made;

        for (const Node* one : all) {
            Actor actor{texted(*one, "name"), texted(*one, "role"), texted(*one, "thumb")};

            if (!actor.name.empty()) made.push_back(std::move(actor));
        }

        if (made.empty()) return std::nullopt;

        return Value{std::move(made)};
    }

    std::map<std::string, std::string> made;

    for (const Node* one : all) {
        const std::string said = talcite::xml::text(*one);
        const std::string* type = talcite::xml::attribute(*one, "type");

        if (!said.empty()) made.try_emplace(type == nullptr || type->empty() ? "default" : *type, said);
    }

    if (made.empty()) return std::nullopt;

    return Value{std::move(made)};
}

// --- Writing ---------------------------------------------------------------------------------

// All elements with this tag go, and the new ones stand where the first of them stood, so the
// foreign elements around them do not move. When there was none, the new ones go to the end. On
// the vector of children this is an insertion index that grows with each addition; `add` takes a
// finished node, because a reference to a vector element does not survive the next insertion.
class Slot {
public:
    // Removes every element with the tag and remembers where the first of them stood.
    Slot(Node& root, std::string_view tag) : root_(root) {
        std::vector<Node>& all = root.children;

        const auto first = std::find_if(all.begin(), all.end(), [tag](const Node& one) {
            return one.kind == talcite::xml::Kind::element && one.name == tag;
        });

        at_ = static_cast<std::size_t>(first - all.begin());

        std::erase_if(all, [tag](const Node& one) {
            return one.kind == talcite::xml::Kind::element && one.name == tag;
        });

    }

    // Inserts the node at the slot and moves the slot past it.
    void add(Node made) {
        root_.children.insert(root_.children.begin() + static_cast<std::ptrdiff_t>(at_), std::move(made));

        ++at_;
    }

private:
    Node& root_;
    std::size_t at_ = 0;
};

// Writes one trait into the root, replacing the elements it had: one element per string, per list
// entry or per actor (with its order), and for the identifiers one uniqueid per type, the
// preferred one marked default.
void spread(Node& root, const Rule& rule, Kind kind, const Value& value) {
    const std::string tag{tagged(rule, kind)};

    Slot slot{root, tag};

    if (const auto* text = std::get_if<std::string>(&value)) {
        if (rule.trait == Trait::collection) {
            Node made = element(tag);

            made.children.push_back(element("name", *text));

            slot.add(std::move(made));
        } else {
            slot.add(element(tag, *text));
        }

        return;
    }

    if (const auto* flag = std::get_if<bool>(&value)) {
        slot.add(element(tag, *flag ? "true" : "false"));

        return;
    }

    if (const auto* minutes = std::get_if<std::chrono::minutes>(&value)) {
        slot.add(element(tag, std::to_string(minutes->count())));

        return;
    }

    if (const auto* day = std::get_if<std::chrono::year_month_day>(&value)) {
        slot.add(element(tag, dated(*day)));

        return;
    }

    if (const auto* list = std::get_if<std::vector<std::string>>(&value)) {
        for (const std::string& one : *list) slot.add(element(tag, one));

        return;
    }

    if (const auto* cast = std::get_if<std::vector<Actor>>(&value)) {
        int order = 0;

        for (const Actor& one : *cast) {
            Node actor = element(tag);

            actor.children.push_back(element("name", one.name));

            if (!one.role.empty()) actor.children.push_back(element("role", one.role));

            actor.children.push_back(element("order", std::to_string(order++)));

            if (!one.thumb.empty()) actor.children.push_back(element("thumb", one.thumb));

            slot.add(std::move(actor));
        }

        return;
    }

    const auto& ids = std::get<std::map<std::string, std::string>>(value);

    std::string chief = ids.empty() ? std::string{} : ids.begin()->first;

    for (const std::string_view wanted : preferred)
        if (ids.contains(std::string{wanted})) {
            chief = std::string{wanted};

            break;
        }

    for (const auto& [type, id] : ids) {
        Node one = element(tag, id);

        talcite::xml::attribute(one, "type", type);

        if (type == chief) talcite::xml::attribute(one, "default", "true");

        slot.add(std::move(one));
    }
}

// The identity for Kodi: the title, the year, for an episode the numbers and the series, for a
// season its number (Jellyfin and Emby; Kodi and Plex have no season NFO, so for them a season never
// gets here), for an album the artist. Our own identity comes from the disk; this is what Kodi
// wants to read. An identity without a title leaves the title that stands, unless that is only the
// tags of a release (`release_only`), which twa once wrote from a torn name ("720p]"): that one
// goes, so the player names the episode by its number.
void identified(Node& root, const Identity& one) {
    const auto put = [&root](std::string_view tag, const std::string& value) {
        Slot slot{root, tag};

        slot.add(element(std::string{tag}, value));
    };

    if (!one.title.empty()) put("title", one.title);
    else if (release_only(texted(root, "title")))
        std::erase_if(root.children, [](const Node& child) { return child.kind == talcite::xml::Kind::element && child.name == "title"; });

    if (one.kind == Kind::movie || one.kind == Kind::series || one.kind == Kind::album)
        if (one.years.from) put("year", std::to_string(*one.years.from));

    if (one.kind == Kind::season) put("seasonnumber", std::to_string(one.number.value_or(0)));

    if (one.kind == Kind::episode && one.parent != nullptr) {
        put("season", std::to_string(one.parent->number.value_or(0)));
        put("episode", std::to_string(one.number.value_or(0)));

        if (one.parent->parent != nullptr) put("showtitle", one.parent->parent->title);
    }

    if (one.kind == Kind::album && !one.by.empty()) {
        Slot slot{root, "albumArtistCredits"};

        Node credits = element("albumArtistCredits");

        credits.children.push_back(element("artist", one.by));

        slot.add(std::move(credits));
    }
}

// Season NFO files exist in the layouts that keep a season's things in its folder (Jellyfin, Emby,
// neutral); Kodi and Plex describe seasons in the series NFO. The shelf scan reads the same table,
// so the place for the file and the permission to write it cannot drift apart.
bool seasoned(Layout target) { return convention(target).seasons == Seasoned::inside; }

// The current time in UTC as "YYYY-MM-DD HH:MM:SS", for the signature.
std::string stamped() {
    const std::time_t now = std::time(nullptr);

    std::tm told{};

#ifdef _WIN32
    gmtime_s(&told, &now);
#else
    gmtime_r(&now, &told);
#endif

    char made[20] = {};

    (void)std::strftime(made, sizeof made, "%Y-%m-%d %H:%M:%S", &told);

    return made;
}

// The producer's signature, as tinyMediaManager writes it: "created on ... - Twilight Archivist for
// jellyfin". Our previous one goes, a foreign one stays, so a file "created by Jellyfin" and merged
// by us still says where it came from. The target is in the signature so that `layout()` can read
// it back. The signature stands just before the root, after the declaration and foreign comments.
void signed_by(Document& document, Layout target) {
    std::vector<Node>& all = document.nodes;

    std::erase_if(all, [](const Node& one) {
        return one.kind == talcite::xml::Kind::comment && one.value.find(signature) != std::string::npos;
    });

    const auto root = std::find_if(all.begin(), all.end(), [](const Node& one) {
        return one.kind == talcite::xml::Kind::element;
    });

    Node made;

    made.kind = talcite::xml::Kind::comment;
    made.value = "created on " + stamped() + " - " + std::string{signature} + " for " +
                 std::string{convention(target).name};

    all.insert(root, std::move(made));
}

// The document's first root element, or null when it has none.
Node* rooted(Document& document) { return talcite::xml::root(document); }

// The root in question. Without an aim, the first one, as in any NFO. With an aim (`aim`), the
// episode with that number, because a file with several episodes (Kodi) is several
// <episodedetails> roots one after another; the number counts as a number, so that 01 is episode
// 1. A single root without an episode number is that episode too: a hand-written NFO need not have
// the number. No match gives null, and `describe` then appends a root at the end.
Node* focused(Document& document, const std::optional<int>& aimed) {
    if (!aimed) return rooted(document);

    std::vector<Node*> elements;

    for (Node& one : document.nodes)
        if (one.kind == talcite::xml::Kind::element) elements.push_back(&one);

    for (Node* one : elements)
        if (counted(trimmed(texted(*one, "episode"))) == aimed) return one;

    if (elements.size() == 1 && trimmed(texted(*elements.front(), "episode")).empty()) return elements.front();

    return nullptr;
}

}

// An NFO is a value, not a file: a document with the semantics of a card. The bytes come in and go
// out through the seam, and the caller decides who reads them from disk and when (the scan on the
// pool, the card dialog through a promise). `Nfo` knows no path and does no I/O, so it never blocks
// the main thread: everything that waits says so in its type, and what does not wait is a value.
Nfo::Nfo(codecs::Xml codec) : kept_(std::make_unique<Held>()) {
    kept_->codec = std::move(codec);
}

Nfo::~Nfo() = default;

// Reads the whole file, including comments, the declaration and what we do not understand,
// because all of it must go back to disk after merging, in the place where it stood. The bytes go
// through the seam; the provider's refusal (`Refused`) and a missing provider (`Unbound`) leave
// from here as they are: they are talcite exceptions, and the caller knows how to catch them.
//
// A document that could not be read cannot be overwritten either. Non-XML or a foreign root leave
// the document empty and a refusal on `describe`: without it, a card written in after a failed read
// would create a new document, and saving would sweep away someone else's file. Only a successful
// read lifts the refusal.
void Nfo::bytes(const talcite::Bytes& given) {
    kept_->refused = true;
    kept_->document = Document{};

    Document made = kept_->codec.decoded(given);

    const Node* root = talcite::xml::root(made);

    if (root == nullptr || !kinded(root->name)) {
        const std::string name = root != nullptr ? root->name : "";

        throw std::runtime_error{"The NFO document has a root twa does not know: <" + name + ">."};
    }

    kept_->document = std::move(made);
    kept_->refused = false;
}

// The document as bytes, through the seam; throws when there is no root, since there is nothing
// to write.
talcite::Bytes Nfo::bytes() const {
    if (rooted(kept_->document) == nullptr)
        throw std::runtime_error{"The NFO document is empty; there is nothing to write."};

    return kept_->codec.encoded(kept_->document);
}

// The kind given by the document's root, or nothing for an empty document.
std::optional<Kind> Nfo::kind() const {
    const Node* root = rooted(kept_->document);

    return root != nullptr ? kinded(root->name) : std::nullopt;
}

// Aims the reading and writing at the root of the episode with this number.
void Nfo::aim(int episode) { kept_->aimed = episode; }

// The title of the root in question, or empty; also empty when it is only the tags of a release
// (`release_only`, `mistitled`), since that names nothing.
std::string Nfo::title() const {
    const Node* root = focused(kept_->document, kept_->aimed);

    std::string made = root != nullptr ? texted(*root, "title") : std::string{};

    if (release_only(made)) made.clear();

    return made;
}

// Whether the root in question has a title that is only the tags of a release ("720p]"), which
// `describe` takes away.
bool Nfo::mistitled() const {
    const Node* root = focused(kept_->document, kept_->aimed);

    return root != nullptr && release_only(texted(*root, "title"));
}

// Whether the document has the root in question: for an episode, the root with its number or the
// single root without one (`focused`).
bool Nfo::present() const { return focused(kept_->document, kept_->aimed) != nullptr; }

// The year of the root in question as `<year>` gives it, four digits from 1900 to 2099, or nothing.
// Kodi, tinyMediaManager and other programs often write only the year, without `<premiered>`; twa
// writes both.
std::optional<int> Nfo::year() const {
    const Node* root = focused(kept_->document, kept_->aimed);

    if (root == nullptr) return std::nullopt;

    const std::optional<int> told = counted(trimmed(texted(*root, "year")));

    if (!told || *told < 1900 || *told > 2099) return std::nullopt;

    return told;
}

// Whether the root in question has no episode number: the single root of a hand-written NFO, which
// stands for whichever episode is asked for. A file with several episodes then has it for its first
// one only. Without a root in question, false: nothing stands in for the episode.
bool Nfo::unnumbered() const {
    const Node* root = focused(kept_->document, kept_->aimed);

    return root != nullptr && trimmed(texted(*root, "episode")).empty();
}

// The description is read anew every time: the document is the source of truth, not a copy of it.
Description Nfo::description() const {
    Description made;

    Node* root = focused(kept_->document, kept_->aimed);
    const std::optional<Kind> kind = root != nullptr ? kinded(root->name) : std::nullopt;

    if (!kind) return made;

    for (const Rule& rule : rules())
        if (std::optional<Value> got = gathered(*root, rule, *kind)) made.set(rule.trait, std::move(*got));

    return made;
}

// Merging: an empty document gets a declaration and a root; a root of another kind than the card's
// is an error, because that is not a situation to settle silently. Then the identity for Kodi and
// every trait present in the description, within the kind's mask. A trait that is absent is left
// alone: that is what `drop` is for.
void Nfo::describe(const Card& card, Layout target) {
    const Kind kind = card.identity.kind;
    const Nature& own = nature(kind);

    if (own.root.empty() || (kind == Kind::season && !seasoned(target)))
        throw std::invalid_argument{"twa::shelf::Nfo::describe: this kind has no NFO for the target"};

    if (kept_->refused)
        throw std::runtime_error{"The NFO document could not be read, so it will not be overwritten."};

    Node* root = focused(kept_->document, kept_->aimed);

    if (root == nullptr && rooted(kept_->document) == nullptr) {
        Node declaration;

        declaration.kind = talcite::xml::Kind::declaration;
        declaration.name = "xml";
        declaration.attributes = {{"version", "1.0"}, {"encoding", "UTF-8"}, {"standalone", "yes"}};

        kept_->document.nodes.push_back(std::move(declaration));
        kept_->document.nodes.push_back(element(std::string{own.root}));

        root = rooted(kept_->document);
    } else if (root == nullptr) {
        // An episode the file does not describe yet: another root at the end, given its number at
        // once, by which `focused` finds it, also after the signature is inserted. A file of another
        // kind does not get here: its single root without an episode number is the root asked
        // about, and it refuses below.
        kept_->document.nodes.push_back(element(std::string{own.root}));

        root = &kept_->document.nodes.back();
    } else if (root->name != own.root) {
        throw std::runtime_error{"The NFO document holds <" + root->name + ">, not <" + std::string{own.root} +
                                 ">."};
    }

    identified(*root, card.identity);

    signed_by(kept_->document, target);

    root = focused(kept_->document, kept_->aimed);

    identified(*root, card.identity);

    for (const auto& [trait, value] : card.description.all()) {
        const Rule& rule = shelf::rule(trait);

        if (has(rule.kinds, kind)) spread(*root, rule, kind, value);
    }
}

// The system, from the comments: our signature says outright whom the file is for; Jellyfin and
// Emby sign with their names; Kodi does not sign at all, so it cannot be recognized: nullopt.
std::optional<Layout> Nfo::layout() const {
    std::vector<std::string> comments;

    for (const Node& one : kept_->document.nodes)
        if (one.kind == talcite::xml::Kind::comment) comments.push_back(lowered(one.value));

    for (const std::string& said : comments) {
        if (said.find(lowered(std::string{signature})) == std::string::npos) continue;

        for (const Convention& how : conventions())
            if (said.find(" for " + std::string{how.name}) != std::string::npos) return how.layout;
    }

    for (const std::string& said : comments) {
        if (said.find("jellyfin") != std::string::npos) return Layout::jellyfin;
        if (said.find("emby") != std::string::npos) return Layout::emby;
    }

    return std::nullopt;
}

// Removes every element of the trait from the root in question.
void Nfo::drop(Trait trait) {
    Node* root = focused(kept_->document, kept_->aimed);
    const std::optional<Kind> kind = root != nullptr ? kinded(root->name) : std::nullopt;

    if (!kind) return;

    const std::string_view tag = tagged(rule(trait), *kind);

    std::erase_if(root->children, [tag](const Node& one) {
        return one.kind == talcite::xml::Kind::element && one.name == tag;
    });
}

}
