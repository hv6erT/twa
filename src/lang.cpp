#include "twa/lang.hpp"

#include <algorithm>
#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/fs.hpp"
#include "talcite/host.hpp"
#include "talcite/json.hpp"
#include "talcite/trouble.hpp"
#include "twa/codecs.hpp"
#include "twa/paths.hpp"

namespace twa {

namespace {

namespace stdfs = std::filesystem;

// The code of the base language: English, read from a file like any other language, since the
// program itself holds no text. Codes follow BCP 47 (en-US, pl-PL), because that is how systems name
// languages and how people name the files.
constexpr const char* base = "en-US";

constexpr const char* ending = ".json";

// The language file relative to the program folder. `paths::fetched` looks for it first in the
// user's folder, then next to the program.
stdfs::path filed(std::string_view code) { return stdfs::path{"lang"} / (std::string{code} + ending); }

}

// `Lang` is a store, but privately: public inheritance would expose `set` and `reset`, while a
// translation file is only read. Two kinds of text leave it, `get` and `plain`, and both return a
// reference, not a copy, because the program's labels are fetched every time a screen is built.
// That is the only reason `Store` has a separate `text()` next to `get<std::string>`.
//
// The lower layer is English, the upper one the chosen language, and here the lower one comes from
// a file, not from compiled-in text as in `Settings`. So it enters through `lay()` as text that
// `Lang` has read itself: there is a single `Disk`, aimed only at the file of the chosen language.
//
// It is born without words, as an empty document, so every `get` before the first `read` throws.
// The program start reads English through a promise, so that no thread waits on the disk.
Lang::Lang() : Store({}, codecs::json()) { lay("{}"); }

Lang::~Lang() = default;

// The one language object of the program, created at first use.
Lang& Lang::instance() {
    static Lang one;

    return one;
}

// The folder of the user's language files.
stdfs::path Lang::where() { return paths::user() / "lang"; }

// The code of the language in use: the chosen one, or en-US when it could not be loaded.
const std::string& Lang::code() const { return code_; }

// The languages in the user's folder and in the folder next to the program (`paths::listed`), with
// en-US first when present. The list is whatever lies on the disk, since there is no other source.
// The same name in both places is one language. It is computed on every call, on the pool.
talcite::Promise<std::vector<std::string>> Lang::all() {
    return paths::listed("lang", ending).then([](std::vector<std::string> made) {
        const auto found = std::find(made.begin(), made.end(), base);

        if (found != made.end()) std::rotate(made.begin(), found, found + 1);

        return made;
    });
}

// The list with each language's name in that language (`meta.name`), for the options: "Deutsch
// (de-DE)" reads better than the bare code when there are several languages. When a file from
// outside the program has no name, or the file cannot be read, the name stays empty and the list
// shows the code alone. The pool reads all files at once.
talcite::Promise<std::vector<Spoken>> Lang::named() {
    return all().then([](std::vector<std::string> codes) {
        const auto made = std::make_shared<std::vector<Spoken>>();
        const codecs::Json codec = codecs::json();

        std::vector<talcite::Promise<void>> each;

        for (std::string& code : codes) made->push_back(Spoken{std::move(code), {}});

        for (std::size_t at = 0; at < made->size(); ++at)
            each.push_back(paths::fetched(filed((*made)[at].code)).then([made, at, codec](std::optional<talcite::Bytes> got) {
                if (!got) return;

                const talcite::json::Value whole = codec.decoded(*got);
                const talcite::json::Value* meta = talcite::json::member(whole, "meta");
                const talcite::json::Value* name = meta != nullptr ? talcite::json::member(*meta, "name") : nullptr;

                if (name != nullptr && name->string() != nullptr) (*made)[at].name = *name->string();
            }));

        return talcite::Promise<void>::all_settled(std::move(each)).then([made] { return std::move(*made); });
    });
}

namespace {

// The text with ASCII capitals turned to lower case; language tags are ASCII.
std::string folded(std::string_view said) {
    std::string made{said};

    for (char& one : made)
        if (one >= 'A' && one <= 'Z') one = static_cast<char>(one - 'A' + 'a');

    return made;
}

}

// The language from the list closest to the wanted one: the same tag (ignoring case), or else the
// first one of the same language, in list order. No match gives an empty string; the caller knows
// what to choose then. "pl" and "pl-PL" hit Polish, "en-AU" the first English in the list.
std::string Lang::nearest(std::string_view wanted, const std::vector<std::string>& known) {
    for (const std::string& one : known)
        if (folded(one) == folded(wanted)) return one;

    const std::string tongue = folded(wanted.substr(0, wanted.find('-')));

    for (const std::string& one : known)
        if (folded(std::string_view{one}.substr(0, one.find('-'))) == tongue) return one;

    return {};
}

// The language of descriptions from sources (`metadata.language`, `metadata.fallback`): "auto" is the
// system language as the system reports it (sources accept both a bare language and a language with
// a country), or English when the system gives none. Any other value passes as it is.
std::string Lang::spoken(std::string_view chosen) {
    if (chosen != "auto") return std::string{chosen};

    const std::string found = talcite::language();

    return found.empty() ? std::string{base} : found;
}

// Loads anew: English underneath, the language `code` on top. The code comes from whoever knows the
// settings (`Program` at start, the panel screen after OK in the options), because `Lang` does not
// know the settings. The pool reads the files, and the layers go in on the loop (`here`), in one
// turn, because `get` returns references into the store: a reference lives at most until the end of
// the event in which it was taken. A rejection means English is missing: without it there is
// nothing to speak with, and that is the only thing the caller has to ask about. A language that is
// missing or cannot be read leaves English alone, and `code` says en-US; when English itself is set,
// there is no point filling the upper layer, as the same file twice in memory would serve nothing.
//
// A rejection changes nothing. English goes in first, and `lay()` throws on broken text without
// touching what is there; the upper layer is replaced only after it. At start "what is there" is no
// words at all, so the program ends with a message; when the language changes in a running program,
// the old texts stay and the screen says what could not be loaded. The chosen language never goes
// in without English, which would leave half a dictionary that throws at the first missing key.
talcite::Promise<void> Lang::read(std::string code) {
    // "auto" is the system language, matched against the files on the disk (`nearest`), or English
    // when none matches. The pool reads the file list, so this is one more link before the reading.
    if (code == "auto")
        return all()
            .then([](std::vector<std::string> known) { return nearest(talcite::language(), known); })
            .here()
            .then([this](std::string found) { return read(found.empty() ? std::string{base} : found); });

    struct Found {
        std::optional<talcite::Bytes> base;
        std::optional<talcite::json::Value> chosen;
    };

    const auto found = std::make_shared<Found>();
    const codecs::Json codec = codecs::json();

    talcite::Promise<void> english =
        paths::fetched(filed(base)).then([found](std::optional<talcite::Bytes> got) { found->base = std::move(got); });

    // The pool decodes the chosen language. A file that is missing, cannot be read or is not an
    // object leaves English alone, silently, because `code()` reveals it anyway.
    talcite::Promise<void> chosen =
        code == base ? talcite::Promise<void>{[](auto resolve, auto) { resolve(); }}
                     : paths::fetched(filed(code)).then([found, codec](std::optional<talcite::Bytes> got) {
                           if (!got) return;

                           talcite::json::Value made = codec.decoded(*got);

                           if (made.object() != nullptr) found->chosen = std::move(made);
                       });

    return talcite::Promise<void>::all_settled(std::move(english), std::move(chosen))
        .here()
        .then([this, found, code] {
            std::string said =
                "Cannot load the language file:\n" + talcite::fs::to_string(where() / (std::string{base} + ending));

            if (!found->base) throw talcite::Trouble{said};

            try {
                lay(talcite::text(*found->base));
            } catch (const std::exception& why) {
                throw talcite::Trouble{said + "\n" + why.what()};
            }

            reset();

            code_ = base;

            if (found->chosen) {
                disk().take(*found->chosen);

                code_ = code;
            }
        });
}

// Fills a text from `Lang`: each {} takes one value in turn, from the left. When values run out, the
// {} stays as it was; extra values are lost. There is no formatting, because nothing here needs
// more. The search continues after the inserted text, so that a {} inside a value (a path may have
// braces) does not swallow the next one.
std::string filled(std::string said, std::initializer_list<std::string_view> with) {
    std::size_t from = 0;

    for (const std::string_view one : with) {
        const std::size_t at = said.find("{}", from);

        if (at == std::string::npos) break;

        said.replace(at, 2, one);
        from = at + one.size();
    }

    return said;
}

// A shortcut in a language file is one key or several, separated by a comma and a space:
// "Alt+K, Alt+Л". Russian and Ukrainian need two: someone with the ЙЦУКЕН layout presses the same
// physical key, but the terminal sends Cyrillic, not Latin, so the shortcut holds both letters. The
// separator is a comma with a space, not a bare comma, so that "Ctrl+," can be written one day.
//
// A part that cannot be read invalidates the whole entry, as in `Key::from_string`: half a shortcut
// would be a different shortcut, and an entry without keys leaves the action in the menu only.
std::vector<talcite::ui::Key> keys_from(std::string_view written) {
    std::vector<talcite::ui::Key> made;

    while (!written.empty()) {
        const std::size_t cut = written.find(", ");

        const std::optional<talcite::ui::Key> one = talcite::ui::Key::from_string(written.substr(0, cut));

        if (!one.has_value()) return {};

        made.push_back(*one);

        if (cut == std::string_view::npos) break;

        written.remove_prefix(cut + 2);

        if (written.empty()) return {};
    }

    return made;
}

// The hint in menus, in help and in messages shows the first key, the Latin one printed on the
// keyboard. The second one works too, but neither a menu nor a sentence has room for two.
std::string key_shown(std::string_view written) {
    const std::vector<talcite::ui::Key> keys = keys_from(written);

    return keys.empty() ? std::string{} : talcite::ui::to_string(keys.front());
}

// Whether the pressed key is one of the entry's keys, by the `alike` rule like every talcite shortcut.
bool struck(std::string_view written, talcite::ui::Key pressed) {
    const std::vector<talcite::ui::Key> keys = keys_from(written);

    return std::any_of(keys.begin(), keys.end(), [pressed](talcite::ui::Key one) { return talcite::ui::alike(one, pressed); });
}

}
