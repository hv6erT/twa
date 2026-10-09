#include "twa/boxesdialog.hpp"

#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/field.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/modals.hpp"
#include "twa/box.hpp"
#include "twa/codecs.hpp"
#include "twa/friendsdialog.hpp"
#include "twa/invitation.hpp"
#include "twa/offerdialog.hpp"
#include "twa/panels.hpp"
#include "twa/settings.hpp"
#include "twa/syncdialog.hpp"

#include "giving.hpp"
#include "proving.hpp"
#include "scanner.hpp"
#include "stage.hpp"
#include "xml.hpp"

// **Skrzynki ze znajomymi na ekranie** (S2d): dwa ekrany z prawdziwymi demonami na pętli zwrotnej —
// propozycja z okna, zgoda tutaj, wejście do skrzynki, okno zgody na pliki od znajomego, pobranie
// i wrzutka z poczekalni na miejsce; drugie wejście nie ma już o co pytać.

namespace {

namespace stdfs = std::filesystem;

using namespace sharing;
using namespace std::chrono_literals;

using talcite::json::Object;
using talcite::json::Value;

template <typename T>
void gathered(talcite::ui::Node& under, std::vector<T*>& into) {
    if (auto* mine = dynamic_cast<T*>(&under)) into.push_back(mine);

    for (std::size_t at = 0; at < under.children().many(); ++at) gathered(*under.children()[at], into);
}

talcite::ui::Button* button(talcite::ui::Node& under, const std::string& start) {
    std::vector<talcite::ui::Button*> all;

    gathered(under, all);

    for (talcite::ui::Button* one : all)
        if (one->text().rfind(start, 0) == 0) return one;

    return nullptr;
}

void picked(talcite::ui::Node* window, const std::string& start) {
    if (window == nullptr) return;

    const auto kept = window->shared_from_this();

    if (talcite::ui::Button* one = button(*window, start)) one->pick();
}

twa::codecs::Xml coded() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

struct Screen {
    stdfs::path root;
    twa::Settings settings;
    twa::ui::Panels panels;

    explicit Screen(const std::string& name)
        : root(nooked(name)), settings(root / "ustawienia" / "settings.json"), panels(settings, coded()) {}

    [[nodiscard]] bool says(const std::string& what) {
        const talcite::View made = panels.render({{0, 0}, {120, 34}});

        return anywhere(made, what);
    }

    void commanded(char32_t letter) {
        (void)panels.render({{0, 0}, {120, 34}});
        ought(pressed(panels, talcite::ui::Code::f9));
        ought(pressed(panels, U'C'));
        ought(pressed(panels, letter));
    }

    [[nodiscard]] talcite::ui::Node* top() { return panels.modals()->current(); }

    template <typename T>
    [[nodiscard]] bool showing(talcite::Loop& loop) {
        return awaited(loop, [this] { return dynamic_cast<T*>(top()) != nullptr; });
    }

    void boxes(talcite::Loop& loop) {
        commanded(U'F');

        ought(showing<twa::ui::FriendsDialog>(loop));

        picked(top(), "Mailboxes...");

        ought(showing<twa::ui::BoxesDialog>(loop));
    }
};

Giving both(const stdfs::path& root) { return Giving{root, Arranged{0, std::nullopt, nullptr, 300ms, true}}; }

std::vector<Value> listed(const Giving& one, const char* ask, const char* field) {
    const twa::share::Answer got = one.asked(ask);
    const Value* list = got.ok ? talcite::json::member(*got.ok, field) : nullptr;

    if (list == nullptr || list->array() == nullptr) return {};

    return *list->array();
}

}

TRIAL("Skrzynki ze znajomymi na ekranie: propozycja, zgoda, okno zgody i pliki na miejscu") {
    talcite::Loop loop;

    const Giving giver = both(nooked("twa-skrzynki-ekran-daje"));
    const Giving taker = both(nooked("twa-skrzynki-ekran-bierze"));

    {
        twa::share::Proposal friendly;

        friendly.name = "Znajomość";
        friendly.friendship = true;

        const auto [invitation, code] = giver.invited(friendly);

        static_cast<void>(taker.asked("befriend", Object{{"code", Value{twa::share::spelled(code)}},
                                                         {"reaches", Value{giver.address().spelled()}},
                                                         {"name", Value{"Komputer Ani"}}}));

        ought(awaited(loop, [&giver] { return listed(giver, "friends", "friends").size() == 1; }));
    }

    const stdfs::path given = nooked("twa-skrzynki-ekran-tu") / "Dla Basi";
    const stdfs::path taken = nooked("twa-skrzynki-ekran-tam") / "Od Ani";

    written(given / "Heat (1995)" / "Heat.mkv", ladder(200'000));
    written(given / "Heat (1995)" / "Heat.srt", "1\n00:00:01,000 --> 00:00:02,000\nHeat\n");

    std::error_code why;

    stdfs::create_directories(taken, why);

    // Udostępniający: nowa skrzynka z okna, koniec w katalogu czynnego panelu.
    Screen giving{"twa-skrzynki-ekran-daje-biurko"};

    giving.panels.sharing_at(giver.runtime(), std::nullopt);
    giving.panels.visit(giving.panels.left(), given);

    ought(awaited(loop, [&giving, &given] { return giving.panels.left()->where() == given; }));

    giving.boxes(loop);

    ought(giving.says("No mailboxes with friends yet"));

    picked(giving.top(), "New...");

    ought(giving.showing<twa::ui::OfferDialog>(loop));
    ought(giving.says("Here: " + talcite::fs::to_string(given)));

    picked(giving.top(), "OK");

    ought(giving.showing<twa::ui::BoxesDialog>(loop));
    ought(awaited(loop, [&giving] { return giving.says("waiting for friend"); }));
    ought(giving.says("Dla Basi"));
    ought(giving.settings.get<bool>("share", "boxes"));

    giving.panels.modals()->close();

    // Biorący: propozycja przyjęta tutaj.
    Screen taking{"twa-skrzynki-ekran-bierze-biurko"};

    taking.panels.sharing_at(taker.runtime(), std::nullopt);
    taking.panels.visit(taking.panels.left(), taken);

    ought(awaited(loop, [&taking, &taken] { return taking.panels.left()->where() == taken; }));

    taking.boxes(loop);

    ought(awaited(loop, [&taking] { return taking.says("proposed to you"); }));
    ought(taking.says("Komputer Ani"));

    picked(taking.top(), "Accept here");

    ought(awaited(loop, [&taking] { return dynamic_cast<twa::ui::BoxesDialog*>(taking.top()) != nullptr && taking.says("ready"); }));

    taking.panels.modals()->close();

    // Wejście do skrzynki: okno zgody na to, co ma znajomy, potem pobranie i wrzutka na miejsce.
    taking.panels.visit(taking.panels.left(), taken.parent_path());

    ought(awaited(loop, [&taking, &taken] { return taking.panels.left()->where() == taken.parent_path(); }));

    taking.panels.visit(taking.panels.left(), taken);

    ought(taking.showing<twa::ui::SyncDialog>(loop));
    ought(taking.says("Komputer Ani"));

    picked(taking.top(), "Sync");

    ought(awaited(loop, [&taken] { return stdfs::exists(taken / "Heat (1995)" / "Heat.mkv") && stdfs::exists(taken / "Heat (1995)" / "Heat.srt"); }));
    ought(awaited(loop, [&taking] { return taking.says("Brought: 2 files"); }));

    same(talcite::fs::modified(taken / "Heat (1995)" / "Heat.mkv").await(), talcite::fs::modified(given / "Heat (1995)" / "Heat.mkv").await());

    // Poczekalnia pusta, zlecenie pobrania zapomniane.
    ought(awaited(loop, [&taker] {
        for (const Value& each : listed(taker, "fetches", "fetches"))
            if (!text_of(talcite::json::member(each, "box")).empty()) return false;

        return true;
    }));

    taking.panels.modals()->close();

    // Drugie wejście: nic nowego, nic nie pyta — także o plik, który przybył tylko u nas: skrzynka płynie
    // do nas, więc nasze zmiany weźmie znajomy, nie to okno.
    written(taken / "Heat (1995)" / "Moje notatki.srt", "1\n00:00:01,000 --> 00:00:02,000\nNotatka\n");

    taking.panels.visit(taking.panels.left(), taken.parent_path());

    ought(awaited(loop, [&taking, &taken] { return taking.panels.left()->where() == taken.parent_path(); }));

    taking.panels.visit(taking.panels.left(), taken);

    ought(awaited(loop, [&taking, &taken] { return taking.panels.left()->where() == taken; }));
    for (int turn = 0; turn < 75; ++turn) {
        static_cast<void>(loop.turn());
        std::this_thread::sleep_for(20ms);
    }

    ought(dynamic_cast<twa::ui::SyncDialog*>(taking.top()) == nullptr);

#ifndef _WIN32
    // Trzecie wejście (S2e): napisów, których sito nie wpuszcza, okno w ogóle nie pokazuje; plik, który
    // program antywirusowy uznał za groźny, zostaje w poczekalni, a reszta idzie na miejsce. Skan po pytaniu.
    taking.settings.set("share", "blocked", std::vector<std::string>{"*.EN.srt"});
    taking.settings.set("share", "scan", std::string{"ask"});

    written(given / "Heat (1995)" / "Heat.en.srt", "1\n00:00:01,000 --> 00:00:02,000\nHeat\n");
    written(given / "Heat (1995)" / "Heat.pl.srt", "ZARAZA");
    written(given / "Heat (1995)" / "Heat.de.srt", "1\n00:00:01,000 --> 00:00:02,000\nHitze\n");

    const Scanner scanner{nooked("twa-skrzynki-ekran-skaner")};

    taking.panels.visit(taking.panels.left(), taken.parent_path());

    ought(awaited(loop, [&taking, &taken] { return taking.panels.left()->where() == taken.parent_path(); }));

    taking.panels.visit(taking.panels.left(), taken);

    ought(taking.showing<twa::ui::SyncDialog>(loop));
    ought(taking.says("Heat.pl.srt"));
    ought(taking.says("Heat.de.srt"));
    ought(!taking.says("Heat.en.srt"));

    picked(taking.top(), "Sync");

    ought(awaited(loop, [&taking] { return taking.says("Scan 2 incoming files"); }));

    picked(taking.top(), "Yes");

    ought(awaited(loop, [&taking] { return taking.says("flagged: Heat.pl.srt"); }));
    ought(awaited(loop, [&taken] { return stdfs::exists(taken / "Heat (1995)" / "Heat.de.srt"); }));
    ought(!stdfs::exists(taken / "Heat (1995)" / "Heat.pl.srt"));
    ought(!stdfs::exists(taken / "Heat (1995)" / "Heat.en.srt"));

    // Czwarte: skan po pytaniu, ale „nie" — to, co czekało w poczekalni, idzie bez skanu.
    // Wejście, które pyta. Poprzednia wrzutka mogła jeszcze kończyć księgę — skrzynka robi jedno
    // naraz i wtedy wejście nic nie otwiera — więc wchodzimy jeszcze raz, aż okno stanie.
    const auto entered = [&taking, &taken, &loop] {
        if (const auto* message = taking.top(); message != nullptr) taking.panels.modals()->close();

        for (int attempt = 0; attempt < 10 && dynamic_cast<twa::ui::SyncDialog*>(taking.top()) == nullptr; ++attempt) {
            taking.panels.visit(taking.panels.left(), taken.parent_path());

            ought(awaited(loop, [&taking, &taken] { return taking.panels.left()->where() == taken.parent_path(); }));

            taking.panels.visit(taking.panels.left(), taken);

            for (int turn = 0; turn < 100 && dynamic_cast<twa::ui::SyncDialog*>(taking.top()) == nullptr; ++turn) {
                static_cast<void>(loop.turn());
                std::this_thread::sleep_for(20ms);
            }
        }

        ought(dynamic_cast<twa::ui::SyncDialog*>(taking.top()) != nullptr);
    };

    entered();

    ought(taking.says("Heat.pl.srt"));

    picked(taking.top(), "Sync");

    ought(awaited(loop, [&taking] { return taking.says("Scan 1 incoming files"); }));

    picked(taking.top(), "No");

    ought(awaited(loop, [&taken] { return stdfs::exists(taken / "Heat (1995)" / "Heat.pl.srt"); }));

    // Piąte: skan wyłączony — nowy plik idzie bez pytania; plik z bitem wykonania okno pokazuje osobno
    // i nie zaznacza.
    taking.settings.set("share", "scan", std::string{"off"});

    written(given / "Heat (1995)" / "Heat.it.srt", "1\n00:00:01,000 --> 00:00:02,000\nCaldo\n");
    written(given / "Heat (1995)" / "Heat.fr.srt", "1\n00:00:01,000 --> 00:00:02,000\nChaleur\n");
    stdfs::permissions(given / "Heat (1995)" / "Heat.fr.srt", stdfs::perms::owner_exec, stdfs::perm_options::add);

    entered();

    ought(taking.says("Runnable files (1)"));

    picked(taking.top(), "Sync");

    ought(awaited(loop, [&taken] { return stdfs::exists(taken / "Heat (1995)" / "Heat.it.srt"); }));
    ought(!taking.says("incoming files"));
    ought(!stdfs::exists(taken / "Heat (1995)" / "Heat.fr.srt"));
#endif
}
