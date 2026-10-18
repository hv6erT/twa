#include "twa/places.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "talcite/fs.hpp"
#include "talcite/share.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/lang.hpp"

namespace twa {

namespace stdfs = std::filesystem;

namespace {

// Known folders in the order people look for them: home, desktop, documents, downloads, then videos
// before music and pictures, because twa starts with films.
constexpr std::array<talcite::fs::Known, 7> folders{talcite::fs::Known::home,      talcite::fs::Known::desktop,
                                                    talcite::fs::Known::documents, talcite::fs::Known::downloads,
                                                    talcite::fs::Known::videos,    talcite::fs::Known::music,
                                                    talcite::fs::Known::pictures};

// Whether the character separates path components; Windows accepts both slashes.
bool separator(char one) { return one == '/' || one == '\\'; }

// A component prepared for comparison: on Windows without case, because that is how the file system
// compares, so `c:\filmy` and `C:\Filmy` are one place.
std::string folded(std::string made) {
#ifdef _WIN32
    std::replace(made.begin(), made.end(), '/', '\\');

    for (char& each : made)
        if (each >= 'A' && each <= 'Z') each = static_cast<char>(each - 'A' + 'a');
#endif

    return made;
}

// A path as components: the root first (`/`, `C:\`, and on a share `\\server`), then the names one
// by one, without the empty component a trailing slash would leave. A Windows share
// (`\\server\resource\...`) is split from the text, because the standard libraries do not read its
// root alike: MSVC sees a root name in `\\server`, MinGW's libstdc++ does not. On POSIX two leading
// slashes are an ordinary root.
std::vector<std::string> pieces(const stdfs::path& where) {
    std::vector<std::string> made;

#ifdef _WIN32
    const std::string text = talcite::fs::to_string(where);

    if (text.size() > 2 && separator(text[0]) && separator(text[1]) && !separator(text[2]) && text[2] != '?') {
        std::string one;

        for (std::size_t at = 2; at <= text.size(); ++at) {
            if (at < text.size() && !separator(text[at])) {
                one += text[at];

                continue;
            }

            if (!one.empty()) made.push_back(made.empty() ? "\\\\" + one : one);

            one.clear();
        }

        return made;
    }
#endif

    made.push_back(talcite::fs::to_string(where.root_path()));

    for (const stdfs::path& one : where.relative_path())
        if (!one.empty() && one != ".") made.push_back(talcite::fs::to_string(one));

    return made;
}

// Whether the path is on a share: the first component is `\\server`, and the resource name after it
// still belongs to the root.
bool unc(const std::vector<std::string>& inside) { return !inside.empty() && inside.front().starts_with("\\\\"); }

// How many components make up the root: usually one, on a share two, the server and the resource.
std::size_t root_span(const std::vector<std::string>& inside) { return unc(inside) ? 2 : 1; }

// The path made of the first `many` components.
stdfs::path joined(const std::vector<std::string>& inside, std::size_t many) {
    if (many == 0 || inside.empty()) return {};

    stdfs::path made = talcite::fs::from_string(inside.front());

    for (std::size_t at = 1; at < many && at < inside.size(); ++at)
        made = at == 1 && unc(inside) ? talcite::fs::from_string(inside.front() + "\\" + inside[1])
                                      : made / talcite::fs::from_string(inside[at]);

    return made;
}

}

// Whether there is nothing left to go up to: the root of the file system, a drive letter and, on
// Windows, a share `\\server\resource`. The folder `\\server` cannot be listed, so going up from a
// share leads where going up from a drive letter does, to "This computer".
bool topmost(const stdfs::path& where) {
    const std::vector<std::string> inside = pieces(where);

    return inside.size() <= root_span(inside);
}

// The folder above the given one; above the topmost, an empty path, which means "This computer".
stdfs::path above(const stdfs::path& where) {
    if (topmost(where)) return {};

    const std::vector<std::string> inside = pieces(where);

    return joined(inside, inside.size() - 1);
}

// The share the path lies on: `\\server\resource` without further components; empty outside a share.
// On Linux a share mounted by GVfs lies in the GVfs folder; we remember it by the address
// `smb://server/resource`, the same one typed into "Go to...", and Enter on it takes the share's
// route: mounting, and on refusal, logging in.
stdfs::path share_of(const stdfs::path& where) {
    const std::vector<std::string> inside = pieces(where);

    if (unc(inside) && inside.size() >= 2) return joined(inside, 2);

    if (unc(inside)) return {};

    std::optional<talcite::fs::Share> mounted = talcite::fs::shared(where);

    if (!mounted) return {};

    mounted->rest.clear();

    return talcite::fs::from_string(talcite::fs::written(*mounted));
}

// Whether two paths name the same place once normalized: a/./b and a/b, with or without a trailing
// slash, are the same library root.
bool same(const stdfs::path& left, const stdfs::path& right) { return left.lexically_normal() == right.lexically_normal(); }

// Whether `inner` lies in `outer` or is `outer`, compared by components, not by text: `C:\Filmy2`
// does not lie in `C:\Filmy`.
bool within(const stdfs::path& inner, const stdfs::path& outer) {
    if (outer.empty()) return false;

    const std::vector<std::string> mine = pieces(inner);
    const std::vector<std::string> theirs = pieces(outer);

    if (theirs.size() > mine.size()) return false;

    for (std::size_t at = 0; at < theirs.size(); ++at)
        if (folded(mine[at]) != folded(theirs[at])) return false;

    return true;
}

// "This computer": known folders, volumes, visited shares and libraries. The list is ready at once:
// folders and roots are queries that do not wait for the volumes (`fs::roots`), and the details of
// each volume and the availability of libraries arrive later, one by one (`detailed`), so a slow NAS
// delays its own row, not the whole view. A share already on the list is not repeated; libraries
// come with the most recently seen first, and what each one is comes with its details.
talcite::Promise<std::vector<Place>> places(std::vector<stdfs::path> libraries, std::vector<stdfs::path> shares) {
    const auto made = std::make_shared<std::vector<Place>>();

    talcite::Promise<void> chain = talcite::ready();

    for (const talcite::fs::Known one : folders)
        chain = std::move(chain).then([one] { return talcite::fs::folder(one); }).then([made, one](std::optional<stdfs::path> got) {
            if (!got) return;

            Place place;

            place.group = Place::Group::folder;
            place.where = std::move(*got);
            place.known = one;

            made->push_back(std::move(place));
        });

    return std::move(chain)
        .then([] { return talcite::fs::roots(); })
        .then([made, libraries = std::move(libraries), shares = std::move(shares)](std::vector<stdfs::path> roots) {
            for (stdfs::path& one : roots) {
                Place place;

                place.group = Place::Group::volume;
                place.where = std::move(one);

                made->push_back(std::move(place));
            }

            for (const stdfs::path& one : shares) {
                const bool listed = std::any_of(made->begin(), made->end(), [&one](const Place& mine) {
                    return mine.group == Place::Group::share &&
                           folded(talcite::fs::to_string(mine.where)) == folded(talcite::fs::to_string(one));
                });

                if (listed || one.empty()) continue;

                Place place;

                place.group = Place::Group::share;
                place.where = one;

                made->push_back(std::move(place));
            }

            for (const stdfs::path& one : libraries) {
                Place place;

                place.group = Place::Group::library;
                place.where = one;

                made->push_back(std::move(place));
            }

            return std::move(*made);
        });
}

// The nearest existing folder: the given one, and when it is gone, the ones above it in turn, up to
// the root of the volume. A volume that is not there at all (a disconnected share, a removed USB
// stick) gives an empty path, which means "This computer". A link counts as a folder; where it leads
// only reading it will tell.
talcite::Promise<stdfs::path> reached(stdfs::path where) {
    if (where.empty()) return talcite::ready(stdfs::path{});

    return talcite::fs::kind(where).then([where](talcite::fs::Kind told) {
        if (told == talcite::fs::Kind::folder || told == talcite::fs::Kind::link)
            return talcite::ready(stdfs::path(where));

        return reached(above(where));
    });
}

// The details of one place, on the pool: for a volume or a share, the label, the file system, the
// space and what stands behind the letter; for a library, whether its root exists and what its
// description says. A volume the system said nothing about (a disconnected network drive, an empty
// card reader) is unavailable. A known folder has already been checked.
//
// A library root that is there but holds no library in use (erased, or forgotten, perhaps on
// another computer) is `vacant`, and the screen forgets it. A description that cannot be read
// keeps the row without a realm: a damaged file is not a reason to lose the way back.
talcite::Promise<Place> detailed(Place one) {
    if (one.group == Place::Group::folder)
        return talcite::ready(Place(std::move(one)));

    if (one.group == Place::Group::library)
        return talcite::fs::kind(one.where).then([one](talcite::fs::Kind told) mutable -> talcite::Promise<Place> {
            one.reachable = told == talcite::fs::Kind::folder || told == talcite::fs::Kind::link;

            if (!one.reachable) return talcite::ready(Place(std::move(one)));

            return shelf::surveyed(one.where, codecs::json()).then([one](shelf::Den den) mutable {
                if (den.state == shelf::Den::State::active && den.library) one.realm = den.library->realm;

                one.vacant = den.state == shelf::Den::State::none || den.state == shelf::Den::State::forgotten;

                return one;
            });
        });

    return talcite::fs::volume(one.where).then([one](talcite::fs::Volume told) mutable {
        one.reachable = !told.format.empty() || told.space.total > 0;
        one.volume = std::move(told);

        return one;
    });
}

// A share's refusal in one sentence, in the program's language. The address is written in the
// system's notation, without the rest of the path: the share refuses, not a folder in it. On a
// credentials conflict (Windows, error 1219) the sentence speaks of the server, because one account
// holds for the whole server. A refusal without a name gets the system's own sentence.
std::string refusal(talcite::fs::Refused why, const talcite::fs::Share& one, const std::string& told) {
    const Lang& said = Lang::instance();

    talcite::fs::Share root = one;

    root.rest.clear();

    if (why == talcite::fs::Refused::conflict) root.name.clear();

    const std::string address = talcite::fs::written(root);

    switch (why) {
        case talcite::fs::Refused::login: return filled(said.get("share", "refused", "login"), {address});
        case talcite::fs::Refused::missing: return filled(said.get("share", "refused", "missing"), {address});
        case talcite::fs::Refused::network: return filled(said.get("share", "refused", "network"), {address});
        case talcite::fs::Refused::conflict: return filled(said.get("share", "refused", "conflict"), {address});
        case talcite::fs::Refused::unsupported: return filled(said.get("share", "refused", "unsupported"), {address});
        case talcite::fs::Refused::none:
        case talcite::fs::Refused::other: break;
    }

    return filled(said.get("share", "refused", "other"), {address, told});
}

}
