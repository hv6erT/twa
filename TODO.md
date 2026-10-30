# TODO

Lista rzeczy do zrobienia w twa i talcite, zanim wypadną z głowy. Co zrobione, schodzi z listy
(ślad zostaje w historii zmian i w CLAUDE.md).

## Windows (MSVC) — przebieg 26.10 (release) i poprawki c366, do potwierdzenia następnym `verify.py`

- [ ] **Zawieszenie prób twa** — przebieg 26.10: log kończy się na ostatniej próbie (wording.cpp
  „a counted text…”), bez „Passed”, i bez „HUNG”, więc wszystkie próby przeszły, a zawisł koniec
  programu (sprzątanie: pule i pętle czekają na robotnika, który nie kończy). c366: „Passed” idzie
  od razu na wyjście, a strażnik jest statyczny i pilnuje też końca („HUNG  the end of the run”).
  Podejrzany: robotnicy czytający z pseudokonsoli (ConPTY dawał programom nasze przekierowane
  wyjście, poprawione w c366) — jeśli koniec przestanie wisieć, to było to.
- [ ] **Child: stop also asks what the program started to end** — wnuk żyje po Ctrl-Break dla grupy.
  Tu nie do odtworzenia; do sprawdzenia: ta jedna próba uruchomiona wprost z cmd
  (`talcite-test --only "Child: stop also asks what the program started to end"`), żeby oddzielić
  konsolę verify.py od samego `GenerateConsoleCtrlEvent`.
- [ ] **„Proposal: the inactive panel's sentence waits for Tab”** (lensing.cpp:819) — po Tab zdanie nie
  przychodzi na Windows; przyczyna niejasna.
- [ ] **Schannel: protocol_version** — Windows daje inny status niż 0x80090326; c366: próba wypisze
  cały komunikat, wtedy rozstrzygnąć, czy `refusal` (schannel/tls.cpp) ma go liczyć do szyfrów.
- [ ] **ASan pod MSVC** — jeszcze nie przebiegł.
- [x] c366 (do potwierdzenia): ConPTY bez naszych przekierowanych uchwytów (`STARTF_USESTDHANDLES`
  z `INVALID_HANDLE_VALUE`; Pty ×5, Terminal ×6), wyjście prób binarne w każdym przebiegu
  (strażnik ×2), Term OSC 8 z atrapą VT, Login z cmd.exe z katalogu systemowego, F8 w bibliotece
  (plik w trakcie usuwania), rozszerzenie wpisanej nazwy z tekstu (Clash, dwukropek), kopia
  stojąca mierzona licznikiem paska (CopyFileExW od razu ustawia pełny rozmiar), zatwierdzenie
  „solaris (1972)” (otwarty `ifstream` blokował zapis odcisków). X25519 w CNG przeszło.

## Do sprawdzenia na żywo (Hubert)

- [ ] Czas otwarcia biblioteki na NAS-ie: pierwsza wizyta i następna (c316).
- [ ] Porządkowanie: Evans S01E04 dostaje nazwę z samym kodem, NFO bez „720p]” (c317).
- [ ] Szybki filtr: Ctrl+F, Enter, potem znowu Ctrl+F, skasowanie i Enter zdejmują filtr (c317).
- [ ] Przycisk „Filtr…” i Tab z szybkiego filtra, nowy wygląd okna Filtr (c321).
- [ ] Znak schodzi przy wejściu do kolejki (c367); okno wyniku wrzucania: dwa wrzucenia jedno za
  drugim → jedno okno, Zdecyduj o reszcie, Cofnij zaznaczone, Enter na pozycji (c368).
- [ ] Cofnięcie F6 wraca na miejsce, także na pendrive i NAS (inny wolumin); z odłączonym
  pendrivem — kosz biblioteki i komunikat w oknie wyniku i w oknie planu po Ctrl+Z (c369).
- [ ] Wrzucenie „Diabeł ubiera się u Prady 2 (2026) - Bajeczki24…-copy.mp4” daje czystą nazwę;
  Uporządkuj w bibliotece z takim plikiem zmienia jego nazwę, a „ - 1080p” zostawia (c370).
- [ ] Przeglądaj… w F5, F6 i Przejdź do: myszą i Tab+Enter, wybór folderu, nowa nazwa po F6
  zostaje, F7 w drzewie wyboru staje na nowym katalogu, podpowiedź o planie biblioteki (c372).
- [ ] Info po jednej stronie, biblioteka na NAS-ie po drugiej: wejście do korzenia i od razu w głąb —
  katalogi wczytują się bez czekania na podsumowanie biblioteki (c376).
- [ ] verify na Windowsie: czy znikło zawieszenie na końcu przebiegu prób twa (HUNG „the end of the
  run” 29.10; podejrzane przerwane próby cofania F6, poprawione w c377). Jeśli nie — samo
  `twa-test --file dropping.cpp`.
- [ ] Info: po Tab ↑ ↓ i Enter oraz kliknięciem — zmiana nazwy (kursor idzie za plikiem), czasu,
  uprawnień; na Windowsie atrybuty (tylko do odczytu, ukryty); pozycja biblioteki: Rozpoznaj jako…,
  Karta… (c378).

- [ ] Otwieranie (c380): Enter i dwuklik na pliku (domyślny program), .exe okienkowy osobno,
  konsolowy i .bat/.cmd/.ps1 w terminalu twa, plik z internetu pyta (czy ShellExecuteEx sam pyta
  przy .exe okienkowym z internetu — `SEE_MASK_FLAG_NO_UI`), typ bez programu → okno wyboru,
  Wybór systemu…, Otwórz za pomocą… z listy i z pola, Shift+Enter i Ctrl+X Enter; na Linuksie
  domyślny program z mimeapps.list i program terminalowy (vim) w terminalu twa.

## Do zbadania

- [ ] **Cofanie operacji z panelu** (F5, F6, zmiany z Info: nazwa, czas, uprawnienia, atrybuty)
  przez Ctrl+Z, także poza biblioteką — gdzie trzymać historię poza `.twa`. Najpierw makieta (29.10).
- [ ] **Próba „Screen: a change made outside twa shows by itself”** padła raz w pełnym przebiegu
  (29.10, `z-nowy.txt` nie pojawił się w czasie), sama i w całym `browsing.cpp` przechodzi.
- [ ] **UBSan w `promise.cpp`** (talcite): 9 uwag „invalid vptr … `_Sp_counted_ptr_inplace`” przy
  przebiegu całego pliku, nie samej próby — prawdziwy błąd czy fałszywy alarm.
- [ ] **Tytuł odcinka w nawiasie okrągłym** — „Chrzciny (1080p)” zostaje z nawiasem (kwadratowy
  schodzi).
- [ ] **Podpowiedź szybkiego filtra** zostaje jeszcze przez 5 s po przejściu do okna Filtr i mówi
  o Tab, choć filtr już się skończył.
- [ ] **Soczewka** — znaki stanu w bibliotece na NAS-ie nadal ok. 11 s (c316: co zostało w soczewce).

## Z przeglądu klas (makieta „Przegląd klas interfejsu”, 24.10)

- [ ] **talcite `Editor::paint` nadpisuje `marks()`** zaznaczeniem i blokiem — nikt z zewnątrz nie
  położy na edytorze własnych znaczników.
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

- [ ] **Próba Anuluj w połowie kopii wrzucenia** (okno wyniku, c368): pozycja przerwana w trakcie
  kopiowania ma być „niewykonana”, nie „pominięta: odmowa” (`Carriage::dropping`, gałąź
  `halted`). Mutant tej gałęzi przeżywa: brak sposobu, by stale zatrzymać kopię wrzucenia
  w połowie (kolejka ustępuje tylko planowi, a plan blokuje drugie wrzucenie).

- [ ] MSVC C4033: korutyna `failing` w talcite `test/promise.cpp` kończy się bez `co_return` (zawsze
  rzuca; ostrzeżenie zostaje).
