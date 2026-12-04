#include <string>
#include <string_view>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "options.hpp"
#include "vetting.hpp"

// W8b: the sieve of the libraries, what it says of a file by its name and its first bytes; the
// lists of endings read from text.

namespace {

using tal::Path;
using twa::Ground;
using twa::Lot;
using twa::Vetted;
using twa::trial::Desk;

// What the built-in sieve says of the file at `place` holding `head` first.
Vetted judged(std::string_view place, std::string_view head = {}) { return twa::vetted(place, tal::bytes(std::string{head}), twa::Options{}.vetting()); }

}

// A film, its subtitles, sound and a cue go in; a program is blocked by its ending, and by what it
// holds whatever its name (a Windows one, a Linux one, a Mac one, a script); what a system
// leaves and a sample (a word of its path) are junk; an .nfo goes in as a description in XML, the
// release's own is junk; an archive (split ones too) is junk, to be unpacked; a picture goes in
// when named as artwork; the junk by its ending says what it is; any other ending is of an unknown
// kind. An ending added to the list of junk is junk as listed. Every ground has its words.
TRIAL("Vetting: what goes in, what is junk and what is blocked") {
    SAME(judged("Dune.Part.Two.2024.mkv", "\x1A\x45\xDF\xA3"), (Vetted{Lot::kept, Ground::kind}));
    SAME(judged("Dune.Part.Two.2024.pl.srt"), (Vetted{Lot::kept, Ground::kind}));
    SAME(judged("01 - Nokturn.FLAC"), (Vetted{Lot::kept, Ground::kind}));
    SAME(judged("Nocturnes.cue"), (Vetted{Lot::kept, Ground::kind}));

    SAME(judged("Dune.mkv", "MZ\x90"), (Vetted{Lot::blocked, Ground::program}));
    SAME(judged("film.avi", "\x7F" "ELF"), (Vetted{Lot::blocked, Ground::program}));
    SAME(judged("film.mp4", "\xCF\xFA\xED\xFE"), (Vetted{Lot::blocked, Ground::program}));
    SAME(judged("codec.txt", "#!/bin/sh"), (Vetted{Lot::blocked, Ground::program}));
    SAME(judged("Avatar.2.FULL.HD.EXE"), (Vetted{Lot::blocked, Ground::executable}));
    SAME(judged("codec_install.bat"), (Vetted{Lot::blocked, Ground::executable}));
    SAME(judged("setup.exe", "MZ\x90"), (Vetted{Lot::blocked, Ground::executable}));

    SAME(judged("Thumbs.db"), (Vetted{Lot::junk, Ground::system}));
    SAME(judged(".DS_Store"), (Vetted{Lot::junk, Ground::system}));
    SAME(judged("._Dune.mkv"), (Vetted{Lot::junk, Ground::system}));
    SAME(judged("Dune/Sample/sample.mkv"), (Vetted{Lot::junk, Ground::sample}));
    SAME(judged("Dune/Sample/dune.mkv"), (Vetted{Lot::junk, Ground::sample}));
    SAME(judged("dune-sample.mkv"), (Vetted{Lot::junk, Ground::sample}));
    SAME(judged("Samplers (1999).mkv"), (Vetted{Lot::kept, Ground::kind}));

    SAME(judged("movie.nfo", "<?xml version=\"1.0\"?><movie>"), (Vetted{Lot::kept, Ground::description}));
    SAME(judged("Heat.nfo", "\xEF\xBB\xBF \r\n<Movie><title>"), (Vetted{Lot::kept, Ground::description}));
    SAME(judged("album.nfo", "<album>"), (Vetted{Lot::kept, Ground::description}));
    SAME(judged("RARBG.nfo", "  _____  ___ RELEASE"), (Vetted{Lot::junk, Ground::foreign_description}));

    for (const char* archive : {"Dune.part1.rar", "Dune.r00", "Dune.r17", "Dune.zip", "Dune.7z", "Dune.7z.001"}) SAME(judged(archive), (Vetted{Lot::junk, Ground::archive}));

    SAME(judged("Dune.rr0"), (Vetted{Lot::junk, Ground::unknown}));
    SAME(judged("Dune.x01"), (Vetted{Lot::junk, Ground::unknown}));

    for (const char* artwork : {"poster.jpg", "folder.JPG", "cover.png", "Heat (1995)-fanart.jpg", "season01-poster.jpg", "clearlogo.png"}) SAME(judged(artwork), (Vetted{Lot::kept, Ground::kind}));

    SAME(judged("screen1.jpg"), (Vetted{Lot::junk, Ground::picture}));
    SAME(judged("Dune-poster-old.jpg"), (Vetted{Lot::junk, Ground::picture}));

    SAME(judged("RARBG.txt"), (Vetted{Lot::junk, Ground::note}));
    SAME(judged("www.YTS.MX.url"), (Vetted{Lot::junk, Ground::link}));
    SAME(judged("Downloaded from.htm"), (Vetted{Lot::junk, Ground::link}));
    SAME(judged("Dune.sfv"), (Vetted{Lot::junk, Ground::checksum}));
    SAME(judged("Dune.par2"), (Vetted{Lot::junk, Ground::checksum}));
    SAME(judged("Dune.torrent"), (Vetted{Lot::junk, Ground::torrent}));
    SAME(judged("font.ttf"), (Vetted{Lot::junk, Ground::unknown}));
    SAME(judged("noending"), (Vetted{Lot::junk, Ground::unknown}));

    twa::Vetting listed = twa::Options{}.vetting();

    listed.junk.emplace_back("ttf");

    SAME(twa::vetted("font.ttf", {}, listed), (Vetted{Lot::junk, Ground::listed}));

    for (int one = 0; one <= static_cast<int>(Ground::program); ++one) OUGHT(!twa::ground_said(static_cast<Ground>(one)).empty());
}

// The endings a line gives, parted by commas, semicolons or spaces: in lower case, without their
// dots, each once; said back parted by ", ".
TRIAL("Vetting: the endings of a list read from a line and said") {
    SAME(twa::endings_of(" .MKV, mp4;avi\tmkv ,, .Srt"), (std::vector<std::string>{"mkv", "mp4", "avi", "srt"}));
    OUGHT(twa::endings_of(" , ;").empty());
    SAME(twa::endings_said({"mkv", "mp4"}), std::string{"mkv, mp4"});
    SAME(twa::endings_said({}), std::string{});
}

// A file of a disk is judged by its first bytes read from it: a program named as a film is
// blocked; a film that cannot be read is judged by its name alone.
TRIAL("Vetting: a file of a disk judged by what it holds") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};

    desk.folder("/In");
    desk.file("/In/Dune.mkv", "MZ and the rest of a program");
    desk.file("/In/Heat.mkv", "\x1A\x45\xDF\xA3 a film");

    SAME(tal::wait(desk.loop, twa::vetted(files, Path{"/In/Dune.mkv"}, "Dune.mkv", twa::Options{}.vetting())), (Vetted{Lot::blocked, Ground::program}));
    SAME(tal::wait(desk.loop, twa::vetted(files, Path{"/In/Heat.mkv"}, "Heat.mkv", twa::Options{}.vetting())), (Vetted{Lot::kept, Ground::kind}));
    SAME(tal::wait(desk.loop, twa::vetted(files, Path{"/In/gone.mkv"}, "gone.mkv", twa::Options{}.vetting())), (Vetted{Lot::kept, Ground::kind}));
}
