# TODO

Lista rzeczy do zrobienia w twa i talcite, zanim wypadną z głowy. Co zrobione, schodzi z listy
(ślad zostaje w historii zmian i w CLAUDE.md).

## Windows (MSVC) — po poprawkach c347, do potwierdzenia przebiegiem `scripts/verify.py`

- [ ] **X25519 w CNG** — kolejność bajtów poprawiona według obserwacji z cudzego projektu;
  rozstrzygną wektory RFC w `talcite-adapters-test` (verify.py uruchamia go od c347). Jeśli padną,
  kolejność jest odwrotna i trzeba ją odwrócić w `cng/cipher.cpp`.
- [ ] **Zawieszenie prób twa** — nie odtworzone tutaj; od c347 log kończy się na ostatniej próbie
  przed zawieszeniem (wyjście opróżniane po każdej).
- [ ] **Zatwierdzenie „solaris (1972)”** (approving.cpp) — poprawka prawdopodobna (`stamped`), nie
  pewna.
- [ ] **Próby talcite i ASan pod MSVC** — jeszcze nie przebiegły.

## Do sprawdzenia na żywo (Hubert)

- [ ] Czas otwarcia biblioteki na NAS-ie: pierwsza wizyta i następna (c316).
- [ ] Porządkowanie: Evans S01E04 dostaje nazwę z samym kodem, NFO bez „720p]” (c317).
- [ ] Szybki filtr: Ctrl+F, Enter, potem znowu Ctrl+F, skasowanie i Enter zdejmują filtr (c317).
- [ ] Przycisk „Filtr…” i Tab z szybkiego filtra, nowy wygląd okna Filtr (c321).

## Do zbadania

- [ ] **UBSan w `promise.cpp`** (talcite): 9 uwag „invalid vptr … `_Sp_counted_ptr_inplace`” przy
  przebiegu całego pliku, nie samej próby — prawdziwy błąd czy fałszywy alarm.
- [ ] **Tytuł odcinka w nawiasie okrągłym** — „Chrzciny (1080p)” zostaje z nawiasem (kwadratowy
  schodzi).
- [ ] **Podpowiedź szybkiego filtra** zostaje jeszcze przez 5 s po przejściu do okna Filtr i mówi
  o Tab, choć filtr już się skończył.
- [ ] **Soczewka** — znaki stanu w bibliotece na NAS-ie nadal ok. 11 s (c316: co zostało w soczewce).

## Z przeglądu klas (makieta „Przegląd klas interfejsu”, 24.10)

- [ ] **`twa::ui::Contents` dwa razy** (infosheet.hpp: struct, contents.hpp: klasa) — zderzą się
  w pierwszej jednostce, która włączy oba nagłówki.
- [ ] **talcite `Editor::paint` nadpisuje `marks()`** zaznaczeniem i blokiem — nikt z zewnątrz nie
  położy na edytorze własnych znaczników.
- [ ] **`Window::paint`** (talcite) prawdopodobnie powtarza `Node::paint`.
- [ ] **Próba F5 z oknem sporu** raz nie doczekała okna przy obciążonej maszynie (c323, równolegle
  kompilacja MinGW); sama przechodzi 4/4 — czas oczekiwania `awaited`.

## Drobne

- [ ] MSVC C4033: korutyna `failing` w talcite `test/promise.cpp` kończy się bez `co_return` (zawsze
  rzuca; ostrzeżenie zostaje).
