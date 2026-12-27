# twa — Twilight Archivist

[English](README.md) · [Przewodnik](docs/PRZEWODNIK.md)

Menedżer plików dla terminala, który utrzymuje w porządku biblioteki filmów i muzyki. Napisany na
[tal](https://github.com/hv6erT/talcite). Ekran dzielisz po swojemu: panele z każdej strony, karty
w każdym panelu, a folder, podgląd czy kartę pozycji otwierasz tam, gdzie chcesz.

## Co umie

- **Pliki.** Panele i karty, foldery w kolumnach, zaznaczanie, filtry (maski i wyrażenia
  regularne), podgląd tekstów, obrazów i PDF, właściwości pozycji. Kopiowanie, przenoszenie, kosz
  i usuwanie trwałe idą przez kolejkę zadań (F7), którą można zawieszać, przerywać i układać na
  nowo, a pasek bieżącego zadania stoi na dolnej belce; powtórzona nazwa pyta, co zrobić. Każda zmiana
  trafia do dziennika (Alt+Z), a Ctrl+Z i Ctrl+Y ją cofają i ponawiają.
- **Sieć.** Udziały Windows i Samby w „Ten komputer”, osiągane z loginem, który trzyma system, albo
  z podanym w okienku. Udział, który przestaje odpowiadać, jest pokazany jako niedostępny, bez
  czekania.
- **Biblioteki filmów.** Folder założony jako biblioteka (Alt+B) mówi o każdym filmie i serialu,
  czy jest na miejscu, do przeniesienia, do decyzji czy nierozpoznany. Bierze to z nazw na dysku,
  plików NFO i, na życzenie, ze źródeł (TMDB, Wikidata, TVmaze, AniList, IMDb),
  także po linku do jego strony (TMDB, IMDb, Filmweb, Letterboxd…). Przegląd (Alt+U)
  pokazuje, co odstaje od zasad, porządkuje to przez kolejkę i cofa w całości. Filmy wklejone do
  biblioteki wchodzą pod właściwymi nazwami, porównane z tym, co już jest. Karta pozycji (Alt+I),
  historia biblioteki (Alt+L), jej kosz, odciski filmów (bliźniaki, pliki przeniesione poza twa).
- **Biblioteki muzyki.** Albumy rozpoznawane po tagach, MusicBrainz, logu zgrania, AcoustID (z
  fpcalc) i Cover Art Archive, ważone album po albumie i edycja po edycji, porządkowanie plik po
  pliku; karta albumu zapisuje tagi.
- **Biblioteki książek.** Audiobooki i ebooki w układzie Audiobookshelf, Jellyfina, Pleksa albo
  Kavity: lektor, cykl i rok z tagów, nazw i katalogu Biblioteki Narodowej, okładka i opis obok
  książki.
- **Biblioteki komiksów.** Tomy, zeszyty i manga w układzie, który czytają Kavita i Komga, nazwane
  według `ComicInfo.xml` albo nazw plików, z brakującymi tomami w folderze serii; tytuły i numery z
  Biblioteki Narodowej, AniList (manga) i Comic Vine (z kluczem); na życzenie opis zapisany w pliku
  i CBR, CB7 albo CBT zamienione na CBZ.
- **Duże foldery.** Folder wczytuje się partiami; bibliotekę dziesięciu tysięcy filmów twa
  rozpoznaje w kilka sekund, a przy kolejnym otwarciu czyta tylko to, co się zmieniło.
- Polski i angielski, skórki, własne skróty, układ zapamiętany między uruchomieniami.

## Skąd wziąć

Paczki wydania (na stronie wydań):

- `twa-<wersja>-windows-x86_64-setup.exe`: instalator dla jednej osoby, bez praw administratora
  (do `%LOCALAPPDATA%\Programs\twa`, z wpisem w menu Start i deinstalatorem);
- `twa-<wersja>-windows-x86_64.zip`: te same pliki do rozpakowania w dowolnym miejscu;
- `twa-<wersja>-linux-x86_64.tar.gz`: `bin`, `share` i dokumenty, do rozpakowania w `~/.local`
  albo `/usr/local`;
- `twa-<wersja>-x86_64.AppImage`: jeden plik do uruchomienia na Linuksie (korzysta z systemowych
  OpenSSL 3 i libarchive);
- `SHA256SUMS`: `sha256sum -c SHA256SUMS` je sprawdza.

Paczki dla Linuksa potrzebują od systemu jego biblioteki C (glibc 2.38 lub nowszej), OpenSSL 3 i
libarchive 3.4 lub nowszej, które mają Ubuntu 24.04, Debian 13 i Fedora 39 oraz nowsze; biblioteka
C++ jest w środku.

twa działa w terminalu (na Windows w Windows Terminal albo w konsoli, gdzie indziej w dowolnym
terminalu): uruchamiasz go poleceniem `twa`. Otwiera się tam, gdzie go zostawiono, albo w folderze,
który wskazują opcje.

## Bezpieczeństwo

- twa nie przechowuje haseł. Hasła udziałów i klucz TMDB trafiają do magazynu systemu (Menedżer
  poświadczeń, Pęk kluczy, Secret Service) albo nie są zapamiętywane wcale.
- To, co by tę ochronę osłabiało (własne skróty kryptograficzne, plik sekretów, loginy zapamiętane
  przez Windows), istnieje w tal tylko za przełącznikami, które są wyłączone; wydania z którymkolwiek
  włączonym nie da się zbudować.
- twa niczego nie zmienia w bibliotece bez planu, który najpierw widzisz, a każdy plan można cofnąć.

## Budowa

twa buduje się CMake 3.25 lub nowszym, Ninją i kompilatorem C++20 (MSVC 2022, GCC 14, Clang 17; tal odmawia GCC 13, który źle kompiluje jego korutyny). talcite
i talcite-adapters są podmodułami gita (`external/talcite`, `external/talcite-adapters`),
przypiętymi do commitów, z którymi twa sprawdzono. Archiwa obsługuje libarchive 3.4 lub nowsza: na
Linuksie jej pliki deweloperskie (`libarchive-dev`, `libarchive-devel`); na Windows przez vcpkg,
który przy pierwszej budowie kompiluje ją z `vcpkg.json` do programu:

```
git clone https://github.com/microsoft/vcpkg C:\vcpkg
C:\vcpkg\bootstrap-vcpkg.bat -disableMetrics
setx VCPKG_ROOT C:\vcpkg                               # potem nowe okno wiersza poleceń
```

Skrypt, a gdy nic nie podaje toolchaina, także sam CMake (Visual Studio, które otwiera folder i
konfiguruje z `CMakePresets.json`, albo `cmake --preset x64-debug`), bierze wtedy toolchain vcpkg z
`VCPKG_ROOT`, a bez niej z vcpkg w PATH, z trypletem statycznym (`x64-windows-static`, a dla
MinGW-w64 `x64-mingw-static`). Bez libarchive `define TWA_LIBARCHIVE=OFF` buduje twa, które czyta
tylko zip, tar i tar.gz; takie jest zawsze twa zbudowane dla Windows z Linuksa. `vcpkg.json`
przypina porty do vcpkg 2026.10.16 (`builtin-baseline`), czego wymaga vcpkg dołączony do Visual
Studio; starszy klon vcpkg potrzebuje najpierw `git pull`.

```
git clone --recursive https://github.com/hv6erT/twa
cd twa
cmake -P scripts/build.cmake tests                   # budowa i próby
cmake -P scripts/build.cmake package pdfium          # tarball, a na Windows zip i instalator
cmake -P scripts/build.cmake windows package pdfium  # Windows z Linuksa: zip i instalator
```

Ten sam skrypt działa na Linuksie i na Windows (tam w „x64 Native Tools Prompt” VS 2022 dla MSVC
albo z MinGW-w64 na PATH); `cmake -P scripts/build.cmake help` opisuje wszystkie słowa. Skrypt
wybiera preset z `CMakePresets.json`, który podsuwają też IDE (Visual Studio, VS Code, CLion), a
`cmake --workflow --preset linux-check` (albo `x64-check`, `mingw-check`) buduje i sprawdza bez
skryptu. PDFium wchodzi tylko ze słowem `pdfium`. Instalator wymaga
makensis (NSIS 3), AppImage — appimagetool i runtime AppImage (`runtime-x86_64` z
AppImage/type2-runtime), podane skryptowi (`appimage NARZĘDZIE RUNTIME`), żeby podczas budowy nic nie
było pobierane. Wersja, którą
podaje twa, to wersja projektu na jego tagu (`1.0.0` na `v1.0.0`), a poza nim z commitem, z którego
zbudowano (`1.0.0+1f1d6dc`). Lista kroków wydania jest w [docs/RELEASE.md](docs/RELEASE.md).

Dwa przełączniki pomagają znaleźć zacięcie okna. `-DTAL_LOOP_GUARD=ON` zatrzymuje program, gdy
blokujące wywołanie tal biegnie na wątku jego pętli; z nim budowane są próby. `-DTWA_STALL_DUMP=ON`
każe twa zapisywać stosy wątków do `stalls.txt` obok ustawień, gdy pętla milczy 5 s. Domyślnie oba
są wyłączone.

## Licencja

twa: GNU General Public License w wersji 3 lub późniejszej (`LICENSE`). tal, PDFium i to, z czego
PDFium się składa, mają własne licencje (`licences/`), w całości w Pomoc → O programie.

Dane o filmach: TMDB (ten program korzysta z API TMDB, ale nie jest przez TMDB popierany ani
certyfikowany), Wikidata (CC0), TVmaze (CC BY-SA 4.0), AniList, IMDb (Information courtesy of IMDb
(https://www.imdb.com). Used with permission.). Dane o muzyce: MusicBrainz (CC0),
AcoustID, Cover Art Archive. Dane o książkach: Biblioteka Narodowa (CC0), Open Library.

Współtworzone przez Claude AI (Anthropic).
