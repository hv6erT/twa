# TODO

Lista rzeczy do zrobienia w twa i talcite, zanim wypadną z głowy. Co zrobione, schodzi z listy
(ślad zostaje w historii zmian i w CLAUDE.md).

## Windows (MSVC) — do potwierdzenia następnym `verify.py`

Przebieg 7.11 22:21 (kod po c506): twa 1892/1893, talcite 2381/2384, adaptery 121/121. Od 1.11
16:46 każdy przebieg jest 32-bitowy (HostX86/x86): verify.py bierze kompilator z konsoli, gdy `cl`
jest na ścieżce, a domyślny Developer Command Prompt jest x86. Wydania są 64-bitowe. Następny
przebieg najlepiej ze zwykłej konsoli albo z „x64 Native Tools Command Prompt” — porównanie z x86
rozstrzygnie dwie pozycje niżej.

- [ ] **ASan pod MSVC: brak pamięci** — 22:21 znowu (24 MB w `sharing::ladder`, giving.cpp:61,
  po próbach pobierania). To przestrzeń adresowa procesu 32-bitowego z ASan; przebieg x64 z 30.10
  przeszedł cały (1729/1729). Do potwierdzenia przebiegiem x64.
- [ ] **Kitty w talcite** (placing.cpp, od przebiegu 6.11; 1.11 jeszcze zielone, też x86): pikseli
  zastąpionego obrazu trzyma ktoś poza `Term` („2 holding, not only in Term, the root's sheet keeps
  8, a whole frame keeps them, the loop's posts keep them”): ani `Term`, ani arkusz korzenia, ani
  posty pętli. Na Linuksie także 32-bitowo (GCC -m32) przechodzi. Od c507 próba podaje też, ilu
  trzymało piksele po pierwszej klatce i po podmianie (na Linuksie 3 i 2). Podejrzane zmiany:
  4c99e08 i 4e3ab9a (arkusz korzenia z klatki na klatkę).
- [ ] **Zawieszenie na końcu przebiegu prób** (mniej więcej co drugi przebieg, x64 i x86): proces
  nie kończy się po ostatniej próbie. Stosów nie było nigdy, bo od 1.11 przebiegi są 32-bitowe, a
  strażnik pisał je tylko na x64 (więc wniosek z c399 o `SymInitialize` był chybiony). Od c507
  pisze je i na x86: łańcuch ramek, słowa ze stosu wyglądające na powroty, potem przez dbghelp
  (`StackWalk64`) z nazwami. Odczytać z `release-twa.log`.
- [ ] **macOS: `Desktop::applications_for`** (c391) nieskompilowane — pierwsza budowa na macOS.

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
- [ ] Cofanie z panelu (c499, c500): F5, F6 i zmiany z Info poza biblioteką, potem Ctrl+Z i Ctrl+Y
  (także z menu Lewy/Prawy → Biblioteka); kopia zmieniona po skopiowaniu zostaje, przeniesienie
  wraca, także z NAS-u na dysk; wpisy w %LOCALAPPDATA%\twa\.twa\history.
- [ ] Stałe klawisze (c501): Opcje → Skróty, „Up” albo „Tab” w polu panelu → „!” i zdanie w dolnym
  wierszu, OK czeka; nagranie ↑ kończy się od razu, Ustaw i Zastąp przygaszone; „Ctrl+X Up”
  przechodzi; w Podglądzie PgDn odmówione, Tab nie; w Drzewie Enter odmówiony. Edytor (c502): litera,
  Ctrl+Home i Del odmówione; Pomoc na Tab otwiera się bez zmiany w tekście; klawisze wbudowane
  (F2, Ctrl+U, Alt+R, Ctrl+Ins, Shift+Del, Shift+Ins) działają jak dotąd, także w karcie.
- [ ] Dwa pliki jednego odcinka (c505): Uporządkuj w bibliotece z serialem, w którego sezonie leży
  „… S01E03 - Tytuł.mkv” i drugi plik S01E03 — wiersz „dwa pliki odcinka: S01E03”, Enter → okno
  porównania (TEN PLIK / DRUGI), Do kosza, Zastąp (NFO zostaje przy nazwie), w Pleksie Zachowaj
  oba; Ctrl+Z po wykonaniu przywraca. Okno dwóch plików filmu w jednym folderze mówi „Ten plik…”.

## Do zbadania

- [ ] **Odmowa przeniesienia z Downloads na NAS** (wpis 142, 30.10: First Blood, Sicario, The
  Outrun; pliki nie były otwarte): od c386 okno wyniku i historia podają słowa systemu — przy
  następnej odmowie odczytać je stamtąd.

- [ ] **Soczewka** — znaki stanu w bibliotece na NAS-ie nadal ok. 11 s (c316: co zostało w soczewce).
- [ ] **Próba talcite „Scout: someone else's response is not accepted”** (scouting.cpp) padła raz
  w pełnym przebiegu 7.11 („Timed out.” po 6 s) i raz na 80 przebiegów pliku pod obciążeniem; 0 na 60
  bez obciążenia. Powtórzenia idą z tym samym numerem transakcji, więc to nie zgubiona odpowiedź na
  wcześniejsze pytanie; do ustalenia, czy czeka serwer próby, czy zwiadowca. W nocy 7.11 120
  przebiegów samej próby i 60 całego pliku pod obciążeniem bez porażki (z sondą: prośba zawsze od
  zwiadowcy tej próby); na Windows 22:21 przeszła.

## Wydajność (z planu nocnego 2.11)

- [ ] **Soczewka: `homed` przy innej pisowni lat** (c407, poprawione c409): `homed` (serials.cpp)
  pyta o pisownie lat i czyta cały korzeń przy każdym wywołaniu (kilka na serial), gdy folder
  serialu nie stoi pod nazwą z układu. Pomiar z c407 (2,3 s) był złudzeniem modelu: jego
  tvshow.nfo miały rok w tytule. Z poprawionym modelem soczewka trwa 2,2 s, a szeregowo zostaje
  ok. 0,2 s. Lista korzenia przez `Listings`, gdy pokaże się na prawdziwym NAS-ie.
- [ ] **libstdc++: trzy pytania o plik** tam, gdzie MSVC i libc++ pytają raz (`directory_entry`
  pamięta tylko typ) — dotyczy budowy GCC z dystrybucji; wydania idą przez libc++.

## Z polowania (c362)

- [ ] Bez decyzji, następna runda: okno planu — pamięć wierszy (reviewrows, 10×/s), `chosen()` bez
  kopii pozycji, `homed` — pamięć korzenia, NFO luźnych filmów, `forget-fetch` po zamknięciu
  pliku, fetcher przez reach.cpp, `within` (mailroom, postroom), `wiped`/`now`/`reason_of`,
  nagłówki panelu na klatkę, `remembered_` nieuporządkowane; talcite: posty `Settle`, `Pool::hired`
  pod blokadą, trzy kopie agendy (Real, ManualClock, Timers — publiczny clock.hpp), zawijanie
  etykiet w `Scroll`, trafianie myszą w `List`, `list_at`/`list_whole_at`, `measured`/`tree_at`.

## Po wydaniu 0.1.0 (decyzja 7.11)

Kolejność po wydaniu alfy (Hubert, 7.11): najpierw talcite.next, potem powrót do twa.

- [ ] **Dwa ostrzeżenia Zig (clang) w budowie wydania** (7.11): twa `inquiry.hpp:40` — domyślne
  `operator==` dla `Answer` jest niejawnie usunięte, bo `Recognition` nie ma `==` (nikt go nie
  woła; albo usunąć deklarację, albo dać `Recognition` porównanie); talcite `collate.cpp:1371` —
  `char16_t` do `char32_t` bez rzutowania (`marked(mark)`; dla znaków BMP bez zmiany znaczenia).

- [ ] **talcite `Editor::paint` nadpisuje `marks()`** zaznaczeniem i blokiem — nikt z zewnątrz nie
  położy na edytorze własnych znaczników. Zmiana publicznego nagłówka, z makietą API.
