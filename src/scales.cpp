#include "scales.hpp"

#include <exception>
#include <utility>

#include "twa/shelf.hpp"
#include "promises.hpp"

// **Wagi pozycji półki, po skanie.** Skan daje panelowi pozycje od razu, bez rozmiarów pojemników
// (A2.16), a wagi dochodzą tu: każdy katalog pozycji waży `shelf::weighed`, obietnicą z puli,
// a wynik wraca na pętlę i staje w kolumnie rozmiaru (`Panel::weighed`).
//
// **W locie jest stale `most` obietnic** — tyle, ile szalek. Jedna obietnica na całą półkę nie
// dałaby się przerwać w połowie; wszystkie naraz (`Promise::all`) to wątek na każdy katalog, bo
// pas `io` puli rodzi wątek na zadanie; ciąg `then` sklejony z góry schodzi przy starcie
// i anulowaniu rekurencyjnie przez wszystkie ogniwa. Tu każda zważona szalka zwalnia miejsce
// następnemu katalogowi, dopóki są katalogi.
//
// Szalki trzymają obietnice, bo porzucona nigdy by nie zadziałała. Skończoną szalkę zdejmujemy
// dopiero przy następnym obrocie (`start` i `freed`), a nie w jej własnym ciągu dalszym — ten
// niszczyłby ogniwo w środku jego biegu, tak jak w `Panels::tend`: szalka jest skończona po
// `finally`, a `freed` woła się wcześniej, z `then` albo `fail`.
//
// Wagi należą do jednych odwiedzin: `Panels::visit` zdejmuje poprzednie wagi panelu razem z jego
// odczytem, a zniszczenie wag **anuluje** ważenie w puli — `walk` sprawdza anulowanie po drodze.
// Panel wagi trzymają słabo.
namespace twa::ui {

Panels::Scales::Scales(const std::shared_ptr<Panel>& panel, std::vector<std::filesystem::path> folders)
    : panel_(panel), folders_(std::move(folders)) {}

Panels::Scales::~Scales() {
    for (Pan& one : pans_) one.promise.cancel();
}

void Panels::Scales::start() {
    std::erase_if(pans_, [](const Pan& one) { return *one.done; });

    while (busy_ < most && next_ < folders_.size()) {
        const std::filesystem::path folder = folders_[next_++];
        const std::weak_ptr<Scales> self = weak_from_this();
        const auto done = std::make_shared<bool>(false);

        ++busy_;

        talcite::Promise<void> made = shelf::weighed(folder)
                                          .here()
                                          .then([self, folder](std::uintmax_t size) {
                                              const std::shared_ptr<Scales> scales = self.lock();

                                              if (!scales) return;

                                              if (const std::shared_ptr<Panel> panel = scales->panel_.lock())
                                                  panel->weighed(folder, size);

                                              scales->freed();
                                          })
                                          .fail([self](const std::exception& why) {
                                              if (cancelled(why)) return;

                                              if (const std::shared_ptr<Scales> scales = self.lock()) scales->freed();
                                          })
                                          .finally([done] { *done = true; });

        made.start();

        pans_.push_back(Pan{std::move(made), done});
    }
}

// Katalog, którego nie da się zważyć, zostaje bez rozmiaru — i też zwalnia szalkę.
void Panels::Scales::freed() {
    --busy_;

    start();
}

}
