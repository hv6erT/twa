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

// The TMDB logo sits next to the program (or in the user directory, for anyone who wants to replace
// it) and is read only when the window opens, so it is in memory only while the window is up.
const std::filesystem::path logo_file = std::filesystem::path{"images"} / "tmdb.png";

// The logo in the window is three rows tall, its width following the image's proportions: about
// forty-five cells, less than the TMDB sentence that sets the window's width. With sextants the
// letters are legible at three rows; in a single terminal row the logo is left as a colored stroke.
constexpr int logo_tall = 3;

// A line of text, drawn in `role` when one is given.
std::shared_ptr<talcite::ui::Span> spanned(const std::string& text, const char* role = nullptr) {
    const auto made = std::make_shared<talcite::ui::Span>(text);

    if (role != nullptr) made->role(role);

    return made;
}

// A line of text centered in the window, drawn in `role` when one is given.
std::shared_ptr<talcite::ui::Span> centered(const std::string& text, const char* role = nullptr) {
    const auto made = spanned(text, role);

    made->justify(talcite::ui::Justify::center);

    return made;
}

// The logo or its stand-in. Until the file arrives, and for good when it is missing, cannot be read
// or is not an image, the caption "TMDB" stands in its place: the attribution is always there, the
// logo whenever possible. The pool reads the file and also tries to decode its first frame, so that
// a broken file does not leave an empty space where the stand-in was. `talcite::ui::Image` draws the
// picture as well as the terminal allows, in black and white and without Unicode too.
class Logo : public talcite::ui::Box {
public:
    // Shows the stand-in at once and starts reading the logo in the background; without an image
    // provider the stand-in stays.
    explicit Logo(talcite::Seam<talcite::ImageProvider> images)
        : talcite::ui::Box([this](talcite::ui::Size room) { return wished(room); }),
          said_(centered(Lang::instance().get("about", "logo"))) {
        children().add(said_);

        if (!images.bound()) return;

        reading_.emplace(paths::fetched(logo_file)
                             .then([images](std::optional<talcite::Bytes> got) -> std::optional<talcite::Bytes> {
                                 // A missing file throws bad_optional_access, taking the same path as a
                                 // broken file.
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
    // The size the logo asks for: at most `logo_tall` rows once the image is in, otherwise the
    // stand-in's size.
    [[nodiscard]] talcite::ui::Size wished(talcite::ui::Size room) const {
        if (image_) return image_->wants({room.wide, std::min(logo_tall, room.high)});

        return said_->wants(room);
    }

    // Puts the decoded image in place of the stand-in.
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

// The About window: the name and one sentence on what the program is, and below them "Metadata
// sources", which is what the TMDB terms require: the logo (`Logo`), the sentence saying TMDB does
// not endorse the program, and the site address. Below that come the sentence the TVmaze license
// (CC BY-SA) requires, a sentence on AniList, which asks for none but should be visible, the
// sentence IMDb requires of anyone using its data sets (in English, as IMDb words it), and one on
// Wikidata: its data is CC0 and needs no attribution, but the source should be visible. Then one
// sentence each on MusicBrainz (genres under CC BY-NC-SA), the Cover Art Archive, ListenBrainz and
// Wikipedia (CC BY-SA). Under the name stands the version from CMake (`TWA_VERSION`). Under the
// sentence on the program stand the copyright and the license with its disclaimer of warranty: GPL
// 3 (section 5d) requires them in every interactive interface. The window does nothing else: OK and
// Esc close it.
About::About(talcite::Seam<talcite::ImageProvider> images) : talcite::ui::Form(Lang::instance().get("about", "title")) {
    const Lang& said = Lang::instance();

    // Everything is centered: the name and the sentence on the program, a divider with the sources
    // heading, the logo, the TMDB sentence and the address, and right below them the other sources,
    // with no empty row, so the whole window fits a terminal of 24 rows. The TMDB sentence sets the
    // width: it has to stand on one line, because that is how the attribution requirement reads, and
    // everything else lines up against it.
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
    body()->children().add(centered(said.get("about", "tvmaze")));
    body()->children().add(centered(said.get("about", "anilist")));
    body()->children().add(centered(said.get("about", "imdb")));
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
