#include "usermenu.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/child.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/form.hpp"
#include "talcite/fs.hpp"
#include "talcite/list.hpp"
#include "talcite/listitem.hpp"
#include "talcite/random.hpp"
#include "talcite/trouble.hpp"
#include "twa/codecs.hpp"
#include "twa/event.hpp"
#include "twa/lang.hpp"
#include "twa/paths.hpp"
#include "dialogs.hpp"
#include "bars.hpp"
#include "promises.hpp"

#ifdef _WIN32
#include <windows.h>
#endif

// F2: menu użytkownika. Plik czytamy za każdym razem — człowiek edytuje go ręcznie i ma widzieć
// zmianę bez ponownego uruchomienia. Okno to lista poleceń z klawiszem; litera wybiera od razu,
// Enter wybiera bieżące, Esc zamyka. Polecenie biegnie dopiero po odpowiedzi na wszystkie
// `{ask:…}`, a wyjście trafia do podglądu z tytułem polecenia i kodem wyjścia na końcu, gdy nie
// był zerem. Po biegu panele w katalogu polecenia czytają się na nowo — od tego jest `tend`.
// Wszystko to statyczne składowe `Panels::UserMenu`, prywatnej klasy zagnieżdżonej ekranu —
// potrzebują jego zasłon, `tend` i `trigger`, a nikt spoza ekranu wołać ich nie ma.
namespace twa::ui {

namespace {

// **Scena to migawka**, nie uchwyt: wskazania wpisów należą do tabeli panelu i giną przy każdym
// odczycie katalogu. Składamy ją tuż przed użyciem i nie trzymamy przez żadne okno — okno trzyma
// podręcznik i numer polecenia, a scenę bierze na nowo, gdy człowiek naciśnie Enter.
Scene staged(const Panels& panels) {
    const std::shared_ptr<Panel>& mine = panels.active();
    const std::shared_ptr<Panel>& theirs = mine == panels.right() ? panels.left() : panels.right();

    Scene made;

    made.entry = mine->current();
    made.marked = mine->marked();
    made.where = mine->where();
    made.other = theirs->current();
    made.other_marked = theirs->marked();
    made.other_where = theirs->where();

    return made;
}

// Skrypt idzie do pliku tymczasowego pod losową nazwą i do powłoki systemu: `sh` na POSIX-ie,
// `cmd /c` w Windows — z `@echo off` na czele, bo `cmd` bez tego wypisuje każdy wiersz, zanim go
// wykona, i z `chcp 65001`, bo skrypt jest w UTF-8, a `cmd` czyta resztę pliku w stronie kodowej
// konsoli: bez tego ścieżka z „Żywot Briana" docierała do programu zepsuta. **Pisze pula**, z prawami
// tylko dla właściciela ustawionymi przed pierwszym bajtem. Plik powstaje **wyłącznie nowy**
// (`Mode::exclusive`) — nazwa w katalogu tymczasowym, który podstawiony wcześniej plik albo
// dowiązanie przejęłyby przy zwykłym otwarciu. Obietnica oddaje ścieżkę gotowego skryptu.
talcite::Promise<std::filesystem::path> scripted(const std::string& body) {
    // Nazwa z losowości systemu, nie z `mt19937` zasianego przez `random_device` — tamto na MinGW
    // potrafiło dawać ten sam ciąg przy każdym uruchomieniu, a wtedy dwa egzemplarze twa trafiały
    // na tę samą nazwę i drugi dostawał odmowę `Mode::exclusive`.
    std::uint64_t roll = 0;

    for (const std::byte one : talcite::random(8)) roll = (roll << 8) | std::to_integer<std::uint64_t>(one);

#ifdef _WIN32
    const std::filesystem::path where = talcite::fs::temp() / ("twa-" + std::to_string(roll) + ".cmd");
    const std::string whole = "@echo off\r\nchcp 65001 >nul\r\n" + body;
#else
    const std::filesystem::path where = talcite::fs::temp() / ("twa-" + std::to_string(roll) + ".sh");
    const std::string whole = body;
#endif

    const talcite::Bytes bytes = talcite::bytes(whole);

    return talcite::fs::open(where, talcite::fs::Mode::exclusive)
        .then([where](talcite::fs::File file) {
            return talcite::fs::rights(where, std::filesystem::perms::owner_all).then([file] { return file; });
        })
        .then([bytes](talcite::fs::File file) {
            return file.write(0, bytes).then([file](std::size_t) mutable { file.close(); });
        })
        .then([where] { return where; });
}

// Skrypt po biegu znika w puli; pętla nie czeka, a gdyby się nie udało, zostaje plik w katalogu
// tymczasowym — tak samo jak po `Rewrite::drop`.
void cleared(const std::filesystem::path& script) {
    if (!script.empty()) talcite::fs::erase(script).start();
}

// Pauza na końcu skryptu terminalowego: po cudzym programie ekran odmalowuje się od razu i jego
// wyjście zniknęłoby, zanim człowiek je przeczyta. MC ma na to ustawienie `pause_after_run`; my na
// razie zawsze. Napis idzie z `Lang`, ale do skryptu — więc w cudzysłowie powłoki, bez `{}`.
std::string paused(const std::string& said) {
#ifdef _WIN32
    return "echo.\r\necho " + said + "\r\npause >nul\r\n";
#else
    return "printf '\\n%s' " + twa::quoted(said) + "\nread twa_pause\n";
#endif
}

talcite::Command cooked(const std::filesystem::path& script, const std::filesystem::path& where) {
    talcite::Command made;

#ifdef _WIN32
    // `cmd` z katalogu systemowego, a nie z samej nazwy: Windows szuka programu najpierw w katalogu
    // bieżącym, a ten w menedżerze plików bywa cudzym katalogiem z własnym `cmd.exe`.
    std::wstring system(MAX_PATH, L'\0');

    const UINT much = GetSystemDirectoryW(system.data(), static_cast<UINT>(system.size()));

    system.resize(much > 0 && much < MAX_PATH ? much : 0);

    made.program = system.empty() ? std::filesystem::path{"cmd"} : std::filesystem::path{system} / "cmd.exe";
    made.arguments = {"/c", talcite::fs::to_string(script)};
#else
    made.program = "sh";
    made.arguments = {talcite::fs::to_string(script)};
#endif

    made.where = where;
    made.merge = true;

    return made;
}

struct Run {
    talcite::Child child;
    talcite::Bytes got;
    talcite::Exit exit;
    std::filesystem::path script;
};

// Wyjście zbieramy do końca, okno po oknie, bo `Feed` podglądu jest swobodnego dostępu i nie
// przyjmie strumienia. Pusta paczka to koniec strumienia.
talcite::Promise<void> drained(std::shared_ptr<Run> run) {
    return run->child.read(1 << 16).then([run](talcite::Bytes got) -> talcite::Promise<void> {
        if (got.empty()) return talcite::Promise<void>{[](auto done, talcite::Reject) { done(); }};

        run->got.insert(run->got.end(), got.begin(), got.end());

        return drained(run);
    });
}

// Pytania `{ask:…}` zbieramy **przed** podstawieniem, bo okno nie zatrzymuje programu —
// odpowiedź przychodzi z zamknięcia okna, a `expanded` chce jej od ręki. Każde pytanie pada raz,
// choćby stało w kilku wierszach; odwołanie któregokolwiek odwołuje całe polecenie. Bieg próbny
// z pustymi odpowiedziami sprawdza resztę makr, zanim ktokolwiek zacznie odpowiadać.
std::vector<std::string> prompted(const Handbook::Command& one, const Scene& scene) {
    std::vector<std::string> made;

    for (const std::string& line : one.run)
        for (const std::string& prompt : questions(line))
            if (std::find(made.begin(), made.end(), prompt) == made.end()) made.push_back(prompt);

    Answers blank;

    for (const std::string& prompt : made) blank[prompt] = {};

    for (const std::string& line : one.run) (void)expanded(line, scene, blank);

    return made;
}

}

// Podręcznik czyta pula — także to, czy leży u użytkownika, czy obok programu (`paths::fetched`);
// menu staje po obrocie pętli. Plik, którego nie ma albo nie da się przeczytać, daje ten sam
// komunikat co zepsuty, z przyczyną pod spodem.
void Panels::UserMenu::open(Panels& panels) {
    const std::filesystem::path where = Handbook::where();

    panels.tend(paths::fetched(where.filename())
                    .then([](std::optional<talcite::Bytes> got) {
                        if (!got) throw talcite::Trouble{"The file does not exist."};

                        return std::move(*got);
                    })
                    .here()
                    .then([&panels, where](talcite::Bytes bytes) { offered(panels, where, bytes); })
                    .fail([&panels, where](const std::exception& why) {
                        if (cancelled(why)) return;

                        failed(*panels.modals_,
                               filled(Lang::instance().get("error", "handbook"), {talcite::fs::to_string(where)}) + "\n" +
                                   why.what());
                    }),
                {});
}

// Menu z przeczytanego podręcznika: polecenia pasujące do sceny, na domyślnym.
void Panels::UserMenu::offered(Panels& panels, const std::filesystem::path& where, const talcite::Bytes& bytes) {
    const Lang& said = Lang::instance();

    std::shared_ptr<Handbook> book;
    std::vector<const Handbook::Command*> these;
    const Handbook::Command* first = nullptr;

    try {
        book = std::make_shared<Handbook>(codecs::json().decoded(bytes));

        const Scene now = staged(panels);

        these = book->shown(now);
        first = book->preferred(now);
    } catch (const std::exception& why) {
        failed(*panels.modals_, filled(said.get("error", "handbook"), {talcite::fs::to_string(where)}) + "\n" +
                                   why.what());

        return;
    }

    if (these.empty()) {
        noted(*panels.modals_, said.get("handbook", "title"), said.get("handbook", "none"), nullptr);

        return;
    }

    // Formularz bez przycisków: lista sama jest odpowiedzią — Enter wybiera, Esc zamyka, litera
    // wybiera od razu.
    const auto made = std::make_shared<talcite::ui::Form>(said.get("handbook", "title"));
    const auto list = std::make_shared<talcite::ui::List>(
        talcite::ui::plenty, static_cast<int>(std::min(these.size(), std::size_t{16})));

    const std::weak_ptr<talcite::ui::Form> weak = made;

    const auto running = [&panels, weak, book](const Handbook::Command* one) {
        if (const auto kept = weak.lock()) kept->close();

        run(panels, book, *one);
    };

    for (const Handbook::Command* one : these) {
        const std::string head = one->key.empty() ? std::string{" "} : one->key;
        const auto item = std::make_shared<talcite::ui::ListItem>(head + "  " + one->text);

        (void)item->on<talcite::ui::PickEvent>([running, one](talcite::ui::PickEvent&) {
            running(one);

            return true;
        });

        list->children().add(item);

        if (one == first) list->current(*item);
    }

    made->body()->children().add(list);

    escapable(*made);

    (void)made->on<talcite::ui::KeyEvent>([running, these](talcite::ui::KeyEvent& what) {
        if (what.mods().ctrl || what.mods().alt) return false;

        const char32_t letter = what.key().letter();

        if (letter == 0) return false;

        for (const Handbook::Command* one : these) {
            std::size_t at = 0;

            if (!one->key.empty() && talcite::utf8::decode(one->key, at) == letter) {
                running(one);

                return true;
            }
        }

        return false;
    });

    panels.modals_->open(made);

    list->focus();
}

// Bieg polecenia: pytania, podstawienie, skrypt, proces, podgląd. Scena składa się dwa razy —
// do pytań i do podstawienia — bo między nimi stoją okna, a przez okna panel może się przeczytać.
void Panels::UserMenu::run(Panels& panels, std::shared_ptr<const Handbook> book, const Handbook::Command& one) {
    std::vector<std::string> prompts;

    try {
        prompts = prompted(one, staged(panels));
    } catch (const std::exception& why) {
        failed(*panels.modals_, why.what());

        return;
    }

    asked(panels, std::move(book), one, std::move(prompts), {});
}

// Jedno pytanie naraz: okno z pierwszym z tych, które zostały, a po jego zamknięciu z odpowiedzią —
// następne; bez pytań — bieg. „Cancel", Esc albo pusty napis kończą wszystko: polecenie bez
// odpowiedzi nie rusza. Podręcznik trzyma uchwyt okna, bo `one` wskazuje do jego środka, a okna
// pytań przeżywają wołającego. Dawniej krok był funkcją trzymaną we wspólnym wskaźniku, która
// trzymała samą siebie słabo, żeby nie zrobić cyklu; nazwana funkcja cyklu nie ma z czego zrobić.
void Panels::UserMenu::asked(Panels& panels, std::shared_ptr<const Handbook> book, const Handbook::Command& one,
                             std::vector<std::string> left, Answers answers) {
    if (left.empty()) {
        ran(panels, one, answers);

        return;
    }

    const auto window = std::make_shared<Prompt>(Lang::instance().get("handbook", "ask"), left.front(), "");
    const std::weak_ptr<Prompt> weak = window;

    (void)window->on<talcite::ui::CloseEvent>(
        [&panels, book, &one, left, answers, weak](talcite::ui::CloseEvent&) mutable {
            const auto told = weak.lock();

            if (!told || !told->changed()) return false;

            answers[left.front()] = told->value();
            left.erase(left.begin());

            asked(panels, book, one, std::move(left), std::move(answers));

            return false;
        });

    panels.modals_->open(window);
}

// Podstawienie i bieg — w terminalu albo do podglądu.
void Panels::UserMenu::ran(Panels& panels, const Handbook::Command& one, const Answers& answers) {
    const Lang& said = Lang::instance();

    const Scene now = staged(panels);

    std::string body;

    for (const std::string& line : one.run) {
        try {
            body += expanded(line, now, answers);
        } catch (const std::exception& why) {
            failed(*panels.modals_, why.what());

            return;
        }

        body += '\n';
    }

    // **Terminal albo podgląd.** Domyślnie program dostaje terminal, jak w MC; `view`
    // kieruje wyjście do podglądu. Terminal oddaje ten, kto go ma: ekran mówi `HandEvent`,
    // a słucha go `Program` (`Term::execute`). Zdarzenie biegnie od razu, więc bieg terminalowy
    // trwa tu i teraz — `trigger` wraca, gdy program skończy — i po nim od razu czytamy panele
    // stojące w katalogu polecenia, bez obietnic i bez `tend`. Nikt nie wziął zdarzenia — nie ma
    // terminala. Dawniej ekran trzymał podaną funkcję (handing), jedną i bez możliwości
    // posłuchania przez kogoś drugiego.
    if (!one.view) {
        // Skrypt pisze pula; terminal oddajemy dopiero, gdy leży na dysku. Sam bieg w terminalu
        // trzyma pętlę, dopóki cudzy program nie skończy — to nie czekanie na dysk, tylko oddanie
        // terminala, jak w MC.
        const std::filesystem::path where = now.where;

        panels.tend(scripted(body + paused(said.get("handbook", "pause")))
                        .here()
                        .then([&panels, where](std::filesystem::path script) {
                            HandEvent handed{cooked(script, where)};

                            bool taken = false;

                            try {
                                taken = panels.trigger(handed);
                            } catch (const std::exception& why) {
                                cleared(script);

                                failed(*panels.modals_, why.what());

                                return;
                            }

                            cleared(script);

                            if (!taken) {
                                failed(*panels.modals_, "The screen has no terminal to hand the command to.");

                                return;
                            }

                            panels.revisit(where);
                        })
                        .fail([&panels](const std::exception& why) {
                            if (cancelled(why)) return;

                            failed(*panels.modals_, why.what());
                        }),
                    {});

        return;
    }

    const auto run = std::make_shared<Run>();

    const std::string title = one.text;
    const std::filesystem::path where = now.where;

    talcite::Promise<void> what =
        scripted(body)
            .then([run, where](std::filesystem::path script) {
                run->script = std::move(script);

                return talcite::Child::start(cooked(run->script, where));
            })
            .then([run](talcite::Child child) {
                run->child = child;

                return drained(run);
            })
            .then([run] { return run->child.wait(); })
            .then([run](talcite::Exit exit) { run->exit = exit; });

    panels.tend(what.here()
            .then([&panels, run, title] {
                cleared(run->script);

                if (run->exit.code != 0) {
                    const std::string tail =
                        "\n" + filled(Lang::instance().get("handbook", "code"), {std::to_string(run->exit.code)}) + "\n";

                    const talcite::Bytes told = talcite::bytes(tail);

                    run->got.insert(run->got.end(), told.begin(), told.end());
                }

                OutputEvent shown{title, std::move(run->got)};

                (void)panels.trigger(shown);
            })
            .fail([&panels, run](const std::exception& why) {
                cleared(run->script);

                if (cancelled(why)) return;

                failed(*panels.modals_, why.what());
            }),
         where);
}

}
