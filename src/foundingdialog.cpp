#include "twa/foundingdialog.hpp"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/row.hpp"
#include "talcite/select.hpp"
#include "talcite/span.hpp"
#include "talcite/tick.hpp"
#include "twa/lang.hpp"
#include "twa/sizes.hpp"
#include "dialogs.hpp"
#include "shelfwords.hpp"

// The New library window: the one moment a folder becomes a library. It asks what someone who does
// it for the first time can answer: what the folder holds ("What is here") and which program plays
// it ("Played by", with "No server" for the neutral layout), rather than about realms and layouts.
// Next to each choice stands where it came from ("guessed from content", "found in 12 NFO files",
// "chosen by you"), and under them what the choices mean: a sentence about the realm and one about
// the program, and the names twa will give, made by the same functions that name the files
// (`shelf::placed`, `shelf::named`), so the example cannot drift from what tidying up does. The
// NFO tick follows the program until the person touches it: Plex does not read NFO files.
//
// The rest a library has (the tidying mode, the trash period, the period of checking the sources
// again) comes from the options as they are now and is copied into the library (`start`): a later
// change in the options does not change a library that already exists. One sentence says so and
// where to change them; the window shows no fields for them, so as not to burden a first library.
//
// The window reads no disk: the inspection, the state of `.twa` and what it keeps come ready. On a
// forgotten library it is the Restore library window, with the old choices and a word on what comes
// back; on a description that cannot be read it says the history stays. Create (or Restore) gives
// `value()`, Cancel and Esc nothing, and the screen writes. F1 opens the help at the libraries
// chapter.
namespace twa::ui {

namespace {

namespace stdfs = std::filesystem;

// The inside width of the window: the wrapped sentences fill it, and the rows of choices fit in it.
constexpr int inside = 62;

// An identity of the given kind and title, with its years and author.
shelf::Identity built(shelf::Kind kind, std::string title, shelf::Years years = {}, std::string by = {}) {
    shelf::Identity one;

    one.kind = kind;
    one.title = std::move(title);
    one.by = std::move(by);
    one.years = years;

    return one;
}

// An identity with a number, lying within `above`: an episode in a season, a track on an album.
shelf::Identity within(shelf::Kind kind, std::string title, int number, shelf::Identity above) {
    shelf::Identity one = built(kind, std::move(title));

    one.number = number;
    one.parent = std::make_shared<const shelf::Identity>(std::move(above));

    return one;
}

// The model items of a realm with the extension of their files: a film and an episode, a track, a
// book. Real titles, because a person recognizes the shape of a name more easily on a known work.
std::vector<std::pair<shelf::Identity, const char*>> models(shelf::Realm realm) {
    switch (realm) {
        case shelf::Realm::film: {
            const shelf::Identity series = built(shelf::Kind::series, "Breaking Bad", {2008, 2013});
            const shelf::Identity season = within(shelf::Kind::season, {}, 1, series);

            return {{built(shelf::Kind::movie, "Heat", {1995, std::nullopt}), ".mkv"},
                    {within(shelf::Kind::episode, "Pilot", 1, season), ".mkv"}};
        }
        case shelf::Realm::music:
            return {{within(shelf::Kind::track, "Speak to Me", 1,
                            built(shelf::Kind::album, "The Dark Side of the Moon", {1973, std::nullopt}, "Pink Floyd")),
                     ".flac"}};
        case shelf::Realm::book: return {{built(shelf::Kind::book, "Solaris", {1961, std::nullopt}, "Stanisław Lem"), ".epub"}};
    }

    return {};
}

// The example lines: each model item's path from the root, on one line when it fits, otherwise the
// folder on one line and the file under it, indented.
std::vector<std::string> examples(const shelf::Library& on) {
    std::vector<std::string> made;

    for (const auto& [one, extension] : models(on.realm)) {
        const std::string folder = talcite::fs::to_string(shelf::placed(one, on));
        const std::string file = shelf::named(one, on, extension);
        const std::string whole = talcite::fs::to_string(shelf::placed(one, on) / talcite::fs::from_string(file));

        if (talcite::measured(whole).wide + 4 <= inside) {
            made.push_back("  " + whole);

            continue;
        }

        made.push_back("  " + folder + talcite::fs::to_string(stdfs::path{"/"}.make_preferred()));
        made.push_back("    " + file);
    }

    return made;
}

// A wrapped sentence in the hint role.
std::shared_ptr<talcite::ui::Span> hinted(std::string text) {
    const auto made = std::make_shared<talcite::ui::Span>(std::move(text));

    made->wrapped(true);
    made->role("twa.hint");

    return made;
}

}

struct FoundingDialog::Held {
    shelf::Library start;
    bool restoring = false;
    bool changed = false;
    bool touched = false;

    std::vector<shelf::Realm> realms;
    std::vector<shelf::Layout> layouts;

    std::shared_ptr<talcite::ui::Select> realm;
    std::shared_ptr<talcite::ui::Select> layout;
    std::shared_ptr<talcite::ui::Span> realm_source;
    std::shared_ptr<talcite::ui::Span> layout_source;
    std::shared_ptr<talcite::ui::Span> about;
    std::shared_ptr<talcite::ui::Column> names;
    std::shared_ptr<talcite::ui::Tick> described;

    // The library the fields describe now.
    [[nodiscard]] shelf::Library library() const {
        shelf::Library made = start;

        made.realm = realms[std::min(realm->which().value_or(0), realms.size() - 1)];
        made.layout = layouts[std::min(layout->which().value_or(0), layouts.size() - 1)];
        made.described = described->ticked();

        return made;
    }

    // What the choices mean, said again after every change: the sentences about the realm and the
    // program, and the example names.
    void explained() {
        const Lang& said = Lang::instance();
        const shelf::Library now = library();

        about->text(said.get("library", "about", std::string{shelf::name_of(now.realm)}) + " " +
                    said.get("library", "served", std::string{shelf::convention(now.layout).name}));

        names->children().clear();

        for (std::string& line : examples(now)) names->children().add(std::make_shared<talcite::ui::Span>(std::move(line)));
    }
};

// Builds the window for the folder of `start`, from the inspection `guess`, the state of its `.twa`
// (`den`) and what `.twa` keeps (`hoard`). `start` is the library as the options would found it:
// its root, tidying mode, trash period and period of checking the sources again; on a forgotten
// library its old description wins, with what that lacks taken from `start`.
FoundingDialog::FoundingDialog(shelf::Inspection guess, shelf::Den den, shelf::Hoard hoard, shelf::Library start)
    : Hooked<talcite::ui::Form>(std::string{}), kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.restoring = den.state == shelf::Den::State::forgotten && den.library.has_value();

    if (kept.restoring) {
        const shelf::Library& was = *den.library;

        kept.start = was;
        kept.start.root = start.root;

        if (!kept.start.tidy) kept.start.tidy = start.tidy;
        if (!kept.start.trash_days) kept.start.trash_days = start.trash_days;
        if (!kept.start.recheck_days) kept.start.recheck_days = start.recheck_days;
    } else {
        kept.start = std::move(start);
    }

    for (const shelf::Realm one : shelf::realms()) kept.realms.push_back(one);
    for (const shelf::Convention& one : shelf::conventions()) kept.layouts.push_back(one.layout);

    const shelf::Realm realm = kept.restoring ? kept.start.realm : guess.realm.value_or(shelf::Realm::film);
    const shelf::Layout layout = kept.restoring ? kept.start.layout : guess.layout.value_or(shelf::Layout::neutral);

    std::vector<std::string> realm_names;

    for (const shelf::Realm one : kept.realms) realm_names.push_back(said.get("realm", std::string{shelf::name_of(one)}));

    const auto at = [](const auto& among, const auto& one) {
        return static_cast<std::size_t>(std::find(among.begin(), among.end(), one) - among.begin());
    };

    kept.realm = std::make_shared<talcite::ui::Select>(std::move(realm_names), at(kept.realms, realm));
    kept.layout = std::make_shared<talcite::ui::Select>(layout_names(said), at(kept.layouts, layout));

    kept.realm_source = std::make_shared<talcite::ui::Span>(
        kept.restoring ? said.get("library", "restored") : guess.realm ? said.get("library", "guessed") : std::string{" "});
    kept.layout_source = std::make_shared<talcite::ui::Span>(
        kept.restoring ? said.get("library", "restored")
        : guess.layout ? filled(said.counted(guess.described, "library", "found"), {std::to_string(guess.described)})
                       : said.get("library", "none"));

    kept.realm_source->role("twa.hint");
    kept.layout_source->role("twa.hint");

    // NFO files follow the program until the person decides: Plex does not read them.
    kept.described = std::make_shared<talcite::ui::Tick>(said.get("library", "described"),
                                                         kept.restoring ? kept.start.described : layout != shelf::Layout::plex);

    const auto whole = std::make_shared<talcite::ui::Column>();

    whole->children().add(std::make_shared<talcite::ui::Span>(talcite::fs::to_string(kept.start.root)));
    whole->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));

    if (kept.restoring)
        whole->children().add(hinted(filled(said.get("library", "forgotten"),
                                            {std::to_string(hoard.entries), std::to_string(hoard.trashed), sized(hoard.trash_bytes)})));

    if (den.state == shelf::Den::State::unreadable) whole->children().add(hinted(said.get("library", "unreadable")));

    if (guess.below) whole->children().add(hinted(filled(said.get("library", "below"), {talcite::fs::to_string(guess.below->filename())})));

    if (whole->children().many() > 2) whole->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));

    const auto rows = std::make_shared<talcite::ui::Row>(2);
    const auto labels = std::make_shared<talcite::ui::Column>();
    const auto picks = std::make_shared<talcite::ui::Column>();
    const auto sources = std::make_shared<talcite::ui::Column>();

    labels->children().add(std::make_shared<talcite::ui::Span>(said.get("library", "realm")));
    labels->children().add(std::make_shared<talcite::ui::Span>(said.get("library", "layout")));
    picks->children().add(kept.realm);
    picks->children().add(kept.layout);
    sources->children().add(kept.realm_source);
    sources->children().add(kept.layout_source);

    rows->children().add(labels);
    rows->children().add(picks);
    rows->children().add(sources);

    whole->children().add(rows);
    whole->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));

    kept.about = std::make_shared<talcite::ui::Span>(std::string{" "});
    kept.about->wrapped(true);
    whole->children().add(kept.about);
    whole->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));

    const auto named = std::make_shared<talcite::ui::Span>(said.get("library", "names"));

    named->role("twa.hint");
    whole->children().add(named);

    kept.names = std::make_shared<talcite::ui::Column>();
    whole->children().add(kept.names);
    whole->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));
    whole->children().add(kept.described);
    whole->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));

    whole->children().add(hinted(filled(said.get("library", kept.restoring ? "returns" : "starts"),
                                        {tidy_name(said, kept.start.tidy.value_or(shelf::Tidy::plan)),
                                         trash_phrase(said, kept.start.trash_days.value_or(0))})));

    if (!kept.restoring) whole->children().add(hinted(said.get("library", "den")));

    // The width is fixed, so the wrapped sentences fill it rather than the screen; the height is
    // what the content wants at that width.
    const auto box = std::make_shared<talcite::ui::Box>([whole](talcite::ui::Size room) {
        const int wide = std::min(inside, room.wide);

        return talcite::ui::Size{wide, std::min(room.high, whole->wants({wide, room.high}).high)};
    });

    box->children().add(whole);
    body()->children().add(box);

    kept.explained();

    title(said.get("library", kept.restoring ? "restore_title" : "new_title"));

    const auto ok = buttoned_as(*this, "library", kept.restoring ? "restore" : "create");
    const auto cancel = buttoned_as(*this, "dialog", "cancel");

    ok->primary(true);

    keep(escapable(*this));
    keep(helpful(*this, "libraries"));

    // A change of the realm or the program says what it means at once, and the source of the choice
    // becomes the person.
    for (const auto& one : {std::pair{kept.realm, kept.realm_source}, std::pair{kept.layout, kept.layout_source}}) {
        const std::shared_ptr<talcite::ui::Span> source = one.second;
        const bool layouted = one.first == kept.layout;

        keep(one.first->on<talcite::ui::PickEvent>([this, source, layouted](talcite::ui::PickEvent&) {
            Held& held = *kept_;

            source->text(Lang::instance().get("library", "chosen"));

            if (layouted && !held.touched) held.described->ticked(held.library().layout != shelf::Layout::plex);

            held.explained();

            return false;
        }));
    }

    keep(kept.described->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        kept_->touched = true;

        return false;
    }));

    keep(ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        kept_->changed = true;
        close();

        return true;
    }));

    keep(cancel->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        close();

        return true;
    }));
}

FoundingDialog::~FoundingDialog() = default;

// The library as the fields describe it, with the tidying mode, the trash period and the period of
// checking the sources again it starts with.
shelf::Library FoundingDialog::value() const { return kept_->library(); }

// Closed with Create or Restore; only then does the screen have something to write.
bool FoundingDialog::changed() const { return kept_->changed; }

}
