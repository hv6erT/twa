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

// The start screen for a damaged settings file: one question with three answers, Repair, Restore
// defaults and Skip. It stands before any other screen exists, because the panels are built from
// the settings, and retuning them after a repair would be a second road to what an ordinary start
// already gives. Once the question is settled the screen raises `DoneEvent`; whoever assembles
// the program knows what comes next.
//
// Skip starts on the built-in settings and resolves nothing: the file stays untouched and saving
// keeps refusing. A repair that fails comes back to the question with a note on what went wrong.
// Esc means Skip; the question has no "stay", because there is nowhere to stay.
struct Mend::Held {
    Mend& owner;
    Settings& settings;

    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    std::optional<talcite::Promise<void>> mending;

    Held(Mend& given, Settings& mended) : owner(given), settings(mended) {}

    // Opens the question about the damaged file, naming its path, with `note` (the reason a repair
    // failed) appended when there is one. Each button and Esc close the message and act.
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

    // Carries out the chosen answer. Repair and restore finish on the loop thread, so `DoneEvent`
    // is raised only from there. Whoever assembles the program reads the language anew: the file
    // may name a different one, and the repair screen does not switch `Lang`.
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

    // Tells whoever listens on the screen that the question is settled.
    void done() {
        DoneEvent what;

        (void)owner.trigger(what);
    }
};

// Builds the screen in the given skin and opens the question at once.
Mend::Mend(Settings& settings, const talcite::ui::Skin& worn) : kept_(std::make_unique<Held>(*this, settings)) {
    children().add(kept_->modals);
    skin(worn);

    kept_->asked();
}

Mend::~Mend() = default;

}
