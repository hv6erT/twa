#include "loading.hpp"

#include <stdexcept>
#include <utility>

#include "talcite/image.hpp"

namespace twa::ui {

// **Jedna droga od ścieżki do treści** dla F3 i dla szybkiego podglądu (U6). Dawniej stała
// w `ViewScreen::view`; szybki podgląd potrzebuje tych samych dwóch skoków, a dwie kopie
// rozjechałyby się przy pierwszej zmianie granicy obrazu.
//
// Pierwszy skok: otwarcie, rozmiar i nagłówek oknem 64 KB — wszystko na puli, bo plik sieciowy
// nie ma prawa zatrzymać pętli.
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

// Drugi skok, po zapowiedzi: **czy to obraz, decyduje się tu, raz** — po nagłówku, nie po
// nazwie. Obraz przy związanym szwie i nie większy niż `pictured` czyta się w całości na puli
// i idzie jako źródło (`figured`); wszystko inne to tekst — `Feed` na `File::read`, z nagłówkiem
// jako pierwszym oknem.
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

// Plakat pozycji półki w szybkim podglądzie: cały plik na puli i od razu źródło obrazu. Plik,
// który obrazem nie jest albo jest za duży, to odmowa — podgląd pokaże wtedy samą kartę.
talcite::Promise<talcite::Figure> drawn(const std::filesystem::path& where,
                                        const talcite::Seam<talcite::ImageProvider>& images) {
    return talcite::fs::read(where).then([images](talcite::Bytes raw) {
        if (raw.size() > pictured || talcite::format_of(raw) == talcite::Format::none || !images.bound())
            throw std::runtime_error{"twa: not a picture"};

        return talcite::figured(std::move(raw), images);
    });
}

}
