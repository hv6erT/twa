# TODO

Lista rzeczy do zrobienia w twa i talcite, zanim wypadną z głowy. Co zrobione, schodzi z listy
(ślad zostaje w historii zmian i w CLAUDE.md).

## Windows (MSVC) — przebiegi 30.10 i poprawki c381, c382, do potwierdzenia następnym `verify.py`

- [ ] **Child: stop also asks what the program started to end** — przebieg 30.10 11:28: rodzic kończy
  się 0xC000013A po 2–10 ms, wnuk śpi dalej: Ctrl-Break doszedł, ale nie do wnuka. c383: rodzic
  podaje numer wnuka dopiero, gdy wnuk ruszył (zapisał plik, `noted`) — proces, który jeszcze ładuje
  biblioteki, nie bierze zdarzeń konsoli. Jeśli dalej pada, przyczyna jest inna.
- [ ] **ASan pod MSVC: brak pamięci** (30.10 11:28) — twa-test i talcite-test padły z „AddressSanitizer:
  out of memory … 0x30 bytes” w różnych próbach (foreseeing, promise), choć ten sam kod przeszedł
  w 10:49. Wygląda na pamięć całej maszyny w tej chwili; do potwierdzenia następnym przebiegiem.
- [ ] **„Screen: F5 copies to the other panel's folder…”** (browsing.cpp:3539) — okno sporu nie
  przyszło w czasie (release 30.10 11:28); ta sama próba co z c323 pod obciążeniem.
- [ ] **„Proposal: the inactive panel's sentence waits for Tab”** (lensing.cpp:819) — po Tab zdanie nie
  przychodzi na Windows; przyczyna niejasna (w przebiegach 30.10 przeszła).
- [ ] **Zawieszenie na końcu przebiegu prób** (mniej więcej co drugi przebieg spod `verify.py`, VS
  i wyjście do pliku): proces nie kończy się po ostatniej próbie. Od c398–c399 strażnik w
  proving.cpp wypisuje po 20 s surowe stosy wątków i kończy TerminateProcess — odczytać je
  z `release-twa.log` następnego przebiegu (podejrzenie: blokada loadera przy odłączaniu DLL).
- [ ] **Niestabilne próby**: „Friends: addresses and beacon…” (befriending.cpp:376, beacon UDP; znowu raz w pełnym przebiegu 2.11, potem 5× w porządku); „Apart: in the panels the plan window comes again with the films”
  (parting.cpp:340, drugie okno planu nie przyszło w czasie) i „Screen: writing settings with
  a damaged file ends with a message” (paneling.cpp:2451).
- [ ] **macOS: `Desktop::applications_for`** (c391) nieskompilowane — pierwsza budowa na macOS.
- [ ] c382 do potwierdzenia: ASan pod MSVC bez zawieszenia w „Child: without inheritance…” (wnuk
  dostaje PATH z biblioteką ASan, a brak biblioteki to kod zamiast okna systemu), czas „Future:
  four thousand planned moves…” pod sanitizerem do 20 s, Schannel protocol_version jako
  0x80090302 na Windows 11.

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
- [ ] Info: po Tab ↑ ↓ i Enter oraz kliknięciem — zmiana nazwy (kursor idzie za plikiem), czasu,
  uprawnień; na Windowsie atrybuty (tylko do odczytu, ukryty); pozycja biblioteki: Rozpoznaj jako…,
  Karta… (c378).

- [ ] Otwieranie (c380): Enter i dwuklik na pliku (domyślny program), .exe okienkowy osobno,
  konsolowy i .bat/.cmd/.ps1 w terminalu twa, plik z internetu pyta (czy ShellExecuteEx sam pyta
  przy .exe okienkowym z internetu — `SEE_MASK_FLAG_NO_UI`), typ bez programu → okno wyboru,
  Wybór systemu…, Otwórz za pomocą… z listy i z pola, Shift+Enter i Ctrl+X Enter; na Linuksie
  domyślny program z mimeapps.list i program terminalowy (vim) w terminalu twa.
- [ ] Wrzucenie filmu do jego katalogu bez wideo (c387): First Blood (1982) po przeniesieniu
  starego pliku z powrotem albo bez niego — wchodzi, NFO uzupełnione, plakat zostaje.
- [ ] Odcinek, który sezon już ma (c388): wrzucenie lepszej wersji odcinka Poirota — okno
  porównania z kodem, Zastąp (stare do kosza, NFO przechodzi), w Pleksie Zachowaj oba.
- [ ] Zawsze otwieraj tym programem (c389): ptaszek w Otwórz za pomocą…, potem Enter na pliku
  tego rodzaju; program odinstalowany → okno z notką.
- [ ] Pomoc (c393): F1 → Otwieranie plików zaraz po Panelach, z klawiszami z ustawień; Szukaj
  „zawsze otwieraj” go znajduje; tekst po polsku i w innym języku czytelny przy 80 kolumnach.
- [ ] Przeglądaj… obok pola Program (c392): drzewo od Program Files, .exe/.bat/.cmd/.ps1 jako
  liście, Enter na folderze wchodzi, na programie wybiera; od wpisanego programu i od nazwy z PATH
  (np. notepad); w „Program dla plików” z Opcji też.
- [ ] Opcje → Programy (c391): Zmień… pokazuje programy systemu dla rozszerzenia (bez pliku),
  Wybierz zmienia wiersz, Usuń i Ctrl+D, Dodaj… (zły tekst i dobry), OK zapisuje, a Enter na
  pliku idzie za nowym programem; Anuluj nic nie zmienia.
- [ ] Info (c390): [Otwórz] [Otwórz za pomocą…] pod nazwą pliku, kliknięciem i ↑ ↓ Enter; skrót
  (.lnk na Windowsie, łącze na Linuksie) też; folder bez nich.
- [ ] Gesty myszy (c384): prawy i Ctrl+klik zaznaczają, ciągnięcie prawym maluje, dwuklik otwiera;
  w Opcje → Skróty „Ins” w Zaznacz → prawy nie zaznacza, a „RightClick” w Otwórz otwiera;
  MiddleClick w innej czynności; stare ustawienia z własnym Zaznacz dostają gesty raz (Windows
  Terminal, konsola Windows, terminal Linuksa); F1 → Panele: Zaznacz w osobnym wierszu.
- [ ] Bezpieczne wyjście (c401): F10 w trakcie kopiowania dużego pliku, przenoszenia i wrzucania
  do biblioteki — pytanie wymienia zadania (bieżące z „teraz x z y”, czekające) i polecenie
  w terminalu; Anuluj i Esc zostawiają wszystko; „Przerwij i wyjdź” → okno „Kończenie…”, bieżący
  plik kopiuje się do końca, następne nie zaczynają się, twa zamyka się samo; wpis historii
  wrzucenia zamknięty, w celu żadnej niedokończonej kopii.
- [ ] Odczyt katalogu (c402): Enter na folderze na NAS-ie — po chwili wiersz stanu „⠼ Odczyt „…”…
  [Przerwij]”, kręciołek się obraca, Esc i kliknięcie Przerwij zostawiają panel; szybkie wejścia
  bez mignięcia; w bibliotece kręcą się znaki pozycji, dopóki soczewka liczy.
- [ ] Pasek przewijania paneli (c403): długi folder — suwak na prawej ramce, przeciąganie i klik
  w tor; krótki — zwykła ramka; kilka skórek (midnight, sand z ┆, ASCII), czynny i drugi panel;
  Opcje → Panel → „Pasek przewijania” wyłącza.
- [ ] Plakat w rogu (c405): film w bibliotece z plakatem — Info (Ctrl+X I) i szybki widok
  (Ctrl+X Q): plakat w lewym górnym rogu, obok tytuł i co to za pozycja, niżej Fabuła (i Obsada
  w szybkim widoku); przewijanie kółkiem także nad plakatem, plakat jedzie z tekstem; wąskie okno
  (40 kolumn) — mały plakat, reszta pod nim; okno w terminalu z sixel/kitty i bez; utwór z okładką.
  Info pozycji (c406): sekcja Plik w kilku wierszach, napisy obok, nośnik na NAS-ie w dwóch.
- [ ] Nagrywanie skrótu (c385): [+] i Ctrl+K na stronie Skróty, klawisz sam po chwili, akord
  Ctrl+X coś, gest w ramce (prawy, Ctrl+klik, dwuklik), Zastąp przy zajętym; które klawisze
  terminal (Windows Terminal, konsola, Linux) w ogóle przepuszcza.

## Do zbadania

- [ ] **Odmowa przeniesienia z Downloads na NAS** (wpis 142, 30.10: First Blood, Sicario, The
  Outrun; pliki nie były otwarte): od c386 okno wyniku i historia podają słowa systemu — przy
  następnej odmowie odczytać je stamtąd.
- [ ] **Odcinek pod inną nazwą przy porządkowaniu serialu w bibliotece** (`tidied`): dalej
  kolizja; przy wrzucaniu od c388 pyta okno porównania.

- [ ] **Klawisze stałe panelu w skrótach**: czy skrót z klawiszem, który bierze tabela albo panel
  wcześniej (Tab, strzałki, Backspace, Esc — wpisany albo nagrany, c385), w ogóle działa, a jeśli
  nie, czy strona Skróty ma o tym mówić. Litera działa tylko przy pustym wierszu poleceń
  (`Commands::typed`).

- [ ] **Cofanie operacji z panelu** (F5, F6, zmiany z Info: nazwa, czas, uprawnienia, atrybuty)
  przez Ctrl+Z, także poza biblioteką — gdzie trzymać historię poza `.twa`. Najpierw makieta (29.10).
- [ ] **Próba „Terminal: the shell follows the panel without a word, and the panel follows the
  shell”** (shelling.cpp, zsh) padła raz na trzy przebiegi pliku (30.10, równolegle z talcite-test):
  w wierszu 20 stało „walked-in” zamiast folderu z `pwd` — wiersze przesunięte o jeden. Sama 8/8.
- [ ] **Próba „Screen: a change made outside twa shows by itself”** padła raz w pełnym przebiegu
  (29.10, `z-nowy.txt` nie pojawił się w czasie), sama i w całym `browsing.cpp` przechodzi.
- [ ] **UBSan w `promise.cpp`** (talcite): 9 uwag „invalid vptr … `_Sp_counted_ptr_inplace`” przy
  przebiegu całego pliku, nie samej próby — prawdziwy błąd czy fałszywy alarm.
- [ ] **Tytuł odcinka w nawiasie okrągłym** — „Chrzciny (1080p)” zostaje z nawiasem (kwadratowy
  schodzi).
- [ ] **Podpowiedź szybkiego filtra** zostaje jeszcze przez 5 s po przejściu do okna Filtr i mówi
  o Tab, choć filtr już się skończył.
- [ ] **Soczewka** — znaki stanu w bibliotece na NAS-ie nadal ok. 11 s (c316: co zostało w soczewce).

## Wydajność (z planu nocnego 2.11)

- [ ] **Soczewka: reszta szeregowa** (c407): `settle` pyta dysk o każdy cel pozycji, a `homed`
  (serials.cpp) dla każdego serialu czyta cały korzeń i pyta o nieistniejące pisownie lat —
  ok. 2,3 s z 4,3 s modelu NAS-a. Lista korzenia raz na plan (`Listings`) zamiast pytań.
- [ ] **libstdc++: trzy pytania o plik** tam, gdzie MSVC i libc++ pytają raz (`directory_entry`
  pamięta tylko typ) — dotyczy budowy GCC z dystrybucji; wydania idą przez libc++.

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

- [ ] **„Bringing in 1/0” w wierszu podpowiedzi**: wrzucanie, zanim policzy pozycje (sprawdzanie
  miejsca, `roomed`), pokazuje licznik z zerem; pytanie przy wyjściu mówi wtedy tylko „w toku”.
- [ ] **Okna wyniku przy wyjściu**: zadanie planu kończące się pod oknem „Kończenie…” otwiera swój
  wynik (`unbidden`) na chwilę przed końcem programu; do decyzji, czy w trakcie wyjścia go pomijać.

- [ ] **Próby soczewki bez skórki** (lensing.cpp i inne, które porównują `sign(...)`): panel bez
  skórki `mono` rysuje każdy znak jako „?”, więc „znak certain” i „znak clashing” są w próbie tym
  samym; ubrać je w `mono`, jak „an item not judged yet turns” (c402).

- [ ] MSVC C4033: korutyna `failing` w talcite `test/promise.cpp` kończy się bez `co_return` (zawsze
  rzuca; ostrzeżenie zostaje).
