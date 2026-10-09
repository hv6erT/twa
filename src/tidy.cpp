#include "twa/panels.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/form.hpp"
#include "talcite/fs.hpp"
#include "talcite/gauge.hpp"
#include "talcite/message.hpp"
#include "talcite/promise.hpp"
#include "talcite/span.hpp"
#include "twa/history.hpp"
#include "twa/lang.hpp"
#include "twa/plan.hpp"
#include "twa/historydialog.hpp"
#include "twa/plandialog.hpp"

#include "batch.hpp"
#include "chronicle.hpp"
#include "den.hpp"
#include "dialogs.hpp"
#include "libraries.hpp"
#include "menus.hpp"
#include "planrows.hpp"
#include "promises.hpp"
#include "searches.hpp"
#include "tallies.hpp"

// **Uporządkuj** (L3a): biblioteka pod czynnym panelem, a gdy jej nie ma i katalog wygląda na filmy —
// nowa, z dziedziną i układem ze zgadnięcia, bez okna; potem plan na puli, okno planu, wykonanie
// na puli z paskiem i komunikat z wynikiem. Człowiek poznaje jedno pojęcie, nie dwa: „uporządkuj",
// a nie „najpierw zainicjuj bibliotekę".
namespace twa::ui {

namespace {

bool same(const std::filesystem::path& left, const std::filesystem::path& right) {
    return left.lexically_normal() == right.lexically_normal();
}

// Czy ścieżka leży w katalogu albo jest nim.
bool within(const std::filesystem::path& where, const std::filesystem::path& root) {
    const std::filesystem::path relative = where.lexically_normal().lexically_relative(root.lexically_normal());

    return !relative.empty() && *relative.begin() != "..";
}

template <typename T>
talcite::Promise<T> given(T value) {
    return talcite::Promise<T>{[value = std::move(value)](auto resolve, auto) { resolve(value); }};
}

talcite::Promise<void> done() {
    return talcite::Promise<void>{[](auto resolve, auto) { resolve(); }};
}

// Panele stojące w bibliotece czytają się na nowo: w korzeniu zostają, głębiej wracają do korzenia,
// bo ich katalog mógł właśnie zmienić nazwę.
void refreshed(Panels& panels, const std::filesystem::path& root) {
    for (const std::shared_ptr<Panel>& one : {panels.left(), panels.right()})
        if (within(one->where(), root)) panels.visit(one, same(one->where(), root) ? one->where() : root);
}

// Czy w planie cofnięcia jest co pokazać: coś do zrobienia albo kolizja, o której trzeba powiedzieć.
bool worth(const shelf::Plan& plan) {
    return std::any_of(plan.placements.begin(), plan.placements.end(), [](const shelf::Placement& one) {
        return one.standing == shelf::Standing::certain || one.standing == shelf::Standing::clashing;
    });
}

// Wynik szukania wpisu do cofnięcia albo ponowienia.
struct Sought {
    bool library = false;
    std::optional<shelf::Plan> plan;
    shelf::Entry entry;
};

// Plan dla wpisu: odwrotność wpisu cofnięcia to ponowienie, każdego innego — cofnięcie.
talcite::Promise<shelf::Plan> reversal(const shelf::History& history, const shelf::Entry& one) {
    const bool again = one.cause == shelf::Cause::undo;

    return shelf::reversed(history, one).then([again](shelf::Plan made) {
        if (again) made.cause = shelf::Cause::redo;

        return made;
    });
}

// Kolejni kandydaci po kolei: pierwszy, którego plan ma coś do pokazania. Wpis już cofnięty w całości
// daje plan „wszystko w porządku" i szukanie idzie dalej.
talcite::Promise<Sought> hunted(shelf::History history, std::shared_ptr<const std::vector<shelf::Entry>> list,
                                std::shared_ptr<const std::vector<std::size_t>> order, std::size_t at) {
    if (at >= order->size()) return given(Sought{true, std::nullopt, {}});

    const shelf::Entry one = (*list)[(*order)[at]];

    return reversal(history, one).then([history, list, order, at, one](shelf::Plan plan) -> talcite::Promise<Sought> {
        if (worth(plan)) return given(Sought{true, std::move(plan), one});

        return hunted(history, list, order, at + 1);
    });
}

// Kandydaci, od najnowszego. **Cofnięcie** bierze czynności — porządkowanie, wrzucenie i ponowienie —
// a pomija cofnięcia (drugie Ctrl+Z nie ponawia) i zmiany spoza twa (nie mają odwrotności).
// **Ponowienie** bierze same cofnięcia z ogona historii — zrobione po ostatniej czynności, jak
// w edytorze: nowa czynność ucina gałąź ponowień. Ponowienia pomija, bo ponowione cofnięcie ma plan
// pusty, a cofnięcie ponowienia to już Ctrl+Z.
std::vector<std::size_t> candidates(const std::vector<shelf::Entry>& list, bool again) {
    std::vector<std::size_t> made;

    std::size_t floor = 0;

    if (again)
        for (std::size_t at = list.size(); at > 0; --at)
            if (list[at - 1].cause == shelf::Cause::tidy || list[at - 1].cause == shelf::Cause::drop) {
                floor = at;

                break;
            }

    for (std::size_t at = list.size(); at > floor; --at) {
        const shelf::Cause cause = list[at - 1].cause;

        if (again ? cause == shelf::Cause::undo
                  : cause == shelf::Cause::tidy || cause == shelf::Cause::drop || cause == shelf::Cause::redo)
            made.push_back(at - 1);
    }

    return made;
}

// Korzeń biblioteki i jej wpisy; pusty korzeń to brak biblioteki.
using Chronicled = std::pair<std::filesystem::path, std::vector<shelf::Entry>>;

// Powrót do stanu po wpisie: późniejsze wpisy cofane po kolei, od najnowszego, każdy własnym wpisem.
struct Walk {
    shelf::History history;
    std::vector<shelf::Entry> later;
    std::size_t at = 0;
    std::shared_ptr<shelf::Tally> tally;
    std::weak_ptr<talcite::ui::Span> said;
    std::optional<std::pair<std::uint64_t, std::filesystem::path>> stopped;
};

talcite::Promise<void> walked(const std::shared_ptr<Walk>& walk) {
    if (walk->at >= walk->later.size() || walk->tally->halted.load()) return done();

    const shelf::Entry one = walk->later[walk->at];

    return reversal(walk->history, one).here().then([walk, one](shelf::Plan plan) -> talcite::Promise<void> {
        if (const auto kept = walk->said.lock())
            kept->text(filled(Lang::instance().get("history", "returning"),
                              {std::to_string(walk->at + 1), std::to_string(walk->later.size())}));

        // Kolizja zatrzymuje łańcuch przed wykonaniem — dalsze cofnięcia stały by na niepewnym.
        for (const shelf::Placement& placement : plan.placements)
            if (placement.standing == shelf::Standing::clashing) {
                walk->stopped = std::pair{one.number, placement.to};

                return done();
            }

        if (!worth(plan)) {
            ++walk->at;

            return walked(walk);
        }

        // Następny wpis liczy się na pętli: `here` w `walked` potrzebuje jej wątku. Wpis przerwany
        // w trakcie nie liczy się do cofniętych.
        return shelf::carried(walk->history, std::move(plan), walk->tally)
            .here()
            .then([walk](const std::optional<shelf::Entry>&) {
                if (!walk->tally->halted.load()) ++walk->at;

                return walked(walk);
            });
    });
}

}

// Szukanie w źródłach z bieżących ustawień, przy każdym porządkowaniu i każdym otwarciu karty — zmiana
// w opcjach działa od razu. Liczba wyników trzyma się granic strony opcji także wtedy, gdy plik poprawiono ręką.
//
// **Lista źródeł dziedziny** w `metadata`: filmy i seriale — `films`, muzyka — `music`. Książki listy nie
// mają, bo nie ma jeszcze źródła, które by je znało.
std::string_view listed_in(shelf::Realm realm) {
    switch (realm) {
        case shelf::Realm::film: return "films";
        case shelf::Realm::music: return "music";
        case shelf::Realm::book: return {};
    }

    return {};
}

// Czy źródło zna któryś rodzaj dziedziny — strona opcji proponuje w liście dziedziny tylko takie.
bool serves(const shelf::Source& one, shelf::Realm realm) {
    for (int at = 0; at <= static_cast<int>(shelf::Kind::cycle); ++at) {
        const auto kind = static_cast<shelf::Kind>(at);

        if (shelf::has(shelf::kinds(realm), kind) && one.suits(kind)) return true;
    }

    return false;
}

// **Źródła z listy dziedziny, w jej kolejności** (L4): tylko te, które człowiek wymienił, i tylko
// raz każde; nazwy, których program nie zna, odpadają. Pusta lista to „nigdzie" — sieć nie rusza.
shelf::Search searched(const Settings& settings, const std::vector<talcite::Seam<shelf::Source>>& sources,
                       shelf::Realm realm) {
    shelf::Search made;

    const std::string_view list = listed_in(realm);

    const std::vector<std::string> names =
        list.empty() ? std::vector<std::string>{} : settings.get<std::vector<std::string>>("metadata", std::string{list});

    for (const std::string& name : names) {
        const auto found = std::find_if(sources.begin(), sources.end(), [&name](const talcite::Seam<shelf::Source>& one) {
            return one.provider().id() == name;
        });

        const bool twice = std::any_of(made.sources.begin(), made.sources.end(), [&name](const talcite::Seam<shelf::Source>& one) {
            return one.provider().id() == name;
        });

        if (found != sources.end() && !twice) made.sources.push_back(*found);
    }

    made.tongue = shelf::Tongue{Lang::spoken(settings.get<std::string>("metadata", "language")),
                                Lang::spoken(settings.get<std::string>("metadata", "fallback"))};
    made.most = static_cast<std::size_t>(std::clamp(settings.get<int>("metadata", "results"), 1, 50));

    return made;
}

// **Biblioteka z rozpoznania**, bez okna: dziedzina filmy, układ ze zgadnięcia (bez NFO — neutralny),
// `.twa` na dysku, a po nim wpis w spisie bibliotek w ustawieniach. Wspólne dla Alt+U na katalogu spoza
// biblioteki i dla `shelf.recognize = auto` przy samym wejściu (L4). Na pętli, bo pisze ustawienia.
talcite::Promise<shelf::Library> Panels::established(std::filesystem::path where, shelf::Inspection guess) {
    const codecs::Json json = codecs::json();

    const shelf::Library made{where, guess.layout.value_or(shelf::Layout::neutral), guess.realm.value_or(shelf::Realm::film)};

    talcite::Promise<void> written = after_library_writes().then([made, json] { return shelf::founded(made, json); });

    library_written(written);

    // Do spisu znanych korzeni dopiero po założeniu: korzeń, któremu `.twa` się nie udało (nośnik
    // tylko do odczytu), nie zostaje w spisie i nie wraca przy każdych odwiedzinach.
    return written.here().then([this, made] {
        std::vector<shelf::Library> list = libraries(settings_);

        std::erase_if(list, [&made](const shelf::Library& one) { return same(one.root, made.root); });

        list.push_back(made);

        set_libraries(settings_, list);
        Menus::stored(*this);

        return made;
    });
}

void Panels::open_tidy() {
    // Na „Ten komputer" nie ma biblioteki pod panelem — a pusta ścieżka szukałaby jej od katalogu
    // bieżącego programu.
    if (active_->computer()) return;

    const Lang& said = Lang::instance();
    const std::filesystem::path where = active_->where();
    const codecs::Readers readers = readers_;
    const codecs::Xml xml = readers_.xml;
    const codecs::Json json = codecs::json();

    const std::string title = filled(said.get("plan", "title"), {talcite::fs::to_string(where.filename())});

    dropped(tidying_);

    // Okno na czas przeglądania biblioteki: przy kilku tysiącach pozycji plan liczy się sekundy,
    // a Anuluj zatrzymuje go, zamiast czekać na wynik, którego nikt już nie chce.
    const auto waiting = std::make_shared<talcite::ui::Message>(title, said.get("plan", "planning"), unboxed);
    const std::weak_ptr<talcite::ui::Message> weak = waiting;

    (void)buttoned(*waiting, "cancel")->on<talcite::ui::PickEvent>([this, weak](talcite::ui::PickEvent&) {
        dropped(tidying_);

        if (const auto kept = weak.lock()) kept->close();

        return true;
    });

    escapable(*waiting);

    modals_->open(waiting);

    const auto shut = [weak] {
        if (const auto kept = weak.lock()) kept->close();
    };

    // Okno z paskiem dopasowania, gdy stoi — zamyka je koniec dopasowania albo awaria.
    const auto matching = std::make_shared<std::weak_ptr<talcite::ui::Form>>();

    tidying_.emplace(
        shelf::found(where, json)
            .here()
            .then([this, where, xml, json](std::optional<shelf::Library> on) -> talcite::Promise<std::optional<shelf::Library>> {
                if (on.has_value()) return given(std::move(on));

                return talcite::fs::list(where)
                    .then([where, xml](std::vector<talcite::fs::Entry>) { return shelf::inspected(where, xml); })
                    .here()
                    .then([this, where](shelf::Inspection guess) -> talcite::Promise<std::optional<shelf::Library>> {
                        if (!guess.realm || !shelf::tidies(*guess.realm)) return given(std::optional<shelf::Library>{});

                        return established(where, guess).then([](shelf::Library made) { return std::optional{made}; });
                    });
            })
            .then([readers](std::optional<shelf::Library> on) -> talcite::Promise<std::optional<shelf::Plan>> {
                if (!on.has_value() || !shelf::tidies(on->realm)) return given(std::optional<shelf::Plan>{});

                return shelf::planned(*on, readers).then([](shelf::Plan made) { return std::optional{std::move(made)}; });
            })
            .here()
            .then([this, shut, matching, title](std::optional<shelf::Plan> made) -> talcite::Promise<void> {
                shut();

                if (!made.has_value()) {
                    (void)noted(*modals_, title, Lang::instance().get("plan", "films"), nullptr);

                    return done();
                }

                return assessed(std::move(*made), title, matching);
            })
            .fail([this, shut, matching](const std::exception& why) {
                if (const auto kept = matching->lock()) kept->close();

                if (cancelled(why)) return;

                shut();

                failed(*modals_, why.what());
            }));

    tidying_->start();
}

// **Dopasowanie w źródłach, potem okno planu** (L6c1) — wspólne dla porządkowania i wrzucenia.
// Pozycje do potwierdzenia idą do źródeł, a okno z paskiem mówi, ile z nich już przyszło. Przerwij
// kończy po pytaniach w locie i oddaje plan z tym, co zdążyło przyjść. Bez źródeł pytań nie ma —
// zostaje sama pamięć wyborów z `.twa/matches.json` (porządkowanie), więc okna z paskiem też nie ma.
// Plan bez pozycji do potwierdzenia idzie do okna od razu. Wrzucenie dostaje swój tytuł okna.
talcite::Promise<void> Panels::assessed(shelf::Plan plan, std::string title,
                                        std::shared_ptr<std::weak_ptr<talcite::ui::Form>> shown,
                                        std::vector<std::filesystem::path> these) {
    std::string named = plan.cause == shelf::Cause::drop ? title : std::string{};

    const bool doubtful = std::any_of(plan.placements.begin(), plan.placements.end(),
                                      [](const shelf::Placement& one) { return one.standing == shelf::Standing::doubtful; });

    if (!doubtful) {
        decided(std::move(plan), std::move(named), std::move(these));

        return done();
    }

    const Lang& said = Lang::instance();

    const auto tally = std::make_shared<shelf::Tally>();

    shelf::Search search = searched(settings_, sources_, plan.library.realm);

    if (!search.sources.empty()) {
        const auto progress = std::make_shared<talcite::ui::Form>(title);

        progress->body()->children().add(std::make_shared<Counted>(tally, "matching"));
        progress->body()->children().add(std::make_shared<Tallied>(50, tally));

        const auto halt = progress->buttons().add(said.get("dialog", "abort", "text"));

        if (std::size_t at = 0; !said.get("dialog", "abort", "key").empty())
            halt->keys().add(talcite::ui::Key{talcite::utf8::decode(said.get("dialog", "abort", "key"), at)});

        (void)halt->on<talcite::ui::PickEvent>([tally](talcite::ui::PickEvent&) {
            tally->halted.store(true);

            return true;
        });

        modals_->open(progress);

        *shown = progress;
    }

    return shelf::matched(std::move(plan), std::move(search), codecs::json(), tally)
        .here()
        .then([this, shown, named, these](shelf::Plan got) {
            if (const auto kept = shown->lock()) kept->close();

            decided(std::move(got), named, these);
        });
}

// **F5 i F6 do biblioteki** (L8). Gdy ustawienie `shelf.drop` mówi „układaj", cel jest katalogiem
// w bibliotece filmów, a żadne źródło nie leży w tej bibliotece, zamiast kopiowania jest wrzucenie
// z planem. W każdym innym razie — i przy każdej przeszkodzie w rozpoznaniu celu — zwykła kolejka,
// jak dotąd. Czy cel jest katalogiem i czy leży w bibliotece, mówi pula.
void Panels::delivered(std::vector<std::filesystem::path> these, std::filesystem::path to, bool moving) {
    const Batch::Action action = moving ? Batch::Action::move : Batch::Action::copy;
    const std::shared_ptr<Panel> from = active_;

    if (these.empty() || settings_.get<std::string>("shelf", "drop") != "place") {
        Batch::start(*this, action, std::move(these), std::move(to), from);

        return;
    }

    const codecs::Json json = codecs::json();

    tend(talcite::fs::kind(to)
             .then([to, json](talcite::fs::Kind kind) -> talcite::Promise<std::optional<shelf::Library>> {
                 if (kind != talcite::fs::Kind::folder) return given(std::optional<shelf::Library>{});

                 return shelf::found(to, json);
             })
             .here()
             .then([this, these, to, moving, action, from](std::optional<shelf::Library> on) {
                 const bool outside =
                     on.has_value() && std::none_of(these.begin(), these.end(), [&on](const std::filesystem::path& one) {
                         return within(one, on->root);
                     });

                 if (!outside || !shelf::tidies(on->realm)) {
                     Batch::start(*this, action, these, to, from);

                     return;
                 }

                 open_drop(*on, these, to, moving);
             })
             .fail([this, these, to, action, from](const std::exception& why) {
                 if (cancelled(why)) return;

                 Batch::start(*this, action, these, to, from);
             }),
         {});
}

// Plan wrzucenia na puli, z oknem na czas przeglądania, potem dopasowanie i okno planu. Okno planu ma
// dodatkowy przycisk „Zwykłe kopiowanie" (`offered`): wyjście do dawnej kolejki na każdy kłopot.
void Panels::open_drop(shelf::Library on, std::vector<std::filesystem::path> these, std::filesystem::path into,
                       bool moving) {
    const Lang& said = Lang::instance();

    const std::string title = filled(said.get("drop", "title"), {talcite::fs::to_string(on.root.filename())});

    // Nowe wrzucenie zastępuje to, które jeszcze się planuje — także jego okno: anulowane nie zamyka
    // go samo (anulowanie bywa też końcem ekranu), a jego Anuluj zrywałoby już nowe.
    if (const auto old = drop_note_.lock()) old->close();

    dropped(dropping_);

    const auto waiting = std::make_shared<talcite::ui::Message>(title, said.get("drop", "planning"), unboxed);
    const std::weak_ptr<talcite::ui::Message> weak = waiting;

    drop_note_ = waiting;

    (void)buttoned(*waiting, "cancel")->on<talcite::ui::PickEvent>([this, weak](talcite::ui::PickEvent&) {
        dropped(dropping_);

        if (const auto kept = weak.lock()) kept->close();

        return true;
    });

    escapable(*waiting);

    modals_->open(waiting);

    const auto matching = std::make_shared<std::weak_ptr<talcite::ui::Form>>();

    dropping_.emplace(shelf::dropped(on, these, into, moving, readers_)
                          .here()
                          .then([this, weak, matching, title, these](shelf::Plan made) {
                              if (const auto kept = weak.lock()) kept->close();

                              return assessed(std::move(made), title, matching, these);
                          })
                          .fail([this, weak, matching](const std::exception& why) {
                              if (const auto kept = matching->lock()) kept->close();

                              if (cancelled(why)) return;

                              if (const auto kept = weak.lock()) kept->close();

                              failed(*modals_, why.what());
                          }));

    dropping_->start();
}

// Wykonanie wybranego planu: pula przenosi, okno z paskiem pokazuje, ile zostało, a Przerwij kończy
// po bieżącej pozycji — wpis historii mówi potem, co zdążyło się stać. Na koniec komunikat z wynikiem
// i panele na bibliotece czytane na nowo: stojący w korzeniu zostaje, stojący głębiej wraca do
// korzenia, bo jego katalog mógł właśnie zmienić nazwę.
void Panels::carry(shelf::Plan plan, std::size_t undecided) {
    const Lang& said = Lang::instance();
    const codecs::Json json = codecs::json();

    const std::filesystem::path root = plan.library.root;
    const shelf::Cause cause = plan.cause;
    const char* titled = cause == shelf::Cause::tidy ? "plan" : cause == shelf::Cause::drop ? "drop" : "history";
    const std::string title = filled(said.get(titled, "title"), {talcite::fs::to_string(root.filename())});

    // Po wrzuceniu (L8) panel, z którego człowiek wrzucał, czyta się na nowo bez zaznaczeń — po F6
    // tego, co przeniesiono, już tam nie ma.
    std::filesystem::path source;

    if (cause == shelf::Cause::drop && !plan.placements.empty()) source = plan.placements.front().from.parent_path();

    const auto tally = std::make_shared<shelf::Tally>();

    // **Opisy i plakaty przed przenosinami** (L7): tylko przy porządkowaniu i wrzucaniu, i tylko wtedy, gdy
    // któraś pozycja pisze NFO albo chce plakatu — bez źródeł też, bo kandydat mógł przyjść
    // z pamięci dopasowania, a wtedy komunikat powie, że NFO powstało bez szczegółów. Jeden pasek na
    // oba etapy; Przerwij w pierwszym nie wykonuje niczego.
    const bool readying =
        (cause == shelf::Cause::tidy || cause == shelf::Cause::drop) &&
        std::any_of(plan.placements.begin(), plan.placements.end(), [](const shelf::Placement& one) {
            return one.pictured || std::any_of(one.steps.begin(), one.steps.end(), [](const shelf::Step& step) {
                       return std::holds_alternative<shelf::Wrote>(step);
                   });
        });

    const auto over = std::make_shared<std::atomic<bool>>(!readying);

    // Przy muzyce (L12d) obrazem jest okładka, nie plakat — te same zdania innym słowem.
    const bool covered = plan.library.realm == shelf::Realm::music;

    const auto progress = std::make_shared<talcite::ui::Form>(title);

    progress->body()->children().add(
        std::make_shared<Counted>(tally, covered ? "covering" : "readying", over, said.get(branch(cause), "carrying")));
    progress->body()->children().add(std::make_shared<Tallied>(50, tally));

    const auto halt = progress->buttons().add(said.get("dialog", "abort", "text"));

    if (std::size_t at = 0; !said.get("dialog", "abort", "key").empty())
        halt->keys().add(talcite::ui::Key{talcite::utf8::decode(said.get("dialog", "abort", "key"), at)});

    (void)halt->on<talcite::ui::PickEvent>([tally](talcite::ui::PickEvent&) {
        tally->halted.store(true);

        return true;
    });

    modals_->open(progress);

    const std::weak_ptr<talcite::ui::Form> weak = progress;

    dropped(carrying_);

    const auto ready = std::make_shared<shelf::Plan>();

    shelf::Search search = searched(settings_, sources_, plan.library.realm);

    talcite::Promise<shelf::Plan> prepared =
        readying ? shelf::readied(std::move(plan), std::move(search), images_, tally) : given(std::move(plan));

    carrying_.emplace(
        std::move(prepared)
            .then([over, ready, root, json, tally, xml = readers_.xml](shelf::Plan made) {
                over->store(true);

                *ready = made;

                return shelf::carried(shelf::History{root, json}, std::move(made), tally, xml);
            })
            .here()
            .then([this, weak, tally, root, title, cause, ready, readying, covered, source, undecided](const std::optional<shelf::Entry>& entry) {
                const Lang& said = Lang::instance();

                if (const auto kept = weak.lock()) kept->close();

                const std::string done = std::to_string(tally->done.load());
                const std::string whole = std::to_string(tally->whole.load());

                std::string text = tally->halted.load() ? filled(said.get("plan", "halted"), {done, whole})
                                                        : filled(said.get(branch(cause), "done"), {done, whole});

                // Bez wpisu nic nie ruszyło — nie ma ani pominiętych, ani czego cofać.
                if (entry && !entry->missed.empty())
                    text += "\n" + filled(said.get("plan", "missed"), {std::to_string(entry->missed.size())});

                // Czego źródła nie dały: szczegółów do NFO (NFO powstało z karty wyszukiwania) albo plakatu.
                if (readying && !tally->halted.load()) {
                    std::size_t undescribed = 0;
                    std::size_t unpostered = 0;

                    for (const shelf::Placement& one : ready->placements) {
                        const bool noting = std::any_of(one.steps.begin(), one.steps.end(), [](const shelf::Step& step) {
                            return std::holds_alternative<shelf::Wrote>(step);
                        });
                        const bool postered = std::any_of(one.steps.begin(), one.steps.end(), [](const shelf::Step& step) {
                            const auto* moved = std::get_if<shelf::Moved>(&step);

                            return moved != nullptr && shelf::inside_incoming(moved->from);
                        });

                        if (noting && !one.described) ++undescribed;
                        if (one.pictured && !postered) ++unpostered;
                    }

                    if (undescribed > 0) text += "\n" + filled(said.get("plan", "undescribed"), {std::to_string(undescribed)});
                    if (unpostered > 0) text += "\n" + filled(said.get("plan", covered ? "uncovered" : "unpostered"), {std::to_string(unpostered)});
                }

                // Pewne same (L10): komunikat mówi, ile czeka, a Pokaż otwiera okno planu z resztą —
                // policzone bez sieci, z pamięci, którą dopasowanie przed chwilą zapisało.
                const bool rest = undecided > 0 && !tally->halted.load();

                if (rest) text += "\n" + filled(said.get("rest", "waiting"), {std::to_string(undecided)});

                const auto message = noted(*modals_, title, text, nullptr);

                if (rest) {
                    const auto more = buttoned_as(*message, "rest", "show");
                    const std::weak_ptr<talcite::ui::Message> held = message;

                    (void)more->on<talcite::ui::PickEvent>([this, held, root](talcite::ui::PickEvent&) {
                        if (const auto kept = held.lock()) kept->close();

                        remainder(root);

                        return true;
                    });
                }

                // Po porządkowaniu i wrzuceniu komunikat od razu proponuje cofnięcie — tą samą drogą co
                // Ctrl+Z, przez okno planu, tylko bez szukania wpisu.
                if ((cause == shelf::Cause::tidy || cause == shelf::Cause::drop) && entry && !entry->steps.empty()) {
                    const auto undo = buttoned_as(*message, "history", "revert");
                    const std::weak_ptr<talcite::ui::Message> held = message;
                    const std::uint64_t number = entry->number;

                    (void)undo->on<talcite::ui::PickEvent>([this, held, root, number](talcite::ui::PickEvent&) {
                        if (const auto kept = held.lock()) kept->close();

                        undo_entry(root, number);

                        return true;
                    });
                }

                refreshed(*this, root);

                // Kto czekał na ten plan — skrzynka, która wrzucała nim do biblioteki — dowiaduje się z wpisu.
                if (entry) {
                    CarriedEvent what{root, *entry};

                    (void)trigger(what);
                }

                if (!source.empty()) {
                    Filter whole;

                    whole.pattern = "*";
                    whole.only = false;

                    for (const std::shared_ptr<Panel>& one : {left_, right_})
                        if (same(one->where(), source)) one->mark(whole, false);

                    revisit(source);
                }
            })
            .fail([this, weak](const std::exception& why) {
                if (cancelled(why)) return;

                if (const auto kept = weak.lock()) kept->close();

                failed(*modals_, why.what());
            }));

    carrying_->start();
}

}

namespace twa::ui {

// Okno planu dla gotowego planu — porządkowania, wrzucenia, cofnięcia albo ponowienia — z tytułem, gdy go podano;
// wybór idzie do wykonania. Porządkowanie dostaje szukanie z bieżących ustawień, więc Enter na
// pozycji otwiera kandydatów; wybory człowieka idą do pamięci dopasowania **przed** wykonaniem, bo
// pamięć zna pozycje po ich dzisiejszych ścieżkach. Nieudany zapis pamięci wykonania nie wstrzymuje.
void Panels::offered(shelf::Plan plan, std::string title, std::vector<std::filesystem::path> these) {
    const bool tidying = plan.cause == shelf::Cause::tidy;
    const bool dropping = plan.cause == shelf::Cause::drop;

    std::optional<shelf::Search> search;

    if (tidying || dropping) search = searched(settings_, sources_, plan.library.realm);

    // Wrzucenie (L8) dostaje to, co człowiek wskazał (`these`), i pamięta cel, żeby „Zwykłe
    // kopiowanie" mogło wrócić do dawnej kolejki z tym samym wyborem.
    const std::filesystem::path into = plan.library.root / plan.into;
    const bool moving = plan.moving;

    const auto dialog = std::make_shared<PlanDialog>(std::move(plan), std::move(search), images_);
    const std::weak_ptr<PlanDialog> held = dialog;

    if (!title.empty()) dialog->title(std::move(title));

    // **„Wpisz klucz…"** (U2): gdy któremuś źródłu zabrakło klucza albo źródło go nie przyjęło, okno
    // planu ma przycisk, który je
    // zamyka i otwiera Opcje od razu na Kluczach. Plan bez klucza i tak nie wie więcej niż nazwy
    // z dysku, więc po wpisaniu klucza porządkuje się od nowa.
    const bool keyless = std::any_of(dialog->plan().hitches.begin(), dialog->plan().hitches.end(), [](const shelf::Hitch& one) {
        return one.why == shelf::SourceTrouble::Why::keyless || one.why == shelf::SourceTrouble::Why::refused;
    });

    if (keyless) {
        const std::shared_ptr<talcite::ui::Button> keyed = buttoned_as(*dialog, "plan", "keyed");

        (void)keyed->on<talcite::ui::PickEvent>([this, held](talcite::ui::PickEvent&) {
            if (const auto kept = held.lock()) kept->close();

            open_options("keys");

            return true;
        });
    }

    (void)dialog->on<talcite::ui::CloseEvent>([this, held, tidying](talcite::ui::CloseEvent&) {
        const auto kept = held.lock();

        if (!kept) return false;

        // Pustego wyboru nie ma: przycisk gaśnie przy zerze zaznaczonych.
        std::optional<shelf::Plan> chosen = kept->chosen();

        if (!chosen.has_value()) return false;

        if (!tidying) {
            carry(std::move(*chosen));

            return false;
        }

        tend(talcite::Promise<void>::all_settled(shelf::memorized(kept->plan(), codecs::json()))
                 .here()
                 .then([this, chosen = std::move(*chosen)] { carry(chosen); }),
             {});

        return false;
    });

    if (dropping) {
        const std::shared_ptr<talcite::ui::Button> plain = buttoned_as(*dialog, "drop", "plain");

        (void)plain->on<talcite::ui::PickEvent>([this, held, these, into, moving](talcite::ui::PickEvent&) {
            if (const auto kept = held.lock()) kept->close();

            Batch::start(*this, moving ? Batch::Action::move : Batch::Action::copy, these, into);

            return true;
        });
    }

    modals_->open(dialog);
}

// **Pewne same** (L10). Porządkowanie przy `certain` — z biblioteki, a bez jej wyjątku z `shelf.tidy` —
// nie otwiera okna planu, gdy jest co wykonać: pewne idą od razu, bo `carried` i tak wykonuje tylko
// pewne, a reszta czeka na „Pokaż" w komunikacie. Pamięci nie trzeba zapisywać: wyborów człowieka
// nie było, a odpowiedzi źródeł zapisało dopasowanie. Za pierwszym razem na bibliotece pytanie
// (`Unshown`); „Nie pytaj więcej" idzie do `library.json` jako `trusted`, tą samą drogą, co zapis
// z okna biblioteki, a wykonanie czeka na zapis. Wrzucenie, cofnięcie i plan bez pewnych — okno planu.
void Panels::decided(shelf::Plan plan, std::string title, std::vector<std::filesystem::path> these) {
    const std::optional<shelf::Tidy> told = shelf::tidy(settings_.get<std::string>("shelf", "tidy"));
    const shelf::Tidy way = plan.library.tidy.value_or(told.value_or(shelf::Tidy::plan));

    const std::size_t sure = shelf::certain(plan);

    if (plan.cause != shelf::Cause::tidy || way != shelf::Tidy::certain || sure == 0) {
        offered(std::move(plan), std::move(title), std::move(these));

        return;
    }

    const std::size_t rest = shelf::undecided(plan);

    if (plan.library.trusted) {
        carry(std::move(plan), rest);

        return;
    }

    const Lang& said = Lang::instance();

    const auto asked = std::make_shared<Unshown>(
        filled(said.get("plan", "title"), {talcite::fs::to_string(plan.library.root.filename())}), sure);
    const std::weak_ptr<Unshown> weak = asked;
    const auto held = std::make_shared<shelf::Plan>(std::move(plan));

    (void)asked->on<talcite::ui::CloseEvent>([this, weak, held, rest](talcite::ui::CloseEvent&) {
        const auto kept = weak.lock();

        if (!kept || !kept->answer()) return false;

        if (!*kept->answer()) {
            offered(*held, {});

            return false;
        }

        if (!kept->never()) {
            carry(*held, rest);

            return false;
        }

        shelf::Library trusted = held->library;

        trusted.trusted = true;

        talcite::Promise<void> written =
            after_library_writes().then([trusted, json = codecs::json()] { return shelf::founded(trusted, json); });

        library_written(written);

        tend(talcite::Promise<void>::all_settled(std::move(written)).here().then([this, held, rest] { carry(*held, rest); }), {});

        return false;
    });

    modals_->open(asked);
}

// „Pokaż" po porządkowaniu bez planu: okno planu z tym, co zostało — liczone jak soczewka, bez sieci,
// bo pamięć ma już odpowiedzi źródeł. Kandydatów w oknie da się dalej szukać, jak przy każdym planie.
void Panels::remainder(std::filesystem::path root) {
    const codecs::Json json = codecs::json();

    // Dziedzinę zna dopiero biblioteka z dysku, a ustawienia czyta się na pętli — więc szukanie dla
    // każdej dziedziny składamy tu, a w puli bierzemy to, które pasuje.
    std::map<shelf::Realm, shelf::Search> searches;

    for (const shelf::Realm one : shelf::realms()) searches.emplace(one, searched(settings_, sources_, one));

    dropped(tidying_);

    tidying_.emplace(
        shelf::found(root, json)
            .then([readers = readers_, searches = std::move(searches), json](
                      std::optional<shelf::Library> on) -> talcite::Promise<std::optional<shelf::Plan>> {
                if (!on.has_value()) return given(std::optional<shelf::Plan>{});

                return shelf::reckoned(*on, readers, searches.at(on->realm), json).then([](shelf::Plan made) { return std::optional{std::move(made)}; });
            })
            .here()
            .then([this](std::optional<shelf::Plan> made) {
                if (made.has_value()) offered(std::move(*made), {});
            })
            .fail([this](const std::exception& why) {
                if (cancelled(why)) return;

                failed(*modals_, why.what());
            }));

    tidying_->start();
}

void Panels::undo_library() { retraced(false); }

void Panels::redo_library() { retraced(true); }

// **Ctrl+Z i Ctrl+Y**: biblioteka pod czynnym panelem, jej wpisy i pierwszy kandydat, którego plan ma
// coś do pokazania (`candidates`, `hunted`). Okno planu idzie zawsze — z tytułem mówiącym, który
// wpis i z kiedy, bo Ctrl+Z z przyzwyczajenia potrafi trafić w porządkowanie sprzed tygodnia. Poza
// biblioteką klawisz nic nie robi; w bibliotece bez czego cofać — komunikat.
void Panels::retraced(bool again) {
    if (active_->computer()) return;

    const std::filesystem::path where = active_->where();
    const codecs::Json json = codecs::json();

    dropped(tidying_);

    tidying_.emplace(
        shelf::found(where, json)
            .then([json, again](std::optional<shelf::Library> on) -> talcite::Promise<Sought> {
                if (!on.has_value()) return given(Sought{});

                const shelf::History history{on->root, json};

                return history.entries().then([history, again](std::vector<shelf::Entry> list) {
                    const auto order = std::make_shared<const std::vector<std::size_t>>(candidates(list, again));

                    return hunted(history, std::make_shared<const std::vector<shelf::Entry>>(std::move(list)), order, 0);
                });
            })
            .here()
            .then([this, again, where](Sought got) {
                const Lang& said = Lang::instance();

                if (!got.library) return;

                if (!got.plan.has_value()) {
                    (void)noted(*modals_, said.get("command", again ? "redo" : "undo", "text"),
                                said.get(again ? "redo" : "undo", "none"), nullptr);

                    return;
                }

                const shelf::Cause cause = got.plan->cause;

                offered(std::move(*got.plan), filled(said.get(branch(cause), "title"),
                                                     {std::to_string(got.entry.number), told(got.entry)}));
            })
            .fail([this](const std::exception& why) {
                if (cancelled(why)) return;

                failed(*modals_, why.what());
            }));

    tidying_->start();
}

// Cofnięcie jednego, wskazanego wpisu — z komunikatu po porządkowaniu i z okna historii. Wpis cofnięcia
// cofa się ponowieniem.
void Panels::undo_entry(std::filesystem::path root, std::uint64_t number) {
    const codecs::Json json = codecs::json();

    dropped(tidying_);

    tidying_.emplace(
        shelf::History{root, json}
            .entries()
            .then([root, json, number](std::vector<shelf::Entry> list) -> talcite::Promise<Sought> {
                for (const shelf::Entry& one : list)
                    if (one.number == number)
                        return reversal(shelf::History{root, json}, one).then([one](shelf::Plan plan) {
                            return Sought{true, worth(plan) ? std::optional{std::move(plan)} : std::nullopt, one};
                        });

                return given(Sought{true, std::nullopt, {}});
            })
            .here()
            .then([this](Sought got) {
                const Lang& said = Lang::instance();

                if (!got.plan.has_value()) {
                    const bool again = got.entry.cause == shelf::Cause::undo;

                    (void)noted(*modals_, said.get("command", again ? "redo" : "undo", "text"),
                                said.get(again ? "redo" : "undo", "none"), nullptr);

                    return;
                }

                const shelf::Cause cause = got.plan->cause;

                offered(std::move(*got.plan), filled(said.get(branch(cause), "title"),
                                                     {std::to_string(got.entry.number), told(got.entry)}));
            })
            .fail([this](const std::exception& why) {
                if (cancelled(why)) return;

                failed(*modals_, why.what());
            }));

    tidying_->start();
}

// Okno historii biblioteki pod czynnym panelem; wybór z niego idzie do cofnięcia wpisu albo do powrotu.
void Panels::open_history() {
    if (active_->computer()) return;

    const std::filesystem::path where = active_->where();
    const codecs::Json json = codecs::json();

    dropped(tidying_);

    tidying_.emplace(
        shelf::found(where, json)
            .then([json](std::optional<shelf::Library> on) -> talcite::Promise<Chronicled> {
                if (!on.has_value()) return given(Chronicled{});

                const std::filesystem::path root = on->root;

                return shelf::History{root, json}.entries().then([root](std::vector<shelf::Entry> list) {
                    return Chronicled{root, std::move(list)};
                });
            })
            .here()
            .then([this](Chronicled got) {
                const Lang& said = Lang::instance();

                if (got.first.empty()) return;

                if (got.second.empty()) {
                    (void)noted(*modals_,
                                filled(said.get("history", "title"), {talcite::fs::to_string(got.first.filename())}),
                                said.get("history", "none"), nullptr);

                    return;
                }

                const std::filesystem::path root = got.first;
                const auto dialog = std::make_shared<HistoryDialog>(std::move(got.second), root);
                const std::weak_ptr<HistoryDialog> held = dialog;

                (void)dialog->on<talcite::ui::CloseEvent>([this, held, root](talcite::ui::CloseEvent&) {
                    const auto kept = held.lock();

                    if (!kept) return false;

                    if (const std::optional<std::uint64_t> one = kept->reverting()) undo_entry(root, *one);
                    if (const std::optional<std::uint64_t> one = kept->returning()) return_to(root, *one);

                    return false;
                });

                modals_->open(dialog);
            })
            .fail([this](const std::exception& why) {
                if (cancelled(why)) return;

                failed(*modals_, why.what());
            }));

    tidying_->start();
}

// **Powrót do stanu po wpisie**: cofnięcie po kolei wszystkich późniejszych wpisów, od najnowszego,
// łącznie z cofnięciami (cofnięcie cofnięcia to ponowienie) — tylko to daje dokładnie stan po
// wybranym. Zmiany spoza twa przeskakuje, bo nie mają odwrotności. Pyta raz, pokazuje pasek i numer
// cofanego wpisu; plan z kolizją zatrzymuje łańcuch przed wykonaniem, a komunikat mówi, gdzie stanął.
void Panels::return_to(std::filesystem::path root, std::uint64_t number) {
    const codecs::Json json = codecs::json();

    dropped(tidying_);

    tidying_.emplace(
        shelf::History{root, json}
            .entries()
            .here()
            .then([this, root, number, json](std::vector<shelf::Entry> list) {
                const Lang& said = Lang::instance();

                std::vector<shelf::Entry> later;

                for (auto one = list.rbegin(); one != list.rend(); ++one)
                    if (one->number > number && one->cause != shelf::Cause::outside) later.push_back(*one);

                const std::string title = filled(said.get("history", "title"), {talcite::fs::to_string(root.filename())});

                if (later.empty()) {
                    (void)noted(*modals_, title, filled(said.get("history", "returned"), {std::to_string(number)}), nullptr);

                    return;
                }

                const auto asked = std::make_shared<Question>(
                    title, filled(said.get("history", "asked"), {std::to_string(number), std::to_string(later.size())}), false,
                    std::vector<const char*>{"yes", "no"});
                const std::weak_ptr<Question> held = asked;

                (void)asked->on<talcite::ui::CloseEvent>([this, held, root, number, json, title,
                                                          later = std::move(later)](talcite::ui::CloseEvent&) {
                    const auto kept = held.lock();

                    if (!kept || kept->value() != "yes") return false;

                    const Lang& words = Lang::instance();

                    const auto walk = std::make_shared<Walk>(Walk{shelf::History{root, json}, later, 0,
                                                                  std::make_shared<shelf::Tally>(), {}, std::nullopt});

                    const auto progress = std::make_shared<talcite::ui::Form>(title);
                    const auto line = std::make_shared<talcite::ui::Span>(
                        filled(words.get("history", "returning"), {"1", std::to_string(later.size())}));

                    walk->said = line;

                    progress->body()->children().add(line);
                    progress->body()->children().add(std::make_shared<Tallied>(50, walk->tally));

                    const auto halt = progress->buttons().add(words.get("dialog", "abort", "text"));

                    if (std::size_t at = 0; !words.get("dialog", "abort", "key").empty())
                        halt->keys().add(talcite::ui::Key{talcite::utf8::decode(words.get("dialog", "abort", "key"), at)});

                    (void)halt->on<talcite::ui::PickEvent>([walk](talcite::ui::PickEvent&) {
                        walk->tally->halted.store(true);

                        return true;
                    });

                    modals_->open(progress);

                    const std::weak_ptr<talcite::ui::Form> shown = progress;

                    dropped(carrying_);

                    carrying_.emplace(walked(walk)
                                          .here()
                                          .then([this, walk, shown, root, number, title] {
                                              const Lang& said = Lang::instance();

                                              if (const auto open = shown.lock()) open->close();

                                              const std::string text =
                                                  walk->stopped ? filled(said.get("history", "stopped"),
                                                                         {std::to_string(walk->stopped->first),
                                                                          talcite::fs::to_string(walk->stopped->second)})
                                                  : walk->tally->halted.load()
                                                      ? filled(said.get("history", "halted"),
                                                               {std::to_string(walk->at), std::to_string(walk->later.size())})
                                                      : filled(said.get("history", "returned"), {std::to_string(number)});

                                              (void)noted(*modals_, title, text, nullptr);

                                              refreshed(*this, root);
                                          })
                                          .fail([this, shown](const std::exception& why) {
                                              if (cancelled(why)) return;

                                              if (const auto open = shown.lock()) open->close();

                                              failed(*modals_, why.what());
                                          }));

                    carrying_->start();

                    return false;
                });

                modals_->open(asked);
            })
            .fail([this](const std::exception& why) {
                if (cancelled(why)) return;

                failed(*modals_, why.what());
            }));

    tidying_->start();
}

}
