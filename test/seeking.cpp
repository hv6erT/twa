#include "twa/searchdialog.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/root.hpp"
#include "talcite/tick.hpp"
#include "talcite/modals.hpp"
#include "talcite/view.hpp"

#include "proving.hpp"
#include "stage.hpp"

using talcite::View;
using twa::ui::SearchDialog;
using twa::ui::Sought;

namespace {

// Okno żyje w zasłonach nad korzeniem, jak w programie — inaczej nie ma ogniska ani klawiszy.
struct Stage : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    std::shared_ptr<SearchDialog> window;

    explicit Stage(SearchDialog::Mode mode, Sought given = {}) : window(std::make_shared<SearchDialog>(mode, given)) {
        children().add(modals);
        (void)render({{0, 0}, {80, 24}});
        modals->open(window);
        (void)render({{0, 0}, {80, 24}});
    }
};

template <typename T>
void gathered(talcite::ui::Node& under, std::vector<T*>& into) {
    if (auto* one = dynamic_cast<T*>(&under)) into.push_back(one);

    for (std::size_t at = 0; at < under.children().many(); ++at) gathered<T>(*under.children()[at], into);
}

template <typename T>
std::vector<T*> all(talcite::ui::Node& under) {
    std::vector<T*> made;

    gathered<T>(under, made);

    return made;
}

talcite::ui::Tick* tick(talcite::ui::Node& under, const std::string& text) {
    for (talcite::ui::Tick* one : all<talcite::ui::Tick>(under))
        if (one->text() == text) return one;

    return nullptr;
}

}

// Okno szukania: pole wzorca z ogniskiem od razu, trzy przełączniki grzebienia i „wstecz";
// Enter to OK i `changed`, a `value` oddaje to, co wpisano. Okno nie szuka — oddaje zamiar.
TRIAL("Szukanie: okno F7 ma pole, cztery przełączniki, Enter zatwierdza, chosen oddaje zamiar") {
    Stage stage{SearchDialog::Mode::find};

    const View shown = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Search"));
    ought(anywhere(shown, "Enter search string:"));
    ought(anywhere(shown, "Case sensitive"));
    ought(anywhere(shown, "Regular expression"));
    ought(anywhere(shown, "Whole words"));
    ought(anywhere(shown, "Backwards"));
    ought(!anywhere(shown, "Replace all"));
    ought(!anywhere(shown, "replacement"));
    same(stage.window->mode(), SearchDialog::Mode::find);

    // Ognisko w polu: litery idą do wzorca — polskie jako znaki, nie po bajcie.
    typed(stage, "igła");

    talcite::ui::Tick* cased = tick(*stage.window, "Case sensitive");
    talcite::ui::Tick* backwards = tick(*stage.window, "Backwards");

    ought(cased != nullptr && backwards != nullptr);

    cased->ticked(true);
    backwards->ticked(true);

    ought(!stage.window->changed());

    pressed(stage, talcite::ui::Code::enter);

    ought(stage.window->changed());
    ought(stage.modals->current() == nullptr);

    const Sought got = stage.window->value();

    same(got.what, std::string{"igła"});
    same(got.with, std::string{});
    ought(got.how.cased);
    ought(!got.how.regex);
    ought(!got.how.whole);
    ought(got.backwards);
    ought(!got.all);
}

// Okno zamiany: drugie pole i „wszystkie" zamiast „wstecz"; wartości podane z zewnątrz stoją
// w polach — ekran pamięta ostatnie szukanie. Esc to Cancel: zamknięte, nie zatwierdzone.
TRIAL("Szukanie: okno F4 ma pole zamiany i wszystkie, wchodzi z tym, co było, Esc nie zatwierdza") {
    Sought was;

    was.what = "old";
    was.with = "new";
    was.how.regex = true;
    was.all = true;

    Stage stage{SearchDialog::Mode::replace, was};

    const View shown = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Replace"));
    ought(anywhere(shown, "Enter replacement string:"));
    ought(anywhere(shown, "Replace all"));
    ought(!anywhere(shown, "Backwards"));
    ought(anywhere(shown, "old"));
    ought(anywhere(shown, "new"));
    same(stage.window->mode(), SearchDialog::Mode::replace);

    const Sought got = stage.window->value();

    same(got.what, std::string{"old"});
    same(got.with, std::string{"new"});
    ought(got.how.regex);
    ought(got.all);
    ought(!got.backwards);

    pressed(stage, talcite::ui::Code::escape);

    ought(!stage.window->changed());
    ought(stage.modals->current() == nullptr);
}
