#include "nfo.hpp"

#include <algorithm>
#include <regex>
#include <utility>

#include "tal/text.hpp"
#include "tal/trouble.hpp"

namespace twa {

namespace {

// `text` without the spaces and the ends of lines around it.
std::string trimmed(std::string_view text) {
    const auto blank = [](char one) { return one == ' ' || one == '\t' || one == '\n' || one == '\r'; };

    while (!text.empty() && blank(text.front())) text.remove_prefix(1);

    while (!text.empty() && blank(text.back())) text.remove_suffix(1);

    return std::string{text};
}

// The root element of `document` whose name is `name`, or none.
const tal::xml::Node* root_named(const tal::xml::Document& document, std::string_view name) {
    for (const tal::xml::Node& one : document.nodes)
        if (one.kind == tal::xml::Kind::element && one.name == name) return &one;

    return nullptr;
}

}

// The name of the root element of a description of `kind`, as Kodi writes it (of music too).
std::string_view nfo_root(NfoKind kind) {
    switch (kind) {
        case NfoKind::movie: return "movie";
        case NfoKind::tvshow: return "tvshow";
        case NfoKind::episode: return "episodedetails";
        case NfoKind::album: return "album";
        case NfoKind::artist: return "artist";
    }

    return "movie";
}

// The values of `text` parted by commas (genres, directors), each without the spaces around it;
// empty ones left out.
std::vector<std::string> listed(std::string_view text) {
    std::vector<std::string> made;

    while (!text.empty()) {
        const std::size_t comma = text.find(',');

        if (std::string one = trimmed(text.substr(0, comma)); !one.empty()) made.push_back(std::move(one));

        if (comma == std::string_view::npos) break;

        text.remove_prefix(comma + 1);
    }

    return made;
}

// The numbers of the film that a description (.nfo) gives, of TMDB, of IMDb and of Wikidata, each
// once: those of Kodi (<uniqueid type="tmdb">, <tmdbid>, <imdbid>, <id>tt…</id>, <uniqueid
// type="wikidata">) and the addresses of their pages that the descriptions of releases carry
// (imdb.com/title/tt…, themoviedb.org/movie/…, wikidata.org/wiki/Q…).
std::vector<Identity> identities_of(std::string_view nfo) {
    const std::string text{nfo};
    std::vector<Identity> made;
    const auto add = [&made](std::string kind, std::string id) {
        Identity one{std::move(kind), std::move(id)};

        if (!one.id.empty() && std::find(made.begin(), made.end(), one) == made.end()) made.push_back(std::move(one));
    };
    static const std::regex tmdb{R"(<uniqueid[^>]*type\s*=\s*"tmdb"[^>]*>\s*(\d{1,9})\s*<|<tmdbid>\s*(\d{1,9})\s*<|themoviedb\.org/(?:movie|tv)/(\d{1,9}))", std::regex::icase};
    static const std::regex imdb{R"(<uniqueid[^>]*type\s*=\s*"imdb"[^>]*>\s*(tt\d{7,9})\s*<|<imdbid>\s*(tt\d{7,9})\s*<|<id>\s*(tt\d{7,9})\s*<|imdb\.com/title/(tt\d{7,9}))", std::regex::icase};
    static const std::regex wikidata{R"(<uniqueid[^>]*type\s*=\s*"wikidata"[^>]*>\s*([Qq]\d{1,10})\s*<|wikidata\.org/wiki/([Qq]\d{1,10}))", std::regex::icase};

    for (const auto& [pattern, kind] : {std::pair{&tmdb, "tmdb"}, std::pair{&imdb, "imdb"}, std::pair{&wikidata, "wikidata"}})
        for (auto at = std::sregex_iterator{text.begin(), text.end(), *pattern}; at != std::sregex_iterator{}; ++at)
            for (std::size_t group = 1; group < at->size(); ++group)
                if ((*at)[group].matched) {
                    std::string id = tal::text::lowered((*at)[group].str());

                    if (kind == std::string_view{"wikidata"}) id.front() = 'Q';

                    add(kind, std::move(id));
                }

    return made;
}

// The numbers of the film at the sources its name gives, as Jellyfin and Plex name folders and
// files: "[tmdbid-4780]", "{tmdb-4780}", "[imdbid-tt0074554]", "{imdb-tt0074554}", case aside;
// each once, of TMDB before IMDb.
std::vector<Identity> identities_named(std::string_view name) {
    const std::string text{name};
    std::vector<Identity> made;
    static const std::regex tmdb{R"([\[{]tmdb(?:id)?-(\d{1,9})[\]}])", std::regex::icase};
    static const std::regex imdb{R"([\[{]imdb(?:id)?-(tt\d{7,9})[\]}])", std::regex::icase};

    for (const auto& [pattern, kind] : {std::pair{&tmdb, "tmdb"}, std::pair{&imdb, "imdb"}})
        for (auto at = std::sregex_iterator{text.begin(), text.end(), *pattern}; at != std::sregex_iterator{}; ++at) {
            Identity one{kind, tal::text::lowered(at->str(1))};

            if (std::find(made.begin(), made.end(), one) == made.end()) made.push_back(std::move(one));
        }

    return made;
}

// `values` as one text, parted by ", ".
std::string joined(const std::vector<std::string>& values) {
    std::string made;

    for (const std::string& one : values) made += (made.empty() ? "" : ", ") + one;

    return made;
}

// A new description of a film, a series or an episode (`kind`), as Kodi reads it: an empty root
// (the writer puts the declaration of XML before it).
Nfo::Nfo(NfoKind kind) : kind_(kind) {
    tal::xml::Node root;

    root.name = std::string{nfo_root(kind)};
    document_.nodes.push_back(std::move(root));
}

// The description of Kodi in `text` (a film, a series, an episode, an album or an artist), every
// node of it kept as it is; none for text that is no such description, as the descriptions of
// releases are (plain text with the address of a page).
std::optional<Nfo> Nfo::read(std::string_view text) {
    tal::xml::Document document;

    try {
        document = tal::xml::parsed(text);
    } catch (const tal::Trouble&) {
        return std::nullopt;
    }

    for (const NfoKind kind : {NfoKind::movie, NfoKind::tvshow, NfoKind::episode, NfoKind::album, NfoKind::artist})
        if (root_named(document, nfo_root(kind)) != nullptr) {
            Nfo made{kind};

            made.document_ = std::move(document);

            return made;
        }

    return std::nullopt;
}

// The text of the first element `tag` under the root, without the spaces around it; empty without
// one.
std::string Nfo::value(std::string_view tag) const {
    const tal::xml::Node* root = top_or_none();
    const tal::xml::Node* found = root != nullptr ? tal::xml::child(*root, tag) : nullptr;

    return found != nullptr ? trimmed(tal::xml::text(*found)) : std::string{};
}

// The texts of every element `tag` under the root (the genres, the directors), in order, empty
// ones left out.
std::vector<std::string> Nfo::values(std::string_view tag) const {
    const tal::xml::Node* root = top_or_none();
    std::vector<std::string> made;

    if (root == nullptr) return made;

    for (const tal::xml::Node* one : tal::xml::children(*root, tag))
        if (std::string said = trimmed(tal::xml::text(*one)); !said.empty()) made.push_back(std::move(said));

    return made;
}

// Gives the element `tag` the text `value`: the first one there is, else a new one at the end of
// the root; an empty value takes the element away.
void Nfo::set(std::string_view tag, const std::string& value) {
    std::vector<tal::xml::Node>& all = make_top().children;
    const auto found = std::find_if(all.begin(), all.end(), [tag](const tal::xml::Node& one) { return one.kind == tal::xml::Kind::element && one.name == tag; });

    if (found != all.end()) {
        if (value.empty()) all.erase(found);
        else tal::xml::set_text(*found, value);

        return;
    }

    if (value.empty()) return;

    tal::xml::Node made;

    made.name = std::string{tag};
    tal::xml::set_text(made, value);
    all.push_back(std::move(made));
}

// Gives the elements `tag` the texts `values`, one element each, where the first of them stood
// (else at the end of the root); the others go.
void Nfo::set(std::string_view tag, const std::vector<std::string>& values) {
    std::vector<tal::xml::Node>& all = make_top().children;
    const auto named = [tag](const tal::xml::Node& one) { return one.kind == tal::xml::Kind::element && one.name == tag; };
    const auto at = std::find_if(all.begin(), all.end(), named) - all.begin();
    std::vector<tal::xml::Node> made;

    for (const std::string& value : values) {
        tal::xml::Node one;

        one.name = std::string{tag};
        tal::xml::set_text(one, value);
        made.push_back(std::move(one));
    }

    std::erase_if(all, named);
    all.insert(all.begin() + std::min<std::ptrdiff_t>(at, static_cast<std::ptrdiff_t>(all.size())), made.begin(), made.end());
}

// Adds at the end of the root an element `tag` holding an element for each of `fields` (its name
// and its text), in order; those of no text left out ("<track><position>1</position>…</track>").
void Nfo::add(std::string_view tag, const std::vector<std::pair<std::string, std::string>>& fields) {
    tal::xml::Node made;

    made.name = std::string{tag};

    for (const auto& [name, value] : fields) {
        if (value.empty()) continue;

        tal::xml::Node one;

        one.name = name;
        tal::xml::set_text(one, value);
        made.children.push_back(std::move(one));
    }

    make_top().children.push_back(std::move(made));
}

// The numbers of the film at the sources that the description gives: <uniqueid type="…">, and
// <tmdbid>, <imdbid> or an <id> of IMDb; each once, of TMDB before IMDb (`identities_of`).
std::vector<Identity> Nfo::identities() const { return identities_of(written()); }

// Keeps the number `known` of the film at its source as <uniqueid type="…">, in place of the one
// of that source there was.
void Nfo::set_identity(const Identity& known) {
    tal::xml::Node& root = make_top();

    for (tal::xml::Node* one : tal::xml::children(root, "uniqueid"))
        if (const std::string* type = tal::xml::attribute(*one, "type"); type != nullptr && tal::text::lowered(*type) == known.kind) {
            tal::xml::set_text(*one, known.id);

            return;
        }

    tal::xml::Node made;

    made.name = "uniqueid";
    tal::xml::set_attribute(made, "type", known.kind);
    tal::xml::set_text(made, known.id);
    root.children.push_back(std::move(made));
}

// The description as XML, every node it was read with kept.
std::string Nfo::written() const { return tal::xml::written(document_); }

// The root element, made when the description has none of its kind.
tal::xml::Node& Nfo::make_top() {
    for (tal::xml::Node& one : document_.nodes)
        if (one.kind == tal::xml::Kind::element && one.name == nfo_root(kind_)) return one;

    tal::xml::Node root;

    root.name = std::string{nfo_root(kind_)};
    document_.nodes.push_back(std::move(root));

    return document_.nodes.back();
}

// The root element, or none.
const tal::xml::Node* Nfo::top_or_none() const { return root_named(document_, nfo_root(kind_)); }

// The description of the album of the release `one` as Kodi and Jellyfin read it (album.nfo): its
// title, its numbers at MusicBrainz (of the release and of its group), its artist with the number,
// its label, its date and year (the first year of the group where known), and each track with its
// disc, place, title and length.
Nfo album_nfo(const AlbumRelease& one) {
    Nfo made{NfoKind::album};
    const std::optional<int> year = one.first_year ? one.first_year : one.year;

    made.set("title", one.title);
    made.set("musicbrainzalbumid", one.id);
    made.set("musicbrainzreleasegroupid", one.group_id);
    made.set("artistdesc", one.artist);
    made.add("albumArtistCredits", {{"artist", one.artist}, {"musicBrainzArtistID", one.artist_id}});
    made.set("label", one.label);
    made.set("releasedate", one.date);
    made.set("year", year ? std::to_string(*year) : std::string{});

    for (const Released& track : one.tracks) {
        std::string length;

        if (track.length) {
            const long long seconds = std::chrono::duration_cast<std::chrono::seconds>(*track.length + std::chrono::milliseconds{500}).count();
            const long long rest = seconds % 60;

            length = std::to_string(seconds / 60) + ":" + (rest < 10 ? "0" : "") + std::to_string(rest);
        }

        made.add("track", {{"disc", std::to_string(track.disc)}, {"position", std::to_string(track.number)}, {"title", track.title}, {"duration", length}, {"musicbrainztrackid", track.recording_id}});
    }

    return made;
}

// The description of the artist `name`, of the number `id` at MusicBrainz, as Kodi and Jellyfin
// read it (artist.nfo).
Nfo artist_nfo(const std::string& name, const std::string& id) {
    Nfo made{NfoKind::artist};

    made.set("name", name);
    made.set("musicBrainzArtistID", id);

    return made;
}

}
