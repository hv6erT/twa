#include "twa/candidatesdialog.hpp"

#include <algorithm>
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
#include <utility>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/bytes.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/image.hpp"
#include "talcite/loop.hpp"
#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "talcite/seam.hpp"
#include "talcite/tls.hpp"
#include "twa/codecs.hpp"
#include "twa/panels.hpp"
#include "twa/plan.hpp"
#include "twa/plandialog.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"
#include "twa/source.hpp"

#include "image.hpp"

#include "proving.hpp"
#include "stage.hpp"
#include "xml.hpp"

// Wybór kandydata (L6c2a): okno kandydatów ze szczegółami pobieranymi dla kursora i szukaniem ręcznym,
// Enter w oknie planu i wybory człowieka w pamięci dopasowania — na atrapie źródła.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

Candidate movie(std::string title, std::optional<int> year, std::string id, std::string original = {}) {
    Candidate made;

    made.source = "tmdb";
    made.id = std::move(id);
    made.card.identity.title = std::move(title);
    made.card.identity.years.from = year;

    if (!original.empty()) made.card.description.set(Trait::original, original);

    return made;
}

// Atrapa: szukanie oddaje listę z tabeli po tytule (albo kłopot), szczegóły — kartę z reżyserem,
// czasem i zarysem, i liczy, ile razy o nie pytano. Szczegóły trzymają atrapę przy życiu, bo
// wątek puli może je kończyć już po próbie, która o nie nie czekała.
class Listed : public Source, public std::enable_shared_from_this<Listed> {
public:
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::Promise<talcite::Bytes>{
            [](auto, auto reject) { reject(std::make_exception_ptr(std::runtime_error{"No posters here."})); }};
    }

    explicit Listed(std::map<std::string, std::vector<Candidate>> answers,
                    std::optional<SourceTrouble::Why> trouble = std::nullopt)
        : answers_(std::move(answers)), trouble_(trouble) {}

    [[nodiscard]] std::string_view name() const override { return "TMDB"; }

    [[nodiscard]] std::string_view id() const override { return "tmdb"; }

    [[nodiscard]] bool suits(Kind) const override { return true; }

    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity wanted, Tongue) override {
        {
            const std::lock_guard<std::mutex> held{guard_};

            asked_.push_back(wanted);
        }

        const auto found = answers_.find(wanted.title);
        std::vector<Candidate> given = found == answers_.end() ? std::vector<Candidate>{} : found->second;

        return talcite::Promise<std::vector<Candidate>>{[given, trouble = trouble_](auto resolve, auto reject) {
            if (trouble) {
                reject(std::make_exception_ptr(SourceTrouble{*trouble, "Atrapa odmawia."}));

                return;
            }

            resolve(given);
        }};
    }

    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        details.fetch_add(1);

        return talcite::Promise<Card>{[self = shared_from_this(), one](auto resolve, auto) {
            Card made = one.card;

            made.description.set(Trait::director, std::vector<std::string>{"Reżyser " + one.id});
            made.description.set(Trait::runtime, std::chrono::minutes{100 + std::stoi(one.id) % 50});
            made.description.set(Trait::outline, std::string{"Zarys " + one.id + "."});

            {
                const std::lock_guard<std::mutex> held{self->guard_};

                if (self->holding) {
                    self->held_.push_back([resolve, made] { resolve(made); });

                    return;
                }
            }

            resolve(made);
        }};
    }

    // Szczegóły trzymane do puszczenia — żeby odpowiedź przyszła, gdy kursor stoi już gdzie indziej.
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

    std::atomic<bool> holding{false};

    [[nodiscard]] std::vector<Identity> asked() const {
        const std::lock_guard<std::mutex> held{guard_};

        return asked_;
    }

    std::atomic<int> details{0};

private:
    std::map<std::string, std::vector<Candidate>> answers_;
    std::optional<SourceTrouble::Why> trouble_;

    mutable std::mutex guard_;
    std::vector<Identity> asked_;
    std::vector<std::function<void()>> held_;
};

Search searched(const std::shared_ptr<Source>& one) {
    Search made;

    if (one) made.sources.push_back(talcite::Seam<Source>{one});

    made.tongue = Tongue{"pl-PL", "en-US"};

    return made;
}

Identity identity(std::string title, std::optional<int> year = std::nullopt) {
    Identity made;

    made.kind = Kind::movie;
    made.title = std::move(title);
    made.years.from = year;

    return made;
}

std::vector<Ranked> scored(std::vector<Candidate> given) {
    Recognition ours;

    ours.identity = identity("Solaris", 2002);

    return ranked(ours, std::move(given));
}

std::vector<Candidate> solarises() { return {movie("Solaris", 1972, "593", "Солярис"), movie("Solaris", 2002, "2103")}; }

struct Stage : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();

    Stage() {
        children().add(modals);
        (void)render({{0, 0}, {100, 30}});
    }

    [[nodiscard]] talcite::View seen() { return render({{0, 0}, {100, 30}}); }
};

talcite::ui::Button* button(talcite::ui::Node& under, const std::string& text) {
    if (auto* mine = dynamic_cast<talcite::ui::Button*>(&under); mine != nullptr && mine->text() == text) return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Button* found = button(*under.children()[at], text); found != nullptr) return found;

    return nullptr;
}

// Naciśnięcie przycisku okna, które okno zamyka: okno trzymamy na czas naciśnięcia, bo inaczej
// zasłona puściłaby je razem z przyciskiem w środku jego własnej obsługi — w programie robi to
// rozdanie klawisza przez korzeń.
void clicked(talcite::ui::Node& window, const std::string& text) {
    const auto kept = window.shared_from_this();

    button(window, text)->pick();
}

bool shows(talcite::Loop& loop, Stage& stage, const std::string& text) {
    return awaited(loop, [&stage, &text] { return anywhere(stage.seen(), text); });
}

// PNG 20×8 — ten sam co logo w próbach okna „O programie".
talcite::Bytes png() {
    constexpr unsigned char raw[] = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x14,
        0x00, 0x00, 0x00, 0x08, 0x08, 0x06, 0x00, 0x00, 0x00, 0xf9, 0x9d, 0xdf, 0xed, 0x00, 0x00, 0x00, 0x16, 0x49, 0x44, 0x41,
        0x54, 0x78, 0xda, 0x63, 0xb0, 0xd9, 0x77, 0xf2, 0x3f, 0x35, 0x31, 0xc3, 0x08, 0x34, 0x70, 0x14, 0x50, 0x0c, 0x00, 0x95,
        0xa6, 0xdc, 0xa1, 0x9f, 0x6d, 0x4f, 0xb7, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};

    talcite::Bytes made;

    for (const unsigned char one : raw) made.push_back(std::byte{one});

    return made;
}

// Czy okno trzyma miniaturę — obraz rysuje się barwami, których korzeń prób nie ma, więc pytamy węzeł.
bool pictured(talcite::ui::Node& under) {
    if (auto* image = dynamic_cast<talcite::ui::Image*>(&under); image != nullptr && image->held()) return true;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (pictured(*under.children()[at])) return true;

    return false;
}

// Atrapa z plakatem: oddaje PNG (albo bajty, które nim nie są) i liczy, ile razy o niego pytano.
class Postered : public Listed {
public:
    Postered() : Listed({}) {}

    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        posters.fetch_add(1);

        return talcite::Promise<talcite::Bytes>{[bytes = bytes, refusing = refusing](auto resolve, auto reject) {
            if (refusing) {
                reject(std::make_exception_ptr(talcite::net::TlsTrouble{*refusing, "Uścisk odrzucony.", "obrazy.test"}));

                return;
            }

            resolve(bytes);
        }};
    }

    std::atomic<int> posters{0};
    talcite::Bytes bytes = png();
    std::optional<talcite::net::TlsTrouble::Why> refusing;
};

}

// Lista mówi tytuł, oryginalny, rok i zgodność; szczegóły kandydata pod kursorem przychodzą
// leniwie — przy otwarciu tylko pierwszego, po zejściu kursorem drugiego — i zostają w pamięci okna,
// więc powrót kursora źródła nie pyta. Enter na liście wybiera, a odpowiedź niesie listę, indeks
// i szczegóły, które zdążyły przyjść.
TRIAL("Kandydaci: lista, szczegóły leniwie dla kursora, Enter wybiera") {
    talcite::Loop loop;

    const auto source = std::make_shared<Listed>(std::map<std::string, std::vector<Candidate>>{});

    Stage stage;

    std::vector<Candidate> given = solarises();

    given.push_back(movie("Stalker", 1979, "1398", "Stalker"));

    const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris", 2002), scored(given),
                                                                     searched(source));

    stage.modals->open(window);

    const talcite::View first = stage.seen();

    ought(anywhere(first, "Candidates: Solaris"));
    ought(anywhere(first, "Солярис"));
    ought(anywhere(first, "2002"));
    ought(anywhere(first, "100%"));

    // Oryginalny równy tytułowi nie powtarza się w kolumnie.
    const std::string stalker = row(first, "Stalker");

    same(stalker.find("Stalker"), stalker.rfind("Stalker"));

    ought(shows(loop, stage, "Directed by Reżyser 2103"));
    ought(anywhere(stage.seen(), "Sources: TMDB"));
    ought(anywhere(stage.seen(), "Zarys 2103."));
    ought(anywhere(stage.seen(), "103 min"));
    same(source->details.load(), 1);

    ought(pressed(stage, talcite::ui::Code::down));
    ought(shows(loop, stage, "Directed by Reżyser 593"));
    same(source->details.load(), 2);

    ought(pressed(stage, talcite::ui::Code::up));
    ought(anywhere(stage.seen(), "Directed by Reżyser 2103"));

    settled(loop, 10);

    same(source->details.load(), 2);

    ought(pressed(stage, talcite::ui::Code::down));
    ought(pressed(stage, talcite::ui::Code::enter));

    ought(stage.modals->current() == nullptr);

    const std::optional<twa::ui::CandidatesDialog::Answer> answer = window->answer();

    ought(answer.has_value());
    ought(answer->kind == twa::ui::CandidatesDialog::Answer::Kind::picked);
    same(answer->chosen, std::size_t{1});
    same(answer->candidates.size(), std::size_t{3});
    same(answer->candidates[1].candidate.id, std::string{"593"});
    ought(answer->detail.has_value());
    same(answer->detail->card.description.get<std::vector<std::string>>(Trait::director)->front(), std::string{"Reżyser 593"});
}

// Szczegóły, które przyjdą, gdy kursor stoi już na innym kandydacie, idą do pamięci okna, a nie na
// ekran — ekran mówi o kandydacie pod kursorem.
TRIAL("Kandydaci: spóźnione szczegóły nie zasłaniają kandydata pod kursorem") {
    talcite::Loop loop;

    const auto source = std::make_shared<Listed>(std::map<std::string, std::vector<Candidate>>{});

    source->holding.store(true);

    Stage stage;

    const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris", 2002), scored(solarises()),
                                                                     searched(source));

    stage.modals->open(window);

    ought(awaited(loop, [&source] { return source->parked() == 1; }));

    source->released();

    ought(shows(loop, stage, "Directed by Reżyser 2103"));

    ought(pressed(stage, talcite::ui::Code::down));
    ought(awaited(loop, [&source] { return source->parked() == 1; }));
    ought(anywhere(stage.seen(), "Fetching details..."));

    ought(pressed(stage, talcite::ui::Code::up));
    ought(anywhere(stage.seen(), "Directed by Reżyser 2103"));

    source->released();

    settled(loop, 20);

    ought(anywhere(stage.seen(), "Directed by Reżyser 2103"));
    ought(!anywhere(stage.seen(), "Reżyser 593"));

    // A po powrocie kursora szczegóły są już w pamięci okna.
    ought(pressed(stage, talcite::ui::Code::down));
    ought(anywhere(stage.seen(), "Directed by Reżyser 593"));
    same(source->details.load(), 2);
}

// „Żaden z nich" oddaje odpowiedź bez kandydata, ale z listą; Anuluj i Esc — brak odpowiedzi.
TRIAL("Kandydaci: żaden z nich, Anuluj i Esc") {
    talcite::Loop loop;

    {
        Stage stage;

        const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris"), scored(solarises()), searched({}));

        stage.modals->open(window);
        (void)stage.seen();

        talcite::ui::Button* none = button(*window, "None of them");

        ought(none != nullptr);

        none->pick();

        const std::optional<twa::ui::CandidatesDialog::Answer> answer = window->answer();

        ought(answer.has_value());
        ought(answer->kind == twa::ui::CandidatesDialog::Answer::Kind::none);
        same(answer->candidates.size(), std::size_t{2});
    }

    {
        Stage stage;

        const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris"), scored(solarises()), searched({}));

        stage.modals->open(window);
        (void)stage.seen();

        ought(pressed(stage, talcite::ui::Code::escape));
        ought(stage.modals->current() == nullptr);
        ought(!window->answer().has_value());
    }

    Stage stage;

    const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris"), scored(solarises()), searched({}));

    stage.modals->open(window);
    (void)stage.seen();

    clicked(*window, "Cancel");

    ought(stage.modals->current() == nullptr);
    ought(!window->answer().has_value());
}

// Bez źródeł nie ma szukania ręcznego ani szczegółów: sama lista i wybór z niej. Pusta lista mówi,
// że kandydatów nie ma, a Wybierz gaśnie.
TRIAL("Kandydaci: bez źródeł sama lista, pusta lista bez wyboru") {
    talcite::Loop loop;

    Stage stage;

    const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris"), scored(solarises()), searched({}));

    stage.modals->open(window);

    settled(loop, 5);

    const talcite::View seen = stage.seen();

    ought(!anywhere(seen, "Search another title"));
    ought(button(*window, "Search") == nullptr);
    ought(!anywhere(seen, "Directed by"));
    ought(!anywhere(seen, "Fetching"));
    ought(!anywhere(seen, "does not answer"));

    Stage empty;

    const auto nothing = std::make_shared<twa::ui::CandidatesDialog>(identity("Nic"), std::vector<Ranked>{}, searched({}));

    empty.modals->open(nothing);

    ought(anywhere(empty.seen(), "No candidates — try another title."));
    ought(!button(*nothing, "Pick")->enabled());

    ought(pressed(empty, talcite::ui::Code::enter));
    ought(!nothing->answer().has_value());
}

// Szukanie ręczne: tytuł i rok z pól, Enter w polu szuka, lista staje od nowa, oceniona względem tego,
// czego szuka człowiek; wybór niesie nową listę. Rok, który nie jest liczbą, mówi zdaniem; kłopot ze
// źródłem też.
TRIAL("Kandydaci: szukanie ręczne innym tytułem i rokiem") {
    talcite::Loop loop;

    const auto source = std::make_shared<Listed>(std::map<std::string, std::vector<Candidate>>{
        {"Stalker", {movie("Stalker", 1979, "1398"), movie("Stalker", 2012, "7")}}});

    Stage stage;

    const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris"), scored(solarises()), searched(source));

    stage.modals->open(window);

    ought(anywhere(stage.seen(), "Search another title:"));

    // Tab z listy do pola tytułu; pole ma tytuł z rozpoznania — zamieniamy go.
    ought(pressed(stage, talcite::ui::Code::tab));

    for (int one = 0; one < 10; ++one) ought(pressed(stage, talcite::ui::Code::backspace));

    typed(stage, "Stalker");

    ought(pressed(stage, talcite::ui::Code::tab));

    typed(stage, "19x9");

    ought(pressed(stage, talcite::ui::Code::enter));
    ought(anywhere(stage.seen(), "The year is a number, for example 1995."));
    ought(source->asked().empty());

    ought(pressed(stage, talcite::ui::Code::backspace));
    ought(pressed(stage, talcite::ui::Code::backspace));
    ought(pressed(stage, talcite::ui::Code::backspace));

    typed(stage, "979");

    ought(pressed(stage, talcite::ui::Code::enter));
    ought(shows(loop, stage, "1398"));

    const std::vector<Identity> asked = source->asked();

    same(asked.size(), std::size_t{1});
    same(asked.front().title, std::string{"Stalker"});
    same(asked.front().years.from, std::optional<int>{1979});
    ought(!anywhere(stage.seen(), "Солярис"));

    clicked(*window, "Pick");

    const std::optional<twa::ui::CandidatesDialog::Answer> answer = window->answer();

    ought(answer.has_value());
    same(answer->candidates.front().candidate.id, std::string{"1398"});
    same(answer->chosen, std::size_t{0});

    // Kłopot ze źródłem — zdanie w wierszu stanu, lista zostaje.
    const auto keyless = std::make_shared<Listed>(std::map<std::string, std::vector<Candidate>>{}, SourceTrouble::Why::keyless);

    Stage other;

    const auto refused = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris"), scored(solarises()), searched(keyless));

    other.modals->open(refused);

    clicked(*refused, "Search");

    ought(shows(loop, other, "Searching the web needs a key"));
    ought(anywhere(other.seen(), "Солярис"));
}

namespace {

Placement doubtful(std::string from, std::string title, int year, std::vector<Candidate> candidates) {
    Placement made;

    made.from = from;
    made.to = title + " (" + std::to_string(year) + ")";
    made.recognition = Recognition{};
    made.recognition->identity = identity(title, year);
    made.recognition->certainty = Certainty::low;
    made.recognition->evidence = {Evidence::name};
    made.steps = {Made{made.to}, Moved{made.from, made.to / made.from}};
    made.standing = Standing::doubtful;

    Recognition ours = *made.recognition;

    made.candidates = ranked(ours, std::move(candidates));

    return made;
}

struct Planning : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    std::shared_ptr<twa::ui::PlanDialog> window;

    Planning(Plan plan, std::optional<Search> search)
        : window(std::make_shared<twa::ui::PlanDialog>(std::move(plan), std::move(search))) {
        children().add(modals);
        (void)render({{0, 0}, {120, 30}});
        modals->open(window);
        (void)render({{0, 0}, {120, 30}});
    }

    [[nodiscard]] talcite::View seen() { return render({{0, 0}, {120, 30}}); }
};

Plan drawn(const stdfs::path& root) {
    Plan made;

    made.library = Library{root, Layout::jellyfin, Realm::film};
    made.placements = {doubtful("solaris.mkv", "Solaris", 1972, solarises())};

    return made;
}

}

// **Enter w oknie planu**: kandydaci pozycji pod kursorem; wybór liczy plan od nowa — pozycja
// przechodzi do pewnych, zostaje zaznaczona, kursor stoi na niej, a wiersz stanu mówi „wybór ręczny".
// Plan z wyborem oddaje `plan()`.
TRIAL("Plan: Enter otwiera kandydatów, wybór przenosi pozycję do pewnych i ją zaznacza") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-wybor-okno");

    std::ofstream{root / "solaris.mkv"} << "x";

    Planning stage{drawn(root), searched({})};

    ought(anywhere(stage.seen(), "To confirm (1)"));
    ought(anywhere(stage.seen(), "Carry out 0"));

    ought(pressed(stage, talcite::ui::Code::enter));

    auto* candidates = dynamic_cast<twa::ui::CandidatesDialog*>(stage.modals->current());

    ought(candidates != nullptr);

    ought(pressed(stage, talcite::ui::Code::down));
    ought(pressed(stage, talcite::ui::Code::enter));

    ought(awaited(loop, [&stage] { return anywhere(stage.seen(), "Certain (1)"); }));

    const talcite::View seen = stage.seen();

    ought(anywhere(seen, "Carry out 1"));
    ought(anywhere(seen, "Solaris (2002) — from TMDB, chosen by hand"));
    ought(!anywhere(seen, "To confirm"));

    const Placement& one = stage.window->plan().placements.front();

    same(one.chosen, std::optional<std::size_t>{1});
    ought(one.confirmed);
}

// „Żaden z nich" zostawia pozycję na rozpoznaniu z dysku i zaznaczeniach, jakie były; wiersz stanu
// mówi, że człowiek kandydatów odrzucił.
TRIAL("Plan: żaden z nich zostawia pozycję, a wiersz stanu to mówi") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-wybor-okno-zaden");

    std::ofstream{root / "solaris.mkv"} << "x";

    Planning stage{drawn(root), searched({})};

    ought(pressed(stage, U' '));
    ought(anywhere(stage.seen(), "Carry out 1"));

    ought(pressed(stage, talcite::ui::Code::enter));

    auto* candidates = dynamic_cast<twa::ui::CandidatesDialog*>(stage.modals->current());

    ought(candidates != nullptr);

    clicked(*candidates, "None of them");

    ought(awaited(loop, [&stage] { return stage.window->plan().placements.front().confirmed; }));

    const talcite::View seen = stage.seen();

    ought(anywhere(seen, "To confirm (1)"));
    ought(anywhere(seen, "Carry out 1"));
    ought(anywhere(seen, "none of the candidates from TMDB — chosen by hand"));
    ought(!stage.window->plan().placements.front().chosen.has_value());
}

// Wybór przestawia sekcje, a kursor idzie za pozycją, której dotyczył: wiersz stanu mówi o niej.
// Pozycja, której nowy cel jest zajęty, staje w kolizjach i nie zostaje zaznaczona — nie ma czego wykonać.
TRIAL("Plan: kursor idzie za wybraną pozycją, a kolizja nie zostaje zaznaczona") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-wybor-okno-kursor");

    std::ofstream{root / "solaris.mkv"} << "x";
    std::ofstream{root / "heat.mkv"} << "x";

    Plan plan = drawn(root);

    Placement heat = doubtful("heat.mkv", "Heat", 1995, {});

    heat.standing = Standing::certain;
    heat.recognition->certainty = Certainty::high;

    plan.placements.insert(plan.placements.begin(), heat);

    {
        Planning stage{plan, searched({})};

        ought(pressed(stage, talcite::ui::Code::down));
        ought(anywhere(stage.seen(), "Solaris (1972) · recognized from the file name, certainty low"));
        ought(pressed(stage, talcite::ui::Code::enter));
        ought(pressed(stage, talcite::ui::Code::down));
        ought(pressed(stage, talcite::ui::Code::enter));

        ought(awaited(loop, [&stage] { return anywhere(stage.seen(), "Certain (2)"); }));
        ought(anywhere(stage.seen(), "Solaris (2002) — from TMDB, chosen by hand"));
        ought(anywhere(stage.seen(), "Carry out 2"));
    }

    // Cel zajęty na dysku: kolizja, bez zaznaczenia.
    stdfs::create_directories(root / "Solaris (2002)");
    std::ofstream{root / "Solaris (2002)" / "inny.mkv"} << "y";

    Planning stage{plan, searched({})};

    ought(pressed(stage, talcite::ui::Code::down));
    ought(pressed(stage, talcite::ui::Code::enter));
    ought(pressed(stage, talcite::ui::Code::down));
    ought(pressed(stage, talcite::ui::Code::enter));

    ought(awaited(loop, [&stage] { return anywhere(stage.seen(), "Clashes (1)"); }));
    ought(anywhere(stage.seen(), "Carry out 1"));
}

// Wybór z listy szukania ręcznego: pozycja dostaje nową listę, a wybór wskazuje w niej.
TRIAL("Plan: wybór po szukaniu ręcznym idzie za kandydatem z nowej listy") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-wybor-okno-reczny");

    std::ofstream{root / "solaris.mkv"} << "x";

    const auto source = std::make_shared<Listed>(std::map<std::string, std::vector<Candidate>>{
        {"Stalker", {movie("Stalker", 1979, "1398")}}});

    Planning stage{drawn(root), searched(source)};

    ought(pressed(stage, talcite::ui::Code::enter));

    auto* candidates = dynamic_cast<twa::ui::CandidatesDialog*>(stage.modals->current());

    ought(candidates != nullptr);
    ought(pressed(stage, talcite::ui::Code::tab));

    for (int one = 0; one < 10; ++one) ought(pressed(stage, talcite::ui::Code::backspace));

    typed(stage, "Stalker");

    ought(pressed(stage, talcite::ui::Code::enter));
    ought(awaited(loop, [&stage] { return anywhere(stage.seen(), "1398"); }));

    clicked(*candidates, "Pick");

    ought(awaited(loop, [&stage] { return stage.window->plan().placements.front().confirmed; }));

    const Placement& one = stage.window->plan().placements.front();

    same(one.candidates.size(), std::size_t{1});
    same(one.candidates.front().candidate.id, std::string{"1398"});
    same(one.chosen, std::optional<std::size_t>{0});
    same(talcite::fs::to_string(one.to), std::string{"Stalker (1979)"});
}

// Enter nic nie robi bez szukania i przy cofnięciu; Anuluj w oknie kandydatów zostawia plan.
TRIAL("Plan: Enter bez szukania i przy cofnięciu nic nie robi, Anuluj zostawia plan") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-wybor-okno-nic");

    {
        Planning stage{drawn(root), std::nullopt};

        ought(pressed(stage, talcite::ui::Code::enter));
        ought(dynamic_cast<twa::ui::PlanDialog*>(stage.modals->current()) != nullptr);
    }

    {
        Plan undo = drawn(root);

        undo.cause = Cause::undo;

        Planning stage{undo, searched({})};

        ought(pressed(stage, talcite::ui::Code::enter));
        ought(dynamic_cast<twa::ui::PlanDialog*>(stage.modals->current()) != nullptr);
    }

    Planning stage{drawn(root), searched({})};

    ought(pressed(stage, talcite::ui::Code::enter));
    ought(pressed(stage, talcite::ui::Code::escape));

    settled(loop, 10);

    ought(dynamic_cast<twa::ui::PlanDialog*>(stage.modals->current()) != nullptr);
    ought(!stage.window->plan().placements.front().confirmed);
    ought(anywhere(stage.seen(), "To confirm (1)"));
}

namespace {

std::string remembered(const stdfs::path& root) {
    std::ifstream input{root / ".twa" / "matches.json", std::ios::binary};

    return std::string{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

bool stored(talcite::Loop& loop, const twa::Settings& settings) {
    return awaited(loop, [&settings] {
        std::ifstream input{settings.where(), std::ios::binary};

        const std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

        return text.find("\"libraries\"") != std::string::npos;
    });
}

}

// **Wybory człowieka idą do pamięci przed wykonaniem**: wybór w oknie planu, „Carry out" — pamięć
// ma wybór pod ścieżką sprzed wykonania, a plik stoi już pod nową nazwą. Anuluj niczego nie zapisuje.
TRIAL("Uporządkuj: wybór człowieka do pamięci przed wykonaniem, Anuluj nic nie zapisuje") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-wybor-pamiec-okno");

    std::ofstream{where / "solaris.mkv"} << "wideo";
    std::ofstream{where / "heat.mkv"} << "wideo";

    const auto source = std::make_shared<Listed>(std::map<std::string, std::vector<Candidate>>{
        {"solaris", solarises()}, {"heat", {movie("Gorączka", 1995, "949", "Heat")}}});

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()},
                        {talcite::Seam<Source>{source}}};

    one.visit(one.left(), where);

    ought(awaited(loop, [&one, &where] { return one.left()->where() == where && !one.left()->entries().empty(); }));

    (void)one.render({{0, 0}, {120, 30}});

    const auto planned = [&loop, &one] {
        ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));

        return awaited(loop, [&one] { return dynamic_cast<twa::ui::PlanDialog*>(one.modals()->current()) != nullptr; });
    };

    // Anuluj: wybór był, ale pamięć go nie dostaje.
    ought(planned());

    const auto pick = [&loop, &one] {
        // Pierwsza stoi pewna (Gorączka rozstrzyga), kursor na niej; niżej do potwierdzenia — Solaris,
        // a na jej liście pierwszy jest Solaris z 1972 roku.
        ought(pressed(one, talcite::ui::Code::down));
        ought(pressed(one, talcite::ui::Code::enter));
        ought(dynamic_cast<twa::ui::CandidatesDialog*>(one.modals()->current()) != nullptr);
        ought(pressed(one, talcite::ui::Code::enter));

        return awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {120, 30}}), "Certain (2)"); });
    };

    ought(pick());

    clicked(*one.modals()->current(), "Cancel");

    settled(loop, 20);

    ought(remembered(where).find("\"chosen\"") == std::string::npos);

    // Carry out: wybór w pamięci pod starą ścieżką, pliki już pod nowymi nazwami.
    ought(planned());
    ought(pick());
    ought(pressed(one, U'o'));

    // Nazwa na dysku idzie za tytułem oryginalnym kandydata.
    ought(awaited(loop, [&where] {
        return stdfs::exists(where / talcite::fs::from_string("Солярис (1972)") / talcite::fs::from_string("Солярис (1972).mkv"));
    }));

    const std::string written = remembered(where);

    ought(written.find("\"solaris.mkv\"") != std::string::npos);
    ought(written.find("\"chosen\": \"tmdb:593\"") != std::string::npos);

    one.modals()->close();

    ought(stored(loop, settings));
}

// „Żaden z nich" na pozycji, która nie idzie do wykonania, też trafia do pamięci — pamięć dostaje cały
// plan z decyzjami człowieka, a nie tylko zaznaczone pozycje.
TRIAL("Uporządkuj: żaden z nich na pozycji niezaznaczonej idzie do pamięci") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-wybor-pamiec-zaden");

    std::ofstream{where / "solaris.mkv"} << "wideo";
    std::ofstream{where / "heat.mkv"} << "wideo";

    const auto source = std::make_shared<Listed>(std::map<std::string, std::vector<Candidate>>{
        {"solaris", solarises()}, {"heat", {movie("Gorączka", 1995, "949", "Heat")}}});

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()},
                        {talcite::Seam<Source>{source}}};

    one.visit(one.left(), where);

    ought(awaited(loop, [&one, &where] { return one.left()->where() == where && !one.left()->entries().empty(); }));

    (void)one.render({{0, 0}, {120, 30}});

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::PlanDialog*>(one.modals()->current()) != nullptr; }));

    ought(pressed(one, talcite::ui::Code::down));
    ought(pressed(one, talcite::ui::Code::enter));

    auto* candidates = dynamic_cast<twa::ui::CandidatesDialog*>(one.modals()->current());

    ought(candidates != nullptr);

    clicked(*candidates, "None of them");

    ought(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {120, 30}}), "none of the candidates"); }));
    ought(anywhere(one.render({{0, 0}, {120, 30}}), "Carry out 1"));

    ought(pressed(one, U'o'));

    ought(awaited(loop, [&where] { return stdfs::exists(where / "Heat (1995)" / "Heat (1995).mkv"); }));

    const std::string written = remembered(where);

    ought(written.find("\"solaris.mkv\"") != std::string::npos);
    ought(written.find("\"chosen\": \"\"") != std::string::npos);

    one.modals()->close();

    ought(stored(loop, settings));
}

// Pozycja nieznana szuka nazwą z dysku bez rozszerzenia.
TRIAL("Plan: pozycja nieznana szuka nazwą pliku bez rozszerzenia") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-wybor-okno-nieznana");

    Plan plan;

    plan.library = Library{root, Layout::jellyfin, Realm::film};

    Placement stranger;

    stranger.from = "Nieznany.Film.mkv";
    stranger.standing = Standing::unknown;

    plan.placements = {stranger};

    Planning stage{plan, searched({})};

    ought(pressed(stage, talcite::ui::Code::enter));
    ought(dynamic_cast<twa::ui::CandidatesDialog*>(stage.modals->current()) != nullptr);
    ought(anywhere(stage.seen(), "Candidates: Nieznany.Film"));
    ought(row(stage.seen(), "Candidates:").find(".mkv") == std::string::npos);
}

// **NFO i plakaty w oknie planu** (L7): pozycja za kandydatem pokazuje nowe NFO wierszem, a wiersz
// stanu mówi, że NFO powstanie. Pole „Posters for the ticked" stoi przy porządkowaniu ze źródłami,
// gdy któryś kandydat ma plakat; zaznaczone oddaje plakat zaznaczonym pozycjom, których kandydat go ma.
TRIAL("Plan: nowe NFO wierszem i w wierszu stanu, plakaty dla zaznaczonych na życzenie") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-wybor-okno-nfo");

    std::ofstream{root / "solaris.mkv"} << "x";

    Plan plan = drawn(root);

    for (Ranked& one : plan.placements.front().candidates) one.candidate.poster = "https://obraz/" + one.candidate.id + ".jpg";

    const auto source = std::make_shared<Listed>(std::map<std::string, std::vector<Candidate>>{});

    const auto picked = [&loop, &plan, &source](bool posters) {
        Planning stage{plan, searched(source)};

        ought(anywhere(stage.seen(), "Posters for the ticked"));

        ought(pressed(stage, talcite::ui::Code::enter));
        ought(pressed(stage, talcite::ui::Code::down));
        ought(pressed(stage, talcite::ui::Code::enter));

        ought(awaited(loop, [&stage] { return anywhere(stage.seen(), "Certain (1)"); }));

        const talcite::View seen = stage.seen();

        // Nowe NFO to drugi wiersz pozycji — pod „+1", po rozwinięciu tylko po prawej.
        ought(anywhere(seen, "+1"));
        ought(pressed(stage, talcite::ui::Code::right));
        ought(anywhere(stage.seen(), native("Solaris (2002)/Solaris (2002).nfo")));
        ought(row(stage.seen(), native("Solaris (2002)/Solaris (2002).nfo")).find("solaris") == std::string::npos);
        ought(anywhere(seen, "new NFO: Solaris (2002).nfo"));

        if (posters) ought(pressed(stage, U'P'));

        const auto kept = stage.window->shared_from_this();

        ought(pressed(stage, U'o'));

        const std::optional<Plan> chosen = stage.window->chosen();

        ought(chosen.has_value());

        return chosen->placements.front().pictured;
    };

    ought(!picked(false));
    ought(picked(true));

    // Bez źródeł i przy cofnięciu pola nie ma; nie ma też, gdy żaden kandydat nie ma plakatu.
    Planning blind{plan, searched({})};

    ought(!anywhere(blind.seen(), "Posters for the ticked"));

    Plan back = plan;

    back.cause = Cause::undo;

    Planning undoing{back, searched(source)};

    ought(!anywhere(undoing.seen(), "Posters for the ticked"));

    Planning bare{drawn(root), searched(source)};

    ought(!anywhere(bare.seen(), "Posters for the ticked"));
}

// Wiersze NFO w oknie planu: pozycja, której jedynym krokiem jest nowe NFO, stoi pierwszym wierszem
// „zostaje", a pod nim nowe NFO po prawej. NFO uzupełniane nie ma wiersza — stoi już jako plik
// towarzyszący albo w katalogu; mówi o nim wiersz stanu.
TRIAL("Plan: pozycja z samym NFO stoi wierszem, NFO uzupełniane nie ma wiersza") {
    const stdfs::path root = nooked("twa-wybor-okno-samo-nfo");

    const auto placed = [](std::string from, bool fresh) {
        Placement made;

        made.from = from;
        made.to = from;
        made.recognition = Recognition{};
        made.recognition->identity = identity("Heat", 1995);
        made.recognition->certainty = Certainty::high;
        made.steps = {Wrote{made.to / "Heat (1995).nfo", fresh}};
        made.standing = Standing::certain;

        return made;
    };

    Plan plan;

    plan.library = Library{root, Layout::jellyfin, Realm::film};
    plan.placements = {placed("Heat (1995)", true), placed("Zodiac (2007)", false)};

    Planning stage{plan, std::nullopt};

    ought(pressed(stage, talcite::ui::Code::right));

    const talcite::View seen = stage.seen();

    // Pierwszy wiersz pozycji ma ją po obu stronach — po lewej stoi z polem wyboru.
    const std::string first = row(seen, "[x] Heat (1995)");

    ought(first.find("Heat (1995)", first.find("Heat (1995)") + 1) != std::string::npos);
    ought(anywhere(seen, native("Heat (1995)/Heat (1995).nfo")));
    ought(!anywhere(seen, native("Zodiac (2007)/Heat (1995).nfo")));
    ought(!anywhere(seen, "+1"));
}

// **Plakat na życzenie** (U2): przycisk „Poster" pobiera plakat kandydata pod kursorem, sprawdza go
// i stawia miniaturę obok szczegółów; drugi raz okno pyta pamięci, nie źródła. Kandydat bez plakatu
// mówi to zdaniem, a plik, który nie jest obrazem, kończy się zdaniem o kłopocie i bez miniatury.
// Bez dekodera przycisku nie ma.
TRIAL("Kandydaci: plakat na życzenie, z pamięci okna, bez dekodera bez przycisku") {
    talcite::Loop loop;

    const auto source = std::make_shared<Postered>();

    std::vector<Candidate> given = solarises();

    given[0].poster = "https://obrazy/solaris.jpg";

    const talcite::Seam<talcite::ImageProvider> images{talcite::adapters::stb::provider()};

    {
        Stage stage;

        const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris"), scored(given),
                                                                        searched(source), images);

        stage.modals->open(window);

        // Kandydat z plakatem stoi tam, gdzie postawiła go ocena.
        const bool first = !scored(given).front().candidate.poster.empty();

        if (!first) ought(pressed(stage, talcite::ui::Code::down));

        ought(button(*window, "Poster") != nullptr);
        ought(!pictured(*window));

        button(*window, "Poster")->pick();

        ought(awaited(loop, [&source, &window] { return source->posters.load() == 1 && pictured(*window); }));

        button(*window, "Poster")->pick();
        settled(loop);

        same(source->posters.load(), 1);

        ought(pressed(stage, first ? talcite::ui::Code::down : talcite::ui::Code::up));

        button(*window, "Poster")->pick();

        ought(shows(loop, stage, "This candidate has no poster."));
        ought(!pictured(*window));
        same(source->posters.load(), 1);
    }

    {
        Stage stage;

        source->bytes = talcite::bytes(std::string{"to nie obraz"});

        const auto window = std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris"), scored({given[0]}),
                                                                        searched(source), images);

        stage.modals->open(window);

        button(*window, "Poster")->pick();

        ought(shows(loop, stage, "The poster cannot be shown: the file is not a picture."));
        ought(!pictured(*window));
    }

    Stage stage;

    const auto window =
        std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris"), scored(given), searched(source));

    stage.modals->open(window);

    ought(button(*window, "Poster") == nullptr);
}

// Plakat, którego serwer odmówił uściskiem z powodem, to kłopot ze źródłem, a nie plik, który nie jest
// obrazem: okno mówi o serwerze po nazwie.
TRIAL("Kandydaci: odmowa uścisku przy plakacie mówi o serwerze") {
    talcite::Loop loop;

    const auto source = std::make_shared<Postered>();

    source->refusing = talcite::net::TlsTrouble::Why::misnamed;

    std::vector<Candidate> given = solarises();

    given[0].poster = "https://obrazy.test/solaris.jpg";

    const talcite::Seam<talcite::ImageProvider> images{talcite::adapters::stb::provider()};

    Stage stage;

    const auto window =
        std::make_shared<twa::ui::CandidatesDialog>(identity("Solaris"), scored({given[0]}), searched(source), images);

    stage.modals->open(window);

    button(*window, "Poster")->pick();

    ought(shows(loop, stage, "does not belong to obrazy.test"));
    ought(!pictured(*window));
}
