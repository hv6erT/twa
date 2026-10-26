# TODO

Lista rzeczy do zrobienia w twa i talcite, zanim wypadną z głowy. Co zrobione, schodzi z listy
(ślad zostaje w historii zmian i w CLAUDE.md).

## Windows (MSVC) — przebieg 25.10 i poprawki c356, do potwierdzenia następnym `scripts/verify.py`

- [ ] **Zawieszenie prób twa** — nadal nie znalezione: przebieg 25.10 urwał się w logu po „Clash: a
  bitrate counts”, ale runner twa (inaczej niż talcite od c347) nie opróżniał wyjścia, więc
  zawieszona próba leży gdzieś w ostatnich ~40 (koniec weighing.cpp, wording.cpp). Od c356 obie
  biblioteki prób mają strażnika: próba dłuższa niż 300 s kończy program z „HUNG <nazwa>”, a
  verify.py wpisuje ją do summary.txt i idzie dalej — następny przebieg ją nazwie.
- [ ] **X25519 w CNG** — nadal nierozstrzygnięte: przez zawieszenie twa `talcite-adapters-test` nie
  ruszył. Jeśli wektory RFC padną, kolejność bajtów jest odwrotna (`cng/cipher.cpp`).
- [ ] **Zatwierdzenie „solaris (1972)” po wrzuceniu** (approving.cpp:722) — nadal pada na Windows
  (część „po porządkowaniu” przechodzi); przyczyna niejasna, tu nie do odtworzenia.
- [ ] **„Proposal: the sentence follows the active panel across Tab”** (lensing.cpp) — zdanie nie
  przyszło na Windows; c356 dodał sprawdzenie, który panel jest czynny, żeby rozdzielić dwie możliwe
  przyczyny.
- [ ] **Próby talcite i ASan pod MSVC** — jeszcze nie przebiegły.
- [x] c356: czas pliku ze skrzynki (znak pochodzenia ustawiał czas na „teraz” — teraz idzie przed
  czasem źródła), szkic Founding (separator), pukania w befriending (własny demon), skan w próbach
  ekranu (wyłączony, gdzie próba nie jest o skanie).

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

## Z okna „Udostępnianie" (c359)

- [ ] **`Shareroom::linking_` bez próby rozstrzygającej** — dwa `linked()` naraz bez połączenia
  dawały dwa połączenia; dziś pokrywa to tylko statystycznie próba przyjęcia z przyjaźnią
  (friending.cpp). Potrzebny szew w łączeniu, który pozwoli próbie przytrzymać pierwsze.
- [ ] **Pobłażliwość `gathered()` dla „friends"** — demon zawsze ma znajomych, więc gałąź pustej
  części nie ma próby (dla „fetches" ma: demon bez pobierania).

## Z pierwszeństwa człowieka (c360)

- [ ] **Pauza w `CopyFileExW`** (talcite copy.cpp, wywołanie zwrotne) sprawdzona tylko kompilacją
  MinGW; próba pausing.cpp „a copy of a large file rests between its pieces” na Windows (verify.py)
  powie, czy system nie zrywa kopii długo stojącej w wywołaniu zwrotnym.
- [ ] **`~Queue` → `unpaced`** bez próby: zniknięcie ekranu w trakcie wrzucenia ma anulować pracę
  (cykl zadanie ↔ wspólny węzeł w Carriage/Return/Delivery).
- [ ] **Próba „Screen: a change made outside twa shows by itself”** raz nie doczekała zmiany przy
  pełnym przebiegu pod obciążeniem (sama 3/3).

## Z polowania (c362)

- [ ] Bez decyzji, następna runda: okno planu — pamięć wierszy (reviewrows, 10×/s), `chosen()` bez
  kopii pozycji, `homed` — pamięć korzenia, NFO luźnych filmów, `forget-fetch` po zamknięciu
  pliku, fetcher przez reach.cpp, `within` (mailroom, postroom), `wiped`/`now`/`reason_of`,
  nagłówki panelu na klatkę, `remembered_` nieuporządkowane; talcite: posty `Settle`, `Pool::hired`
  pod blokadą, trzy kopie agendy (Real, ManualClock, Timers — publiczny clock.hpp), zawijanie
  etykiet w `Scroll`, trafianie myszą w `List`, `list_at`/`list_whole_at`, `measured`/`tree_at`.

## Drobne

- [ ] **Przedłużenie liczone od chwili listy, nie od teraz** (invitationspage.cpp: `ExtendDialog`
  dostaje `seen.now`): okno udostępniania otwarte dłużej przedłuża o tyle mniej, a próba
  offering.cpp „the invitation list pauses, resumes and revokes” raz padła pod obciążeniem (dolna
  granica `asked_at + 24h` liczona po otwarciu okna). Do decyzji: zegar przy otwarciu okna i
  granica w próbie sprzed otwarcia.

- [ ] MSVC C4033: korutyna `failing` w talcite `test/promise.cpp` kończy się bez `co_return` (zawsze
  rzuca; ostrzeżenie zostaje).
