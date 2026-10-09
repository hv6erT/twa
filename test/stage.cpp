#include "stage.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <exception>
#include <fstream>
#include <iterator>
#include <memory>
#include <system_error>
#include <version>

#ifdef _WIN32
#include <windows.h>
#endif

#include "talcite/encoding.hpp"
#include "talcite/fs.hpp"
#include "twa/lang.hpp"
#include "twa/skins.hpp"

namespace {

// Czekanie na dzwonku pętli, nie na zegarze: praca puli, która wraca na pętlę, dzwoni i budzi
// próbę od razu; praca, która nie wraca (plik pisany w tle), budzi ją najpóźniej po tym czasie.
constexpr std::chrono::milliseconds nap{5};

// Tyle najwyżej czeka `awaited` — dość, żeby przeczekać wolną maszynę, i dość mało, żeby próba,
// która czeka na coś, co nie przyjdzie, padła w rozsądnym czasie.
constexpr std::chrono::seconds patience{10};

}

// Wiersz widoku jako tekst: komórki bez litery (druga połowa szerokiego znaku) pomijamy, odstępy
// na końcu obcinamy — ramka, jeśli jest, i tak stoi na końcu.
std::string read(const talcite::View& one, int y) {
    std::string made;

    for (int x = 0; x < one.size().wide; ++x)
        if (const char32_t letter = one.at({x, y}).letter; letter != 0) talcite::utf8::encode(letter, made);

    while (!made.empty() && made.back() == ' ') made.pop_back();

    return made;
}

bool anywhere(const talcite::View& one, std::string_view said) { return !row(one, said).empty(); }

// Ścieżka zapisana w próbie ukośnikami, tak jak pokazuje ją system: okna twa mówią ścieżkami
// systemu, więc na Windows z ukośnikiem wstecznym.
std::string native(std::string_view relative) {
    std::string made{relative};

#ifdef _WIN32
    std::replace(made.begin(), made.end(), '/', '\\');
#endif

    return made;
}

// Treść pliku, który pisze program, czytana tak, żeby mu nie przeszkodzić. Na Windows plik otwiera
// się z `FILE_SHARE_DELETE`, jak w `shelf::slurped`: `std::ifstream` dzieli tylko odczyt i zapis,
// a próba, która w pętli `awaited` co chwilę otwierała plik, odbierała programowi przemianowanie
// na tę nazwę („Cannot rename") — porażka była dziełem samej próby. Brak pliku to pusty napis.
#ifdef _WIN32
std::string peeked(const std::filesystem::path& where) {
    const HANDLE one = CreateFileW(where.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                   nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

    if (one == INVALID_HANDLE_VALUE) return {};

    std::string made;
    std::array<char, 4096> part{};
    DWORD got = 0;

    while (ReadFile(one, part.data(), static_cast<DWORD>(part.size()), &got, nullptr) != 0 && got != 0)
        made.append(part.data(), got);

    CloseHandle(one);

    return made;
}
#else
std::string peeked(const std::filesystem::path& where) {
    std::ifstream input{where, std::ios::binary};

    return {std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}
#endif

// Pierwszy wiersz, w którym stoi napis — pusty, gdy nigdzie.
std::string row(const talcite::View& one, std::string_view said) {
    for (int y = 0; y < one.size().high; ++y)
        if (std::string made = read(one, y); made.find(said) != std::string::npos) return made;

    return {};
}

talcite::ui::KeyEvent keyed(char32_t letter, talcite::ui::Mods mods) {
    return talcite::ui::KeyEvent{talcite::ui::Key{letter, mods}};
}

// Klawisz przez korzeń, jak od terminala — korzeń trzyma okna do końca zdarzenia, więc przycisk,
// który zdejmuje własne okno, nie zostaje bez właściciela.
bool pressed(talcite::ui::Root& top, talcite::ui::Code code, talcite::ui::Mods mods) {
    talcite::ui::KeyEvent what{talcite::ui::Key{code, mods}};

    return top.dispatch(what);
}

bool pressed(talcite::ui::Root& top, char32_t letter, talcite::ui::Mods mods) {
    talcite::ui::KeyEvent what = keyed(letter, mods);

    return top.dispatch(what);
}

// Napis litera po literze, w UTF-8 — polskie litery wchodzą jako jeden znak, nie dwa bajty.
void typed(talcite::ui::Root& top, std::string_view what) {
    std::size_t at = 0;

    while (at < what.size()) {
        talcite::ui::KeyEvent letter{talcite::utf8::decode(what, at)};

        (void)top.dispatch(letter);
    }
}

// Świeży, pusty katalog próby w katalogu tymczasowym — to, co było tam po poprzednim biegu, znika.
std::filesystem::path nooked(std::string_view name) {
    const std::filesystem::path made = std::filesystem::temp_directory_path() / talcite::fs::from_string(name);

    std::error_code why;

    std::filesystem::remove_all(made, why);
    std::filesystem::create_directories(made, why);

    return made;
}

// Plik danej długości bez pisania treści — `resize_file`. libc++ pod Windows ścina w nim długość do
// 32 bitów (jego `off_t`), z 5 GiB robi 1 GiB; tam to samo, co robi `resize_file` MSVC, przez system.
void stretched(const std::filesystem::path& where, std::uintmax_t size, std::error_code& why) {
    why.clear();

#if defined(_WIN32) && defined(_LIBCPP_VERSION)
    const HANDLE file = CreateFileW(where.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);

    if (file == INVALID_HANDLE_VALUE) {
        why.assign(static_cast<int>(GetLastError()), std::system_category());

        return;
    }

    FILE_END_OF_FILE_INFO end{};

    end.EndOfFile.QuadPart = static_cast<LONGLONG>(size);

    if (SetFileInformationByHandle(file, FileEndOfFileInfo, &end, sizeof end) == 0)
        why.assign(static_cast<int>(GetLastError()), std::system_category());

    CloseHandle(file);
#else
    std::filesystem::resize_file(where, size, why);
#endif
}

// Dowiązanie, o ile system je zakłada: Windows bez uprawnienia odmawia, a Wine przyjmuje i nie
// zakłada niczego (libc++ wierzy mu na słowo, libstdc++ pod MinGW nawet nie pyta). Próba, która go
// potrzebuje, wycofuje się wtedy zamiast oskarżać program.
bool symlinked(const std::filesystem::path& where, const std::filesystem::path& onto, bool folder) {
    std::error_code why;

    if (folder) std::filesystem::create_directory_symlink(onto, where, why);
    else std::filesystem::create_symlink(onto, where, why);

    return !why && std::filesystem::is_symlink(std::filesystem::symlink_status(where, why)) && !why;
}

// Dołączona skórka z projektu w katalogu skórek użytkownika — tak, jak trafiłaby tam przy instalacji.
// Próba, która przechodzi przez OK w opcjach, zakłada skórkę z ustawień i potrzebuje jej pliku;
// dawniej dostawała go od prób wyglądu, które biegły wcześniej, i sama padała.
void shipped(std::string_view skin) {
    const std::filesystem::path root = std::filesystem::path{__FILE__}.parent_path().parent_path();
    const std::string file = std::string{skin} + ".json";

    std::error_code why;

    std::filesystem::create_directories(twa::skins::where(), why);
    std::filesystem::copy_file(root / "skins" / file, twa::skins::where() / file,
                               std::filesystem::copy_options::overwrite_existing, why);
}

// Dołączony język w katalogu języków użytkownika na czas próby — tak, jak trafiłby tam przy
// instalacji. Plik schodzi razem z obiektem: język `auto` bierze najbliższy z wykazu, więc polski,
// który został po jednej próbie, mówił do następnych po polsku na każdym polskim systemie.
Bundled::Bundled(std::string_view code) : file_{twa::Lang::where() / (std::string{code} + ".json")} {
    const std::filesystem::path root = std::filesystem::path{__FILE__}.parent_path().parent_path();

    std::error_code why;

    std::filesystem::create_directories(twa::Lang::where(), why);
    std::filesystem::copy_file(root / "lang" / file_.filename(), file_, std::filesystem::copy_options::overwrite_existing,
                               why);
}

Bundled::~Bundled() {
    std::error_code why;

    std::filesystem::remove(file_, why);
}

// Obracamy pętlę, aż warunek zajdzie albo minie cierpliwość. Warunek sprawdzamy po każdym obrocie,
// bo ciąg dalszy obietnicy wraca na pętlę i bez obrotu nic się nie zmieni.
bool awaited(talcite::Loop& loop, const std::function<bool()>& until) {
    const auto end = std::chrono::steady_clock::now() + patience;

    while (std::chrono::steady_clock::now() < end) {
        (void)loop.turn();

        if (until()) return true;

        (void)loop.bell().wait(nap);
    }

    (void)loop.turn();

    return until();
}

// Kilka obrotów pętli dla sprawdzenia, że coś **nie** zaszło: czekamy na dzwonku po każdym, więc
// to, co i tak miało wrócić, zdąży.
void settled(talcite::Loop& loop, int turns) {
    for (int at = 0; at < turns; ++at) {
        (void)loop.bell().wait(nap);
        (void)loop.turn();
    }
}

// Obietnica doprowadzona do końca na pętli próby — także taka, która po drodze wraca na pętlę
// (`here`), więc `await` by tu zawisło. Oddaje pusty napis przy spełnieniu, zdanie błędu przy
// odrzuceniu, a gdy nie rozstrzygnie się w terminie — napis, który to mówi. Wynik odbiera pętla
// (`on`): obietnica, która kończy się na puli, pisała znacznik końca z wątku puli, a próba czytała
// go z głównego — wyścig, który pokazał TSan.
std::string outcome(talcite::Loop& loop, talcite::Promise<void> what) {
    const auto over = std::make_shared<bool>(false);
    const auto said = std::make_shared<std::string>();

    talcite::Promise<void> kept = what.on(loop)
                                      .then([over] { *over = true; })
                                      .fail([over, said](const std::exception& why) {
                                          *said = why.what();
                                          *over = true;

                                          if (said->empty()) *said = "odrzucone bez słowa";
                                      });

    kept.start();

    if (!awaited(loop, [over] { return *over; })) return "nie rozstrzygnęło się";

    return *said;
}

// Konsola bez terminala: nie ma z kim rozmawiać, więc badanie nie pyta, nic nie słyszy, a to, co
// `Term` napisze, przepada — zamiast lądować w wydruku prób. Środowisko ma typowego terminala,
// nie procesu, żeby barwy nie zależały od tego, z czego uruchomiono przebieg.
std::string_view Mute::name() const { return "mute console"; }

std::optional<std::string> Mute::variable(std::string_view name) const {
    if (name == "TERM") return std::string{"xterm-256color"};

    if (name == "LANG") return std::string{"C.UTF-8"};

    return std::nullopt;
}

bool Mute::lively() const { return false; }

bool Mute::vt() const { return false; }

std::optional<talcite::ui::Size> Mute::size() const { return std::nullopt; }

std::chrono::milliseconds Mute::double_click() const { return std::chrono::milliseconds{400}; }

void Mute::raw(bool) {}

void Mute::write(std::string_view) {}

std::string Mute::hear(std::optional<std::chrono::milliseconds>, const talcite::Bell*) { return {}; }

// Schowek w pamięci. Próby nie sięgają do systemowego — na Windows nadpisywałyby użytkownikowi
// to, co miał skopiowane.
std::string_view Pocket::name() const { return "pocket"; }

bool Pocket::copy(std::string_view what) {
    ++copies;

    kept = std::string{what};

    return true;
}

std::optional<std::string> Pocket::paste() { return kept; }

talcite::Seam<talcite::Console> muted() { return talcite::Seam<talcite::Console>{std::make_shared<Mute>()}; }

talcite::Seam<talcite::Clipboard> pocketed() { return talcite::Seam<talcite::Clipboard>{std::make_shared<Pocket>()}; }
