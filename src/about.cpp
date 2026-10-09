#include "twa/about.hpp"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "talcite/box.hpp"
#include "talcite/button.hpp"
#include "talcite/bytes.hpp"
#include "talcite/column.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/image.hpp"
#include "talcite/line.hpp"
#include "talcite/pixels.hpp"
#include "talcite/promise.hpp"
#include "talcite/span.hpp"
#include "twa/lang.hpp"
#include "twa/paths.hpp"

namespace twa::ui {

namespace {

// Logo TMDB leży obok programu (albo w katalogu użytkownika, gdy ktoś chce je podmienić) i czyta się
// dopiero przy otwarciu okna — w pamięci jest tylko wtedy, gdy okno stoi.
const std::filesystem::path logo_file = std::filesystem::path{"images"} / "tmdb.png";

// Logo w oknie: trzy wiersze, szerokość z proporcji obrazu — około czterdziestu pięciu kratek, mniej niż
// zdanie TMDB, które wyznacza szerokość okna. Na sekstantach litery są przy trzech czytelne (cztery
// sprawdziliśmy w c78 i Hubert wolał mniejsze); w jednym wierszu terminala zostaje z logo barwna kreska.
constexpr int logo_tall = 3;

std::shared_ptr<talcite::ui::Span> spanned(const std::string& text, const char* role = nullptr) {
    const auto made = std::make_shared<talcite::ui::Span>(text);

    if (role != nullptr) made->role(role);

    return made;
}

std::shared_ptr<talcite::ui::Span> centered(const std::string& text, const char* role = nullptr) {
    const auto made = spanned(text, role);

    made->justify(talcite::ui::Justify::center);

    return made;
}

// **Logo albo jego zastępca.** Do czasu, aż plik dojdzie — i na zawsze, gdy go nie ma, nie czyta się
// albo nie jest obrazem — stoi napis „TMDB": atrybucja jest zawsze, logo wtedy, gdy się da. Plik
// czyta pula, ona też próbuje zdekodować pierwszą klatkę, żeby plik zepsuty nie zostawił pustego
// miejsca po zastępcy. Obraz rysuje `talcite::ui::Image` — tak dobrze, jak pozwala terminal, także
// w czarno-białym i bez Unicode.
class Logo : public talcite::ui::Box {
public:
    explicit Logo(talcite::Seam<talcite::ImageProvider> images)
        : talcite::ui::Box([this](talcite::ui::Size room) { return wished(room); }),
          said_(centered(Lang::instance().get("about", "logo"))) {
        children().add(said_);

        if (!images.bound()) return;

        reading_.emplace(paths::fetched(logo_file)
                             .then([images](std::optional<talcite::Bytes> got) -> std::optional<talcite::Bytes> {
                                 // Brak pliku to `bad_optional_access` — ta sama droga co plik zepsuty.
                                 try {
                                     if (!images.decoded(got.value(), 1).held()) return std::nullopt;
                                 } catch (const std::exception&) {
                                     return std::nullopt;
                                 }

                                 return got;
                             })
                             .here()
                             .then([this, images](std::optional<talcite::Bytes> got) {
                                 if (got) shown(talcite::figured(std::move(*got), images));
                             })
                             .fail([](const std::exception&) {}));

        reading_->start();
    }

private:
    [[nodiscard]] talcite::ui::Size wished(talcite::ui::Size room) const {
        if (image_) return image_->wants({room.wide, std::min(logo_tall, room.high)});

        return said_->wants(room);
    }

    void shown(talcite::Figure figure) {
        image_ = std::make_shared<talcite::ui::Image>();
        image_->role("twa.image");
        image_->hold(std::move(figure));

        children().clear();
        children().add(image_);
    }

    std::shared_ptr<talcite::ui::Span> said_;
    std::shared_ptr<talcite::ui::Image> image_;
    std::optional<talcite::Promise<void>> reading_;
};

}

// **O programie**: nazwa i jedno zdanie o tym, czym program jest, a pod nimi „Źródła metadanych"
// — to, czego wymagają warunki TMDB: logo (`Logo`), zdanie o braku poparcia i adres strony — i pod
// nimi zdanie, którego wymaga licencja TVmaze (CC BY-SA), i zdanie o Wikidata — jej dane leżą na CC0
// i atrybucji nie wymagają, ale źródło ma być widać. Od L12c po zdaniu na MusicBrainz (gatunki na
// CC BY-NC-SA), Cover Art Archive, ListenBrainz i Wikipedię (CC BY-SA). Pod nazwą wersja z CMake (`TWA_VERSION`). Pod
// zdaniem o programie prawa autorskie i licencja z brakiem gwarancji — GPL 3 (punkt 5d) wymaga ich
// w każdym interfejsie interaktywnym. Okno niczego nie robi: OK i Esc zamykają.
About::About(talcite::Seam<talcite::ImageProvider> images) : talcite::ui::Form(Lang::instance().get("about", "title")) {
    const Lang& said = Lang::instance();

    // Wszystko pośrodku (U1): nazwa i zdanie o programie, rozdzielnik z nagłówkiem źródeł, logo,
    // zdanie TMDB i adres. Szerokość wyznacza zdanie TMDB — ono ma stać w jednym wierszu, bo tak
    // brzmi wymóg atrybucji, a reszta ustawia się względem niego.
    body()->children().add(centered(said.get("about", "name"), "twa.frame.title"));
    body()->children().add(centered(filled(said.get("about", "version"), {TWA_VERSION})));
    body()->children().add(centered(said.get("about", "what")));
    body()->children().add(centered(said.get("about", "copyright")));
    body()->children().add(centered(said.get("about", "license")));
    body()->children().add(spanned(" "));

    body()->children().add(std::make_shared<talcite::ui::Line>(said.get("about", "sources")));
    body()->children().add(spanned(" "));
    body()->children().add(std::make_shared<Logo>(std::move(images)));
    body()->children().add(centered(said.get("about", "notice")));
    body()->children().add(centered(said.get("about", "site")));
    body()->children().add(spanned(" "));
    body()->children().add(centered(said.get("about", "tvmaze")));
    body()->children().add(centered(said.get("about", "wikidata")));
    body()->children().add(centered(said.get("about", "musicbrainz")));
    body()->children().add(centered(said.get("about", "coverart")));
    body()->children().add(centered(said.get("about", "listenbrainz")));
    body()->children().add(centered(said.get("about", "wikipedia")));

    const auto ok = buttons().add(said.get("dialog", "ok", "text"));

    if (std::size_t at = 0; !said.get("dialog", "ok", "key").empty())
        ok->keys().add(talcite::ui::Key{talcite::utf8::decode(said.get("dialog", "ok", "key"), at)});

    ok->primary(true);

    (void)ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        close();

        return true;
    });

    (void)on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::escape) return false;

        const auto held = shared_from_this();

        close();

        return true;
    });
}

}
