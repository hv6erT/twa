# twa: a short guide

[Polski](PRZEWODNIK.md) · [README](../README.md)

The keys here are those twa starts with; Options → Keys (F8) changes any of them. Every command
is also in the palette (Ctrl+P), found by a few of its letters, and most are in the menu (F10).

## Panes and cards

The screen is divided into panes, and every pane holds cards: a folder, a preview, the properties of
an entry, a console, the card of a library item, the queue, the journal. Tab and Shift+Tab go to the
next and the previous pane, Alt+1 … Alt+9 to the pane of that number, Ctrl+PgDn and Ctrl+PgUp to the
next and the previous card. Alt+T opens a new card, Alt+W closes it. F9 chooses a layout (one pane,
two columns, a grid of four and others); a border between panes drags with the mouse, and a card
dropped on a pane goes into it. It gets a pane of its own when dragged onto "⊞ Layout" over the
panes and dropped on a cell of a layout, or by the commands "Card to a new pane…", which take keys
of your own. A pane whose last card goes is gone too, its room back to the pane beside it; the only
pane stays. A card also closes when dropped on the foot of the screen, which says "Close the card"
while a card is carried.

A click on an entry marks it alone, Ctrl and a click marks one more or one less, Shift and a click a
run, and a click below the last row none. Before each name stands the sign of its kind (folder,
film, music, image, archive, text), and the foot of a folder says how many are marked of how many,
how large they are, and how much room the volume has left. The bar stands on the right edge of the
pane: a click above or below the thumb moves a page, the thumb drags, and the wheel turns it. The
key + marks everything shown, - unmarks it, and * turns the marks over (the right-click menu has
them too). With a filter (Ctrl+F, a mask `*.mkv; *.mp4`, Enter) they mark only what the filter lets
through, and once the filter is taken away (Esc) the marks stay.

A preview (Alt+V) and the properties (Alt+I) follow the cursor of the folder card active last,
whichever tab or pane it is in; on ".." they show the folder itself. The properties are the album
card (♫ in the tab) in a library of music and turn into it there, and back, in their place. "Stop
following" cuts them loose. Alt+O opens an entry in another pane or a new one. A folder that twa
moves or renames (as the properties, F2 or a move do, or Ctrl+Z takes back) takes the folder cards
in it along, with their cursor and history.

The properties (Alt+I; in a library of music, the album card) tell what an entry holds, or several
marked together: the file with its days, rights or attributes; a film's container, each picture,
sound and subtitles with their names, languages and flags, the chapters, the attachments; a sound's
tags; a photo's fields; a PDF; an item's description, numbers, files, poster and seasons. Several
entries show what they share, and what differs with how many hold which. Enter or F2 changes the
value under the cursor: ✎ a text, ⇄ yes or no (at once), ▾ a choice from a list narrowed by letters,
# a number, ◷ a date (↑↓ step the part under the cursor). A change waits (●, what it was beside it)
while the card keeps its entry; Ctrl+Z takes back the last one, Esc throws them all away, Ctrl+S (or
the button "Save" in the bar, there while they wait) saves them as one record of the journal, which
Ctrl+Z then undoes whole. A value of each entry its own (a title, a track number) opens a table of
their values, which can number the tracks from 1. ⊘ says why a value cannot change now. Ctrl+F
filters the rows: words (all of them, in a row or in its section), text in quotes, -word to leave
rows out, name=value. The switches by the filter show only what can be changed (Alt+E), only what
was changed, rows with a value; ⊕ (Alt+G) pins the filter, so that it stays from file to file. Tab
goes from section to section, Space picks rows and Ctrl+C copies them (or the rows in sight), Alt+P
carries those picked onto the entries marked.

A film's properties also say where it most likely comes from, in the scale of releases: Remux,
BluRay, WEB-DL, WEBRip, HDTV or DVD, as a chip "≈ WEB-DL" in the head and the row Origin under the
bitrate, marked "probably". It is judged by the streams alone (the codecs, the sound, the subtitles,
Dolby Vision, the encoder's settings, the bitrate), never by the name; when they say too little or
contradict each other, twa does not guess.

Alt+Y (or "✓ Check" under the sections) reads the files of the card whole, once, and tells: their
CRC-32, MD5, SHA-1, SHA-256 and SHA-512 (Checksums, in the File section of one file); of a FLAC the
MD5 of its sound against the one in the file and every frame by its CRC, of an MP3 or Ogg the CRCs
of frames, pages and the LAME tag, with the place of the first damage; and of a FLAC its loudness
(EBU R128). On "Compare with…" Ctrl+V pastes a sum from a page and ✓ marks the one that agrees; sums
files beside the file (.md5, .sha1, .sha256, .sha512, .sfv, .ffp) are found by themselves and Alt+Y
checks the file against them. Loudness shows ReplayGain from the tags and the one measured; Enter on
"Measured" writes it into the tags, and for an album whose tracks are all marked into all of them.
In Tags, "Other fields" unfold with Enter and change by their keys, even ones twa does not know.
What was read is kept in checks.json, until the file changes.

A sound tagged with its release in MusicBrainz (as Picard tags it) has a MusicBrainz section: its
recording, release, release group and album artist, Enter opening the page of each. MusicBrainz is
asked once for the whole release, and the answer is kept 30 days in musicbrainz.json; Ctrl+R reads
the card again and asks anew. Each tag MusicBrainz says otherwise (title, artist, album, album
artist, track and disc, date, label, catalogue number, ISRC) has what it says beside it, and the
head counts them; Ctrl+B takes what it says as a change that waits, for several marked each its own.
MusicBrainz turned off in the options is never asked.

Ctrl+E (or "⧉ MediaInfo" under the sections) asks what to do with the report of the entries in
the form MediaInfo writes it: General, Video, Audio, Text, Image and Menu, each field by MediaInfo's
name, padded to 41 columns, with its value as MediaInfo writes it, so the text can go where someone
asks for "mediainfo"; only what twa reads is there. The text or the JSON of `mediainfo
--Output=JSON` goes to the clipboard, or is saved beside the file (its name with .txt or .json after
it, mediainfo.txt for several); a file there already is asked about in the bar first, and saving
again writes over it. Under the sections stand only the actions that make sense now, each with its
key: ✓ Check (Alt+Y), ⧉ MediaInfo (Ctrl+E), ♫ MusicBrainz (Ctrl+B) on a row where it says
otherwise, ⇄ Both at once (Ctrl+D) for two files. Whatever is still worked out (the file read, a
check, MusicBrainz asked, rows saved, two files compared byte by byte) turns a spinner where its
value will be and beside its section.

Two files marked are compared: A and B side by side in columns named by their files, at first only
the rows that differ in sight ("≠ differing"). For two films the rules of coming in stand first
(resolution, HDR, depth, codec, bitrate, Polish sound and subtitles, the number of sound tracks, the
length), ▲ beside the better side, and what they make of them: which stays, even, another version or
the same bytes (checked in the background for two of one size). Sounds and photos are compared
without the rules. ←/→ chooses a side, Enter shows the card of its file (Esc goes back) and Del asks
and sends its file to the trash. Ctrl+D switches to both at once, to change them together, and back.

## Folders

| Keys | What |
|---|---|
| Enter, Backspace | into a folder or open a file, up a folder |
| Alt+Left, Alt+Right | back and forward |
| Ctrl+L | go to a path |
| letters | the cursor to the next name that starts with them |
| Space, Shift+Up, Shift+Down, Ctrl+A, +, -, * | mark |
| Ctrl+F | the filter: a mask (`*.mkv; *.mp4`) or an expression, Alt+M and Alt+R switch, Alt+C the case |
| Alt+D | in the filter's line: in depth ⤓, the whole tree below the folder searched by the filter's text; Ctrl+R searches anew, Esc goes back to the folder |
| Alt+S | in the filter's line: conditions ⋯, a line with the content (the line found shown), the size from–to (700 MB, 1,5 GB) and the day of change from–to (1.12.2026, 7 days); Tab goes round the fields |
| Ctrl+Enter | on what a search in depth found: go to the file, in its folder |
| Alt+. | hidden files |
| Ctrl+R | read the folder again (in the card of properties: its entries, and MusicBrainz anew) |
| Alt+S | the sizes of the folders shown (of those marked, when folders are marked) |
| Alt+K | the path as text to the clipboard (Copy name, in the Edit menu, the name) |
| Ctrl+N, F2 | a new folder, rename |
| F4, Shift+F4 | edit the file (or the marked ones), a new empty file named on the spot and edited |
| Alt+C, Alt+M | copy to…, move to…: the target in a line at the foot of the card |
| Shift+F2 | compare with…: two folders compared and synchronized |
| Alt+J | paste link: links here to what was copied (a .lnk shortcut or a symbolic link) |
| Alt+X | eject the removable medium (a pen drive, a card, a disc, a disk on USB) |
| Shift+Enter | open with a program of your choice, "always" for the extension |
| Alt+D | the tree of folders |
| Alt+H | the history of the card |

The right button on an entry opens its menu, under the row: the commands of the File menu with
their icons and keys, as in the bar, and at its foot a strip of icons alone: Cut, Copy, Paste,
Rename, To the trash (↓ from the last position goes into it, ← and → along it). Below the last
row it opens the folder's own: New folder, Refresh, Folder sizes and the properties of the folder,
with Paste in the strip. Folder sizes (Alt+S, also on a folder's menu and in View) weighs the
folders one after another, each "weighing…" till its size shows in place of `<DIR>`; sorted by
size, they then go by it. What is weighed stays for every card and the tree while the session lasts,
and a change twa sees in a folder (its own operations, a change on the disk in a folder shown)
takes away what was weighed of it and of the folders it lies in. An archive shows its folders'
sizes at once. Copy path (Alt+K) and Copy name put text on the clipboard: of the marked entries,
one for each line, else of the entry under the cursor (on "..", of the folder shown); paths as the
system writes them, an entry of the trash by where it was. F4 edits the file under the cursor, or
the marked ones at once, in the editor chosen in Options → Opening (in a twa console for nano or
vim), else in the system's (Windows: its "Edit"; Linux: $VISUAL, $EDITOR, or the program of plain
text); when there is none, twa asks for a program once. Shift+F4 makes a new empty file named on
the spot, as Ctrl+N does a folder, and opens it in the editor; Ctrl+Z takes it back while it is
still empty. "Paste link" (Alt+J) makes links, in the folder shown, to what was copied with Ctrl+C.
On Windows a .lnk shortcut, which needs no rights, or, once chosen in Options → Panes and cards →
Links, a symbolic link
(which Windows allows in the developer mode or to an administrator; refused, twa offers a shortcut
instead); elsewhere a symbolic link. A name taken is passed over. Entries dropped in a folder offer
"Link here", and dropped with Alt held they are linked at once. Ctrl+Z takes the links back. Eject (Alt+X, in
the File menu and on the menu of the medium) safely removes a medium marked ⏏ in "This computer":
on its row there and in the tree, or in a card of a folder on it. Every card showing it goes to
"This computer" first; the foot then says it is safe to remove. A medium in use stays, and a window
says so (on Linux with the programs that use it) and offers "Try again". Rename (F2) and New folder (Ctrl+N)
happen on the spot, in the card and in the tree alike: a field over the name, the cursor before
the extension, a new folder in an empty row under "..". Enter gives the name, Esc leaves it as it
was (a new folder is then not made), and a click elsewhere gives it too. A name taken or not
allowed lights the field, and the foot of the screen says why; meanwhile the folder waits with
what it reads, so the rows stay in place.

F2 with two entries marked or more renames them all at once. A line with a mask stands at the foot
of the card, and the column "New name" shows what comes of it as it is typed. The fields of a mask
(↓ drops down their list, with the masks used last):

- `[N]` the name, `[N2-5]` its characters 2 to 5, `[N3-]` from the 3rd to the end,
- `[E]` the extension with its dot,
- `[C]` a counter; files of one name and different extensions (a film and its subtitles) share a number,
- `[D]` the day of change, `[D:DD.MM.YYYY]` as you write it (YYYY, YY, MM, DD, hh, mm, ss),
- `[P]` the name of the folder the entry lies in,
- `[[` a bracket itself.

A mask may ask what twa knows of a file, too. The list under ↓ has these fields under "Music",
"Photos" and "Films and series"; their English and Polish names always work:

- music, from the tags: `[title]`, `[artist]`, `[album]`, `[album artist]`, `[genre]`, `[year]`,
  `[track]` (07; `[track:1]` without the zero), `[disc]`,
- photos, from EXIF: `[taken]` or `[taken:YYYY-MM-DD hhmmss]`, `[camera]`,
- films, episodes and their subtitles, from the .nfo beside them, else from the name: `[title]`,
  `[year]`, `[season]`, `[episode]`, `[episode title]`, and from the picture itself `[resolution]`.

The files are read in the background, only once the mask asks. An entry that lacks something is red;
`[artist|Unknown]` puts the text after the bar in its place, and `[year|]` nothing. In an archive
there are no such fields.

"⋯" (Alt+S) opens the rules that follow the mask: find and replace in the name without its extension
(".*" is an expression with groups `$1`, `$2`, "Aa" tells case apart), the case of the name and of
the extension, and the start, step and digits of the counter. A name that comes twice, is taken or
not allowed is red and says why, and while there is one nothing is renamed. Enter gives the renaming
to the queue as one operation, Ctrl+Z takes all of it back, Esc leaves things as they were. Names may
change places. It works on what a search in depth found too, and in the archives twa writes.

Compare with… (Shift+F2, the File menu) compares the folder with that of another pane, or with one
typed, offered under ▾ or clicked. The card shows the differences alone, folders inside and hidden
files too: when each version was changed, how big it is, and where it goes: → there, ← here, ≠
waits for you, ✕ to the trash, · nowhere. Space or a click on the sign changes that, for all the
marked ones too; Ctrl+D shows both versions side by side. "⋯" (Alt+S) opens the options:

| Direction | only here | only there | newer here | newer there | one date, other contents |
|---|---|---|---|---|---|
| Both ways | → | ← | → | ← | ≠ |
| Only there | → | · | → | · | ≠ |
| There as here | → | ✕ | → | → | → |

Files are compared by date and size (2 s apart is the same date), or by contents, which reads both
and takes longer. A folder that cannot be read says so and nothing in it is touched. Trashes are
left out. Enter gives the synchronization to the queue as one operation: new files first, then the
replaced ones (the version replaced goes to the trash), and last what goes to the trash, which
stays when anything could not be copied. What changed after the comparison is passed over. twa asks
first when something would go to the trash, a newer version would be replaced, or there may be no
trash to bring it back from. Then the folders are compared again; Ctrl+Z takes all of it back.

A folder comes in portions: the first rows show at once, the row of state says how many have come,
and "Stop" leaves what came with a word that the list is short. A folder that changes on the disk
is read again by itself.

## Operations and the journal

Ctrl+C, Ctrl+X and Ctrl+V copy, cut and paste. "Copy to…" (Alt+C) and "Move to…" (Alt+M) open a line
at the foot of the card, where the filter's stands too, with the folder of another pane or the last
target; "Unpack to…" and "Restore to…" have the same line. Beside each entry the card says what
becomes of it there: new, already there (older, newer, the same), or that it cannot go. The target
is typed, chosen from the folders offered (↓), from the window of the folders (F3) or by a click on
another pane, which then says "◂ target"; with Tab the card itself shows the target, to walk to it
where there is no room for a second pane (Ctrl+Enter copies, Tab goes back). ⋯ (Alt+S) settles ahead
what is already there: ask, replace, skip or keep both. Enter makes a folder that is not there.
Entries carried with the mouse to a folder go there. The words by the pointer say what you
carry and where it goes ("2 items → Films"): green over a place that takes it, red over the trash,
grey where a drop does nothing; the rows carried are dimmed meanwhile. While they are carried a
list moves by itself at its first or last row (an arrow on the edge says so), the wheel turns it
too, and a folder, ".." or a card on a pane's strip held under them for a moment (filling, ⧗ by
the pointer) opens; so does "⊞ Layout" under a card carried.
Del throws into the trash, Shift+Del deletes for good (both ask first, as Options → Trash and
erasing say); entries dropped on the foot of the screen, the trash while they are carried, go to
the trash as by Del. The operations wait in a queue (F7), one at a time on a volume, side by side on different ones; a name met twice asks:
replace, keep both, merge two folders, skip, and the answer may hold for the rest. A file read-only
or of the system asks once more before it is deleted for good or replaced in place, as in Far;
Delete takes its read-only mark away first. A folder that will not go for the read-only files in it
asks about them once. A refusal says what to do: the medium is write-protected (or mounted
read-only), or your account may not make changes in that folder. Then "As administrator" (copying,
moving, the trash and deleting for good, packing, unpacking and changing archives, bringing into a
library and tidying it, properties, undo and redo; a new name, folder or file given on the spot,
founding a library and its options) does it with the rights of an administrator: the system asks
once (UAC on Windows, polkit on Linux; twa never sees the password), and a helper of twa keeps them
until twa ends or the mark "⚿ Administrator" at the foot is clicked. Ticked "the same for the next
refusals", the next ones of that operation go the same way without asking. What is thrown away this
way goes to your trash, not to that of the administrator; when you give another account in the
window of UAC, twa asks whether to delete it for good.

The card "Operations" shows at the top the operation under way: what it does, from where, the file
it is at, its bar, how much of how much, its pace and the time left, with the buttons Pause and
Stop. Under it the groups Under way, Paused, In the queue (numbered in the order they go) and
Finished; a sign tells the stage (► running, ◌ counting, ? asks, ‖ paused, ◷ waiting, ✓ done, ✗
failed, ■ stopped), and a faint line under an operation why it stands (the volume it waits for, what
it asks, why it failed, how far it came). Space pauses and resumes, Ctrl+Space all of them: a paused
operation gives its volume free, a copy stops inside its file, and one resumed waits until the
volume is free. Finishing or taking back a coming in or a tidying cut short cannot be paused. Alt+↑
↓, Alt+Home and dragging reorder the waiting ones, but never before one they depend on (both work on
the same files). Del drops one that waits; one under way or paused it asks about first, since a
stopped operation cannot be resumed. The finished ones say in the past tense what they did ("Brought
4 items into Filmy"); the button "Clear the finished" at the foot of the card or Ctrl+Del clears
them. A review of a library stays among the finished as handed over, and the changes it approved go
as an operation of their own, "Tidying: <library>"; Enter on it opens the history of the library,
where Ctrl+Z takes them back. Ctrl+Enter shows the target of an operation in the pane, the right
button opens its menu. The bar at the foot of the screen shows the operation under way (one that
asks comes first; a click opens it), its percent and how many more there are, and once the queue
ends, for a while, how it ended. The bars move every percent. What an operation works on (its
sources and what they become) is faint in the folder cards, the sign of the stage of the operation
in place of the sign of its kind (► under way, ◷ waiting, ‖ paused). While the operation is in the
queue it cannot be moved, cut, renamed, thrown away or carried, and nothing goes into such a folder;
it can be copied and opened. A file growing in the folder shown refreshes its own row alone.

Every change goes to the journal (Alt+Z). Ctrl+Z takes back the last one, Ctrl+Y does it again; an
entry of the journal is taken back whole.

## This computer

"This computer" (Backspace from the root of a disk) lists, each group under its heading: the
system's folders that are there (Desktop, Documents, Downloads, Music, Pictures, Videos) and the
system's trash with how much it holds, the favourites pinned in the tree (Ctrl+D), the folders
visited most, the disks with how full they are, and the network. Every folder gone into counts as a
visit, and a visit weighs half as much after a week, so what you stopped using drops off by itself;
a folder already shown above, or a disk, is not repeated. Forget (in the right-click menu) or Del
takes a folder off the frequent ones, never touching it on the disk. Options → Panes and cards →
This computer hides the system's folders, stops the counting, says how many frequent folders to show
and clears them; the visits are kept with the layout on this computer and go nowhere else.

## The system's trash

The trash of the system opens from "This computer", from its place in the tree after the system's
folders, and from View › Go › Trash. It shows what all the
local disks hold in their trash in one list: each entry by the name it had, where it was, when it
was thrown away (the newest first) and its size, a folder with all it holds; ".." leads back to
"This computer". It follows the trash as it changes, also by other programs.

Enter, or "Restore" at the foot of the card, gives the entries chosen back where they were (a
folder on the way that is gone is made again, a name taken asks as a move does). Alt+M, Ctrl+X and
Ctrl+V, or carrying them to another folder, give them back there; Alt+C, Ctrl+C or carrying them
with Copy here copies them out under the names they had, the trash keeping them. Del and Shift+Del
remove the entries chosen for good, and "Empty the trash" all of them; both always ask first, as
nothing brings them back. Entries carried onto the trash (its card or its place in the tree) are
thrown into it as by Del. All this goes through the queue; Ctrl+Z throws an entry given back into
the trash again.

## Archives

An archive opens as a folder: Enter on a zip, 7z, RAR or tar (plain or through gzip, xz, bzip2 or
zstd) goes inside, the path shows it as a folder and ".." leads back to the folder it lies in. Its
card shows each member's size, what it takes packed (where the archive tells it), the day of the
change and, greyed with ⊘, why a member cannot be unpacked: a path leading out of the archive, a
link, an unknown packing method or a password. The foot says how much the folder holds unpacked
and packed and how many members are skipped, beside "Unpack…".

Alt+C, Ctrl+C and Ctrl+V, carrying with Copy here, or "Unpack…" (the members chosen, or all of
them) unpack through the queue ("Unpacking: …") in one pass through the archive; what cannot be
unpacked is skipped and said so, and Ctrl+Z takes the copies back. The menu of an archive in a
folder adds Unpack here, Unpack to "its name" (a folder of the archive's name, made there) and
Unpack to…. Enter on a file inside opens a copy unpacked into twa's own temporary folder, which
goes when twa ends; changes to it stay there. An archive inside an archive opens the same way.

An encrypted zip or 7z asks for its password in the window "Password for …" before anything leaves
it: on unpacking, copying, Enter or the preview of an encrypted member, on any change in the
archive, and, for a 7z whose names are hidden, on going in. A wrong password is said in the window,
which waits for the next. twa keeps the password in memory while a card stands in the archive (when
unpacking from outside it, until the task ends) and never writes it anywhere. Encrypted RAR archives
twa does not read, and says so.

An archive changes as a folder does: files copied or moved into its card (Alt+C, Alt+M, Ctrl+V,
carrying them), Del, F2, Ctrl+N, and Alt+M out of it (unpacked, then removed from it). Each change
writes the archive anew in the queue ("Adding to pack.zip: 2 items"); the earlier version goes to
the trash, so Ctrl+Z gives it back. Shift+Del always asks and keeps no earlier version. Members that
cannot be unpacked would be lost, so the queue asks first. twa writes zip, 7z, tar, tar.gz and
tar.xz; RAR, tar.bz2 and tar.zst are read only. An encrypted archive is written anew by the same
password, the whole of it, even when only some of its members were encrypted before. Pack… (the
palette, the File menu or the menu of an entry) makes a new archive of what is chosen in the folder
shown. At the foot of the card stands a line with the name, at first that of the only entry or of
the folder, and the format, the one used last (Tab goes to it, ← → choose); the column "In archive"
says where each entry will lie inside, and the foot of the card what the archive will be called and
whether the name is taken. An ending typed chooses the format. The archive is made in the folder
shown, or where a path in the name ("Copies/trip"), the window of F3 or a pane clicked leads. Enter
packs, Esc goes back. What a search in depth found goes into the archive with the folders on the
way.

Beside "Pack" stands "Pack with a password…" (Alt+P; "Password…" in a narrow card). The window asks
for the password twice and for the way to encrypt: AES-256 or ZipCrypto, of a lower level of
security, in a zip, AES-256 in a 7z. In a zip the names and sizes of the files stay visible without
the password; in a 7z "Hide file names too" hides them as well. The tar formats know no encryption.
The password lives in memory until the task ends and is never written anywhere.

## Network

"This computer" lists the disks and the places of the network. A share (`\\server\share`,
`smb://server/share`) is reached with the login the system keeps, or one asked for: in twa's window
or in the system's, as Options → Network says. twa keeps no password; the system does, when you ask
it to remember one. A share that stops answering shows as unavailable, and Ctrl+R tries it again.

Ctrl+O opens a console in the folder of the card, with the shell Options → Console names.

## A library of films

Alt+B on a folder founds a library there: what it holds (films and series, music, audiobooks, e-books, comics, memories), the server whose
layout of names it follows (Jellyfin, Plex, Kodi), whether to write NFO files, how long its trash
keeps things. Founding writes only `.twa/library.json`; no file moves. In a folder already in a
library, "New library" is greyed. Options → Library → This library → "Remove the library…" asks first in a window
of its own: the files stay, the folder `.twa` goes (the settings, the history, the prints, the
library's trash), what the library's trash holds into the system's trash; on a share of the
network, where there is no system trash, the window says it goes for good.

A folder of a library shows the state of every entry:

| Sign | State |
|---|---|
| ✔ | in place, named as the server wants |
| → | to be moved: twa knows where it belongs |
| ? | to be decided: the name says too little |
| · | not recognized |
| ⧉ | the same bytes as another file of the library |

The recognition goes in the background from the names, the NFO files and the lengths on the disk.
What it found is kept in `.twa/seen.json`, so a folder opened again reads only the
entries that changed (Ctrl+R reads them all). The sources (Options → Library → Sources: TMDB, Wikidata,
TVmaze, AniList, IMDb, in the order of their precedence) are asked of what the disk does not settle;
their answers stay in `.twa`. TMDB wants a key of your own (themoviedb.org → Settings → API),
which goes to the store of the system. AcoustID (tracks told by their sound) keeps its key there
too (an application key from acoustid.org/new-application, not the user key of acoustid.org/api-key; Enter on its row) and works only with the program fpcalc
lying beside twa; without either its row says what is missing, and AcoustID stays off.
IMDb is files fetched once (datasets.imdbws.com, for personal use): Enter on its row says how much
there is to download and puts the download in the queue of tasks (F7), where it can be paused and
resumed where it stopped. From the files twa makes its own index in the folder of settings (`imdb`)
and removes the archives; from then on films and series are sought (titles, years, episodes)
without the network, and the item card shows the rating of IMDb with its votes. The row gives the
day of the files; Enter refreshes or removes them.

Alt+U opens the review of the whole library the active folder card is in: the window and the sieve
of what comes in, showing only what stands out of the rules. It goes down the tree folder by folder
(a folder that only holds others, such as "Polskie" or the folder of an artist, is no item) and
reports what the switches "The review of a library reports" allow (Options → Library → Review): an
item in a wrong place or under a wrong name (→, moved where the layout puts it), a missing poster,
background, cover or description (added as when coming in), a poster or cover narrower than 600 px
(replaced by a wider one of the source), junk and blocked files in the folders (into the library's
trash; a foreign .nfo gives way to twa's description), folders not needed (Sample/, an empty
Screens/ into the library's trash whole; the subtitles of Subs/ beside the film, and Subs/, empty
then, goes), a description of another film (replaced by the source's, the old one into the trash;
yours to decide, so not chosen) and two copies of the same film (compared as when coming in;
throwing a copy away is yours to decide, so it is not chosen). The chips say what is wrong, Enter or
Ctrl+F goes to the search of an item in its pane, and "Put right N" (Ctrl+Enter) hands the steps to
the queue. An item you do not want in the library goes into its trash at once by Del, or carried
onto the bin that takes the place of the foot of the window meanwhile: it leaves the review, goes
through the queue as "Into the library's trash: <name>", and Ctrl+Z brings it back. Tidying is only
here: the cards of an album and of an item do not ask the sources. The whole of it is one entry of
the journal, and Ctrl+Z takes it back whole. A tidying or a coming in cut short (a lost network, a
power cut) is finished or taken back from the card of the folder through the queue (F7), which asks
what to do with a target taken meanwhile.

In the search of an item a link to the page of a film, a series or an album can be pasted in place
of the title (of an album, in place of the album). An address of TMDB, IMDb, Wikidata, TVmaze, AniList or MusicBrainz is
asked of that source by its number. Filmweb, Letterboxd, Rotten Tomatoes, Metacritic, Trakt,
MyAnimeList, TheTVDB, Kinopoisk, AlloCiné, Douban and the articles of Wikipedia go through the
numbers of those sites that Wikidata keeps, and the pages of albums (Discogs, Bandcamp, Spotify)
through what MusicBrainz links to them. twa fetches nothing from the pages of those sites. When no
source knows the number, the title and the year the address spells are searched; an address off
the list is not searched, and twa says "Address not recognized". A link of TMDB to an episode opens
the series on that episode. In the card of an item (Alt+I) the row "Link" among the numbers takes
such an address and opens the tidying of the library with that item searched in its pane.

Whatever is pasted or moved into a library from outside it opens the window of its coming in, and
nothing moves before "Carry in". At the left the items in groups: coming in (✔), already there (⇄),
to be decided (?) and not going in (✗ a program, ↷ an album among films or a film among music, –
junk on its own); Space, or a click on its box, turns an item in or out. At the right the item under
the cursor: its title, what it is and where it goes; its search (Enter or Ctrl+F takes the focus
there, Tab goes on, Esc back to the items): the title and year asked (film, series or both, Ctrl+F),
the results of the sources in order of their fit (Enter or a digit chooses one: the item, with ✓,
goes to its group, and the list stands where it was, the cursor on the next one; Ctrl+Enter chooses
it and goes to the next item to be decided) and the details of the one under the cursor; Alt+R gives
the name by hand in place of the search (Enter sets it, with ✓ too, Esc goes back); what is there
already compared with what comes (the same bytes, or which is
better: resolution, HDR, depth, codec, bitrate, Polish sound and subtitles), settled by Z replace, O
keep both, K to the trash, P skip (in English R, B, T, S); and every file with what the sieve of the
libraries (F8, Library, Sieve) says of it: what goes in by its ending, junk (notes, links, samples,
checksums, archives, the release's own .nfo, a picture not named as artwork, an ending unknown) and
programs, blocked by what they hold whatever their ending. Copied, junk and programs stay where they
were; moved, those of an item going in go into the library's trash. Items not going in stay put.
Two items that would come to one name stand to be decided, and neither overwrites the other. An
episode whose name does not say both its season and its number ("odc. 5", "E05", several files
"Title - 05", or "odc" alone) stands to be decided: the series chosen in the search pairs all such
files of the batch with its episodes in the pane, in the order of their names (← → change an
episode, Alt+← → the season, digits type a number, Space leaves a file out, Alt+N numbers them in
order); each pair names its file at once. "Adds" says what the item is furnished with: the poster and background from TMDB and movie.nfo or
tvshow.nfo for a film and a series, the cover from the Cover Art Archive and album.nfo and
artist.nfo from MusicBrainz for an album (the switches in Options → Library →
Furnishing). An item's own cover comes first, and its own description is only completed. A
description that does not fit the film (another title and year, the length of another cut or one
far from the file's, weighed as recognition weighs) does not name the item: its numbers do not
count, the item is not chosen, and the description of the source takes its place. Subtitles in a
folder of their own (Subs/) go beside the film under its name with their language. "Carry in
N" (Ctrl+Enter) closes the window, the queue does the rest and the foot of the screen says how it
went; Ctrl+Z takes the carrying in back with the files added (they go to the library's trash). Esc
changes nothing. A film, an album and a track without a picture have an empty frame, "no cover", in
the head of their card. While the cover is still loading (a slow disk, the network), the frame stays
empty for a moment, then a spinner turns in it over "loading…"; a cover file that cannot be read
says "unreadable cover".

An album coming into a library of music is shown to the sources as a film is: MusicBrainz is asked
for its title and artist (without a title, for the titles of its tracks), for the releases the
numbers of MusicBrainz in its tags name, for the disc of the log of its rip (EAC, XLD) or of a .cue
sheet of one image of the disc, and, without numbers in its tags, AcoustID for a few of its tracks
(when it is on). The releases are weighed as films are: the lengths of the tracks, their number and
titles, the title of the album without the words of an edition (Deluxe, Remaster), the artist, the
year, the discs, the marks of the edition, the numbers of the tags, the disc and AcoustID, each
with a weight of its own. Its pane searches it by the artist and the album; under them the releases
with their fit, year, tracks, medium and country (Enter or a digit picks one, Ctrl+Enter picks it
and goes on), then the tracks of the release under the cursor paired with the files and what speaks
for it in one line (✓ for, ✗ against). An album the sources are certain of is chosen by
itself; one named by its folder alone (no album tags) they are not certain of is to be decided.
The release chosen stays with the item: it names the folder (the year the album first came out)
and the tracks and gives the cover and album.nfo, and the item is chosen when it moves or the
release has something to add to it, also when the album lies in its place already. A release
picked in the pane does the same and decides the album; one that cannot be used (without a list of
tracks) is not taken, and the pane says why under the releases.

A playlist (.m3u, .m3u8) in the folder of an album numbers and titles its tracks without tags, and
tells what the album misses: coming in by the chip "N missing", in the review by a suggestion with
the titles, while no release is recognized. A track renamed is found by its title and length; a
playlist fewer than three in five of whose tracks are there is of something else and says nothing.
The playlist goes into the library with its album, and when the tracks get other names, twa writes
them into it; the rest of it stays as it was, the version before goes into the library's trash, and
Ctrl+Z brings it back. Who wants no playlists adds "m3u" to the junk in Options → Library → Sieve.

| Keys | What |
|---|---|
| Alt+I | the card of an item: its state, description (NFO), files, poster, print; a series counts its episodes |
| Alt+L | the history of the library: every change twa made there, an entry taken back whole |

twa keeps the print of every film it puts in a library (its size and three samples of 1 MiB) in
`.twa/prints.json`: a film moved or renamed outside twa is recognized by it, as the place it had
names it. The card of an item shows it in the section "Print" (samples, whole, twin); the button
"Count the whole" (or Enter on the row) reads the whole file and adds the print of all its bytes.

The trash of the library (`.twa/trash`) keeps what tidying and coming in replaced. What lies there
longer than the library's days is offered for erasing in a banner, and goes only with your
consent; "Later" spares it while twa runs. Library › Trash… shows it beside the active card, as
the system's trash is shown: each thing by the name it had, where it came from (kept in
`.twa/trash.json` as it is put aside; "—" for what twa did not note), when, its size, what lies
there past the library's days in warning. Restore gives a thing back where it was (what stands
there goes into the library's trash in turn) and Ctrl+Z takes it back; Restore to… gives it back
elsewhere, also one whose place is not known; Del and Empty the trash remove for good after asking.

Options → Disk reading says how many entries the recognition reads at once: 4 on this computer and
8 on the network at first. On a share every operation waits on the server, so more at once waits
less.

## A library of music

A library of music recognizes an album by the tags of its tracks (Various Artists when no artist
holds most of them), its discs in folders of their own, an artist by the folders of its albums.
Its tidying places file by file; an album coming in keeps the files there already.

Alt+I on an album opens its card. Its head has what the properties of a film have in theirs: the
cover at the top on the left, beside it the artist and the album with the year, the chips (the
format, the tracks, MusicBrainz) and the state. Under the head come the releases of MusicBrainz
weighed against the album (the count and lengths of the tracks, the titles, the artist, the year),
the tracks with their tags and the files; the cover comes from the folder, a track or the Cover Art
Archive. A change of a tag in the card (an empty field takes it away) is written into the files, and
Ctrl+Z writes back what was there.

## Libraries of books

Audiobooks and e-books have libraries of their own. Alt+B guesses the kind by the files: audiobooks
where M4B or long recordings prevail, e-books where EPUB, MOBI, AZW3 and PDF do. The layout of the
folders is that of the server:

| Server | Audiobook | E-book |
|---|---|---|
| Audiobookshelf | `Author/Series/Vol 2 - 1886 - Title {Narrator}/` | `Author/Series/Vol 2 - 1886 - Title/` |
| Jellyfin | `Author/Series 2 - Title (1886)/` | `Author/Series 2 - Title (1886)/` |
| Plex | as Jellyfin | — |
| Kavita | — | `Author/Series/Series - 02 - Title.epub` |

What book it is, these say in turn: the description beside it (`metadata.opf`, `content.opf`), the
tags of the recordings or the metadata of the e-book, the names of the folder and of the file. The
narrator comes from a field of its own in the tags or from that of the composer, the series and the
volume from the fields SERIES and SERIES-PART or from the name ("Series 2 - Title"). An author who
has a folder already goes into it even where the names stand in another order.

A folder with recordings, with its discs too (CD1, CD2), is one book; the folder of an author or of
a series shows how many books it holds.

As books come in, and in the review, twa asks the National Library of Poland (recordings, narrators,
lengths, years) and Open Library (covers, years of first publication); neither wants a key, and
Options → Library → Sources turns them off. The editions stand in the pane from the one that fits
best: a digit or Enter chooses one, and the book takes its spelling, the year it was first published
and the narrator. A recording is known by its narrator and its length. Alt+R opens the fields of the
author, the title, the year, the series, the volume and the narrator. A name given by hand stays,
even where the tags say another.

Into the folder of a book twa writes its cover (from the tags, the EPUB file or Open Library) and an
OPF description, which Audiobookshelf reads, and Jellyfin of e-books; for Plex the cover alone, for
Kavita nothing. A description of another program is left as it is. A switch in the options of the
library turns this off.

Jellyfin (audiobooks), Plex and Kavita know a book by its files alone. "Correct the tags" in the
options of the library writes into recordings (MP3, M4B, M4A, FLAC, Ogg, Opus) the title as the
album, the author as the artist of the album, the narrator as the composer, the year, the series and
the volume as the fields SERIES and SERIES-PART, and the numbers of the parts where there are none;
the titles of chapters, the covers and other fields stay. "Correct the metadata in EPUB" writes the
title, the author, the series and the volume into an EPUB file. This is done as books come in and in
the review, always in the file in the library: an original copied stays as it was. Ctrl+Z restores
the tags, and an EPUB whole, for the file it was lies in the library's trash. An EPUB protected or
signed, and MOBI, AZW3 and PDF, stay as they are. Both switches are off at first.

The review (Alt+U) reports a missing cover, description or narrator, a cover too narrow, gaps and
repeats among the parts, a recording shorter than in the catalogue and the same book in two places,
and, where the library corrects tags, books whose files say another thing than their name ("other
tags"). Alt+I on a book opens its card: the cover, the editions, the tags now and once written, the
parts with their lengths or the formats, and the files; Ctrl+S writes the tags there even where the
switch is off.

The same book by another narrator is a recording of its own; in the layout of Jellyfin and Plex the
narrator then goes into the name of the folder. An e-book in a new format goes beside those there;
about the same format and the same recording twa asks as it does of films.

## Libraries of comics

Comics, issues and manga have a library of their own. Alt+B guesses it where CBZ, CBR, CB7 and CBT
prevail. Kavita and Komga get the same layout: a folder for each series, the files right in it.

| What | Where it lies |
|---|---|
| A volume | `Thorgal/Thorgal v03 - The Three Elders of Aran.cbz` |
| An issue | `Saga/Saga #001.cbz` |
| A special | `Saga/Saga SP01 - Sketchbook.cbz` |
| A comic in one volume | `Blankets/Blankets.cbz` |
| Another series of the same name | `Daredevil {2019}/Daredevil {2019} #001.cbz` |

The series, the number, the title and the year come from `ComicInfo.xml` in the file, then from the
name of the file and of the folder. A bare number is a volume, `#` an issue and `SP` a special. A
title with a digit stays out of the name, since the server would take it for a number. A ZIP, RAR or
7z of pictures alone is a comic too, and gets the ending CBZ, CBR or CB7. A folder of scans (loose
pictures) waits to be decided until Alt+R names it, then goes in as one CBZ: the pages by their
numbers, 2 before 10. Other files in it stay where they are.

The column "No." shows the number, and "Contents" how many volumes there are and what is missing
("3 volumes · missing 1, 4"); such a series has the sign "!". In the folder of a series the volumes it
misses have rows of their own while the files go by name or number. The cursor passes them by, and
they are not counted.

The new volumes of one series come in as one item, however many files they are. A volume that is
there already stands apart, and so does a comic of which the file tells the title alone, without a
number. Of a volume that is there the window compares the format, the number of pages and their
size, and twa proposes the larger pages. Alt+R names an item by hand (without sources Enter does
too): the series, the number (3 is a volume, #12 an issue, SP1 a special), the title and the year;
of several volumes only the series.

As comics come in, twa asks the National Library of Poland (Polish editions) and AniList (manga)
about the series; only its name is sent. The third source, Comic Vine (issues and albums, mostly in
English), wants a key of your own and is off at first; Options → Library → Sources turns it on, and
the system keeps the key. The data of Comic Vine may be used non-commercially only.

The sources give what the file does not say: the title by the number and the number by the title.
Where the editions number a volume otherwise, the comic waits for a decision, and the pane shows
those numbers. Only the National Library changes the spelling of a series by itself. The series
stand in the pane from the one that fits best: a digit or Enter chooses one for all the volumes of
the item, and the fields "Series" and "Since" look for another. A name given by hand stays.

Alt+I on a comic opens its card: the cover, which is the first page, the pages and their size, what
`ComicInfo.xml` says and, after an arrow, what the source knows. On the folder of a series the card
shows the authors, the missing volumes with their titles and up to which volume the source knows the
series.

The review (Alt+U) reports a wrong place or name, gaps and repeats in the numbers, damaged archives,
junk and files without a description. It asks the sources only of series to be decided, moved or
described, and does not rename files that lie in their place. In the settings of Kavita and Komga it
is worth excluding the folder `.twa`, so that the server does not read the trash of the library.

### The description in the file and the change to CBZ

Kavita and Komga take the title, the series and the number from `ComicInfo.xml` inside the archive.
Two switches in the options of the library, both off at first, let twa write there:

- "Write ComicInfo.xml into CBZ" writes the series, the number and the title by the name the comic has
  in the library, and from the sources the writer and the artist. The publisher, the translator, the
  year and the language come from one edition only: the one you chose, or one with the title the file
  has. What the sources know goes only into empty fields, the other fields stay as they were, and
  the data of Comic Vine is never written.
- "Turn CBR, CB7 and CBT into CBZ" writes the same pages, byte for byte and in the same order, into a
  CBZ. The description can be written only into a CBZ.

It happens as comics come in and in the review; the pane shows what the file says now and what it is
to say. A volume gets `Volume` for Kavita and `Number` for Komga, as each of them reads it. PDFs,
archives with a password and damaged ones stay as they are.

The file as it was goes into the trash of the library, and the window says beforehand how much that
takes. After a copy it simply stays where it was copied from. Ctrl+Z brings the file back byte for
byte. An operation cut short leaves no half-written file, and it can be finished or taken back.

In the card (Alt+I) Enter on a field with a pencil changes it, and Ctrl+S writes the description,
also while the switch is off. twa asks before it turns a CBR, CB7 or CBT into a CBZ, and on the
folder of a series before it writes all its volumes. The card changes the description only; the name
of the file is put right by the review.

## Options

F8 opens the options. On the left, the tree of the parts in groups: Look and language (the look:
skins and icons, the language), Screen (layouts, panes and cards, keys), Files (trash and erasing,
opening, the journal, the console), Library (this library, sources, the sieve, furnishing, review,
disk reading) and System (the network). Ctrl+F, or a letter typed in the tree, looks for a part by
a word; below 100 columns the tree shows the icons alone. On the right, the part: what it does, its
settings in frames and its keys at the bottom. The arrows go along the lines and between the
frames, Space and Enter choose, ← → change a value or a number (digits type it), Esc goes back to
the tree. "Letters only" in Look → Icons draws everything in ASCII, for terminals without Unicode.
Every change works at once and is kept in `settings.json` in twa's folder of settings
(`%APPDATA%\twa` on Windows, `~/.config/twa` elsewhere).

## Keys

| Keys | Command |
|---|---|
| F10, Ctrl+P, F8 | the menu, the palette, the options |
| Tab, Shift+Tab, Alt+1 … Alt+9 | panes |
| Alt+T, Alt+W, Ctrl+PgDn, Ctrl+PgUp | cards |
| F9 | the layout |
| Enter, Backspace, Alt+Left, Alt+Right, Ctrl+L | moving about |
| Space, Shift+Up, Shift+Down, Ctrl+A, +, -, * | marking |
| Ctrl+F, Alt+., Ctrl+R | the filter, hidden files, refresh |
| Ctrl+C, Ctrl+X, Ctrl+V, Alt+C, Alt+M | copy, cut, paste, copy to, move to |
| Del, Shift+Del, F2, Ctrl+N | trash, erase, rename, new folder |
| F7, Alt+Z, Ctrl+Z, Ctrl+Y | the queue, the journal, undo, redo |
| Alt+V, Alt+I, Alt+O, Shift+Enter, Alt+H | preview, properties, open in, open with, history |
| Alt+Y | check the files whole: checksums, damage, loudness |
| Ctrl+B | in the card of properties: take what MusicBrainz says |
| Ctrl+E | in the card of properties: MediaInfo, copied or saved (text, JSON) |
| Ctrl+D | in the card of two files: the comparison or both at once |
| Alt+D, Ctrl+O | the tree, a console |
| Alt+B, Alt+U, Alt+L | a new library, the review of a library, the history of a library |
| Ctrl+Q | quit |
