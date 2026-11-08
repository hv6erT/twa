#include "twa/panels.hpp"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/message.hpp"
#include "talcite/seam.hpp"
#include "talcite/select.hpp"
#include "talcite/tick.hpp"
#include "twa/codecs.hpp"
#include "twa/foundingdialog.hpp"
#include "twa/history.hpp"
#include "twa/librarydialog.hpp"
#include "twa/plan.hpp"
#include "twa/reviewdialog.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"

#include "xml.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// Certain items alone: with `shelf.tidy` set to certain, tidying up carries out the certain items
// (approved, with something to do) without the plan window, and the rest waits for "Show" in the
// message. The first time on a library there is a question; a lasting consent lives in library.json
// and the library window takes it back. The library's exception wins over the general setting. The
// source is a fake that counts questions: the run without the window must not ask it.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

// The XML seam over pugixml, as the program uses it.
twa::codecs::Xml xml() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

// Creates a small file at a relative path under `root`, with its folders.
void put(const stdfs::path& root, const std::string& relative, const std::string& content = "wideo") {
    const stdfs::path where = root / talcite::fs::from_string(relative);

    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << content;
}

// A loose film beside its NFO with a database id, which approves it (`approved`): with something to
// do, it is certain. Its poster beside it goes along, so that in its place it lacks nothing to fill
// in.
void approved_film(const stdfs::path& root, const std::string& stem, const std::string& title, const std::string& id) {
    put(root, stem + ".mkv");
    put(root, stem + "-poster.jpg");
    put(root, stem + ".nfo", "<movie><title>" + title + "</title><uniqueid type=\"tmdb\">" + id + "</uniqueid></movie>");
}

// The whole content of a file.
std::string inside(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    return std::string{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

// A TMDB film candidate with a title, a year and an id.
Candidate movie(std::string title, int year, std::string id) {
    Candidate made;

    made.source = "tmdb";
    made.id = std::move(id);
    made.card.identity.title = std::move(title);
    made.card.identity.years.from = year;

    return made;
}

// A fake under the TMDB name: it answers from a table by the recognized title and counts the
// questions.
class Counted : public Source {
public:
    // Answers each title with the candidates listed for it.
    explicit Counted(std::map<std::string, std::vector<Candidate>> answers) : answers_(std::move(answers)) {}

    // The display name of the source.
    [[nodiscard]] std::string_view name() const override { return "TMDB"; }

    // The source id, as in candidate keys.
    [[nodiscard]] std::string_view id() const override { return "tmdb"; }

    // Only films.
    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::movie; }

    // Counts the question and answers with the candidates for the title, or none.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity wanted, Tongue) override {
        calls.fetch_add(1);

        const auto found = answers_.find(wanted.title);
        const std::vector<Candidate> given = found == answers_.end() ? std::vector<Candidate>{} : found->second;

        return talcite::ready(std::vector<Candidate>(given));
    }

    // The candidate's own card, without asking anything.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue) override {
        return talcite::run(talcite::io(), [one]() -> Candidate { return one; });
    }

    // An empty poster.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::ready(talcite::Bytes{});
    }

    std::atomic<int> calls{0};

private:
    std::map<std::string, std::vector<Candidate>> answers_;
};

// A source that knows two films titled Solaris, so that solaris.mkv needs a decision.
std::shared_ptr<Counted> solaris() {
    return std::make_shared<Counted>(std::map<std::string, std::vector<Candidate>>{
        {"solaris", {movie("Solaris", 1972, "593"), movie("Solaris", 2002, "2103")}}});
}

// The fake as the only source.
std::vector<talcite::Seam<Source>> sourced(const std::shared_ptr<Counted>& one) { return {talcite::Seam<Source>{one}}; }

// A library that writes no NFO files: two loose items approved by their NFO, so certain, and one to
// confirm.
stdfs::path shelved(std::string_view name, std::optional<Tidy> tidy = std::nullopt, bool trusted = false) {
    const stdfs::path root = nooked(name);

    approved_film(root, "Alien (1979)", "Alien", "348");
    approved_film(root, "Heat (1995)", "Heat", "949");
    put(root, "solaris.mkv");

    founded(Library{root, Layout::jellyfin, Realm::film, false, tidy, trusted}, twa::codecs::json()).get();

    return root;
}

// Waits until the panel stands in `until` and has read its entries (in a library also its shelf
// items).
bool turned(talcite::Loop& loop, const twa::ui::Panel& one, const stdfs::path& until) {
    return awaited(loop, [&one, &until] { return one.where() == until && !one.entries().empty() && !one.shelving(); });
}

// The button with this text in the tree under `under`, or null.
talcite::ui::Button* button(talcite::ui::Node& under, const std::string& text) {
    if (auto* mine = dynamic_cast<talcite::ui::Button*>(&under); mine != nullptr && mine->text() == text) return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Button* found = button(*under.children()[at], text); found != nullptr) return found;

    return nullptr;
}

// Presses the button with this text; a missing button fails the trial instead of crashing. The
// window is held for the duration of the press, as the key path holds it: closing it would remove
// the button from under its own event.
bool clicked(talcite::ui::Node& window, const std::string& text) {
    talcite::ui::Button* one = button(window, text);

    if (one == nullptr) return false;

    const std::shared_ptr<talcite::ui::Node> kept = window.shared_from_this();

    one->pick();

    return true;
}

// The node of type T in the window's tree after skipping `skip` earlier ones, in traversal order.
template <typename T>
T* nested(talcite::ui::Node& under, std::size_t& skip) {
    if (auto* mine = dynamic_cast<T*>(&under); mine != nullptr && skip-- == 0) return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (T* one = nested<T>(*under.children()[at], skip); one != nullptr) return one;

    return nullptr;
}

// The node of type T in the window's tree, the n-th in traversal order, counted from zero.
template <typename T>
T* nth(talcite::ui::Node& under, std::size_t which) {
    return nested<T>(under, which);
}

constexpr const char* question = "Carry them out without showing the plan?";

// What tidying up showed: the question, the plan window or the message with the result.
enum class Outcome { asked, planned, done, none };

// Presses Alt+T in the root and waits until the question, the plan window or the message about the
// result appears.
Outcome tidied(talcite::Loop& loop, twa::ui::Panels& one) {
    (void)one.render({{0, 0}, {140, 30}});

    if (!pressed(one, U't', talcite::ui::Mods{.alt = true})) return Outcome::none;

    Outcome made = Outcome::none;

    (void)awaited(loop, [&one, &made] {
        const talcite::Snapshot seen = one.render({{0, 0}, {140, 30}});

        if (anywhere(seen, question)) made = Outcome::asked;
        else if (dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()) != nullptr) made = Outcome::planned;
        else if (anywhere(seen, "Tidied up")) made = Outcome::done;

        return made != Outcome::none;
    });

    return made;
}

// Waits until the text appears anywhere on the screen.
bool told(talcite::Loop& loop, twa::ui::Panels& one, const std::string& said) {
    return awaited(loop, [&one, &said] { return anywhere(one.render({{0, 0}, {140, 30}}), said); });
}

// The library's description file as text.
std::string described(const stdfs::path& root) { return inside(root / ".twa" / "library.json"); }

}

// The library description carries the exception and the consent; a description without them
// behaves as in the settings and with the question, and a word outside the vocabulary means no
// exception.
TRIAL("Certain items alone: library.json carries tidy and trusted, an older description or an unknown word means no exception") {
    const stdfs::path root = nooked("twa-pewne-opis");
    const twa::codecs::Json json = twa::codecs::json();

    founded(Library{root, Layout::jellyfin, Realm::film, true, Tidy::certain, true}, json).get();

    std::optional<Library> read = found(root, json).get();

    OUGHT(read.has_value());
    OUGHT(read->tidy == std::optional{Tidy::certain});
    OUGHT(read->trusted);

    founded(Library{root, Layout::jellyfin, Realm::film, true, Tidy::plan, false}, json).get();

    read = found(root, json).get();

    OUGHT(read->tidy == std::optional{Tidy::plan});
    OUGHT(!read->trusted);

    founded(Library{root, Layout::jellyfin, Realm::film, true}, json).get();

    OUGHT(described(root).find("\"tidy\"") == std::string::npos);
    OUGHT(!found(root, json).get()->tidy.has_value());

    std::ofstream{root / ".twa" / "library.json", std::ios::binary | std::ios::trunc}
        << R"({"version": 1, "realm": "film", "layout": "jellyfin", "forgotten": false, "tidy": "always"})";

    read = found(root, json).get();

    OUGHT(read.has_value());
    OUGHT(!read->tidy.has_value());
    OUGHT(!read->trusted);

    SAME(name_of(Tidy::certain), std::string_view{"certain"});
    OUGHT(tidy("plan") == std::optional{Tidy::plan});
    OUGHT(!tidy("show").has_value());
}

// The first time on a library a question; Carry out moves the certain items without asking the
// sources, since they are approved, and the rest stays; Show gives it in the plan window, which asks
// about it.
TRIAL("Certain items alone: a question the first time, Carry out moves the certain ones, the rest stays, Show gives it") {
    talcite::Loop loop;

    twa::Settings settings;

    settings.set("panel", "guard", 0);

    settings.set("shelf", "tidy", std::string{"certain"});

    const stdfs::path root = shelved("twa-pewne-pytanie");
    const auto source = solaris();

    // An item already approved and in order, with its poster, waits for nothing: it counts neither
    // towards execution nor towards decisions.
    put(root, "Gattaca (1997)/Gattaca (1997).mkv");
    put(root, "Gattaca (1997)/poster.jpg");
    put(root, "Gattaca (1997)/Gattaca (1997).nfo", "<movie><title>Gattaca</title><uniqueid type=\"tmdb\">782</uniqueid></movie>");

    twa::ui::Panels one{settings, xml(), sourced(source)};

    one.visit(one.left(), root);

    OUGHT(turned(loop, *one.left(), root));
    OUGHT(tidied(loop, one) == Outcome::asked);
    OUGHT(anywhere(one.render({{0, 0}, {140, 30}}), "Certain items: 2. Carry them out without showing the plan?"));
    OUGHT(stdfs::exists(root / "Alien (1979).mkv"));

    OUGHT(clicked(*one.modals()->current(), "Carry out"));

    OUGHT(told(loop, one, "Tidied up 2 of 2 items."));
    OUGHT(told(loop, one, "Waiting for a decision: 1."));
    SAME(inside(root / "Alien (1979)" / "Alien (1979).mkv"), std::string{"wideo"});
    SAME(inside(root / "Heat (1995)" / "Heat (1995).mkv"), std::string{"wideo"});
    SAME(inside(root / "solaris.mkv"), std::string{"wideo"});
    SAME(source->calls.load(), 0);
    OUGHT(button(*one.modals()->current(), "Undo entry") != nullptr);
    OUGHT(described(root).find("\"trusted\": true") == std::string::npos);

    OUGHT(clicked(*one.modals()->current(), "Show"));

    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()) != nullptr; }));

    const talcite::Snapshot plan = one.render({{0, 0}, {140, 30}});

    OUGHT(anywhere(plan, "Carry out 0 · 1 waiting >"));
    OUGHT(!anywhere(plan, "To move ("));

    // The window asks the source about what waits, in the background, as any plan window does.
    OUGHT(awaited(loop, [&source] { return source->calls.load() == 1; }));

    one.modals()->close();

    // A new certain item: the question comes back, since there was no consent.
    approved_film(root, "Zodiac (2007)", "Zodiac", "1949");

    OUGHT(turned(loop, *one.left(), root));
    OUGHT(tidied(loop, one) == Outcome::asked);

    one.modals()->close();
    settled(loop);
}

// Tidying up in a folder of the library with consent: only the folder's certain items go, those
// beside it stay, and the message counts only what waits in the folder; Show gives the plan window
// of that folder.
TRIAL("Certain items alone: in a folder only its certain items go, and Show gives the folder's rest") {
    talcite::Loop loop;

    twa::Settings settings;

    settings.set("panel", "guard", 0);

    settings.set("shelf", "tidy", std::string{"certain"});

    const stdfs::path root = nooked("twa-pewne-katalog");
    const auto source = solaris();

    approved_film(root, "Alien (1979)", "Alien", "348");
    approved_film(root, "Kolekcja/Heat (1995)", "Heat", "949");
    put(root, "Kolekcja/solaris.mkv");
    put(root, "lalka.mkv");

    founded(Library{root, Layout::jellyfin, Realm::film, false, std::nullopt, true}, twa::codecs::json()).get();

    twa::ui::Panels one{settings, xml(), sourced(source)};

    one.visit(one.left(), root / "Kolekcja");

    OUGHT(turned(loop, *one.left(), root / "Kolekcja"));
    OUGHT(tidied(loop, one) == Outcome::done);
    OUGHT(told(loop, one, "Tidied up 1 of 1 item."));
    OUGHT(told(loop, one, "Waiting for a decision: 1."));
    SAME(inside(root / "Heat (1995)" / "Heat (1995).mkv"), std::string{"wideo"});
    SAME(inside(root / "Alien (1979).mkv"), std::string{"wideo"});

    OUGHT(clicked(*one.modals()->current(), "Show"));

    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()) != nullptr; }));

    const talcite::Snapshot plan = one.render({{0, 0}, {140, 30}});

    OUGHT(anywhere(plan, "Tidy up: twa-pewne-katalog" + std::string(1, static_cast<char>(stdfs::path::preferred_separator)) + "Kolekcja"));
    OUGHT(anywhere(plan, "solaris.mkv"));
    OUGHT(!anywhere(plan, "lalka.mkv"));
    OUGHT(anywhere(plan, "Carry out 0 · 1 waiting >"));

    one.modals()->close();
    settled(loop);
}

// Alt+T in a folder that is no library opens the New library window; Create founds the library with
// the tidying mode the options give new libraries, written into its description, and the tidying up
// goes on in that mode: the question, Carry out without the plan window, and Show gives the rest.
TRIAL("Certain items alone: a library founded by Alt+T takes the mode from the options and goes on in it") {
    talcite::Loop loop;

    twa::Settings settings;

    settings.set("panel", "guard", 0);

    settings.set("shelf", "tidy", std::string{"certain"});

    const stdfs::path root = nooked("twa-pewne-nowa");

    approved_film(root, "Alien (1979)", "Alien", "348");
    put(root, "solaris.mkv");

    const auto source = solaris();

    twa::ui::Panels one{settings, xml(), sourced(source)};

    one.visit(one.left(), root);

    OUGHT(awaited(loop, [&one, &root] { return one.left()->where() == root && !one.left()->entries().empty(); }));

    (void)one.render({{0, 0}, {140, 30}});

    OUGHT(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::FoundingDialog*>(one.modals()->current()) != nullptr; }));
    OUGHT(clicked(*one.modals()->current(), "Create"));
    OUGHT(told(loop, one, question));
    OUGHT(described(root).find("\"certain\"") != std::string::npos);

    OUGHT(clicked(*one.modals()->current(), "Carry out"));
    OUGHT(told(loop, one, "Tidied up 1 of 1 item."));
    OUGHT(clicked(*one.modals()->current(), "Show"));
    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()) != nullptr; }));

    one.modals()->close();
    settled(loop);
}

TRIAL("Certain items alone: Don't ask again saves the consent, then no question, also after a restart") {
    talcite::Loop loop;

    twa::Settings settings;

    settings.set("panel", "guard", 0);

    settings.set("shelf", "tidy", std::string{"certain"});

    const stdfs::path root = shelved("twa-pewne-zgoda");
    const auto source = solaris();

    {
        twa::ui::Panels one{settings, xml(), sourced(source)};

        one.visit(one.left(), root);

        OUGHT(turned(loop, *one.left(), root));
        OUGHT(tidied(loop, one) == Outcome::asked);

        // With keys, as a person would: D ticks the box, o carries out.
        OUGHT(pressed(one, U'D'));
        OUGHT(nth<talcite::ui::Tick>(*one.modals()->current(), 0)->ticked());
        OUGHT(pressed(one, U'o'));

        OUGHT(told(loop, one, "Tidied up 2 of 2 items."));
        OUGHT(awaited(loop, [&root] { return described(root).find("\"trusted\": true") != std::string::npos; }));
        OUGHT(stdfs::exists(root / "Alien (1979)" / "Alien (1979).mkv"));

        one.modals()->close();
        settled(loop);
    }

    approved_film(root, "Zodiac (2007)", "Zodiac", "1949");

    twa::ui::Panels again{settings, xml(), sourced(source)};

    again.visit(again.left(), root);

    OUGHT(turned(loop, *again.left(), root));
    OUGHT(tidied(loop, again) == Outcome::done);
    OUGHT(told(loop, again, "Tidied up 1 of 1 item."));
    OUGHT(stdfs::exists(root / "Zodiac (2007)" / "Zodiac (2007).mkv"));

    again.modals()->close();
    settled(loop);
}

TRIAL("Certain items alone: Show the plan in the question gives the plan window, Cancel nothing, without certain items the plan window at once") {
    talcite::Loop loop;

    twa::Settings settings;

    settings.set("panel", "guard", 0);

    settings.set("shelf", "tidy", std::string{"certain"});

    const stdfs::path root = shelved("twa-pewne-odmowa");
    const auto source = solaris();

    twa::ui::Panels one{settings, xml(), sourced(source)};

    one.visit(one.left(), root);

    OUGHT(turned(loop, *one.left(), root));
    OUGHT(tidied(loop, one) == Outcome::asked);

    OUGHT(clicked(*one.modals()->current(), "Show the plan"));

    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()) != nullptr; }));
    OUGHT(anywhere(one.render({{0, 0}, {140, 30}}), "To move (2) · ticked 2"));
    OUGHT(stdfs::exists(root / "Alien (1979).mkv"));

    one.modals()->close();

    OUGHT(tidied(loop, one) == Outcome::asked);

    OUGHT(clicked(*one.modals()->current(), "Cancel"));
    settled(loop);

    OUGHT(one.modals()->current() == nullptr);
    OUGHT(stdfs::exists(root / "Alien (1979).mkv"));
    OUGHT(stdfs::exists(root / "Heat (1995).mkv"));

    // Without certain items: the plan window at once.
    const stdfs::path lone = nooked("twa-pewne-bez-pewnych");

    put(lone, "solaris.mkv");

    founded(Library{lone, Layout::jellyfin, Realm::film, false}, twa::codecs::json()).get();

    one.visit(one.left(), lone);

    OUGHT(turned(loop, *one.left(), lone));
    OUGHT(tidied(loop, one) == Outcome::planned);

    one.modals()->close();
    settled(loop);
}

TRIAL("Certain items alone: the library's exception wins over the general setting both ways") {
    talcite::Loop loop;

    twa::Settings settings;

    const auto source = solaris();

    twa::ui::Panels one{settings, xml(), sourced(source)};

    // In general with the plan, the library certain items alone.
    const stdfs::path sure = shelved("twa-pewne-wyjatek-tak", Tidy::certain);

    one.visit(one.left(), sure);

    OUGHT(turned(loop, *one.left(), sure));
    OUGHT(tidied(loop, one) == Outcome::asked);

    one.modals()->close();
    settled(loop);

    // In general certain items alone, the library with the plan, although there is consent.
    settings.set("shelf", "tidy", std::string{"certain"});

    const stdfs::path planned_one = shelved("twa-pewne-wyjatek-nie", Tidy::plan, true);

    one.visit(one.left(), planned_one);

    OUGHT(turned(loop, *one.left(), planned_one));
    OUGHT(tidied(loop, one) == Outcome::planned);

    one.modals()->close();

    // Without an exception: the general setting.
    const stdfs::path plain = shelved("twa-pewne-wyjatek-brak", std::nullopt, true);

    one.visit(one.left(), plain);

    OUGHT(turned(loop, *one.left(), plain));
    OUGHT(tidied(loop, one) == Outcome::done);

    one.modals()->close();
    settled(loop);

    // A word outside the vocabulary, written into the file by hand, means the plan: nothing goes
    // without the window.
    settings.set("shelf", "tidy", std::string{"zawsze"});

    const stdfs::path odd = shelved("twa-pewne-wyjatek-krzywe", std::nullopt, true);

    one.visit(one.left(), odd);

    OUGHT(turned(loop, *one.left(), odd));
    OUGHT(tidied(loop, one) == Outcome::planned);

    one.modals()->close();
    settled(loop);
}

// The library window: the choice of tidying up and the "Ask before tidying up without the plan"
// box, the inverse of the consent. A description written before the mode was copied in at founding
// shows the mode new libraries start with, and the question.
TRIAL("Certain items alone: the library window shows and changes the exception and the consent") {
    const stdfs::path root = nooked("twa-pewne-okno");

    Library defaults{root};

    defaults.tidy = Tidy::plan;
    defaults.trash_days = 30;

    twa::ui::LibraryDialog older{Library{root, Layout::jellyfin, Realm::film, true}, Den{}, Hoard{}, defaults};

    OUGHT(older.value().tidy == std::optional{Tidy::plan});
    OUGHT(!older.value().trusted);
    OUGHT(nth<talcite::ui::Tick>(older, 1)->ticked());

    twa::ui::LibraryDialog known{Library{root, Layout::jellyfin, Realm::film, true, Tidy::certain, true}, Den{}, Hoard{}, defaults};

    OUGHT(known.value().tidy == std::optional{Tidy::certain});
    OUGHT(known.value().trusted);
    OUGHT(!nth<talcite::ui::Tick>(known, 1)->ticked());

    nth<talcite::ui::Tick>(known, 1)->ticked(true);
    nth<talcite::ui::Select>(known, 1)->value("Always with the plan");

    OUGHT(known.value().tidy == std::optional{Tidy::plan});
    OUGHT(!known.value().trusted);

    twa::ui::LibraryDialog asking_one{Library{root, Layout::jellyfin, Realm::film, true, Tidy::plan, false}, Den{}, Hoard{}, defaults};

    OUGHT(nth<talcite::ui::Tick>(asking_one, 1)->ticked());
    OUGHT(!asking_one.value().trusted);
}

// The certain items by themselves ask no source, so what could be filled in stays as it is; the
// message says how many such items there are, and Show gives them in the plan window, where they
// stand to fill in.
TRIAL("Certain items alone: what could be filled in is said in the message, and Show gives it") {
    talcite::Loop loop;

    twa::Settings settings;

    settings.set("panel", "guard", 0);
    settings.set("shelf", "tidy", std::string{"certain"});

    const stdfs::path root = shelved("twa-pewne-uzupelnij", std::nullopt, true);
    const auto source = solaris();

    put(root, "Gattaca (1997)/Gattaca (1997).mkv");
    put(root, "Gattaca (1997)/Gattaca (1997).nfo", "<movie><title>Gattaca</title><uniqueid type=\"tmdb\">782</uniqueid></movie>");

    twa::ui::Panels one{settings, xml(), sourced(source)};

    one.visit(one.left(), root);

    OUGHT(turned(loop, *one.left(), root));
    OUGHT(tidied(loop, one) == Outcome::done);
    OUGHT(told(loop, one, "To fill in: 1."));
    OUGHT(!stdfs::exists(root / "Gattaca (1997)" / "poster.jpg"));

    OUGHT(clicked(*one.modals()->current(), "Show"));
    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()) != nullptr; }));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {140, 30}}), "To fill in from the sources (1) · ticked 1"); }));

    one.modals()->close();
    settled(loop);
}

// The library window: how often tidying up asks the sources again about what is in order. A
// description written before the period was copied in at founding shows the one new libraries
// start with; the library's own period stands as it is, zero for only on request, and an emptied
// field keeps the period the window opened with. Only a change of it is something to write.
TRIAL("Library window: the period of checking the sources again") {
    const stdfs::path root = nooked("twa-okno-zrodla");

    Library defaults{root};

    defaults.tidy = Tidy::plan;
    defaults.trash_days = 30;
    defaults.recheck_days = 45;

    twa::ui::LibraryDialog older{Library{root, Layout::jellyfin, Realm::film, true}, Den{}, Hoard{}, defaults};

    SAME(nth<talcite::ui::Field>(older, 1)->text(), std::string{"45"});
    OUGHT(older.value().recheck_days == std::optional{45});

    Library own{root, Layout::jellyfin, Realm::film, true, Tidy::plan, false, 30};

    own.recheck_days = 0;

    twa::ui::LibraryDialog known{own, Den{}, Hoard{}, defaults};

    SAME(nth<talcite::ui::Field>(known, 1)->text(), std::string{"0"});

    nth<talcite::ui::Field>(known, 1)->text("");

    OUGHT(known.value().recheck_days == std::optional{0});

    nth<talcite::ui::Field>(known, 1)->text("999999");

    OUGHT(known.value().recheck_days == std::optional{max_recheck_days});

    nth<talcite::ui::Field>(known, 1)->text("7");

    OUGHT(known.value().recheck_days == std::optional{7});
    OUGHT(known.value().trash_days == std::optional{30});
}

// An execution without the plan cut short does not say how many wait: certain items that did not
// make it wait too, and the number would speak only of the rest. Cancel comes right after the
// start, while the run stands in the hint line; thirty more certain items keep it there long
// enough.
TRIAL("Certain items alone: Cancel leaves neither the sentence about the rest nor Show") {
    talcite::Loop loop;

    twa::Settings settings;

    settings.set("panel", "guard", 0);
    settings.set("shelf", "tidy", std::string{"certain"});

    const stdfs::path root = shelved("twa-pewne-przerwij", std::nullopt, true);
    const auto source = solaris();

    for (int at = 0; at < 30; ++at)
        approved_film(root, "film" + std::to_string(at), "Film " + std::to_string(at), std::to_string(5000 + at));

    twa::ui::Panels one{settings, xml(), sourced(source)};

    one.visit(one.left(), root);

    OUGHT(turned(loop, *one.left(), root));

    (void)one.render({{0, 0}, {140, 30}});

    OUGHT(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {140, 30}}), "Tidying up"); }));
    OUGHT(one.modals()->current() == nullptr);
    OUGHT(pressed(one, U'x', talcite::ui::Mods{.ctrl = true}));
    OUGHT(pressed(one, U'c'));
    OUGHT(told(loop, one, "Stopped after"));

    const talcite::Snapshot seen = one.render({{0, 0}, {140, 30}});

    OUGHT(!anywhere(seen, "Waiting for a decision"));
    OUGHT(button(*one.modals()->current(), "Show") == nullptr);

    one.modals()->close();
    settled(loop);
}
