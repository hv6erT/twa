#include "twa/carddialog.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "talcite/seam.hpp"
#include "talcite/snapshot.hpp"
#include "talcite/tls.hpp"
#include "twa/candidatesdialog.hpp"
#include "twa/card.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/panels.hpp"
#include "twa/settings.hpp"
#include "twa/plan.hpp"
#include "twa/shelf.hpp"
#include "twa/source.hpp"

#include "talcite/field.hpp"
#include "talcite/table.hpp"
#include "talcite/tick.hpp"
#include "twa/episodesdialog.hpp"
#include "image.hpp"
#include "tal/testing.hpp"
#include "stage.hpp"
#include "xml.hpp"

// The card's "Search the web": candidates for the title and year from the fields; a pick fills the
// fields with the source's description, and only "Write" puts it on disk. Run against a fake
// source.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

// A temporary directory for an item and its NFO file, fresh for every trial.
struct Tree {
    stdfs::path root;

    explicit Tree(const std::string& name) : root(nooked(name)) {}

    // The contents of a file, empty when it cannot be read.
    [[nodiscard]] std::string slurped(const stdfs::path& where) const {
        std::ifstream input{where, std::ios::binary};

        return std::string{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
    }
};

// The film item Heat (1995) in its own directory under the tree, with a rating and an old outline.
Item filmed(const Tree& tree) {
    Item made;

    made.card.identity.kind = Kind::movie;
    made.card.identity.title = "Heat";
    made.card.identity.years = {1995, std::nullopt};
    made.path = tree.root / "Heat (1995)";
    made.content = made.path / "Heat (1995).mkv";
    made.nfo = made.path / "movie.nfo";

    made.card.description.set(Trait::rated, Value{std::string{"R"}});
    made.card.description.set(Trait::outline, Value{std::string{"Stary zarys."}});

    std::error_code why;

    stdfs::create_directories(made.path, why);

    return made;
}

// A film library in the Jellyfin layout at the tree's root.
Library shelved(const Tree& tree) { return Library{tree.root, Layout::jellyfin, Realm::film}; }

// The full card of the candidate, as `detail` returns it: titles, year, outline, director, studios
// (one with a comma in its name), cast with a thumbnail, and identifiers.
Card detailed_card() {
    Card made;

    made.identity.kind = Kind::movie;
    made.identity.title = "Gorączka";
    made.identity.years = {1995, std::nullopt};
    made.description.set(Trait::original, Value{std::string{"Heat"}});
    made.description.set(Trait::outline, Value{std::string{"Nowy zarys."}});
    made.description.set(Trait::director, Value{std::vector<std::string>{"Michael Mann"}});
    made.description.set(Trait::studio, Value{std::vector<std::string>{"Warner Bros., Inc.", "Forward Pass"}});
    made.description.set(Trait::cast, Value{std::vector<Actor>{{"Al Pacino", "Vincent Hanna", "https://obraz/pacino.jpg"}}});
    made.description.set(Trait::ids, Value{std::map<std::string, std::string>{{"tmdb", "949"}, {"imdb", "tt0113277"}}});
    made.description.set(Trait::runtime, Value{std::chrono::minutes{170}});

    return made;
}

// The TMDB candidate for Heat, with its Polish title and the original one.
Candidate heat() {
    Candidate made;

    made.source = "tmdb";
    made.id = "949";
    made.card.identity.kind = Kind::movie;
    made.card.identity.title = "Gorączka";
    made.card.identity.years = {1995, std::nullopt};
    made.card.description.set(Trait::original, Value{std::string{"Heat"}});

    return made;
}

// A fake: one candidate for every question (or a trouble); the details are the full card, and on
// request they are held until released, or refused.
class Detailing : public Source {
public:
    explicit Detailing(std::optional<SourceTrouble::Why> trouble = std::nullopt) : trouble_(trouble) {}

    // The display name of the fake.
    [[nodiscard]] std::string_view name() const override { return "TMDB"; }

    // The id of the fake.
    [[nodiscard]] std::string_view id() const override { return "tmdb"; }

    // The fake suits every kind.
    [[nodiscard]] bool suits(Kind) const override { return true; }

    // Records the question and its language, then answers with the Heat candidate, or refuses with
    // the TLS trouble or the source trouble it was given.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity wanted, Tongue tongue) override {
        {
            const std::lock_guard<std::mutex> held{guard_};

            asked_.push_back(wanted);
            language_ = tongue.language;
        }

        return talcite::run(talcite::io(), [trouble = trouble_, posted = posted, refusing = refusing]() -> std::vector<Candidate> {
            if (refusing) {
                throw talcite::net::TlsTrouble{*refusing, "Handshake rejected.", "api.themoviedb.org"};
            }

            if (trouble) {
                throw SourceTrouble{*trouble, "The fake refuses."};
            }

            Candidate one = heat();

            one.poster = posted;

            return std::vector<Candidate>{one};
        });
    }

    // Counts the request and answers with `given` or the full card; refuses while `failing`, and
    // parks the answer while `holding`.
    [[nodiscard]] talcite::Promise<Card> detail_card(Candidate, Tongue) {
        details.fetch_add(1);

        if (failing.load())
            return talcite::failed<Card>(std::make_exception_ptr(SourceTrouble{SourceTrouble::Why::broken, "The fake is out of order."}));

        Card made = given ? *given : detailed_card();

        if (!holding.load()) return talcite::ready(std::move(made));

        auto [later, settle] = talcite::promised<Card>();

        const std::lock_guard<std::mutex> held{guard_};

        held_.push_back(Parked{std::move(made), std::move(settle)});

        return std::move(later);
    }

    // The candidate with the card `detail_card` gives.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue tongue) override {
        return detail_card(one, tongue).then([one](Card made) mutable {
            one.card = std::move(made);

            return one;
        });
    }

    // The poster: the bytes from `picture`, or a refusal without them.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        posters.fetch_add(1);

        return talcite::run(talcite::io(), [this]() -> talcite::Bytes {
            const std::lock_guard<std::mutex> held{guard_};

            if (unposted) {
                throw talcite::net::TlsTrouble{*unposted, "Handshake rejected.", "image.tmdb.org"};
            }

            if (!picture) {
                throw SourceTrouble{SourceTrouble::Why::broken, "The fake has no poster."};
            }

            return *picture;
        });
    }

    // The identities the fake has been asked about, in order.
    [[nodiscard]] std::vector<Identity> asked() const {
        const std::lock_guard<std::mutex> held{guard_};

        return asked_;
    }

    // The language of the last question.
    [[nodiscard]] std::string language() const {
        const std::lock_guard<std::mutex> held{guard_};

        return language_;
    }

    // How many detail answers are held back.
    [[nodiscard]] std::size_t parked() const {
        const std::lock_guard<std::mutex> held{guard_};

        return held_.size();
    }

    // Lets all the held-back detail answers through.
    void released() {
        std::vector<Parked> going;

        {
            const std::lock_guard<std::mutex> held{guard_};

            going.swap(held_);
        }

        for (Parked& one : going) (void)one.settle.value(std::move(one.card));
    }

    std::optional<Card> given;
    std::atomic<int> details{0};
    std::atomic<bool> holding{false};
    std::atomic<bool> failing{false};
    std::atomic<int> posters{0};
    std::optional<talcite::Bytes> picture;
    std::string posted;

    // A TLS handshake refusal with a reason, for the search and for the poster, as an adapter would
    // report it.
    std::optional<talcite::net::TlsTrouble::Why> refusing;
    std::optional<talcite::net::TlsTrouble::Why> unposted;

private:
    // A detail answer held back, with the settle of its promise.
    struct Parked {
        Card card;
        talcite::Settle<Card> settle;
    };

    std::optional<SourceTrouble::Why> trouble_;

    mutable std::mutex guard_;
    std::vector<Identity> asked_;
    std::string language_;
    std::vector<Parked> held_;
};

// A search over the one source (or none), in Polish with English as the fallback.
Search searched(const std::shared_ptr<Source>& one) {
    Search made;

    if (one) made.sources.push_back(talcite::Seam<Source>{one});

    made.tongue = Tongue{"pl-PL", "en-US"};

    return made;
}

struct Stage : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    std::shared_ptr<twa::ui::CardDialog> window;

    // Opens the card dialog for the item, for the purpose, over a modal layer and renders it once at
    // 100 by 30.
    Stage(Item item, Library on, std::optional<Search> search, talcite::Seam<talcite::ImageProvider> images = {},
          twa::ui::CardDialog::Purpose purpose = twa::ui::CardDialog::Purpose::writing)
        : window(std::make_shared<twa::ui::CardDialog>(twa::Settings{}, std::move(item), std::move(on),
                                                       twa::codecs::Xml{talcite::adapters::pugixml::codec()},
                                                       std::move(search), std::move(images), purpose)) {
        children().add(modals);
        (void)render({{0, 0}, {100, 30}});
        modals->open(window);
        (void)render({{0, 0}, {100, 30}});
    }

    // Renders the stage and returns what it shows.
    [[nodiscard]] talcite::Snapshot seen() { return render({{0, 0}, {100, 30}}); }
};

// Collects every node of type T in the tree under `under`, the node itself included.
template <typename T>
void gathered(talcite::ui::Node& under, std::vector<T*>& into) {
    if (auto* mine = dynamic_cast<T*>(&under); mine != nullptr) into.push_back(mine);

    for (std::size_t at = 0; at < under.children().many(); ++at) gathered<T>(*under.children()[at], into);
}

// The button with the given text under the node, or null.
talcite::ui::Button* button(talcite::ui::Node& under, const std::string& text) {
    std::vector<talcite::ui::Button*> all;

    gathered(under, all);

    for (talcite::ui::Button* one : all)
        if (one->text() == text) return one;

    return nullptr;
}

// Presses a button of a dialog that may close the dialog; the dialog is kept alive during the
// press.
void clicked(talcite::ui::Node& window, const std::string& text) {
    const auto kept = window.shared_from_this();

    button(window, text)->pick();
}

// Presses "Search the web" and waits for the candidates dialog; null if it does not come.
twa::ui::CandidatesDialog* candidates(talcite::Loop& loop, Stage& stage) {
    clicked(*stage.window, "Search the web");

    if (!awaited(loop, [&stage] { return dynamic_cast<twa::ui::CandidatesDialog*>(stage.modals->current()) != nullptr; }))
        return nullptr;

    return dynamic_cast<twa::ui::CandidatesDialog*>(stage.modals->current());
}

}

// Without sources there is no button: a search without sources would have nobody to ask.
TRIAL("Card: without sources there is no web search") {
    const Tree tree{"twa-karta-bez-sieci"};

    Stage bare{filmed(tree), shelved(tree), std::nullopt};

    OUGHT(button(*bare.window, "Search the web") == nullptr);

    Stage empty{filmed(tree), shelved(tree), searched({})};

    OUGHT(button(*empty.window, "Search the web") == nullptr);
    OUGHT(!anywhere(empty.seen(), "Search the web"));
}

// "Search the web" asks the source with the title and year from the fields, the candidates dialog
// opens over the card, and a pick fills the fields with the candidate's description: title and year
// into the identity, traits into their fields; a trait the candidate lacks stays. The values go
// into the card as they came: a studio with a comma in its name stays one studio, an actor's
// thumbnail stays. Below the status line it says where the description came from.
TRIAL("Card: the web search fills the fields with the candidate's description") {
    talcite::Loop loop;

    const Tree tree{"twa-karta-sieci"};
    const auto source = std::make_shared<Detailing>();

    // The year in the card is off by one; the year from the web should correct it.
    Item film = filmed(tree);

    film.card.identity.years = {1996, std::nullopt};

    Stage stage{film, shelved(tree), searched(source)};

    OUGHT(anywhere(stage.seen(), "Search the web"));

    twa::ui::CandidatesDialog* window = candidates(loop, stage);

    OUGHT(window != nullptr);

    const std::vector<Identity> asked = source->asked();

    SAME(asked.size(), std::size_t{1});
    SAME(asked.front().title, std::string{"Heat"});
    SAME(asked.front().years.from, std::optional<int>{1996});

    // The details of the candidate under the cursor arrive in the candidates dialog; the pick takes
    // them from there.
    OUGHT(awaited(loop, [&stage] { return anywhere(stage.seen(), "Michael Mann"); }));
    OUGHT(pressed(stage, talcite::ui::Code::enter));

    OUGHT(awaited(loop, [&stage] { return stage.window->whence().find("TMDB") != std::string::npos; }));
    SAME(source->details.load(), 1);
    SAME(stage.window->status(), std::string{"Description ready — “Write” saves it."});
    SAME(stage.window->whence(), std::string{"Sources: TMDB"});

    const Card got = stage.window->value();

    SAME(got.identity.title, std::string{"Gorączka"});
    SAME(got.identity.years.from, std::optional<int>{1995});
    SAME(*got.description.get<std::string>(Trait::original), std::string{"Heat"});
    SAME(*got.description.get<std::string>(Trait::outline), std::string{"Nowy zarys."});
    SAME(*got.description.get<std::string>(Trait::rated), std::string{"R"});
    SAME(*got.description.get<std::vector<std::string>>(Trait::director), std::vector<std::string>{"Michael Mann"});
    SAME(*got.description.get<std::vector<std::string>>(Trait::studio),
         (std::vector<std::string>{"Warner Bros., Inc.", "Forward Pass"}));
    SAME(got.description.get<std::vector<Actor>>(Trait::cast)->front().thumb, std::string{"https://obraz/pacino.jpg"});
    using Ids = std::map<std::string, std::string>;

    SAME(got.description.get<Ids>(Trait::ids)->at("imdb"), std::string{"tt0113277"});
    SAME(*got.description.get<std::chrono::minutes>(Trait::runtime), std::chrono::minutes{170});

    // Nothing on disk until the user says so.
    OUGHT(!stdfs::exists(tree.root / "Heat (1995)" / "movie.nfo"));
}

// A pick before the details reached the candidates dialog: the card fetches the description itself
// and says that it is fetching.
TRIAL("Card: a pick before the details, and the card fetches the description itself") {
    talcite::Loop loop;

    const Tree tree{"twa-karta-sieci-czeka"};
    const auto source = std::make_shared<Detailing>();

    source->holding.store(true);

    Stage stage{filmed(tree), shelved(tree), searched(source)};

    twa::ui::CandidatesDialog* window = candidates(loop, stage);

    OUGHT(window != nullptr);

    clicked(*window, "Pick");

    OUGHT(stage.modals->current() == stage.window.get());
    OUGHT(stage.window->status().find("Fetching the description") != std::string::npos);

    OUGHT(awaited(loop, [&source] { return source->parked() == 2; }));

    source->released();

    OUGHT(awaited(loop, [&stage] { return stage.window->whence().find("TMDB") != std::string::npos; }));
    SAME(stage.window->value().identity.title, std::string{"Gorączka"});
}

// Troubles: a refused search is reported in the card's status line, without a candidates dialog; so
// is a refusal of the details after a pick. "None of them" leaves the fields as they were.
TRIAL("Card: a source refusal goes to the status line, and None of them changes nothing") {
    talcite::Loop loop;

    const Tree tree{"twa-karta-sieci-klopot"};

    {
        Stage stage{filmed(tree), shelved(tree), searched(std::make_shared<Detailing>(SourceTrouble::Why::keyless))};

        clicked(*stage.window, "Search the web");

        OUGHT(awaited(loop, [&stage] { return stage.window->status().find("needs a key") != std::string::npos; }));
        OUGHT(stage.modals->current() == stage.window.get());
    }

    {
        const auto source = std::make_shared<Detailing>();

        source->failing.store(true);
        source->holding.store(true);

        Stage stage{filmed(tree), shelved(tree), searched(source)};

        twa::ui::CandidatesDialog* window = candidates(loop, stage);

        OUGHT(window != nullptr);

        clicked(*window, "Pick");

        OUGHT(awaited(loop, [&stage] { return stage.window->status().find("does not answer") != std::string::npos; }));
        SAME(stage.window->value().identity.title, std::string{"Heat"});
    }

    Stage stage{filmed(tree), shelved(tree), searched(std::make_shared<Detailing>())};

    twa::ui::CandidatesDialog* window = candidates(loop, stage);

    OUGHT(window != nullptr);

    clicked(*window, "None of them");

    settled(loop, 10);

    const Card got = stage.window->value();

    SAME(got.identity.title, std::string{"Heat"});
    SAME(*got.description.get<std::string>(Trait::outline), std::string{"Stary zarys."});
    OUGHT(stage.window->whence().find("TMDB") == std::string::npos);
}

// The description from the web goes to disk only through "Write", and then in full, with the title
// from the web.
TRIAL("Card: Write saves the description from the web") {
    talcite::Loop loop;

    const Tree tree{"twa-karta-sieci-zapis"};

    Stage stage{filmed(tree), shelved(tree), searched(std::make_shared<Detailing>())};

    twa::ui::CandidatesDialog* window = candidates(loop, stage);

    OUGHT(window != nullptr);
    OUGHT(awaited(loop, [&stage] { return anywhere(stage.seen(), "Michael Mann"); }));
    OUGHT(pressed(stage, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&stage] { return stage.window->whence().find("TMDB") != std::string::npos; }));

    clicked(*stage.window, "Write");

    OUGHT(awaited(loop, [&stage] { return !stage.window->busy(); }));

    const std::string written = tree.slurped(tree.root / "Heat (1995)" / "movie.nfo");

    OUGHT(written.find("Gorączka") != std::string::npos);
    OUGHT(written.find("Michael Mann") != std::string::npos);
    OUGHT(written.find("Warner Bros., Inc.") != std::string::npos);
}

// A field the person emptied takes its trait out of the NFO; the traits left alone stay there.
TRIAL("Card: Write takes an emptied trait out of the NFO") {
    talcite::Loop loop;

    const Tree tree{"twa-karta-oprozniona"};
    const stdfs::path nfo = tree.root / "Heat (1995)" / "movie.nfo";

    {
        Stage stage{filmed(tree), shelved(tree), std::nullopt};

        clicked(*stage.window, "Write");

        OUGHT(awaited(loop, [&stage] { return !stage.window->busy(); }));
    }

    OUGHT(tree.slurped(nfo).find("<mpaa>R</mpaa>") != std::string::npos);

    Stage stage{filmed(tree), shelved(tree), std::nullopt};

    std::vector<talcite::ui::Field*> fields;

    gathered(*stage.window, fields);

    for (talcite::ui::Field* one : fields)
        if (one->text() == "R") one->text("");

    clicked(*stage.window, "Write");

    OUGHT(awaited(loop, [&stage] { return !stage.window->busy(); }));

    const std::string written = tree.slurped(nfo);

    OUGHT(written.find("<mpaa>") == std::string::npos);
    OUGHT(written.find("Stary zarys.") != std::string::npos);
}

// The screen gives the card a search from the current settings when it has sources; without them
// the card has no button.
TRIAL("Card: a screen with sources gives the card a web search in the language from the settings") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-karta-sieci-ekran");

    std::error_code why;

    stdfs::create_directories(where / "Heat (1995)", why);

    std::ofstream{where / "Heat (1995)" / "Heat (1995).mkv"} << "x";

    founded(Library{where, Layout::jellyfin, Realm::film}, twa::codecs::json()).get();

    settings.set("metadata", "language", std::string{"de-DE"});

    const auto source = std::make_shared<Detailing>();

    for (const bool sourced : {false, true}) {
        std::vector<talcite::Seam<Source>> sources;

        if (sourced) sources.push_back(talcite::Seam<Source>{source});

        twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sources};

        one.visit(one.left(), where);

        OUGHT(awaited(loop, [&one, &where] { return one.left()->where() == where && !one.left()->entries().empty() && !one.left()->shelving(); }));

        (void)one.render({{0, 0}, {100, 30}});

        for (std::size_t at = 0; at < one.left()->entries().size(); ++at)
            if (one.left()->entries()[at].where.filename() == "Heat (1995)") one.left()->table()->which(at);

        OUGHT(pressed(one, U'c', talcite::ui::Mods{.alt = true}));

        auto* card = dynamic_cast<twa::ui::CardDialog*>(one.modals()->current());

        OUGHT(card != nullptr);
        SAME(button(*card, "Search the web") != nullptr, sourced);

        if (!sourced) continue;

        clicked(*card, "Search the web");

        OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::CandidatesDialog*>(one.modals()->current()) != nullptr; }));
        OUGHT(!source->asked().empty());
        SAME(source->language(), std::string{"de-DE"});
    }
}

// A yes/no trait from the candidate lands in its choice field; here an album's compilation flag.
TRIAL("Card: a yes/no trait from the candidate lands in its choice") {
    talcite::Loop loop;

    const Tree tree{"twa-karta-sieci-album"};

    Item album;

    album.card.identity.kind = Kind::album;
    album.card.identity.title = "Album";
    album.card.identity.by = "Band";
    album.card.identity.years = {1999, std::nullopt};
    album.path = tree.root / "Band" / "Album (1999)";
    album.nfo = album.path / "album.nfo";

    Card compiled = album.card;

    compiled.description.set(Trait::compilation, Value{true});

    const auto source = std::make_shared<Detailing>();

    source->given = compiled;

    Stage stage{album, shelved(tree), searched(source)};

    OUGHT(!stage.window->value().description.has(Trait::compilation));

    twa::ui::CandidatesDialog* window = candidates(loop, stage);

    OUGHT(window != nullptr);
    OUGHT(awaited(loop, [&source] { return source->details.load() == 1; }));
    OUGHT(awaited(loop, [&stage] { return !anywhere(stage.seen(), "Fetching"); }));
    OUGHT(pressed(stage, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&stage] { return stage.window->whence().find("TMDB") != std::string::npos; }));

    const Card got = stage.window->value();
    const bool* flag = got.description.get<bool>(Trait::compilation);

    OUGHT(flag != nullptr && *flag);
}

// The search takes the title and year from the fields, not from the card as it was opened, since
// the user may have corrected them. A second press during the search does not ask again.
TRIAL("Card: the search takes the title and year from the fields, once per press") {
    talcite::Loop loop;

    const Tree tree{"twa-karta-sieci-pola"};
    const auto source = std::make_shared<Detailing>();

    Stage stage{filmed(tree), shelved(tree), searched(source)};

    // On opening, the focus is in the title field.
    for (int one = 0; one < 4; ++one) OUGHT(pressed(stage, talcite::ui::Code::backspace));

    typed(stage, "Gorączka");

    OUGHT(pressed(stage, talcite::ui::Code::tab));

    for (int one = 0; one < 4; ++one) OUGHT(pressed(stage, talcite::ui::Code::backspace));

    typed(stage, "1994");

    clicked(*stage.window, "Search the web");
    clicked(*stage.window, "Search the web");

    OUGHT(awaited(loop, [&stage] { return dynamic_cast<twa::ui::CandidatesDialog*>(stage.modals->current()) != nullptr; }));

    settled(loop, 10);

    const std::vector<Identity> asked = source->asked();

    SAME(asked.size(), std::size_t{1});
    SAME(asked.front().title, std::string{"Gorączka"});
    SAME(asked.front().years.from, std::optional<int>{1994});
}

namespace {

// A 20x8 PNG, the same as the logo in the trials of the About dialog.
talcite::Bytes picture() {
    constexpr unsigned char png[] = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x14,
        0x00, 0x00, 0x00, 0x08, 0x08, 0x06, 0x00, 0x00, 0x00, 0xf9, 0x9d, 0xdf, 0xed, 0x00, 0x00, 0x00, 0x16, 0x49, 0x44, 0x41,
        0x54, 0x78, 0xda, 0x63, 0xb0, 0xd9, 0x77, 0xf2, 0x3f, 0x35, 0x31, 0xc3, 0x08, 0x34, 0x70, 0x14, 0x50, 0x0c, 0x00, 0x95,
        0xa6, 0xdc, 0xa1, 0x9f, 0x6d, 0x4f, 0xb7, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};

    talcite::Bytes made;

    for (const unsigned char one : png) made.push_back(std::byte{one});

    return made;
}

// The bytes as a string, for comparison with file contents.
std::string spelled(const talcite::Bytes& got) { return std::string(reinterpret_cast<const char*>(got.data()), got.size()); }

// The stb image decoder, so that the card can check a poster.
talcite::Seam<talcite::ImageProvider> images() {
    return talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()};
}

// The tick box with the given text under the node, or null.
talcite::ui::Tick* tick(talcite::ui::Node& under, const std::string& text) {
    std::vector<talcite::ui::Tick*> all;

    gathered(under, all);

    for (talcite::ui::Tick* one : all)
        if (one->text() == text) return one;

    return nullptr;
}

// Picks the candidate in the candidates dialog, once its card has the details and its poster has
// come or is known to be missing, and waits until the description is in the fields.
void picked(talcite::Loop& loop, Stage& stage) {
    OUGHT(candidates(loop, stage) != nullptr);
    OUGHT(awaited(loop, [&stage] {
        const talcite::Snapshot shown = stage.seen();

        return anywhere(shown, "Michael Mann") && (pictured(*stage.modals->current()) || anywhere(shown, "no poster"));
    }));
    OUGHT(pressed(stage, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&stage] { return stage.window->whence().find("TMDB") != std::string::npos; }));
}

}

// The poster from the card: the "Fetch the poster" box appears in the dialog when the card searches
// the web and the dialog has a decoder, ticked when a candidate with a poster is picked. "Write"
// saves the NFO file and after it the poster, checked as in the plan, in the film directory as
// poster with the extension taken from the bytes. The candidates window, which got the decoder,
// already brought the poster to show it, and Write takes that one instead of downloading it again.
TRIAL("Card: the candidate's poster goes next to the NFO") {
    talcite::Loop loop;

    const Tree tree{"twa-karta-plakat"};
    const auto source = std::make_shared<Detailing>();

    source->posted = "https://obraz/heat.jpg";
    source->picture = picture();

    Stage stage{filmed(tree), shelved(tree), searched(source), images()};

    OUGHT(tick(*stage.window, "Fetch the poster") == nullptr);

    picked(loop, stage);

    talcite::ui::Tick* poster = tick(*stage.window, "Fetch the poster");

    OUGHT(poster != nullptr);
    OUGHT(poster->enabled());
    OUGHT(poster->ticked());

    clicked(*stage.window, "Write");

    OUGHT(awaited(loop, [&stage] { return !stage.window->busy(); }));
    OUGHT(stage.window->changed());
    SAME(source->posters.load(), 1);
    OUGHT(tree.slurped(tree.root / "Heat (1995)" / "movie.nfo").find("Gorączka") != std::string::npos);
    SAME(tree.slurped(tree.root / "Heat (1995)" / "poster.png"), spelled(picture()));
}

// A poster that did not arrive or is not an image: the NFO file stays, the dialog stays open with the
// reason, and the poster box is cleared, so a second write saves only the NFO. An unticked box
// fetches nothing. The candidates window brings no poster that failed, so Write tries once more
// itself: one download for the window, one for the first write, none for the second.
TRIAL("Card: a bad poster leaves the NFO, keeps the dialog, and the second write goes without a poster") {
    talcite::Loop loop;

    const Tree tree{"twa-karta-plakat-zly"};
    const auto source = std::make_shared<Detailing>();

    // It starts like a PNG but then does not; the type is recognized by the whole signature.
    source->posted = "https://obraz/heat.jpg";
    source->picture = talcite::bytes("\x89PNX to nie obraz");

    Stage stage{filmed(tree), shelved(tree), searched(source), images()};

    picked(loop, stage);

    clicked(*stage.window, "Write");

    OUGHT(awaited(loop, [&stage] { return !stage.window->busy(); }));
    OUGHT(stage.modals->current() == stage.window.get());
    OUGHT(stage.window->changed());
    OUGHT(stage.window->status().find("The NFO is written, the poster is not") != std::string::npos);
    OUGHT(stage.window->status().find("neither JPEG nor PNG") != std::string::npos);
    OUGHT(!tick(*stage.window, "Fetch the poster")->ticked());
    OUGHT(tree.slurped(tree.root / "Heat (1995)" / "movie.nfo").find("Gorączka") != std::string::npos);

    std::error_code why;

    OUGHT(!stdfs::exists(tree.root / "Heat (1995)" / "poster.jpg", why));

    clicked(*stage.window, "Write");

    OUGHT(awaited(loop, [&stage] { return stage.modals->current() != stage.window.get(); }));
    SAME(source->posters.load(), 2);
}

// A candidate without a poster, a dialog without a decoder, a card without sources: no box.
TRIAL("Card: no poster box without a candidate poster, without a decoder or without sources") {
    talcite::Loop loop;

    const Tree tree{"twa-karta-plakat-brak"};
    const auto source = std::make_shared<Detailing>();

    source->picture = picture();

    Stage stage{filmed(tree), shelved(tree), searched(source), images()};

    picked(loop, stage);

    OUGHT(tick(*stage.window, "Fetch the poster") == nullptr);

    clicked(*stage.window, "Write");

    OUGHT(awaited(loop, [&stage] { return !stage.window->busy(); }));
    SAME(source->posters.load(), 0);

    Stage blind{filmed(tree), shelved(tree), searched(source)};

    OUGHT(tick(*blind.window, "Fetch the poster") == nullptr);

    Stage offline{filmed(tree), shelved(tree), std::nullopt, images()};

    OUGHT(tick(*offline.window, "Fetch the poster") == nullptr);
}

// A card that only describes (the plan window's "Describe by hand") writes nothing. The web search
// fills its fields as in a card that writes, and the status line names the button that takes the
// description. A year that is not a number keeps the window open and says so; "Use this
// description" then gives the card from the fields as the answer and closes. Such a card has
// neither a poster nor episodes: those belong to the NFO it does not write.
TRIAL("Card: describing by hand writes nothing, Use this description answers with the card") {
    talcite::Loop loop;

    const Tree tree{"twa-karta-opis"};
    const auto source = std::make_shared<Detailing>();

    source->picture = picture();

    constexpr auto describing = twa::ui::CardDialog::Purpose::describing;

    Stage stage{filmed(tree), shelved(tree), searched(source), images(), describing};

    OUGHT(button(*stage.window, "Write") == nullptr);
    OUGHT(button(*stage.window, "Use this description") != nullptr);
    OUGHT(button(*stage.window, "Poster from file…") == nullptr);
    OUGHT(!stage.window->described().has_value());

    twa::ui::CandidatesDialog* window = candidates(loop, stage);

    OUGHT(window != nullptr);
    OUGHT(awaited(loop, [&stage] { return anywhere(stage.seen(), "Michael Mann"); }));
    OUGHT(pressed(stage, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&stage] { return stage.window->whence().find("TMDB") != std::string::npos; }));
    SAME(stage.window->status(), std::string{"Description ready — “Use this description” takes it."});
    OUGHT(tick(*stage.window, "Fetch the poster") == nullptr);

    std::vector<talcite::ui::Field*> fields;

    gathered(*stage.window, fields);

    OUGHT(fields.size() > 1);

    if (fields.size() < 2) return;

    fields[1]->text("19x5");

    clicked(*stage.window, "Use this description");

    OUGHT(stage.modals->current() != nullptr);
    OUGHT(!stage.window->described().has_value());
    OUGHT(!stage.window->status().empty());
    OUGHT(stage.window->status() != "Description ready — “Use this description” takes it.");

    fields[1]->text("1995");

    const Card wanted = stage.window->value();

    clicked(*stage.window, "Use this description");

    OUGHT(stage.modals->current() == nullptr);
    OUGHT(stage.window->described().has_value());
    OUGHT(*stage.window->described() == wanted);
    SAME(stage.window->described()->identity.title, std::string{"Gorączka"});
    SAME(*stage.window->described()->description.get<std::vector<std::string>>(Trait::director),
         std::vector<std::string>{"Michael Mann"});
    OUGHT(!stage.window->changed());
    OUGHT(!stdfs::exists(tree.root / "Heat (1995)" / "movie.nfo"));
    SAME(source->posters.load(), 0);

    // Without a place for an NFO a card that describes still takes the description: it writes
    // nothing to need one for.
    Item placeless = filmed(tree);

    placeless.nfo.clear();

    Stage bare{placeless, shelved(tree), std::nullopt, {}, describing};

    OUGHT(button(*bare.window, "Use this description")->enabled());
    SAME(bare.window->status(), std::string{});

    clicked(*bare.window, "Use this description");

    OUGHT(bare.modals->current() == nullptr);
    OUGHT(bare.window->described().has_value());
    SAME(bare.window->described()->identity.title, std::string{"Heat"});
}

// Where the poster goes: for a loose film, next to the video, under its name with the layout's
// suffix; an existing poster of the same type is replaced in place.
TRIAL("Card: the poster of a loose film goes next to the video, an existing one is replaced") {
    talcite::Loop loop;

    const Tree tree{"twa-karta-plakat-luzem"};
    const auto source = std::make_shared<Detailing>();

    source->posted = "https://obraz/heat.jpg";
    source->picture = picture();

    Item loose;

    loose.card.identity.kind = Kind::movie;
    loose.card.identity.title = "Heat";
    loose.card.identity.years = {1995, std::nullopt};
    loose.path = tree.root / "Heat.1995.mkv";
    loose.nfo = tree.root / "Heat.1995.nfo";

    std::ofstream{loose.path} << "film";

    {
        Stage stage{loose, shelved(tree), searched(source), images()};

        picked(loop, stage);

        clicked(*stage.window, "Write");

        OUGHT(awaited(loop, [&stage] { return !stage.window->busy(); }));
        SAME(tree.slurped(tree.root / "Heat.1995-poster.png"), spelled(picture()));
    }

    // A poster of another type stays, and the new one goes next to it under its own extension.
    {
        Item other = filmed(tree);

        other.poster = other.path / "poster.jpg";

        std::ofstream{other.poster} << "jpeg";

        Stage stage{other, shelved(tree), searched(source), images()};

        picked(loop, stage);

        clicked(*stage.window, "Write");

        OUGHT(awaited(loop, [&stage] { return !stage.window->busy(); }));
        SAME(tree.slurped(other.poster), std::string{"jpeg"});
        SAME(tree.slurped(other.path / "poster.png"), spelled(picture()));
    }

    Item boxed = filmed(tree);

    boxed.poster = boxed.path / "folder.png";

    std::ofstream{boxed.poster} << "stary";

    Stage stage{boxed, shelved(tree), searched(source), images()};

    picked(loop, stage);

    clicked(*stage.window, "Write");

    OUGHT(awaited(loop, [&stage] { return !stage.window->busy(); }));
    SAME(tree.slurped(boxed.poster), spelled(picture()));

    SAME(tree.slurped(boxed.path / "poster.png"), spelled(picture()));
}

namespace {

// A fake of MusicBrainz and Cover Art Archive in one: an album candidate without a poster address,
// and an image for every album card (`pictures`), the way covers come from the archive by release
// group number.
class Sleeved : public Source {
public:
    // The display name of the fake.
    [[nodiscard]] std::string_view name() const override { return "MusicBrainz"; }

    // The id of the fake.
    [[nodiscard]] std::string_view id() const override { return "musicbrainz"; }

    // The fake knows albums only.
    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::album; }

    // Answers every question with The Wall by Pink Floyd, without a poster address.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        return talcite::run(talcite::io(), []() -> std::vector<Candidate> {
            Candidate one;

            one.source = "musicbrainz";
            one.id = "f2026101";
            one.card.identity.kind = Kind::album;
            one.card.identity.title = "The Wall";
            one.card.identity.by = "Pink Floyd";
            one.card.identity.years = {1979, std::nullopt};
            one.card.description.set(Trait::genre, Value{std::vector<std::string>{"Progressive Rock"}});
            one.card.description.set(Trait::ids, Value{std::map<std::string, std::string>{{"musicbrainzreleasegroup", "f2026101"}}});

            return std::vector<Candidate>{one};
        });
    }

    // The details are the candidate's own card.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue) override {
        return talcite::ready(std::move(one));
    }

    // Counts the request and answers with the test PNG.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        posters.fetch_add(1);

        return talcite::ready(talcite::Bytes(picture()));
    }

    // The fake has an image for every album card.
    [[nodiscard]] bool pictures(const Card& one) const override { return one.identity.kind == Kind::album; }

    std::atomic<int> posters{0};
};

}

// The cover from an album card: the album candidate has no poster address, but the image source
// knows its card, so the "Fetch the cover" box appears in the dialog, and "Write" puts the cover in
// the album directory as folder, next to album.nfo: the one the candidates window brought from the
// same image source to show it.
TRIAL("Card: an album cover without an address comes from the image source as folder") {
    talcite::Loop loop;

    const Tree tree{"twa-karta-okladka"};
    const auto source = std::make_shared<Sleeved>();

    Item album;

    album.card.identity.kind = Kind::album;
    album.card.identity.title = "The Wall";
    album.card.identity.by = "Pink Floyd";
    album.path = tree.root / "Pink Floyd" / "The Wall";
    album.nfo = album.path / "album.nfo";

    std::error_code why;

    stdfs::create_directories(album.path, why);

    Stage stage{album, Library{tree.root, Layout::jellyfin, Realm::music}, searched(source), images()};

    OUGHT(tick(*stage.window, "Fetch the cover") == nullptr);
    OUGHT(candidates(loop, stage) != nullptr);
    OUGHT(awaited(loop, [&stage] { return pictured(*stage.modals->current()); }));
    SAME(source->posters.load(), 1);
    OUGHT(pressed(stage, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&stage] { return stage.window->whence().find("MusicBrainz") != std::string::npos; }));

    talcite::ui::Tick* cover = tick(*stage.window, "Fetch the cover");

    OUGHT(cover != nullptr);

    if (cover == nullptr) return;

    OUGHT(cover->enabled());
    OUGHT(cover->ticked());

    clicked(*stage.window, "Write");

    OUGHT(awaited(loop, [&stage] { return !stage.window->busy(); }));
    SAME(source->posters.load(), 1);
    OUGHT(tree.slurped(album.path / "album.nfo").find("Pink Floyd") != std::string::npos);
    SAME(tree.slurped(album.path / "folder.png"), spelled(picture()));
}

// A TLS handshake refusal with a reason is reported as a sentence about the server, by name: for the
// search in the card's status line (the trouble passes untouched through the search over all
// sources), and for the poster after the NFO file. A handshake failure without a reason is the usual
// "does not answer".
TRIAL("Card: a TLS handshake refusal names the server") {
    talcite::Loop loop;

    const Tree tree{"twa-karta-uscisk"};

    {
        const auto source = std::make_shared<Detailing>();

        source->refusing = talcite::net::TlsTrouble::Why::untrusted;

        Stage stage{filmed(tree), shelved(tree), searched(source)};

        clicked(*stage.window, "Search the web");

        OUGHT(awaited(loop, [&stage] {
            return stage.window->status().find("does not trust the issuer of the certificate of api.themoviedb.org") !=
                   std::string::npos;
        }));
    }

    {
        const auto source = std::make_shared<Detailing>();

        source->refusing = talcite::net::TlsTrouble::Why::other;

        Stage stage{filmed(tree), shelved(tree), searched(source)};

        clicked(*stage.window, "Search the web");

        OUGHT(awaited(loop, [&stage] { return stage.window->status().find("does not answer") != std::string::npos; }));
    }

    const auto source = std::make_shared<Detailing>();

    source->posted = "https://obraz/heat.jpg";
    source->unposted = talcite::net::TlsTrouble::Why::expired;

    Stage stage{filmed(tree), shelved(tree), searched(source), images()};

    picked(loop, stage);

    clicked(*stage.window, "Write");

    OUGHT(awaited(loop, [&stage] { return !stage.window->busy(); }));
    OUGHT(stage.window->status().find("The NFO is written, the poster is not") != std::string::npos);
    OUGHT(stage.window->status().find("The certificate of image.tmdb.org has expired or is not valid yet") !=
          std::string::npos);
}

// A poster from a file on the disk: "Poster from file..." asks for the path, starting in the film's
// folder, reads the picture and checks it as a poster, and the status line says it is ready; nothing
// is written before "Write", which saves the NFO and puts the picture where a downloaded poster would
// go. It needs no web search, only a decoder; without one there is no such button.
TRIAL("Card: a poster from a file waits for Write and goes where a downloaded one would") {
    talcite::Loop loop;

    const Tree tree{"twa-karta-plakat-z-pliku"};

    Stage stage{filmed(tree), shelved(tree), std::nullopt, images()};

    {
        std::ofstream made{tree.root / "Heat (1995)" / "skan.png", std::ios::binary};

        made << spelled(picture());
    }

    OUGHT(button(*stage.window, "Poster from file…") != nullptr);

    clicked(*stage.window, "Poster from file…");

    OUGHT(stage.modals->current() != stage.window.get());
    OUGHT(anywhere(stage.seen(), "Picture file (JPEG or PNG):"));
    OUGHT(anywhere(stage.seen(), native("Heat (1995)/")));

    // The field starts in the film's folder; the name goes after it.
    typed(stage, "skan.png");

    OUGHT(pressed(stage, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&stage] { return stage.window->status().find("The poster from skan.png is ready") != std::string::npos; }));
    OUGHT(stage.modals->current() == stage.window.get());

    std::error_code why;

    OUGHT(!stdfs::exists(tree.root / "Heat (1995)" / "poster.png", why));

    clicked(*stage.window, "Write");

    OUGHT(awaited(loop, [&stage] { return !stage.window->busy() && stage.modals->current() != stage.window.get(); }));
    OUGHT(stage.window->changed());
    SAME(tree.slurped(tree.root / "Heat (1995)" / "poster.png"), spelled(picture()));
    OUGHT(tree.slurped(tree.root / "Heat (1995)" / "movie.nfo").find("Heat") != std::string::npos);

    Stage blind{filmed(tree), shelved(tree), std::nullopt};

    OUGHT(button(*blind.window, "Poster from file…") == nullptr);
}

namespace {

// Chooses a picture file in the card: "Poster from file..." (or the album's button), the field
// cleared, the name typed and OK pressed; then waits until the card has read it, well or not.
void filed(talcite::Loop& loop, Stage& stage, const std::string& button, const std::string& name) {
    clicked(*stage.window, button);

    for (int at = 0; at < 300; ++at) (void)pressed(stage, talcite::ui::Code::backspace);

    typed(stage, name);

    (void)pressed(stage, talcite::ui::Code::enter);

    OUGHT(awaited(loop, [&stage] {
        return stage.modals->current() == stage.window.get() && stage.window->status().find("Reading") == std::string::npos;
    }));
}

}

// A file that is not a picture, or is not there, says why in the status line, and takes back an
// earlier picture from a file too: "Write" then saves the NFO alone. A path typed without a folder
// counts from the film's folder.
TRIAL("Card: a poster from a file that is no picture is refused before Write") {
    talcite::Loop loop;

    const Tree tree{"twa-karta-plakat-z-pliku-zly"};

    Stage stage{filmed(tree), shelved(tree), std::nullopt, images()};

    {
        std::ofstream made{tree.root / "Heat (1995)" / "skan.png", std::ios::binary};

        made << spelled(picture());
    }
    {
        std::ofstream made{tree.root / "Heat (1995)" / "opis.txt", std::ios::binary};

        made << "to nie obraz";
    }

    filed(loop, stage, "Poster from file…", "skan.png");

    OUGHT(stage.window->status().find("The poster from skan.png is ready") != std::string::npos);
    OUGHT(tick(*stage.window, "Poster from skan.png") != nullptr && tick(*stage.window, "Poster from skan.png")->ticked());

    filed(loop, stage, "Poster from file…", "opis.txt");

    OUGHT(stage.window->status().find("neither JPEG nor PNG") != std::string::npos);
    OUGHT(tick(*stage.window, "Poster from skan.png") == nullptr);

    filed(loop, stage, "Poster from file…", "brak.png");

    OUGHT(stage.window->status().find("ready") == std::string::npos);
    OUGHT(stage.window->status().find("neither JPEG nor PNG") == std::string::npos);

    clicked(*stage.window, "Write");

    OUGHT(awaited(loop, [&stage] { return !stage.window->busy() && stage.modals->current() != stage.window.get(); }));

    std::error_code why;

    OUGHT(!stdfs::exists(tree.root / "Heat (1995)" / "poster.png", why));
    OUGHT(!stdfs::exists(tree.root / "Heat (1995)" / "poster.jpg", why));
    OUGHT(stdfs::exists(tree.root / "Heat (1995)" / "movie.nfo", why));
}

// The picture is the one chosen last: a candidate's poster after a picture from a file takes its
// place, and a picture from a file after a candidate takes the candidate's place; the field says
// which it is, and only that one is written.
TRIAL("Card: of a poster from a file and one from the web, the later goes") {
    talcite::Loop loop;

    const Tree tree{"twa-karta-plakat-kolejnosc"};

    {
        std::ofstream made{tree.root / "skan.png", std::ios::binary};

        made << spelled(picture());
    }

    const std::string scan = talcite::fs::to_string(tree.root / "skan.png");

    {
        const auto source = std::make_shared<Detailing>();

        source->posted = "https://obraz/heat.jpg";
        source->picture = picture();

        Stage stage{filmed(tree), shelved(tree), searched(source), images()};

        filed(loop, stage, "Poster from file…", scan);

        OUGHT(tick(*stage.window, "Poster from skan.png") != nullptr);

        picked(loop, stage);

        OUGHT(tick(*stage.window, "Poster from skan.png") == nullptr);
        OUGHT(tick(*stage.window, "Fetch the poster") != nullptr && tick(*stage.window, "Fetch the poster")->ticked());

        clicked(*stage.window, "Write");

        OUGHT(awaited(loop, [&stage] { return !stage.window->busy() && stage.modals->current() != stage.window.get(); }));
        SAME(source->posters.load(), 1);
    }

    std::error_code why;

    stdfs::remove(tree.root / "Heat (1995)" / "poster.png", why);

    const auto source = std::make_shared<Detailing>();

    source->posted = "https://obraz/heat.jpg";
    source->picture = picture();

    Stage stage{filmed(tree), shelved(tree), searched(source), images()};

    picked(loop, stage);
    filed(loop, stage, "Poster from file…", scan);

    OUGHT(tick(*stage.window, "Poster from skan.png") != nullptr && tick(*stage.window, "Poster from skan.png")->ticked());

    clicked(*stage.window, "Write");

    OUGHT(awaited(loop, [&stage] { return !stage.window->busy() && stage.modals->current() != stage.window.get(); }));
    SAME(source->posters.load(), 1);
    SAME(tree.slurped(tree.root / "Heat (1995)" / "poster.png"), spelled(picture()));
}

// The picture from a file goes where a downloaded one would: for a loose film next to the video
// under its name with the layout's suffix, for an album into its folder as its cover.
TRIAL("Card: a picture from a file lands next to a loose film and in an album's folder") {
    talcite::Loop loop;

    const Tree tree{"twa-karta-plakat-z-pliku-miejsca"};

    {
        std::ofstream made{tree.root / "skan.png", std::ios::binary};

        made << spelled(picture());
    }

    const std::string scan = talcite::fs::to_string(tree.root / "skan.png");

    {
        Item loose = filmed(tree);

        loose.path = tree.root / "Heat.1995.mkv";
        loose.content = loose.path;
        loose.nfo = tree.root / "Heat.1995.nfo";

        std::ofstream{loose.path} << "film";

        Stage stage{loose, shelved(tree), std::nullopt, images()};

        filed(loop, stage, "Poster from file…", scan);
        clicked(*stage.window, "Write");

        OUGHT(awaited(loop, [&stage] { return !stage.window->busy() && stage.modals->current() != stage.window.get(); }));
        SAME(tree.slurped(tree.root / "Heat.1995-poster.png"), spelled(picture()));
    }

    Item album;

    album.card.identity.kind = Kind::album;
    album.card.identity.title = "Nagrania";
    album.card.identity.by = "Czesław Niemen";
    album.path = tree.root / talcite::fs::from_string("Czesław Niemen") / "Nagrania";
    album.nfo = album.path / "album.nfo";

    std::error_code why;

    stdfs::create_directories(album.path, why);

    Stage stage{album, Library{tree.root, Layout::jellyfin, Realm::music}, std::nullopt, images()};

    OUGHT(button(*stage.window, "Poster from file…") == nullptr);

    filed(loop, stage, "Cover from file…", scan);

    OUGHT(stage.window->status().find("The cover from skan.png is ready") != std::string::npos);

    clicked(*stage.window, "Write");

    OUGHT(awaited(loop, [&stage] { return !stage.window->busy() && stage.modals->current() != stage.window.get(); }));
    SAME(tree.slurped(album.path / "folder.png"), spelled(picture()));
}

namespace {

// The series Dark (2017) under the tree, known from its card as Dunkel, with one season: the first
// episode in a file of its own without an NFO, the second and third in one file whose NFO describes
// both, each in a root of its own with a plot, and the fourth with an NFO that numbers it 04.
Item seriesed(const Tree& tree) {
    Item made;

    made.card.identity.kind = Kind::series;
    made.card.identity.title = "Dunkel";
    made.card.identity.years = {2017, std::nullopt};
    made.path = tree.root / "Dark (2017)";
    made.nfo = made.path / "tvshow.nfo";

    const stdfs::path season = made.path / "Season 01";

    std::error_code why;

    stdfs::create_directories(season, why);

    std::ofstream{season / "Dark S01E01.mkv", std::ios::binary} << "e1";
    std::ofstream{season / "Dark S01E02-E03.mkv", std::ios::binary} << "e2";
    std::ofstream{season / "Dark S01E02-E03.nfo", std::ios::binary}
        << "<episodedetails><title>Lügen</title><season>1</season><episode>2</episode><plot>Zweite.</plot></episodedetails>"
           "<episodedetails><title>Vergangenheit</title><season>1</season><episode>3</episode><plot>Dritte.</plot>"
           "</episodedetails>";
    std::ofstream{season / "Dark S01E04.mkv", std::ios::binary} << "e4";
    std::ofstream{season / "Dark S01E04.nfo", std::ios::binary}
        << "<episodedetails><title>Doppelleben</title><season>1</season><episode>04</episode><plot>Vierte.</plot>"
           "</episodedetails>";

    return made;
}

// The episodes window opened from the card with "Episodes...", once its list is read; null if it
// does not come.
twa::ui::EpisodesDialog* listed(talcite::Loop& loop, Stage& stage) {
    clicked(*stage.window, "Episodes…");

    const auto open = [&stage] { return dynamic_cast<twa::ui::EpisodesDialog*>(stage.modals->current()); };

    if (!awaited(loop, [&stage, &open] {
            if (open() == nullptr) return false;

            std::vector<talcite::ui::Table*> tables;

            gathered(*open(), tables);

            return anywhere(stage.seen(), "no episodes") || (!tables.empty() && tables.front()->rows() > 0);
        }))
        return nullptr;

    return open();
}

// The fields in the episodes window: one while a title is being changed, none otherwise.
std::size_t fielded(twa::ui::EpisodesDialog& window) {
    std::vector<talcite::ui::Field*> fields;

    gathered(window, fields);

    return fields.size();
}

// Puts a title into the open field of the episodes window and presses a key in it.
void retitled(Stage& stage, twa::ui::EpisodesDialog& window, const std::string& title, talcite::ui::Code key) {
    std::vector<talcite::ui::Field*> fields;

    gathered(window, fields);

    OUGHT(fields.size() == 1);

    if (fields.empty()) return;

    fields.front()->text(title);

    OUGHT(pressed(stage, key));
}

// How many times a piece of text occurs in another.
std::size_t occurrences(const std::string& text, const std::string& piece) {
    std::size_t made = 0;

    for (std::size_t at = text.find(piece); at != std::string::npos; at = text.find(piece, at + 1)) ++made;

    return made;
}

}

// Only a series card that writes has "Episodes...": the episodes are written to their own NFO files,
// and a card that only describes writes none.
TRIAL("Card: a series card has Episodes…, a film card and a describing one do not") {
    const Tree tree{"twa-karta-odcinki-przycisk"};

    Stage film{filmed(tree), shelved(tree), std::nullopt};

    OUGHT(button(*film.window, "Episodes…") == nullptr);

    Stage series{seriesed(tree), shelved(tree), std::nullopt};

    OUGHT(button(*series.window, "Episodes…") != nullptr);

    Stage described{seriesed(tree), shelved(tree), std::nullopt, {}, twa::ui::CardDialog::Purpose::describing};

    OUGHT(button(*described.window, "Episodes…") == nullptr);
}

// The window lists the episodes in the order of the season, the episodes of a file with two under
// each number with its own title. Enter on an episode opens the field with its title; Enter in the
// field takes the new title (without the spaces around it, and not an empty one) and goes on to
// the next episode; Esc leaves that one as it was. Write writes only the changed episodes: a new NFO
// for the first, in the file with two the root of the second, the third and the plots left as they
// were, and for the fourth its one root, though it numbers the episode 04. The show's title is the
// one from the series card, not from the folder name. The window closes, and the card knows that
// the disk changed.
TRIAL("Episodes: the titles changed in the window go to the NFO files of their episodes") {
    talcite::Loop loop;

    const Tree tree{"twa-odcinki-zapis"};
    const Item series = seriesed(tree);

    Stage stage{series, shelved(tree), std::nullopt};

    twa::ui::EpisodesDialog* window = listed(loop, stage);

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    const talcite::Snapshot shown = stage.seen();

    OUGHT(anywhere(shown, "Lügen"));
    OUGHT(anywhere(shown, "Vergangenheit"));
    OUGHT(anywhere(shown, "Doppelleben"));
    OUGHT(row(shown, "Lügen").find('2') != std::string::npos);
    OUGHT(row(shown, "Vergangenheit").find('3') != std::string::npos);

    OUGHT(pressed(stage, talcite::ui::Code::enter));

    retitled(stage, *window, "   ", talcite::ui::Code::enter);

    OUGHT(fielded(*window) == 1);
    OUGHT(anywhere(stage.seen(), "The title cannot be empty."));

    retitled(stage, *window, "Origins", talcite::ui::Code::enter);
    retitled(stage, *window, "  Lies  ", talcite::ui::Code::enter);
    retitled(stage, *window, "Ignored", talcite::ui::Code::escape);

    OUGHT(fielded(*window) == 0);
    OUGHT(stage.modals->current() == window);
    OUGHT(anywhere(stage.seen(), "Origins"));
    OUGHT(!anywhere(stage.seen(), "Ignored"));
    OUGHT(row(stage.seen(), "Lies").find("•") != std::string::npos);
    OUGHT(row(stage.seen(), "Vergangenheit").find("•") == std::string::npos);

    OUGHT(pressed(stage, talcite::ui::Code::down));
    OUGHT(pressed(stage, talcite::ui::Code::enter));

    retitled(stage, *window, "Fourth", talcite::ui::Code::enter);

    OUGHT(fielded(*window) == 0);

    clicked(*window, "Write");

    OUGHT(awaited(loop, [&stage] { return stage.modals->current() == stage.window.get(); }));
    OUGHT(stage.window->changed());

    const stdfs::path season = series.path / "Season 01";
    const std::string first = tree.slurped(season / "Dark S01E01.nfo");
    const std::string both = tree.slurped(season / "Dark S01E02-E03.nfo");
    const std::string fourth = tree.slurped(season / "Dark S01E04.nfo");

    OUGHT(first.find("<title>Origins</title>") != std::string::npos);
    OUGHT(first.find("<showtitle>Dunkel</showtitle>") != std::string::npos);
    SAME(occurrences(both, "<episodedetails>"), std::size_t{2});
    OUGHT(both.find("<title>Lies</title>") != std::string::npos);
    OUGHT(both.find("Lügen") == std::string::npos);
    OUGHT(both.find("<title>Vergangenheit</title>") != std::string::npos);
    OUGHT(both.find("<episode>2</episode>") != std::string::npos);
    OUGHT(both.find("<episode>3</episode>") != std::string::npos);
    OUGHT(both.find("Zweite.") != std::string::npos);
    OUGHT(both.find("Dritte.") != std::string::npos);
    OUGHT(both.find("Lies") < both.find("Vergangenheit"));
    SAME(occurrences(fourth, "<episodedetails>"), std::size_t{1});
    OUGHT(fourth.find("<title>Fourth</title>") != std::string::npos);
    OUGHT(fourth.find("Vierte.") != std::string::npos);
}

// A file that cannot be written does not hold back the others: the window stays and names it, the
// title that reached the disk loses its mark and the other keeps it, and a second Write, once the
// way is clear, writes only that one.
TRIAL("Episodes: a file that cannot be written is named, and the rest is written") {
    talcite::Loop loop;

    const Tree tree{"twa-odcinki-blad"};
    const Item series = seriesed(tree);
    const stdfs::path season = series.path / "Season 01";

    std::error_code why;

    stdfs::remove(season / "Dark S01E02-E03.nfo", why);
    stdfs::create_directories(season / "Dark S01E02-E03.nfo", why);

    Stage stage{series, shelved(tree), std::nullopt};

    twa::ui::EpisodesDialog* window = listed(loop, stage);

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    OUGHT(pressed(stage, talcite::ui::Code::enter));

    retitled(stage, *window, "Origins", talcite::ui::Code::enter);
    retitled(stage, *window, "Lies", talcite::ui::Code::enter);
    retitled(stage, *window, "Past", talcite::ui::Code::escape);

    clicked(*window, "Write");

    OUGHT(awaited(loop, [window] { return !window->busy(); }));
    OUGHT(stage.modals->current() == window);
    OUGHT(anywhere(stage.seen(), "Dark S01E02-E03.nfo was not written"));
    OUGHT(window->changed());
    OUGHT(row(stage.seen(), "Origins").find("•") == std::string::npos);
    OUGHT(row(stage.seen(), "Lies").find("•") != std::string::npos);
    OUGHT(tree.slurped(season / "Dark S01E01.nfo").find("<title>Origins</title>") != std::string::npos);

    stdfs::remove(season / "Dark S01E02-E03.nfo", why);

    std::ofstream{season / "Dark S01E01.nfo", std::ios::binary} << "<episodedetails><title>Origins</title></episodedetails>";

    clicked(*window, "Write");

    OUGHT(awaited(loop, [&stage] { return stage.modals->current() == stage.window.get(); }));
    OUGHT(stage.window->changed());
    OUGHT(tree.slurped(season / "Dark S01E02-E03.nfo").find("<title>Lies</title>") != std::string::npos);
    SAME(tree.slurped(season / "Dark S01E01.nfo"), std::string{"<episodedetails><title>Origins</title></episodedetails>"});
}

// A file with two episodes whose hand-written NFO has a single root without a number: the root is
// the first episode's, and the second has no title yet. A title for the second alone numbers that
// root for the first, which keeps its title and plot, and gives the second a root of its own.
TRIAL("Episodes: a single root without a number stays with the first episode of its file") {
    talcite::Loop loop;

    const Tree tree{"twa-odcinki-bez-numeru"};

    Item series;

    series.card.identity.kind = Kind::series;
    series.card.identity.title = "Dunkel";
    series.path = tree.root / "Dark (2017)";
    series.nfo = series.path / "tvshow.nfo";

    const stdfs::path season = series.path / "Season 01";

    std::error_code why;

    stdfs::create_directories(season, why);

    std::ofstream{season / "Dark S01E05-E06.mkv", std::ios::binary} << "e5";
    std::ofstream{season / "Dark S01E05-E06.nfo", std::ios::binary}
        << "<episodedetails><title>Einsam</title><plot>Fünfte.</plot></episodedetails>";

    Stage stage{series, shelved(tree), std::nullopt};

    twa::ui::EpisodesDialog* window = listed(loop, stage);

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    const talcite::Snapshot shown = stage.seen();
    std::size_t lines = 0;

    for (int y = 0; y < 30; ++y)
        if (read(shown, y).find("Einsam") != std::string::npos) ++lines;

    SAME(lines, std::size_t{1});
    OUGHT(row(shown, "Einsam").find('5') != std::string::npos);

    OUGHT(pressed(stage, talcite::ui::Code::down));
    OUGHT(pressed(stage, talcite::ui::Code::enter));

    retitled(stage, *window, "Alone", talcite::ui::Code::enter);

    OUGHT(row(stage.seen(), "Alone").find('6') != std::string::npos);

    clicked(*window, "Write");

    OUGHT(awaited(loop, [&stage] { return stage.modals->current() == stage.window.get(); }));

    const std::string both = tree.slurped(season / "Dark S01E05-E06.nfo");

    SAME(occurrences(both, "<episodedetails>"), std::size_t{2});
    OUGHT(both.find("<title>Einsam</title>") != std::string::npos);
    OUGHT(both.find("<episode>5</episode>") != std::string::npos);
    OUGHT(both.find("Fünfte.") != std::string::npos);
    OUGHT(both.find("<title>Alone</title>") != std::string::npos);
    OUGHT(both.find("<episode>6</episode>") != std::string::npos);
    OUGHT(both.find("Einsam") < both.find("Alone"));
    SAME(occurrences(both, "<showtitle>"), std::size_t{1});
}

// Cancel with a changed title asks whether to let it go: No keeps the window, Yes closes it and
// writes nothing; a title typed in the open field and not yet taken asks too. Without a change
// Cancel closes at once, and so does Write.
TRIAL("Episodes: Cancel with changed titles asks, and writes nothing") {
    talcite::Loop loop;

    const Tree tree{"twa-odcinki-anuluj"};
    const Item series = seriesed(tree);

    Stage stage{series, shelved(tree), std::nullopt};

    twa::ui::EpisodesDialog* window = listed(loop, stage);

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    OUGHT(pressed(stage, talcite::ui::Code::enter));

    retitled(stage, *window, "Origins", talcite::ui::Code::enter);

    clicked(*window, "Cancel");

    OUGHT(stage.modals->current() != window);
    OUGHT(anywhere(stage.seen(), "Discard the changed titles?"));

    if (stage.modals->current() == window) return;

    clicked(*stage.modals->current(), "No");

    OUGHT(stage.modals->current() == window);

    clicked(*window, "Cancel");

    if (stage.modals->current() == window) return;

    clicked(*stage.modals->current(), "Yes");

    OUGHT(stage.modals->current() == stage.window.get());
    OUGHT(!stage.window->changed());
    OUGHT(!stdfs::exists(series.path / "Season 01" / "Dark S01E01.nfo"));

    window = listed(loop, stage);

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    OUGHT(pressed(stage, talcite::ui::Code::enter));

    std::vector<talcite::ui::Field*> fields;

    gathered(*window, fields);

    OUGHT(fields.size() == 1);

    if (fields.empty()) return;

    fields.front()->text("Typed");

    clicked(*window, "Cancel");

    OUGHT(stage.modals->current() != window);

    if (stage.modals->current() == window) return;

    clicked(*stage.modals->current(), "Yes");

    OUGHT(stage.modals->current() == stage.window.get());

    window = listed(loop, stage);

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    clicked(*window, "Cancel");

    OUGHT(stage.modals->current() == stage.window.get());

    window = listed(loop, stage);

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    clicked(*window, "Write");

    OUGHT(stage.modals->current() == stage.window.get());
    OUGHT(!stage.window->changed());
}

// A series folder without episodes says so, and its window has nothing to change.
TRIAL("Episodes: a series folder without episodes says so") {
    talcite::Loop loop;

    const Tree tree{"twa-odcinki-pusty"};

    Item series;

    series.card.identity.kind = Kind::series;
    series.card.identity.title = "Pusty";
    series.path = tree.root / "Pusty";
    series.nfo = series.path / "tvshow.nfo";

    std::error_code why;

    stdfs::create_directories(series.path / "Season 01", why);

    Stage stage{series, shelved(tree), std::nullopt};

    twa::ui::EpisodesDialog* window = listed(loop, stage);

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    OUGHT(anywhere(stage.seen(), "This series folder holds no episodes."));

    OUGHT(pressed(stage, talcite::ui::Code::enter));
    OUGHT(stage.modals->current() == window);
    OUGHT(fielded(*window) == 0);
}

// In every language the card keeps its buttons whole at 80 columns, with all of them there: Write,
// Search the web, the picture from a file and Cancel, for a film and for an album; for a series,
// Episodes in place of the picture.
TRIAL("Card: the buttons fit in 80 columns in every language") {
    talcite::Loop loop;

    std::vector<std::string> tongues;
    std::error_code why;

    for (const auto& file : stdfs::directory_iterator{stdfs::path{__FILE__}.parent_path().parent_path() / "lang", why})
        if (file.path().extension() == ".json") tongues.push_back(talcite::fs::to_string(file.path().stem()));

    OUGHT(tongues.size() >= 14);

    const Tree tree{"twa-karta-przyciski"};
    const auto source = std::make_shared<Detailing>();

    Item album;

    album.card.identity.kind = Kind::album;
    album.card.identity.title = "Nagrania";
    album.card.identity.by = "Czesław Niemen";
    album.path = tree.root / talcite::fs::from_string("Czesław Niemen") / "Nagrania";
    album.nfo = album.path / "album.nfo";

    stdfs::create_directories(album.path, why);

    for (const std::string& code : tongues) {
        std::optional<Bundled> tongue;

        if (code != "en-US") tongue.emplace(code);

        SAME(outcome(loop, twa::Lang::instance().read(code)), std::string{});

        const twa::Lang& said = twa::Lang::instance();

        for (const Item& one : {filmed(tree), album, seriesed(tree)}) {
            const Kind kind = one.card.identity.kind;

            Stage stage{one, shelved(tree), searched(source), images()};

            const talcite::Snapshot shown = stage.render({{0, 0}, {80, 24}});

            std::vector<std::string> wanted{said.get("card", "write", "text"), said.get("card", "online", "text"),
                                            said.get("dialog", "cancel", "text")};

            if (kind == Kind::movie) wanted.push_back(said.get("card", "posterfile", "text"));
            if (kind == Kind::album) wanted.push_back(said.get("card", "coverfile", "text"));
            if (kind == Kind::series) wanted.push_back(said.get("card", "episodes", "text"));

            for (const std::string& each : wanted)
                if (!anywhere(shown, each)) ::tal::testing::fell(__FILE__, __LINE__, code + ": does not fit: " + each);

            Stage describing{one, shelved(tree), searched(source), images(), twa::ui::CardDialog::Purpose::describing};

            const talcite::Snapshot described = describing.render({{0, 0}, {80, 24}});

            for (const std::string& each : {said.get("card", "use", "text"), said.get("card", "online", "text"),
                                            said.get("dialog", "cancel", "text")})
                if (!anywhere(described, each))
                    ::tal::testing::fell(__FILE__, __LINE__, code + ": does not fit when describing: " + each);
        }
    }

    SAME(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}
