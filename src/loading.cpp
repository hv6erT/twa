#include "loading.hpp"

#include <stdexcept>
#include <utility>

#include "talcite/image.hpp"

namespace twa::ui {

// The single path from a file path to its content, shared by F3 and the quick view, so that both
// always agree on what counts as a picture and how large it may be.
//
// First hop: open the file, take its size and read its header (the first `heading` bytes, 64 KB,
// one spool window). The kind of a picture shows in a few bytes, but JPEG dimensions sit behind
// EXIF blocks that can be long. Everything runs on the pool, because a network file must never stop
// the loop. The resulting `Headed` is the open file plus its `Head`, which goes on to the view as an
// announcement.
talcite::Promise<Headed> headed(const std::filesystem::path& where) {
    return talcite::fs::open(where)
        .then([](talcite::fs::File file) {
            return file.size().then([file](std::uintmax_t whole) {
                return std::pair{file, static_cast<std::size_t>(whole)};
            });
        })
        .then([](std::pair<talcite::fs::File, std::size_t> got) {
            return got.first.read(0, heading).then([got](talcite::Bytes head) {
                return Headed{got.first, Head{std::move(head), got.second}};
            });
        });
}

// Second hop, after the announcement: whether the file is a picture is decided here, once, from its
// header and not from its name. A picture, with the image seam bound and no larger than `pictured`
// (32 MB, because the whole file goes into memory), is read whole on the pool and passed on as a
// picture source (`figured`) with the seam inside the closure: the widget decodes it on the pool, to
// a size only it knows. Everything else is text: a `Feed` over `File::read`, with
// the header as its first window.
talcite::Promise<Loaded> loaded(const Headed& got, const talcite::Seam<talcite::ImageProvider>& images) {
    Loaded made;

    made.feed = [file = got.file](std::size_t at, std::size_t most) { return file.read(at, most); };
    made.head = got.head;

    const bool pictorial = talcite::format_of(made.head.bytes) != talcite::Format::none && images.bound() &&
                           made.head.whole <= pictured;

    if (!pictorial) return talcite::Promise<Loaded>{[made](auto resolve, auto) { resolve(made); }};

    return got.file.read(0, made.head.whole).then([made, images](talcite::Bytes raw) mutable {
        made.figure = talcite::figured(std::move(raw), images);

        return made;
    });
}

// The poster of a shelf item in the quick view: the whole file is read on the pool and turned
// straight into a picture source. A file that is not a picture, or is too large, rejects the
// promise, and the quick view then shows the card alone.
talcite::Promise<talcite::Figure> drawn(const std::filesystem::path& where,
                                        const talcite::Seam<talcite::ImageProvider>& images) {
    return talcite::fs::read(where).then([images](talcite::Bytes raw) {
        if (raw.size() > pictured || talcite::format_of(raw) == talcite::Format::none || !images.bound())
            throw std::runtime_error{"twa: not a picture"};

        return talcite::figured(std::move(raw), images);
    });
}

}
