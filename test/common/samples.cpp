#include "samples.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <optional>

#include "tal/archive.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "tal/testing.hpp"

#include "comicfiles.hpp"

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

// A comic at `where` of the desk, an archive of `format` of `pages` pages `wide` pixels wide, with
// `told` as its ComicInfo.xml when it is given.
void write_comic(Desk& desk, const std::string& where, std::size_t pages, const std::string& told, int wide, tal::archive::Format format) {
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

    (void)tal::wait(desk.loop, tal::archive::packed(Path{"/T/made.zip"}, format, pieces, files));
    tal::wait(desk.loop, desk.memory->move(Path{"/T/made.zip"}, Path{where}));
}

// The files of the archive at `where` of the desk, in their order, each with
// the sum of what it holds; empty for what cannot be opened.
std::string members_of(Desk& desk, const std::string& where) {
    std::string made;

    try {
        const std::optional<twa::Unbound> opened = tal::wait(desk.loop, twa::comic_opened(tal::Port<tal::fs::Files>{desk.memory}, Path{where}));

        for (std::size_t at = 0; opened && at < opened->listed->members.size(); ++at) {
            const tal::archive::Member& one = opened->listed->members[at];

            if (one.type != tal::fs::Type::file) continue;

            const std::map<std::size_t, tal::Bytes> read = tal::wait(desk.loop, twa::members_read(*opened, {at}, static_cast<std::size_t>(one.size) + 1));

            made += one.stored + " " + std::to_string(std::hash<std::string>{}(tal::text::of(read.at(at)))) + "\n";
        }
    } catch (const tal::Trouble&) {
    }

    return made;
}

}
