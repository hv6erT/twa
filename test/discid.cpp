#include <chrono>
#include <optional>
#include <string>
#include <vector>

#include "tal/bytes.hpp"

#include "tal/testing.hpp"

#include "discid.hpp"

// The disc ID of MusicBrainz from the table of contents in the log of a rip or in a cue sheet:
// the example MusicBrainz gives of its calculation, as EAC, XLD and a cue sheet tell it.

namespace {

using namespace std::chrono_literals;

// The disc of the example of MusicBrainz: six tracks, ending at 95462.
const twa::Toc example{1, 6, 95462, {150, 15363, 32314, 46592, 63414, 80489}};

constexpr std::string_view example_id = "49HHV7Eb8UKF3aQiNmu1GR8vKTY-";

// The table of a log of EAC of the example, a data track after it when `data`.
std::string eac_log(bool data) {
    std::string made = "Exact Audio Copy V1.6 from 23. October 2020\r\n\r\nTOC of the extracted CD\r\n\r\n"
                       "     Track |   Start  |  Length  | Start sector | End sector \r\n"
                       "    ---------------------------------------------------------\r\n"
                       "        1  |  0:00.00 |  3:22.63 |         0    |    15212   \r\n"
                       "        2  |  3:22.63 |  3:46.01 |     15213    |    32163   \r\n"
                       "        3  |  7:08.64 |  3:10.28 |     32164    |    46441   \r\n"
                       "        4  | 10:19.17 |  3:44.22 |     46442    |    63263   \r\n"
                       "        5  | 14:03.39 |  3:47.50 |     63264    |    80338   \r\n"
                       "        6  | 17:51.14 |  3:19.48 |     80339    |    95311   \r\n";

    if (data) made += "        7  | 23:42.62 |  9:00.00 |    106712    |   147211   \r\n";

    return made + "\r\n\r\nRange status and errors\r\n        1  |  0:00.00 |  0:00.00 |         1    |        2   \r\n";
}

// The cue sheet of one image of the example.
constexpr std::string_view cue = "REM GENRE Rock\nPERFORMER \"Band\"\nFILE \"Album.flac\" WAVE\n"
                                 "  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n"
                                 "  TRACK 02 AUDIO\n    INDEX 00 03:20:00\n    INDEX 01 03:22:63\n"
                                 "  TRACK 03 AUDIO\n    INDEX 01 07:08:64\n"
                                 "  TRACK 04 AUDIO\n    INDEX 01 10:19:17\n"
                                 "  TRACK 05 AUDIO\n    INDEX 01 14:03:39\n"
                                 "  TRACK 06 AUDIO\n    INDEX 01 17:51:14\n";

}

// The disc ID of the example; the same from the log of EAC, its data track left out, and from it
// written in UTF-16 as EAC writes it; from a cue sheet of one image of the length of the disc. A
// log without a table, a sheet of many files and one without the length tell none.
TRIAL("Music: the disc ID from a log or a cue sheet") {
    SAME(twa::disc_id(example), std::string{example_id});
    SAME(twa::toc_of_log(eac_log(false)), std::optional<twa::Toc>{example});
    SAME(twa::toc_of_log(eac_log(true)), std::optional<twa::Toc>{example});

    std::string wide = "\xFF\xFE";

    for (const char one : eac_log(true)) {
        wide += one;
        wide += '\0';
    }

    SAME(twa::text_decoded(tal::bytes(wide)), eac_log(true));
    SAME(twa::text_decoded(tal::bytes("\xEF\xBB\xBFzażółć")), std::string{"zażółć"});
    SAME(twa::disc_id(*twa::toc_of_log(twa::text_decoded(tal::bytes(wide)))), std::string{example_id});

    SAME(twa::toc_of_cue(cue, 1270827ms), std::optional<twa::Toc>{example});
    SAME(twa::toc_of_cue(cue, std::nullopt), std::optional<twa::Toc>{});
    SAME(twa::toc_of_cue(std::string{cue} + "FILE \"Bonus.flac\" WAVE\n  TRACK 07 AUDIO\n    INDEX 01 00:00:00\n", 1270827ms), std::optional<twa::Toc>{});
    SAME(twa::toc_of_log("Exact Audio Copy\r\nno table\r\n"), std::optional<twa::Toc>{});
    SAME(twa::toc_of_cue("FILE \"a.flac\" WAVE\n  TRACK 01 AUDIO\n    INDEX 01 999999999:00:00\n", 1270827ms), std::optional<twa::Toc>{});
    SAME(twa::toc_of_cue(cue, std::chrono::milliseconds{std::chrono::hours{24 * 365}}), std::optional<twa::Toc>{});
}
