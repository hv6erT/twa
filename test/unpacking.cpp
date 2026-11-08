#include "twa/panels.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "talcite/archive.hpp"
#include "talcite/bytes.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/keybar.hpp"
#include "talcite/keybaritem.hpp"
#include "talcite/loop.hpp"
#include "talcite/menu.hpp"
#include "talcite/menubar.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/modals.hpp"
#include "talcite/snapshot.hpp"
#include "talcite/span.hpp"
#include "twa/clashdialog.hpp"
#include "twa/event.hpp"
#include "twa/panel.hpp"
#include "twa/settings.hpp"
#include "twa/viewscreen.hpp"

#include "archives.hpp"
#include "prompts.hpp"
#include "tal/testing.hpp"
#include "stage.hpp"

// Archives in the panels: entered as read-only folders, their members viewed and opened through
// twa's scratch folder, extracted by F5 and by File > Unpack…, with what an extraction leaves out
// told at its end. The archives are built here byte by byte: tar, and ZIP with stored members, so
// that no unpacker is needed and every name is the one the trial means; an archive inside an
// archive is a level below.

namespace {

namespace stdfs = std::filesystem;

// One member of an archive built here: its name (a folder's ends with a slash) and content.
struct Packed {
    std::string name;
    std::string data;
};

// Writes the text to the file, replacing it.
void put(const stdfs::path& where, std::string_view what) {
    std::ofstream out{where, std::ios::binary | std::ios::trunc};

    out.write(what.data(), static_cast<std::streamsize>(what.size()));
}

// The text of the file, empty when it cannot be read.
std::string read_file(const stdfs::path& where) {
    std::ifstream in{where, std::ios::binary};

    return {std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

// The octal field of `much` bytes holding `value`, NUL at the end.
void octal(std::string& header, std::size_t at, std::size_t much, std::uint64_t value) {
    for (std::size_t one = much - 1; one-- > 0;) {
        header[at + one] = static_cast<char>('0' + (value & 7U));
        value >>= 3;
    }

    header[at + much - 1] = '\0';
}

// A tar of the members: a ustar header each, with its checksum, the data padded to whole blocks,
// and two blocks of zeros at the end.
std::string tar_of(const std::vector<Packed>& members) {
    std::string made;

    for (const Packed& one : members) {
        const bool folder = one.name.ends_with('/');

        std::string header(512, '\0');

        std::copy_n(one.name.begin(), std::min<std::size_t>(one.name.size(), 100), header.begin());

        octal(header, 100, 8, folder ? 0755 : 0644);
        octal(header, 108, 8, 1000);
        octal(header, 116, 8, 1000);
        octal(header, 124, 12, one.data.size());
        octal(header, 136, 12, 1'700'000'000);

        header[156] = folder ? '5' : '0';

        std::copy_n("ustar", 6, header.begin() + 257);

        header[263] = '0';
        header[264] = '0';

        std::fill_n(header.begin() + 148, 8, ' ');

        unsigned sum = 0;

        for (const char each : header) sum += static_cast<unsigned char>(each);

        octal(header, 148, 7, sum);
        header[155] = ' ';

        made += header;
        made += one.data;
        made.resize(made.size() + (512 - one.data.size() % 512) % 512, '\0');
    }

    made.resize(made.size() + 1024, '\0');

    return made;
}

// The CRC-32 of the text, bit by bit.
std::uint32_t crc_of(std::string_view text) {
    std::uint32_t made = 0xFFFFFFFFU;

    for (const char one : text) {
        made ^= static_cast<unsigned char>(one);

        for (int bit = 0; bit < 8; ++bit) made = (made & 1U) != 0 ? (made >> 1) ^ 0xEDB88320U : made >> 1;
    }

    return ~made;
}

// Appends a little-endian number of `much` bytes.
void le(std::string& into, std::uint64_t value, std::size_t much) {
    for (std::size_t at = 0; at < much; ++at) into.push_back(static_cast<char>((value >> (8 * at)) & 0xFF));
}

// A ZIP of the members, every one stored, as a Unix packer writes them.
std::string zip_of(const std::vector<Packed>& members) {
    std::string made;
    std::string central;

    for (const Packed& one : members) {
        const std::uint64_t offset = made.size();
        const std::uint32_t crc = crc_of(one.data);
        const bool folder = one.name.ends_with('/');

        le(made, 0x04034b50, 4);
        le(made, 20, 2);
        le(made, 0, 2);
        le(made, 0, 2);
        le(made, 0x6000, 2);
        le(made, 0x5821, 2);
        le(made, crc, 4);
        le(made, one.data.size(), 4);
        le(made, one.data.size(), 4);
        le(made, one.name.size(), 2);
        le(made, 0, 2);
        made += one.name;
        made += one.data;

        le(central, 0x02014b50, 4);
        le(central, 0x031E, 2);
        le(central, 20, 2);
        le(central, 0, 2);
        le(central, 0, 2);
        le(central, 0x6000, 2);
        le(central, 0x5821, 2);
        le(central, crc, 4);
        le(central, one.data.size(), 4);
        le(central, one.data.size(), 4);
        le(central, one.name.size(), 2);
        le(central, 0, 2);
        le(central, 0, 2);
        le(central, 0, 2);
        le(central, 0, 2);
        le(central, (folder ? 040755U : 0100644U) << 16, 4);
        le(central, offset, 4);
        central += one.name;
    }

    const std::uint64_t directory = made.size();

    made += central;

    le(made, 0x06054b50, 4);
    le(made, 0, 2);
    le(made, 0, 2);
    le(made, members.size(), 2);
    le(made, members.size(), 2);
    le(made, central.size(), 4);
    le(made, directory, 4);
    le(made, 0, 2);

    return made;
}

// The members most trials use: a folder with a file, and a file at the root.
const std::vector<Packed>& usual() {
    static const std::vector<Packed> made{{"docs/", ""}, {"docs/c.txt", "ccc"}, {"a.txt", "aaa"}};

    return made;
}

// A fresh folder with the archive `name` of the members, a file beside it and an empty `cel`.
stdfs::path laid(std::string_view folder, const std::string& name, const std::vector<Packed>& members) {
    const stdfs::path made = nooked(folder);

    std::error_code why;

    stdfs::create_directories(made / "cel", why);

    put(made / name, name.ends_with(".zip") ? zip_of(members) : tar_of(members));
    put(made / "obok.txt", "obok");

    return made;
}

// The row of the entry of that name in the panel, or nothing.
std::optional<std::size_t> row_of(const twa::ui::Panel& one, std::string_view name) {
    const std::vector<talcite::fs::Entry> all = one.entries();

    for (std::size_t at = 0; at < all.size(); ++at)
        if (talcite::fs::to_string(all[at].where.filename()) == name) return at;

    return std::nullopt;
}

// Puts the cursor of the panel on the entry of that name.
void aimed(twa::ui::Panel& one, std::string_view name) {
    const std::optional<std::size_t> at = row_of(one, name);

    OUGHT(at.has_value());

    if (at) one.table()->which(*at);
}

// Whether the panel shows the folder `where`, read.
bool showing(const twa::ui::Panel& one, const stdfs::path& where) { return one.location() == where && !one.entries().empty(); }

// The screen with the left panel in `where` and the right one in its `cel`, the left active.
void opened(talcite::Loop& loop, twa::ui::Panels& one, const stdfs::path& where) {
    one.visit(one.left(), where);
    one.visit(one.right(), where / "cel");

    OUGHT(awaited(loop, [&one, where] { return showing(*one.left(), where) && one.right()->location() == where / "cel"; }));

    one.left()->table()->focus();
}

// Enters the archive `name` in the left panel by Enter and waits for its root.
void entered(talcite::Loop& loop, twa::ui::Panels& one, const stdfs::path& where, const std::string& name) {
    aimed(*one.left(), name);

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one, file = where / name] { return showing(*one.left(), file) && one.left()->inside() != nullptr; }));
}

// The field of the key bar for the key FN.
const talcite::ui::KeyBarItem& field(const twa::ui::Panels& one, int number) { return *one.keybar()->items()[static_cast<std::size_t>(number - 1)]; }

// The File menu item at `at`.
talcite::ui::MenuItem* filed(const twa::ui::Panels& one, std::size_t at) {
    return dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[1]->children()[at].get());
}

}

// A folder of an archive is the panel's content as a folder of the disk is, `..` first, with the
// path through the archive's file: the title, the trail and `..` work as anywhere, while `where`
// stays empty, since no folder of the disk stands behind the entries. `..` says what the archive
// is; a folder on the disk afterwards is a plain folder again.
TRIAL("Archive panel: the members of a folder, under the path through the archive's file") {
    const stdfs::path where = laid("twa-archiwum-panel", "paczka.tar", usual());
    const stdfs::path file = where / "paczka.tar";
    const talcite::archive::Archive archive = talcite::archive::opened(file, {}).get();

    twa::ui::Panel one;

    one.hold(twa::ui::Inside{archive, {}, file, nullptr});

    SAME(one.location(), file);
    OUGHT(one.where().empty());
    OUGHT(one.inside() != nullptr);
    SAME(one.entries().size(), std::size_t{3});
    SAME(one.entries()[0].where, where);
    SAME(one.entries()[1].where, file / "docs");
    SAME(one.entries()[2].where, file / "a.txt");
    SAME(one.pointed().state, std::string{"TAR archive · read only · 2 files"});
    OUGHT(one.member(file / "a.txt") != nullptr && one.member(file / "a.txt")->size == 3);
    OUGHT(one.pointed().archived.has_value());

    one.hold(twa::ui::Inside{archive, "docs", file, nullptr});

    SAME(one.location(), file / "docs");
    SAME(one.entries().size(), std::size_t{2});
    SAME(one.entries()[0].where, file);
    SAME(one.entries()[1].where, file / "docs" / "c.txt");

    one.hold(where, {});

    OUGHT(one.inside() == nullptr);
    SAME(one.where(), where);
    OUGHT(one.member(file / "a.txt") == nullptr);
}

// Enter on a ZIP enters it, Enter on its folder walks in without the disk, and `..` leads up,
// the cursor on the folder we came out of, and at the root back to the folder that holds the file,
// the cursor on the file.
TRIAL("Screen: Enter on an archive enters it, and .. leads back out onto its file") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = laid("twa-archiwum-wejscie", "paczka.zip", usual());
    const stdfs::path file = where / "paczka.zip";

    opened(loop, one, where);
    entered(loop, one, where, "paczka.zip");

    aimed(*one.left(), "docs");

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one, &file] { return showing(*one.left(), file / "docs"); }));
    SAME(one.left()->entries()[1].where.filename(), stdfs::path{"c.txt"});

    one.left()->table()->which(0);

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one, &file] { return showing(*one.left(), file); }));
    SAME(one.left()->current()->where.filename(), stdfs::path{"docs"});

    one.left()->table()->which(0);

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one, &where] { return showing(*one.left(), where) && one.left()->inside() == nullptr; }));
    SAME(one.left()->current()->where.filename(), stdfs::path{"paczka.zip"});
}

// In an archive the key bar dims what would change it, F4, F6, F7 and F8, F5 says that it
// extracts, and the File menu dims the same; F8 asks nothing. Quick view names the member instead
// of reading a file that is not there. Out of the archive the bar is as before.
TRIAL("Screen: in an archive what would change it goes dim, and F5 says Unpack") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = laid("twa-archiwum-szare", "paczka.tar", usual());

    opened(loop, one, where);

    SAME(field(one, 5).text(), std::string{"Copy"});

    entered(loop, one, where, "paczka.tar");

    aimed(*one.left(), "a.txt");

    SAME(field(one, 5).text(), std::string{"Unpack"});
    OUGHT(field(one, 5).enabled());
    OUGHT(field(one, 3).enabled());

    for (const int number : {4, 6, 7, 8}) OUGHT(!field(one, number).enabled());

    OUGHT(filed(one, 3)->enabled() && filed(one, 5)->enabled());

    for (const std::size_t at : {4, 6, 7, 8, 9, 10}) OUGHT(!filed(one, at)->enabled());

    (void)pressed(one, talcite::ui::Code::f8);
    OUGHT(one.modals()->current() == nullptr);

    (void)pressed(one, talcite::ui::Code::f7);
    OUGHT(one.modals()->current() == nullptr);

    one.look(1, twa::ui::Look::quick);

    OUGHT(anywhere(one.render({{0, 0}, {240, 30}}), "F3 extracts and shows it"));

    one.look(1, twa::ui::Look::listing);

    one.left()->table()->which(0);

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one, &where] { return showing(*one.left(), where); }));
    SAME(field(one, 5).text(), std::string{"Copy"});
    OUGHT(field(one, 8).enabled());
}

// F3 on a member takes it out into a folder of its own in twa's scratch folder, in the system's
// temporary folder, and the viewer gets that file, named by its path through the archive; the
// scratch folder goes when the program parts.
TRIAL("Screen: F3 on a member takes it out and views it; the scratch folder goes at parting") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    std::vector<stdfs::path> asked;
    std::vector<stdfs::path> seen;

    const talcite::ui::Hook heard = one.on<twa::ui::ViewEvent>([&asked, &seen](twa::ui::ViewEvent& what) {
        asked.push_back(what.where());
        seen.push_back(what.seen());

        return true;
    });

    const stdfs::path where = laid("twa-archiwum-podglad", "paczka.zip", usual());

    opened(loop, one, where);
    entered(loop, one, where, "paczka.zip");

    aimed(*one.left(), "a.txt");

    OUGHT(pressed(one, talcite::ui::Code::f3));
    OUGHT(awaited(loop, [&asked] { return !asked.empty(); }));

    const stdfs::path got = asked.front();
    const stdfs::path scratch = got.parent_path().parent_path();

    SAME(got.filename(), stdfs::path{"a.txt"});
    SAME(read_file(got), std::string{"aaa"});
    SAME(seen.front(), where / "paczka.zip" / "a.txt");
    SAME(scratch.parent_path(), (talcite::fs::temp() / "x").parent_path());
    OUGHT(talcite::fs::to_string(scratch.filename()).starts_with("twa-"));

    SAME(outcome(loop, one.parted()), std::string{});
    OUGHT(!stdfs::exists(scratch));
}

// A member no extraction takes (here a name that climbs out of the target) says why: in the
// status line, and in a window on F3, which takes nothing out.
TRIAL("Screen: a member no extraction takes says why, in the status line and on F3") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    std::vector<stdfs::path> asked;

    const talcite::ui::Hook heard = one.on<twa::ui::ViewEvent>([&asked](twa::ui::ViewEvent& what) {
        asked.push_back(what.where());

        return true;
    });

    const stdfs::path where = laid("twa-archiwum-odmowa", "paczka.tar", {{"../wyjscie.txt", "precz"}, {"a.txt", "aaa"}});

    opened(loop, one, where);
    entered(loop, one, where, "paczka.tar");

    aimed(*one.left(), "wyjscie.txt");

    SAME(one.left()->pointed().state, std::string{"wyjscie.txt · cannot be extracted: unsafe path"});

    OUGHT(pressed(one, talcite::ui::Code::f3));
    OUGHT(one.modals()->current() != nullptr);
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "unsafe path"));

    settled(loop);

    OUGHT(asked.empty());
}

// F5 in an archive extracts what the panel works on into the other panel's folder, through the
// window of a copy titled Unpacking; the same file again stops at the clash window, the hint line
// counting the bytes the archive says, and a folder comes out with what it holds.
TRIAL("Screen: F5 in an archive extracts to the other panel, asking about a clash") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = laid("twa-archiwum-f5", "paczka.zip", usual());

    opened(loop, one, where);
    entered(loop, one, where, "paczka.zip");

    aimed(*one.left(), "a.txt");

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "Unpacking"));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&where] { return read_file(where / "cel" / "a.txt") == "aaa"; }));
    OUGHT(awaited(loop, [&one] { return !one.hauling(); }));

    aimed(*one.left(), "a.txt");

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::ClashDialog*>(one.modals()->current()) != nullptr; }));

    // The job weighs its members from the archive, so the hint line counts their bytes.
    const talcite::Snapshot waiting = one.render({{0, 0}, {100, 30}});

    OUGHT(anywhere(waiting, "Unpacking 1/1"));
    OUGHT(anywhere(waiting, " of 3 B"));
    OUGHT(pressed(one, talcite::ui::Code::escape));
    OUGHT(awaited(loop, [&one] { return !one.hauling(); }));

    aimed(*one.left(), "docs");

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&where] { return read_file(where / "cel" / "docs" / "c.txt") == "ccc"; }));
}

// What an extraction leaves out comes in a window at its end, each with the reason, by the name
// the archive gives it; the rest comes out, and nothing lands outside the target.
TRIAL("Screen: what an extraction leaves out is told at its end, with the reason") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = laid("twa-archiwum-pominiete", "paczka.tar", {{"../wyjscie.txt", "precz"}, {"a.txt", "aaa"}});

    opened(loop, one, where);
    entered(loop, one, where, "paczka.tar");

    one.left()->mark_all();

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one] { return !one.hauling() && one.modals()->current() != nullptr; }));

    const talcite::Snapshot made = one.render({{0, 0}, {100, 30}});

    OUGHT(anywhere(made, "Left out 1 file:"));
    OUGHT(anywhere(made, "../wyjscie.txt · cannot be extracted: unsafe path"));
    SAME(read_file(where / "cel" / "a.txt"), std::string{"aaa"});
    OUGHT(!stdfs::exists(where / "cel" / "wyjscie.txt"));
    OUGHT(!stdfs::exists(where / "wyjscie.txt"));
}

// File > Unpack… on an archive asks where it goes, the field starting with the other panel's
// folder, and extracts all of it: into a folder of its own named after the archive when its root
// holds more than one folder, straight into the target when the root is a single folder. On
// anything else the hint line says what the item works on.
TRIAL("Screen: File > Unpack… extracts the whole archive, apart when its root is not one folder") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = laid("twa-archiwum-menu", "paczka.tar", usual());

    put(where / "jeden.tar", tar_of({{"jeden/", ""}, {"jeden/x.txt", "xxx"}}));

    opened(loop, one, where);

    aimed(*one.left(), "obok.txt");

    filed(one, 7)->pick();

    OUGHT(one.modals()->current() == nullptr);
    OUGHT(one.hint()->text().find("Unpack… works on") != std::string::npos);

    aimed(*one.left(), "paczka.tar");

    filed(one, 7)->pick();

    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::UnpackPrompt*>(one.modals()->current()) != nullptr; }));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "Into a folder of its own “paczka”"));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&where] { return read_file(where / "cel" / "paczka" / "docs" / "c.txt") == "ccc"; }));
    OUGHT(awaited(loop, [&where] { return read_file(where / "cel" / "paczka" / "a.txt") == "aaa"; }));
    OUGHT(awaited(loop, [&one] { return !one.hauling(); }));

    aimed(*one.left(), "jeden.tar");

    filed(one, 7)->pick();

    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::UnpackPrompt*>(one.modals()->current()) != nullptr; }));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&where] { return read_file(where / "cel" / "jeden" / "x.txt") == "xxx"; }));
    OUGHT(awaited(loop, [&one] { return !one.hauling(); }));
    OUGHT(!stdfs::exists(where / "cel" / "jeden" / "jeden"));
}

// A path through an archive's file is a place like any other: a visit (the trail goes so) and
// "Go to…" (through `arrive`) open the archive in that folder, and a folder the archive does not
// hold lands in the nearest one it does.
TRIAL("Screen: a path through an archive's file is entered from the trail and from Go to") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = laid("twa-archiwum-sciezka", "paczka.tar", usual());
    const stdfs::path file = where / "paczka.tar";

    opened(loop, one, where);

    one.visit(one.left(), file / "docs");

    OUGHT(awaited(loop, [&one, &file] { return showing(*one.left(), file / "docs") && one.left()->inside() != nullptr; }));

    one.visit(one.left(), where);

    OUGHT(awaited(loop, [&one, &where] { return showing(*one.left(), where); }));

    one.arrive(one.left(), file / "docs" / "nic");

    OUGHT(awaited(loop, [&one, &file] { return showing(*one.left(), file / "docs"); }));
}

// The panel listens to the folder that holds the archive's file: the file written anew shows its
// new member by itself.
TRIAL("Screen: an archive written anew while the panel stands in it is opened again") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = laid("twa-archiwum-zmiana", "paczka.tar", usual());

    opened(loop, one, where);
    entered(loop, one, where, "paczka.tar");

    std::vector<Packed> more = usual();

    more.push_back({"nowy.txt", "nowy"});

    put(where / "paczka.tar.tmp", tar_of(more));

    std::error_code why;

    stdfs::rename(where / "paczka.tar.tmp", where / "paczka.tar", why);

    OUGHT(!why);
    OUGHT(awaited(loop, [&one] { return row_of(*one.left(), "nowy.txt").has_value(); }));
}

// An outer ZIP holding a tar in its folder `a`, beside a file at its root: the tar holds `usual`,
// or, `newer`, a file more in its folder.
std::vector<Packed> nested(bool newer = false) {
    std::vector<Packed> inner = usual();

    if (newer) inner.push_back({"docs/nowy.txt", "nowy"});

    return {{"a/", ""}, {"a/wew.tar", tar_of(inner)}, {"x.txt", "x"}};
}

// The files in the folder, how many.
std::size_t counted_in(const stdfs::path& folder) {
    std::error_code why;
    std::size_t made = 0;

    for (stdfs::directory_iterator at{folder, why}, end; !why && at != end; at.increment(why)) ++made;

    return made;
}

// An archive inside an archive is a level below: Enter on it enters it (it is taken out once), a
// member there is viewed and extracted as any other, `..` at its root leads back onto its file in
// the outer archive, and entering it again takes nothing out anew.
TRIAL("Screen: an archive inside an archive is entered as a level below, and .. leads back onto it") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    std::vector<stdfs::path> asked;

    const talcite::ui::Hook heard = one.on<twa::ui::ViewEvent>([&asked](twa::ui::ViewEvent& what) {
        asked.push_back(what.where());

        return true;
    });

    const stdfs::path where = laid("twa-archiwum-w-archiwum", "paczka.zip", nested());
    const stdfs::path file = where / "paczka.zip";
    const stdfs::path deeper = file / "a" / "wew.tar";

    opened(loop, one, where);
    entered(loop, one, where, "paczka.zip");

    aimed(*one.left(), "a");

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one, &file] { return showing(*one.left(), file / "a"); }));

    aimed(*one.left(), "wew.tar");

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one, &deeper] { return showing(*one.left(), deeper); }));
    OUGHT(one.left()->inside()->above != nullptr);
    SAME(one.left()->entries().size(), std::size_t{3});
    SAME(one.left()->pointed().state, std::string{"TAR archive · read only · 2 files"});

    aimed(*one.left(), "a.txt");

    OUGHT(pressed(one, talcite::ui::Code::f3));
    OUGHT(awaited(loop, [&asked] { return !asked.empty(); }));
    SAME(read_file(asked.front()), std::string{"aaa"});

    const stdfs::path scratch = asked.front().parent_path().parent_path();

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&where] { return read_file(where / "cel" / "a.txt") == "aaa"; }));
    OUGHT(awaited(loop, [&one] { return !one.hauling(); }));

    // Within the levels in memory every step lands at once, without the disk and without a turn of
    // the loop: down into a folder of the inner archive, up to its root, up into the outer one.
    aimed(*one.left(), "docs");

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(showing(*one.left(), deeper / "docs"));

    one.left()->table()->which(0);

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(showing(*one.left(), deeper));

    one.left()->table()->which(0);

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(showing(*one.left(), file / "a"));
    OUGHT(one.left()->inside()->above == nullptr);
    SAME(one.left()->current()->where.filename(), stdfs::path{"wew.tar"});

    const std::size_t copies = counted_in(scratch);

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one, &deeper] { return showing(*one.left(), deeper); }));
    SAME(counted_in(scratch), copies);
}

// A path through an archive inside an archive is a place too, and the outer file written anew opens
// every level again, the panel staying where it stood.
TRIAL("Screen: a path through an archive inside an archive is entered, and follows the outer file") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = laid("twa-archiwum-glebiej", "paczka.zip", nested());
    const stdfs::path deeper = where / "paczka.zip" / "a" / "wew.tar";

    opened(loop, one, where);

    one.visit(one.left(), deeper / "docs");

    OUGHT(awaited(loop, [&one, &deeper] { return showing(*one.left(), deeper / "docs"); }));
    OUGHT(!row_of(*one.left(), "nowy.txt").has_value());

    put(where / "paczka.zip.tmp", zip_of(nested(true)));

    std::error_code why;

    stdfs::rename(where / "paczka.zip.tmp", where / "paczka.zip", why);

    OUGHT(!why);
    OUGHT(awaited(loop, [&one] { return row_of(*one.left(), "nowy.txt").has_value(); }));
    SAME(one.left()->location(), deeper / "docs");
}

// The way to a place through an archive: which parts of a path have an archive's name, which of
// them the disk says is the file, the folder inside it, the archive inside an archive a path goes
// through, the nearest folder an archive holds, and the name of the folder of its own.
TRIAL("Archives: the way through a path, the nearest folder and the folder of its own") {
    const stdfs::path where = laid("twa-archiwum-droga", "paczka.tar", usual());
    const stdfs::path file = where / "paczka.tar";

    SAME(twa::archives::through(file / "docs"), (std::vector<stdfs::path>{file}));
    OUGHT(twa::archives::through(where / "docs").empty());
    SAME(twa::archives::inner_of(file, file / "docs" / "c.txt"), stdfs::path{"docs"} / "c.txt");
    OUGHT(twa::archives::inner_of(file, file).empty());

    const std::optional<twa::archives::Way> way = twa::archives::way_to(file / "docs").get();

    OUGHT(way.has_value() && way->file == file && way->inner == "docs");
    OUGHT(!twa::archives::way_to(where / "cel").get().has_value());

    std::error_code why;

    stdfs::create_directories(where / "folder.zip" / "w", why);

    OUGHT(!twa::archives::way_to(where / "folder.zip" / "w").get().has_value());

    const talcite::archive::Archive archive = talcite::archive::opened(file, {}).get();

    SAME(twa::archives::nearest(archive, stdfs::path{"docs"} / "c.txt"), stdfs::path{"docs"});
    SAME(twa::archives::nearest(archive, stdfs::path{"docs"} / "nic" / "dalej"), stdfs::path{"docs"});
    OUGHT(twa::archives::nearest(archive, "nic").empty());

    put(where / "w.zip", zip_of(nested()));

    const talcite::archive::Archive outer = talcite::archive::opened(where / "w.zip", {}).get();

    SAME(twa::archives::packed_in(outer, stdfs::path{"a"} / "wew.tar" / "docs"), std::optional<stdfs::path>{stdfs::path{"a"} / "wew.tar"});
    OUGHT(!twa::archives::packed_in(outer, "a").has_value());
    OUGHT(!twa::archives::packed_in(outer, "x.txt").has_value());
    OUGHT(!twa::archives::packed_in(outer, stdfs::path{"nic"} / "y.tar").has_value());

    SAME(twa::archives::apart("Filmy.zip"), stdfs::path{"Filmy"});
    SAME(twa::archives::apart("Filmy.TAR.GZ"), stdfs::path{"Filmy"});
    SAME(twa::archives::apart("kopia.tgz"), stdfs::path{"kopia"});
    SAME(twa::archives::apart(".zip"), stdfs::path{".zip"});
}

// A file shown in place of another (a member of an archive viewed from its copy) is named by that
// other path, in the list of screens and in the message when it cannot be opened; an output and
// leaving forget the name.
TRIAL("Viewer: a file shown in place of another is named by that other path") {
    talcite::Loop loop;

    twa::ui::ViewScreen one;

    const stdfs::path where = laid("twa-archiwum-nazwa", "paczka.tar", usual());
    const stdfs::path seen = where / "paczka.tar" / "a.txt";

    one.view(where / "obok.txt", seen);

    SAME(one.seen(), seen);

    one.show("Run", talcite::bytes("x"));

    SAME(one.seen(), stdfs::path{"Run"});

    one.view(where / "nie-ma.txt", seen);

    OUGHT(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));
    OUGHT(anywhere(one.render({{0, 0}, {160, 24}}), talcite::fs::to_string(seen)));

    one.modals()->close();
    one.view(where / "obok.txt");

    SAME(one.seen(), where / "obok.txt");

    one.view(where / "obok.txt", seen);
    one.leave();

    OUGHT(one.seen().empty());
}
