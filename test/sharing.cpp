#include "twa/places.hpp"

#include <memory>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <system_error>

#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "talcite/share.hpp"
#include "talcite/span.hpp"
#include "twa/panel.hpp"
#include "twa/panels.hpp"
#include "twa/settings.hpp"
#include "twa/sharelogin.hpp"

#include "proving.hpp"
#include "stage.hpp"

// **Udziały (U4)**: zdania odmów i — na POSIX-ie — cała droga przez Ctrl+G z podrobionym `gio`
// na PATH i podstawionym `XDG_RUNTIME_DIR`. Podróbka przyjmuje tylko hubert/tajne, montowanie
// zakłada katalog, jaki założyłby GVfs, a każde wywołanie dopisuje swoje argumenty do pliku — po to,
// żeby sprawdzić, że hasło nigdy nie idzie w argumentach.
namespace {

namespace stdfs = std::filesystem;

class Planted {
public:
    Planted(const char* name, const std::string& value) : name_(name) {
        if (const char* was = std::getenv(name)) was_ = was;

        put(value);
    }

    Planted(const Planted&) = delete;
    Planted& operator=(const Planted&) = delete;

    ~Planted() { put(was_.value_or(std::string{})); }

private:
    void put(const std::string& value) const {
#ifdef _WIN32
        (void)::_putenv_s(name_, value.c_str());
#else
        if (value.empty()) ::unsetenv(name_);
        else ::setenv(name_, value.c_str(), 1);
#endif
    }

    const char* name_;
    std::optional<std::string> was_;
};

bool stood(talcite::Loop& loop, const twa::ui::Panel& one, const stdfs::path& where) {
    return awaited(loop, [&one, &where] { return !one.computer() && one.where() == where && !one.entries().empty(); });
}

bool showing(talcite::Loop& loop, twa::ui::Panels& one, std::string_view said) {
    return awaited(loop, [&one, said] { return anywhere(one.render({{0, 0}, {120, 34}}), said); });
}

void went(twa::ui::Panels& one, std::string_view address) {
    (void)pressed(one, U'g', talcite::ui::Mods{.ctrl = true});

    const std::string given = one.left()->where().empty() ? std::string{} : talcite::fs::to_string(one.left()->where());

    for (std::size_t at = 0; at < given.size() + 2; ++at) (void)pressed(one, talcite::ui::Code::backspace);

    typed(one, address);

    (void)pressed(one, talcite::ui::Code::enter);
}

}

namespace {

// Okno logowania samo, w zasłonach nad korzeniem — jak w programie.
struct Alone : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    std::shared_ptr<twa::ui::ShareLogin> window;

    Alone(const std::string& user, bool rememberable, const std::string& trouble)
        : window(std::make_shared<twa::ui::ShareLogin>("\\\\NAS\\filmy", user, rememberable, trouble)) {
        children().add(modals);
        (void)render({{0, 0}, {80, 24}});
        modals->open(window);
        (void)render({{0, 0}, {80, 24}});
    }

    [[nodiscard]] talcite::View seen() { return render({{0, 0}, {80, 24}}); }
};

}

// Okno logowania: adres, pola, hasło w masce, „Zapamiętaj" tylko tam, gdzie system trzyma poświadczenia,
// odmowa z poprzedniej próby nad polami. OK oddaje logowanie raz; Esc — nic.
TRIAL("Udział: okno logowania oddaje logowanie raz, hasło w masce") {
    {
        Alone stage{{}, true, {}};

        ought(anywhere(stage.seen(), "\\\\NAS\\filmy asks for a login."));
        ought(anywhere(stage.seen(), "Remember in the system"));
        ought(!anywhere(stage.seen(), "did not accept"));

        typed(stage, "hubert");
        (void)pressed(stage, talcite::ui::Code::tab);
        typed(stage, "tajne");

        ought(!anywhere(stage.seen(), "tajne"));

        // Pole „Zapamiętaj" — Tab do niego i spacja, potem Tab na OK.
        (void)pressed(stage, talcite::ui::Code::tab);
        (void)pressed(stage, U' ');
        (void)pressed(stage, talcite::ui::Code::tab);
        (void)pressed(stage, talcite::ui::Code::enter);

        std::optional<twa::ui::Login> got = stage.window->taken();

        ought(got.has_value());

        if (got) {
            same(got->user, std::string{"hubert"});
            same(got->password, std::string{"tajne"});
            ought(got->remember);
        }

        ought(!stage.window->taken().has_value());
    }

    {
        Alone stage{"hubert", false, "\\\\NAS\\filmy did not accept this user or password."};

        ought(anywhere(stage.seen(), "did not accept this user or password."));
        ought(!anywhere(stage.seen(), "Remember in the system"));
        ought(anywhere(stage.seen(), "hubert"));

        (void)pressed(stage, talcite::ui::Code::tab);
        typed(stage, "x");
        (void)pressed(stage, talcite::ui::Code::enter);

        std::optional<twa::ui::Login> got = stage.window->taken();

        ought(got.has_value());

        if (got) {
            same(got->user, std::string{"hubert"});
            ought(!got->remember);
        }
    }

    {
        Alone stage{{}, true, {}};

        typed(stage, "hubert");
        (void)pressed(stage, talcite::ui::Code::escape);

        ought(!stage.window->taken().has_value());
    }
}

TRIAL("Udział: odmowy po ludzku, z adresem bez reszty ścieżki") {
    const talcite::fs::Share one{"NAS", "filmy", "HD", ""};
    const std::string address = talcite::fs::written(talcite::fs::Share{"NAS", "filmy", "", ""});
    const std::string server = talcite::fs::written(talcite::fs::Share{"NAS", "", "", ""});

    same(twa::refusal(talcite::fs::Refused::login, one, {}), address + " did not accept this user or password.");
    same(twa::refusal(talcite::fs::Refused::missing, one, {}), address + " — no such share.");
    ought(twa::refusal(talcite::fs::Refused::network, one, {}).starts_with("Cannot reach " + address + ":"));
    ought(twa::refusal(talcite::fs::Refused::unsupported, one, {}).starts_with("This system cannot enter " + address + " "));
    same(twa::refusal(talcite::fs::Refused::other, one, "Bad thing."), "Cannot enter " + address + ": Bad thing.");

    // Kolizja poświadczeń mówi o serwerze — jedno konto obowiązuje cały serwer.
    const std::string conflict = twa::refusal(talcite::fs::Refused::conflict, one, {});

    ought(conflict.starts_with("Windows is already connected to " + server + " as another user"));
    ought(conflict.find("filmy") == std::string::npos);
}

#ifndef _WIN32

namespace {

// Podrobione `gio` w katalogu na początku PATH i katalog GVfs w podstawionym XDG_RUNTIME_DIR.
struct Fake {
    stdfs::path base;
    stdfs::path runtime;

    std::optional<Planted> path;
    std::optional<Planted> xdg;

    explicit Fake(std::string_view name) : base(nooked(name)), runtime(base / "run") {
        stdfs::create_directories(base / "bin");
        stdfs::create_directories(runtime / "gvfs");

        {
            std::ofstream script{base / "bin" / "gio"};

            script << "#!/bin/sh\n"
                      "echo \"$@\" >> \"$XDG_RUNTIME_DIR/args\"\n"
                      "case \"$1\" in\n"
                      "mount)\n"
                      "  case \"$2\" in\n"
                      "  */wolny/) sleep 1; exit 0;;\n"
                      "  */filmy/) ;;\n"
                      "  smb://zamkniety/)\n"
                      "    read user; read domain; read pass\n"
                      "    if [ \"$user\" = hubert ] && [ \"$pass\" = tajne ]; then touch \"$XDG_RUNTIME_DIR/wpuszczony\"; exit 0; fi\n"
                      "    echo \"gio: $2: Password dialog cancelled\" >&2; exit 2;;\n"
                      "  *) exit 0;;\n"
                      "  esac\n"
                      "  read user; read domain; read pass\n"
                      "  if [ \"$user\" = hubert ] && [ \"$pass\" = tajne ]; then\n"
                      "    mkdir -p \"$XDG_RUNTIME_DIR/gvfs/smb-share:server=nas,share=filmy/HD\"\n"
                      "    echo x > \"$XDG_RUNTIME_DIR/gvfs/smb-share:server=nas,share=filmy/HD/film.mkv\"\n"
                      "    echo \"$domain\" > \"$XDG_RUNTIME_DIR/domain\"\n"
                      "    exit 0\n"
                      "  fi\n"
                      "  echo \"gio: $2: Password dialog cancelled\" >&2; exit 2;;\n"
                      "list)\n"
                      "  case \"$2\" in\n"
                      "  smb://pusty/) printf 'IPC$\\n'; exit 0;;\n"
                      "  smb://zamkniety/) [ -f \"$XDG_RUNTIME_DIR/wpuszczony\" ] || { echo \"gio: $2: Permission denied\" >&2; exit 2; };;\n"
                      "  esac\n"
                      "  printf 'filmy\\nmuzyka/\\nIPC$\\n'; exit 0;;\n"
                      "esac\n"
                      "exit 1\n";
        }

        stdfs::permissions(base / "bin" / "gio", stdfs::perms::owner_all);

        const char* was = std::getenv("PATH");

        path.emplace("PATH", talcite::fs::to_string(base / "bin") + ":" + (was != nullptr ? was : "/usr/bin:/bin"));
        xdg.emplace("XDG_RUNTIME_DIR", talcite::fs::to_string(runtime));
    }

    [[nodiscard]] stdfs::path mounted() const { return runtime / "gvfs" / "smb-share:server=nas,share=filmy"; }

    [[nodiscard]] std::string called() const {
        std::ifstream input{runtime / "args"};

        return std::string{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
    }
};

}

TRIAL("Udział: zamontowany wchodzi wprost, a adres idzie do historii") {
    talcite::Loop loop;

    const Fake fake{"twa-udzial-wprost"};

    stdfs::create_directories(fake.mounted() / "HD");
    std::ofstream{fake.mounted() / "HD" / "film.mkv"} << "x";

    twa::Settings settings;
    twa::ui::Panels one{settings};

    went(one, "smb://NAS/filmy/HD");

    ought(stood(loop, *one.left(), fake.mounted() / "HD"));

    same(one.went().size(), std::size_t{1});

    if (!one.went().empty()) same(talcite::fs::to_string(one.went().front()), std::string{"smb://NAS/filmy/HD"});

    // Zamontowany nie woła `gio` wcale, a podpowiedź „Łączę z…" schodzi.
    same(fake.called(), std::string{});
    same(one.hint()->text(), std::string{});

    // Wejście zrobione w czasie łączenia wygrywa: spóźniona odpowiedź udziału nic już nie robi.
    const stdfs::path base = nooked("twa-udzial-wprost-inny");

    std::ofstream{base / "plik.txt"} << "x";

    went(one, "smb://NAS/filmy/HD");
    one.visit(one.left(), base);

    ought(stood(loop, *one.left(), base));

    settled(loop);

    same(one.left()->where(), base);

    // Spóźniona odpowiedź kończy też czekanie: Esc nie ma już czego porzucać.
    ought(!pressed(one, talcite::ui::Code::escape));
}

TRIAL("Udział: odmowa otwiera logowanie, złe hasło wraca do okna, dobre wchodzi") {
    talcite::Loop loop;

    const Fake fake{"twa-udzial-logowanie"};

    twa::Settings settings;
    twa::ui::Panels one{settings};

    went(one, "smb://nas/filmy/HD");

    ought(showing(loop, one, "asks for a login."));

    // Na POSIX-ie system poświadczeń nie trzyma — pola „Zapamiętaj" nie ma.
    ought(!anywhere(one.render({{0, 0}, {120, 34}}), "Remember in the system"));

    typed(one, "hubert");
    (void)pressed(one, talcite::ui::Code::tab);
    typed(one, "zle");
    (void)pressed(one, talcite::ui::Code::enter);

    ought(showing(loop, one, "did not accept this user or password."));

    // Hasło w masce i nigdzie na ekranie.
    ought(!anywhere(one.render({{0, 0}, {120, 34}}), "zle"));

    // Użytkownik zostaje w polu; ognisko idzie na hasło.
    (void)pressed(one, talcite::ui::Code::tab);
    typed(one, "tajne");
    (void)pressed(one, talcite::ui::Code::enter);

    ought(stood(loop, *one.left(), fake.mounted() / "HD"));
    ought(one.modals()->current() == nullptr);

    // Hasło szło wejściem, nie argumentem.
    const std::string called = fake.called();

    ought(called.find("mount smb://nas/filmy/") != std::string::npos);
    ought(called.find("tajne") == std::string::npos);
    ought(called.find("zle") == std::string::npos);
}

TRIAL("Udział: sam serwer daje wykaz udziałów bez ukrytych") {
    talcite::Loop loop;

    const Fake fake{"twa-udzial-wykaz"};

    stdfs::create_directories(fake.mounted());
    std::ofstream{fake.mounted() / "film.mkv"} << "x";

    twa::Settings settings;
    twa::ui::Panels one{settings};

    went(one, "smb://nas");

    ought(showing(loop, one, "Shares on smb://nas"));
    ought(anywhere(one.render({{0, 0}, {120, 34}}), "muzyka"));
    ought(!anywhere(one.render({{0, 0}, {120, 34}}), "IPC$"));

    (void)pressed(one, talcite::ui::Code::enter);

    ought(stood(loop, *one.left(), fake.mounted()));

    // W historii serwer i wybrany udział, najnowszy na górze.
    same(one.went().size(), std::size_t{2});

    if (one.went().size() == 2) {
        same(talcite::fs::to_string(one.went().front()), std::string{"smb://nas/filmy"});
        same(talcite::fs::to_string(one.went().back()), std::string{"smb://nas"});
    }
}

TRIAL("Udział: serwer bez udziałów mówi, co wpisać") {
    talcite::Loop loop;

    const Fake fake{"twa-udzial-pusty"};

    twa::Settings settings;
    twa::ui::Panels one{settings};

    went(one, "smb://pusty");

    ought(showing(loop, one, "smb://pusty shows no shares."));
}

// Serwer, który bez logowania nie pokaże wykazu: okno logowania, a po nim wykaz od nowa — w tytule
// z użytkownikiem, który się zalogował.
TRIAL("Udział: logowanie do samego serwera, potem wykaz") {
    talcite::Loop loop;

    const Fake fake{"twa-udzial-zamkniety"};

    twa::Settings settings;
    twa::ui::Panels one{settings};

    went(one, "smb://zamkniety");

    ought(showing(loop, one, "asks for a login."));

    typed(one, "hubert");
    (void)pressed(one, talcite::ui::Code::tab);
    typed(one, "tajne");
    (void)pressed(one, talcite::ui::Code::enter);

    ought(showing(loop, one, "Shares on smb://hubert@zamkniety"));
    ought(fake.called().find("tajne") == std::string::npos);
}

// Esc w czasie łączenia porzuca czekanie: panel zostaje, a spóźniona odpowiedź serwera nic nie mówi.
TRIAL("Udział: Esc porzuca łączenie") {
    talcite::Loop loop;

    const Fake fake{"twa-udzial-esc"};

    twa::Settings settings;
    twa::ui::Panels one{settings};

    const stdfs::path base = nooked("twa-udzial-esc-tu");

    std::ofstream{base / "plik.txt"} << "x";

    one.visit(one.left(), base);

    ought(stood(loop, *one.left(), base));

    went(one, "smb://nas/wolny");

    ought(one.hint()->text().find("smb://nas/wolny") != std::string::npos);
    ought(pressed(one, talcite::ui::Code::escape));

    // Podróbka śpi sekundę i mówi „zamontowany", ale katalogu GVfs nie zakłada — bez Esc wyszedłby
    // komunikat o braku drogi.
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds{1800};

    while (std::chrono::steady_clock::now() < until) settled(loop, 5);

    ought(one.modals()->current() == nullptr);
    same(one.left()->where(), base);
}

TRIAL("Udział: bez GVfs mówi, co zrobić, i panel zostaje") {
    talcite::Loop loop;

    const Planted runtime{"XDG_RUNTIME_DIR", ""};

    twa::Settings settings;
    twa::ui::Panels one{settings};

    const stdfs::path base = nooked("twa-udzial-bez");

    std::ofstream{base / "plik.txt"} << "x";

    one.visit(one.left(), base);

    ought(stood(loop, *one.left(), base));

    went(one, "smb://nas/filmy");

    ought(showing(loop, one, "This system cannot enter smb://nas/filmy by itself."));

    same(one.left()->where(), base);

    // Odmowa zdejmuje „Łączę z…" — komunikat mówi już wszystko.
    same(one.hint()->text(), std::string{});
}

// Udział zamontowany przez GVfs (U6): wejście w jego katalog stawia go na „Ten komputer" adresem
// `smb://`, a Enter na tym miejscu idzie drogą udziału — zamontowany wchodzi bez `gio`.
TRIAL("Udział: katalog GVfs staje na Ten komputer jako smb://, Enter wchodzi") {
    talcite::Loop loop;

    const Fake fake{"twa-udzial-gvfs"};

    stdfs::create_directories(fake.mounted() / "HD");
    std::ofstream{fake.mounted() / "HD" / "film.mkv"} << "x";

    same(talcite::fs::to_string(twa::share_of(fake.mounted() / "HD")), std::string{"smb://nas/filmy"});

    twa::Settings settings;
    twa::ui::Panels one{settings};

    one.visit(one.left(), fake.mounted() / "HD");

    ought(stood(loop, *one.left(), fake.mounted() / "HD"));

    ought(!one.shares().empty());

    if (!one.shares().empty()) same(talcite::fs::to_string(one.shares().front()), std::string{"smb://nas/filmy"});

    one.visit(one.right(), {});

    ought(awaited(loop, [&one] { return one.right()->computer() && !one.right()->places().empty(); }));

    std::size_t at = 0;

    while (at < one.right()->places().size() && one.right()->places()[at].group != twa::Place::Group::share) ++at;

    ought(at < one.right()->places().size());

    if (at >= one.right()->places().size()) return;

    one.right()->table()->focus();
    one.right()->table()->which(at);

    ought(pressed(one, talcite::ui::Code::enter));
    ought(stood(loop, *one.right(), fake.mounted()));
    same(fake.called(), std::string{});
}

#endif
