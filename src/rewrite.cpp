#include "twa/rewrite.hpp"

#include <cstddef>
#include <stdexcept>
#include <string>
#include <utility>

#ifndef _WIN32
#include <unistd.h>
#endif

#include "talcite/fs.hpp"
#include "talcite/random.hpp"

namespace twa {

namespace {

namespace stdfs = std::filesystem;
namespace fs = talcite::fs;

template <typename Value>
[[nodiscard]] talcite::Promise<Value> ready(Value given) {
    return talcite::Promise<Value>{[given](auto resolve, auto) { resolve(given); }};
}

[[nodiscard]] talcite::Promise<void> done() {
    return talcite::Promise<void>{[](auto resolve, auto) { resolve(); }};
}

// Plik obok dostaje nazwę celu, sześć losowych znaków i `.new`. Stała nazwa `plik.new` obcinała
// cudzy plik, który przypadkiem tak się nazywał; losowa czyni to praktycznie niemożliwym.
[[nodiscard]] stdfs::path beside(const stdfs::path& real) {
    static constexpr std::string_view digits = "0123456789abcdef";

    std::string tail;

    for (const std::byte one : talcite::random(3)) {
        const auto value = static_cast<unsigned>(one);

        tail += digits[value >> 4U];
        tail += digits[value & 0x0fU];
    }

    stdfs::path made = real;

    made += "." + tail + ".new";

    return made;
}

// Plik należy do kogoś innego, gdy system umie to powiedzieć i mówi „nie ty". Przemianowanie
// dałoby wtedy plikowi nowego właściciela — nas — i tego nie da się już cofnąć. Windows tego pola
// nie niesie, więc tam decyduje sama liczba nazw.
[[nodiscard]] bool foreign(const fs::Entry& told) {
#ifdef _WIN32
    (void)told;

    return false;
#else
    return told.owner.has_value() && *told.owner != static_cast<std::uint32_t>(::geteuid());
#endif
}

}

// Stan jednego zapisu. Trzymany przez wspólne wskazanie, bo kroki biegną w puli, a `Rewrite`
// idzie do nich kopią — każda kopia mówi o tym samym zapisie.
struct Rewrite::Held {
    stdfs::path where;
    Way way = Way::automatic;
    std::optional<stdfs::perms> rights;

    stdfs::path real;
    stdfs::path aside;
    bool direct = false;

    fs::File file;
    std::uintmax_t at = 0;
};

// Wartości ustawienia `editor.save`. Nieznane słowo to `auto`: pomyłka w pliku nie może wyłączyć
// ochrony ani jej wymusić tam, gdzie zerwałaby dowiązanie.
Rewrite::Way Rewrite::way_of(std::string_view said) {
    if (said == "safe") return Way::safe;
    if (said == "direct") return Way::direct;

    return Way::automatic;
}

// `rights` to prawa **nowego** pliku. `Store` podaje tu „tylko właściciel", bo w ustawieniach
// leżą klucze do usług; edytor nie podaje nic i plik dostaje prawa celu.
Rewrite::Rewrite(stdfs::path where, Way way, std::optional<stdfs::perms> rights)
    : kept_(std::make_shared<Held>()) {
    kept_->where = std::move(where);
    kept_->way = way;
    kept_->rights = rights;
}

// Najpierw **cel**: za dowiązaniem symbolicznym idziemy do pliku, na który wskazuje, więc
// dowiązanie zostaje dowiązaniem. Potem wybór drogi i otwarcie:
//
// - zapis obok i przemianowanie — przerwany zapis nie psuje pliku;
// - zapis wprost — gdy tak każe `direct`, albo gdy przy `auto` przemianowanie straciłoby coś,
//   czego nie da się odtworzyć: drugą nazwę pliku (twarde dowiązanie) albo cudzego właściciela.
//
// Prawa pliku obok ustawiamy **przed pierwszym bajtem**: podane albo prawa celu. Plik z kluczami
// nie leży więc ani chwili z treścią czytelną dla wszystkich.
talcite::Promise<void> Rewrite::open() const {
    const std::shared_ptr<Held> held = kept_;

    return fs::entry(held->where)
        .then([held](fs::Entry told) -> talcite::Promise<fs::Entry> {
            if (told.kind != fs::Kind::link) {
                held->real = held->where;

                return ready(std::move(told));
            }

            return fs::canonical(held->where).then([held](stdfs::path real) {
                held->real = std::move(real);

                return fs::entry(held->real);
            });
        })
        .then([held](fs::Entry told) -> talcite::Promise<void> {
            if (told.kind != fs::Kind::none && told.kind != fs::Kind::file)
                throw fs::Trouble{"Not a file.", held->real};

            const bool fresh = told.kind == fs::Kind::none;

            switch (held->way) {
                case Way::safe: held->direct = false; break;
                case Way::direct: held->direct = true; break;
                case Way::automatic: held->direct = !fresh && (told.links > 1 || foreign(told)); break;
            }

            const std::optional<stdfs::perms> wanted = held->rights ? held->rights
                                                       : fresh     ? std::nullopt
                                                                   : std::optional<stdfs::perms>{told.rights};

            // Wprost pisany plik zostaje ze swoimi prawami; nowy dostaje podane.
            if (!held->direct) held->aside = beside(held->real);

            const stdfs::path into = held->direct ? held->real : held->aside;
            const bool narrowed = wanted.has_value() && (!held->direct || fresh);

            return fs::open(into, fs::Mode::truncate)
                .then([held, into, wanted, narrowed](fs::File opened) -> talcite::Promise<void> {
                    held->file = std::move(opened);

                    if (!narrowed) return done();

                    return fs::rights(into, *wanted);
                });
        });
}

// Kawałki idą **po kolei**: następny woła się dopiero po spełnieniu poprzedniego, tak jak podaje
// je `Editor::save`. Krótszy zapis niż kawałek to błąd, nie ogryzek pliku.
talcite::Promise<void> Rewrite::write(talcite::Bytes what) const {
    const std::uintmax_t from = kept_->at;
    const std::size_t much = what.size();

    kept_->at += much;

    return kept_->file.write(from, std::move(what)).then([much, where = kept_->real](std::size_t wrote) {
        if (wrote != much) throw fs::Trouble{"The file was written short.", where};
    });
}

// Koniec: plik **utrwala się na nośniku**, zamyka, a przy zapisie obok przemianowanie kładzie go na
// cel. Bez utrwalenia zanik zasilania NAS-a tuż po zapisie mógł zostawić pod prawdziwą nazwą plik
// pusty — przemianowanie bywa na dysku wcześniej niż treść — a tak pisze się historia biblioteki,
// z której cofa się przeniesienia filmów. Przemianowanie z zastąpieniem jest w talcite trwałe samo.
talcite::Promise<void> Rewrite::seal() const {
    const std::shared_ptr<Held> held = kept_;

    return held->file.sync().then([held]() -> talcite::Promise<void> {
        held->file.close();

        if (held->direct) return done();

        return fs::rename(held->aside, held->real, fs::Conflict::overwrite);
    });
}

// Po błędzie: plik obok znika w puli, cel zostaje nietknięty. Przy zapisie wprost nie ma już czego
// cofnąć — to cena tej drogi i dlatego `auto` wybiera ją tylko wtedy, gdy musi.
void Rewrite::drop() const {
    kept_->file.close();

    if (kept_->direct || kept_->aside.empty()) return;

    fs::erase(kept_->aside).start();
}

bool Rewrite::direct() const { return kept_->direct; }

}
