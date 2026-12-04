#include <algorithm>
#include <array>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/clipboard.hpp"
#include "tal/controls.hpp"
#include "tal/desktop.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/http.hpp"
#include "tal/json.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/scene.hpp"
#include "tal/secrets.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"
#include "tal/text.hpp"

#include "desk.hpp"
#include "evidence.hpp"
#include "folder.hpp"
#include "item.hpp"
#include "journal.hpp"
#include "library.hpp"
#include "operations.hpp"
#include "options.hpp"
#include "pictures.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "shelving.hpp"
#include "searching.hpp"
#include "tidying.hpp"

// Tidying a library: the steps that put films where the layout of the server wants them, carried
// out through a log in the library that knows a step cut short, stopped by a step that fails and
// finished or taken back after; the card of the tidying with its groups, choices and titles typed,
// and the journal taking the whole tidying back at once.

namespace {

using namespace std::chrono_literals;
using tal::Path;
using tal::testing::Scene;
using twa::Recognized;
using twa::Standing;
using twa::TidyCard;
using twa::TidyLog;
using twa::TidyStep;
using twa::trial::Desk;

// Whether `where` is on the disk of `desk`.
bool on_disk(Desk& desk, const std::string& where) {
    try {
        (void)tal::wait(desk.loop, desk.memory->look(Path{where}));
    } catch (const tal::Trouble&) {
        return false;
    }

    return true;
}

// The library of films /Filmy of the disk of `desk`, for Jellyfin: a film to be moved, one in a
// folder of another name, one without a year, one in place.
void shelved(Desk& desk) {
    desk.folder("/Filmy/Alien (1979)");
    desk.file("/Filmy/Alien (1979)/Alien (1979).mkv", "a");
    desk.file("/Filmy/Diuna.2021.2160p.WEB-DL.mkv", "d");
    desk.folder("/Filmy/Solaris.1972.DVD");
    desk.file("/Filmy/Solaris.1972.DVD/Solaris.1972.DVD.mkv", "s");
    desk.file("/Filmy/Heat [1080p].mkv", "h");
    tal::wait(desk.loop, twa::founded(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, twa::Library{}));
}

// A screen over the disk of `desk`, home at /Filmy, in two columns, shown on `scene`.
struct Shown {
    Shown(Desk& desk, Scene& scene) : document(scene.time()) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<twa::Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                               tal::Port<tal::Desktop>{desk.desktop}, Path{"/Filmy"}, std::nullopt, twa::trial::settings_of(desk));
        (void)layers->open(screen);
        scene.show(document);
        screen->begun();
        QUIETED(desk.loop);
        screen->workspace().lay("cols2");
        QUIETED(desk.loop);
        scene.wait(0ms);
    }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<twa::Screen> screen;
};

}

// The files of an album go one by one, the folders of the target made first; the folder of the
// album they left is cleared, but not the folder above it, nor one a target lies in. A loose film
// goes into the folder of its target, made first; a folder of a film takes the name of the
// target's folder and its film the target's name; a series keeps its episodes' names; what is in
// place has no steps.
TRIAL("Tidying: the steps that put a film in place") {
    const Path root{"/Filmy"};
    const Path music{"/Muzyka"};
    Recognized nested{Standing::moving};

    nested.inside = {{"Inne/zle/01.mp3", "Kult/Spokojnie (1988)/01 - A.mp3"}};

    SAME(twa::planned(music, music / "Inne" / "zle", true, nested),
         (std::vector<TidyStep>{{TidyStep::Deed::make, {}, music / "Kult"},
                                {TidyStep::Deed::make, {}, music / "Kult" / "Spokojnie (1988)"},
                                {TidyStep::Deed::move, music / "Inne" / "zle" / "01.mp3", music / "Kult" / "Spokojnie (1988)" / "01 - A.mp3"},
                                {TidyStep::Deed::clear, {}, music / "Inne" / "zle"}}));

    Recognized within{Standing::moving};

    within.inside = {{"Kult/Spokojnie (1988)/CD/01.mp3", "Kult/Spokojnie (1988)/01 - A.mp3"}};

    SAME(twa::planned(music, music / "Kult" / "Spokojnie (1988)", true, within),
         (std::vector<TidyStep>{{TidyStep::Deed::make, {}, music / "Kult"},
                                {TidyStep::Deed::make, {}, music / "Kult" / "Spokojnie (1988)"},
                                {TidyStep::Deed::move, music / "Kult" / "Spokojnie (1988)" / "CD" / "01.mp3", music / "Kult" / "Spokojnie (1988)" / "01 - A.mp3"},
                                {TidyStep::Deed::clear, {}, music / "Kult" / "Spokojnie (1988)" / "CD"}}));

    Recognized loose{Standing::moving, {}, "Diuna.2021.mkv", "Diuna (2021)/Diuna (2021).mkv"};

    SAME(twa::planned(root, root / "Diuna.2021.mkv", false, loose),
         (std::vector<TidyStep>{{TidyStep::Deed::make, {}, root / "Diuna (2021)"}, {TidyStep::Deed::move, root / "Diuna.2021.mkv", root / "Diuna (2021)" / "Diuna (2021).mkv"}}));

    Recognized folder{Standing::moving, {}, "Solaris.1972/Solaris.1972.mkv", "Solaris (1972)/Solaris (1972).mkv"};

    SAME(twa::planned(root, root / "Solaris.1972", true, folder),
         (std::vector<TidyStep>{{TidyStep::Deed::move, root / "Solaris.1972", root / "Solaris (1972)"},
                                {TidyStep::Deed::move, root / "Solaris (1972)" / "Solaris.1972.mkv", root / "Solaris (1972)" / "Solaris (1972).mkv"}}));

    Recognized series{Standing::moving, {}, "Poirot/Season 01/Poirot S01E01.mkv", "Poirot (1989)/Season 01/Poirot S01E01.mkv", {}, 70};

    SAME(twa::planned(root, root / "Poirot", true, series), (std::vector<TidyStep>{{TidyStep::Deed::move, root / "Poirot", root / "Poirot (1989)"}}));

    Recognized placed{Standing::placed, {}, "Alien (1979)/Alien (1979).mkv", "Alien (1979)/Alien (1979).mkv"};

    OUGHT(twa::planned(root, root / "Alien (1979)", true, placed).empty());

    TidyLog log{std::chrono::system_clock::time_point{std::chrono::seconds{1000}}, twa::planned(root, root / "Diuna.2021.mkv", false, loose), "why"};

    log.steps[0].done = true;
    log.steps[1].doing = true;

    SAME(TidyLog::read(log.saved()), std::optional<TidyLog>{log});
    OUGHT(!TidyLog::read(tal::json::parsed(R"({"steps": [{"deed": "move"}]})")).has_value());
    OUGHT(!TidyLog::read(tal::json::parsed("[]")).has_value());
}

// The steps go through a log in the library, written before each: one that fails stops the tidying,
// the log keeping how far it went and why, where a later start finds it; once the way is free, the
// rest is done, the log goes and the traces of all the steps come back. A step begun whose result
// is there and whose source is gone counts as done; a copy begun whose result is there was cut
// short, and is made again whole. Taken back, what was done goes back and an empty folder made
// goes.
TRIAL("Tidying: carried out through a log, stopped, finished and taken back") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};
    const Path root{"/Filmy"};

    shelved(desk);
    desk.folder("/Filmy/Heat (1995)");
    desk.file("/Filmy/Heat (1995)/Heat (1995).mkv", "taken");

    auto log = std::make_shared<TidyLog>();

    log->steps = twa::planned(root, root / "Diuna.2021.2160p.WEB-DL.mkv", false, Recognized{Standing::moving, {}, "Diuna.2021.2160p.WEB-DL.mkv", "Diuna (2021)/Diuna (2021).mkv"});

    for (TidyStep& one : twa::planned(root, root / "Heat [1080p].mkv", false, Recognized{Standing::moving, {}, "Heat [1080p].mkv", "Heat (1995)/Heat (1995).mkv"})) log->steps.push_back(one);

    bool stopped = false;

    try {
        (void)tal::wait(desk.loop, twa::carried_out(files, root, log));
    } catch (const tal::Trouble&) {
        stopped = true;
    }

    OUGHT(stopped);
    OUGHT(on_disk(desk, "/Filmy/Diuna (2021)/Diuna (2021).mkv"));
    OUGHT(on_disk(desk, "/Filmy/Heat [1080p].mkv"));

    const std::optional<TidyLog> found = tal::wait(desk.loop, twa::pending_tidy(files, root));

    OUGHT(found.has_value());
    SAME(found->done(), std::size_t{3});
    OUGHT(!found->trouble.empty());

    desk.gone("/Filmy/Heat (1995)/Heat (1995).mkv");

    auto again = std::make_shared<TidyLog>(*found);
    const std::vector<twa::Operation::Trace> traces = tal::wait(desk.loop, twa::carried_out(files, root, again));

    OUGHT(on_disk(desk, "/Filmy/Heat (1995)/Heat (1995).mkv"));
    OUGHT(!tal::wait(desk.loop, twa::pending_tidy(files, root)).has_value());
    SAME(traces.size(), std::size_t{3});

    auto cut = std::make_shared<TidyLog>();

    cut->steps = {TidyStep{TidyStep::Deed::move, root / "Solaris.1972.DVD", root / "Solaris (1972)", true, false}};
    tal::wait(desk.loop, desk.memory->move(Path{"/Filmy/Solaris.1972.DVD"}, Path{"/Filmy/Solaris (1972)"}));

    SAME(tal::wait(desk.loop, twa::carried_out(files, root, cut)).size(), std::size_t{1});

    auto copied = std::make_shared<TidyLog>();

    desk.folder("/Filmy/Kopia (2000)");
    desk.file("/Filmy/Kopia (2000)/Kopia (2000).mkv", "pół kopii");
    copied->steps = {TidyStep{TidyStep::Deed::copy, root / "Heat (1995)" / "Heat (1995).mkv", root / "Kopia (2000)" / "Kopia (2000).mkv", true, false}};

    SAME(tal::wait(desk.loop, twa::carried_out(files, root, copied)).size(), std::size_t{1});
    SAME(tal::text::of(tal::wait(desk.loop, desk.memory->read(Path{"/Filmy/Kopia (2000)/Kopia (2000).mkv"}))), std::string{"h"});

    tal::wait(desk.loop, twa::taken_back(files, root, again));

    OUGHT(on_disk(desk, "/Filmy/Diuna.2021.2160p.WEB-DL.mkv"));
    OUGHT(on_disk(desk, "/Filmy/Heat [1080p].mkv"));
    OUGHT(!on_disk(desk, "/Filmy/Diuna (2021)"));
}

// Alt+U on a folder of a library opens the tidying beside it: to be decided "Heat", ready the two
// to be moved, chosen, and the count of those in place. Space leaves one out; Enter on "Heat" opens
// the search, where the sources (silent here) find nothing and say so, with the ways on; Alt+R
// asks for its title and year in a field of one line (the window no higher than it needs), a
// title without a year is refused, "Heat (1995)" makes it ready and chosen, marked as named by
// hand (✎). Carried out, the films are
// moved and the card says so; the journal has it as one entry, and Ctrl+Z takes it all back.
TRIAL("Tidying: the card, its choices and titles, carried out and taken back") {
    Desk desk;
    Scene scene{{.screen = {140, 34}}};

    shelved(desk);

    Shown shown{desk, scene};
    auto* folder = dynamic_cast<twa::FolderCard*>(shown.screen->workspace().active()->card());

    OUGHT(folder != nullptr && folder->recognition() != nullptr);

    scene.press(*tal::Key::from_string("Alt+U"));
    QUIETED(desk.loop);
    scene.wait(0ms);

    auto* card = dynamic_cast<TidyCard*>(shown.screen->workspace().active()->card());

    OUGHT(card != nullptr);
    OUGHT(shown.screen->workspace().active() == shown.screen->workspace().panes()[1]);
    SAME(card->chosen(), std::size_t{2});
    OUGHT(scene.where(twa::said::tidy::deciding("1")).has_value());
    OUGHT(scene.where(twa::said::tidy::ready("2")).has_value());
    OUGHT(scene.where(twa::said::tidy::placed("1")).has_value());

    auto& view = dynamic_cast<twa::TidyView&>(*shown.screen->workspace().active()->view());
    const auto line_of = [&view, card](const std::string& name) {
        std::size_t row = 0;

        while (row < view.lines().size() && !(view.lines()[row] && card->items()[*view.lines()[row]].name == name)) ++row;

        return row;
    };

    view.table().current = line_of("Diuna.2021.2160p.WEB-DL.mkv");
    scene.press(*tal::Key::from_string("Space"));
    scene.wait(0ms);

    SAME(card->chosen(), std::size_t{1});

    scene.press(*tal::Key::from_string("Space"));
    view.table().current = line_of("Heat [1080p].mkv");
    scene.press(tal::Key{tal::Code::enter});
    QUIETED(desk.loop);
    scene.wait(0ms);

    auto* search = dynamic_cast<twa::SearchForm*>(shown.layers->top());

    OUGHT(search != nullptr);
    OUGHT(search->found().candidates.empty());
    OUGHT(scene.where(twa::said::search::none()).has_value());
    OUGHT(scene.where(twa::said::search::leave()).has_value());

    scene.press(*tal::Key::from_string("Alt+R"));
    scene.wait(0ms);

    auto* form = dynamic_cast<twa::TitleForm*>(shown.layers->top());

    OUGHT(form != nullptr);
    SAME(form->field().area().size.high, 1);
    OUGHT(form->area().size.high < 12);

    form->field().text = "Heat";
    scene.press(tal::Key{tal::Code::enter});
    scene.wait(0ms);

    OUGHT(shown.layers->top() == form);
    OUGHT(scene.where(twa::said::tidy::unparsed()).has_value());

    form->field().text = "Heat (1995)";
    scene.press(tal::Key{tal::Code::enter});
    scene.wait(0ms);

    OUGHT(shown.layers->top() == shown.screen.get());
    SAME(card->chosen(), std::size_t{3});
    OUGHT(scene.where("[x] ✎ " + twa::said::tidy::going("Heat [1080p].mkv", "Heat (1995)")).has_value());

    card->name("Diuna.2021.2160p.WEB-DL.mkv", "Diuna");

    for (const TidyCard::Item& one : card->items())
        if (one.name == "Diuna.2021.2160p.WEB-DL.mkv") SAME(one.known.target, std::string{"Diuna (2021)/Diuna (2021).mkv"});

    const std::size_t records = shown.screen->journal().records().size();

    card->run();
    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(card->stage(), TidyCard::Stage::done);
    OUGHT(on_disk(desk, "/Filmy/Diuna (2021)/Diuna (2021).mkv"));
    OUGHT(on_disk(desk, "/Filmy/Solaris (1972)/Solaris (1972).mkv"));
    OUGHT(on_disk(desk, "/Filmy/Heat (1995)/Heat (1995).mkv"));
    OUGHT(scene.where(twa::said::tidy::undo_hint()).has_value());
    SAME(shown.screen->journal().records().size(), records + 1);

    shown.screen->commands().find("undo")->run();
    QUIETED(desk.loop);

    OUGHT(on_disk(desk, "/Filmy/Diuna.2021.2160p.WEB-DL.mkv"));
    OUGHT(on_disk(desk, "/Filmy/Solaris.1972.DVD/Solaris.1972.DVD.mkv"));
    OUGHT(on_disk(desk, "/Filmy/Heat [1080p].mkv"));
    OUGHT(!on_disk(desk, "/Filmy/Diuna (2021)"));
}

namespace {

// Runs the button `text` under `from`; whether there is one.
bool pressed(tal::Node& from, const std::string& text) {
    std::vector<tal::Node*> waiting{&from};

    while (!waiting.empty()) {
        tal::Node* one = waiting.back();

        waiting.pop_back();

        if (auto* button = dynamic_cast<tal::Button*>(one); button != nullptr && button->action().text() == text) {
            button->action().run();

            return true;
        }

        for (tal::Node& child : one->children()) waiting.push_back(&child);
    }

    return false;
}

// A tidying of /Filmy of `desk` stopped after its first two steps: Diuna moved, Heat refused by a
// film of that name where it goes.
void stopped(Desk& desk) {
    const tal::Port<tal::fs::Files> files{desk.memory};
    const Path root{"/Filmy"};
    auto log = std::make_shared<TidyLog>();

    desk.folder("/Filmy/Heat (1995)");
    desk.file("/Filmy/Heat (1995)/Heat (1995).mkv", "taken");
    log->steps = twa::planned(root, root / "Diuna.2021.2160p.WEB-DL.mkv", false, Recognized{Standing::moving, {}, "Diuna.2021.2160p.WEB-DL.mkv", "Diuna (2021)/Diuna (2021).mkv"});

    for (TidyStep& one : twa::planned(root, root / "Heat [1080p].mkv", false, Recognized{Standing::moving, {}, "Heat [1080p].mkv", "Heat (1995)/Heat (1995).mkv"})) log->steps.push_back(one);

    try {
        (void)tal::wait(desk.loop, twa::carried_out(files, root, log));
    } catch (const tal::Trouble&) {
    }
}

}

// A folder of a library whose tidying stopped says so over its table: when, after how many of how
// many steps and why, that the files are whole, and "Finish", "Undo" and "Later". Finished, the
// rest is done and the journal has the whole tidying; taken back, the steps done go back; "Later"
// only hides it, and the next card of the library says it again.
TRIAL("Tidying: a tidying that stopped is finished, taken back or left for later") {
    for (int way = 0; way < 3; ++way) {
        Desk desk;
        Scene scene{{.screen = {140, 34}}};

        shelved(desk);
        stopped(desk);

        Shown shown{desk, scene};
        auto* folder = dynamic_cast<twa::FolderCard*>(shown.screen->workspace().active()->card());
        tal::Node& view = *shown.screen->workspace().active()->view();

        OUGHT(folder != nullptr && folder->interrupted() != nullptr);
        SAME(folder->interrupted()->done(), std::size_t{3});
        OUGHT(scene.where(twa::said::tidy::whole().substr(0, 20)).has_value());
        OUGHT(scene.where(twa::said::tidy::finish("1")).has_value());
        OUGHT(scene.where(twa::said::tidy::take_back("3")).has_value());

        const std::size_t records = shown.screen->journal().records().size();

        if (way == 0) {
            desk.gone("/Filmy/Heat (1995)/Heat (1995).mkv");

            OUGHT(pressed(view, twa::said::tidy::finish("1")));
            QUIETED(desk.loop);
            scene.wait(0ms);

            OUGHT(folder->interrupted() == nullptr);
            OUGHT(on_disk(desk, "/Filmy/Heat (1995)/Heat (1995).mkv"));
            SAME(shown.screen->journal().records().size(), records + 1);
            OUGHT(!scene.where(twa::said::tidy::finish("1")).has_value());
        } else if (way == 1) {
            OUGHT(pressed(view, twa::said::tidy::take_back("3")));
            QUIETED(desk.loop);
            scene.wait(0ms);

            OUGHT(folder->interrupted() == nullptr);
            OUGHT(on_disk(desk, "/Filmy/Diuna.2021.2160p.WEB-DL.mkv"));
            OUGHT(!on_disk(desk, "/Filmy/Diuna (2021)"));
            SAME(shown.screen->journal().records().size(), records);
        } else {
            OUGHT(pressed(view, twa::said::tidy::later()));
            QUIETED(desk.loop);
            scene.wait(0ms);

            OUGHT(folder->interrupted() == nullptr);
            OUGHT(!scene.where(twa::said::tidy::finish("1")).has_value());

            folder->refresh();
            QUIETED(desk.loop);

            OUGHT(folder->interrupted() == nullptr);
            OUGHT(tal::wait(desk.loop, twa::pending_tidy(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"})).has_value());
        }
    }
}

// W8a. "Finish" goes through the queue, the folder saying nothing of what stopped while the queue
// holds its log. The target taken (Heat (1995).mkv, there already) asks first: replace puts what is
// there aside in the library's trash and goes on; both gives the film a free name; skip leaves it
// where it was; abort stops, the log kept with the steps the journal has noted, and the folder says
// again that it stopped. A step that fails for another reason (its source gone) asks too: stopped
// there, the folder says why; tried again once the source is back, it goes on to the target taken.
// "Undo" goes through the queue as well, and the steps done go back. Each finishing is one record
// of the journal, of all the steps no record has, but not of a folder that was there already (that
// of the film, the library's trash).
TRIAL("Tidying: finished through the queue, the target taken asked about") {
    using twa::Answer;
    using twa::Operation;
    using twa::Question;
    using twa::Stage;

    for (int way = 0; way < 7; ++way) {
        Desk desk;
        Scene scene{{.screen = {140, 34}}};

        shelved(desk);
        stopped(desk);

        if (way == 0) desk.folder(twa::library_trash(Path{"/Filmy"}).text());

        Shown shown{desk, scene};
        auto* folder = dynamic_cast<twa::FolderCard*>(shown.screen->workspace().active()->card());
        tal::Node& view = *shown.screen->workspace().active()->view();
        twa::Operations& queue = shown.screen->operations();
        const std::size_t records = shown.screen->journal().records().size();

        OUGHT(folder != nullptr && folder->interrupted() != nullptr);

        if (folder == nullptr) return;

        if (way == 5) {
            OUGHT(pressed(view, twa::said::tidy::take_back("3")));
            scene.wait(0ms);

            OUGHT(!queue.all().empty() && queue.all().back()->kind() == Operation::Kind::take_back && folder->interrupted() == nullptr);

            QUIETED(desk.loop);
            scene.wait(0ms);

            SAME(queue.all().back()->stage(), Stage::done);
            OUGHT(folder->interrupted() == nullptr && on_disk(desk, "/Filmy/Diuna.2021.2160p.WEB-DL.mkv") && !on_disk(desk, "/Filmy/Diuna (2021)"));
            SAME(shown.screen->journal().records().size(), records);

            continue;
        }

        if (way == 4 || way == 6) desk.gone("/Filmy/Heat [1080p].mkv");

        OUGHT(pressed(view, twa::said::tidy::finish("1")));
        scene.wait(0ms);

        OUGHT(!queue.all().empty() && queue.all().back()->kind() == Operation::Kind::finish && folder->interrupted() == nullptr);

        const std::shared_ptr<Operation> going = queue.all().back();

        UNTIL(desk.loop, going->stage() == Stage::asking);
        folder->refresh();
        QUIETED(desk.loop);

        OUGHT(going->question().has_value() && folder->interrupted() == nullptr);
        SAME(going->total(), std::size_t{4});
        SAME(going->done(), std::size_t{3});

        if (!going->question()) continue;

        if (way == 6) {
            SAME(going->question()->concern, Question::Concern::trouble);

            desk.file("/Filmy/Heat [1080p].mkv", "h");
            going->answer(Answer::retry);
            UNTIL(desk.loop, (going->question().has_value() && going->question()->concern == Question::Concern::clash) || going->finished());

            OUGHT(going->question().has_value() && going->question()->concern == Question::Concern::clash);

            going->answer(Answer::replace);
            QUIETED(desk.loop);

            SAME(going->stage(), Stage::done);
            SAME(tal::text::of(tal::wait(desk.loop, desk.memory->read(Path{"/Filmy/Heat (1995)/Heat (1995).mkv"}))), std::string{"h"});

            continue;
        }

        if (way == 4) {
            SAME(going->question()->concern, Question::Concern::trouble);
            OUGHT(!going->question()->trouble.empty());

            const std::string why = going->question()->trouble;

            going->answer(Answer::abort);
            QUIETED(desk.loop);
            scene.wait(0ms);

            SAME(going->stage(), Stage::failed);
            OUGHT(folder->interrupted() != nullptr && folder->interrupted()->trouble == why);
            OUGHT(scene.where(twa::said::tidy::finish("1")).has_value());

            continue;
        }

        SAME(going->question()->concern, Question::Concern::clash);
        SAME(going->question()->target.value_or(tal::fs::Entry{}).where.text(), std::string{"/Filmy/Heat (1995)/Heat (1995).mkv"});

        const std::array<Answer, 4> answers{Answer::replace, Answer::both, Answer::skip, Answer::abort};

        going->answer(answers[static_cast<std::size_t>(way)]);
        QUIETED(desk.loop);
        scene.wait(0ms);

        if (way == 3) {
            const std::optional<TidyLog> kept = tal::wait(desk.loop, twa::pending_tidy(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}));

            SAME(going->stage(), Stage::cancelled);
            OUGHT(folder->interrupted() != nullptr && on_disk(desk, "/Filmy/Heat [1080p].mkv"));
            OUGHT(kept.has_value() && kept->steps.front().noted && !kept->steps.back().noted);
            OUGHT(scene.where(twa::said::tidy::finish("1")).has_value());
            SAME(shown.screen->journal().records().size(), records + 1);

            continue;
        }

        SAME(going->stage(), Stage::done);
        OUGHT(folder->interrupted() == nullptr && !tal::wait(desk.loop, twa::pending_tidy(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"})).has_value());
        SAME(shown.screen->journal().records().size(), records + 1);
        SAME(shown.screen->journal().records().back().steps.front().trace.to.text(), std::string{"/Filmy/Diuna (2021)"});

        for (const twa::Journal::Step& one : shown.screen->journal().records().back().steps)
            OUGHT(one.trace.deed != Operation::Deed::made || (one.trace.to.text() != "/Filmy/Heat (1995)" && !one.trace.to.same(twa::library_trash(Path{"/Filmy"}))));

        if (way == 0) {
            const std::vector<tal::fs::Entry> aside = tal::wait(desk.loop, desk.memory->list(twa::library_trash(Path{"/Filmy"})));

            SAME(tal::text::of(tal::wait(desk.loop, desk.memory->read(Path{"/Filmy/Heat (1995)/Heat (1995).mkv"}))), std::string{"h"});
            OUGHT(aside.size() == 1 && std::string{aside.front().where.name()}.ends_with("-was-Heat (1995).mkv"));
        } else if (way == 1) {
            OUGHT(on_disk(desk, "/Filmy/Heat (1995)/Heat (1995) (2).mkv") && !on_disk(desk, "/Filmy/Heat [1080p].mkv"));
            SAME(tal::text::of(tal::wait(desk.loop, desk.memory->read(Path{"/Filmy/Heat (1995)/Heat (1995).mkv"}))), std::string{"taken"});
        } else {
            OUGHT(on_disk(desk, "/Filmy/Heat [1080p].mkv"));
            SAME(going->skipped().size(), std::size_t{1});
        }
    }
}

// W8a. A log finished by the queue as it stands. A folder coming in whose target is taken: both
// gives it a free name and the step inside it follows; skip leaves it and the step inside it, the
// operation ending without asking more. A copy cut short is made anew without asking. The
// finishing waits for the volume another operation holds. Skipped and noted, a step says so in the
// log written and read back.
TRIAL("Tidying: a log finished by the queue, its steps following, skipped and made anew") {
    using twa::Answer;
    using twa::Operation;
    using twa::Stage;

    const auto log_of = [](std::vector<TidyStep> steps) {
        auto made = std::make_shared<TidyLog>();

        made->shelving = true;
        made->steps = std::move(steps);

        return made;
    };

    for (int way = 0; way < 2; ++way) {
        Desk desk;
        const tal::Port<tal::fs::Files> files{desk.memory};

        desk.folder("/In/X");
        desk.folder("/Lib/X");
        desk.file("/In/X/old.mkv", "x");
        desk.file("/Lib/X/keep.txt", "k");

        twa::Operations queue;
        const std::shared_ptr<Operation> going = queue.finish(Operation::Kind::finish, files, Path{"/Lib"},
                                                              log_of({TidyStep{TidyStep::Deed::move, Path{"/In/X"}, Path{"/Lib/X"}}, TidyStep{TidyStep::Deed::move, Path{"/Lib/X/old.mkv"}, Path{"/Lib/X/new.mkv"}}}));

        UNTIL(desk.loop, going->stage() == Stage::asking);
        going->answer(way == 0 ? Answer::both : Answer::skip);
        QUIETED(desk.loop);

        SAME(going->stage(), Stage::done);
        OUGHT(on_disk(desk, "/Lib/X/keep.txt"));

        if (way == 0) OUGHT(on_disk(desk, "/Lib/X (2)/new.mkv") && !on_disk(desk, "/In/X"));
        else OUGHT(on_disk(desk, "/In/X/old.mkv") && !on_disk(desk, "/Lib/X (2)") && going->skipped().size() == 1);
    }

    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};

    desk.folder("/In");
    desk.folder("/Lib");
    desk.file("/In/a.mkv", "full");
    desk.file("/Lib/a.mkv", "par");
    desk.file("/In/b.mkv", "b");
    desk.file("/Lib/b.mkv", "there");

    twa::Operations queue;
    const std::shared_ptr<Operation> holding = queue.add(Operation::Kind::copy, files, {tal::wait(desk.loop, files->look(Path{"/In/b.mkv"}))}, Path{"/Lib"});

    UNTIL(desk.loop, holding->stage() == Stage::asking);

    TidyStep cut{TidyStep::Deed::copy, Path{"/In/a.mkv"}, Path{"/Lib/a.mkv"}};

    cut.doing = true;

    const std::shared_ptr<Operation> going = queue.finish(Operation::Kind::finish, files, Path{"/Lib"}, log_of({cut}));

    QUIETED(desk.loop);

    SAME(going->stage(), Stage::waiting);

    holding->answer(Answer::skip);
    QUIETED(desk.loop);

    SAME(going->stage(), Stage::done);
    SAME(tal::text::of(tal::wait(desk.loop, files->read(Path{"/Lib/a.mkv"}))), std::string{"full"});

    TidyLog flagged;
    TidyStep skipped{TidyStep::Deed::move, Path{"/a"}, Path{"/b"}};
    TidyStep noted{TidyStep::Deed::make, {}, Path{"/c"}};

    skipped.skipped = true;
    noted.noted = true;
    flagged.steps = {skipped, noted};

    OUGHT(TidyLog::read(flagged.saved()) == std::optional<TidyLog>{flagged});
}

// W8a. A folder card whose library's tidying stopped reads its folder again once the queue took it
// back, as on a disk it does not watch, and shows what came back.
TRIAL("Tidying: a card reads its folder again after a tidying taken back by the queue") {
    Desk desk;
    Scene scene{{.screen = {140, 34}}};

    shelved(desk);
    stopped(desk);
    desk.slow->unwatched = true;

    tal::Document document{scene.time()};
    tal::Layers* layers = &document.children().add<tal::Layers>();
    auto screen = std::make_shared<twa::Screen>(tal::Port<tal::fs::Files>{desk.slow}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                                tal::Port<tal::Desktop>{desk.desktop}, Path{"/Filmy"}, std::nullopt, twa::trial::settings_of(desk));

    (void)layers->open(screen);
    scene.show(document);
    screen->begun();
    QUIETED(desk.loop);
    scene.wait(0ms);

    auto* card = dynamic_cast<twa::FolderCard*>(screen->workspace().active()->card());
    const auto named = [&card](const std::string& name) {
        const std::vector<std::string> names = card->names();

        return std::find(names.begin(), names.end(), name) != names.end();
    };

    OUGHT(card != nullptr && card->interrupted() != nullptr);

    if (card == nullptr) return;

    OUGHT(named("Diuna (2021)") && !named("Diuna.2021.2160p.WEB-DL.mkv"));

    card->take_back();
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(card->interrupted() == nullptr);
    OUGHT(named("Diuna.2021.2160p.WEB-DL.mkv") && !named("Diuna (2021)"));
}

// What speaks for a candidate in words: the name, the year against the source's with the slips of
// people, the length of the file against the runtime; the candidates offered the most certain
// first.
TRIAL("Tidying: the evidence in words, the candidates in order") {
    twa::Candidate heat;

    heat.title = "Heat";
    heat.years = {1995};
    heat.runtime = 170min;

    const twa::Clues clues{"Heat", 1996, false, std::chrono::seconds{163 * 60}};

    SAME(twa::evidence_said(clues, heat, twa::weighed(clues, heat, 2026)),
         twa::said::tidy::name_same() + " · " + twa::said::tidy::year_abroad("1996", "1995") + " · " + twa::said::tidy::length_pal("2:43", "170"));
    SAME(twa::evidence_said(twa::Clues{"Heat"}, heat, twa::weighed(twa::Clues{"Heat"}, heat, 2026)), twa::said::tidy::name_same());
    SAME(twa::evidence_said(twa::Clues{"Heat", 2012}, heat, twa::weighed(twa::Clues{"Heat", 2012}, heat, 2026)), twa::said::tidy::name_same() + " · " + twa::said::tidy::year_other("2012", "1995"));

    twa::Consulted said;

    said.candidates = {heat, heat, heat};
    said.judged.certainties = {0.1, 0.6, 0.3};

    SAME(twa::ranked(said), (std::vector<std::size_t>{1, 2, 0}));
}

// The candidates the sources gave for a film without a year, each with what speaks for it, the
// most certain first, the thumbnail of the one under the cursor beside them, fetched there only and
// once: a digit picks one, which names the film and chooses it. Asked again, what is not certain
// is asked anew and named by the sources once they are certain.
TRIAL("Tidying: the candidates of the sources picked by a digit, asked again") {
    Desk desk;
    Scene scene{{.screen = {140, 40}}};

    shelved(desk);
    desk.secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";
    desk.web->script = {
        {"query=Heat", 200,
         R"({"results": [{"id": 949, "title": "Heat", "release_date": "1995-12-15", "poster_path": "/heat.jpg"}, {"id": 10652, "title": "Heat", "release_date": "1986-03-14", "poster_path": "/heat86.jpg"}]})"},
        {"/movie/949?", 200, R"({"runtime": 170})"},
        {"/movie/10652?", 200, R"({"runtime": 101})"},
        {"/t/p/w92/", 200, std::string{twa::pictures::tmdb}}};
    const auto thumbnails = [&desk] {
        return std::count_if(desk.web->asked.begin(), desk.web->asked.end(), [](const tal::net::Request& one) { return one.url.text().find("/t/p/w92/") != std::string::npos; });
    };

    Shown shown{desk, scene};

    QUIETED(desk.loop);
    scene.press(*tal::Key::from_string("Alt+U"));
    QUIETED(desk.loop);
    scene.wait(0ms);

    auto* card = dynamic_cast<TidyCard*>(shown.screen->workspace().active()->card());

    OUGHT(card != nullptr);
    OUGHT(card->askable());
    OUGHT(scene.where(twa::said::tidy::close("2")).has_value());
    OUGHT(scene.where(twa::said::tidy::candidate("1", "Heat (1995)", "TMDB 949", "42%")).has_value());
    OUGHT(scene.where(twa::said::tidy::candidate("2", "Heat (1986)", "TMDB 10652", "42%")).has_value());
    OUGHT(scene.where(twa::said::tidy::ask_again()).has_value());

    auto& view = dynamic_cast<twa::TidyView&>(*shown.screen->workspace().active()->view());
    const auto line_of = [&view, card](const std::string& name) {
        std::size_t row = 0;

        while (row < view.lines().size() && !(view.lines()[row] && card->items()[*view.lines()[row]].name == name)) ++row;

        return row;
    };

    SAME(thumbnails(), std::ptrdiff_t{0});

    view.table().current = line_of("Heat [1080p].mkv");
    QUIETED(desk.loop);

    SAME(thumbnails(), std::ptrdiff_t{1});

    for (std::size_t row = line_of("Heat [1080p].mkv"); row < view.lines().size() && view.lines()[row] == view.lines()[line_of("Heat [1080p].mkv")]; ++row) {
        view.table().current = row;
        QUIETED(desk.loop);
    }

    view.table().current = line_of("Heat [1080p].mkv");
    QUIETED(desk.loop);

    SAME(thumbnails(), std::ptrdiff_t{2});

    scene.press(tal::Key{U'7'});
    scene.wait(0ms);

    SAME(card->chosen(), std::size_t{2});

    scene.press(tal::Key{U'2'});
    scene.wait(0ms);

    SAME(card->chosen(), std::size_t{3});

    for (const TidyCard::Item& one : card->items())
        if (one.name == "Heat [1080p].mkv") {
            SAME(one.known.standing, Standing::moving);
            SAME(one.known.target, std::string{"Heat (1986)/Heat (1986).mkv"});
            SAME(one.known.length, std::string{"1:41"});
        }

    OUGHT(scene.where(twa::said::tidy::picked("TMDB 10652", twa::said::tidy::name_same())).has_value());
    OUGHT(scene.where(twa::said::tidy::from_name()).has_value());

    desk.web->script.push_back({"query=Diuna", 200, R"({"results": [{"id": 438631, "title": "Diuna", "release_date": "2021-09-15"}]})"});
    desk.web->script.push_back({"/movie/438631?", 200, R"({"runtime": 155})"});
    scene.click(*scene.where(twa::said::tidy::ask_again()));
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(!card->asking());
    OUGHT(scene.where(twa::said::tidy::certain("TMDB 438631", twa::said::tidy::name_same() + " · " + twa::said::tidy::year_same("2021"))).has_value());

    for (const TidyCard::Item& one : card->items())
        if (one.name == "Heat [1080p].mkv") SAME(one.known.target, std::string{"Heat (1986)/Heat (1986).mkv"});
}
