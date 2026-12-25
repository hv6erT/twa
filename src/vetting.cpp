#include "vetting.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <utility>

#include "tal/pixels.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "said.hpp"

// The sieve of a library: what of the files coming in goes in, what stays where it was (junk) and
// what never goes in (blocked), by the name of a file and by the first bytes it holds.

namespace twa {

namespace {

// The names of the files a system leaves beside others, in lower case.
constexpr std::array<std::string_view, 4> system_names{"thumbs.db", "ehthumbs.db", ".ds_store", "desktop.ini"};

// The endings of pictures, in lower case: kept only when named as artwork (`artwork`).
constexpr std::array<std::string_view, 6> picture_endings{"jpg", "jpeg", "png", "webp", "gif", "tbn"};

// The words a picture of artwork is named by, alone or after "-" ("Heat (1995)-poster.jpg").
constexpr std::array<std::string_view, 17> artwork_words{"poster", "fanart", "cover", "folder", "front", "back", "banner", "logo", "clearlogo", "clearart", "thumb", "landscape",
                                                         "disc", "discart", "backdrop", "background", "keyart"};

// The starts of a description in XML that a media server reads, in lower case.
constexpr std::array<std::string_view, 6> description_starts{"<?xml", "<movie", "<tvshow", "<episodedetails", "<album", "<artist"};

// The endings of links to websites, of checksums and of torrents, in lower case.
constexpr std::array<std::string_view, 5> link_endings{"url", "website", "webloc", "html", "htm"};

constexpr std::array<std::string_view, 6> checksum_endings{"sfv", "md5", "sha1", "sha256", "par2", "crc"};

// Whether `one` is among `all`.
template <typename List>
bool among(std::string_view one, const List& all) {
    return std::find(all.begin(), all.end(), one) != all.end();
}

// Whether `head`, the first bytes of a file, are those of a program: a Windows one (MZ), a Linux
// one (ELF), a Mac one (Mach-O, fat or thin) or a script that names its interpreter ("#!").
bool program(const tal::Bytes& head) {
    const auto starts = [&head](std::initializer_list<unsigned char> magic) {
        if (head.size() < magic.size()) return false;

        std::size_t at = 0;

        for (const unsigned char one : magic)
            if (std::to_integer<unsigned char>(head[at++]) != one) return false;

        return true;
    };

    return starts({'M', 'Z'}) || starts({0x7F, 'E', 'L', 'F'}) || starts({0xFE, 0xED, 0xFA, 0xCE}) || starts({0xCE, 0xFA, 0xED, 0xFE}) || starts({0xFE, 0xED, 0xFA, 0xCF}) ||
           starts({0xCF, 0xFA, 0xED, 0xFE}) || starts({0xCA, 0xFE, 0xBA, 0xBE}) || starts({'#', '!'});
}

// Whether `head`, the first bytes of an .nfo, begin a description in XML (`description_starts`),
// past a mark of UTF-8 and white space.
bool described(const tal::Bytes& head) {
    std::string text = tal::text::lowered(tal::text::of(head));

    if (text.starts_with("\xEF\xBB\xBF")) text.erase(0, 3);

    text.erase(0, std::min(text.find_first_not_of(" \t\r\n"), text.size()));

    return std::any_of(description_starts.begin(), description_starts.end(), [&text](std::string_view start) { return text.starts_with(start); });
}

// Whether `ending`, in lower case, is that of an archive: rar, zip, 7z, or a part of a split one
// ("r00", "001").
bool archive(std::string_view ending) {
    if (ending == "rar" || ending == "zip" || ending == "7z") return true;

    const bool numbered = ending.size() == 3 && std::all_of(ending.begin() + 1, ending.end(), [](char one) { return one >= '0' && one <= '9'; });

    return numbered && (ending[0] == 'r' || (ending[0] >= '0' && ending[0] <= '9'));
}

// Whether a word of `text`, in lower case and parted by what is no letter nor digit, is `word`.
bool worded(std::string_view text, std::string_view word) {
    std::size_t at = 0;

    while (at < text.size()) {
        const auto letter = [](char one) { return (one >= 'a' && one <= 'z') || (one >= '0' && one <= '9'); };
        std::size_t end = at;

        while (end < text.size() && letter(text[end])) ++end;

        if (text.substr(at, end - at) == word) return true;

        at = end + 1;
    }

    return false;
}

}

// Whether the picture named `stem` (in lower case) is artwork: a word of `artwork_words` alone, or
// after the last "-", or a season's ("season01-poster").
bool artwork_named(std::string_view stem) {
    const std::size_t dash = stem.rfind('-');
    const std::string_view word = dash == std::string_view::npos ? stem : stem.substr(dash + 1);

    return among(word, artwork_words);
}

// What the sieve `rules` says of the file at `place` (its path under what comes in, parted by "/",
// or its name alone) whose first bytes are `head`. An ending on the list of the blocked is blocked
// as a program; so is what holds a program whatever its name. What a system leaves beside files and
// a sample (a word of its path) are junk. An .nfo goes in as a description when it is one in XML,
// else it is the release's own, junk. An archive is junk, to be unpacked first. An ending on the
// list of the kept goes in, a picture only when named as artwork, and so does a note named on its
// own list; one on the list of junk is junk by what it is; a playlist is junk too, unless it lists
// what lies beside it (told by who sees that); any other is junk of an unknown kind.
Vetted vetted(std::string_view place, const tal::Bytes& head, const Vetting& rules) {
    const std::string lowered = tal::text::lowered(place);
    const tal::Path path{lowered};
    const std::string name{path.name()};
    const std::string ending{path.extension()};

    if (among(ending, rules.blocked)) return Vetted{Lot::blocked, Ground::executable};

    if (program(head)) return Vetted{Lot::blocked, Ground::program};

    if (among(std::string_view{name}, system_names) || name.starts_with("._")) return Vetted{Lot::junk, Ground::system};

    if (worded(lowered, "sample")) return Vetted{Lot::junk, Ground::sample};

    if (among(name, rules.notes)) return Vetted{Lot::kept, Ground::kind};

    if (ending == "nfo") return described(head) ? Vetted{Lot::kept, Ground::description} : Vetted{Lot::junk, Ground::foreign_description};

    if (archive(ending)) return Vetted{Lot::junk, Ground::archive};

    if (among(ending, rules.kept)) {
        if (among(std::string_view{ending}, picture_endings) && !artwork_named(path.stem())) return Vetted{Lot::junk, Ground::picture};

        return Vetted{Lot::kept, Ground::kind};
    }

    if (among(ending, rules.junk)) {
        if (ending == "txt") return Vetted{Lot::junk, Ground::note};

        if (among(std::string_view{ending}, link_endings)) return Vetted{Lot::junk, Ground::link};

        if (among(std::string_view{ending}, checksum_endings)) return Vetted{Lot::junk, Ground::checksum};

        if (ending == "torrent") return Vetted{Lot::junk, Ground::torrent};

        return Vetted{Lot::junk, Ground::listed};
    }

    if (ending == "m3u" || ending == "m3u8") return Vetted{Lot::junk, Ground::playlist};

    return Vetted{Lot::junk, Ground::unknown};
}

// Whether `name` is of a picture by its ending (in any case).
bool picture_named(std::string_view name) {
    const tal::Path path{tal::text::lowered(name)};

    return among(std::string_view{path.extension()}, picture_endings);
}

// The head of the file `one` held in the memory, while its size and its time of change are as
// they were when it was kept; none of a file not kept, or changed since.
const FileHead* SieveMemory::recalled(const tal::fs::Entry& one) const {
    const auto found = held_.find(std::string{one.where.stored()});

    if (found == held_.end() || found->second.size != one.size || found->second.modified != one.modified) return nullptr;

    return &found->second.head;
}

// `head` kept as the head of the file `one` as it is now, in place of what was kept of it.
void SieveMemory::keep(const tal::fs::Entry& one, FileHead head) { held_[std::string{one.where.stored()}] = Held{one.size, one.modified, std::move(head)}; }

// The head of the file `one` of `files` that the sieve reads: its first `head_bytes`, and of a
// picture (`picture_named`) its width out of its first `picture_glance`, read at once (the size
// stands there in nearly every picture, and a second trip across a share is spared). As `memory`
// holds it while the file has not changed, else read and kept there; empty, and not kept, when it
// cannot be read.
tal::Task<FileHead> head_read(tal::Port<tal::fs::Files> files, tal::fs::Entry one, std::shared_ptr<SieveMemory> memory) {
    if (const FileHead* held = memory->recalled(one)) co_return *held;

    const bool picture = picture_named(one.where.name());
    std::optional<tal::Bytes> read;
    FileHead made;

    try {
        read = co_await files->read(one.where, tal::fs::Range{0, picture ? picture_glance : head_bytes});
    } catch (const tal::Trouble&) {
    }

    if (!read) co_return made;

    if (picture)
        if (const std::optional<tal::media::Size> size = tal::media::size_of(*read)) made.wide = static_cast<int>(size->width);

    if (read->size() > head_bytes) read->resize(head_bytes);

    made.bytes = std::move(*read);
    memory->keep(one, made);

    co_return made;
}

// What the sieve `rules` says of the file `one` of `files` at `place` (`vetted`), by its head
// (`head_read`, through `memory`); one that cannot be read is judged by its name alone.
tal::Task<Vetted> vetted(tal::Port<tal::fs::Files> files, tal::fs::Entry one, std::string place, Vetting rules, std::shared_ptr<SieveMemory> memory) {
    const FileHead head = co_await head_read(std::move(files), std::move(one), std::move(memory));

    co_return vetted(place, head.bytes, rules);
}

// Why the sieve kept a file out, or took it in, in words.
std::string ground_said(Ground one) {
    switch (one) {
        case Ground::kind: return said::vetting::kind();
        case Ground::description: return said::vetting::description();
        case Ground::picture: return said::vetting::picture();
        case Ground::note: return said::vetting::note();
        case Ground::link: return said::vetting::link();
        case Ground::sample: return said::vetting::sample();
        case Ground::system: return said::vetting::system();
        case Ground::checksum: return said::vetting::checksum();
        case Ground::torrent: return said::vetting::torrent();
        case Ground::archive: return said::vetting::archive();
        case Ground::foreign_description: return said::vetting::foreign_description();
        case Ground::playlist: return said::vetting::playlist();
        case Ground::listed: return said::vetting::listed();
        case Ground::unknown: return said::vetting::unknown();
        case Ground::executable: return said::vetting::executable();
        case Ground::program: return said::vetting::program();
    }

    return {};
}

// The endings `text` gives, parted by commas, semicolons or spaces: in lower case, without a dot
// before them, each once, in their order.
std::vector<std::string> endings_of(std::string_view text) {
    std::vector<std::string> made;
    std::string one;

    const auto ended = [&made, &one] {
        while (!one.empty() && one.front() == '.') one.erase(0, 1);

        one = tal::text::lowered(one);

        if (!one.empty() && !among(std::string_view{one}, made)) made.push_back(one);

        one.clear();
    };

    for (const char letter : text) {
        if (letter == ',' || letter == ';' || letter == ' ' || letter == '\t') ended();
        else one += letter;
    }

    ended();

    return made;
}

// `endings` as a line says them: parted by ", ".
std::string endings_said(const std::vector<std::string>& endings) {
    std::string made;

    for (const std::string& one : endings) made += (made.empty() ? "" : ", ") + one;

    return made;
}

}
