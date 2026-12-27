#include "samples.hpp"

#include <algorithm>
#include <optional>

#include "tal/archive.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"

#include "tal/testing.hpp"

// What more than one file of the trials makes: the records of the National Library of Poland and
// comics.

namespace twa::trial {

using tal::Path;

namespace {

// A page of `wide` by `high` pixels, as the head of a GIF says them.
std::string drawn(int wide, int high) {
    std::string made = "GIF89a";

    for (const int side : {wide, high}) {
        made += static_cast<char>(side & 0xFF);
        made += static_cast<char>((side >> 8) & 0xFF);
    }

    return made + std::string(20, '\0');
}

}

// The field of MARC `tag` with the subfields `parts`, one letter and its value each.
std::string field_of(const std::string& tag, const std::vector<std::pair<std::string, std::string>>& parts) {
    std::string made = R"({")" + tag + R"(":{"ind1":" ","ind2":" ","subfields":[)";

    for (std::size_t at = 0; at < parts.size(); ++at) made += (at > 0 ? "," : "") + (R"({")" + parts[at].first + R"(":")" + parts[at].second + R"("})");

    return made + "]}}";
}

// A record of the library numbered `id`, of the kind `kind` and the year `year`, with `fields`.
std::string record(int id, const std::string& kind, const std::string& year, const std::vector<std::string>& fields) {
    std::string made = R"({"id":)" + std::to_string(id) + R"(,"kind":")" + kind + R"(","publicationYear":")" + year + R"(","marc":{"leader":"04230nim a2201069 i 4500","fields":[{"001":"b"},{"008":"070608s2007    pl nnn         nn   pol  "})";

    for (const std::string& one : fields) made += "," + one;

    return made + "]}}";
}

// The answer of the library with `records`.
std::string answer(const std::vector<std::string>& records) {
    std::string made = R"({"nextPage":"","bibs":[)";

    for (std::size_t at = 0; at < records.size(); ++at) made += (at > 0 ? "," : "") + records[at];

    return made + "]}";
}

// What a ComicInfo.xml of `fields` holds.
std::string info(const std::string& fields) { return R"(<?xml version="1.0" encoding="utf-8"?><ComicInfo xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance">)" + fields + "</ComicInfo>"; }

// A comic at `where` of the desk, a zip of `pages` pages `wide` pixels wide, with `told` as its
// ComicInfo.xml when it is given.
void write_comic(Desk& desk, const std::string& where, std::size_t pages, const std::string& told, int wide) {
    const tal::Port<tal::fs::Files> files{desk.memory};
    std::vector<tal::archive::Piece> pieces;

    desk.make_folder("/T");
    desk.make_folder(Path{where}.parent().text());

    for (std::size_t at = 1; at <= pages; ++at) {
        const std::string page = "/T/" + std::to_string(at) + ".gif";

        desk.write_file(page, drawn(wide, wide * 3 / 2));
        pieces.push_back({Path{page}, Path{"strony/" + std::to_string(at) + ".gif"}});
    }

    if (!told.empty()) {
        desk.write_file("/T/ComicInfo.xml", told);
        pieces.push_back({Path{"/T/ComicInfo.xml"}, Path{"ComicInfo.xml"}});
    }

    if (pieces.empty()) {
        desk.write_file("/T/nic.txt", "n");
        pieces.push_back({Path{"/T/nic.txt"}, Path{"nic.txt"}});
    }

    (void)tal::wait(desk.loop, tal::archive::packed(Path{"/T/made.zip"}, tal::archive::Format::zip, pieces, files));
    tal::wait(desk.loop, desk.memory->move(Path{"/T/made.zip"}, Path{where}));
}

}
