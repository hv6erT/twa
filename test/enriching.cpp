#include "twa/carddialog.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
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
#include "talcite/loop.hpp"
#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "talcite/seam.hpp"
#include "talcite/tls.hpp"
#include "talcite/view.hpp"
#include "twa/candidatesdialog.hpp"
#include "twa/card.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/panels.hpp"
#include "twa/settings.hpp"
#include "twa/plan.hpp"
#include "twa/shelf.hpp"
#include "twa/source.hpp"

#include "talcite/tick.hpp"
#include "image.hpp"
#include "proving.hpp"
#include "stage.hpp"
#include "xml.hpp"

// Karta: „Szukaj w sieci" (L6c2b) — kandydaci dla tytułu i roku z pól, wybór wpisuje opis ze źródła
// do pól, a na dysk idzie dopiero „Write". Na atrapie źródła.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

// Katalog tymczasowy na pozycję i jej NFO, świeży przy każdej próbie.
struct Tree {
    stdfs::path root;

    explicit Tree(const std::string& name) : root(nooked(name)) {}

    [[nodiscard]] std::string slurped(const stdfs::path& where) const {
        std::ifstream input{where, std::ios::binary};

        return std::string{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
    }
};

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

Library shelved(const Tree& tree) { return Library{tree.root, Layout::jellyfin, Realm::film}; }

// Pełna karta kandydata, taka, jaką oddaje `detail`: tytuły, rok, zarys, reżyseria, studia (jedno
// z przecinkiem w nazwie), obsada z miniaturą i identyfikatory.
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

// Atrapa: jeden kandydat na każde pytanie (albo kłopot), szczegóły — pełna karta, a na życzenie
// trzymane do puszczenia albo odmawiane.
class Detailing : public Source {
public:
    explicit Detailing(std::optional<SourceTrouble::Why> trouble = std::nullopt) : trouble_(trouble) {}

    [[nodiscard]] std::string_view name() const override { return "TMDB"; }

    [[nodiscard]] std::string_view id() const override { return "tmdb"; }

    [[nodiscard]] bool suits(Kind) const override { return true; }

    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity wanted, Tongue tongue) override {
        {
            const std::lock_guard<std::mutex> held{guard_};

            asked_.push_back(wanted);
            language_ = tongue.language;
        }

        return talcite::Promise<std::vector<Candidate>>{[trouble = trouble_, posted = posted, refusing = refusing](auto resolve,
                                                                                                           auto reject) {
            if (refusing) {
                reject(std::make_exception_ptr(talcite::net::TlsTrouble{*refusing, "Uścisk odrzucony.", "api.themoviedb.org"}));

                return;
            }

            if (trouble) {
                reject(std::make_exception_ptr(SourceTrouble{*trouble, "Atrapa odmawia."}));

                return;
            }

            Candidate one = heat();

            one.poster = posted;

            resolve(std::vector<Candidate>{one});
        }};
    }

    [[nodiscard]] talcite::Promise<Card> detail(Candidate, Tongue) override {
        details.fetch_add(1);

        return talcite::Promise<Card>{[this](auto resolve, auto reject) {
            if (failing.load()) {
                reject(std::make_exception_ptr(SourceTrouble{SourceTrouble::Why::broken, "Atrapa nie odpowiada."}));

                return;
            }

            const std::lock_guard<std::mutex> held{guard_};

            if (holding.load()) {
                held_.push_back([resolve, made = given ? *given : detailed_card()] { resolve(made); });

                return;
            }

            resolve(given ? *given : detailed_card());
        }};
    }

    // Plakat: bajty z `picture`, a bez nich — odmowa.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        posters.fetch_add(1);

        return talcite::Promise<talcite::Bytes>{[this](auto resolve, auto reject) {
            const std::lock_guard<std::mutex> held{guard_};

            if (unposted) {
                reject(std::make_exception_ptr(talcite::net::TlsTrouble{*unposted, "Uścisk odrzucony.", "image.tmdb.org"}));

                return;
            }

            if (!picture) {
                reject(std::make_exception_ptr(SourceTrouble{SourceTrouble::Why::broken, "Atrapa nie ma plakatu."}));

                return;
            }

            resolve(*picture);
        }};
    }

    [[nodiscard]] std::vector<Identity> asked() const {
        const std::lock_guard<std::mutex> held{guard_};

        return asked_;
    }

    [[nodiscard]] std::string language() const {
        const std::lock_guard<std::mutex> held{guard_};

        return language_;
    }

    [[nodiscard]] std::size_t parked() const {
        const std::lock_guard<std::mutex> held{guard_};

        return held_.size();
    }

    void released() {
        std::vector<std::function<void()>> going;

        {
            const std::lock_guard<std::mutex> held{guard_};

            going.swap(held_);
        }

        for (auto& one : going) one();
    }

    std::optional<Card> given;
    std::atomic<int> details{0};
    std::atomic<bool> holding{false};
    std::atomic<bool> failing{false};
    std::atomic<int> posters{0};
    std::optional<talcite::Bytes> picture;
    std::string posted;

    // Odmowa uścisku TLS z powodem — przy szukaniu i przy plakacie, jak od przejściówki.
    std::optional<talcite::net::TlsTrouble::Why> refusing;
    std::optional<talcite::net::TlsTrouble::Why> unposted;

private:
    std::optional<SourceTrouble::Why> trouble_;

    mutable std::mutex guard_;
    std::vector<Identity> asked_;
    std::string language_;
    std::vector<std::function<void()>> held_;
};

Search searched(const std::shared_ptr<Source>& one) {
    Search made;

    if (one) made.sources.push_back(talcite::Seam<Source>{one});

    made.tongue = Tongue{"pl-PL", "en-US"};

    return made;
}

struct Stage : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    std::shared_ptr<twa::ui::CardDialog> window;

    Stage(Item item, Library on, std::optional<Search> search, talcite::Seam<talcite::ImageProvider> images = {})
        : window(std::make_shared<twa::ui::CardDialog>(std::move(item), std::move(on),
                                                       twa::codecs::Xml{talcite::adapters::pugixml::codec()},
                                                       std::move(search), std::move(images))) {
        children().add(modals);
        (void)render({{0, 0}, {100, 30}});
        modals->open(window);
        (void)render({{0, 0}, {100, 30}});
    }

    [[nodiscard]] talcite::View seen() { return render({{0, 0}, {100, 30}}); }
};

template <typename T>
void gathered(talcite::ui::Node& under, std::vector<T*>& into) {
    if (auto* mine = dynamic_cast<T*>(&under); mine != nullptr) into.push_back(mine);

    for (std::size_t at = 0; at < under.children().many(); ++at) gathered<T>(*under.children()[at], into);
}

talcite::ui::Button* button(talcite::ui::Node& under, const std::string& text) {
    std::vector<talcite::ui::Button*> all;

    gathered(under, all);

    for (talcite::ui::Button* one : all)
        if (one->text() == text) return one;

    return nullptr;
}

// Naciśnięcie przycisku okna, które okno zamyka — okno trzymamy na czas naciśnięcia.
void clicked(talcite::ui::Node& window, const std::string& text) {
    const auto kept = window.shared_from_this();

    button(window, text)->pick();
}

// „Search the web" i czekanie na okno kandydatów.
twa::ui::CandidatesDialog* candidates(talcite::Loop& loop, Stage& stage) {
    clicked(*stage.window, "Search the web");

    if (!awaited(loop, [&stage] { return dynamic_cast<twa::ui::CandidatesDialog*>(stage.modals->current()) != nullptr; }))
        return nullptr;

    return dynamic_cast<twa::ui::CandidatesDialog*>(stage.modals->current());
}

}

// Bez źródeł przycisku nie ma: szukanie bez źródeł nie miałoby kogo pytać.
TRIAL("Karta: bez źródeł nie ma szukania w sieci") {
    const Tree tree{"twa-karta-bez-sieci"};

    Stage bare{filmed(tree), shelved(tree), std::nullopt};

    ought(button(*bare.window, "Search the web") == nullptr);

    Stage empty{filmed(tree), shelved(tree), searched({})};

    ought(button(*empty.window, "Search the web") == nullptr);
    ought(!anywhere(empty.seen(), "Search the web"));
}

// „Search the web" pyta źródło tytułem i rokiem z pól, okno kandydatów staje nad kartą, a wybór
// wpisuje opis kandydata do pól: tytuł i rok do tożsamości, cechy do ich pól; cecha, której
// kandydat nie ma, zostaje. Wartości idą do karty takie, jakie przyszły — studio z przecinkiem
// w nazwie zostaje jednym studiem, miniatura aktora zostaje. Pod wierszem stanu stoi, skąd opis.
TRIAL("Karta: szukanie w sieci wpisuje opis kandydata do pól") {
    talcite::Loop loop;

    const Tree tree{"twa-karta-sieci"};
    const auto source = std::make_shared<Detailing>();

    // Rok w karcie o jeden obok — rok z sieci ma go poprawić.
    Item film = filmed(tree);

    film.card.identity.years = {1996, std::nullopt};

    Stage stage{film, shelved(tree), searched(source)};

    ought(anywhere(stage.seen(), "Search the web"));

    twa::ui::CandidatesDialog* window = candidates(loop, stage);

    ought(window != nullptr);

    const std::vector<Identity> asked = source->asked();

    same(asked.size(), std::size_t{1});
    same(asked.front().title, std::string{"Heat"});
    same(asked.front().years.from, std::optional<int>{1996});

    // Szczegóły kandydata pod kursorem przychodzą w oknie kandydatów; wybór bierze je stamtąd.
    ought(awaited(loop, [&stage] { return anywhere(stage.seen(), "Michael Mann"); }));
    ought(pressed(stage, talcite::ui::Code::enter));

    ought(awaited(loop, [&stage] { return stage.window->whence().find("TMDB") != std::string::npos; }));
    same(source->details.load(), 1);
    same(stage.window->status(), std::string{"Description ready — “Write” saves it."});
    same(stage.window->whence(), std::string{"Sources: TMDB"});

    const Card got = stage.window->value();

    same(got.identity.title, std::string{"Gorączka"});
    same(got.identity.years.from, std::optional<int>{1995});
    same(*got.description.get<std::string>(Trait::original), std::string{"Heat"});
    same(*got.description.get<std::string>(Trait::outline), std::string{"Nowy zarys."});
    same(*got.description.get<std::string>(Trait::rated), std::string{"R"});
    same(*got.description.get<std::vector<std::string>>(Trait::director), std::vector<std::string>{"Michael Mann"});
    same(*got.description.get<std::vector<std::string>>(Trait::studio),
         (std::vector<std::string>{"Warner Bros., Inc.", "Forward Pass"}));
    same(got.description.get<std::vector<Actor>>(Trait::cast)->front().thumb, std::string{"https://obraz/pacino.jpg"});
    using Ids = std::map<std::string, std::string>;

    same(got.description.get<Ids>(Trait::ids)->at("imdb"), std::string{"tt0113277"});
    same(*got.description.get<std::chrono::minutes>(Trait::runtime), std::chrono::minutes{170});

    // Nic na dysku, dopóki człowiek nie każe.
    ought(!stdfs::exists(tree.root / "Heat (1995)" / "movie.nfo"));
}

// Wybór, zanim szczegóły doszły do okna kandydatów: karta pobiera opis sama i mówi, że pobiera.
TRIAL("Karta: wybór przed szczegółami — karta pobiera opis sama") {
    talcite::Loop loop;

    const Tree tree{"twa-karta-sieci-czeka"};
    const auto source = std::make_shared<Detailing>();

    source->holding.store(true);

    Stage stage{filmed(tree), shelved(tree), searched(source)};

    twa::ui::CandidatesDialog* window = candidates(loop, stage);

    ought(window != nullptr);

    clicked(*window, "Pick");

    ought(stage.modals->current() == stage.window.get());
    ought(stage.window->status().find("Fetching the description") != std::string::npos);

    ought(awaited(loop, [&source] { return source->parked() == 2; }));

    source->released();

    ought(awaited(loop, [&stage] { return stage.window->whence().find("TMDB") != std::string::npos; }));
    same(stage.window->value().identity.title, std::string{"Gorączka"});
}

// Kłopoty: odmowa szukania mówi się w wierszu stanu karty, bez okna kandydatów; odmowa szczegółów po
// wyborze też. „None of them" zostawia pola, jakie były.
TRIAL("Karta: odmowa źródła w wierszu stanu, żaden z nich nic nie zmienia") {
    talcite::Loop loop;

    const Tree tree{"twa-karta-sieci-klopot"};

    {
        Stage stage{filmed(tree), shelved(tree), searched(std::make_shared<Detailing>(SourceTrouble::Why::keyless))};

        clicked(*stage.window, "Search the web");

        ought(awaited(loop, [&stage] { return stage.window->status().find("needs a key") != std::string::npos; }));
        ought(stage.modals->current() == stage.window.get());
    }

    {
        const auto source = std::make_shared<Detailing>();

        source->failing.store(true);
        source->holding.store(true);

        Stage stage{filmed(tree), shelved(tree), searched(source)};

        twa::ui::CandidatesDialog* window = candidates(loop, stage);

        ought(window != nullptr);

        clicked(*window, "Pick");

        ought(awaited(loop, [&stage] { return stage.window->status().find("does not answer") != std::string::npos; }));
        same(stage.window->value().identity.title, std::string{"Heat"});
    }

    Stage stage{filmed(tree), shelved(tree), searched(std::make_shared<Detailing>())};

    twa::ui::CandidatesDialog* window = candidates(loop, stage);

    ought(window != nullptr);

    clicked(*window, "None of them");

    settled(loop, 10);

    const Card got = stage.window->value();

    same(got.identity.title, std::string{"Heat"});
    same(*got.description.get<std::string>(Trait::outline), std::string{"Stary zarys."});
    ought(stage.window->whence().find("TMDB") == std::string::npos);
}

// Opis z sieci idzie na dysk dopiero przez „Write" — i wtedy w całości, z tytułem z sieci.
TRIAL("Karta: opis z sieci zapisuje Write") {
    talcite::Loop loop;

    const Tree tree{"twa-karta-sieci-zapis"};

    Stage stage{filmed(tree), shelved(tree), searched(std::make_shared<Detailing>())};

    twa::ui::CandidatesDialog* window = candidates(loop, stage);

    ought(window != nullptr);
    ought(awaited(loop, [&stage] { return anywhere(stage.seen(), "Michael Mann"); }));
    ought(pressed(stage, talcite::ui::Code::enter));
    ought(awaited(loop, [&stage] { return stage.window->whence().find("TMDB") != std::string::npos; }));

    clicked(*stage.window, "Write");

    ought(awaited(loop, [&stage] { return !stage.window->busy(); }));

    const std::string written = tree.slurped(tree.root / "Heat (1995)" / "movie.nfo");

    ought(written.find("Gorączka") != std::string::npos);
    ought(written.find("Michael Mann") != std::string::npos);
    ought(written.find("Warner Bros., Inc.") != std::string::npos);
}

// Ekran daje karcie szukanie z bieżących ustawień, gdy ma źródła — bez nich karta jest bez przycisku.
TRIAL("Karta: ekran ze źródłami daje karcie szukanie w sieci w języku z ustawień") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-karta-sieci-ekran");

    std::error_code why;

    stdfs::create_directories(where / "Heat (1995)", why);

    std::ofstream{where / "Heat (1995)" / "Heat (1995).mkv"} << "x";

    founded(Library{where, Layout::jellyfin, Realm::film}, twa::codecs::json()).await();

    settings.set("metadata", "language", std::string{"de-DE"});

    const auto source = std::make_shared<Detailing>();

    for (const bool sourced : {false, true}) {
        std::vector<talcite::Seam<Source>> sources;

        if (sourced) sources.push_back(talcite::Seam<Source>{source});

        twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sources};

        one.visit(one.left(), where);

        ought(awaited(loop, [&one, &where] { return one.left()->where() == where && !one.left()->entries().empty(); }));

        (void)one.render({{0, 0}, {100, 30}});

        for (std::size_t at = 0; at < one.left()->entries().size(); ++at)
            if (one.left()->entries()[at].where.filename() == "Heat (1995)") one.left()->table()->which(at);

        ought(pressed(one, U'c', talcite::ui::Mods{.alt = true}));

        auto* card = dynamic_cast<twa::ui::CardDialog*>(one.modals()->current());

        ought(card != nullptr);
        same(button(*card, "Search the web") != nullptr, sourced);

        if (!sourced) continue;

        clicked(*card, "Search the web");

        ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::CandidatesDialog*>(one.modals()->current()) != nullptr; }));
        ought(!source->asked().empty());
        same(source->language(), std::string{"de-DE"});
    }
}

// Cecha tak/nie z kandydata staje w wyborze — tu składanka albumu.
TRIAL("Karta: cecha tak/nie z kandydata staje w wyborze") {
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

    ought(!stage.window->value().description.has(Trait::compilation));

    twa::ui::CandidatesDialog* window = candidates(loop, stage);

    ought(window != nullptr);
    ought(awaited(loop, [&source] { return source->details.load() == 1; }));
    ought(awaited(loop, [&stage] { return !anywhere(stage.seen(), "Fetching"); }));
    ought(pressed(stage, talcite::ui::Code::enter));
    ought(awaited(loop, [&stage] { return stage.window->whence().find("TMDB") != std::string::npos; }));

    const Card got = stage.window->value();
    const bool* flag = got.description.get<bool>(Trait::compilation);

    ought(flag != nullptr && *flag);
}

// Szukanie bierze tytuł i rok z pól, a nie z karty z otwarcia — człowiek mógł je poprawić. Drugie
// naciśnięcie w trakcie szukania nie pyta drugi raz.
TRIAL("Karta: szukanie bierze tytuł i rok z pól, raz na naciśnięcie") {
    talcite::Loop loop;

    const Tree tree{"twa-karta-sieci-pola"};
    const auto source = std::make_shared<Detailing>();

    Stage stage{filmed(tree), shelved(tree), searched(source)};

    // Ognisko przy otwarciu stoi w polu tytułu.
    for (int one = 0; one < 4; ++one) ought(pressed(stage, talcite::ui::Code::backspace));

    typed(stage, "Gorączka");

    ought(pressed(stage, talcite::ui::Code::tab));

    for (int one = 0; one < 4; ++one) ought(pressed(stage, talcite::ui::Code::backspace));

    typed(stage, "1994");

    clicked(*stage.window, "Search the web");
    clicked(*stage.window, "Search the web");

    ought(awaited(loop, [&stage] { return dynamic_cast<twa::ui::CandidatesDialog*>(stage.modals->current()) != nullptr; }));

    settled(loop, 10);

    const std::vector<Identity> asked = source->asked();

    same(asked.size(), std::size_t{1});
    same(asked.front().title, std::string{"Gorączka"});
    same(asked.front().years.from, std::optional<int>{1994});
}

namespace {

// PNG 20×8 — ten sam co logo w próbach okna „O programie".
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

std::string spelled(const talcite::Bytes& got) { return std::string(reinterpret_cast<const char*>(got.data()), got.size()); }

talcite::Seam<talcite::ImageProvider> images() {
    return talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()};
}

talcite::ui::Tick* tick(talcite::ui::Node& under, const std::string& text) {
    std::vector<talcite::ui::Tick*> all;

    gathered(under, all);

    for (talcite::ui::Tick* one : all)
        if (one->text() == text) return one;

    return nullptr;
}

// Wybór kandydata w oknie kandydatów i czekanie, aż opis stanie w polach.
void picked(talcite::Loop& loop, Stage& stage) {
    ought(candidates(loop, stage) != nullptr);
    ought(awaited(loop, [&stage] { return anywhere(stage.seen(), "Michael Mann"); }));
    ought(pressed(stage, talcite::ui::Code::enter));
    ought(awaited(loop, [&stage] { return stage.window->whence().find("TMDB") != std::string::npos; }));
}

}

// **Plakat z karty** (L7): pole „Fetch the poster" staje w oknie, gdy karta szuka w sieci, a okno ma
// dekoder, przy wyborze kandydata z plakatem — zaznaczone. „Write" zapisuje NFO, a po nim plakat
// sprawdzony tak jak w planie — w katalogu filmu jako `poster` z rozszerzeniem z bajtów.
TRIAL("Karta: plakat kandydata idzie obok NFO") {
    talcite::Loop loop;

    const Tree tree{"twa-karta-plakat"};
    const auto source = std::make_shared<Detailing>();

    source->posted = "https://obraz/heat.jpg";
    source->picture = picture();

    Stage stage{filmed(tree), shelved(tree), searched(source), images()};

    ought(tick(*stage.window, "Fetch the poster") == nullptr);

    // Okno kandydatów z karty dostaje jej dekoder, więc ma przycisk plakatu (U2).
    ought(candidates(loop, stage) != nullptr);
    ought(button(*stage.modals->current(), "Poster") != nullptr);
    ought(awaited(loop, [&stage] { return anywhere(stage.seen(), "Michael Mann"); }));
    ought(pressed(stage, talcite::ui::Code::enter));
    ought(awaited(loop, [&stage] { return stage.window->whence().find("TMDB") != std::string::npos; }));

    talcite::ui::Tick* poster = tick(*stage.window, "Fetch the poster");

    ought(poster != nullptr);
    ought(poster->enabled());
    ought(poster->ticked());

    clicked(*stage.window, "Write");

    ought(awaited(loop, [&stage] { return !stage.window->busy(); }));
    ought(stage.window->changed());
    same(source->posters.load(), 1);
    ought(tree.slurped(tree.root / "Heat (1995)" / "movie.nfo").find("Gorączka") != std::string::npos);
    same(tree.slurped(tree.root / "Heat (1995)" / "poster.png"), spelled(picture()));
}

// Plakat, który nie przyszedł albo nie jest obrazem: NFO stoi, okno zostaje z powodem, a pole
// plakatu gaśnie — drugi zapis pisze samo NFO. Odznaczone pole nie pobiera nic.
TRIAL("Karta: zły plakat — NFO stoi, okno zostaje, drugi zapis bez plakatu") {
    talcite::Loop loop;

    const Tree tree{"twa-karta-plakat-zly"};
    const auto source = std::make_shared<Detailing>();

    // Początek jak PNG, dalej już nie — rodzaj rozpoznaje się po całym przedrostku.
    source->posted = "https://obraz/heat.jpg";
    source->picture = talcite::bytes("\x89PNX to nie obraz");

    Stage stage{filmed(tree), shelved(tree), searched(source), images()};

    picked(loop, stage);

    clicked(*stage.window, "Write");

    ought(awaited(loop, [&stage] { return !stage.window->busy(); }));
    ought(stage.modals->current() == stage.window.get());
    ought(stage.window->changed());
    ought(stage.window->status().find("The NFO is written, the poster is not") != std::string::npos);
    ought(stage.window->status().find("neither JPEG nor PNG") != std::string::npos);
    ought(!tick(*stage.window, "Fetch the poster")->ticked());
    ought(tree.slurped(tree.root / "Heat (1995)" / "movie.nfo").find("Gorączka") != std::string::npos);

    std::error_code why;

    ought(!stdfs::exists(tree.root / "Heat (1995)" / "poster.jpg", why));

    clicked(*stage.window, "Write");

    ought(awaited(loop, [&stage] { return stage.modals->current() != stage.window.get(); }));
    same(source->posters.load(), 1);
}

// Kandydat bez plakatu, okno bez dekodera i karta bez źródeł — pola nie ma.
TRIAL("Karta: bez plakatu u kandydata, bez dekodera i bez źródeł pola nie ma") {
    talcite::Loop loop;

    const Tree tree{"twa-karta-plakat-brak"};
    const auto source = std::make_shared<Detailing>();

    source->picture = picture();

    Stage stage{filmed(tree), shelved(tree), searched(source), images()};

    picked(loop, stage);

    ought(tick(*stage.window, "Fetch the poster") == nullptr);

    clicked(*stage.window, "Write");

    ought(awaited(loop, [&stage] { return !stage.window->busy(); }));
    same(source->posters.load(), 0);

    Stage blind{filmed(tree), shelved(tree), searched(source)};

    ought(tick(*blind.window, "Fetch the poster") == nullptr);

    Stage offline{filmed(tree), shelved(tree), std::nullopt, images()};

    ought(tick(*offline.window, "Fetch the poster") == nullptr);
}

// Gdzie plakat staje: film luzem — obok wideo, pod jego nazwą z przyrostkiem układu; plakat, który
// już jest, w tym samym rodzaju — na jego miejscu.
TRIAL("Karta: plakat filmu luzem obok wideo, istniejący zastąpiony") {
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

        ought(awaited(loop, [&stage] { return !stage.window->busy(); }));
        same(tree.slurped(tree.root / "Heat.1995-poster.png"), spelled(picture()));
    }

    // Plakat innego rodzaju zostaje, a nowy staje obok pod swoim rozszerzeniem.
    {
        Item other = filmed(tree);

        other.poster = other.path / "poster.jpg";

        std::ofstream{other.poster} << "jpeg";

        Stage stage{other, shelved(tree), searched(source), images()};

        picked(loop, stage);

        clicked(*stage.window, "Write");

        ought(awaited(loop, [&stage] { return !stage.window->busy(); }));
        same(tree.slurped(other.poster), std::string{"jpeg"});
        same(tree.slurped(other.path / "poster.png"), spelled(picture()));
    }

    Item boxed = filmed(tree);

    boxed.poster = boxed.path / "folder.png";

    std::ofstream{boxed.poster} << "stary";

    Stage stage{boxed, shelved(tree), searched(source), images()};

    picked(loop, stage);

    clicked(*stage.window, "Write");

    ought(awaited(loop, [&stage] { return !stage.window->busy(); }));
    same(tree.slurped(boxed.poster), spelled(picture()));

    same(tree.slurped(boxed.path / "poster.png"), spelled(picture()));
}

namespace {

// Atrapa MusicBrainz z Cover Art Archive w jednym: kandydat albumu bez adresu plakatu, a obraz dla
// każdej karty albumu (`pictures`) — tak jak okładki przychodzą od archiwum po numerze grupy wydań.
class Sleeved : public Source {
public:
    [[nodiscard]] std::string_view name() const override { return "MusicBrainz"; }

    [[nodiscard]] std::string_view id() const override { return "musicbrainz"; }

    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::album; }

    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        return talcite::Promise<std::vector<Candidate>>{[](auto resolve, auto) {
            Candidate one;

            one.source = "musicbrainz";
            one.id = "f2026101";
            one.card.identity.kind = Kind::album;
            one.card.identity.title = "The Wall";
            one.card.identity.by = "Pink Floyd";
            one.card.identity.years = {1979, std::nullopt};
            one.card.description.set(Trait::genre, Value{std::vector<std::string>{"Progressive Rock"}});
            one.card.description.set(Trait::ids, Value{std::map<std::string, std::string>{{"musicbrainzreleasegroup", "f2026101"}}});

            resolve(std::vector<Candidate>{one});
        }};
    }

    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        return talcite::Promise<Card>{[card = one.card](auto resolve, auto) { resolve(card); }};
    }

    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        posters.fetch_add(1);

        return talcite::Promise<talcite::Bytes>{[](auto resolve, auto) { resolve(picture()); }};
    }

    [[nodiscard]] bool pictures(const Card& one) const override { return one.identity.kind == Kind::album; }

    std::atomic<int> posters{0};
};

}

// **Okładka z karty albumu** (L12d): kandydat albumu nie ma adresu plakatu, ale źródło obrazów zna
// jego kartę — pole „Fetch the cover" staje w oknie, a „Write" kładzie okładkę w katalogu albumu jako
// `folder`, obok `album.nfo`.
TRIAL("Karta: okładka albumu bez adresu idzie od źródła obrazów jako folder") {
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

    ought(tick(*stage.window, "Fetch the cover") == nullptr);
    ought(candidates(loop, stage) != nullptr);
    ought(awaited(loop, [&stage] { return anywhere(stage.seen(), "Sources: MusicBrainz"); }));

    // Podgląd w oknie kandydatów bierze okładkę od tego samego źródła obrazów.
    clicked(*stage.modals->current(), "Poster");

    ought(awaited(loop, [&source] { return source->posters.load() == 1; }));
    ought(!anywhere(stage.seen(), "This candidate has no poster."));
    ought(pressed(stage, talcite::ui::Code::enter));
    ought(awaited(loop, [&stage] { return stage.window->whence().find("MusicBrainz") != std::string::npos; }));

    talcite::ui::Tick* cover = tick(*stage.window, "Fetch the cover");

    ought(cover != nullptr);

    if (cover == nullptr) return;

    ought(cover->enabled());
    ought(cover->ticked());

    clicked(*stage.window, "Write");

    ought(awaited(loop, [&stage] { return !stage.window->busy(); }));
    same(source->posters.load(), 2);
    ought(tree.slurped(album.path / "album.nfo").find("Pink Floyd") != std::string::npos);
    same(tree.slurped(album.path / "folder.png"), spelled(picture()));
}

// Odmowa uścisku TLS z powodem mówi się zdaniem o serwerze, po nazwie: przy szukaniu w wierszu stanu
// karty (kłopot przechodzi przez szukanie we wszystkich źródłach nietknięty) i przy plakacie po NFO.
// Uścisk bez powodu to zwykłe „źródło nie odpowiada".
TRIAL("Karta: odmowa uścisku TLS mówi o serwerze po nazwie") {
    talcite::Loop loop;

    const Tree tree{"twa-karta-uscisk"};

    {
        const auto source = std::make_shared<Detailing>();

        source->refusing = talcite::net::TlsTrouble::Why::untrusted;

        Stage stage{filmed(tree), shelved(tree), searched(source)};

        clicked(*stage.window, "Search the web");

        ought(awaited(loop, [&stage] {
            return stage.window->status().find("does not trust the issuer of the certificate of api.themoviedb.org") !=
                   std::string::npos;
        }));
    }

    {
        const auto source = std::make_shared<Detailing>();

        source->refusing = talcite::net::TlsTrouble::Why::other;

        Stage stage{filmed(tree), shelved(tree), searched(source)};

        clicked(*stage.window, "Search the web");

        ought(awaited(loop, [&stage] { return stage.window->status().find("does not answer") != std::string::npos; }));
    }

    const auto source = std::make_shared<Detailing>();

    source->posted = "https://obraz/heat.jpg";
    source->unposted = talcite::net::TlsTrouble::Why::expired;

    Stage stage{filmed(tree), shelved(tree), searched(source), images()};

    picked(loop, stage);

    clicked(*stage.window, "Write");

    ought(awaited(loop, [&stage] { return !stage.window->busy(); }));
    ought(stage.window->status().find("The NFO is written, the poster is not") != std::string::npos);
    ought(stage.window->status().find("The certificate of image.tmdb.org has expired or is not valid yet") !=
          std::string::npos);
}
