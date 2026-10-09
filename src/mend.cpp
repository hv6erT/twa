#include "twa/mend.hpp"

#include <cstddef>
#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "talcite/button.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/message.hpp"
#include "talcite/modals.hpp"
#include "talcite/promise.hpp"
#include "twa/event.hpp"
#include "twa/lang.hpp"
#include "dialogs.hpp"

namespace twa::ui {

// **Ekran startu przy uszkodzonym pliku ustawień**: jedno pytanie z trzema odpowiedziami — Napraw,
// Przywróć domyślne, Pomiń. Stoi, zanim powstanie jakikolwiek inny ekran, bo panele rodzą się
// z ustawień, a przestrajanie ich po naprawie byłoby drugą drogą do tego, co daje zwykły start.
// Po rozstrzygnięciu ekran mówi `DoneEvent`; co dalej, wie ten, kto składa program.
//
// Pomiń zaczyna na wbudowanych i niczego nie rozwiązuje: plik zostaje nietknięty, a zapis dalej
// odmawia. Naprawa, która się nie udała, wraca do pytania z dopiskiem, co poszło nie tak. Esc to
// Pomiń — pytanie nie ma „zostań", bo nie ma dokąd.
struct Mend::Held {
    Mend& owner;
    Settings& settings;

    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    std::optional<talcite::Promise<void>> mending;

    Held(Mend& given, Settings& mended) : owner(given), settings(mended) {}

    void asked(const std::string& note = {}) {
        const Lang& said = Lang::instance();

        std::string text = filled(said.get("settings", "damaged", "text"), {talcite::fs::to_string(settings.where())});

        if (!note.empty()) text += "\n\n" + note;

        const auto one = std::make_shared<talcite::ui::Message>(said.get("settings", "damaged", "title"), text, unboxed);
        const std::weak_ptr<talcite::ui::Message> weak = one;

        one->role("twa.error");

        for (const char* key : {"repair", "restore", "skip"}) {
            const std::shared_ptr<talcite::ui::Button> made = one->buttons().add(said.get("dialog", key, "text"));

            std::size_t at = 0;

            const std::string& letter = said.get("dialog", key, "key");

            if (!letter.empty()) made->keys().add(talcite::ui::Key{talcite::utf8::decode(letter, at)});

            (void)made->on<talcite::ui::PickEvent>([this, weak, key](talcite::ui::PickEvent&) {
                if (const auto kept = weak.lock()) kept->close();

                acted(key);

                return true;
            });
        }

        (void)one->on<talcite::ui::KeyEvent>([this, weak](talcite::ui::KeyEvent& what) {
            if (what.key().code() != talcite::ui::Code::escape) return false;

            if (const auto kept = weak.lock()) kept->close();

            acted("skip");

            return true;
        });

        modals->open(one);
    }

    // Naprawa i przywrócenie kończą na wątku pętli, więc dopiero stamtąd pada `DoneEvent`. Język
    // czyta na nowo ten, kto składa program — plik mógł mówić o innym, a ekran naprawy `Lang` nie
    // przestawia.
    void acted(std::string_view key) {
        if (key == "skip") {
            done();

            return;
        }

        mending.emplace((key == "repair" ? settings.repair() : settings.restore())
                            .here()
                            .then([this] { done(); })
                            .fail([this](const std::exception& why) { asked(why.what()); }));

        mending->start();
    }

    void done() {
        DoneEvent what;

        (void)owner.trigger(what);
    }
};

Mend::Mend(Settings& settings, const talcite::ui::Skin& worn) : kept_(std::make_unique<Held>(*this, settings)) {
    children().add(kept_->modals);
    skin(worn);

    kept_->asked();
}

Mend::~Mend() = default;

}
