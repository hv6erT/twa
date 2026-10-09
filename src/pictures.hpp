#pragma once

#include <cstddef>
#include <string>
#include <string_view>

#include "talcite/bytes.hpp"
#include "talcite/picture.hpp"
#include "talcite/promise.hpp"
#include "talcite/seam.hpp"
#include "twa/plan.hpp"
#include "twa/source.hpp"

namespace twa::shelf {

// Najwięcej bajtów plakatu. Klient HTTP ma własną granicę; ta pilnuje tego samego bez względu na
// to, skąd bajty przyszły.
inline constexpr std::size_t poster_most = 16u << 20;

// Rozszerzenie z pierwszych bajtów: `.jpg` albo `.png`; pusto, gdy to ani JPEG, ani PNG.
[[nodiscard]] std::string ending_of(const talcite::Bytes& got);

// Plakat sprawdzony: JPEG albo PNG, nie większy niż `poster_most`, którego pierwsza klatka dekoduje
// się w granicy talcite (`ceiling`). Oddaje rozszerzenie; zły plik to `std::runtime_error`.
[[nodiscard]] std::string proven(const talcite::Bytes& got, const talcite::Seam<talcite::ImageProvider>& images);

// Plakat kandydata: od źródła, które dało jego adres, a bez adresu — od pierwszego, które zna kartę.
[[nodiscard]] talcite::Promise<talcite::Bytes> posted(const Search& search, const Candidate& one);

// Czy `posted` ma kogo zapytać: kandydat ma adres plakatu albo któreś źródło ma obraz dla jego karty —
// okładkę albumu z MusicBrainz daje Cover Art Archive, choć MusicBrainz adresu nie podaje.
[[nodiscard]] bool picturable(const Search& search, const Candidate& one);

// Trzon pliku obrazu pozycji w jej katalogu: `poster` filmu i serialu, `folder` albumu — tę nazwę
// czytają Plex, Jellyfin, Emby i Kodi.
[[nodiscard]] std::string_view pictured_as(Kind kind);

}
