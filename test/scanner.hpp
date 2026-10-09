#pragma once

#include <filesystem>
#include <optional>
#include <string>

// Skaner programu antywirusowego podstawiony w PATH na czas próby (POSIX): demon ClamAV, który nie
// działa, i `clamscan`, który zgłasza plik z napisem „ZARAZA". Bez skanera — PATH z pustym katalogiem.
// Na Windows nic nie podstawia: tam skanuje usługa załączników systemu.
namespace sharing {

class Scanner {
public:
    explicit Scanner(const std::filesystem::path& bin, bool present = true);

    Scanner(const Scanner&) = delete;
    Scanner& operator=(const Scanner&) = delete;

    ~Scanner();

private:
    std::optional<std::string> was_;
};

}
