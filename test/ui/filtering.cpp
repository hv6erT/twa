#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <regex>
#include <string>
#include <vector>

#include "tal/clipboard.hpp"
#include "tal/desktop.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/scene.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "filter.hpp"
#include "folder.hpp"
#include "options.hpp"
#include "said.hpp"
#include "screen.hpp"

// T5-1: the quick filter. What a filter finds in a name, as text, as a mask and as an expression,
// with case and marks counting or not, inverted, folders staying; its options kept in the
// settings; and the line of the filter in a folder view: Ctrl+F, the rows following each letter,
// the switches, Enter and Esc, the marks of hidden entries, another folder.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Mods;
using tal::Path;
using tal::testing::Scene;
using twa::Filter;
using twa::Filtering;
using twa::FolderCard;
using twa::FolderView;
using twa::Matching;
using twa::Screen;
using twa::trial::Desk;

// Where the filter of `text` with `how` finds its text in `name`: a "from-upto" a mark, or "none".
std::string where(std::string text, Filtering how, std::string_view name) {
    const std::optional<std::vector<tal::Mark>> found = Filter{std::move(text), how}.found(name);

    if (!found) return "none";

    std::string made;

    for (const tal::Mark& one : *found) made += (made.empty() ? "" : " ") + std::to_string(one.from) + "-" + std::to_string(one.upto);

    return made;
}

// An entry named `name`, a folder when `folder`.
tal::fs::Entry entry_of(const char* name, bool folder = false) {
    tal::fs::Entry made;

    made.where = Path{"/a"} / name;
    made.type = folder ? tal::fs::Type::folder : tal::fs::Type::file;

    return made;
}

// A screen over the disk of `desk`, home at /home, shown on `scene` with the focus in its pane.
struct Shown {
    Shown(Desk& desk, Scene& scene) : document(scene.time()) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                          tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"});
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        QUIETED(desk.loop);
        scene.wait(0ms);
    }

    // The folder card of the first pane, and its view.
    [[nodiscard]] FolderCard& folder() const { return dynamic_cast<FolderCard&>(*screen->workspace().panes()[0]->card()); }

    [[nodiscard]] FolderView& view() const { return dynamic_cast<FolderView&>(*screen->workspace().panes()[0]->view()); }

    // The names the card shows, in order.
    [[nodiscard]] std::vector<std::string> names() const { return folder().names(); }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<Screen> screen;
};

// Settles the loop of `desk` and then the scene.
void settle(Desk& desk, Scene& scene) {
    QUIETED(desk.loop);
    scene.wait(0ms);
}

}

// Text: the name holds it, in any case of letters, Polish ones too; with case counting only as
// written; without marks counting "zolw" is "żółw", in either case setting; the marks cover the
// bytes of the name, each place it is found.
TRIAL("Filter: text, case and marks") {
    const Filtering plain;
    const Filtering cased{Matching::text, true};
    const Filtering bare{Matching::text, false, true};
    const Filtering both{Matching::text, true, true};

    SAME(where("pol", plain, "Polska.txt"), std::string{"0-3"});
    SAME(where("ŻÓŁ", plain, "żółw"), std::string{"0-6"});
    SAME(where("a", plain, "Ala ma"), std::string{"0-1 2-3 5-6"});
    SAME(where("aa", plain, "aaaaa"), std::string{"0-2 2-4"});
    SAME(where("pol", cased, "Polska.txt"), std::string{"none"});
    SAME(where("Pol", cased, "Polska.txt"), std::string{"0-3"});
    SAME(where("zolw", plain, "żółw.txt"), std::string{"none"});
    SAME(where("zolw", bare, "Żółw.txt"), std::string{"0-7"});
    SAME(where("żółw", bare, "zolw"), std::string{"0-4"});
    SAME(where("Zolw", both, "Żółw"), std::string{"0-7"});
    SAME(where("Zolw", both, "żółw"), std::string{"none"});
    SAME(where("", plain, "cokolwiek"), std::string{""});
    SAME(where("x", plain, "abc"), std::string{"none"});
}

// A mask fits the whole name, "*" any run and "?" one character, its other signs as written; it
// marks nothing.
TRIAL("Filter: a mask") {
    const Filtering mask{Matching::mask};
    const Filtering cased{Matching::mask, true};
    const Filtering bare{Matching::mask, false, true};

    SAME(where("*.txt", mask, "a.TXT"), std::string{""});
    SAME(where("*.txt", mask, "a.txt.bak"), std::string{"none"});
    SAME(where("?.md", mask, "ą.md"), std::string{""});
    SAME(where("?.md", mask, "ab.md"), std::string{"none"});
    SAME(where("?.md", mask, "😀.md"), std::string{""});
    SAME(where("a+b(1)[2]{3}^$|\\.*", mask, "a+b(1)[2]{3}^$|\\.txt"), std::string{""});
    SAME(where("*.TXT", cased, "a.txt"), std::string{"none"});
    SAME(where("ż*", bare, "Zolw"), std::string{""});
    SAME(where("foto", mask, "foto.jpg"), std::string{"none"});
}

// An expression finds its matches anywhere in the name, each marked (an empty one not); a letter
// after "\" stays as written whatever the case setting; one that does not compile has its fault,
// said in words, and admits everything.
TRIAL("Filter: an expression") {
    const Filtering pattern{Matching::pattern};
    const Filtering bare{Matching::pattern, false, true};

    SAME(where("\\d+", pattern, "foto12a34"), std::string{"4-6 7-9"});
    SAME(where("^A", pattern, "abc"), std::string{"0-1"});
    SAME(where("\\D", pattern, "12a"), std::string{"2-3"});
    SAME(where("x*", pattern, "abc"), std::string{""});
    SAME(where("zol", bare, "żółw"), std::string{"0-6"});
    SAME(where("q", pattern, "abc"), std::string{"none"});

    const Filter broken{"(", pattern};

    OUGHT(broken.fault() == std::regex_constants::error_paren);
    OUGHT(broken.admits(entry_of("abc")));
    OUGHT(!Filter{"a", pattern}.fault().has_value());

    namespace codes = std::regex_constants;

    SAME(twa::fault_said(codes::error_paren), twa::said::filter::paren());
    SAME(twa::fault_said(codes::error_brack), twa::said::filter::brack());
    SAME(twa::fault_said(codes::error_brace), twa::said::filter::brace());
    SAME(twa::fault_said(codes::error_badbrace), twa::said::filter::brace());
    SAME(twa::fault_said(codes::error_badrepeat), twa::said::filter::repeat());
    SAME(twa::fault_said(codes::error_escape), twa::said::filter::escape());
    SAME(twa::fault_said(codes::error_range), twa::said::filter::range());
    SAME(twa::fault_said(codes::error_complexity), twa::said::filter::wrong());
}

// What stays in sight: everything without text; what the filter finds, or inverted what it does
// not; folders always when they stay.
TRIAL("Filter: inverted, folders staying") {
    const Filtering inverted{Matching::text, false, false, true};
    const Filtering folders{Matching::text, false, false, false, true};

    OUGHT(Filter{}.admits(entry_of("a")));
    OUGHT(Filter{"tmp", {}}.admits(entry_of("x.tmp")));
    OUGHT(!Filter{"tmp", {}}.admits(entry_of("x.txt")));
    OUGHT(!Filter{"tmp", inverted}.admits(entry_of("x.tmp")));
    OUGHT(Filter{"tmp", inverted}.admits(entry_of("x.txt")));
    OUGHT(!Filter{"tmp", {}}.admits(entry_of("dir", true)));
    OUGHT(Filter{"tmp", folders}.admits(entry_of("dir", true)));
    OUGHT(!Filter{"tmp", folders}.admits(entry_of("x.txt")));
}

// The options as the settings keep them, read back: only those that differ from the built-in ones
// go to the file; a way of matching the settings do not know is plain text, and a value of another
// shape gives way to the built-in one.
TRIAL("Filter: the options kept in the settings and read back") {
    Desk desk;
    const Filtering all{Matching::pattern, true, true, true, true};
    twa::Options options{twa::trial::settings_of(desk)};

    SAME(options.filtering(), Filtering{});

    options.set_filtering(all);

    OUGHT(twa::trial::keep_settings(desk, options.settings()).find("\"pattern\"") != std::string::npos);
    SAME(twa::Options{twa::trial::settings_of(desk)}.filtering(), all);

    options.set_filtering(Filtering{Matching::mask});
    (void)twa::trial::keep_settings(desk, options.settings());

    SAME(twa::Options{twa::trial::settings_of(desk)}.filtering(), Filtering{Matching::mask});

    options.set_filtering(Filtering{});

    SAME(tal::json::written(tal::json::parsed(twa::trial::keep_settings(desk, options.settings()))), std::string{R"({"version":1})"});
    SAME(twa::Options{twa::trial::settings_of(desk, R"({"filter": {"matching": "odd", "cased": 1, "folders": true}})")}.filtering(),
         (Filtering{Matching::text, false, false, false, true}));

    for (const Matching one : {Matching::text, Matching::mask, Matching::pattern}) SAME(twa::matching_of(twa::matching_name(one)), one);
}

// Ctrl+F opens the line; each letter filters, ".." staying, the cursor on what it stood on when it
// is still in sight; the foot says how many of how many. Enter closes the line, the filter
// staying; Esc in the list takes it away. A marked entry the filter hides loses its mark. The
// switches follow Alt and clicks, lit when on, and the options go to the settings; an expression
// that does not compile turns the field red, says why and keeps the rows. ↑ and ↓ in the line move
// the cursor. The line opens again with the card's filter, its options and the cursor at its end.
// Another folder shows whole, the line closed, also when it was open; Ctrl+F there starts with the
// options used last, but not in this computer; Esc in the line takes the filter away too.
TRIAL("Filter: the line in a folder view") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    desk.make_folder("/home/A");
    desk.write_file("/home/A/x.txt", "x");
    desk.write_file("/home/raport.txt", "r");
    desk.write_file("/home/Rachunek.pdf", "r");
    desk.write_file("/home/zdjęcie.jpg", "z");
    desk.write_file("/home/żółw.png", "z");

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();

    card.point("raport.txt");
    card.toggle();
    card.point("zdjęcie.jpg");
    card.toggle();
    card.point("Rachunek.pdf");
    scene.press(Key{U'f', Mods{.ctrl = true}});
    settle(desk, scene);

    FolderView& view = shown.view();

    OUGHT(view.filter_field() != nullptr);
    SAME(shown.document.focused(), static_cast<tal::Node*>(view.filter_field()));

    scene.type("ra");
    settle(desk, scene);

    SAME(shown.names(), (std::vector<std::string>{"..", "Rachunek.pdf", "raport.txt"}));
    SAME(std::string{card.current()->where.name()}, std::string{"Rachunek.pdf"});
    SAME(card.marked().size(), std::size_t{1});

    card.select_all(false);
    settle(desk, scene);

    SAME(view.status(), twa::said::folder::summary(2, "2"));
    SAME(*view.filter_count()->text, twa::said::folder::counted("2", "5"));
    OUGHT(!card.rows()->entry(1, 0).marks.empty());
    OUGHT(card.rows()->entry(0, 0).marks.empty());

    scene.press(Key{U'c', Mods{.ctrl = true, .alt = true}});
    scene.press(Key{U'\u0163', Mods{.alt = true}});
    settle(desk, scene);

    OUGHT(!view.switches()[2]->has_class("on"));

    scene.press(Key{U'c', Mods{.alt = true}});
    settle(desk, scene);

    SAME(shown.names(), (std::vector<std::string>{"..", "raport.txt"}));
    OUGHT(view.switches()[2]->has_class("on"));
    OUGHT(shown.screen->options().filtering().cased);
    SAME(std::string{card.current()->where.name()}, std::string{"raport.txt"});

    scene.press(Key{U'c', Mods{.alt = true}});
    scene.press(Key{U'f', Mods{.alt = true}});
    settle(desk, scene);

    SAME(shown.names(), (std::vector<std::string>{"..", "A", "Rachunek.pdf", "raport.txt"}));
    OUGHT(view.switches()[5]->has_class("on"));

    scene.press(Key{U'n', Mods{.alt = true}});
    settle(desk, scene);

    SAME(shown.names(), (std::vector<std::string>{"..", "A", "zdjęcie.jpg", "żółw.png"}));

    scene.press(Key{U'n', Mods{.alt = true}});
    scene.press(Key{U'f', Mods{.alt = true}});
    scene.press(Key{Code::backspace});
    scene.press(Key{Code::backspace});
    scene.type("zo");
    settle(desk, scene);

    SAME(shown.names(), (std::vector<std::string>{".."}));

    scene.press(Key{U'a', Mods{.alt = true}});
    settle(desk, scene);

    SAME(shown.names(), (std::vector<std::string>{"..", "żółw.png"}));

    scene.press(Key{U'a', Mods{.alt = true}});
    scene.press(Key{U'm', Mods{.alt = true}});
    scene.press(Key{Code::backspace});
    scene.press(Key{Code::backspace});
    scene.type("*.txt");
    settle(desk, scene);

    SAME(shown.names(), (std::vector<std::string>{"..", "raport.txt"}));
    OUGHT(view.switches()[0]->has_class("on"));

    scene.press(Key{U'r', Mods{.alt = true}});
    settle(desk, scene);

    OUGHT(!view.switches()[0]->has_class("on"));
    OUGHT(view.switches()[1]->has_class("on"));
    OUGHT(view.filter_field()->has_class("wrong"));
    SAME(view.status(), twa::fault_said(*Filter("*.txt", Filtering{Matching::pattern}).fault()));
    SAME(shown.names(), (std::vector<std::string>{"..", "raport.txt"}));

    for (int one = 0; one < 5; ++one) scene.press(Key{Code::backspace});

    scene.type("^r");
    settle(desk, scene);

    OUGHT(!view.filter_field()->has_class("wrong"));
    SAME(shown.names(), (std::vector<std::string>{"..", "Rachunek.pdf", "raport.txt"}));

    scene.press(Key{Code::up});
    settle(desk, scene);

    SAME(std::string{card.current()->where.name()}, std::string{"Rachunek.pdf"});

    scene.press(Key{Code::down});
    settle(desk, scene);

    SAME(std::string{card.current()->where.name()}, std::string{"raport.txt"});

    scene.click(scene.where(".*").value_or(tal::Spot{}));
    settle(desk, scene);

    OUGHT(!view.switches()[1]->has_class("on"));
    SAME(shown.document.focused(), static_cast<tal::Node*>(view.filter_field()));

    scene.press(Key{U'c', Mods{.alt = true}});
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(view.filter_field() == nullptr);
    SAME(card.filter().text(), std::string{"^r"});
    SAME(shown.document.focused(), static_cast<tal::Node*>(&view.table()));

    SAME(view.status(), twa::said::folder::filtered("^r", "0", "5"));

    shown.screen->show_filter();
    settle(desk, scene);

    OUGHT(view.switches()[2]->has_class("on"));

    scene.type("a");
    settle(desk, scene);

    SAME(card.filter().text(), std::string{"^ra"});

    scene.press(Key{Code::backspace});
    scene.press(Key{U'c', Mods{.alt = true}});
    scene.press(Key{Code::enter});
    settle(desk, scene);

    scene.press(Key{Code::escape});
    settle(desk, scene);

    OUGHT(card.filter().empty());
    SAME(shown.names().size(), std::size_t{6});
    SAME(view.status(), twa::said::folder::summary(5, "5"));

    scene.press(Key{U'f', Mods{.ctrl = true}});
    scene.type("a");
    scene.press(Key{Code::enter});
    settle(desk, scene);
    card.point("A");
    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(card.folder(), Path{"/home/A"});
    OUGHT(card.filter().empty());
    OUGHT(view.filter_field() == nullptr);
    SAME(shown.names(), (std::vector<std::string>{"..", "x.txt"}));

    scene.press(Key{U'f', Mods{.ctrl = true}});
    settle(desk, scene);

    SAME(card.filter().how(), Filtering{});
    OUGHT(!view.switches()[2]->has_class("on"));

    scene.type("q");
    settle(desk, scene);

    SAME(shown.names(), (std::vector<std::string>{".."}));

    card.go(Path{"/home"});
    settle(desk, scene);

    OUGHT(view.filter_field() == nullptr);

    card.go(Path{});
    settle(desk, scene);
    scene.press(Key{U'f', Mods{.ctrl = true}});
    settle(desk, scene);

    OUGHT(view.filter_field() == nullptr);

    card.go(Path{"/home/A"});
    settle(desk, scene);
    scene.press(Key{U'f', Mods{.ctrl = true}});
    scene.type("q");
    settle(desk, scene);

    scene.press(Key{Code::escape});
    settle(desk, scene);

    OUGHT(view.filter_field() == nullptr);
    OUGHT(card.filter().empty());
    SAME(shown.names(), (std::vector<std::string>{"..", "x.txt"}));
}

// Several masks parted by ";": a name any of them fits passes, the spaces around each and an empty
// one not counting.
TRIAL("Filter: several masks parted by a semicolon") {
    const Filtering mask{Matching::mask};

    SAME(where("*.mkv; *.mp4", mask, "film.MP4"), std::string{""});
    SAME(where("*.mkv; *.mp4", mask, "film.mkv"), std::string{""});
    SAME(where("*.mkv; *.mp4", mask, "film.avi"), std::string{"none"});
    SAME(where(" ; *.txt ;", mask, "notes.txt"), std::string{""});
    SAME(where("a;b", Filtering{}, "a;b.txt"), std::string{"0-3"});
}

// What a filter lets through marked at once by +, unmarked by -, and the marks turned over by *;
// the marks stay once the filter is taken away (Esc). The menu of the right button has the three.
TRIAL("Filter: what it lets through marked by +, the marks staying without it; - and *") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    desk.make_folder("/home/A");
    desk.write_file("/home/a.mkv", "a");
    desk.write_file("/home/b.mp4", "b");
    desk.write_file("/home/c.txt", "c");

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();
    const auto marked = [&card] {
        std::vector<std::string> made;

        for (const tal::fs::Entry& one : card.marked()) made.emplace_back(one.where.name());

        return made;
    };

    scene.press(Key{U'f', Mods{.ctrl = true}});
    settle(desk, scene);

    if (!shown.view().switches()[0]->has_class("on")) scene.press(Key{U'm', Mods{.alt = true}});

    scene.type("*.mkv; *.mp4");
    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(shown.names(), (std::vector<std::string>{"..", "a.mkv", "b.mp4"}));

    scene.press(*Key::from_string("+"));
    settle(desk, scene);

    SAME(marked(), (std::vector<std::string>{"a.mkv", "b.mp4"}));

    scene.press(Key{Code::escape});
    settle(desk, scene);

    SAME(shown.names(), (std::vector<std::string>{"..", "A", "a.mkv", "b.mp4", "c.txt"}));
    SAME(marked(), (std::vector<std::string>{"a.mkv", "b.mp4"}));

    scene.press(*Key::from_string("*"));
    settle(desk, scene);

    SAME(marked(), (std::vector<std::string>{"A", "c.txt"}));

    scene.press(*Key::from_string("-"));
    settle(desk, scene);

    OUGHT(marked().empty());

    const std::optional<tal::Spot> named = scene.where("c.txt");

    OUGHT(named.has_value());

    if (!named) return;

    scene.click(*named, tal::MouseButton::right);
    settle(desk, scene);

    for (const std::string& one : {twa::said::commands::select_shown(), twa::said::commands::unselect_shown(), twa::said::commands::select_invert()}) OUGHT(scene.where(one).has_value());
}
