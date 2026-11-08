#include "twa/lang.hpp"
#include "talcite/bytes.hpp"
#include "talcite/fs.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <optional>
#include <iterator>
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "talcite/event.hpp"
#include "talcite/json.hpp"
#include "talcite/loop.hpp"
#include "twa/codecs.hpp"
#include "twa/settings.hpp"
#include "twa/shortcuts.hpp"

#include "talcite/encoding.hpp"
#include "twa/paths.hpp"
#include "twa/store.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

namespace {

namespace stdfs = std::filesystem;

using twa::Lang;

// The project's root folder, found from this source file's path.
stdfs::path root() { return stdfs::path{__FILE__}.parent_path().parent_path(); }

// A shipped translation as a store; a subclass reads the file, because `disk()` is protected, as in
// `Lang`.
class Shipped : public twa::Store {
public:
    using twa::Store::Store;

    using twa::Store::disk;
};

// A language read carried through to the end: the layers come in on the loop, so the trial sets up
// a loop for this one read. True when the read succeeded, that is, when English is there.
bool spoken(Lang& one, std::string code) {
    talcite::Loop loop;

    return outcome(loop, one.read(std::move(code))).empty();
}

// The same substituted settings folder as in settling.cpp. The language returns to the default and
// the files disappear except the shipped English, which comes back from the project; only then does
// the trial put down its own.
Lang& fresh() {
    std::error_code why;

    for (const auto& file : stdfs::directory_iterator{Lang::where(), why})
        stdfs::remove(file.path(), why);

    stdfs::create_directories(Lang::where(), why);
    stdfs::copy_file(root() / "lang" / "en-US.json", Lang::where() / "en-US.json",
                     stdfs::copy_options::overwrite_existing, why);

    Lang& one = Lang::instance();

    OUGHT(spoken(one, "en-US"));

    return one;
}

// Writes a language file with this code and content into the user's language folder.
void planted(std::string_view code, std::string_view what) {
    std::error_code why;

    stdfs::create_directories(Lang::where(), why);

    std::ofstream output{Lang::where() / (std::string{code} + ".json"), std::ios::binary};

    output << what;
}

// A language file read as JSON.
talcite::json::Value decoded(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    const std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

    return twa::codecs::json().decoded(talcite::bytes(text));
}

// Whether the value is a text with a number in English: an object of its two plural forms.
bool counts(const talcite::json::Value& one) {
    const talcite::json::Object* members = one.object();

    const talcite::json::Value* most = talcite::json::member(one, "other");

    return members != nullptr && members->size() == 2 && talcite::json::member(one, "one") != nullptr && most != nullptr &&
           most->string() != nullptr;
}

// Whether the key, without its last part, leads in English to a text with a number.
bool plural(const talcite::json::Value& english, const std::vector<std::string>& parts) {
    const talcite::json::Value* at = &english;

    for (std::size_t which = 0; which + 1 < parts.size() && at != nullptr; ++which) at = talcite::json::member(*at, parts[which]);

    return at != nullptr && counts(*at);
}

// How many places for values the text has.
std::size_t holes(const std::string& said) {
    std::size_t made = 0;

    for (std::size_t at = said.find("{}"); at != std::string::npos; at = said.find("{}", at + 2)) ++made;

    return made;
}

// The keys of a shortcut entry as the program reads it (`Shortcuts::parsed`), the first key of each
// alternative; none for an entry that cannot be read.
std::vector<talcite::ui::Key> keyed_from(std::string_view written) {
    std::vector<talcite::ui::Key> made;

    if (const std::optional<std::vector<twa::ui::Chord>> got = twa::ui::Shortcuts::parsed(written))
        for (const twa::ui::Chord& one : *got) made.push_back(one.first);

    return made;
}

// The panel keys with the shortcut of the card written as given, the way a language file gives it to
// an "auto" key.
twa::ui::Shortcuts carded(const char* written) {
    twa::Settings settings{stdfs::path{}};

    settings.set("shortcuts", "panels", "card", std::string{written});

    return twa::ui::Shortcuts::read(settings);
}

}

TRIAL("Language: English from the start") {
    Lang& one = fresh();

    SAME(one.code(), std::string{"en-US"});
    SAME(one.get("menu", "file", "text"), std::string{"File"});
    SAME(one.get("keybar", "quit"), std::string{"Quit"});
}

TRIAL("Language: a file overlays key by key, the rest stays in English") {
    Lang& one = fresh();

    planted("pl-PL", R"({"menu":{"file":{"text":"Plik"}}})");

    OUGHT(spoken(one, "pl-PL"));

    SAME(one.code(), std::string{"pl-PL"});
    SAME(one.get("menu", "file", "text"), std::string{"Plik"});
    SAME(one.get("menu", "left", "text"), std::string{"Left"});
}

// A translation written for an older twa has the key bar's labels under `legend`: they are read as
// `keybar`, a section under the new name beats the old one, and English, laid as text, reads the
// old name too.
TRIAL("Language: the key bar's section under its old name is read as the new one") {
    Lang& one = fresh();

    planted("pl-PL", R"({"legend":{"quit":"Wyjdź"}})");

    OUGHT(spoken(one, "pl-PL"));
    SAME(one.get("keybar", "quit"), std::string{"Wyjdź"});

    planted("pl-PL", R"({"keybar":{"quit":"Nowe"},"legend":{"quit":"Stare"}})");

    OUGHT(spoken(one, "pl-PL"));
    SAME(one.get("keybar", "quit"), std::string{"Nowe"});

    std::ifstream input{root() / "lang" / "en-US.json", std::ios::binary};
    std::string english{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

    const std::size_t at = english.find("\"keybar\": {");

    OUGHT(at != std::string::npos);

    if (at == std::string::npos) return;

    english.replace(at, std::string_view{"\"keybar\""}.size(), "\"legend\"");

    planted("en-US", english);

    OUGHT(spoken(one, "en-US"));
    SAME(one.get("keybar", "quit"), std::string{"Quit"});
}

TRIAL("Language: plain is always English") {
    Lang& one = fresh();

    planted("pl-PL", R"({"menu":{"file":{"text":"Plik"}}})");

    OUGHT(spoken(one, "pl-PL"));

    SAME(one.plain("menu", "file", "text"), std::string{"File"});
}

TRIAL("Language: a key outside English throws") {
    Lang& one = fresh();

    THREW((void)one.get("menu", "nie-ma", "text"));
    THREW((void)one.plain("nie-ma"));
}

TRIAL("Language: a value that is not a string gives way to English") {
    Lang& one = fresh();

    planted("pl-PL", R"({"menu":{"file":{"text":5},"left":{"text":{"x":1}}}})");

    OUGHT(spoken(one, "pl-PL"));

    SAME(one.get("menu", "file", "text"), std::string{"File"});
    SAME(one.get("menu", "left", "text"), std::string{"Left"});
}

// `read` tells about English, not about the chosen language: a failure means "there is nothing to
// speak with". A language without a file keeps English, and `code` gives that away.
TRIAL("Language: a code without a file keeps English, and read still succeeds") {
    Lang& one = fresh();

    OUGHT(spoken(one, "xx-XX"));

    SAME(one.code(), std::string{"en-US"});
    SAME(one.get("menu", "file", "text"), std::string{"File"});
}

TRIAL("Language: a broken file keeps English") {
    Lang& one = fresh();

    planted("pl-PL", "{to nie jest json");

    OUGHT(spoken(one, "pl-PL"));

    SAME(one.code(), std::string{"en-US"});

    // Valid JSON that is not an object is breakage too, not content.
    planted("pl-PL", "42");

    OUGHT(spoken(one, "pl-PL"));

    SAME(one.code(), std::string{"en-US"});
    SAME(one.get("menu", "file", "text"), std::string{"File"});
}

// Without the English file, `read` rejects and touches nothing: the dictionary from before the call
// stays, code included. This is how a language change behaves in a running program when someone
// removed English, and the same goes for a broken English file. At startup the dictionary from
// before is empty, and the startup ends with a message (the trial in running.cpp).
TRIAL("Language: without en-US, read rejects and changes nothing") {
    Lang& one = fresh();

    planted("pl-PL", R"({"menu":{"file":{"text":"Plik"}}})");

    OUGHT(spoken(one, "pl-PL"));

    std::error_code why;

    stdfs::remove(Lang::where() / "en-US.json", why);

    planted("de-DE", R"({"menu":{"file":{"text":"Datei"}}})");

    {
        talcite::Loop loop;

        const std::string said = outcome(loop, one.read("de-DE"));

        OUGHT(said.find("Cannot load the language file:") == 0);
        OUGHT(said.find("en-US.json") != std::string::npos);
    }

    SAME(Lang::all().get().size(), std::size_t{2});

    SAME(one.code(), std::string{"pl-PL"});
    SAME(one.get("menu", "file", "text"), std::string{"Plik"});
    SAME(one.get("menu", "left", "text"), std::string{"Left"});

    planted("en-US", "{zepsuty");

    OUGHT(!spoken(one, "de-DE"));

    SAME(one.code(), std::string{"pl-PL"});
    SAME(one.get("menu", "file", "text"), std::string{"Plik"});
    SAME(one.plain("menu", "file", "text"), std::string{"File"});

    // English comes back, because there is one `Lang` for the whole program and the following trials
    // need it.
    (void)fresh();
}

TRIAL("Language: the list is en-US first, then the files in alphabetical order") {
    (void)fresh();

    planted("pl-PL", R"({})");
    planted("de-DE", R"({})");

    const std::vector<std::string> all = Lang::all().get();

    SAME(all.size(), std::size_t{3});
    SAME(all[0], std::string{"en-US"});
    SAME(all[1], std::string{"de-DE"});
    SAME(all[2], std::string{"pl-PL"});
}

TRIAL("Language: shipped translations have only keys that English knows") {
    Lang& one = fresh();

    const talcite::json::Value english = decoded(root() / "lang" / "en-US.json");

    std::error_code why;

    int seen = 0;

    for (const auto& file : stdfs::directory_iterator{root() / "lang", why}) {
        if (file.path().extension() != ".json") continue;

        Shipped shipped{file.path(), twa::codecs::json()};

        shipped.disk().take(shipped.disk().read().get());

        const std::vector<std::string_view> forms = Lang::forms(talcite::fs::to_string(file.path().stem()));

        // `plain` throws on a key outside English, so every key of the translation must pass
        // through it; a typo in a shipped file must not go unnoticed. Keys have two to four parts
        // (`menu.file`, `panel.rescan.key`, the labels of the keys of a screen under
        // settings.shortcuts), and `plain` takes the parts as separate arguments. A plural form
        // other than English's (Polish "few") stands under a text English counts too: its form must
        // be one the language has, and the English "other" must be there.
        for (const std::string& key : shipped.keys()) {
            std::vector<std::string> parts;

            for (std::size_t from = 0;;) {
                const std::size_t dot = key.find('.', from);

                parts.push_back(key.substr(from, dot - from));

                if (dot == std::string::npos) break;

                from = dot + 1;
            }

            if (plural(english, parts)) {
                OUGHT(std::find(forms.begin(), forms.end(), parts.back()) != forms.end());

                parts.back() = "other";
            }

            OUGHT(parts.size() >= 2 && parts.size() <= 4);

            if (parts.size() == 2) (void)one.plain(parts[0], parts[1]);
            if (parts.size() == 3) (void)one.plain(parts[0], parts[1], parts[2]);
            if (parts.size() == 4) (void)one.plain(parts[0], parts[1], parts[2], parts[3]);
        }

        ++seen;
    }

    OUGHT(seen > 0);
}

// Shipped files lie next to the program, like /usr/share/mc next to mc; the user's folder covers
// them. The trial writes next to its own executable, which is the build folder, so that is allowed.
TRIAL("Language: a file next to the program counts, and the user's file covers it") {
    Lang& one = fresh();

    const stdfs::path beside = twa::paths::shipped();

    OUGHT(!beside.empty());

    std::error_code why;

    stdfs::create_directories(beside / "lang", why);

    {
        std::ofstream output{beside / "lang" / "de-DE.json", std::ios::binary};

        output << R"({"menu":{"file":{"text":"Datei"}}})";
    }

    const std::vector<std::string> all = Lang::all().get();

    OUGHT(std::find(all.begin(), all.end(), "de-DE") != all.end());

    OUGHT(spoken(one, "de-DE"));
    SAME(one.code(), std::string{"de-DE"});
    SAME(one.get("menu", "file", "text"), std::string{"Datei"});

    planted("de-DE", R"({"menu":{"file":{"text":"Akte"}}})");

    OUGHT(spoken(one, "de-DE"));
    SAME(one.get("menu", "file", "text"), std::string{"Akte"});
    SAME(Lang::all().get().size(), std::size_t{2});

    stdfs::remove_all(beside / "lang", why);
}

// The hotkey letter is part of the translation, not of the code: in Polish it is a different letter
// than in English. Two things must hold, and both are easy to break when adding a line to a file:
// the letter must stand in its text (otherwise talcite has nothing to underline), and it must be
// distinct within one menu (otherwise two items answer the same key, and the first one wins). The
// trial reads the files directly, because it asks about all shipped languages, while `Lang` holds
// one at a time.
TRIAL("Language: the hotkey letter stands in its text and does not repeat within a menu") {
    std::error_code why;

    int seen = 0;

    for (const auto& file : stdfs::directory_iterator{root() / "lang", why}) {
        if (file.path().extension() != ".json") continue;

        std::ifstream input{file.path(), std::ios::binary};

        const std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

        const talcite::json::Value doc = twa::codecs::json().decoded(talcite::bytes(text));

        OUGHT(doc.object() != nullptr);

        const std::string named = talcite::fs::to_string(file.path().stem());

        // Every section whose entries have "text" and "key" is one set of letters, just like the
        // menu in which those entries stand side by side.
        for (const auto& [section, inside] : *doc.object()) {
            if (inside.object() == nullptr) continue;

            std::vector<char32_t> letters;

            for (const auto& [key, one] : *inside.object()) {
                const talcite::json::Value* texted = talcite::json::member(one, "text");
                const talcite::json::Value* keyed = talcite::json::member(one, "key");

                if (texted == nullptr || keyed == nullptr) continue;

                const std::string text = *texted->string();
                const std::string said = *keyed->string();

                if (said.empty()) continue;

                std::size_t at = 0;

                const char32_t letter = talcite::utf8::decode(said, at);

                if (at != said.size())
                    ::tal::testing::fell(__FILE__, __LINE__,
                                         named + ": " + section + "." + key + " — the hotkey letter is " +
                                             said + ", but it must be one character");

                std::size_t where = 0;
                bool found = false;

                while (where < text.size())
                    if (talcite::utf8::decode(text, where) == letter) { found = true; break; }

                if (!found)
                    ::tal::testing::fell(__FILE__, __LINE__,
                                         named + ": " + section + "." + key + " — the letter " + said +
                                             " is not in the text \"" + text + "\"");

                for (const char32_t one : letters)
                    if (one == letter)
                        ::tal::testing::fell(__FILE__, __LINE__,
                                             named + ": " + section + "." + key + " — the letter " + said +
                                                 " is already taken in the same section");

                letters.push_back(letter);
            }
        }

        ++seen;
    }

    OUGHT(seen >= 2);
}

// Filling a text: each {} takes one value in turn, from the left. Braces inside a value (a path may
// have them) stay, and the next value goes into the next place of the text.
TRIAL("Language: filled inserts values in turn and does not look for places in what it inserted") {
    SAME(twa::filled("Cannot open {}", {"a.txt"}), std::string{"Cannot open a.txt"});
    SAME(twa::filled("{} · {}", {"Movie", "1995"}), std::string{"Movie · 1995"});
    SAME(twa::filled("{} of {}", {"x{}y", "3"}), std::string{"x{}y of 3"});
    SAME(twa::filled("{} and {}", {"one"}), std::string{"one and {}"});
    SAME(twa::filled("plain", {"lost"}), std::string{"plain"});
    SAME(twa::filled("{}{}", {"", "b"}), std::string{"b"});
}

// A shortcut entry is one key or several separated by a comma and a space (Cyrillic next to
// Latin, for example). A malformed part invalidates the whole entry; the hint shows the first key,
// and each one works, also with a Cyrillic capital letter, because `alike` folds case beyond ASCII
// too.
TRIAL("Language: a shortcut of several keys is read whole or not at all") {
    const talcite::ui::Mods alt{.alt = true};

    const std::vector<talcite::ui::Key> two = keyed_from("Alt+K, Alt+\xd0\x9b");

    SAME(two.size(), std::size_t{2});
    OUGHT(two.size() == 2 && two[0] == talcite::ui::Key{U'k', alt} && two[1] == talcite::ui::Key{U'л', alt});

    SAME(keyed_from("Ctrl+Z").size(), std::size_t{1});

    // The separator is a comma followed by a space, so a comma alone can be a key.
    SAME(keyed_from("Ctrl+,").size(), std::size_t{1});
    SAME(keyed_from("Ctrl+,, Alt+K").size(), std::size_t{2});

    for (const char* bad : {"Alt+K,", "Alt+K, ", "Alt+K,Alt+L", "Alt+K, Foo", ", Alt+K", "Alt+K, , Alt+L"})
        OUGHT(!twa::ui::Shortcuts::parsed(bad).has_value());

    const twa::ui::Shortcuts cyrillic = carded("Alt+K, Alt+\xd0\x9b");

    SAME(cyrillic.shown(twa::ui::Act::card), std::string{"Alt+K"});
    SAME(carded("alt+u").shown(twa::ui::Act::card), std::string{"Alt+U"});

    OUGHT(cyrillic.struck(talcite::ui::Key{U'k', alt}) == std::optional<twa::ui::Act>{twa::ui::Act::card});
    OUGHT(cyrillic.struck(talcite::ui::Key{U'л', alt}) == std::optional<twa::ui::Act>{twa::ui::Act::card});
    OUGHT(cyrillic.struck(talcite::ui::Key{U'Л', talcite::ui::Mods{.alt = true, .shift = true}}) ==
          std::optional<twa::ui::Act>{twa::ui::Act::card});
    OUGHT(cyrillic.struck(talcite::ui::Key{U'к', alt}) != std::optional<twa::ui::Act>{twa::ui::Act::card});
    OUGHT(!cyrillic.struck(talcite::ui::Key{U'k'}).has_value());

    // Korean: with the IME on, the terminal sends the jamo of the same key, ㅊ for C.
    const std::vector<talcite::ui::Key> jamo = keyed_from("Alt+C, Alt+\xe3\x85\x8a");

    OUGHT(jamo.size() == 2 && jamo[1] == talcite::ui::Key{U'\u314A', alt});

    const twa::ui::Shortcuts korean = carded("Alt+C, Alt+\xe3\x85\x8a");

    OUGHT(korean.struck(talcite::ui::Key{U'\u314A', alt}) == std::optional<twa::ui::Act>{twa::ui::Act::card});
    OUGHT(korean.struck(talcite::ui::Key{U'c', alt}) == std::optional<twa::ui::Act>{twa::ui::Act::card});
    OUGHT(korean.struck(talcite::ui::Key{U'\u3145', alt}) != std::optional<twa::ui::Act>{twa::ui::Act::card});
}

// twa's own shortcuts in the language files ("shortcut"): each one reads, none repeats within one
// language, and none with Alt lies on a letter that AltGr gives in that language (`meta.altgr`); on
// the Polish layout, right Alt with C is "ć", not a shortcut. Ctrl alone does not pose as AltGr:
// Ctrl+Z is not "ż". A collision with MC's fixed keys is checked by behavior, in the screen trials:
// a shortcut that hits an MC key simply does not work.
TRIAL("Language: the shortcuts in every language file read, do not repeat and avoid AltGr") {
    std::size_t files = 0;

    for (const auto& file : stdfs::directory_iterator{root() / "lang"}) {
        if (file.path().extension() != ".json") continue;

        ++files;

        std::ifstream input{file.path(), std::ios::binary};

        const std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

        const talcite::json::Value whole = twa::codecs::json().decoded(talcite::bytes(text));

        OUGHT(whole.object() != nullptr);

        if (whole.object() == nullptr) continue;

        std::u32string altgr;

        std::vector<talcite::ui::Key> seen;

        const std::function<void(const talcite::json::Value&)> walked = [&](const talcite::json::Value& one) {
            const talcite::json::Object* members = one.object();

            if (members == nullptr) return;

            for (const talcite::json::Member& member : *members) {
                if (member.name == "shortcut" && member.value.string() != nullptr) {
                    const std::vector<talcite::ui::Key> keys = keyed_from(*member.value.string());

                    OUGHT(!keys.empty());

                    for (const talcite::ui::Key key : keys) {
                        for (const talcite::ui::Key other : seen) OUGHT(!talcite::ui::alike(key, other));

                        OUGHT(key.letter() == 0 || !key.mods().alt || altgr.find(key.letter()) == std::u32string::npos);

                        seen.push_back(key);
                    }
                }

                walked(member.value);
            }
        };

        for (const talcite::json::Member& member : *whole.object())
            if (member.name == "meta" && member.value.object() != nullptr)
                for (const talcite::json::Member& inner : *member.value.object())
                    if (inner.name == "altgr" && inner.value.string() != nullptr)
                        for (std::size_t at = 0; at < inner.value.string()->size();)
                            altgr.push_back(talcite::utf8::decode(*inner.value.string(), at));

        walked(whole);

        OUGHT(!seen.empty());
    }

    OUGHT(files >= 2);
}

// A translation is complete. A missing key does not break the program (English comes out silently),
// and that is why it has to be looked for here: every shipped file has every key of English, and
// every text has as many places for values ({}) as the English one. Otherwise filling would lose a
// number or a file name, and the screen would not show it until the right moment came.
TRIAL("Language: shipped translations are complete and have the same places for values") {
    const talcite::json::Value english = decoded(root() / "lang" / "en-US.json");

    std::size_t files = 0;

    for (const auto& file : stdfs::directory_iterator{root() / "lang"}) {
        if (file.path().extension() != ".json") continue;

        ++files;

        const talcite::json::Value other = decoded(file.path());
        const std::string named = talcite::fs::to_string(file.path().stem());

        const std::function<void(const talcite::json::Value&, const talcite::json::Value*, const std::string&)> compared =
            [&](const talcite::json::Value& base, const talcite::json::Value* mine, const std::string& road) {
                if (mine == nullptr) {
                    ::tal::testing::fell(__FILE__, __LINE__, named + ": missing " + road);

                    return;
                }

                // A text with a number has the plural forms of its own language, each with the
                // places of the English text; no other form.
                if (counts(base)) {
                    const talcite::json::Value* most = talcite::json::member(base, "other");
                    const std::size_t places = holes(*most->string());

                    if (mine->object() == nullptr) {
                        ::tal::testing::fell(__FILE__, __LINE__, named + ": " + road + " has no plural forms");

                        return;
                    }

                    const std::vector<std::string_view> forms = Lang::forms(named);

                    for (const std::string_view form : forms) {
                        const talcite::json::Value* text = talcite::json::member(*mine, form);

                        if (text == nullptr || text->string() == nullptr)
                            ::tal::testing::fell(__FILE__, __LINE__, named + ": " + road + " lacks the form " + std::string{form});
                        else if (holes(*text->string()) != places)
                            ::tal::testing::fell(__FILE__, __LINE__, named + ": " + road + "." + std::string{form} + " has a different number of {} than English");
                    }

                    for (const talcite::json::Member& member : *mine->object())
                        if (std::find(forms.begin(), forms.end(), member.name) == forms.end())
                            ::tal::testing::fell(__FILE__, __LINE__, named + ": " + road + " has the form " + member.name + ", which the language does not use");

                    return;
                }

                if (const talcite::json::Object* members = base.object(); members != nullptr) {
                    for (const talcite::json::Member& member : *members)
                        compared(member.value, talcite::json::member(*mine, member.name),
                                 road.empty() ? member.name : road + "." + member.name);

                    return;
                }

                if (base.string() == nullptr) return;

                if (mine->string() == nullptr) {
                    ::tal::testing::fell(__FILE__, __LINE__, named + ": " + road + " is not a string");

                    return;
                }

                if (holes(*base.string()) != holes(*mine->string()))
                    ::tal::testing::fell(__FILE__, __LINE__, named + ": " + road + " has a different number of {} than English");
            };

        compared(english, &other, "");
    }

    OUGHT(files >= 14);
}

// An ellipsis is one character everywhere: "Open with…" in the File menu and "Go to..." in the
// panel's menu would look like two programs. No shipped file writes three dots.
TRIAL("Language: an ellipsis is one character in every language file") {
    std::size_t files = 0;

    for (const auto& file : stdfs::directory_iterator{root() / "lang"}) {
        if (file.path().extension() != ".json") continue;

        ++files;

        std::ifstream input{file.path(), std::ios::binary};
        const std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

        if (text.find("...") != std::string::npos)
            ::tal::testing::fell(__FILE__, __LINE__, talcite::fs::to_string(file.path().filename()) + " writes three dots for an ellipsis");
    }

    OUGHT(files >= 14);
}

// The name of a language in its own language comes from the file (`meta.name`); a file without it
// gives an empty string, and the list follows the order of `Lang::all`.
TRIAL("Language: the named list takes meta.name from each file") {
    fresh();

    planted("xx-XX", R"({"menu": {"quit": "Raus"}})");
    planted("yy-YY", R"({"meta": {"name": "Ypsilon"}})");

    const std::vector<twa::Spoken> made = Lang::named().get();

    std::error_code why;

    stdfs::remove(Lang::where() / "xx-XX.json", why);
    stdfs::remove(Lang::where() / "yy-YY.json", why);

    const auto found = [&made](std::string_view code) -> const twa::Spoken* {
        for (const twa::Spoken& one : made)
            if (one.code == code) return &one;

        return nullptr;
    };

    OUGHT(!made.empty());
    SAME(made.front().code, std::string{"en-US"});
    SAME(made.front().name, std::string{"English"});

    OUGHT(found("xx-XX") != nullptr);
    SAME(found("xx-XX")->name, std::string{});

    OUGHT(found("yy-YY") != nullptr);
    SAME(found("yy-YY")->name, std::string{"Ypsilon"});
}

// The plural forms follow the rules of each language for whole numbers: Polish one, few and many
// (22 is few, 12 and 112 are many), Russian also one for 21, Czech few for 2-4 alone, French one for
// zero, the Romance languages many for whole millions, and languages without inflection one form.
// A counted text takes its language's form, and a file without that form gives way to English.
TRIAL("Language: a counted text takes the plural form of the language") {
    SAME(Lang::form("pl-PL", 1), std::string_view{"one"});
    SAME(Lang::form("pl-PL", 2), std::string_view{"few"});
    SAME(Lang::form("pl-PL", 5), std::string_view{"many"});
    SAME(Lang::form("pl-PL", 12), std::string_view{"many"});
    SAME(Lang::form("pl-PL", 22), std::string_view{"few"});
    SAME(Lang::form("pl-PL", 112), std::string_view{"many"});
    SAME(Lang::form("pl-PL", 0), std::string_view{"many"});
    SAME(Lang::form("ru-RU", 21), std::string_view{"one"});
    SAME(Lang::form("ru-RU", 11), std::string_view{"many"});
    SAME(Lang::form("uk-UA", 34), std::string_view{"few"});
    SAME(Lang::form("cs-CZ", 4), std::string_view{"few"});
    SAME(Lang::form("cs-CZ", 22), std::string_view{"other"});
    SAME(Lang::form("fr-FR", 0), std::string_view{"one"});
    SAME(Lang::form("pt-BR", 1), std::string_view{"one"});
    SAME(Lang::form("es-ES", 2'000'000), std::string_view{"many"});
    SAME(Lang::form("es-ES", 2'000'001), std::string_view{"other"});
    SAME(Lang::form("en-US", 0), std::string_view{"other"});
    SAME(Lang::form("de-DE", 1), std::string_view{"one"});
    SAME(Lang::form("ja-JP", 1), std::string_view{"other"});
    SAME(Lang::form("xx-XX", 1), std::string_view{"other"});

    SAME(Lang::forms("pl-PL"), (std::vector<std::string_view>{"many", "one", "few"}));
    SAME(Lang::forms("en-US"), (std::vector<std::string_view>{"other", "one"}));
    SAME(Lang::forms("zh-CN"), std::vector<std::string_view>{"other"});

    Lang& one = fresh();

    SAME(one.counted(1, "erase", "many"), std::string{"Delete {} file?"});
    SAME(one.counted(3, "erase", "many"), std::string{"Delete {} files?"});

    planted("pl-PL", R"({"erase":{"many":{"one":"Usunąć {} plik?","few":"Usunąć {} pliki?"}}})");

    OUGHT(spoken(one, "pl-PL"));

    SAME(one.counted(1, "erase", "many"), std::string{"Usunąć {} plik?"});
    SAME(one.counted(22, "erase", "many"), std::string{"Usunąć {} pliki?"});
    SAME(one.counted(5, "erase", "many"), std::string{"Delete {} files?"});

    THREW((void)one.counted(1, "erase", "nie-ma"));
}
