# twa: krótki przewodnik

[English](GUIDE.md) · [README](../README.pl.md)

Podane klawisze to te, z którymi twa startuje; każdy zmienisz w Opcje → Klawisze (F8). Każde
polecenie jest też na palecie (Ctrl+P), gdzie znajdziesz je po kilku literach, a większość w menu
(F10).

## Panele i karty

Ekran dzieli się na panele, a każdy panel trzyma karty: folder, podgląd, właściwości pozycji,
konsolę, kartę pozycji biblioteki, kolejkę zadań, dziennik. Tab i Shift+Tab przechodzą do następnego
i poprzedniego panelu, Alt+1 … Alt+9 do panelu o tym numerze, Ctrl+PgDn i Ctrl+PgUp do następnej i
poprzedniej karty. Alt+T otwiera nową kartę, Alt+W ją zamyka. F9 wybiera układ (jeden panel, dwie
kolumny, siatka czterech i inne). Granicę między panelami przeciągasz myszą, a karta upuszczona na
panel przechodzi do niego. Nowy panel dostanie, gdy przeciągniesz ją na pole „⊞ Układ” nad panelami
i wybierzesz komórkę układu, albo poleceniem „Karta do nowego panelu…”, któremu możesz nadać
klawisze. Panel, z którego odejdzie ostatnia karta, znika, a miejsce wraca do sąsiada; ostatni panel
zostaje. Kartę zamkniesz też, upuszczając ją na dolną belkę, która w trakcie przeciągania karty mówi
„Zamknij kartę”.

Kliknięcie pozycji zaznacza tylko ją, Ctrl+klik dokłada albo zdejmuje pozycję, Shift+klik zaznacza
zakres, a klik pod ostatnim wierszem zdejmuje zaznaczenie. Przed nazwą stoi znak rodzaju pliku
(folder, film, muzyka, obraz, archiwum, tekst), a stopka mówi, ile zaznaczono z ilu, ile to waży i
ile miejsca zostało na woluminie. Pasek przewijania stoi na prawej ramce panelu: kliknięcie nad
suwakiem albo pod nim przewija o stronę, suwak można ciągnąć, kółko też działa. Klawisz + zaznacza
wszystko, co widać, - zdejmuje zaznaczenie z widocznych, a * je odwraca (także w menu prawego
przycisku). Z filtrem (Ctrl+F, maska `*.mkv; *.mp4`, Enter) zaznacza się w ten sposób tylko to, co
filtr przepuszcza, a po zdjęciu filtra (Esc) zaznaczenie zostaje.

Podgląd (Alt+V) i właściwości (Alt+I) podążają za kursorem tej karty folderu, która ostatnio była
aktywna (w dowolnej zakładce i panelu); na „..” pokazują sam folder. W bibliotece muzyki właściwości
są kartą albumu (♫ na zakładce) i zmieniają się w nią tam, i z powrotem, w tym samym miejscu.
„Odłącz” je od niej uwalnia. Alt+O otwiera pozycję w innym panelu albo w nowym. Folder, który twa
przenosi albo przemianowuje (jak właściwości, F2 czy przeniesienie, albo cofa Ctrl+Z), zabiera ze
sobą karty folderu stojące w nim, z ich kursorem i historią.

Właściwości (Alt+I; w bibliotece muzyki karta albumu) mówią, co zawiera pozycja albo kilka
zaznaczonych naraz: plik z datami, prawami albo atrybutami; kontener filmu, każdy obraz, dźwięk i
napisy z nazwami, językami i flagami, rozdziały, załączniki; tagi dźwięku; pola zdjęcia; PDF; opis,
identyfikatory, pliki, plakat i sezony pozycji. Kilka pozycji pokazuje, co mają wspólne, a co różne,
z liczbą przy każdej wartości. Enter albo F2 zmienia wartość pod kursorem: ✎ tekst, ⇄ tak/nie (od
razu), ▾ wybór z listy zawężanej literami, # liczbę, ◷ datę (↑↓ zmienia część pod kursorem). Zmiana
czeka (●, obok to, co było), a karta trzyma swoją pozycję; Ctrl+Z cofa ostatnią, Esc porzuca
wszystkie, Ctrl+S (albo przycisk „Zapisz” w pasku, obecny, póki czekają) zapisuje je jednym wpisem
dziennika, który Ctrl+Z cofa w całości. Wartość własna każdej pozycji (tytuł, numer utworu) otwiera
tabelę wartości, która umie numerować utwory od 1. ⊘ mówi, czemu wartości nie da się teraz zmienić.
Ctrl+F filtruje wiersze: słowa (wszystkie, w wierszu albo w jego sekcji), tekst w cudzysłowie,
-słowo wyklucza, nazwa=wartość. Przełączniki przy filtrze pokazują tylko to, co można zmienić
(Alt+E), tylko zmienione, wiersze z wartością; ⊕ (Alt+G) przypina filtr, żeby został od pliku do
pliku. Tab przechodzi między sekcjami, spacja zaznacza wiersze, a Ctrl+C je kopiuje (albo widoczne),
Alt+P przenosi zaznaczone na pozycje zaznaczone w panelu.

Właściwości filmu mówią też, skąd najpewniej pochodzi, w skali wydań: Remux, BluRay, WEB-DL,
WEBRip, HDTV albo DVD, jako żeton „≈ WEB-DL” w głowie i wiersz Pochodzenie pod przepływnością, z
dopiskiem „prawdopodobnie”. Ocena opiera się tylko na strumieniach (kodeki, dźwięk, napisy, Dolby
Vision, ustawienia kodera, przepływność), nigdy na nazwie; gdy mówią za mało albo sobie przeczą,
twa nie zgaduje.

Alt+Y (albo „✓ Sprawdź” pod spisem sekcji) czyta pliki karty w całości, raz, i mówi: ich CRC-32,
MD5, SHA-1, SHA-256 i SHA-512 (Sumy, w sekcji Plik jednego pliku); we FLAC MD5 dźwięku wobec
zapisanego w pliku i każdą ramkę według jej CRC, w MP3 i Ogg sumy CRC ramek, stron i tagu LAME, z
miejscem pierwszego uszkodzenia; a we FLAC jego głośność (EBU R128). Na „Porównaj z…” Ctrl+V wkleja
sumę ze strony, a ✓ wskazuje tę, która się zgadza; pliki sum obok pliku (.md5, .sha1, .sha256,
.sha512, .sfv, .ffp) znajdują się same, a Alt+Y sprawdza z nimi plik. Głośność pokazuje ReplayGain z
tagów i głośność zmierzoną; Enter na „Zmierzona” wpisuje jej ReplayGain do tagów, a dla albumu,
którego wszystkie utwory są zaznaczone, do wszystkich. W Tagach „Inne pola” rozwija Enter, a
zmieniają się według kluczy, także nieznanych twa. To, co przeczytano, zostaje w checks.json, dopóki
plik się nie zmieni.

Dźwięk otagowany wydaniem z MusicBrainz (tak taguje Picard) ma sekcję MusicBrainz: nagranie,
wydanie, grupę wydań i wykonawcę albumu, a Enter otwiera stronę każdego z nich. MusicBrainz pytamy
raz o całe wydanie, a odpowiedź zostaje na 30 dni w musicbrainz.json; Ctrl+R czyta kartę ponownie i
pyta od nowa. Przy każdym tagu, który MusicBrainz podaje inaczej (tytuł, wykonawca, album, wykonawca
albumu, utwór i płyta, data, wydawca, numer katalogowy, ISRC), stoi to, co mówi MusicBrainz, a głowa
karty liczy takie tagi. Ctrl+B bierze tę wartość jako zmianę czekającą, przy kilku zaznaczonych
każdemu jego. MusicBrainz wyłączonego w Opcjach nie pytamy.

Ctrl+E (albo „⧉ MediaInfo” pod spisem sekcji) pyta, co zrobić z raportem pozycji w postaci
MediaInfo: General, Video, Audio, Text, Image i Menu, każde pole pod nazwą MediaInfo, wyrównaną do
41 znaków, z wartością zapisaną tak jak w MediaInfo, więc tekst da się wkleić tam, gdzie ktoś prosi
o „mediainfo”; są w nim tylko pola, które twa czyta. Tekst albo JSON w kształcie `mediainfo
--Output=JSON` trafia do schowka albo do pliku obok (jego nazwa z .txt albo .json na końcu, przy
kilku mediainfo.txt); gdy plik już jest, pasek najpierw o to pyta, a ponowny zapis go zastępuje.
Pod spisem sekcji stoją tylko działania, które mają teraz sens, każde ze swoim klawiszem: ✓ Sprawdź
(Alt+Y), ⧉ MediaInfo (Ctrl+E), ♫ MusicBrainz (Ctrl+B) na wierszu, w którym mówi inaczej, ⇄ Oba
naraz (Ctrl+D) przy dwóch plikach. Co jeszcze się liczy (odczyt pliku, sprawdzanie, pytanie
MusicBrainz, zapis wierszy, porównanie bajtów dwóch plików), ma kręcący się znak tam, gdzie pojawi
się wynik, i obok swojej sekcji.

Dwa zaznaczone pliki karta porównuje: A i B stoją obok siebie w kolumnach z nazwami plików, a na
starcie widać tylko wiersze, które się różnią („≠ różne”). Przy dwóch filmach na górze stoją zasady
przybywania (rozdzielczość, HDR, głębia, kodek, przepływność, dźwięk i napisy PL, liczba ścieżek,
czas), ▲ przy lepszej stronie i to, co z nich wynika: który zostaje, remis, inna wersja albo te same
bajty (sprawdzane w tle przy równych rozmiarach). Muzyka i zdjęcia porównują się bez zasad. ←/→
wybiera stronę, Enter pokazuje kartę jej pliku (Esc wraca), a Del pyta i wyrzuca jej plik do kosza.
Ctrl+D przełącza na oba naraz, żeby zmienić je razem, i z powrotem.

## Foldery

| Klawisze | Co |
|---|---|
| Enter, Backspace | do folderu albo otwarcie pliku, folder wyżej |
| Alt+Left, Alt+Right | wstecz i naprzód |
| Ctrl+L | przejście do ścieżki |
| litery | kursor do następnej nazwy na te litery |
| Space, Shift+Up, Shift+Down, Ctrl+A, +, -, * | zaznaczanie |
| Ctrl+F | filtr: maska (`*.mkv; *.mp4`) albo wyrażenie, Alt+M i Alt+R przełączają, Alt+C wielkość liter |
| Alt+D | w linii filtra: w głąb ⤓, tekst filtra szukany w całym drzewie pod folderem; Ctrl+R szuka od nowa, Esc wraca do folderu |
| Alt+S | w linii filtra: warunki ⋯, wiersz z treścią (widać wiersz z trafieniem), rozmiarem od–do (700 MB, 1,5 GB) i dniem zmiany od–do (1.12.2026, 7 dni); Tab chodzi po polach |
| Ctrl+Enter | na tym, co znalazło szukanie w głąb: przejście do pliku, w jego folderze |
| Alt+. | pliki ukryte |
| Ctrl+R | ponowne wczytanie folderu (w karcie właściwości: jej pozycji i MusicBrainz od nowa) |
| Alt+S | rozmiary widocznych folderów (zaznaczonych, gdy zaznaczono foldery) |
| Alt+K | ścieżka jako tekst do schowka (Kopiuj nazwę w menu Edycja daje nazwę) |
| Ctrl+N, F2 | nowy folder, zmiana nazwy |
| F4, Shift+F4 | edycja pliku (albo zaznaczonych), nowy pusty plik nazwany na miejscu i otwarty w edytorze |
| Alt+C, Alt+M | kopiuj do…, przenieś do…: cel w linii u dołu karty |
| Shift+F2 | porównaj z…: porównanie i synchronizacja dwóch folderów |
| Alt+J | wklej dowiązanie: dowiązania tutaj do skopiowanych pozycji (skrót .lnk albo dowiązanie symboliczne) |
| Alt+X | wysunięcie nośnika wymiennego (pendrive'a, karty, płyty, dysku na USB) |
| Shift+Enter | otwarcie wybranym programem, „zawsze” dla rozszerzenia |
| Alt+D | drzewo folderów |
| Alt+H | historia karty |

Prawy przycisk na pozycji otwiera jej menu pod wierszem: polecenia z menu Plik z ikonkami
i skrótami, jak na belce, a na dole pasek samych ikon: Wytnij, Kopiuj, Wklej, Zmień nazwę, Do kosza
(↓ z ostatniej pozycji prowadzi do paska, ← i → chodzą po nim). Pod ostatnim wierszem otwiera menu
samego folderu: Nowy folder, Odśwież, Rozmiary folderów i właściwości folderu, z Wklej w pasku.
Rozmiary folderów (Alt+S, także w menu folderu i w menu Widok) liczą foldery jeden po drugim; każdy
mówi „liczę…”, aż w miejscu `<DIR>` stanie jego rozmiar, a po sortowaniu według rozmiaru foldery
ustawiają się według niego. Policzone rozmiary zostają dla wszystkich kart i drzewa do końca sesji;
zmiana, którą twa widzi w folderze (własna operacja, zmiana na dysku w pokazywanym folderze),
kasuje rozmiar tego folderu i folderów, w których leży. Archiwum pokazuje rozmiary folderów od razu.
Kopiuj ścieżkę (Alt+K) i Kopiuj nazwę kładą do schowka tekst: zaznaczonych pozycji, każdej w osobnym
wierszu, albo pozycji pod kursorem (na „..” pokazywanego folderu); ścieżki w zapisie systemu,
pozycja kosza według miejsca, z którego przyszła.
F4 otwiera plik pod kursorem albo zaznaczone naraz w edytorze wskazanym w Opcje › Otwieranie (w konsoli
twa dla nano czy vima), a bez niego w edytorze systemu (Windows: „Edytuj”; Linux: $VISUAL, $EDITOR
albo program zwykłego tekstu); gdy go brak, twa raz pyta o program. Shift+F4 tworzy pusty plik nazwany
na miejscu, jak Ctrl+N folder, i otwiera go w edytorze; Ctrl+Z cofa go, dopóki jest pusty.
„Wklej dowiązanie” (Alt+J) tworzy w pokazanym folderze dowiązania do pozycji skopiowanych Ctrl+C.
Na Windows to skrót .lnk, który nie wymaga uprawnień, albo, po wybraniu w Opcje → Panele i karty →
Dowiązania, dowiązanie symboliczne
(Windows pozwala na nie w trybie dewelopera albo administratorowi; po odmowie twa proponuje skrót);
gdzie indziej dowiązanie symboliczne. Zajęta nazwa jest pomijana. Pozycje upuszczone w folderze dają
„Utwórz dowiązanie tutaj”, a upuszczone z Alt od razu tworzą dowiązania. Ctrl+Z je cofa. „Wysuń” (Alt+X, w menu Plik
i w menu nośnika) bezpiecznie odłącza nośnik oznaczony ⏏ w „Ten komputer”: na jego wierszu tam
i w drzewie albo w karcie folderu na nim. Każda karta, która go pokazuje, przechodzi najpierw do
„Ten komputer”; stopka mówi potem, że można go odłączyć. Nośnik w użyciu zostaje, a okno to mówi
(na Linuksie z programami, które go używają) i proponuje „Spróbuj ponownie”. Zmiana nazwy (F2) i nowy folder (Ctrl+N) dzieją się na miejscu, tak
samo w karcie i w drzewie: pole na nazwie, kursor przed rozszerzeniem, a nowy folder w pustym
wierszu pod „..”. Enter nadaje nazwę, Esc zostawia ją, jak była (nowy folder wtedy nie powstaje),
a klik obok też ją nadaje. Nazwa zajęta albo niedozwolona podświetla pole, a dolna belka mówi
dlaczego; w tym czasie folder czeka z tym, co wczytał, więc wiersze stoją w miejscu.

F2 przy co najmniej dwóch zaznaczonych pozycjach zmienia ich nazwy naraz. U dołu karty staje linia
z maską, a kolumna „Nowa nazwa” pokazuje na bieżąco, co z niej wyjdzie. Pola maski (↓ rozwija ich
listę razem z ostatnio użytymi maskami):

- `[N]` nazwa, `[N2-5]` jej znaki od 2 do 5, `[N3-]` od 3 do końca,
- `[E]` rozszerzenie z kropką,
- `[C]` licznik; pliki o tej samej nazwie i różnych rozszerzeniach (film i napisy) mają wspólny numer,
- `[D]` data modyfikacji, `[D:DD.MM.RRRR]` we własnym zapisie (RRRR, RR, MM, DD, hh, mm, ss),
- `[P]` nazwa folderu, w którym leży pozycja,
- `[[` zwykły nawias.

Maska może też pytać o to, co twa wie o pliku. Lista pod ↓ ma te pola pod „Muzyka”, „Zdjęcia”
i „Filmy i seriale”; polskie i angielskie nazwy działają zawsze:

- muzyka, z tagów: `[tytuł]`, `[wykonawca]`, `[album]`, `[wykonawca albumu]`, `[gatunek]`, `[rok]`,
  `[numer]` (07; `[numer:1]` bez zera), `[płyta]`,
- zdjęcia, z EXIF: `[wykonano]` albo `[wykonano:RRRR-MM-DD hhmmss]`, `[aparat]`,
- filmy, odcinki i ich napisy, z opisu .nfo obok, a gdy go brak, z nazwy: `[tytuł]`, `[rok]`,
  `[sezon]`, `[odcinek]`, `[tytuł odcinka]`, a z samego obrazu `[rozdzielczość]`.

Pliki czytają się w tle, dopiero gdy maska o nie pyta. Pozycja, której czegoś brakuje, jest czerwona;
`[wykonawca|Nieznany]` wstawia wtedy tekst po kresce, a `[rok|]` nic. W archiwum tych pól nie ma.

„⋯” (Alt+S) rozwija reguły, które działają po masce: znajdź i zamień w nazwie bez rozszerzenia
(„.*” to wyrażenie z grupami `$1`, `$2`, „Aa” rozróżnia wielkość liter), wielkość liter nazwy
i rozszerzenia oraz początek, krok i liczbę cyfr licznika. Nazwa, która się powtarza, jest zajęta
albo niedozwolona, jest czerwona i mówi dlaczego; dopóki taka jest, nic się nie zmienia. Enter
oddaje zmianę kolejce jako jedno zadanie, Ctrl+Z cofa całość, Esc wraca bez zmian. Nazwy mogą się
zamienić miejscami. Działa to także na wynikach szukania w głąb i w archiwach, które twa zapisuje.

Porównaj z… (Shift+F2, menu Plik) porównuje folder z folderem innego panelu albo z tym, który
wpiszesz, wybierzesz pod ▾ lub klikniesz. Karta pokazuje same różnice, razem z podfolderami
i plikami ukrytymi: kiedy zmieniono każdą wersję, ile waży i dokąd idzie: → tam, ← tutaj, ≠ czeka
na decyzję, ✕ do kosza, · nigdzie. Spacja albo klik w znak to zmienia, także dla wszystkich
zaznaczonych; Ctrl+D pokazuje obie wersje obok siebie. „⋯” (Alt+S) otwiera opcje:

| Kierunek | tylko tutaj | tylko tam | nowsze tutaj | nowsze tam | ta sama data, inna treść |
|---|---|---|---|---|---|
| W obie strony | → | ← | → | ← | ≠ |
| Tylko tam | → | · | → | · | ≠ |
| Tam jak tutaj | → | ✕ | → | → | → |

Pliki porównuje się po dacie i rozmiarze (różnica do 2 s to ta sama data) albo po zawartości, co
wymaga przeczytania obu i trwa dłużej. Folder, którego nie da się odczytać, mówi o tym i nic w nim
się nie zmienia. Kosze są pomijane. Enter oddaje synchronizację kolejce jako jedno zadanie: najpierw
nowe pliki, potem zastępowane (zastąpiona wersja idzie do kosza), a na końcu to, co ma trafić do
kosza, i zostaje ono na miejscu, jeśli czegoś nie udało się skopiować. To, co zmieniło się po
porównaniu, jest pomijane. twa pyta wcześniej, gdy coś ma trafić do kosza, gdy zastąpi nowszą wersję
albo gdy może nie być kosza, z którego dałoby się ją odzyskać. Potem foldery porównują się jeszcze
raz; Ctrl+Z cofa całość.

Folder wczytuje się partiami: pierwsze wiersze widać od razu, wiersz stanu mówi, ile już
przyszło, a „Przerwij” zostawia to, co przyszło, z informacją, że lista jest niepełna. Folder,
który zmienia się na dysku, wczytuje się sam na nowo.

## Zadania i dziennik

Ctrl+C, Ctrl+X i Ctrl+V kopiują, wycinają i wklejają. „Kopiuj do…” (Alt+C) i „Przenieś do…” (Alt+M)
otwierają linię u dołu karty, tam gdzie filtr, z folderem innego panelu albo ostatnim celem; taką
samą linię mają „Rozpakuj do…” i „Przywróć do…”. Przy każdej pozycji karta mówi, co się z nią stanie
w celu: nowa, już jest (starsza, nowsza, taka sama) albo że nie może tam trafić. Cel się wpisuje,
wybiera z podpowiedzi (↓), z okna folderów (F3) albo kliknięciem w inny panel, który mówi wtedy
„◂ cel”; Tab pokazuje cel w samej karcie, żeby dojść do niego, gdy nie ma miejsca na drugi panel
(Ctrl+Enter kopiuje, Tab wraca). ⋯ (Alt+S) rozstrzyga z góry, co zrobić z tym, co już jest: pytać,
zastąpić, pominąć albo zachować oba. Enter tworzy folder, którego nie ma. Pozycje przeciągnięte
myszą do folderu idą do niego. Napis przy wskaźniku mówi,
co niesiesz i dokąd trafi („2 pozycje → Filmy”): zielony nad miejscem, które je przyjmie, czerwony
nad koszem, szary tam, gdzie upuszczenie nic nie zrobi; niesione wiersze są w tym czasie
przygaszone. W trakcie przeciągania lista przy górnym albo dolnym wierszu przewija się sama
(strzałka na ramce), kółko też przewija, a folder, „..” albo karta na pasku panelu przytrzymane
pod pozycjami przez chwilę (wypełniają się, przy wskaźniku ⧗) otwierają się; tak samo „⊞ Układ”
pod niesioną kartą. Del wyrzuca do kosza, Shift+Del usuwa trwale (oba najpierw pytają, jak ustawiono w
Opcje → Kosz i usuwanie); pozycje upuszczone na dolną belkę, która w trakcie przeciągania jest
koszem, idą do kosza tak jak przez Del. Zadania czekają w kolejce (F7): na jednym woluminie po
kolei, na różnych obok siebie. Powtórzona nazwa
pyta: zastąp, zachowaj oba, scal dwa foldery, pomiń, a odpowiedź może obowiązywać dla reszty. Plik
tylko do odczytu albo systemowy pyta jeszcze raz przed trwałym usunięciem albo zastąpieniem na
miejscu, jak w Farze; „Usuń” najpierw zdejmuje z niego atrybut tylko do odczytu. Folder, którego nie
da się usunąć przez pliki tylko do odczytu w nim, pyta o nie raz. Odmowa mówi, co zrobić: nośnik jest
zabezpieczony przed zapisem (albo zamontowany tylko do odczytu) albo twoje konto nie ma uprawnień do
zmian w tym folderze. Wtedy „Jako administrator” (kopiowanie, przenoszenie, kosz i trwałe usuwanie,
pakowanie, rozpakowywanie i zmiany w archiwach, wrzucanie do biblioteki i jej porządkowanie,
właściwości, cofanie i ponawianie; nowa nazwa, folder albo plik nadawane na miejscu, zakładanie
biblioteki i jej opcje) robi to z uprawnieniami administratora: system pyta raz (UAC na Windows,
polkit na Linuksie; twa nie widzi hasła), a pomocnik twa trzyma je do końca pracy twa albo do
kliknięcia znacznika „⚿ Administrator” w stopce. Zaznaczone „to samo dla kolejnych odmów” załatwia
kolejne odmowy tego zadania tak samo, bez pytania. Wyrzucone w ten sposób trafia do twojego kosza,
nie do kosza administratora; gdy w oknie UAC podasz inne konto, twa pyta, czy usunąć trwale.

Karta „Zadania” ma na górze bieżące zadanie: co robi, skąd, który plik teraz, pasek, ilość, tempo i
czas do końca, z przyciskami Zawieś i Przerwij. Pod nim grupy Trwa, Zawieszone, W kolejce
(numerowane w kolejności wykonania) i Zakończone; ikona mówi stan (► trwa, ◌ liczy, ? pyta, ‖
zawieszone, ◷ czeka, ✓ gotowe, ✗ nieudane, ■ przerwane), a szary wiersz pod zadaniem powód (na który
dysk czeka, o co pyta, czemu się nie udało, ile zdążyło). Spacja zawiesza i wznawia, Ctrl+Spacja
wszystkie: zawieszone zadanie zwalnia swój dysk, kopia staje w środku pliku, a wznowione czeka, aż
dysk będzie wolny. Dokańczania i cofania przerwanego wrzucania albo porządkowania zawiesić się nie
da. Alt+↑ ↓, Alt+Home i przeciąganie zmieniają kolejność czekających, ale nie przed zadanie, od
którego zależą (pracują na tych samych plikach). Del usuwa zadanie, które czeka; przy trwającym albo
zawieszonym pyta, bo przerwanego nie da się wznowić. Zakończone mówią w czasie przeszłym, co zrobiły
(„Wrzucono 4 pozycje do Filmy”); czyści je przycisk „Wyczyść zakończone” u dołu karty albo Ctrl+Del.
Przegląd biblioteki zostaje wśród zakończonych jako przekazany, a zatwierdzone zmiany idą jako
osobne zadanie „Porządkowanie: <biblioteka>”; Enter na nim otwiera historię biblioteki, skąd Ctrl+Z
je cofa. Ctrl+Enter pokazuje cel zadania w panelu, prawy przycisk otwiera menu zadania. Na dolnej
belce pasek bieżącego zadania (pierwszeństwo ma to, które pyta; kliknięcie je otwiera), procent i
liczba pozostałych, a po końcu kolejki przez chwilę jego wynik. Paski idą co 1%. To, na czym zadanie
pracuje (źródła i to, czym się stają), jest w kartach folderów wyszarzone, a w miejscu znaku rodzaju
stoi znak etapu zadania (► trwa, ◷ czeka, ‖ zawieszone). Dopóki zadanie jest w kolejce, tego nie da
się przenieść, wyciąć, przemianować, wyrzucić ani przeciągnąć i nic nie wpada do takiego folderu;
kopiować i otwierać wolno. Plik, który rośnie w pokazanym folderze, odświeża tylko swój wiersz.

Każda zmiana trafia do dziennika (Alt+Z). Ctrl+Z cofa ostatnią, Ctrl+Y ją ponawia; wpis dziennika
cofa się w całości.

## Ten komputer

„Ten komputer” (Backspace z katalogu głównego dysku) pokazuje, każdą grupę pod jej nagłówkiem:
foldery systemu, które istnieją (Pulpit, Dokumenty, Pobrane, Muzyka, Obrazy, Wideo), i kosz
systemu z tym, ile zajmuje, ulubione
przypięte w drzewie (Ctrl+D), najczęściej odwiedzane foldery, dyski z ich zapełnieniem i sieć.
Każde wejście do folderu liczy się jako wizyta, a wizyta po tygodniu waży o połowę mniej, więc to,
czego przestałeś używać, samo wypada; folder pokazany już wyżej ani dysk się nie powtarza.
„Zapomnij” (w menu prawego klawisza) albo Del zdejmuje folder z najczęstszych, nie ruszając go na
dysku. Opcje → Panele i karty → Ten komputer ukrywają foldery systemu, wyłączają liczenie, mówią,
ile najczęstszych pokazać, i czyszczą listę; wizyty zostają w układzie na tym komputerze i nigdzie
nie trafiają.

## Kosz systemu

Kosz systemu otwiera się z „Tego komputera”, z jego miejsca w drzewie za folderami systemu i z
menu Widok › Przejdź › Kosz. Pokazuje jedną listą to, co trzymają kosze wszystkich
dysków lokalnych: każdą pozycję pod nazwą, którą miała, skąd ją wyrzucono, kiedy (najświeższe na
górze) i ile waży, folder razem z zawartością; „..” wraca do „Tego komputera”. Kosz odświeża się
sam, także gdy zmieni go inny program.

Enter albo „Przywróć” u dołu karty oddaje wybrane pozycje tam, skąd przyszły (brakujący folder po
drodze powstaje, zajęta nazwa pyta jak przy przenoszeniu). Alt+M, Ctrl+X i Ctrl+V albo
przeciągnięcie do innego folderu przywracają je tam; Alt+C, Ctrl+C albo przeciągnięcie z „Kopiuj
tutaj” kopiuje je pod dawnymi nazwami, a kosz je zachowuje. Del i Shift+Del usuwają wybrane pozycje
na zawsze, a „Opróżnij kosz” wszystkie; oba zawsze najpierw pytają, bo nic ich już nie przywróci.
Pozycje przeciągnięte na kosz (jego kartę albo miejsce w drzewie) trafiają do niego jak po Del.
Wszystko idzie przez kolejkę; Ctrl+Z wyrzuca przywróconą pozycję z powrotem do kosza.

## Archiwa

Archiwum otwiera się jak folder: Enter na zip, 7z, RAR albo tar (zwykłym albo przez gzip, xz,
bzip2 lub zstd) wchodzi do środka, ścieżka pokazuje je jak folder, a „..” wraca do folderu, w
którym leży. Karta pokazuje rozmiar każdej pozycji, ile zajmuje spakowana (gdy archiwum to
podaje), datę zmiany i, wyszarzone ze znakiem ⊘, dlaczego pozycji nie da się wyciągnąć: ścieżka
wychodzi poza archiwum, dowiązanie, nieznana metoda spakowania albo hasło. Stopka mówi, ile folder
waży rozpakowany i spakowany i ile pozycji zostanie pominiętych, obok „Rozpakuj…”.

Alt+C, Ctrl+C i Ctrl+V, przeciągnięcie z „Kopiuj tutaj” albo „Rozpakuj…” (wybrane pozycje albo
wszystkie) rozpakowują przez kolejkę („Rozpakowywanie: …”) jednym przejściem przez archiwum; czego
nie da się wyciągnąć, zostaje pominięte z informacją, a Ctrl+Z zabiera kopie. Menu archiwum w
folderze ma dodatkowo Rozpakuj tutaj, Rozpakuj do „nazwa” (folder o nazwie archiwum, tworzony na
miejscu) i Rozpakuj do…. Enter na pliku w środku otwiera kopię rozpakowaną do folderu tymczasowego
twa, usuwanego przy wyjściu; zmiany w niej tam zostają. Archiwum w archiwum otwiera się tak samo.

Zaszyfrowany zip albo 7z pyta o hasło w okienku „Hasło do …”, zanim cokolwiek z niego wyjdzie: przy
rozpakowaniu, kopiowaniu, Enterze albo podglądzie zaszyfrowanej pozycji, przy każdej zmianie w
archiwum, a w 7z z ukrytymi nazwami już przy wejściu. Złe hasło okienko mówi i czeka na następne.
twa trzyma hasło w pamięci, dopóki karta stoi w archiwum (przy rozpakowaniu spoza niego do końca
zadania), i nigdzie go nie zapisuje. Zaszyfrowanych RAR twa nie odczytuje i tak to mówi.

Archiwum zmienia się jak folder: pliki skopiowane albo przeniesione do jego karty (Alt+C, Alt+M,
Ctrl+V, przeciągnięcie), Del, F2, Ctrl+N i Alt+M z archiwum (rozpakowanie, potem usunięcie z niego).
Każda zmiana zapisuje archiwum na nowo w kolejce („Dopisywanie do paczka.zip: 2 elementy”);
poprzednia wersja trafia do kosza, więc Ctrl+Z ją przywraca. Shift+Del zawsze pyta i nie zachowuje
poprzedniej wersji. Pozycje, których nie da się wyciągnąć, przepadłyby, więc kolejka najpierw pyta.
twa zapisuje zip, 7z, tar, tar.gz i tar.xz; RAR, tar.bz2 i tar.zst są tylko do odczytu. Zaszyfrowane
archiwum twa zapisuje na nowo tym samym hasłem, całe, także gdy wcześniej zaszyfrowana była tylko
część pozycji. Spakuj… (paleta, menu Plik albo menu pozycji) robi nowe archiwum z tego, co wybrane w
pokazanym folderze. U dołu karty staje linia z nazwą, na początku jedynej pozycji albo folderu, i
formatem, ostatnio użytym (Tab przechodzi do niego, ← → wybierają); kolumna „W archiwum” mówi, gdzie
w środku będzie każda pozycja, a stopka karty, jak nazwie się archiwum i czy nazwa jest zajęta.
Wpisane rozszerzenie wybiera format. Archiwum powstaje w pokazanym folderze albo tam, gdzie prowadzi
ścieżka w nazwie („Kopie/wakacje”), okno F3 albo kliknięty panel. Enter pakuje, Esc wraca. To, co
znalazło szukanie w głąb, trafia do archiwum razem z folderami po drodze.

Obok „Spakuj” stoi „Spakuj z hasłem…” (Alt+P; w wąskiej karcie „Z hasłem…”). Okno pyta o hasło dwa
razy i o rodzaj szyfrowania: w zip AES-256 albo ZipCrypto, o niższym poziomie bezpieczeństwa, w 7z
AES-256. W zip nazwy i rozmiary plików widać bez hasła; w 7z „Ukryj też nazwy plików” chowa i je.
Formaty tar nie znają szyfrowania. Hasło żyje w pamięci do końca zadania i nigdzie nie jest
zapisywane.

## Sieć

„Ten komputer” pokazuje dyski i miejsca w sieci. Udział (`\\serwer\udział`, `smb://serwer/udział`)
twa osiąga z loginem, który trzyma system, albo z podanym: w okienku twa albo systemu, jak
ustawiono w Opcje → Sieć. twa nie przechowuje haseł; robi to system, gdy poprosisz go o
zapamiętanie. Udział, który przestaje odpowiadać, jest oznaczony jako niedostępny, a Ctrl+R próbuje
ponownie.

Ctrl+O otwiera konsolę w folderze karty, z powłoką wskazaną w Opcje → Konsola.

## Biblioteka filmów

Alt+B na folderze zakłada w nim bibliotekę: co trzyma (filmy i seriale, muzykę, audiobooki, ebooki, komiksy, wspomnienia), serwer, którego układ
nazw stosuje (Jellyfin, Plex, Kodi), czy zapisywać pliki NFO, jak długo jej kosz trzyma pliki.
Założenie zapisuje tylko `.twa/library.json`; żaden plik się nie przesuwa. W folderze, który już
jest w bibliotece, „Nowa biblioteka” jest wyszarzona. Opcje → Biblioteka → Ta biblioteka → „Usuń bibliotekę…”
pyta najpierw w osobnym oknie: pliki zostają, znika katalog `.twa` (ustawienia, historia, odciski,
kosz biblioteki), a zawartość kosza biblioteki idzie do kosza systemu; na udziale sieciowym,
gdzie kosza systemu nie ma, okno mówi, że zniknie na zawsze.

Folder biblioteki pokazuje stan każdej pozycji:

| Znak | Stan |
|---|---|
| ✔ | na miejscu, nazwana tak, jak chce serwer |
| → | do przeniesienia: twa wie, gdzie powinna być |
| ? | do decyzji: nazwa mówi za mało |
| · | nierozpoznana |
| ⧉ | te same bajty co inny plik biblioteki |

Rozpoznanie idzie w tle, z nazw, plików NFO i długości na dysku. To, co
ustaliło, zostaje w `.twa/seen.json`, więc przy kolejnym otwarciu folderu twa czyta tylko
pozycje, które się zmieniły (Ctrl+R czyta wszystkie). Źródła (Opcje → Biblioteka → Źródła: TMDB, Wikidata,
TVmaze, AniList, IMDb, w kolejności pierwszeństwa) są pytane o to, czego dysk nie rozstrzyga; ich
odpowiedzi zostają w `.twa`. TMDB wymaga własnego klucza (themoviedb.org → Settings → API), który
trafia do magazynu systemu. AcoustID (rozpoznawanie utworów po dźwięku) też ma klucz w magazynie
systemu (klucz aplikacji z acoustid.org/new-application, nie klucz użytkownika z acoustid.org/api-key; Enter na jego wierszu) i działa tylko z programem fpcalc
leżącym obok twa; bez któregoś z nich wiersz mówi, czego brak, i AcoustID jest wyłączony.
IMDb to pliki pobierane raz (datasets.imdbws.com, do użytku osobistego): Enter na jego wierszu
mówi, ile jest do pobrania, i stawia pobieranie w kolejce zadań (F7), gdzie można je zawiesić i
wznowić w miejscu przerwania. Z plików twa robi własny indeks w folderze ustawień (`imdb`) i usuwa
pobrane archiwa; odtąd wyszukiwanie filmów i seriali (tytuły, lata, odcinki) działa bez sieci,
a karta pozycji pokazuje ocenę IMDb z liczbą głosów. Wiersz podaje dzień plików; Enter odświeża je
albo usuwa.

Alt+U otwiera przegląd całej biblioteki, w której jest aktywna karta folderu: to samo okno i to samo
sito co przy wrzucaniu, ale tylko z tym, co odstaje od zasad. Przegląd schodzi po drzewie folder po
folderze (folder, który tylko trzyma inne, jak „Polskie” albo folder wykonawcy, nie jest pozycją) i
zgłasza, co pozwalają przełączniki „Przegląd biblioteki zgłasza” (Opcje → Biblioteka → Przegląd):
pozycję w złym miejscu albo pod złą nazwą (→, przeniesie tam, gdzie każe układ), brak plakatu, tła,
okładki albo opisu (dopisze jak przy wrzucaniu), plakat albo okładkę węższe niż 600 px (zastąpi
większym ze źródła), śmieci i pliki zablokowane w folderach (do kosza biblioteki; obcy .nfo ustępuje
opisowi twa), zbędne foldery (Sample/, pusty Screens/ do kosza biblioteki w całości; napisy z Subs/
obok filmu, a pusty już Subs/ znika), opis innego filmu (zastąpiony opisem ze źródła, stary do
kosza; o tym decydujesz sam, więc nie jest zaznaczony) oraz dwie kopie tego samego filmu (porównanie
jak przy wrzucaniu; o wyrzuceniu kopii decydujesz sam, więc nie jest zaznaczona). Chipy mówią, co
jest nie tak, Enter albo Ctrl+F przenosi do szukania pozycji w jej panelu, a „Uporządkuj N”
(Ctrl+Enter) oddaje kroki kolejce. Pozycję, której nie chcesz w bibliotece, wyrzuca od razu do kosza
biblioteki Del albo przeciągnięcie jej na kosz, który na ten czas zastępuje stopkę okna: znika z
przeglądu, idzie przez kolejkę jako „Do kosza biblioteki: <nazwa>”, a Ctrl+Z ją przywraca.
Porządkowanie jest tylko tutaj: karta albumu i karta pozycji nie pytają źródeł. Całość jest jednym
wpisem dziennika i Ctrl+Z cofa ją w całości. Przerwane porządkowanie albo wrzucanie (utrata sieci,
brak prądu) dokończysz albo cofniesz z karty folderu przez kolejkę (F7), która pyta, co zrobić z
celem zajętym w międzyczasie.

W szukaniu pozycji zamiast tytułu (przy albumie: zamiast albumu) można wkleić link do strony
filmu, serialu albo albumu. O pozycję
z adresu TMDB, IMDb, Wikidaty, TVmaze, AniList i MusicBrainz twa pyta wprost to źródło. Filmweb,
Letterboxd, Rotten Tomatoes, Metacritic, Trakt, MyAnimeList, TheTVDB, Kinopoisk, AlloCiné, Douban i
artykuły Wikipedii idą przez numery tych serwisów, które przechowuje Wikidata, a strony albumów
(Discogs, Bandcamp, Spotify) przez to, co przypina do nich MusicBrainz. Ze stron tych serwisów twa
niczego nie pobiera. Gdy żadne źródło nie zna numeru, twa szuka po tytule i roku zapisanych w
adresie; adresu spoza listy nie szuka i mówi „Adres nierozpoznany”. Link TMDB do odcinka otwiera
serial na tym odcinku. W karcie pozycji (Alt+I) wiersz „Link” w numerach przyjmuje taki adres i
otwiera porządkowanie biblioteki z tą pozycją szukaną w jej panelu.

Wszystko, co wklejasz albo przenosisz do biblioteki spoza niej, otwiera okno wrzucania i nic się nie
rusza przed „Wrzuć”. Z lewej pozycje w grupach: wchodzi (✔), już jest (⇄), do rozstrzygnięcia (?) i
nie wejdzie (✗ program, ↷ album wśród filmów albo film wśród muzyki, – sam śmieć); Spacja albo
kliknięcie w pole włącza albo wyłącza pozycję. Z prawej pozycja pod kursorem: tytuł, co to jest i
dokąd trafi; jej szukanie (Enter albo Ctrl+F przenosi tam kursor, Tab idzie dalej, Esc wraca do
pozycji): tytuł i rok, o które pytamy (film, serial albo wszystko, Ctrl+F), wyniki źródeł w
kolejności zgodności (Enter albo cyfra wybiera: pozycja z ✓ odchodzi do swojej grupy, a lista stoi w
miejscu, z kursorem na następnej; Ctrl+Enter wybiera i przechodzi do następnej pozycji do
rozstrzygnięcia) i szczegóły wyniku pod kursorem; Alt+R pozwala podać nazwę ręcznie w miejscu
szukania (Enter ustawia, też z ✓, Esc wraca); to, co już jest, porównane z tym, co wchodzi (te same
bajty albo który lepszy: rozdzielczość, HDR, głębia, kodek, przepływność, polski dźwięk i napisy),
rozstrzygane klawiszami Z zastąp, O zostaw obie, K do kosza, P pomiń; oraz każdy plik z tym, co mówi
o nim sito bibliotek (F8, Biblioteka, Sito): wchodzi to, co ma rozszerzenie z listy; śmieci (opisy, skróty do stron, próbki, sumy kontrolne, archiwa, obcy .nfo,
obrazek bez nazwy okładki, nieznane rozszerzenie) i programy, blokowane po zawartości bez względu na
rozszerzenie, przy kopiowaniu zostają tam, gdzie były, a przy przenoszeniu idą razem z pozycją, która
wchodzi, do kosza biblioteki. Pozycje, które nie wchodzą, zostają na miejscu. Dwie pozycje, które
trafiłyby pod tę samą nazwę, stoją do rozstrzygnięcia i żadna nie nadpisze drugiej. Odcinek,
którego nazwa nie podaje zarazem sezonu i numeru („odc. 5”, „odcinek 5”, „E05”, kilka plików
„Tytuł - 05” albo samo „odc”), stoi do rozstrzygnięcia: serial wybrany w szukaniu paruje wszystkie
takie pliki partii z odcinkami w panelu, w kolejności nazw (← → zmienia odcinek, Alt+← → sezon,
cyfry wpisują numer, Spacja pomija plik, Alt+N numeruje kolejno); każda para od razu nazywa plik. Sekcja „Dopisze” mówi, czym pozycja zostanie uzupełniona:
plakat i tło z TMDB oraz movie.nfo albo tvshow.nfo dla filmu i serialu, okładka z Cover Art Archive
oraz album.nfo i artist.nfo z MusicBrainz dla albumu (przełączniki w Opcje → Biblioteka →
Dopisywanie). Własna okładka pozycji ma pierwszeństwo, a jej własny opis jest tylko
uzupełniany. Opis, który nie pasuje do filmu (inny tytuł i rok, długość innej wersji albo daleka od
pliku, ważone jak przy rozpoznawaniu), nie nazywa pozycji: jego numery się nie liczą, pozycja nie
jest zaznaczona, a opis ze źródła zajmuje jego miejsce. Napisy z podfolderu (Subs/) trafiają obok
filmu pod jego nazwą z językiem. „Wrzuć N” (Ctrl+Enter) zamyka okno, resztę robi kolejka, a pasek na dole mówi, jak
poszło; Ctrl+Z cofa wrzucenie razem z dopisanymi plikami (trafiają do kosza biblioteki). Esc niczego
nie zmienia. Film, album i utwór bez obrazka mają w głowie karty pustą ramkę „brak okładki”. Gdy
okładka dopiero się wczytuje (wolny dysk, sieć), ramka chwilę stoi pusta, potem kręci się w niej
wskaźnik z napisem „wczytuję…”; plik okładki, którego nie da się odczytać, daje „nieczytelna okładka”.

Album wrzucany do biblioteki muzyki twa pokazuje źródłom jak film: MusicBrainz pytamy o tytuł i
wykonawcę (a bez tytułu o tytuły utworów), o wydania wskazane numerami MusicBrainz w tagach, o
płytę z logu zgrania (EAC, XLD) albo z arkusza .cue jednego obrazu płyty, a bez numerów w tagach
także AcoustID o kilka utworów (gdy jest włączony). Wydania są ważone jak filmy: długości utworów,
ich liczba i tytuły, tytuł albumu bez dopisków edycji (Deluxe, Remaster), wykonawca, rok, płyty,
oznaczenia edycji, numery z tagów, płyta i AcoustID, każde z własną wagą. Panel szuka go po
wykonawcy i albumie; pod nimi Wydania ze zgodnością, rokiem, liczbą utworów, nośnikiem i krajem
(Enter albo cyfra wybiera, Ctrl+Enter wybiera i idzie dalej), a niżej Utwory wydania pod kursorem
sparowane z plikami i jedna linia „Co przemawia” (✓ za, ✗ przeciw). Album, którego źródła
są pewne, wybiera się sam; album nazwany tylko folderem (bez tagów albumu), którego pewne nie są,
trafia do rozstrzygnięcia. Wybrane wydanie zostaje przy pozycji: nadaje nazwy folderowi (rok
pierwszego wydania albumu) i utworom, daje okładkę i album.nfo, a pozycja jest zaznaczona, gdy się
przenosi albo gdy wydanie ma jej coś do dopisania, także gdy album leży już na miejscu. Wydanie
wybrane w panelu działa tak samo i rozstrzyga album; takiego, którego nie da się użyć (bez listy
utworów), panel nie przyjmuje i mówi pod Wydaniami dlaczego.

Lista utworów (.m3u, .m3u8) w folderze albumu nadaje numery i tytuły utworom bez tagów i mówi, czego
w albumie brakuje: przy wrzucaniu plakietką „brak N”, w przeglądzie sugestią z tytułami, dopóki nie
rozpoznano wydania. Utwór przemianowany znajduje po tytule i długości; lista, z której jest mniej niż
trzy utwory na pięć, dotyczy czegoś innego i nic nie mówi. Lista wchodzi do biblioteki razem z
albumem, a gdy utwory dostają nowe nazwy, twa wpisuje je w listę; reszta listy zostaje, jaka była,
poprzednia wersja idzie do kosza biblioteki, a Ctrl+Z ją przywraca. Kto list nie chce, dopisuje
„m3u” do śmieci w Opcje → Biblioteka → Sito.

| Klawisze | Co |
|---|---|
| Alt+I | karta pozycji: stan, opis (NFO), pliki, plakat, odcisk; serial liczy odcinki |
| Alt+L | historia biblioteki: każda zmiana, którą twa w niej zrobiła; wpis cofa się w całości |

twa zapisuje w `.twa/prints.json` odcisk każdego filmu, który umieszcza w bibliotece (jego
rozmiar i trzy próbki po 1 MiB). Film przeniesiony albo przemianowany poza twa zostaje po nim
rozpoznany tak, jak nazywało go dawne miejsce. Karta pozycji pokazuje go w sekcji „Odcisk” (próbka,
całość, bliźniak); przycisk „Policz całość” (albo Enter na wierszu) czyta cały plik i dopisuje
odcisk wszystkich bajtów.

Kosz biblioteki (`.twa/trash`) trzyma to, co zastąpiło porządkowanie i wrzucanie. To, co leży
tam dłużej niż dni biblioteki, baner proponuje usunąć, a znika tylko za Twoją zgodą; „Później”
oszczędza je do końca działania twa. Biblioteka › Kosz… pokazuje go obok aktywnej karty, tak jak
kosz systemu: każdą rzecz pod dawną nazwą, skąd przyszła (zapisane w `.twa/trash.json` przy
odkładaniu; „—” dla tego, czego twa nie zanotowała), kiedy, rozmiar, a to, co leży tam dłużej niż
dni biblioteki, w kolorze ostrzeżenia. Przywróć oddaje rzecz na miejsce (to, co tam stoi, idzie
z kolei do kosza biblioteki), a Ctrl+Z to cofa; Przywróć do… oddaje ją gdzie indziej, także tę
o nieznanym miejscu; Del i Opróżnij kosz usuwają trwale po pytaniu.

Opcje → Czytanie dysku mówią, ile pozycji rozpoznanie czyta naraz: na początek 4 na tym
komputerze i 8 w sieci. Na udziale każda operacja czeka na serwer, więc więcej naraz skraca
czekanie.

## Biblioteka muzyki

Biblioteka muzyki rozpoznaje album po tagach jego utworów (Various Artists, gdy żaden wykonawca
nie ma większości), płyty w osobnych folderach, a wykonawcę po folderach jego albumów.
Porządkowanie umieszcza plik po pliku; przychodzący album zostawia pliki, które już są.

Alt+I na albumie otwiera jego kartę. Jej głowa ma to, co głowa właściwości filmu: okładkę w lewym
górnym rogu, a obok wykonawcę i album z rokiem, chipy (format, utwory, MusicBrainz) i stan. Pod
głową są wydania z MusicBrainz porównane z albumem (liczba i długości utworów, tytuły, wykonawca,
rok), utwory z tagami i pliki; okładka pochodzi z folderu, z utworu albo z Cover Art Archive. Zmiana
tagu w karcie (puste pole go usuwa) jest zapisywana w plikach, a Ctrl+Z przywraca to, co było.

## Biblioteki książek

Audiobooki i ebooki mają osobne biblioteki. Alt+B podpowiada rodzaj po plikach: audiobooki, gdy
przeważają M4B albo długie nagrania, ebooki, gdy przeważają EPUB, MOBI, AZW3 i PDF. Układ folderów
zależy od serwera:

| Serwer | Audiobook | Ebook |
|---|---|---|
| Audiobookshelf | `Autor/Cykl/Vol 2 - 1886 - Potop {Lektor}/` | `Autor/Cykl/Vol 2 - 1886 - Potop/` |
| Jellyfin | `Autor/Cykl 2 - Potop (1886)/` | `Autor/Cykl 2 - Potop (1886)/` |
| Plex | jak Jellyfin | — |
| Kavita | — | `Autor/Cykl/Cykl - 02 - Potop.epub` |

Co to za książka, mówią kolejno: opis obok niej (`metadata.opf`, `content.opf`), tagi nagrań albo
metadane ebooka, nazwa folderu i pliku. Lektor pochodzi z własnego pola tagów albo z pola kompozytora,
cykl i tom z pól SERIES i SERIES-PART albo z nazwy („Trylogia 2 - Potop”). Autor, który ma już
folder, trafia do niego także wtedy, gdy imię i nazwisko stoją w innej kolejności.

Folder z nagraniami, także z płytami (CD1, CD2), to jedna książka; folder autora albo cyklu pokazuje,
ile książek trzyma.

Przy wrzucaniu i w przeglądzie twa pyta o książkę Bibliotekę Narodową (nagrania, lektorzy, czasy,
lata) i Open Library (okładki, lata pierwszych wydań); żadna nie wymaga klucza, a wyłącza się je w
Opcje → Biblioteka → Źródła. Wydania stoją w panelu od najbardziej zgodnego: cyfra albo Enter
wybiera wydanie, a książka dostaje jego pisownię, rok pierwszego wydania i lektora. Nagranie poznaje
się po lektorze i długości. Alt+R otwiera pola autora, tytułu, roku, cyklu, tomu i lektora. Nazwa
nadana z ręki zostaje, nawet gdy tagi mówią co innego.

Do folderu książki twa dopisuje okładkę (z tagów, z pliku EPUB albo z Open Library) i opis OPF,
który czyta Audiobookshelf, a przy ebookach także Jellyfin; Pleksowi samą okładkę, Kavicie nic. Opisu
innego programu nie zmienia. Wyłącza to przełącznik w opcjach biblioteki.

Jellyfin (audiobooki), Plex i Kavita znają książkę z samych plików. „Poprawiaj tagi” w opcjach
biblioteki zapisuje w nagraniach (MP3, M4B, M4A, FLAC, Ogg, Opus) tytuł jako album, autora jako
wykonawcę albumu, lektora jako kompozytora, rok oraz cykl i tom w polach SERIES i SERIES-PART, a
numery części tam, gdzie ich brak; tytuły rozdziałów, okładki i inne pola zostają. „Poprawiaj
metadane w EPUB” zapisuje w pliku EPUB tytuł, autora, cykl i tom. Dzieje się to przy wrzucaniu i w
przeglądzie, zawsze w pliku w bibliotece: kopiowany oryginał zostaje, jaki był. Ctrl+Z przywraca tagi,
a EPUB w całości, bo poprzedni plik leży w koszu biblioteki. EPUB z zabezpieczeniem albo podpisem oraz
MOBI, AZW3 i PDF zostają bez zmian. Oba przełączniki są na początku wyłączone.

Przegląd (Alt+U) zgłasza brak okładki, opisu albo lektora, za wąską okładkę, luki i powtórzenia
części, nagranie krótsze niż w katalogu i tę samą książkę w dwóch miejscach, a gdy biblioteka poprawia
tagi, także książki, których pliki mówią co innego niż ich nazwa („inne tagi”). Alt+I na książce
otwiera jej kartę: okładkę, wydania, tagi teraz i po zapisie, części z czasami albo formaty i pliki;
Ctrl+S zapisuje w niej tagi także wtedy, gdy przełącznik jest wyłączony.

Ta sama książka z innym lektorem to osobne nagranie; w układzie Jellyfina i Pleksa lektor wchodzi
wtedy do nazwy folderu. Ebook w nowym formacie staje obok tych, które są; o ten sam format i o to
samo nagranie twa pyta jak przy filmach.

## Biblioteki komiksów

Komiksy, zeszyty i manga mają osobną bibliotekę. Alt+B podpowiada ją, gdy przeważają CBZ, CBR, CB7
i CBT. Kavita i Komga dostają ten sam układ: folder na serię, a pliki wprost w nim.

| Co | Gdzie leży |
|---|---|
| Tom | `Thorgal/Thorgal v03 - Trzech starców z krainy Aran.cbz` |
| Zeszyt | `Saga/Saga #001.cbz` |
| Dodatek | `Saga/Saga SP01 - Szkicownik.cbz` |
| Komiks w jednym tomie | `Przygody małego Dżeka/Przygody małego Dżeka.cbz` |
| Druga seria o tej samej nazwie | `Daredevil {2019}/Daredevil {2019} #001.cbz` |

Serię, numer, tytuł i rok twa bierze z `ComicInfo.xml` w pliku, potem z nazwy pliku i z nazwy folderu.
Liczba bez znaku to tom, `#` to zeszyt, a `SP` to dodatek. Tytuł z cyfrą nie trafia do nazwy, bo serwer
wziąłby ją za numer. ZIP, RAR i 7z z samymi obrazami też są komiksami i dostają końcówkę CBZ, CBR albo
CB7. Folder skanów (samych obrazów) czeka w „Do rozstrzygnięcia”, aż Alt+R nada mu nazwę, a potem
wchodzi jako jeden plik CBZ ze stronami według numerów (2 przed 10). Inne pliki z tego folderu
zostają na miejscu.

Kolumna „Nr” pokazuje numer, a „Zawartość” liczbę tomów i to, czego brakuje („3 tomy · brak 1, 4”);
taka seria ma znak „!”. W folderze serii brakujące tomy mają własne wiersze, gdy pliki stoją według
nazwy albo numeru. Kursor je omija i nie liczą się do pozycji.

Nowe tomy jednej serii wchodzą jako jedna pozycja, niezależnie od liczby plików. Osobno stoi tom,
który już jest, i komiks, o którym plik mówi tylko tytuł, bez numeru. Przy tomie, który już jest,
okno porównuje format, liczbę stron i ich rozmiar, a twa proponuje większe strony. Alt+R nadaje
nazwę ręcznie (bez źródeł także Enter): serię, numer (3 to tom, #12 zeszyt, SP1 dodatek), tytuł i
rok; dla kilku tomów naraz zmienia samą serię.

Przy wrzucaniu twa pyta o serię Bibliotekę Narodową (polskie wydania) i AniList (manga); wysyła samą
nazwę serii. Trzecie źródło, Comic Vine (zeszyty i albumy, głównie po angielsku), wymaga własnego
klucza i jest na początku wyłączone; włącza się je w Opcje → Biblioteka → Źródła, a klucz trzyma
system. Danych Comic Vine wolno używać tylko niekomercyjnie.

Ze źródła przychodzi to, czego nie ma w pliku: tytuł po numerze i numer po tytule. Gdy wydania
numerują tom różnie, komiks czeka na decyzję, a panel pokazuje te numery. Pisownię serii zmienia
sama tylko Biblioteka Narodowa. W panelu serie stoją od najbardziej zgodnej: cyfra albo Enter
wybiera serię dla wszystkich tomów pozycji, a pola „Seria” i „Od roku” szukają innej. Nazwa nadana z
ręki zostaje.

Alt+I na komiksie otwiera jego kartę: okładkę, czyli pierwszą stronę, strony i ich rozmiar, to, co
mówi `ComicInfo.xml`, a po strzałce to, co wie źródło. Na folderze serii karta pokazuje autorów,
brakujące tomy z tytułami i do którego tomu źródło zna serię.

Przegląd (Alt+U) zgłasza złe miejsce albo nazwę, luki i powtórzenia w numeracji, uszkodzone archiwa,
śmieci i pliki bez opisu. O źródła pyta tylko przy seriach do rozstrzygnięcia, przeniesienia albo
opisania, a plikom na swoim miejscu nie zmienia nazw. W ustawieniach Kavity i Komgi warto wykluczyć
folder `.twa`, żeby serwer nie czytał kosza biblioteki.

### Opis w pliku i zamiana na CBZ

Kavita i Komga biorą tytuł, serię i numer z `ComicInfo.xml` wewnątrz archiwum. Twa pisze tam,
gdy włączy się to w opcjach biblioteki; oba przełączniki są na początku wyłączone:

- „Zapisuj ComicInfo.xml w CBZ” zapisuje serię, numer i tytuł według nazwy w bibliotece, a ze źródeł
  scenariusz i rysunek. Wydawca, tłumacz, rok i język pochodzą tylko z jednego wydania: wybranego
  przez ciebie albo takiego, którego tytuł zgadza się z tytułem w pliku. Dane ze źródeł trafiają
  tylko w puste pola, pozostałe pola zostają bez zmian, a danych Comic Vine twa nie zapisuje wcale.
- „Zamieniaj CBR, CB7 i CBT na CBZ” przepisuje te same strony, bajt w bajt i w tej samej kolejności,
  do CBZ. Opis da się zapisać tylko w CBZ.

Dzieje się to przy wrzucaniu i w przeglądzie, a panel pokazuje, co plik mówi teraz i co będzie
mówił. Numer tomu trafia do pola `Volume` dla Kavity, a do `Number` dla Komgi, bo tak je czytają.
PDF, archiwa z hasłem i uszkodzone zostają bez zmian.

Dotychczasowy plik idzie do kosza biblioteki, a okno mówi wcześniej, ile miejsca to zajmie. Przy
kopiowaniu zostaje po prostu tam, skąd go skopiowano. Ctrl+Z przywraca plik bajt w bajt. Przerwana
operacja nie zostawia pliku w połowie i można ją dokończyć albo cofnąć.

W karcie (Alt+I) Enter na polu z ołówkiem zmienia je, a Ctrl+S zapisuje opis, także przy wyłączonym
przełączniku. Przed zamianą CBR, CB7 albo CBT na CBZ twa pyta, a na folderze serii pyta przed
zapisaniem wszystkich tomów. Karta zmienia sam opis; nazwę pliku poprawia przegląd.

## Opcje

F8 otwiera opcje. Z lewej drzewo części w grupach: Wygląd i język (wygląd: skórki i ikony, język),
Ekran (układy, panele i karty, klawisze), Pliki (kosz i usuwanie, otwieranie, dziennik, konsola),
Biblioteka (ta biblioteka, źródła, sito, dopisywanie, przegląd, czytanie dysku) i System (sieć).
Ctrl+F albo litera wpisana w drzewie szuka części po słowie; poniżej 100 kolumn drzewo pokazuje
same ikony. Z prawej część: co robi, jej ustawienia w ramkach i na dole jej klawisze. Strzałki
chodzą po wierszach i między ramkami, Spacja i Enter wybierają, ← → zmieniają wartość albo liczbę
(cyfry ją wpisują), Esc wraca do drzewa. „Same litery” w Wygląd → Ikony rysują wszystko znakami
ASCII, dla terminali bez Unicode. Każda zmiana działa od razu i jest zapisywana w `settings.json`
w folderze ustawień twa (`%APPDATA%\twa` na Windows, `~/.config/twa` gdzie indziej).

## Klawisze

| Klawisze | Polecenie |
|---|---|
| F10, Ctrl+P, F8 | menu, paleta, opcje |
| Tab, Shift+Tab, Alt+1 … Alt+9 | panele |
| Alt+T, Alt+W, Ctrl+PgDn, Ctrl+PgUp | karty |
| F9 | układ |
| Enter, Backspace, Alt+Left, Alt+Right, Ctrl+L | poruszanie się |
| Space, Shift+Up, Shift+Down, Ctrl+A, +, -, * | zaznaczanie |
| Ctrl+F, Alt+., Ctrl+R | filtr, pliki ukryte, odświeżenie |
| Ctrl+C, Ctrl+X, Ctrl+V, Alt+C, Alt+M | kopiuj, wytnij, wklej, kopiuj do, przenieś do |
| Del, Shift+Del, F2, Ctrl+N | kosz, usuwanie trwałe, zmiana nazwy, nowy folder |
| F7, Alt+Z, Ctrl+Z, Ctrl+Y | kolejka, dziennik, cofnij, ponów |
| Alt+V, Alt+I, Alt+O, Shift+Enter, Alt+H | podgląd, właściwości, otwórz w, otwórz za pomocą, historia |
| Alt+Y | sprawdź pliki w całości: sumy, uszkodzenia, głośność |
| Ctrl+B | w karcie właściwości: weź wartość z MusicBrainz |
| Ctrl+E | w karcie właściwości: MediaInfo, skopiowane albo zapisane (tekst, JSON) |
| Ctrl+D | w karcie dwóch plików: porównanie albo oba naraz |
| Alt+D, Ctrl+O | drzewo, konsola |
| Alt+B, Alt+U, Alt+L | nowa biblioteka, przegląd biblioteki, historia biblioteki |
| Ctrl+Q | wyjście |
