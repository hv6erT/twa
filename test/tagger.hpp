#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "talcite/bytes.hpp"
#include "talcite/meta.hpp"
#include "twa/codecs.hpp"

// A fake tag provider for the music trials and the titles of videos: a trial file consists of lines
// "scheme|key|value",
// and the provider reads them through the same `Reader` through which the real one reads MP3, so
// the scan and the plan take the real path through the disk and the seam, without audio files.
class Faked final : public talcite::MetaProvider {
public:
    std::atomic<int> asked{0};

    // The provider's name.
    [[nodiscard]] std::string_view name() const override { return "fake tags"; }

    // Counts the call in `asked` and parses the file's lines into fields; a line with the scheme
    // "type" sets the type, an unknown scheme counts as ID3v2, and a line without two separators
    // is skipped. Always succeeds (empty string).
    [[nodiscard]] std::string describe(talcite::meta::Reader& from, talcite::meta::Description& into) override {
        ++asked;

        const std::string all = talcite::text(from.read(0, static_cast<std::size_t>(from.size())));
        std::size_t at = 0;

        while (at < all.size()) {
            const std::size_t end = std::min(all.find('\n', at), all.size());
            const std::string line = all.substr(at, end - at);
            const std::size_t one = line.find('|');
            const std::size_t two = one == std::string::npos ? one : line.find('|', one + 1);

            at = end + 1;

            if (two == std::string::npos) continue;

            const std::string scheme = line.substr(0, one);

            if (scheme == "type") {
                into.type = line.substr(two + 1);
                continue;
            }

            using talcite::meta::Scheme;

            const Scheme chosen = scheme == "vorbis"     ? Scheme::vorbis
                                  : scheme == "itunes"   ? Scheme::itunes
                                  : scheme == "matroska" ? Scheme::matroska
                                                         : Scheme::id3v2;

            into.fields.push_back({chosen, line.substr(one + 1, two - one - 1), line.substr(two + 1)});
        }

        return {};
    }

    // The fake has no cover art and always refuses.
    [[nodiscard]] std::string picture(talcite::meta::Reader&, std::size_t, talcite::Bytes&) override { return "no pictures"; }
};

// Readers that use the fake tag provider, with the given XML codec.
[[nodiscard]] inline twa::codecs::Readers faked(twa::codecs::Xml xml = {}) {
    return twa::codecs::Readers{std::move(xml), twa::codecs::Meta{std::make_shared<Faked>()}};
}

// The tags of a track in the ID3v2.4 spelling, as Picard writes them.
[[nodiscard]] inline std::string id3(const std::string& album, const std::string& artist, const std::string& track,
                                     const std::string& title, const std::string& more = {}) {
    return "id3v2|TALB|" + album + "\nid3v2|TPE2|" + artist + "\nid3v2|TPE1|" + artist + "\nid3v2|TRCK|" + track +
           "\nid3v2|TIT2|" + title + "\n" + more;
}
