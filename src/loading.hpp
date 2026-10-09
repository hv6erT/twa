#pragma once

#include <cstddef>
#include <filesystem>
#include <optional>

#include "talcite/feed.hpp"
#include "talcite/fs.hpp"
#include "talcite/picture.hpp"
#include "talcite/promise.hpp"
#include "talcite/seam.hpp"
#include "twa/slate.hpp"

namespace twa::ui {

// Górna granica pliku obrazu w bajtach — plik wchodzi do pamięci w całości, choć na puli.
inline constexpr std::size_t pictured = 32u << 20;

// Okno nagłówka: 64 KB, jedno okno szpuli — rodzaj obrazu poznaje się po kilku bajtach,
// ale wymiary JPEG stoją za blokami EXIF, które bywają długie.
inline constexpr std::size_t heading = 64u << 10;

// Plik otwarty, zmierzony i z nagłówkiem — to, co pula wie po pierwszym skoku; `Head` idzie
// dalej do kartki jako zapowiedź.
struct Headed {
    talcite::fs::File file;
    Head head;
};

// To, co pula ustaliła o pliku: tekst (źródło i rozmiar) albo obraz (źródło z całym plikiem
// i szwem w domknięciu — dekoduje widżet, na puli, do rozmiaru, który zna tylko on).
struct Loaded {
    talcite::Feed feed;
    Head head;
    std::optional<talcite::Figure> figure;
};

[[nodiscard]] talcite::Promise<Headed> headed(const std::filesystem::path& where);

[[nodiscard]] talcite::Promise<Loaded> loaded(const Headed& got, const talcite::Seam<talcite::ImageProvider>& images);

[[nodiscard]] talcite::Promise<talcite::Figure> drawn(const std::filesystem::path& where,
                                                      const talcite::Seam<talcite::ImageProvider>& images);

}
