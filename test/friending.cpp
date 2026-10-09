#include "twa/friendsdialog.hpp"

#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/field.hpp"
#include "talcite/loop.hpp"
#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "talcite/tick.hpp"
#include "twa/acceptdialog.hpp"
#include "twa/befrienddialog.hpp"
#include "twa/friend.hpp"
#include "twa/codecs.hpp"
#include "twa/invitedialog.hpp"
#include "twa/panels.hpp"
#include "twa/receiveddialog.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"

#include "cells.hpp"
#include "dialogs.hpp"
#include "giving.hpp"
#include "proving.hpp"
#include "stage.hpp"
#include "xml.hpp"

// **Znajomi na ekranie** (S2c): okno znajomych samo i z prawdziwymi demonami na pętli zwrotnej —
// zaproszenie do znajomych, dodanie z kodem, nowa nazwa, „mój komputer", usunięcie — i prośba
// o znajomość przy przyjmowaniu zaproszenia.

namespace {

namespace stdfs = std::filesystem;

using namespace sharing;
using namespace std::chrono_literals;

using twa::ui::Acquainted;
using twa::ui::FriendsDialog;

const std::chrono::sys_seconds noon{std::chrono::sys_days{std::chrono::year{2026} / 10 / 8} + 12h};

template <typename T>
void gathered(talcite::ui::Node& under, std::vector<T*>& into) {
    if (auto* mine = dynamic_cast<T*>(&under)) into.push_back(mine);

    for (std::size_t at = 0; at < under.children().many(); ++at) gathered(*under.children()[at], into);
}

template <typename T>
std::vector<T*> all(talcite::ui::Node& under) {
    std::vector<T*> made;

    gathered(under, made);

    return made;
}

talcite::ui::Button* button(talcite::ui::Node& under, const std::string& text) {
    for (talcite::ui::Button* one : all<talcite::ui::Button>(under))
        if (one->text() == text) return one;

    return nullptr;
}

bool on(talcite::ui::Node& under, const std::string& text) {
    const talcite::ui::Button* one = button(under, text);

    return one != nullptr && one->enabled();
}

void picked(talcite::ui::Node& window, const std::string& text) {
    const auto kept = window.shared_from_this();

    if (talcite::ui::Button* one = button(window, text)) one->pick();
}

struct Desk : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();

    Desk() {
        children().add(modals);
        (void)render({{0, 0}, {120, 34}});
    }

    void opened(const std::shared_ptr<talcite::ui::Form>& one) {
        modals->open(one);
        (void)render({{0, 0}, {120, 34}});
    }

    [[nodiscard]] bool says(const std::string& what) { return anywhere(render({{0, 0}, {120, 34}}), what); }
};

Acquainted acquainted(std::string id, std::string name, twa::share::Bond bond) {
    Acquainted made;

    made.known.id = std::move(id);
    made.known.name = std::move(name);
    made.bond = bond;

    if (bond == twa::share::Bond::agreed) made.print = "ABCD-EFGH-JKLM-NPQR";

    return made;
}

twa::codecs::Xml coded() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

// Ekran próby z własnymi ustawieniami — i demon, który i udostępnia, i pobiera.
struct Screen {
    stdfs::path root;
    twa::Settings settings;
    twa::ui::Panels panels;

    explicit Screen(const std::string& name)
        : root(nooked(name)), settings(root / "ustawienia" / "settings.json"), panels(settings, coded()) {}

    [[nodiscard]] std::string seen() {
        const talcite::View made = panels.render({{0, 0}, {120, 34}});

        std::string text;

        for (int y = 0; y < 34; ++y) text += read(made, y) + "\n";

        return text;
    }

    [[nodiscard]] bool says(const std::string& what) { return seen().find(what) != std::string::npos; }

    void commanded(char32_t letter) {
        (void)panels.render({{0, 0}, {120, 34}});
        ought(pressed(panels, talcite::ui::Code::f9));
        ought(pressed(panels, U'C'));
        ought(pressed(panels, letter));
    }

    [[nodiscard]] talcite::ui::Node* top() { return panels.modals()->current(); }
};

Giving both(const stdfs::path& root) { return Giving{root, Arranged{0, std::nullopt, nullptr, 300ms, true}}; }

std::vector<talcite::json::Value> friends_of(const Giving& one) {
    const twa::share::Answer listed = one.asked("friends");
    const talcite::json::Value* list = listed.ok ? talcite::json::member(*listed.ok, "friends") : nullptr;

    if (list == nullptr || list->array() == nullptr) return {};

    return *list->array();
}

std::string bond_of(const Giving& one) {
    const std::vector<talcite::json::Value> all = friends_of(one);

    return all.size() == 1 ? text_of(talcite::json::member(all.front(), "bond")) : std::string{};
}

}

TRIAL("Znajomi na ekranie: okno daje czynności pasujące do więzi i mówi, co wiadomo") {
    Acquainted nas = acquainted("nas", "NAS", twa::share::Bond::agreed);
    Acquainted asking = acquainted("prosba", "Ania", twa::share::Bond::asking);
    Acquainted refused = acquainted("odmowa", "Obcy", twa::share::Bond::refused);

    nas.known.mine = true;
    nas.known.seen = noon - 1h;
    nas.known.reaches = {"192.168.1.20:50000", "203.0.113.7:50000"};
    asking.known.code.label = "ab12";
    asking.known.trouble = "unreachable";
    refused.known.refusal = "no-friendship";

    const std::vector three{nas, asking, refused};

    {
        Desk desk;
        const auto window = std::make_shared<FriendsDialog>(three, noon, std::string{"nas"});

        desk.opened(window);

        ought(desk.says("NAS · my computer"));
        ought(desk.says(twa::ui::cells::stamped(noon - 1h, noon)));
        ought(desk.says("Fingerprint: ABCD-EFGH-JKLM-NPQR"));
        ought(desk.says("Addresses: 192.168.1.20:50000, 203.0.113.7:50000"));
        ought(desk.says("asking"));
        ought(desk.says("refused"));
        ought(on(*window, "Call now"));
        ought(on(*window, "My computer"));
        ought(on(*window, "Rename..."));
        ought(on(*window, "Remove"));

        picked(*window, "Call now");

        ought(window->answer() && window->answer()->act == FriendsDialog::Answer::Act::call && window->answer()->id == "nas");
    }

    {
        Desk desk;
        const auto window = std::make_shared<FriendsDialog>(three, noon, std::string{"prosba"});

        desk.opened(window);

        ought(desk.says("Asking with the code ab12"));
        ought(desk.says("Last trouble: cannot connect"));
        ought(!on(*window, "Call now"));
        ought(!on(*window, "My computer"));
        ought(on(*window, "Remove"));

        // Odświeżenie z innym porządkiem: kursor zostaje na tej samej osobie.
        window->refreshed({refused, asking}, noon);

        ought(desk.says("Asking with the code ab12"));

        picked(*window, "Remove");

        ought(window->answer() && window->answer()->act == FriendsDialog::Answer::Act::remove && window->answer()->id == "prosba");
    }

    {
        Desk desk;
        const auto window = std::make_shared<FriendsDialog>(three, noon, std::string{"odmowa"});

        desk.opened(window);

        ought(desk.says("Refused: the invitation does not offer friendship"));
        ought(desk.says("Looked for in this network"));
    }

    {
        Desk desk;
        const auto window = std::make_shared<FriendsDialog>(std::vector<Acquainted>{}, noon);

        desk.opened(window);

        ought(desk.says("No friends yet"));
        ought(on(*window, "Invite a friend..."));
        ought(on(*window, "Add with a code..."));

        for (const char* each : {"Rename...", "My computer", "Call now", "Remove"}) ought(!on(*window, each));

        picked(*window, "Add with a code...");

        ought(window->answer() && window->answer()->act == FriendsDialog::Answer::Act::add && window->answer()->id.empty());
    }
}

TRIAL("Znajomi na ekranie: wykaz od demona — wpis bez znanej więzi wypada") {
    twa::share::Friend one;

    one.id = twa::share::friend_id();
    one.name = "NAS";
    one.made = noon;

    const auto bonded = [&one](const char* bond) {
        talcite::json::Value made = twa::share::described(one);

        if (bond != nullptr) made.object()->push_back(talcite::json::Member{"bond", talcite::json::Value{bond}});

        return made;
    };

    const talcite::json::Value list{talcite::json::Array{bonded("agreed"), bonded("przyjaźń"), bonded(nullptr), talcite::json::Value{"śmieć"}}};
    const std::vector<Acquainted> got = twa::ui::acquainted_of(&list);

    same(got.size(), std::size_t{1});
    ought(!got.empty() && got.front().bond == twa::share::Bond::agreed && got.front().known.name == "NAS");
    ought(twa::ui::acquainted_of(nullptr).empty());
}

TRIAL("Znajomi na ekranie: okno dodania pilnuje kodu, adresu i nazwy") {
    Desk desk;
    const auto window = std::make_shared<twa::ui::BefriendDialog>();

    desk.opened(window);

    const std::vector<talcite::ui::Field*> typed = all<talcite::ui::Field>(*window);

    same(typed.size(), std::size_t{3});

    if (typed.size() != 3) return;

    const twa::share::Code code = twa::share::coined(twa::share::Alphabet::mixed, {});

    typed[0]->text("nie-kod!");
    picked(*window, "OK");

    ought(desk.says("This is not a code from an invitation"));

    typed[0]->text(twa::share::spelled(code));
    typed[1]->text("203.0.113.7");
    picked(*window, "OK");

    ought(desk.says("An address goes with its port"));

    typed[1]->text("");
    picked(*window, "OK");

    ought(desk.says("Give the friend a name."));
    ought(!window->asked().has_value());

    typed[2]->text("Laptop Ani");
    picked(*window, "OK");

    ought(window->asked().has_value());

    if (window->asked()) {
        ought(window->asked()->code == code);
        same(window->asked()->reaches, std::string{});
        same(window->asked()->name, std::string{"Laptop Ani"});
    }
}

TRIAL("Znajomi na ekranie: zaproszenie do znajomych, kod u drugiej strony, nazwa, mój komputer, usunięcie") {
    talcite::Loop loop;

    const Giving giver = both(nooked("twa-znajomi-ekran-daje"));
    const Giving asker = both(nooked("twa-znajomi-ekran-prosi"));

    Screen giving{"twa-znajomi-ekran-daje-biurko"};

    giving.panels.sharing_at(giver.runtime(), std::nullopt);
    giving.commanded(U'F');

    ought(awaited(loop, [&giving] { return dynamic_cast<FriendsDialog*>(giving.top()) != nullptr; }));
    ought(giving.says("No friends yet"));

    picked(*giving.top(), "Invite a friend...");

    ought(awaited(loop, [&giving] { return giving.says("Code: "); }));

    // Kod z zaproszenia do znajomych, które demon właśnie założył: bez zakresu, na znajomość.
    const twa::share::Answer listed = giver.asked("list");
    const talcite::json::Value* list = listed.ok ? talcite::json::member(*listed.ok, "invitations") : nullptr;

    ought(list != nullptr && list->array() != nullptr && list->array()->size() == 1);

    if (list == nullptr || list->array() == nullptr || list->array()->size() != 1) return;

    const std::optional<twa::share::Invitation> made = twa::share::understood(list->array()->front());

    ought(made && made->friendship && made->scope.empty());

    if (!made) return;

    const twa::share::Answer code = giver.asked("code", talcite::json::Object{{"invitation", talcite::json::Value{made->id}}});
    const std::string spelled = code.ok ? text_of(talcite::json::member(*code.ok, "code")) : std::string{};

    ought(giving.says("Code: " + spelled));

    giving.panels.modals()->close();

    // Druga strona dodaje znajomego z kodem — przez okno.
    Screen asking{"twa-znajomi-ekran-prosi-biurko"};

    asking.panels.sharing_at(asker.runtime(), std::nullopt);
    asking.commanded(U'F');

    ought(awaited(loop, [&asking] { return dynamic_cast<FriendsDialog*>(asking.top()) != nullptr; }));

    // Anulowane dodawanie wraca do wykazu.
    picked(*asking.top(), "Add with a code...");

    ought(awaited(loop, [&asking] { return dynamic_cast<twa::ui::BefriendDialog*>(asking.top()) != nullptr; }));

    picked(*asking.top(), "Cancel");

    ought(awaited(loop, [&asking] { return dynamic_cast<FriendsDialog*>(asking.top()) != nullptr; }));

    picked(*asking.top(), "Add with a code...");

    ought(awaited(loop, [&asking] { return dynamic_cast<twa::ui::BefriendDialog*>(asking.top()) != nullptr; }));

    const std::vector<talcite::ui::Field*> typed = all<talcite::ui::Field>(*asking.top());

    same(typed.size(), std::size_t{3});

    if (typed.size() != 3) return;

    typed[0]->text(spelled);
    typed[1]->text(giver.address().spelled());
    typed[2]->text("Komputer Huberta");
    picked(*asking.top(), "OK");

    ought(awaited(loop, [&asking] { return dynamic_cast<FriendsDialog*>(asking.top()) != nullptr; }));
    ought(awaited(loop, [&asking] { return asking.says("Fingerprint: "); }));
    ought(asking.says("Komputer Huberta"));
    ought(bond_of(giver) == "agreed");

    // Ten sam odcisk po obu stronach.
    const std::vector<talcite::json::Value> theirs = friends_of(giver);
    const std::string print = theirs.empty() ? std::string{} : text_of(talcite::json::member(theirs.front(), "print"));

    ought(!print.empty() && asking.says("Fingerprint: " + print));

    // Pusta nazwa niczego nie zmienia i nie budzi odmowy demona.
    picked(*asking.top(), "Rename...");

    ought(awaited(loop, [&asking] { return dynamic_cast<twa::ui::Prompt*>(asking.top()) != nullptr; }));

    for (talcite::ui::Field* one : all<talcite::ui::Field>(*asking.top())) one->text("");

    picked(*asking.top(), "OK");
    settled(loop);

    ought(awaited(loop, [&asking] { return dynamic_cast<FriendsDialog*>(asking.top()) != nullptr; }));
    ought(asking.says("Komputer Huberta"));

    // Nowa nazwa przez okno z jednym polem.
    picked(*asking.top(), "Rename...");

    ought(awaited(loop, [&asking] { return dynamic_cast<twa::ui::Prompt*>(asking.top()) != nullptr; }));

    const std::vector<talcite::ui::Field*> named = all<talcite::ui::Field>(*asking.top());

    ought(named.size() == 1);

    if (named.size() == 1) {
        named[0]->text("Mój NAS");
        picked(*asking.top(), "OK");
    }

    ought(awaited(loop, [&asking] { return dynamic_cast<FriendsDialog*>(asking.top()) != nullptr && asking.says("Mój NAS"); }));

    picked(*asking.top(), "My computer");

    ought(awaited(loop, [&asking] { return asking.says("Mój NAS · my computer"); }));

    picked(*asking.top(), "My computer");

    ought(awaited(loop, [&asking] { return asking.says("Mój NAS") && !asking.says("my computer"); }));

    // Usunięcie pyta: „nie" zostawia znajomego, „tak" usuwa po obu stronach.
    picked(*asking.top(), "Remove");

    ought(awaited(loop, [&asking] { return asking.says("Remove Mój NAS?"); }));

    picked(*asking.top(), "No");
    settled(loop);

    ought(awaited(loop, [&asking] { return dynamic_cast<FriendsDialog*>(asking.top()) != nullptr && asking.says("Mój NAS"); }));
    same(friends_of(giver).size(), std::size_t{1});

    picked(*asking.top(), "Remove");

    ought(awaited(loop, [&asking] { return asking.says("Remove Mój NAS?"); }));

    picked(*asking.top(), "Yes");

    ought(awaited(loop, [&asking] { return asking.says("No friends yet"); }));
    ought(awaited(loop, [&giver] { return friends_of(giver).empty(); }));
}

TRIAL("Znajomi na ekranie: przyjęcie zaproszenia z prośbą o znajomość daje i pobranie, i znajomego") {
    talcite::Loop loop;

    const Film film = filmed("twa-znajomi-ekran-przyjecie");
    const Giving giver = both(nooked("twa-znajomi-ekran-przyjecie-daje"));
    twa::share::Proposal friendly = proposed_for(film);

    friendly.friendship = true;

    const auto [id, code] = giver.invited(friendly);
    const Giving asker = both(nooked("twa-znajomi-ekran-przyjecie-prosi"));

    Screen asking{"twa-znajomi-ekran-przyjecie-biurko"};

    const stdfs::path library = asking.root / "Filmy";

    std::error_code why;

    stdfs::create_directories(library, why);
    asking.settings.set("libraries", twa::shelf::listed(std::vector<twa::shelf::Library>{twa::shelf::Library{library}}));
    asking.panels.sharing_at(asker.runtime(), std::nullopt);
    asking.commanded(U'e');

    ought(awaited(loop, [&asking] { return dynamic_cast<twa::ui::ReceivedDialog*>(asking.top()) != nullptr; }));

    picked(*asking.top(), "Accept invitation...");

    ought(awaited(loop, [&asking] { return dynamic_cast<twa::ui::AcceptDialog*>(asking.top()) != nullptr; }));

    const std::vector<talcite::ui::Field*> typed = all<talcite::ui::Field>(*asking.top());
    const std::vector<talcite::ui::Tick*> ticks = all<talcite::ui::Tick>(*asking.top());

    same(ticks.size(), std::size_t{1});

    if (typed.size() != 2 || ticks.size() != 1) return;

    typed[0]->text(twa::share::spelled(code));
    typed[1]->text(giver.address().spelled());
    ticks[0]->ticked(true);
    picked(*asking.top(), "OK");

    ought(awaited(loop, [&asking] { return asking.says("done"); }));
    ought(awaited(loop, [&asker] { return bond_of(asker) == "agreed"; }));
    ought(bond_of(giver) == "agreed");

    const std::vector<talcite::json::Value> mine = friends_of(asker);

    ought(!mine.empty() && text_of(talcite::json::member(mine.front(), "name")) == "Friend " + code.label);
}

TRIAL("Znajomi na ekranie: okno zaproszenia zaznacza znajomość, gdy człowiek tego chce") {
    Desk desk;
    const auto window = std::make_shared<twa::ui::InviteDialog>(std::vector<stdfs::path>{"/filmy/Heat (1995)"}, noon);

    desk.opened(window);

    const std::vector<talcite::ui::Tick*> ticks = all<talcite::ui::Tick>(*window);

    same(ticks.size(), std::size_t{6});

    if (ticks.size() != 6) return;

    ought(!ticks[5]->ticked());

    picked(*window, "OK");

    ought(window->proposal() && !window->proposal()->friendship);

    Desk other;
    const auto again = std::make_shared<twa::ui::InviteDialog>(std::vector<stdfs::path>{"/filmy/Heat (1995)"}, noon);

    other.opened(again);
    all<talcite::ui::Tick>(*again)[5]->ticked(true);
    picked(*again, "OK");

    ought(again->proposal() && again->proposal()->friendship);
}
