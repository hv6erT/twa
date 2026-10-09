#include "twa/shelf.hpp"

#include <array>
#include <cstddef>
#include <filesystem>
#include <iterator>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"
#include "text.hpp"

// **Półka**: lista półek z ustawień i z powrotem, półka pod ścieżką, rodzaj mediów po rozszerzeniu
// i waga pojemnika. Bez dysku wprost — waga idzie przez `talcite::fs`, jak wszystko, co wątek
// pętli zleca. Rozbiór i pisownia nazw są w `names.cpp`, skan w `scan.cpp`, rozpoznanie katalogu
// przed oknem biblioteki w `inspection.cpp`, a układy w `convention.cpp`.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

struct Known {
    std::string_view ending;
    Media media;
};

constexpr std::array<Known, 34> knowns{{
    {".mkv", Media::video},  {".mp4", Media::video},   {".m4v", Media::video},
    {".avi", Media::video},  {".mov", Media::video},   {".wmv", Media::video},
    {".ts", Media::video},   {".m2ts", Media::video},  {".webm", Media::video},
    {".mpg", Media::video},  {".mpeg", Media::video},  {".flac", Media::audio},
    {".mp3", Media::audio},  {".m4a", Media::audio},   {".ogg", Media::audio},
    {".opus", Media::audio}, {".wav", Media::audio},   {".aac", Media::audio},
    {".wma", Media::audio},  {".epub", Media::book},   {".mobi", Media::book},
    {".azw3", Media::book},  {".pdf", Media::book},    {".fb2", Media::book},
    {".djvu", Media::book},  {".jpg", Media::image},   {".jpeg", Media::image},
    {".png", Media::image},  {".webp", Media::image},  {".srt", Media::subtitle},
    {".ass", Media::subtitle}, {".sub", Media::subtitle}, {".vtt", Media::subtitle},
    {".nfo", Media::nfo},
}};

}

// Lista z ustawień. Wpis zepsuty — pusty korzeń, nieznany układ albo dziedzina — jest pomijany,
// nie zgłaszany: plik pisze człowiek, a jeden zły wiersz nie ma prawa zabrać reszty.
std::vector<Library> libraries(const std::vector<std::map<std::string, std::string>>& listed) {
    std::vector<Library> made;

    for (const auto& one : listed) {
        const auto root = one.find("root");
        const auto how = one.find("layout");
        const auto what = one.find("realm");

        if (root == one.end() || how == one.end() || what == one.end() || root->second.empty()) continue;

        const std::optional<Layout> shaped = layout(how->second);
        const std::optional<Realm> realmed = realm(what->second);

        if (!shaped || !realmed) continue;

        made.push_back(Library{talcite::fs::restored(root->second), *shaped, *realmed});
    }

    return made;
}

std::vector<std::map<std::string, std::string>> listed(std::span<const Library> shelves) {
    std::vector<std::map<std::string, std::string>> made;

    for (const Library& one : shelves)
        made.push_back({{"root", talcite::fs::stored(one.root)},
                        {"layout", std::string{convention(one.layout).name}},
                        {"realm", std::string{name_of(one.realm)}}});

    return made;
}

// Półka, na której leży ścieżka — pytanie panelu przy każdym wejściu do katalogu. Porównanie
// leksykalne po unormowaniu, bez dysku; przy zagnieżdżonych korzeniach wygrywa głębszy.
std::optional<Library> library(const stdfs::path& path, std::span<const Library> shelves) {
    const stdfs::path wanted = path.lexically_normal();

    std::optional<Library> found;
    std::size_t deepest = 0;

    for (const Library& one : shelves) {
        const stdfs::path root = one.root.lexically_normal();
        const stdfs::path relative = wanted.lexically_relative(root);

        if (relative.empty() || *relative.begin() == "..") continue;

        const std::size_t depth = static_cast<std::size_t>(std::distance(root.begin(), root.end()));

        if (!found || depth > deepest) {
            found = one;
            deepest = depth;
        }
    }

    return found;
}

Media media(const stdfs::path& file) {
    const std::string ending = lowered(talcite::fs::to_string(file.extension()));

    for (const Known& one : knowns)
        if (one.ending == ending) return one.media;

    return Media::other;
}

namespace {

constexpr std::array<std::pair<Media, std::string_view>, 7> tags{{{Media::video, "video"},
                                                                  {Media::subtitle, "subtitle"},
                                                                  {Media::image, "image"},
                                                                  {Media::nfo, "nfo"},
                                                                  {Media::audio, "audio"},
                                                                  {Media::book, "book"},
                                                                  {Media::other, "other"}}};

}

// Rodzaj pliku słowem — do zapisu (skrzynki, zaproszenia) i do rozmowy między komputerami.
std::string_view media_word(Media one) {
    for (const auto& [which, said] : tags)
        if (which == one) return said;

    return "other";
}

std::optional<Media> media_named(std::string_view said) {
    for (const auto& [which, name] : tags)
        if (name == said) return which;

    return std::nullopt;
}

// **Waga pojemnika**: wszystkie zwykłe pliki katalogu pozycji, w głąb — wideo, plakaty, NFO,
// napisy, dodatki. Tak rozumie rozmiar człowiek, który przenosi film na inny dysk. Dowiązań nie
// liczymy i za nimi nie idziemy (`walk` ich nie przechodzi), bo dowiązanie do biblioteki obok
// liczyłoby cudzą treść. Dawniej skan sumował w głąb samą treść (wideo, audio, książki), i to na
// swojej drodze: każde wejście do katalogu serialu przechodziło cały serial, zanim panel coś
// pokazał. Teraz panel dostaje pozycje od razu, a wagi dochodzą osobno (`Panels::Scales`).
talcite::Promise<std::uintmax_t> weighed(const stdfs::path& folder) {
    return talcite::fs::walk(folder).then([](std::vector<talcite::fs::Entry> found) {
        std::uintmax_t whole = 0;

        for (const talcite::fs::Entry& one : found)
            if (one.kind == talcite::fs::Kind::file) whole += one.size;

        return whole;
    });
}

}
