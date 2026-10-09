#include "twa/session.hpp"

#include <memory>
#include <optional>
#include <utility>

#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "twa/codecs.hpp"
#include "twa/paths.hpp"

namespace twa {

namespace {

namespace stdfs = std::filesystem;

constexpr const char* named = "state.json";

// **Stan to nie ustawienia.** Ustawienia mówią, czego człowiek chce; stan mówi, co się stało —
// gdzie stały panele, który był czynny, dokąd się chodziło i które udziały sieciowe odwiedzone.
// Osobny plik, bo stan zmienia się przy każdym wejściu do katalogu, a plik ustawień człowiek
// czyta i poprawia ręcznie; mieszanie obu robiłoby z jego pliku dziennik. Pusta ścieżka to
// „Ten komputer".
constexpr const char* plain_text = R"({
  "left": {
    "where": "",
    "trail": [],
    "filter": "",
    "files": true,
    "exact": false
  },
  "right": {
    "where": "",
    "trail": [],
    "filter": "",
    "files": true,
    "exact": false
  },
  "panels": {
    "active": "left",
    "went": [],
    "shares": []
  }
})";

}

Session::Session() : Session(paths::user() / named) {}

Session::Session(stdfs::path where) : Store(std::move(where), codecs::json()) { lay(plain_text); }

Session::~Session() = default;

const stdfs::path& Session::where() const { return disk().where(); }

// Odczyt jak w ustawieniach — dysk na puli, warstwa na pętli — z jedną różnicą: **zepsuty stan
// się nie naprawia**. Nie ma w nim nic, czego człowiek by żałował; program staje jak za pierwszym
// razem, a pierwszy zapis kładzie plik na nowo. Obietnica spełnia się zawsze.
talcite::Promise<void> Session::read() {
    const auto layer = std::make_shared<std::optional<talcite::json::Value>>();

    talcite::Promise<talcite::json::Value> content = disk().read();

    talcite::Promise<void> looked =
        talcite::fs::kind(where()).then([layer, content](talcite::fs::Kind kind) mutable {
            if (kind != talcite::fs::Kind::file && kind != talcite::fs::Kind::link)
                return talcite::Promise<void>{[](auto resolve, auto) { resolve(); }};

            return content.then([layer](talcite::json::Value made) { *layer = std::move(made); });
        });

    return talcite::Promise<void>::all_settled(std::move(looked)).here().then([this, layer] {
        reset();

        if (layer->has_value()) disk().take(**layer);
    });
}

talcite::Promise<void> Session::write() const { return disk().write(); }

}
