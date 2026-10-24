# TODO

Lista rzeczy do zrobienia w twa i talcite, zanim wypadną z głowy. Co zrobione, schodzi z listy
(ślad zostaje w historii zmian i w CLAUDE.md).

## Windows (MSVC) — z drugiego przebiegu `scripts/verify.py`, 24.10

- [ ] **X25519 niedostępny.** „Cannot take the X25519 key.” — padają znajomi (befriending), skrzynki
  (boxing, corresponding), pobieranie (fetching) i udostępnianie (sharing). Najpewniej w tej
  kompilacji nie ma działającego szwu szyfrowania; te funkcje mogą nie działać w programie na Windows.
- [ ] **Próby twa wiszą albo padają** po „Sharing: the receiver gets the forest and files byte for
  byte…” — log urwany w pół wiersza, bez `summary.txt`.
- [ ] **F7 z nazwą kończącą się spacjami** („trzeci  ”) — browsing.cpp:2654; Windows obcina końcowe
  spacje.
- [ ] **Blokady wpisów zostają** — `.twa/locks/00000001` po odzyskaniu porzuconego wpisu
  (chronicling.cpp:1079, 1127).
- [ ] **F1 w oknie sporu** nie otwiera pomocy na rozdziale sporu (browsing.cpp:4326).
- [ ] **Zatwierdzenie po wykonaniu** — odcisk „solaris (1972)” nie stoi na nowym miejscu
  (approving.cpp:713).
- [ ] **Próby talcite i ASan pod MSVC** — jeszcze nie przebiegły.
- [ ] **verify.py:** `CMAKE_TRY_COMPILE_CONFIGURATION` daje ostrzeżenie „not used” przy folderze już
  skonfigurowanym (nieszkodliwe).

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

- [ ] **Decyzje Huberta:** linia „Z karty” (A/B; wariant A gotowy w
  `Claude/przeglady/filter-grid`), położenie bez `placement` (pionowe floaty, `Windows`/`Menubar`
  kładą swoje dzieci), nazwy, pusty tekst a wysokość, kolejność dalej.
- [ ] **`twa::ui::Contents` dwa razy** (infosheet.hpp: struct, contents.hpp: klasa) — zderzą się
  w pierwszej jednostce, która włączy oba nagłówki.
- [ ] **talcite `Editor::paint` nadpisuje `marks()`** zaznaczeniem i blokiem — nikt z zewnątrz nie
  położy na edytorze własnych znaczników.
- [ ] **Pusty `Span` nie zajmuje wiersza** — wiersze stanu rezerwują go spacją (`<Hint> </Hint>`
  w szkicach).
- [ ] **Lista rekordów** — pięć list rekordów demona ma ten sam kształt (`Box{Table}`, dwa `Hint`,
  przyciski według wiersza); jeden klocek. Nazwa `Roster` z przeglądu jest zajęta (okno listy
  ekranów i udziałów) — np. `Records`.
- [ ] **`Window::paint`** (talcite) prawdopodobnie powtarza `Node::paint`.
- [ ] **Próba F5 z oknem sporu** raz nie doczekała okna przy obciążonej maszynie (c323, równolegle
  kompilacja MinGW); sama przechodzi 4/4 — czas oczekiwania `awaited`.

## Drobne

- [ ] MSVC C4033: korutyna `failing` w talcite `test/promise.cpp` kończy się bez `co_return` (zawsze
  rzuca; ostrzeżenie zostaje).
