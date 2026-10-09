#include "twa/daemon.hpp"

#include <algorithm>
#include <exception>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/claim.hpp"
#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "talcite/listener.hpp"
#include "talcite/login.hpp"
#include "talcite/loop.hpp"
#include "talcite/promise.hpp"
#include "twa/fetch.hpp"
#include "twa/invitation.hpp"
#include "twa/talk.hpp"

#include "boxes.hpp"
#include "fetcher.hpp"
#include "friendships.hpp"
#include "presence.hpp"
#include "serving.hpp"

// **Demon udostępniania** (S1b): jeden na użytkownika, bez instalacji i bez praw administratora.
// Uruchamia go twa, gdy jest coś do roboty, i zostaje po zamknięciu twa, póki jakieś zaproszenie
// jest czynne. Tu: blokada jednej kopii, gniazdo lokalne w katalogu ulotnym, rozmowa z twa
// i zaproszenia z ich zapisem. Sieć (uścisk, serwowanie, majak, router) dojdzie w następnych
// częściach S1b — rozmowa ma już na nią miejsce.
//
// **Wszystko na jednej pętli.** Obietnice gniazda kończą się w puli, a stan demona — zaproszenia,
// rozmówcy, zapis — dotyka tylko wątek pętli (`on(loop)`), więc nie potrzebuje zamków.
//
// **Rozmowa**: pytanie `{"id": n, "ask": "…", …}`, odpowiedź `{"re": n, "ok": …}` albo
// `{"re": n, "error": "…"}`, zdarzenie `{"event": "…", …}` — do wszystkich rozmówców, po każdej
// zmianie zaproszeń, także cudzej. Rozmówca, którego system nie potwierdzi jako tego samego
// użytkownika, nie dostaje ani słowa. Na Windows system nie zawsze umie to powiedzieć (stary
// system, Wine); wtedy chroni sam katalog gniazda, prywatny dla konta.
//
// **Koniec**: na prośbę (`quit`) albo po ciszy — nikt nie rozmawia i żadne zaproszenie nie jest
// czynne przez `Pace::idle`. Zapis w toku kończy się przed wyjściem.
//
// **Start przy logowaniu** (`Place::again`): póki coś jest czynne, demon stoi na liście programów
// startujących z logowaniem użytkownika (`talcite::login`), żeby udostępnianie przeżyło ponowne
// uruchomienie komputera; gdy nic nie jest czynne — schodzi z niej. Koniec na prośbę przy czynnym
// zaproszeniu wpisu nie zdejmuje: zaproszenie dalej czeka. Kłopot z wpisem idzie zdarzeniem i nie
// wraca co obrót — następna próba dopiero przy następnej zmianie.
//
// **Znajomi** (S2c) mają swoją część (`Friendships`): demon daje im zapis, zdarzenia, znak komputera
// i adresy, a serwer sięga przez demona po znajomego, który przyszedł. Majak odpowiada też na
// etykiety znajomych, więc znajomy znajdzie nas w tej samej sieci bez adresu.
//
// **Skrzynki ze znajomymi** (S2d) mają swoją część (`Boxes`). Pytania o nie, na które odpowiedź
// zależy od znajomego, odpowiadają później (`replying_`) — rozmowa z twa idzie w tym czasie dalej.
namespace twa::share {

namespace {

namespace stdfs = std::filesystem;

constexpr const char* entry_name = "twad";

using talcite::json::Array;
using talcite::json::Member;
using talcite::json::Object;
using talcite::json::Value;

std::chrono::sys_seconds now() { return std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()); }

std::string text_of(const Value* one) { return one != nullptr && one->string() != nullptr ? *one->string() : std::string{}; }

struct Caller {
    Talk talk;
    std::optional<talcite::Promise<void>> listening;
};

class Daemon : public std::enable_shared_from_this<Daemon>, public Keeper, public Holder, public Herald {
public:
    Daemon(Place place, codecs::Json json, Pace pace, std::optional<Serving> serving, std::optional<Taking> taking,
           talcite::Loop& loop)
        : place_(std::move(place)), json_(std::move(json)), pace_(pace), serving_(std::move(serving)),
          taking_(std::move(taking)), loop_(loop), friendships_(*this, taking_, json_, pace_, loop_),
          boxes_(*this, friendships_, loop_) {}

    [[nodiscard]] Box* box(const std::string& id) override { return boxes_.box(id); }

    void suggested(Box made) override { boxes_.proposed(std::move(made)); }

    void boxed() override { boxes_.boxed(); }

    void unboxed(const std::string& id) override { boxes_.unboxed(id); }

    void parted(const std::string& kin) override { boxes_.forgotten(kin); }

    [[nodiscard]] Friend* kin(const std::string& id) override { return friendships_.kin(id); }

    void befriended(Friend made) override { friendships_.befriended(std::move(made)); }

    void friended() override { friendships_.friended(); }

    void unfriended(const std::string& id) override { friendships_.unfriended(id); }

    // Port serwera i adresy tego komputera: najpierw ze świata, potem z tej sieci.
    [[nodiscard]] Bearings bearings() override {
        Bearings made;

        if (!server_ || !presence_) return made;

        made.port = server_->mine().port();

        const Value where = presence_->where();

        for (const char* side : {"far", "near"})
            if (const Value* list = talcite::json::member(where, side); list != nullptr && list->array() != nullptr)
                for (const Value& each : *list->array())
                    if (each.string() != nullptr && made.reaches.size() < most_friend_reaches) made.reaches.push_back(*each.string());

        return made;
    }

    void stored() override { saved(); }

    [[nodiscard]] Invitation* labelled(const std::string& label) override {
        const auto found = std::find_if(invitations_.begin(), invitations_.end(),
                                        [&label](const Invitation& one) { return one.code.label == label; });

        return found == invitations_.end() ? nullptr : &*found;
    }

    [[nodiscard]] Invitation* identified(const std::string& id) override {
        const auto found = std::find_if(invitations_.begin(), invitations_.end(),
                                        [&id](const Invitation& one) { return one.id == id; });

        return found == invitations_.end() ? nullptr : &*found;
    }

    // Serwer zmienił użycie albo dziennik zaproszenia: zapis i zdarzenie, jak po pytaniu z twa.
    void touched() override { changed(); }

    [[nodiscard]] Fetch* fetch(const std::string& id) override {
        const auto found = std::find_if(fetches_.all.begin(), fetches_.all.end(), [&id](const Fetch& one) { return one.id == id; });

        return found == fetches_.all.end() ? nullptr : &*found;
    }

    [[nodiscard]] const std::string& person() const override { return fetches_.person; }

    // Pobieranie zmieniło zlecenie. Zmiana stanu — od razu; sam postęp — zapis i zdarzenie najwyżej
    // dwa razy na sekundę, żeby kawałki po 8 MiB w szybkiej sieci nie zalewały dysku i rozmówców.
    void touched(bool lasting) override {
        if (lasting) return fetched();

        progressed_ = true;
    }

    [[nodiscard]] Ending opened() {
        try {
            talcite::fs::make_folder(place_.runtime).await();

            std::optional<talcite::Claim> claim = talcite::Claim::taken(lock_in(place_.runtime)).await();

            if (!claim) return Ending::already;

            claim_ = std::move(*claim);
            invitations_ = recalled(place_.state, json_).await();
            fetches_ = recalled_fetches(place_.state, json_).await();
            friendships_.recalled(recalled_friends(place_.state, json_).await());
            boxes_.recalled(recalled_boxes(place_.state, json_).await());
            gate_ = talcite::net::Listener{talcite::net::Address::local(talcite::fs::to_string(socket_in(place_.runtime)))};

            if (serving_) {
                server_.emplace(started(*serving_));
                presence_.emplace(*serving_, server_->mine().port(), json_, pace_, loop_);
            }

            if (taking_) fetcher_.emplace(*this, *taking_, json_, pace_, loop_);
        } catch (const std::exception&) {
            return Ending::failed;
        }

        quiet_ = std::chrono::steady_clock::now();

        accepted();

        return Ending::finished;
    }

    // Serwer na porcie z poprzedniego startu, póki wolny — adresy podane biorącym działają dalej;
    // inaczej na tym, który da system, zapamiętanym na następny raz. Port podany wprost nie ma pamięci.
    [[nodiscard]] Server started(Serving how) {
        if (how.where.port() != 0) return Server{*this, std::move(how), json_, loop_};

        if (const std::optional<std::uint16_t> before = recalled_port(place_.state, json_).await()) {
            Serving there = how;

            there.where.port(*before);

            try {
                return Server{*this, std::move(there), json_, loop_};
            } catch (const std::exception&) {
            }
        }

        Server made{*this, std::move(how), json_, loop_};

        kept_port(place_.state, json_, made.mine().port()).await();

        return made;
    }

    // Obieg pętli, aż demon skończy i zapis dobiegnie końca.
    void run() {
        while (!ending_ || saving_ || enrolling_) {
            if (loop_.turn() == 0) (void)loop_.bell().wait(pace_.tick);

            if (!ending_ && idle()) ending_ = true;

            // Postęp pobierania, którego jeszcze nie zapisano, idzie na dysk przed wyjściem — wznowienie
            // zacznie wtedy od tego miejsca, a nie od ostatniego zapisu sprzed pół sekundy.
            if (ending_ && progressed_) {
                progressed_ = false;
                saved();
            }

            synced();
            present();
            taken();

            if (!ending_) friendships_.synced();
        }

        gate_.close();

        if (fetcher_) fetcher_->close();

        friendships_.close();

        // Odpowiedzi, na które czekali rozmówcy, już nie dojdą — rozmowy kończą się niżej.
        for (auto& [number, one] : replying_) one.cancel();

        replying_.clear();

        // Zapomniane pobrania znikają z dysku do końca, zanim demon wyjdzie.
        for (talcite::Promise<void>& one : erasing_) {
            try {
                one.timeout(std::chrono::milliseconds{10'000}).await();
            } catch (const std::exception&) {
            }
        }

        if (presence_) presence_->close();

        if (server_) server_->close();

        for (auto& [number, one] : callers_) one->talk.close();

        callers_.clear();
        claim_.release();
    }

private:
    // Cisza: nikt nie rozmawia i nic nie jest czynne, dłużej niż `idle`.
    [[nodiscard]] bool idle() {
        const auto at = std::chrono::steady_clock::now();

        if (!callers_.empty() || busy() || (server_ && server_->visiting() > 0)) {
            quiet_ = at;

            return false;
        }

        return at - quiet_ >= pace_.idle;
    }

    [[nodiscard]] bool busy() const {
        const std::chrono::sys_seconds moment = now();

        const bool giving = std::any_of(invitations_.begin(), invitations_.end(), [moment](const Invitation& one) {
            const State now_in = state(one, moment);

            return now_in == State::active || now_in == State::stalled;
        });

        const bool taking = fetcher_ && std::any_of(fetches_.all.begin(), fetches_.all.end(),
                                                    [](const Fetch& one) { return stage(one) == Stage::waiting; });

        return giving || taking || friendships_.busy();
    }

    void accepted() {
        const std::weak_ptr<Daemon> weak = weak_from_this();

        talcite::Promise<void> next = gate_.accept(talcite::net::Patience{0})
                                          .on(loop_)
                                          .then([weak](talcite::net::Stream one) {
                                              const std::shared_ptr<Daemon> self = weak.lock();

                                              if (!self || self->ending_) return;

                                              self->welcomed(std::move(one));
                                              self->accepted();
                                          })
                                          .fail([weak](const std::exception&) {
                                              // Brama, która przestała przyjmować, to koniec demona: bez niej
                                              // twa nie ma jak go znaleźć, a druga kopia nie wstanie, póki ta
                                              // trzyma blokadę.
                                              if (const std::shared_ptr<Daemon> self = weak.lock()) self->ending_ = true;
                                          });

        accepting_.emplace(next);
        next.start();
    }

    void welcomed(talcite::net::Stream one) {
        if (!ours(one.kindred())) {
            one.close();

            return;
        }

        const int number = ++numbered_;

        callers_.emplace(number, std::make_shared<Caller>(Caller{Talk{std::move(one), json_}, std::nullopt}));

        listened(number);
    }

    void listened(int number) {
        const auto found = callers_.find(number);

        if (found == callers_.end()) return;

        const std::weak_ptr<Daemon> weak = weak_from_this();

        talcite::Promise<void> next = found->second->talk.heard()
                                          .on(loop_)
                                          .then([weak, number](std::optional<Value> got) {
                                              const std::shared_ptr<Daemon> self = weak.lock();

                                              if (!self) return;

                                              if (!got) {
                                                  self->left(number);

                                                  return;
                                              }

                                              self->answered(number, *got);
                                              self->listened(number);
                                          })
                                          .fail([weak, number](const std::exception&) {
                                              if (const std::shared_ptr<Daemon> self = weak.lock()) self->left(number);
                                          });

        found->second->listening.emplace(next);
        next.start();
    }

    void left(int number) {
        const auto found = callers_.find(number);

        if (found == callers_.end()) return;

        found->second->talk.close();
        callers_.erase(found);
    }

    [[nodiscard]] Invitation* invitation(const Value& asked) {
        const std::string id = text_of(talcite::json::member(asked, "invitation"));

        const auto found = std::find_if(invitations_.begin(), invitations_.end(),
                                        [&id](const Invitation& one) { return one.id == id; });

        return found == invitations_.end() ? nullptr : &*found;
    }

    [[nodiscard]] Value shown(const Invitation& one) const {
        Value made = described(one);

        made.object()->push_back(Member{"state", Value{std::string{named(state(one, now()))}}});

        return made;
    }

    [[nodiscard]] Value listing() const {
        Array made;

        for (const Invitation& one : invitations_) made.push_back(shown(one));

        return Value{std::move(made)};
    }

    // Odpowiedź na jedno pytanie: wynik albo kod odmowy.
    [[nodiscard]] std::pair<std::optional<Value>, std::string> handled(const std::string& ask, const Value& asked) {
        if (ask == "hello") {
            Object reply{{"version", Value{talk_version}}};

            if (server_) reply.push_back(Member{"port", Value{static_cast<std::int64_t>(server_->mine().port())}});

            if (presence_ && presence_->beacon())
                reply.push_back(Member{"beacon", Value{static_cast<std::int64_t>(*presence_->beacon())}});

            return {Value{std::move(reply)}, {}};
        }

        if (ask == "list") return {Value{Object{{"invitations", listing()}}}, {}};

        if (ask == "where") {
            if (!presence_) return {std::nullopt, "not-serving"};

            return {Value{Object{{"where", presence_->where()}}}, {}};
        }

        if (ask == "invite") {
            const Value* wanted = talcite::json::member(asked, "proposal");

            std::optional<Proposal> proposal = wanted != nullptr ? proposed(*wanted) : std::nullopt;

            if (!proposal) return {std::nullopt, "bad"};

            invitations_.push_back(fresh(std::move(*proposal), invitations_, now()));

            const Invitation& made = invitations_.back();

            Value reply{Object{{"invitation", shown(made)}, {"code", Value{spelled(made.code)}}}};

            changed();

            return {std::move(reply), {}};
        }

        if (ask == "quit") return {Value{Object{}}, {}};

        // Sito zmienione w twa: następne lasy pobrań przesiewa już nowe.
        if (ask == "sieve") {
            if (!fetcher_) return {std::nullopt, "not-taking"};

            fetcher_->sieved(sieve_from(asked));

            return {Value{Object{}}, {}};
        }

        // Ustawienie „start przy logowaniu" zmienione w twa: wpis dogoni je przy następnym obrocie.
        if (ask == "autostart") {
            const Value* on = talcite::json::member(asked, "on");

            if (on == nullptr || on->boolean() == nullptr) return {std::nullopt, "bad"};

            place_.autostart = *on->boolean();

            return {Value{Object{{"autostart", Value{place_.autostart}}}}, {}};
        }

        if (ask == "fetch" || ask == "fetches" || ask.ends_with("-fetch") || ask == "pull-box") return fetch_handled(ask, asked);

        if (std::optional<Handled> mine = friendships_.handled(ask, asked)) return std::move(*mine);

        Invitation* one = invitation(asked);

        if (ask != "code" && ask != "pause" && ask != "resume" && ask != "revoke" && ask != "extend" && ask != "forget")
            return {std::nullopt, "unknown-ask"};

        if (one == nullptr) return {std::nullopt, "unknown"};

        if (ask == "code") {
            if (one->revoked || one->code.word.empty()) return {std::nullopt, "revoked"};

            return {Value{Object{{"code", Value{spelled(one->code)}}}}, {}};
        }

        if (ask == "forget") {
            const std::string id = one->id;

            std::erase_if(invitations_, [&id](const Invitation& each) { return each.id == id; });

            changed();

            return {Value{Object{}}, {}};
        }

        // Odwołane zostaje odwołane — wstrzymanie, wznowienie i przedłużenie już go nie ruszą.
        if (one->revoked && ask != "revoke") return {std::nullopt, "revoked"};

        if (ask == "pause") one->paused = true;

        if (ask == "resume") one->paused = false;

        // Odwołanie czyści słowo: odwołane nie otworzy już niczego, choćby ktoś przestawił znacznik.
        if (ask == "revoke") {
            one->revoked = true;
            one->code.word.assign(one->code.word.size(), '\0');
            one->code.word.clear();
        }

        if (ask == "extend") {
            const Value* until = talcite::json::member(asked, "until");

            if (until == nullptr || (until->type() != talcite::json::Type::null && until->integer() == nullptr))
                return {std::nullopt, "bad"};

            one->limits.until = until->integer() != nullptr
                                    ? std::optional{std::chrono::sys_seconds{std::chrono::seconds{*until->integer()}}}
                                    : std::nullopt;
        }

        Value reply{Object{{"invitation", shown(*one)}}};

        changed();

        return {std::move(reply), {}};
    }

    void answered(int number, const Value& asked) {
        const auto found = callers_.find(number);

        if (found == callers_.end()) return;

        const Value* id = talcite::json::member(asked, "id");
        const std::string ask = text_of(talcite::json::member(asked, "ask"));

        Object reply{{"re", id != nullptr ? *id : Value{}}};

        std::optional<Reply> boxed = asked.object() != nullptr && !ask.empty() ? boxes_.handled(ask, asked) : std::nullopt;

        if (boxed && std::holds_alternative<talcite::Promise<Handled>>(*boxed))
            return later(number, id != nullptr ? *id : Value{}, std::get<talcite::Promise<Handled>>(std::move(*boxed)));

        if (asked.object() == nullptr || ask.empty()) {
            reply.push_back(Member{"error", Value{"bad"}});
        } else {
            auto [ok, error] = boxed ? std::get<Handled>(std::move(*boxed)) : handled(ask, asked);

            if (ok) reply.push_back(Member{"ok", std::move(*ok)});
            else reply.push_back(Member{"error", Value{error}});
        }

        talcite::Promise<void> sent = found->second->talk.said(Value{std::move(reply)});

        // Prośba o koniec: najpierw odpowiedź na drucie, potem koniec — inaczej pytający nie
        // wiedziałby, czy demon go usłyszał. Każdą inną odpowiedź kolejka rozmowy wyśle sama.
        if (ask == "quit" && !quitting_) {
            const std::weak_ptr<Daemon> weak = weak_from_this();

            quitting_.emplace(talcite::Promise<void>::all_settled(sent).on(loop_).then([weak] {
                if (const std::shared_ptr<Daemon> self = weak.lock()) self->ending_ = true;
            }));
            quitting_->start();
        }
    }

    // Odpowiedź, która przyjdzie później: do tego samego rozmówcy, z numerem jego pytania.
    void later(int number, Value id, talcite::Promise<Handled> coming) {
        const int which = ++replied_;
        const std::weak_ptr<Daemon> weak = weak_from_this();

        talcite::Promise<void> next =
            coming.on(loop_)
                .then([weak, number, which, id](const Handled& got) {
                    const std::shared_ptr<Daemon> self = weak.lock();

                    if (!self) return;

                    self->replied(number, id, got);
                    self->replying_.erase(which);
                })
                .fail([weak, number, which, id](const std::exception& why) {
                    const std::shared_ptr<Daemon> self = weak.lock();

                    if (!self) return;

                    self->replied(number, id, Handled{std::nullopt, why.what()});
                    self->replying_.erase(which);
                });

        replying_.emplace(which, next);
        next.start();
    }

    void replied(int number, const Value& id, const Handled& got) {
        const auto found = callers_.find(number);

        if (found == callers_.end()) return;

        Object reply{{"re", id}};

        if (got.first) reply.push_back(Member{"ok", *got.first});
        else reply.push_back(Member{"error", Value{got.second}});

        static_cast<void>(found->second->talk.said(Value{std::move(reply)}));
    }

    // Zaproszenia się zmieniły: zapis i zdarzenie do wszystkich.
    void changed() {
        saved();

        told(Value{Object{{"event", Value{"invitations"}}, {"invitations", listing()}}});
    }

    // Jeden zapis naraz; zmiana w trakcie zapisu zapisze się zaraz po nim.
    void saved() {
        if (saving_) {
            dirty_ = true;

            return;
        }

        dirty_ = false;

        const std::weak_ptr<Daemon> weak = weak_from_this();

        talcite::Promise<void> next = kept(place_.state, json_, invitations_)
                                          .then([state = place_.state, json = json_, fetches = fetches_] {
                                              return kept_fetches(state, json, fetches);
                                          })
                                          .then([state = place_.state, json = json_, friends = friendships_.all()] {
                                              return kept_friends(state, json, friends);
                                          })
                                          .then([state = place_.state, json = json_, boxes = boxes_.all()] {
                                              return kept_boxes(state, json, boxes);
                                          })
                                          .on(loop_)
                                          .then([weak] {
                                              if (const std::shared_ptr<Daemon> self = weak.lock()) self->resaved();
                                          })
                                          .fail([weak](const std::exception& why) {
                                              const std::shared_ptr<Daemon> self = weak.lock();

                                              if (!self) return;

                                              self->told(Value{Object{{"event", Value{"trouble"}}, {"what", Value{why.what()}}}});

                                              self->resaved();
                                          });

        saving_.emplace(next);
        next.start();
    }

    void resaved() {
        saving_.reset();

        if (dirty_) saved();
    }

    // Wpis startu przy logowaniu zgodny z tym, czy coś jest czynne — sprawdzany co obrót pętli, bo
    // zaproszenie wygasa także samo, bez żadnej zmiany. Jeden naraz; po kłopocie uznajemy stan za
    // osiągnięty, żeby nie pytać systemu co obrót.
    void synced() {
        if (!place_.again || enrolling_) return;

        const bool wanted = place_.autostart && busy();

        if (enrolled_ == wanted) return;

        const std::weak_ptr<Daemon> weak = weak_from_this();

        talcite::Promise<void> next = (wanted ? talcite::login::enrol(entry_name, *place_.again)
                                              : talcite::login::withdraw(entry_name))
                                          .on(loop_)
                                          .then([weak, wanted] {
                                              if (const std::shared_ptr<Daemon> self = weak.lock()) self->resynced(wanted);
                                          })
                                          .fail([weak, wanted](const std::exception& why) {
                                              const std::shared_ptr<Daemon> self = weak.lock();

                                              if (!self) return;

                                              self->told(Value{Object{{"event", Value{"trouble"}}, {"what", Value{why.what()}}}});

                                              self->resynced(wanted);
                                          });

        enrolling_.emplace(next);
        next.start();
    }

    // Majak, port na routerze i adresy — według etykiet czynnych zaproszeń. Zmiana adresów idzie
    // zdarzeniem `where`, kłopot sieci — zdarzeniem `trouble`, jak każdy inny.
    [[nodiscard]] Value shown(const Fetch& one) const {
        Value made = described(one);

        made.object()->push_back(Member{"stage", Value{std::string{named(stage(one))}}});
        made.object()->push_back(Member{"running", Value{fetcher_ && fetcher_->running() == one.id}});
        made.object()->push_back(Member{"fetched", Value{static_cast<std::int64_t>(fetched_bytes(one))}});
        made.object()->push_back(Member{"wanted", Value{static_cast<std::int64_t>(wanted_bytes(one))}});

        return made;
    }

    [[nodiscard]] Value fetch_listing() const {
        Array made;

        for (const Fetch& one : fetches_.all) made.push_back(shown(one));

        return Value{std::move(made)};
    }

    // Pobrania: nowe zlecenie (kod do podyktowania, adresy jak z okna — puste to majak — i biblioteka),
    // lista, wstrzymanie, wznowienie (także po odmowie, póki jest słowo), odwołanie (słowo znika)
    // i zapomnienie (znika też to, co już przyszło, z `.twa/fetched`).
    [[nodiscard]] std::pair<std::optional<Value>, std::string> fetch_handled(const std::string& ask, const Value& asked) {
        if (!fetcher_) return {std::nullopt, "not-taking"};

        if (ask == "fetches") return {Value{Object{{"fetches", fetch_listing()}}}, {}};

        // Wybrane pliki ze skrzynki znajomego, która płynie do nas — do poczekalni w naszym końcu.
        if (ask == "pull-box") {
            const Box* one = boxes_.box(text_of(talcite::json::member(asked, "box")));
            const Friend* known = one != nullptr ? friendships_.kin(one->kin) : nullptr;
            const Value* files = talcite::json::member(asked, "files");

            if (one == nullptr || one->course != Course::agreed || !mail::flows(one->kind, mail::Side::there))
                return {std::nullopt, "unknown"};

            if (known == nullptr || bond(*known) != Bond::agreed) return {std::nullopt, "unknown-friend"};

            if (files == nullptr || files->array() == nullptr || files->array()->empty()) return {std::nullopt, "bad"};

            std::vector<stdfs::path> only;

            for (const Value& each : *files->array())
                if (each.string() != nullptr) only.push_back(talcite::fs::restored(*each.string()));

            fetches_.all.push_back(pulled(one->kin, one->id, known->reaches, one->here, std::move(only), now()));

            Value reply{Object{{"fetch", shown(fetches_.all.back())}}};

            fetched();

            return {std::move(reply), {}};
        }

        if (ask == "fetch") {
            const std::optional<Code> code = heard(text_of(talcite::json::member(asked, "code")));
            const std::optional<std::vector<std::string>> reaches = reaches_of(text_of(talcite::json::member(asked, "reaches")));
            const stdfs::path library = talcite::fs::from_string(text_of(talcite::json::member(asked, "library")));

            if (!code || !reaches || library.empty() || !library.is_absolute()) return {std::nullopt, "bad"};

            fetches_.all.push_back(ordered(*code, *reaches, library, now()));

            Value reply{Object{{"fetch", shown(fetches_.all.back())}}};

            fetched();

            return {std::move(reply), {}};
        }

        Fetch* one = fetch(text_of(talcite::json::member(asked, "fetch")));

        if (ask != "pause-fetch" && ask != "resume-fetch" && ask != "cancel-fetch" && ask != "forget-fetch")
            return {std::nullopt, "unknown-ask"};

        if (one == nullptr) return {std::nullopt, "unknown"};

        if (ask == "forget-fetch") {
            const std::string id = one->id;
            const stdfs::path folder = fetching_in(*one);

            std::erase_if(fetches_.all, [&id](const Fetch& each) { return each.id == id; });

            erasing_.push_back(talcite::fs::erase(folder));
            erasing_.back().start();

            fetched();

            return {Value{Object{}}, {}};
        }

        if (one->cancelled || one->done) return {std::nullopt, one->done ? "done" : "cancelled"};

        if (ask == "pause-fetch") one->paused = true;

        if (ask == "resume-fetch") {
            if (one->code.word.empty()) return {std::nullopt, "forgotten"};

            one->paused = false;
            one->refusal.clear();
            fetcher_->hurried(one->id);
        }

        if (ask == "cancel-fetch") {
            one->cancelled = true;
            one->code.word.assign(one->code.word.size(), '\0');
            one->code.word.clear();
        }

        Value reply{Object{{"fetch", shown(*one)}}};

        fetched();

        return {std::move(reply), {}};
    }

    // Zlecenia się zmieniły: zapis i zdarzenie do wszystkich.
    void fetched() {
        progressed_ = false;
        progress_told_ = std::chrono::steady_clock::now();

        saved();

        told(Value{Object{{"event", Value{"fetches"}}, {"fetches", fetch_listing()}}});
    }

    // Pobieranie co obrót: następne zlecenie, gdy nic nie idzie, i postęp, gdy minęło dość czasu.
    void taken() {
        if (!fetcher_ || ending_) return;

        fetcher_->synced(fetches_.all);

        if (progressed_ && std::chrono::steady_clock::now() - progress_told_ >= std::chrono::milliseconds{500}) fetched();
    }

    // Przy końcu — nic: port na routerze zdejmie `Presence::close`, czekając na router, bo zdjęcie
    // w tle mogłoby nie zdążyć przed wyjściem programu.
    void present() {
        if (!presence_ || ending_) return;

        std::set<std::string> labels;

        const std::chrono::sys_seconds moment = now();

        for (const Invitation& one : invitations_)
            if (state(one, moment) == State::active) labels.insert(one.code.label);

        labels.merge(friendships_.labels());

        if (presence_->synced(labels)) told(Value{Object{{"event", Value{"where"}}, {"where", presence_->where()}}});

        for (const std::string& why : presence_->troubles())
            told(Value{Object{{"event", Value{"trouble"}}, {"what", Value{why}}}});
    }

    void told(const Value& event) override {
        for (const auto& [number, one] : callers_) static_cast<void>(one->talk.said(event));
    }

    void resynced(bool wanted) {
        enrolled_ = wanted;
        enrolling_.reset();
    }

    Place place_;
    codecs::Json json_;
    Pace pace_;
    std::optional<Serving> serving_;
    std::optional<Taking> taking_;
    talcite::Loop& loop_;

    std::optional<Server> server_;
    std::optional<Presence> presence_;
    std::optional<Fetcher> fetcher_;
    Fetches fetches_;
    bool progressed_ = false;
    std::chrono::steady_clock::time_point progress_told_{};
    std::vector<talcite::Promise<void>> erasing_;

    talcite::Claim claim_;
    talcite::net::Listener gate_;
    std::vector<Invitation> invitations_;
    std::map<int, std::shared_ptr<Caller>> callers_;
    int numbered_ = 0;

    std::optional<talcite::Promise<void>> accepting_;
    std::optional<talcite::Promise<void>> saving_;
    std::optional<talcite::Promise<void>> quitting_;
    std::optional<talcite::Promise<void>> enrolling_;
    std::optional<bool> enrolled_;
    bool dirty_ = false;
    bool ending_ = false;
    Friendships friendships_;
    Boxes boxes_;
    std::map<int, talcite::Promise<void>> replying_;
    int replied_ = 0;
    std::chrono::steady_clock::time_point quiet_{};
};

}

stdfs::path lock_in(const stdfs::path& runtime) { return runtime / "twad.lock"; }

stdfs::path socket_in(const stdfs::path& runtime) { return runtime / "twad.sock"; }

// Rozmówca, którego system potwierdził jako nas — albo, na Windows, o którym system milczy. Pytają
// obie strony: demon o tego, kto go woła, a twa o tego, kto odpowiada pod adresem demona.
bool ours(const std::optional<bool>& kindred) {
#ifdef _WIN32
    return !kindred || *kindred;
#else
    return kindred && *kindred;
#endif
}

// Demon obok programu, który go woła: ten sam katalog, ta sama budowa.
talcite::Command daemon_in(const stdfs::path& folder) {
    talcite::Command made;

#ifdef _WIN32
    made.program = folder / "twad.exe";
#else
    made.program = folder / "twad";
#endif

    return made;
}

Ending served(Place place, codecs::Json json, Pace pace, std::optional<Serving> serving, std::optional<Taking> taking) {
    talcite::Loop loop;

    const auto daemon =
        std::make_shared<Daemon>(std::move(place), std::move(json), pace, std::move(serving), std::move(taking), loop);

    const Ending opened = daemon->opened();

    if (opened != Ending::finished) return opened;

    daemon->run();

    return Ending::finished;
}

}
