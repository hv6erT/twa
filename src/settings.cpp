#include "twa/codecs.hpp"
#include "twa/settings.hpp"
#include "twa/paths.hpp"
#include "twa/rewrite.hpp"
#include "twa/shortcuts.hpp"

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <exception>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "talcite/trouble.hpp"

namespace twa {

namespace {

namespace stdfs = std::filesystem;

constexpr const char* named = "settings.json";

// The built-in values, compiled into the program. The user's file holds only what differs from
// them, so this text is the only place where a default value stands at all, and the only one to
// change to change it for everyone, including those who already have their own file.
//
// Every value lives in a section: a top-level key is a section, never a value. The options window
// shows sections as pages, and a setting node addresses a value by a road of at least two parts.
// `mailboxes` is a list section: its value is the list of mailboxes, because a mailbox has no key,
// it has a name; so is `programs`, one entry per extension (programs.cpp). Libraries have no list
// here at all: a library is a directory with `.twa`, and the settings hold only what new libraries
// start with. Top-level keys this document does not know,
// such as a loose skin or language, stay in the user's file untouched and are never read.
constexpr const char* plain_text = R"({
  "appearance": {
    "skin": "twilight-dark",
    "language": "auto",
    "colors": "auto",
    "glyphs": "auto",
    "pictures": "pixels",
    "dropdown": false,
    "tips": true
  },
  "panel": {
    "columns": ["name", "size", "written"],
    "hidden": false,
    "scrollbar": true,
    "sort": "name",
    "reverse": false,
    "exact": false,
    "runnable": false,
    "start": "last",
    "sizes": "long",
    "units": "1024",
    "prefixes": "mc",
    "tree": "dynamic",
    "guard": 750
  },
  "terminal": {
    "shown": true,
    "lines": 3,
    "follow": true,
    "cursor": "block",
    "blink": true,
    "shell": ""
  },
  "editor": {
    "wrap": false,
    "scrollbar": false,
    "cursor": "block",
    "blink": true,
    "save": "auto"
  },
  "shortcuts": {
    "panels": {
      "help": "F1",
      "menu": "F2",
      "view": "F3",
      "edit": "F4",
      "copy": "F5",
      "move": "F6",
      "mkdir": "F7",
      "delete": "F8",
      "pull": "F9",
      "quit": "F10",
      "mark": "Ins, Ctrl+T, RightClick, Ctrl+Click",
      "all": "Ctrl+A",
      "select": "+",
      "unselect": "-",
      "invert": "*",
      "clip": "Ctrl+C",
      "cut": "Ctrl+X X",
      "paste": "Ctrl+V, Ctrl+X V",
      "halt": "Ctrl+X A",
      "cancel": "Ctrl+X C",
      "rescan": "Ctrl+R",
      "hidden": "Alt+.",
      "back": "Alt+Up",
      "forward": "Alt+Down",
      "left": "Alt+F1",
      "right": "Alt+F2",
      "quick": "Ctrl+X Q",
      "info": "Ctrl+X I",
      "card": "auto",
      "tidy": "auto",
      "undo": "auto",
      "redo": "auto",
      "destination": "auto",
      "search": "auto",
      "narrow": "Ctrl+F",
      "name": "Alt+Enter, Ctrl+Enter",
      "path": "Ctrl+X P",
      "older": "auto",
      "newer": "auto",
      "terminal": "Ctrl+O",
      "lend": "Ctrl+X O",
      "open": "Enter, DoubleClick",
      "open_with": "Shift+Enter, Ctrl+X Enter",
      "bare": ""
    },
    "editor": {
      "open": "",
      "save": "F2",
      "quit": "F10",
      "undo": "Ctrl+U",
      "redo": "Alt+R",
      "mark": "F3",
      "copy": "F5",
      "move": "F6",
      "delete": "F8",
      "clip": "Ctrl+Ins",
      "cut": "Shift+Del",
      "paste": "Shift+Ins",
      "find": "F7",
      "again": "Shift+F7",
      "replace": "F4",
      "jump": "Alt+L",
      "drag": "",
      "resize": "",
      "full": "",
      "next": "",
      "previous": "",
      "list": "",
      "close": "",
      "help": "F1",
      "pull": "F9"
    },
    "tree": {
      "rescan": "F2, Ctrl+R",
      "forget": "F3",
      "navigate": "F4",
      "copy": "F5",
      "move": "F6",
      "mkdir": "F7",
      "delete": "F8",
      "search": "Ctrl+S, Alt+S"
    },
    "viewer": {
      "help": "F1",
      "quit": "F3, F10",
      "pause": "F2",
      "previous": "F5",
      "next": "F6",
      "first": "F7"
    }
  },
  "mailboxes": [],
  "programs": [],
  "shelf": {
    "confirm_erase": true,
    "least_room": 512,
    "trash_days": 30,
    "recheck_days": 30,
    "only": false,
    "columns": ["state", "name", "title", "year"],
    "drop": "place",
    "recognize": "ask",
    "tidy": "plan"
  },
  "metadata": {
    "results": 8,
    "pictures": true,
    "language": "auto",
    "fallback": "en-US",
    "films": ["tmdb", "wikidata", "tvmaze", "anilist", "wikipedia", "imdb"],
    "music": ["musicbrainz", "coverart", "wikidata", "wikipedia", "listenbrainz"]
  },
  "keys": {
    "tmdb": ""
  },
  "share": {
    "autostart": true,
    "boxes": false,
    "scan": "auto",
    "blocked": [
      "*.exe", "*.com", "*.scr", "*.pif", "*.bat", "*.cmd", "*.ps1", "*.vbs", "*.vbe", "*.js", "*.jse",
      "*.wsf", "*.hta", "*.msi", "*.lnk", "*.jar", "*.sh", "*.app", "*.dmg"
    ],
    "largest": 0,
    "port": 0,
    "discovery": [
      "stun.l.google.com:19302",
      "stun.cloudflare.com:3478",
      "stun.nextcloud.com:443"
    ],
    "limit": 0
  },
  "log": {
    "level": "warned",
    "keep": 1
  },
  "revision": {
    "number": 0
  }
})";

// The settings text after a person's hand edits, corrected where this can be done without guessing
// what they meant:
//
// - comments // and /* */ outside strings disappear;
// - a comma before } or ] disappears;
// - a cut-off end is closed: the string, then the brackets in reverse order. A pair cut off before
//   its value, or in the middle of the word true, false or null, is dropped whole; we never make up
//   a value.
//
// What cannot be fixed this way the decoder will not read, and the repair ends in a refusal. The
// BOM is left alone: the decoder skips it by itself, so a file with a BOM is not damaged.
//
// The state is a stack of frames, each knowing what it waits for now: a key, a value or the next
// item. The colon has no state of its own: after a key the frame waits for a value, colon or not.
std::string mended(std::string_view given) {
    enum class Want : std::uint8_t { key, value, next };

    struct Frame {
        char open;
        Want want;
        std::size_t mark;
    };

    std::string made;
    std::vector<Frame> frames;

    bool quoted = false;
    bool escaped = false;
    std::size_t word = std::string::npos;

    // The start of a value: in an object a pair starts with its key (the mark is there), in an
    // array with the value itself.
    const auto valued = [&frames, &made] {
        if (frames.empty()) return;

        Frame& top = frames.back();

        if (top.open == '[' && top.want == Want::value) top.mark = made.size();

        top.want = Want::next;
    };

    const auto dropped_comma = [&made] {
        while (!made.empty() && std::isspace(static_cast<unsigned char>(made.back())) != 0) made.pop_back();

        if (!made.empty() && made.back() == ',') made.pop_back();
    };

    for (std::size_t at = 0; at < given.size(); ++at) {
        const char one = given[at];

        if (quoted) {
            made += one;

            if (escaped) escaped = false;
            else if (one == '\\') escaped = true;
            else if (one == '"') quoted = false;

            continue;
        }

        if (one == '/' && at + 1 < given.size() && given[at + 1] == '/') {
            while (at < given.size() && given[at] != '\n') ++at;

            continue;
        }

        if (one == '/' && at + 1 < given.size() && given[at + 1] == '*') {
            const std::size_t end = given.find("*/", at + 2);

            if (end == std::string_view::npos) break;

            at = end + 1;

            continue;
        }

        const bool letter = std::isalnum(static_cast<unsigned char>(one)) != 0 || one == '-' || one == '+' || one == '.';

        if (!letter) word = std::string::npos;

        switch (one) {
            case '{':
            case '[': {
                const std::size_t mark = made.size();

                valued();

                frames.push_back(Frame{one, one == '{' ? Want::key : Want::value, mark});

                break;
            }
            case '}':
            case ']':
                dropped_comma();

                if (!frames.empty()) frames.pop_back();

                break;
            case ',':
                if (!frames.empty()) frames.back().want = frames.back().open == '{' ? Want::key : Want::value;

                break;
            case '"':
                quoted = true;

                if (!frames.empty() && frames.back().open == '{' && frames.back().want == Want::key) {
                    frames.back().mark = made.size();
                    frames.back().want = Want::value;
                } else {
                    valued();
                }

                break;
            default:
                if (letter && word == std::string::npos) {
                    word = made.size();

                    valued();
                }
        }

        made += one;
    }

    if (quoted) {
        if (escaped) made.pop_back();

        made += '"';
    }

    // A word cut off in the middle (tru, fals, nul) is not a value.
    bool torn = false;

    if (word != std::string::npos)
        for (const std::string_view whole : {"true", "false", "null"}) {
            const std::string_view tail = std::string_view{made}.substr(word);

            if (tail.size() < whole.size() && whole.starts_with(tail)) torn = true;
        }

    while (!frames.empty()) {
        const Frame top = frames.back();

        // A pair without a value (a key without a colon or without a value) and a cut-off word are
        // dropped.
        if (torn || (top.open == '{' && top.want == Want::value)) made.resize(top.mark);

        torn = false;

        dropped_comma();

        made += top.open == '{' ? '}' : ']';

        frames.pop_back();

        if (!frames.empty()) frames.back().want = Want::next;
    }

    return made;
}

// Where the original goes before it is overwritten: what the repair did not read, the person can
// recover from it by hand.
stdfs::path broken(const stdfs::path& where) {
    stdfs::path made = where;

    made += ".broken";

    return made;
}

// The copy is written like the settings file itself, with permissions narrowed to the owner before
// the first byte: the original holds service keys, so the copy must not be readable more widely
// than it. A plain copy would take the original's permissions, and a file edited by hand is often
// readable by everyone.
talcite::Promise<void> sheltered(const stdfs::path& where, talcite::Bytes given) {
    const Rewrite one{broken(where), Rewrite::Way::automatic, stdfs::perms::owner_read | stdfs::perms::owner_write};

    return one.open()
        .then([one, given = std::move(given)] { return one.write(given); })
        .then([one] { return one.seal(); })
        .finally([one] { one.drop(); });
}

}

// `Settings` is a store, so it inherits from it instead of holding one inside. All access (`get`,
// `plain`, `set`, `reset`, `has`, `changed`, `keys`) comes from `Store`, without a single wrapper
// here. What remains is what `Store` cannot know: where the file lies, what stands beneath it, and
// how loudly it may fail.
//
// A plain object, not a singleton. `main` creates it, as it does `Term`, and `Program` hands it
// out, one step down the tree: whoever holds `Settings&` writes (the program, the panel screen, the
// repair screen), windows get `const Settings&` and give values back. The constructor does not
// touch the disk: it lays down only the built-in values, and `read()` reads the file, so a test
// with its own file does not have to clean up after itself.
//
// This constructor uses settings.json in the user's folder.
Settings::Settings() : Settings(paths::user() / named) {}

// Settings kept in the file at `where`, starting from the built-in values.
Settings::Settings(stdfs::path where) : Store(std::move(where), codecs::json()) { lay(plain_text); }

Settings::~Settings() = default;

// The path of the settings file.
const stdfs::path& Settings::where() const { return disk().where(); }

// Starts over: drops all deviations and reads the file. It is a promise: whether the file exists
// and what it holds is checked in the pool, and the layer goes in on the loop (`here`), where the
// store is read; swapping it in the pool would race with painting. The main thread never waits for
// the disk. A missing file is an ordinary first run, and a broken file is a trouble that must be
// known, but not one that should stop the program: the settings then run on the built-in values.
// This decision belongs here, not in `Store`: the same `Disk::read` throws, while `Lang` gives up
// when English is missing and skins refuse to switch. If `Store` returned a bool, each of the three
// would get a false that can be ignored.
//
// A file that cannot be read stays damaged (`damaged()`) until the person decides what to do with
// it. Until then writing refuses: otherwise one typo in the file plus an ordinary change of sorting
// would overwrite the person's whole file, service keys included.
//
// The promise always resolves, also with a broken file, because that is not a failure to read but
// its result: `damaged()` tells about it once resolved. A folder in the file's place counts as a
// missing file.
talcite::Promise<void> Settings::read() {
    const auto present = std::make_shared<bool>(false);
    const auto layer = std::make_shared<std::optional<talcite::json::Value>>();

    talcite::Promise<talcite::json::Value> content = disk().read();

    talcite::Promise<void> looked =
        talcite::fs::kind(where()).then([present, layer, content = std::move(content)](talcite::fs::Kind kind) mutable {
            *present = kind == talcite::fs::Kind::file || kind == talcite::fs::Kind::link;

            if (!*present) return talcite::ready();

            return std::move(content).then([layer](talcite::json::Value made) { *layer = std::move(made); });
        });

    return std::move(looked).recover([](const std::exception&) {}).here().then([this, present, layer] {
        reset();

        damaged_ = *present && !layer->has_value();

        if (layer->has_value()) disk().take(**layer);
    });
}

// Whether the file on disk could not be read and is kept untouched.
bool Settings::damaged() const { return damaged_; }

// Writing is a promise: the content is encoded at once, the pool does the disk work, and an error
// comes as a rejection. With a damaged file it rejects at once, without touching the disk.
talcite::Promise<void> Settings::write() const {
    if (damaged_)
        return talcite::failed<void>(std::make_exception_ptr(talcite::Trouble{"The settings file is damaged and stays untouched."}));

    return disk().write();
}

// Repair: the file's text goes through `mended`, then the decoder, in the pool. What the decoder
// still cannot read we do not guess: a `talcite::Trouble` rejection, and the file stays untouched.
// On success the original goes beside it as settings.json.broken, the layer goes in on the loop's
// thread (where the store is read), and the file is written the ordinary way. The write encodes the
// layer anew, so from then on the file's layout is ours; there was nowhere to keep the comments
// anyway.
talcite::Promise<void> Settings::repair() {
    const stdfs::path where = disk().where();
    const codecs::Json codec = codecs::json();

    return talcite::fs::read(where)
        .then([codec, where](talcite::Bytes given) {
            std::string text(given.size(), '\0');

            for (std::size_t at = 0; at < given.size(); ++at) text[at] = static_cast<char>(given[at]);

            talcite::json::Value made;

            try {
                made = codec.decoded(talcite::bytes(mended(text)));
            } catch (const std::exception& why) {
                throw talcite::Trouble{std::string{"The settings file cannot be repaired: "} + why.what()};
            }

            if (made.object() == nullptr) throw talcite::Trouble{"The settings file cannot be repaired: not an object."};

            return sheltered(where, std::move(given)).then([made] { return made; });
        })
        .here()
        .then([this](talcite::json::Value made) {
            reset();
            disk().take(made);

            damaged_ = false;

            return disk().write();
        });
}

// Restoring the built-in values: the original goes beside it as settings.json.broken, the user
// layer is emptied, and an empty file takes the old one's place. Service keys disappear too, hence
// the copy.
talcite::Promise<void> Settings::restore() {
    const stdfs::path where = disk().where();

    return talcite::fs::read(where)
        .then([where](talcite::Bytes given) { return sheltered(where, std::move(given)); })
        .here()
        .then([this] {
            reset();

            damaged_ = false;

            return disk().write();
        });
}

// Brings the user's settings up to the program's (`revision.number`, 0 for a file older than any
// change of meaning), once per change, and says whether it changed anything; the caller writes the
// file then. The file holds only what differs from the built-in values, so a person who never
// touched a setting gets its new meaning by itself; only their own values need the step.
//
// 1 (c384): the mouse became part of the shortcuts. The right button and Ctrl with the left marked
// by themselves before; now they are the gestures of Mark (RightClick, Ctrl+Click), and someone
// with their own keys for Mark would lose them. Their value gets the two gestures, unless it has a
// gesture already. The step is done once, so gestures removed later stay removed.
bool revised(Store& settings) {
    if (settings.get<int>("revision", "number") >= 1) return false;

    const std::string mark = settings.get<std::string>("shortcuts", "panels", "mark");

    if (settings.changed("shortcuts", "panels", "mark") && mark != "auto") {
        const std::optional<std::vector<ui::Gesture>> has = ui::Shortcuts::gestured(mark);

        if (has.has_value() && has->empty()) settings.set("shortcuts", "panels", "mark", mark + (mark.empty() ? "" : ", ") + "RightClick, Ctrl+Click");
    }

    settings.set("revision", "number", 1);

    return true;
}

}
