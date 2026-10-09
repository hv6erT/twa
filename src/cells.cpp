#include "cells.hpp"

#include <array>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <string_view>
#include <utility>

#include "talcite/encoding.hpp"
#include "talcite/fs.hpp"
#include "twa/lang.hpp"
#include "twa/sizes.hpp"
#include "text.hpp"

namespace twa::ui::cells {

// Liczba z odstępami tysięcy, jak `size_trunc_sep` w MC: `1,234,567`. Liczy ją i stopka panelu,
// i okno nadpisania w ekranie — przedtem stała w obu plikach jako ta sama funkcja.
std::string grouped(std::uintmax_t much) {
    std::string made = std::to_string(much);

    for (int at = static_cast<int>(made.size()) - 3; at > 0; at -= 3)
        made.insert(static_cast<std::size_t>(at), ",");

    return made;
}

namespace {

using talcite::fs::Entry;
using talcite::fs::Kind;

// **Kolumny z ustawień**: `panel.columns` poza półką, `shelf.columns` na półce — bo kolumna
// tytułu w zwykłym katalogu byłaby pusta. Trzy jak w Midnight Commanderze (nazwa bierze resztę
// szerokości, rozmiar i czas w prawo o stałej szerokości) i pięć z karty pozycji; wpis bez pozycji
// ma w nich pustkę. Nazwa nieznana w wykazie schodzi po cichu, pusty wykaz daje trzy z MC, bo panel
// bez kolumn nie jest panelem. Porządek zostaje po nazwie, rozmiarze i czasie — sortowanie po
// tytule to osobna sprawa. Nagłówki idą z `Lang`.
constexpr int sizing = 7;
constexpr int timing = 12;

struct Columned {
    std::string_view key;
    Column column;
    const char* header;
    int wide;
    talcite::ui::Justify justify;
};

constexpr std::array<Columned, 9> columned{{
    {"name", Column::name, "name", 0, talcite::ui::Justify::left},
    {"size", Column::size, "size", sizing, talcite::ui::Justify::right},
    {"written", Column::modified, "time", timing, talcite::ui::Justify::right},
    {"title", Column::title, "title", 0, talcite::ui::Justify::left},
    {"year", Column::year, "year", 9, talcite::ui::Justify::right},
    {"genre", Column::genre, "genre", 16, talcite::ui::Justify::left},
    {"runtime", Column::runtime, "runtime", 5, talcite::ui::Justify::right},
    {"rated", Column::rated, "rated", 7, talcite::ui::Justify::left},
    {"state", Column::state, "lens", 1, talcite::ui::Justify::left},
}};

const Columned& entry_of(Column one) {
    for (const Columned& each : columned)
        if (each.column == one) return each;

    return columned.front();
}

// Komórka kolumny z karty; rok serialu to zakres, jak w polu karty — otwarty to `2001-`.
std::string carded(Column one, const shelf::Item& item) {
    const shelf::Card& card = item.card;

    switch (one) {
        case Column::title: return card.identity.title;
        case Column::year: return shelf::yeared(card.identity.years, shelf::nature(card.identity.kind).ranged);
        case Column::genre:
            if (const auto* genres = card.description.get<std::vector<std::string>>(shelf::Trait::genre)) return joined(*genres);

            return {};
        case Column::runtime:
            if (const auto* minutes = card.description.get<std::chrono::minutes>(shelf::Trait::runtime))
                return std::to_string(minutes->count());

            return {};
        case Column::rated:
            if (const auto* rated = card.description.get<std::string>(shelf::Trait::rated)) return *rated;

            return {};
        default: return {};
    }
}

// Rodzaje plików po rozszerzeniu — listy z `misc/filehighlight.ini` Midnight Commandera,
// przepisane w całości, żeby ten sam plik był tego samego koloru tu i tam.
struct Kinded {
    const char* role;
    std::string_view extensions;
};

constexpr std::array<Kinded, 6> kinded{{
    {"twa.file.archive",
     ";7z;aab;aar;ace;apk;arc;arj;ark;br;bz2;cab;cpio;ddeb;deb;gz;lha;lz;lz4;lzh;lzma;lzo;rar;rpm;"
     "tar;tbz;tbz2;tgz;tlz;txz;tzo;tzst;udeb;vsix;xapk;xz;z;zip;zoo;zst;"},
    {"twa.file.doc",
     ";chm;css;ctl;diz;doc;docm;docx;dtd;fodg;fodp;fods;fodt;htm;html;json;letter;lsm;mail;man;"
     "markdown;md;me;mkd;msg;nroff;odg;odp;ods;odt;pdf;po;ppt;pptm;pptx;ps;rtf;sgml;shtml;tex;text;"
     "txt;xls;xlsm;xlsx;xml;xsd;xslt;"},
    {"twa.file.source",
     ";ada;asm;awk;bash;bnf;c;c++;caml;cc;cgi;cpp;cxx;diff;ebnf;erl;go;h;h++;hh;hi;hpp;hs;inc;jasm;"
     "jav;java;js;m2;m2o;m4;mak;mjs;ml;mli;mll;mlp;mly;pas;patch;php;phps;pl;pm;prg;py;rb;s;sas;sh;"
     "sl;st;swift;tcl;tk;tm;tmo;tsx;xq;"},
    {"twa.file.media",
     ";3gp;aac;ac3;ape;asf;avi;awb;dts;flac;flv;it;m3u;m4a;m4v;med;mid;midi;mkv;mod;mol;mov;mp2;"
     "mp3;mp4;mpeg;mpg;mpl;ogg;ogv;opus;s3m;ts;umx;vob;wav;webm;wma;wmv;xm;y4m;"},
    {"twa.file.graph",
     ";ai;avif;bmp;cdr;eps;gif;heic;heif;hif;ico;jp2;jpeg;jpg;jxl;omf;pcx;pic;png;psb;psd;rle;svg;"
     "tga;tif;tiff;webp;wmf;xbm;xcf;xpm;"},
    {"twa.file.database", ";cdx;dat;db;dbf;dbi;dbx;fox;mdb;mdn;mdx;msql;mssql;pgsql;sql;ssql;"},
}};

// Rola nazwy w kolejności z `filehighlight.ini` MC: rodzaj wpisu (katalog, dowiązanie wiszące,
// dowiązanie, urządzenie, specjalny), potem wykonywalny, potem nazwa i rozszerzenie.
std::string roled(const Entry& one) {
    switch (one.kind) {
        case Kind::folder: return "twa.file.directory";
        case Kind::link: return one.attributes.stale ? "twa.file.stalelink" : "twa.file.symlink";
        case Kind::device: return "twa.file.device";
        case Kind::special: return "twa.file.special";
        default: break;
    }

    if (one.attributes.executable) return "twa.file.executable";

    const std::string name = lowered(talcite::fs::to_string(one.where.filename()));

    if (name.starts_with("core.") || name == "core") return "twa.file.core";
    if (name.starts_with("#") || name.ends_with("~")) return "twa.file.temp";

    const std::string ending = lowered(talcite::fs::to_string(one.where.extension()));

    if (ending.empty()) return {};

    const std::string needle = ';' + ending.substr(1) + ';';

    if (needle == ";bak;" || needle == ";part;" || needle == ";tmp;") return "twa.file.temp";

    for (const Kinded& which : kinded)
        if (which.extensions.find(needle) != std::string_view::npos) return which.role;

    return {};
}

// Czas jak w MC: `Sep  8 05:40` dla bieżącego roku, `Sep  8  2025` dla starszych — dwanaście
// kratek. Nazwy miesięcy angielskie, jak wszystko, co nie idzie przez `Lang`; to jest zapis daty,
// nie napis interfejsu.
std::string timed(std::chrono::sys_seconds when, std::chrono::sys_seconds now) {
    constexpr std::array<const char*, 12> months{"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                                 "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

    const std::chrono::year_month_day day{std::chrono::floor<std::chrono::days>(when)};
    const std::chrono::year_month_day today{std::chrono::floor<std::chrono::days>(now)};

    const std::chrono::hh_mm_ss clock{when - std::chrono::floor<std::chrono::days>(when)};

    const unsigned month = static_cast<unsigned>(day.month());
    const unsigned which = month >= 1 && month <= 12 ? month - 1 : 0;

    char made[16];

    if (day.year() == today.year())
        std::snprintf(made, sizeof made, "%s %2u %02d:%02d", months[which],
                      static_cast<unsigned>(day.day()), static_cast<int>(clock.hours().count()),
                      static_cast<int>(clock.minutes().count()));
    else
        std::snprintf(made, sizeof made, "%s %2u  %4d", months[which],
                      static_cast<unsigned>(day.day()), static_cast<int>(day.year()));

    return made;
}

}

// **Czas na zegarze człowieka.** System podaje czas pliku w UTC; panel pokazywał go wprost, więc
// w Polsce rozjeżdżał się o godzinę zimą i o dwie latem, a plik zapisany o 00:30 stał we wczorajszej
// dacie. Przesunięcie bierzemy **dla tamtej chwili**, nie dla dzisiejszej — plik z lipca pokazuje
// czas letni także w grudniu — z tablic stref systemu, tych samych, których używa Eksplorator i `ls`.
std::chrono::sys_seconds localized(std::chrono::sys_seconds when) {
    const std::time_t at = static_cast<std::time_t>(when.time_since_epoch().count());

    std::tm local{};

#ifdef _WIN32
    if (localtime_s(&local, &at) != 0) return when;

    const std::time_t back = _mkgmtime(&local);
#else
    if (localtime_r(&at, &local) == nullptr) return when;

    const std::time_t back = timegm(&local);
#endif

    if (back == static_cast<std::time_t>(-1)) return when;

    return when + std::chrono::seconds{back - at};
}

// Czas zapisu jak w kolumnie panelu — okno historii mówi o wpisach tym samym zapisem, co panel o plikach.
std::string stamped(std::chrono::sys_seconds when, std::chrono::sys_seconds now) {
    return timed(localized(when), localized(now));
}

// **„Ten komputer" w trzech kolumnach**: nazwa, wolne miejsce i rozmiar — jak wykaz dysków
// w Eksploratorze i w Farze. Rozmiar mówi też to, czego nie da się zmierzyć: niedostępny nośnik
// i dziedzinę biblioteki.
std::vector<talcite::ui::TableColumn> place_headers() {
    const Lang& said = Lang::instance();

    return {talcite::ui::TableColumn{said.get("panel", "name"), 0, talcite::ui::Justify::left},
            talcite::ui::TableColumn{said.get("places", "free"), sizing, talcite::ui::Justify::right},
            talcite::ui::TableColumn{said.get("panel", "size"), sizing + 4, talcite::ui::Justify::right}};
}

namespace {

constexpr std::array<std::pair<talcite::fs::Known, const char*>, 7> knowns{{{talcite::fs::Known::home, "home"},
                                                                           {talcite::fs::Known::desktop, "desktop"},
                                                                           {talcite::fs::Known::documents, "documents"},
                                                                           {talcite::fs::Known::downloads, "downloads"},
                                                                           {talcite::fs::Known::music, "music"},
                                                                           {talcite::fs::Known::pictures, "pictures"},
                                                                           {talcite::fs::Known::videos, "videos"}}};

// Korzeń tak, jak go człowiek nazywa: `C:` bez ukośnika, `/` jako `/`, reszta bez ukośnika na końcu.
std::string shown(const std::filesystem::path& where) {
    std::string made = talcite::fs::to_string(where);

    while (made.size() > 1 && (made.back() == '/' || made.back() == '\\')) made.pop_back();

    return made;
}

}

// Nazwa miejsca w pierwszej kolumnie. Folder znany mówi nazwą z `Lang` i ukośnikiem z przodu, jak
// katalog. Nośnik — korzeniem, a obok tym, co o nim wiadomo: za literą dysku sieciowego jego udział,
// przy dysku etykieta (ale nie nazwa urządzenia `/dev/…`, która człowiekowi nic nie mówi).
// Biblioteka — nazwą swojego katalogu.
std::string place_name(const Place& one) {
    switch (one.group) {
        case Place::Group::folder:
            for (const auto& [known, key] : knowns)
                if (one.known == known) return "/" + Lang::instance().get("places", key);

            return "/" + shown(one.where);
        case Place::Group::volume: {
            const std::string base = shown(one.where);

            if (!one.volume.has_value()) return base;

            if (one.volume->mount == talcite::fs::Mount::remote && !one.volume->source.empty())
                return base + "  " + shown(one.volume->source);

            const std::string& label = one.volume->label;

            if (!label.empty() && label.front() != '/' && label != base) return base + "  " + label;

            return base;
        }
        case Place::Group::share: return shown(one.where);
        case Place::Group::library:
            return one.where.has_filename() ? talcite::fs::to_string(one.where.filename()) : shown(one.where);
    }

    return shown(one.where);
}

// Wiersz miejsca. Nośnik bez odpowiedzi stoi w barwie zerwanego dowiązania — tam, gdzie człowiek
// szuka czegoś, czego nie ma.
talcite::ui::TableRow place_row(const Place& one) {
    const Lang& said = Lang::instance();

    const std::string role = one.reachable ? "twa.file.directory" : "twa.file.stalelink";

    std::string free;
    std::string size;

    if (!one.reachable) {
        size = said.get("places", "away");
    } else if (one.group == Place::Group::library && one.realm.has_value()) {
        size = said.get("realm", std::string{shelf::name_of(*one.realm)});
    } else if (one.volume.has_value() && one.volume->space.total > 0) {
        free = sized(one.volume->space.free);
        size = sized(one.volume->space.total);
    }

    return {talcite::ui::TableCell{place_name(one), role}, talcite::ui::TableCell{free, {}},
            talcite::ui::TableCell{size, {}}};
}

// Nazwy kolumn, jakie panel zna — słownik dla okna opcji (`Panel::columns()`), żeby nie
// przepisywało tabeli.
std::vector<std::string> names() {
    std::vector<std::string> made;

    for (const Columned& each : columned) made.emplace_back(each.key);

    return made;
}

// Kolumny po nazwach, w podanym porządku — wykaz podaje panel, a panelowi ekran z ustawień.
// Nazwa nieznana schodzi po cichu, pusty wykaz daje trzy z MC, bo panel bez kolumn nie jest panelem.
std::vector<Column> picked(const std::vector<std::string>& keys) {
    std::vector<Column> made;

    for (const std::string& key : keys)
        for (const Columned& each : columned)
            if (each.key == key) made.push_back(each.column);

    if (made.empty()) made = {Column::name, Column::size, Column::modified};

    return made;
}

// Wiersze jednego przesiania. Napisy `UP--DIR` i `SUB-DIR` oraz „teraz" dla kolumny czasu bierzemy
// raz, przy narodzinach, a nie przy każdym wierszu — źródło tabeli woła `row` przy każdym
// malowaniu.
Rows::Rows(std::vector<Column> these)
    : these_(std::move(these)),
      updir_(Lang::instance().get("panel", "updir")),
      subdir_(Lang::instance().get("panel", "subdir")),
      now_(std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now())) {}

// Nagłówki z `Lang`, szerokość i wyrównanie z tabeli kolumn.
// Porządek, który daje klik w nagłówek kolumny (U6): nazwa, rozmiar i czas — te, które MC też
// sortuje. Kolumny karty porządku nie mają: panel sortuje wpisy na dysku, nie pozycje półki.
std::optional<Order> order_of(Column one) {
    switch (one) {
        case Column::name: return Order::name;
        case Column::size: return Order::size;
        case Column::modified: return Order::modified;
        default: return std::nullopt;
    }
}

std::vector<talcite::ui::TableColumn> Rows::headers() const {
    const Lang& said = Lang::instance();

    std::vector<talcite::ui::TableColumn> made;

    for (const Column one : these_) {
        const Columned& each = entry_of(one);

        made.push_back(talcite::ui::TableColumn{said.get("panel", each.header), each.wide, each.justify});
    }

    return made;
}

// Katalog nosi ukośnik z przodu, jak w MC — to informacja, nie ozdoba: rozróżnia katalog od pliku
// także na terminalu bez barw. Kolumny karty biorą z pozycji półki, a wpis bez pozycji ma w nich
// pustkę. Katalog pozycji półki ma w kolumnie rozmiaru swoją wagę, gdy już doszła (`Panels::Scales`)
// — jak katalog w MC po policzeniu rozmiaru (Ctrl+Space); do tego czasu napis katalogu.
talcite::ui::TableRow Rows::row(const Entry& one, const shelf::Item* item, bool up, const Seen& seen) const {
    const bool folder = one.kind == Kind::folder;

    const std::string name =
        up ? std::string{".."} : (folder ? "/" : "") + talcite::fs::to_string(one.where.filename());

    talcite::ui::TableRow made;

    for (const Column column : these_) {
        switch (column) {
            case Column::name:
                made.push_back(talcite::ui::TableCell{name, up ? std::string{"twa.file.directory"} : roled(one)});
                break;
            case Column::size: {
                const bool weighed = item != nullptr && item->size.has_value();

                made.push_back(talcite::ui::TableCell{
                    up ? updir_ : !folder ? sized(one.size) : weighed ? sized(*item->size) : subdir_, {}});
                break;
            }
            case Column::modified:
                made.push_back(talcite::ui::TableCell{up ? std::string{} : stamped(one.modified, now_), {}});
                break;
            case Column::state: {
                std::string mark;

                if (!up && seen.mark != 0) talcite::utf8::encode(seen.mark, mark);

                made.push_back(talcite::ui::TableCell{std::move(mark), up ? std::string{} : seen.role});
                break;
            }
            case Column::title:
            case Column::year:
                // Soczewka mówi tytułem kandydata, za którym pozycja pójdzie — w języku z ustawień,
                // a przy pozycji do potwierdzenia dopisuje, ilu jest kandydatów.
                if (!up && seen.judgment != nullptr && seen.judgment->identity) {
                    const shelf::Identity& known = *seen.judgment->identity;

                    if (column == Column::year) {
                        made.push_back(talcite::ui::TableCell{shelf::yeared(known.years, shelf::nature(known.kind).ranged), {}});
                    } else {
                        made.push_back(talcite::ui::TableCell{known.title, {}});
                    }

                    break;
                }

                if (!up && column == Column::title && seen.judgment != nullptr &&
                    seen.judgment->standing == shelf::Standing::doubtful && seen.judgment->candidates > 0) {
                    const std::string title = item != nullptr ? carded(column, *item) : std::string{};

                    made.push_back(talcite::ui::TableCell{
                        (title.empty() ? std::string{} : title + " ") + "(" + std::to_string(seen.judgment->candidates) + ")", {}});
                    break;
                }

                made.push_back(talcite::ui::TableCell{item != nullptr ? carded(column, *item) : std::string{}, {}});
                break;
            default:
                made.push_back(talcite::ui::TableCell{item != nullptr ? carded(column, *item) : std::string{}, {}});
                break;
        }
    }

    return made;
}

}
