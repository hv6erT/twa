#include "links.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <vector>

#include "tal/text.hpp"

#include "said.hpp"

// `Link` is what the address of the page of a film, a series or an album tells, read from the
// address alone (`link_of`): the number of the work at its site (`number`, of the kind of the site;
// empty when the address names the work by a name only), the site as it is called, the form when
// the address tells it, the season and the episode of the page of an episode, the title and the
// year when the address spells them, and whether it is a page of music.
namespace twa {

namespace {

// An address taken apart: its host (small letters, without "www." and "m."), the parts of its path
// (none empty) and its query.
struct Address {
    std::string host{};
    std::vector<std::string> path{};
    std::string query{};
};

// `text` without the spaces around it.
std::string_view trimmed_of(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);

    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);

    return text;
}

// Whether `text` holds a space anywhere.
bool spaced(std::string_view text) {
    return std::any_of(text.begin(), text.end(), [](char one) { return std::isspace(static_cast<unsigned char>(one)) != 0; });
}

// Whether `text` is digits only, one at least.
bool digits(std::string_view text) {
    return !text.empty() && std::all_of(text.begin(), text.end(), [](char one) { return one >= '0' && one <= '9'; });
}

// The number written in `text` (digits only), or none.
std::optional<int> number_in(std::string_view text) {
    int made = 0;

    if (!digits(text) || text.size() > 9) return std::nullopt;

    (void)std::from_chars(text.data(), text.data() + text.size(), made);

    return made;
}

// The year written in `text`, four digits between 1880 and 2100, or none.
std::optional<int> year_in(std::string_view text) {
    const std::optional<int> made = text.size() == 4 ? number_in(text) : std::nullopt;

    return made && *made >= 1880 && *made <= 2100 ? made : std::nullopt;
}

// `text` with its escapes ("%C5%82") as the bytes they stand for; an escape that is none stays.
std::string unescaped(std::string_view text) {
    const auto value = [](char one) -> int {
        if (one >= '0' && one <= '9') return one - '0';

        if (one >= 'a' && one <= 'f') return one - 'a' + 10;

        if (one >= 'A' && one <= 'F') return one - 'A' + 10;

        return -1;
    };
    std::string made;

    for (std::size_t at = 0; at < text.size(); ++at) {
        if (text[at] == '%' && at + 2 < text.size() && value(text[at + 1]) >= 0 && value(text[at + 2]) >= 0) {
            made += static_cast<char>(value(text[at + 1]) * 16 + value(text[at + 2]));
            at += 2;

            continue;
        }

        made += text[at];
    }

    return made;
}

// The address in `typed`, taken apart; none for what is no address: text with spaces, or without
// a host with a dot before its path.
std::optional<Address> address_of(std::string_view typed) {
    std::string_view text = trimmed_of(typed);

    if (text.empty() || spaced(text)) return std::nullopt;

    bool schemed = false;

    for (const std::string_view scheme : {"https://", "http://"})
        if (text.size() > scheme.size() && tal::text::lowered(std::string{text.substr(0, scheme.size())}) == scheme) {
            text.remove_prefix(scheme.size());
            schemed = true;
        }

    const std::size_t end = std::min(text.find_first_of("/?#"), text.size());
    std::string host = tal::text::lowered(std::string{text.substr(0, end)});

    if (const std::size_t colon = host.find(':'); colon != std::string::npos) host.resize(colon);

    const bool dotted = host.find('.') != std::string::npos && host.front() != '.' && host.back() != '.' &&
                        std::all_of(host.begin(), host.end(), [](char one) { return std::isalnum(static_cast<unsigned char>(one)) != 0 || one == '.' || one == '-'; });

    if (!dotted || (!schemed && !host.starts_with("www.") && end == text.size())) return std::nullopt;

    for (const std::string_view prefix : {"www.", "m."})
        if (host.starts_with(prefix)) host.erase(0, prefix.size());

    Address made;

    made.host = std::move(host);
    text.remove_prefix(end);

    const std::size_t mark = text.find('#');

    if (mark != std::string_view::npos) text = text.substr(0, mark);

    if (const std::size_t asked = text.find('?'); asked != std::string_view::npos) {
        made.query = std::string{text.substr(asked + 1)};
        text = text.substr(0, asked);
    }

    while (!text.empty()) {
        const std::size_t slash = text.find('/');
        const std::string_view part = text.substr(0, slash);

        if (!part.empty()) made.path.emplace_back(part);

        if (slash == std::string_view::npos) break;

        text.remove_prefix(slash + 1);
    }

    return made;
}

// The part of the path of `address` at `at`, or nothing past its end.
std::string_view part_at(const Address& address, std::size_t at) { return at < address.path.size() ? std::string_view{address.path[at]} : std::string_view{}; }

// The leading digits of `text` ("4780-obsession" gives "4780"), or nothing.
std::string leading_number(std::string_view text) {
    const std::size_t end = std::min(text.find_first_not_of("0123456789"), text.size());

    return std::string{text.substr(0, end)};
}

// The title a part of an address spells, its words parted by `apart` (an escaped part unescaped),
// and the year at its end when there is one after other words: "obsession-1976" gives "obsession"
// and 1976.
void take_title(Link& into, std::string_view part, char apart) {
    std::string words = unescaped(part);

    std::replace(words.begin(), words.end(), apart, ' ');

    if (apart != ' ') std::replace(words.begin(), words.end(), '+', ' ');

    const std::size_t last = words.rfind(' ');

    if (last != std::string::npos)
        if (const std::optional<int> year = year_in(std::string_view{words}.substr(last + 1))) {
            into.year = year;
            words.resize(last);
        }

    into.title = std::string{trimmed_of(words)};
}

// What a page of Filmweb tells: "Ojciec+chrzestny-1972-1080" is the title, the year and the number.
void read_filmweb(Link& into, std::string_view part) {
    std::string words = unescaped(part);

    std::replace(words.begin(), words.end(), '+', ' ');

    const std::size_t number = words.rfind('-');

    if (number == std::string::npos || !digits(std::string_view{words}.substr(number + 1))) return;

    into.number = Identity{"filmweb", words.substr(number + 1)};
    words.resize(number);

    if (const std::size_t year = words.rfind('-'); year != std::string::npos)
        if (const std::optional<int> found = year_in(std::string_view{words}.substr(year + 1))) {
            into.year = found;
            words.resize(year);
        }

    into.title = std::string{trimmed_of(words)};
}

// What the title of an article of Wikipedia in the language `language` tells: the article is the
// number ("pl:Obsesja (film 1976)"), and "Obsesja (film 1976)" is the title "Obsesja", the year
// 1976 and a film; a series when what is in brackets says so.
void read_wikipedia(Link& into, std::string_view part, const std::string& language) {
    std::string words = unescaped(part);

    std::replace(words.begin(), words.end(), '_', ' ');
    into.number = Identity{"wikipedia", language + ":" + words};

    const std::size_t open = words.rfind(" (");

    if (open != std::string::npos && words.back() == ')') {
        const std::string within = tal::text::lowered(words.substr(open + 2, words.size() - open - 3));
        std::size_t from = 0;

        while (from < within.size()) {
            const std::size_t end = std::min(within.find(' ', from), within.size());

            if (const std::optional<int> year = year_in(std::string_view{within}.substr(from, end - from))) into.year = year;

            from = end + 1;
        }

        if (within.find("serial") != std::string::npos || within.find("series") != std::string::npos) into.form = Form::series;
        else if (within.find("film") != std::string::npos) into.form = Form::film;

        into.title = words.substr(0, open);
    } else {
        into.title = words;
    }
}

// The link of a page of TMDB, `first` and `second` the first parts of its path: of a film or a
// series, with the season and the episode of a page of an episode.
[[nodiscard]] std::optional<Link> tmdb_link(const Address& address, std::string_view first, std::string_view second) {
    const std::string number = leading_number(second);

    if ((first != "movie" && first != "tv") || number.empty()) return std::nullopt;

    Link made;

    made.number = Identity{"tmdb", number};
    made.site = "TMDB";
    made.form = first == "movie" ? Form::film : Form::series;

    if (first == "tv" && part_at(address, 2) == "season") {
        made.season = number_in(part_at(address, 3));

        if (part_at(address, 4) == "episode") made.episode = number_in(part_at(address, 5));

        if (!made.season || !made.episode) {
            made.season.reset();
            made.episode.reset();
        }
    }

    return made;
}

// The link of a page of IMDb: the first title ("tt" and its digits) its path names.
[[nodiscard]] std::optional<Link> imdb_link(const Address& address, std::string_view, std::string_view) {
    for (std::size_t at = 0; at + 1 < address.path.size(); ++at)
        if (address.path[at] == "title" && address.path[at + 1].starts_with("tt") && digits(std::string_view{address.path[at + 1]}.substr(2))) {
            Link made;

            made.number = Identity{"imdb", address.path[at + 1]};
            made.site = "IMDb";

            return made;
        }

    return std::nullopt;
}

// The link of a page of Wikidata: an item, Q and its digits.
[[nodiscard]] std::optional<Link> wikidata_link(const Address&, std::string_view first, std::string_view second) {
    if ((first != "wiki" && first != "entity") || second.size() < 2 || second.front() != 'Q' || !digits(second.substr(1))) return std::nullopt;

    Link made;

    made.number = Identity{"wikidata", std::string{second}};
    made.site = "Wikidata";

    return made;
}

// The link of a page of a site that numbers its works, under `under` in its path: of the kind
// `kind` among numbers, `site` by name, of the form `form` when the site keeps one alone.
[[nodiscard]] std::optional<Link> numbered_link(std::string_view first, std::string_view second, std::string_view under, const char* kind, const char* site, std::optional<Form> form) {
    if (first != under || !digits(second)) return std::nullopt;

    Link made;

    made.number = Identity{kind, std::string{second}};
    made.site = site;

    if (form) made.form = *form;

    return made;
}

// The link of a page of Filmweb: a film or a series, its number and title read off its name.
[[nodiscard]] std::optional<Link> filmweb_link(const Address&, std::string_view first, std::string_view second) {
    if (first != "film" && first != "serial") return std::nullopt;

    Link made;

    read_filmweb(made, second);

    if (made.number.id.empty()) return std::nullopt;

    made.site = "Filmweb";
    made.form = first == "film" ? Form::film : Form::series;

    return made;
}

// The link of a page of a site that names its works by words, `second` in its path, joined by
// `joint`, under `film` for films or `series` for series: `kind` among numbers (with `first`
// before the name when `kinded`), `site` by name, its title read off the name.
[[nodiscard]] std::optional<Link> worded_link(std::string_view first, std::string_view second, std::string_view film, std::string_view series, const char* kind, const char* site, bool kinded, char joint) {
    if ((first != film && first != series) || second.empty()) return std::nullopt;

    Link made;

    made.number = Identity{kind, kinded ? std::string{first} + "/" + std::string{second} : std::string{second}};
    made.site = site;
    made.form = first == film ? Form::film : Form::series;
    take_title(made, second, joint);

    return made;
}

// The link of a page of MyAnimeList: an anime by its number, its title read off the name after it.
[[nodiscard]] std::optional<Link> myanimelist_link(const Address& address, std::string_view first, std::string_view second) {
    std::optional<Link> made = numbered_link(first, second, "anime", "myanimelist", "MyAnimeList", std::nullopt);

    if (const std::string_view named = part_at(address, 2); made && !named.empty()) take_title(*made, named, '_');

    return made;
}

// The link of a page of TheTVDB (also through its "dereferrer"): a series by its number, or a
// series or a film by its name, its title read off it.
[[nodiscard]] std::optional<Link> thetvdb_link(const Address& address, std::string_view first, std::string_view second) {
    const std::string_view kind = first == "dereferrer" ? second : first;
    const std::string_view named = first == "dereferrer" ? part_at(address, 2) : second;

    if ((kind != "series" && kind != "movies") || named.empty()) return std::nullopt;

    Link made;

    made.site = "TheTVDB";
    made.form = kind == "series" ? Form::series : Form::film;

    if (digits(named) && kind == "series") made.number = Identity{"thetvdb", std::string{named}};
    else take_title(made, named, '-');

    return made;
}

// The link of a page of AlloCiné: a film by the number after "cfilm=".
[[nodiscard]] std::optional<Link> allocine_link(const Address&, std::string_view first, std::string_view second) {
    const std::size_t at = second.find("cfilm=");
    const std::string number = at == std::string_view::npos ? std::string{} : leading_number(second.substr(at + 6));

    if (first != "film" || number.empty()) return std::nullopt;

    Link made;

    made.number = Identity{"allocine", number};
    made.site = "AlloCiné";
    made.form = Form::film;

    return made;
}

// The link of an article of the Wikipedia of `host` (its language before the first dot).
[[nodiscard]] std::optional<Link> wikipedia_link(const std::string& host, std::string_view first, std::string_view second) {
    const std::string language = host.substr(0, host.find('.'));

    if (first != "wiki" || second.empty() || language.empty() || language == "wikipedia") return std::nullopt;

    Link made;

    made.site = "Wikipedia";
    read_wikipedia(made, second, language);

    if (made.title.empty()) return std::nullopt;

    return made;
}

// The link of a page of `address` at a site of films and series; none for another site or a page of
// it that names no work.
std::optional<Link> film_link(const Address& address) {
    const std::string& host = address.host;
    const std::string_view first = part_at(address, 0);
    const std::string_view second = part_at(address, 1);

    if (host == "themoviedb.org") return tmdb_link(address, first, second);

    if (host == "imdb.com") return imdb_link(address, first, second);

    if (host == "wikidata.org") return wikidata_link(address, first, second);

    if (host == "tvmaze.com") return numbered_link(first, second, "shows", "tvmaze", "TVmaze", Form::series);

    if (host == "anilist.co") return numbered_link(first, second, "anime", "anilist", "AniList", std::nullopt);

    if (host == "filmweb.pl") return filmweb_link(address, first, second);

    if (host == "letterboxd.com") return worded_link(first, second, "film", "", "letterboxd", "Letterboxd", false, '-');

    if (host == "rottentomatoes.com") return worded_link(first, second, "m", "tv", "rottentomatoes", "Rotten Tomatoes", true, '_');

    if (host == "metacritic.com") return worded_link(first, second, "movie", "tv", "metacritic", "Metacritic", true, '-');

    if (host == "trakt.tv" || host == "app.trakt.tv") return worded_link(first, second, "movies", "shows", "trakt", "Trakt", true, '-');

    if (host == "myanimelist.net") return myanimelist_link(address, first, second);

    if (host == "thetvdb.com") return thetvdb_link(address, first, second);

    if (host == "kinopoisk.ru") {
        std::optional<Link> made = numbered_link(first, second, "film", "kinopoisk", "Kinopoisk", Form::film);

        return made ? made : numbered_link(first, second, "series", "kinopoisk", "Kinopoisk", Form::series);
    }

    if (host == "allocine.fr") return allocine_link(address, first, second);

    if (host == "movie.douban.com") return numbered_link(first, second, "subject", "douban", "Douban", std::nullopt);

    if (host.ends_with(".wikipedia.org")) return wikipedia_link(host, first, second);

    return std::nullopt;
}

}

// What `typed` tells when it is the address of a page of a work: of a source of twa (TMDB, with the
// season and the episode of a page of an episode; IMDb; Wikidata; TVmaze; AniList; MusicBrainz, a
// release or a group of releases), or of a site whose numbers Wikidata keeps (Filmweb, Letterboxd,
// Rotten Tomatoes, Metacritic, Trakt, MyAnimeList, TheTVDB, Kinopoisk, AlloCiné, Douban) or an
// article of Wikipedia; also a bare number of IMDb ("tt0074554") or of Wikidata ("Q123"). The title
// and the year come with it where the address spells them. None for anything else: a title, or an
// address of another site or of another page (`address_like` tells them apart).
std::optional<Link> link_of(std::string_view typed) {
    const std::string_view text = trimmed_of(typed);
    Link made;

    if (text.size() > 2 && text.starts_with("tt") && digits(text.substr(2))) {
        made.number = Identity{"imdb", std::string{text}};
        made.site = "IMDb";

        return made;
    }

    if (text.size() > 1 && text.front() == 'Q' && digits(text.substr(1))) {
        made.number = Identity{"wikidata", std::string{text}};
        made.site = "Wikidata";

        return made;
    }

    const std::optional<Address> address = address_of(text);

    if (!address) return std::nullopt;

    if (address->host == "musicbrainz.org") {
        const std::string_view kind = part_at(*address, 0);
        const std::string_view id = part_at(*address, 1);
        const bool uuid = id.size() == 36 && std::all_of(id.begin(), id.end(), [](char one) { return std::isxdigit(static_cast<unsigned char>(one)) != 0 || one == '-'; });

        if ((kind != "release" && kind != "release-group") || !uuid) return std::nullopt;

        made.number = Identity{kind == "release" ? "musicbrainz" : "musicbrainz-group", tal::text::lowered(std::string{id})};
        made.site = "MusicBrainz";
        made.music = true;

        return made;
    }

    return film_link(*address);
}

// Whether `typed` is written as an address: without spaces, with a scheme ("https://"), with
// "www." or with a host with a dot followed by a path ("filmweb.pl/film/…").
bool address_like(std::string_view typed) { return address_of(typed).has_value(); }

// The name of the site at the address `typed`, as it calls itself where twa knows it (Discogs,
// Bandcamp, Spotify…), else its host; nothing for what is no address.
std::string site_of(std::string_view typed) {
    if (const std::optional<Link> known = link_of(typed)) return known->site;

    const std::optional<Address> address = address_of(typed);

    if (!address) return {};

    const std::string& host = address->host;
    const auto at = [&host](std::string_view domain) { return host == domain || host.ends_with("." + std::string{domain}); };

    if (at("discogs.com")) return "Discogs";

    if (at("bandcamp.com")) return "Bandcamp";

    if (at("spotify.com")) return "Spotify";

    if (at("music.apple.com")) return "Apple Music";

    if (at("allmusic.com")) return "AllMusic";

    if (at("deezer.com")) return "Deezer";

    if (at("tidal.com")) return "TIDAL";

    if (at("youtube.com") || at("youtu.be")) return "YouTube";

    return host;
}

// The name of the site `site` (as `link_of` and `site_of` give it) in the genitive, as the language
// of the program declines it ("Z adresu Filmwebu"); a name that does not change, as it is.
std::string site_genitive(std::string_view site) {
    if (site == "Filmweb") return said::search::site_filmweb();

    if (site == "Wikidata") return said::search::site_wikidata();

    if (site == "Wikipedia") return said::search::site_wikipedia();

    if (site == "Kinopoisk") return said::search::site_kinopoisk();

    if (site == "Trakt") return said::search::site_trakt();

    if (site == "Douban") return said::search::site_douban();

    return std::string{site};
}

}
