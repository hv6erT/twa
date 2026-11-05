#include "twa/draft.hpp"
#include "talcite/fs.hpp"

#include <cstddef>
#include <string>

#include "talcite/event.hpp"
#include "talcite/root.hpp"

#include "proving.hpp"
#include "stage.hpp"

namespace {

using talcite::Bytes;
using talcite::Snapshot;

}

// The name goes to the left and the position to the right; how much lies between them is known only
// when painting, because only then is the allotted size known.
TRIAL("Editing: the status line spans the full width, the content below it") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Draft>();

    top.children().add(one);

    same(read(top.render({{0, 0}, {40, 5}}), 0), std::string{""});

    one->await("/dom/plik.txt");
    one->show("/dom/plik.txt", talcite::bytes("abc\ndef\n"));

    const Snapshot made = top.render({{0, 0}, {40, 5}});

    const std::string said = read(made, 0);

    ought(said.starts_with("plik.txt"));
    ought(said.ends_with("1:1"));
    same(said.size(), std::size_t{40});

    same(read(made, 1), std::string{"abc"});
    same(read(made, 2), std::string{"def"});

    // A narrower rectangle: the same name, the same end, less room in the middle.
    same(read(top.render({{0, 0}, {20, 5}}), 0).size(), std::size_t{20});
}

TRIAL("Editing: the position follows the cursor and the asterisk follows a change") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Draft>();

    top.children().add(one);

    one->await("/dom/plik.txt");
    one->show("/dom/plik.txt", talcite::bytes("abc\ndef\n"));

    (void)top.render({{0, 0}, {40, 5}});

    one->editor()->cursor(5);

    ought(read(top.render({{0, 0}, {40, 5}}), 0).ends_with("2:2"));
    ought(!one->editor()->dirty());
    ought(read(top.render({{0, 0}, {40, 5}}), 0).find("plik.txt *") == std::string::npos);

    one->editor()->insert("X");

    const std::string said = read(top.render({{0, 0}, {40, 5}}), 0);

    ought(said.starts_with("plik.txt *"));
    ought(one->editor()->dirty());
}

TRIAL("Editing: loading starts clean, clear releases the document") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Draft>();

    top.children().add(one);

    one->await("/dom/plik.txt");
    one->show("/dom/plik.txt", talcite::bytes("abc\n"));
    one->editor()->insert("X");

    ought(one->editor()->dirty());

    // A new document is a new journal: `hold` starts clean.
    one->await("/dom/inny.txt");
    one->show("/dom/inny.txt", talcite::bytes("zzz\n"));

    ought(!one->editor()->dirty());
    same(read(top.render({{0, 0}, {40, 5}}), 1), std::string{"zzz"});

    one->clear();

    const Snapshot made = top.render({{0, 0}, {40, 5}});

    same(read(made, 0), std::string{""});
    same(read(made, 1), std::string{""});
    same(talcite::fs::to_string(one->where()), std::string{""});
}

// Before the content arrives the page shows a frame and says the file is loading; arrival counts
// only for the path it waits for. The page keeps the focus and hands it to the document on arrival.
TRIAL("Editing: awaiting shows a frame, arrival for another path is ignored") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Draft>();

    top.children().add(one);
    (void)top.render({{0, 0}, {40, 5}});

    one->await("/dom/plik.txt");
    one->focus();

    ought(one->awaiting());
    same(top.focused_node(), static_cast<talcite::ui::Node*>(one.get()));

    Snapshot made = top.render({{0, 0}, {40, 5}});

    ought(read(made, 0).starts_with("plik.txt   loading"));
    ought(read(made, 1).find("plik.txt") != std::string::npos);

    one->show("/dom/inny.txt", talcite::bytes("zzz\n"));

    ought(one->awaiting());

    one->show("/dom/plik.txt", talcite::bytes("abc\n"));

    ought(!one->awaiting());
    ought(one->editor()->focused());

    made = top.render({{0, 0}, {40, 5}});

    same(read(made, 1), std::string{"abc"});
}
