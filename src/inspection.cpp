#include "twa/shelf.hpp"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>

#include "talcite/fs.hpp"
#include "talcite/seam.hpp"
#include "twa/codecs.hpp"
#include "twa/nfo.hpp"
#include "probes.hpp"

namespace twa::shelf {

namespace stdfs = std::filesystem;

// **Tani sprawdzian przed propozycją** (L4): czy w tym, co panel już przeczytał, stoją co najmniej
// trzy rzeczy, które wyglądają na film — wideo albo katalog z rokiem w nazwie (cztery cyfry 1900–2099
// oddzielone od reszty). Dysku nie pyta; dopiero gdy wypada „tak", panele zaglądają głębiej
// (`inspected`). Bez tego każde wejście do katalogu na NAS-ie czytałoby dwieście wpisów w głąb.
bool promising(std::span<const talcite::fs::Entry> listed) {
    const auto dated = [](const std::string& name) {
        for (std::size_t at = 0; at + 4 <= name.size(); ++at) {
            const bool alone = (at == 0 || name[at - 1] < '0' || name[at - 1] > '9') &&
                               (at + 4 == name.size() || name[at + 4] < '0' || name[at + 4] > '9');

            if (!alone) continue;

            const std::string_view four{name.data() + at, 4};

            if ((four.starts_with("19") || four.starts_with("20")) &&
                std::all_of(four.begin(), four.end(), [](char one) { return one >= '0' && one <= '9'; }))
                return true;
        }

        return false;
    };

    std::size_t made = 0;

    for (const talcite::fs::Entry& one : listed) {
        const std::string name = talcite::fs::to_string(one.where.filename());

        if (name.empty() || name.front() == '.') continue;

        const bool film = one.kind == talcite::fs::Kind::folder ? dated(name) : media(one.where) == Media::video;

        if (film && ++made >= 3) return true;
    }

    return false;
}

// Rozpoznanie katalogu przed oknem `Library settings`: dziedzina z rodzaju mediów w korzeniu
// i dwa poziomy niżej (muzyka leży `Artysta/Album/utwór`), układ z większości głosów
// `Nfo::layout()` po znalezionych NFO. Ograniczone do `most` wpisów i tylu samo NFO, bo okno
// otwiera się po nim — nie ma prawa czytać całego dysku. Bez dostawcy XML układu nie ma i
// `described` jest zerem; dziedzina liczy się dalej. Dziedzina przy remisie: filmy, bo to
// najczęstsza biblioteka i tak było w oknie od początku.
Inspection inspected(const stdfs::path& root, codecs::Xml codec,
                std::size_t most) {
    constexpr int depth = 2;

    Inspection made;

    std::error_code why;

    std::size_t seen = 0;
    std::size_t video = 0;
    std::size_t audio = 0;
    std::size_t book = 0;
    std::map<Layout, std::size_t> votes;
    std::size_t read = 0;

    const auto counted = [&](const stdfs::path& file) {
        switch (media(file)) {
            case Media::video: ++video; break;
            case Media::audio: ++audio; break;
            case Media::book: ++book; break;
            default: break;
        }
    };

    const auto voted = [&](const stdfs::path& file) {
        if (!codec.bound() || read >= most || media(file) != Media::nfo) return false;

        ++read;

        try {
            Nfo one{codec};

            one.bytes(slurped(file));

            if (const std::optional<Layout> layout = one.layout()) ++votes[*layout];
        } catch (const std::exception&) {
            return false;
        }

        return true;
    };

    // Katalog na głębokości `level` pod korzeniem: prawda, gdy w nim albo pod nim stało NFO.
    const auto walked = [&](const auto& self, const stdfs::path& folder, int level) -> bool {
        bool noted = false;

        for (const stdfs::directory_entry& one : stdfs::directory_iterator{folder, why}) {
            if (++seen > most) break;

            if (one.is_symlink(why)) continue;

            if (one.is_directory(why)) {
                if (level < depth && self(self, one.path(), level + 1)) noted = true;

                continue;
            }

            counted(one.path());

            if (voted(one.path())) noted = true;
        }

        return noted;
    };

    for (const stdfs::directory_entry& one : stdfs::directory_iterator{root, why}) {
        if (++seen > most) break;

        if (one.is_symlink(why)) continue;

        if (!one.is_directory(why)) {
            counted(one.path());

            if (voted(one.path())) ++made.described;

            continue;
        }

        ++made.folders;

        if (walked(walked, one.path(), 1)) ++made.described;
    }

    if (video + audio + book > 0) {
        if (video >= audio && video >= book) made.realm = Realm::film;
        else if (audio >= book) made.realm = Realm::music;
        else made.realm = Realm::book;
    }

    std::size_t best = 0;

    for (const auto& [layout, count] : votes)
        if (count > best) {
            best = count;
            made.layout = layout;
        }

    return made;
}

}
