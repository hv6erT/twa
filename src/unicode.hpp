#pragma once

#include <string>
#include <string_view>

namespace twa::unicode {

// Klucz do porównania nazw bez wielkości liter i bez różnicy postaci Unicode: postać rozłożona (NFD)
// i proste składanie wielkości. macOS oddaje nazwy rozłożone („e" i akcent osobno), Windows i Linux
// zwykle złożone — „Amélie" bywa więc dwoma ciągami bajtów; „Żywot" i „żywot" to na NTFS i APFS
// jeden plik. Porównanie znało dawniej tylko ASCII. Klucz jest do porównań, nie do pokazywania.
[[nodiscard]] std::string caseless(std::string_view text);

}
