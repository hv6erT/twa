#include "talcite/bytes.hpp"
#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "twa/rewrite.hpp"
#include "twa/store.hpp"

#include <algorithm>
#include <exception>
#include <cstddef>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace twa {

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Value;

// Droga bez członów albo z członem pustym nie jest drogą. Pusty człon byłby kluczem `""`,
// który w JSON-ie wolno zapisać, ale w wykazie kropkowanym nie da się go odróżnić od pomyłki —
// więc odrzucamy go tam, gdzie wchodzi, a nie tam, gdzie boli.
bool proper(Store::Road road) {
    if (road.empty()) return false;

    for (const std::string_view one : road)
        if (one.empty()) return false;

    return true;
}

std::string spelled(Store::Road road) {
    std::string made;

    for (const std::string_view one : road) {
        if (!made.empty()) made += '.';

        made.append(one);
    }

    return made;
}

// Zejście po drodze. Pustka znaczy „nie ma", a nie „jest puste" — wołający ma je odróżnić.
// `json::member` sam oddaje `nullptr` na nie-obiekcie, więc zejście nie pyta o typ po drodze.
const Value* walked(const Value& from, Store::Road road) {
    if (!proper(road)) return nullptr;

    const Value* here = &from;

    for (const std::string_view one : road) {
        here = talcite::json::member(*here, one);

        if (here == nullptr) return nullptr;
    }

    return here;
}

// Usunięcie klucza wraz z gałęziami, które przez nie zostały puste. Oddaje prawdę, gdy `here` samo
// zrobiło się pustym obiektem — wtedy ten, kto woła, wie, że i jego wpis nie ma już czego trzymać.
// Bez tego `reset("log", "level")` zostawiałby w pliku `"log": {}`, a wykaz kluczy pokazywałby
// `log` jako ustawienie, którym ono nie jest.
bool cleared(Value& here, Store::Road road, std::size_t which) {
    Value* found = talcite::json::member(here, road[which]);

    if (found == nullptr) return false;

    if (which + 1 == road.size()) talcite::json::erase(here, road[which]);
    else if (cleared(*found, road, which + 1)) talcite::json::erase(here, road[which]);
    else return false;

    return here.object()->empty();
}

// Zejście w głąb dokumentu po liściach. Gałąź nie jest ustawieniem, więc nie wraca; pusty obiekt
// wraca, bo inaczej zniknąłby z wykazu, choć w pliku stoi.
void gathered(const Value& here, std::string road, std::vector<std::string>& into) {
    const talcite::json::Object* object = here.object();

    if (object == nullptr || object->empty()) {
        if (!road.empty()) into.push_back(std::move(road));

        return;
    }

    for (const talcite::json::Member& one : *object)
        gathered(one.value, road.empty() ? one.name : road + '.' + one.name, into);
}

// Nakładanie, nie zastępowanie — i **w głąb**, więc plik z jednym kluczem nie kasuje reszty
// gałęzi, w której ten klucz stoi. Obiekt na obiekt schodzi niżej; każda inna para kształtów to
// wygrana tego, co w pliku — plik pisze człowiek i obiekt tam, gdzie program trzyma napis, nie ma
// prawa wywrócić startu. Klucz nowy dla dokumentu staje na końcu obiektu, więc porządek pliku
// zostaje: nasza wartość go trzyma i to jest powód, dla którego `Object` nie jest mapą.
void overlaid(Value& into, const Value& given) {
    for (const talcite::json::Member& one : *given.object()) {
        Value& ours = talcite::json::insert(into, one.name);

        if (ours.object() != nullptr && one.value.object() != nullptr) overlaid(ours, one.value);
        else ours = one.value;
    }
}

// Tłumaczenie z wartości JSON na typ, o który pyta `get<…>`, i z powrotem. `nullopt` znaczy
// „to nie ten kształt" — dla warstwy górnej to ustąpienie dolnej, dla dolnej błąd programisty.
// Liczba całkowita z `real` idzie z obcięciem, jak dawniej z nlohmanna; wektor napisów z tablicy
// samych napisów, wektor map z tablicy obiektów o samych napisach — jeden obcy element psuje
// całość, bo połowa listy nie jest listą.
template <typename Wanted>
std::optional<Wanted> read(const Value& from);

template <>
std::optional<bool> read<bool>(const Value& from) {
    if (const bool* one = from.boolean(); one != nullptr) return *one;

    return std::nullopt;
}

template <>
std::optional<int> read<int>(const Value& from) {
    // Liczba spoza `int` to zły kształt, nie liczba do obcięcia: rzutowanie jej byłoby zachowaniem
    // niezdefiniowanym, a plik pisze człowiek — `1e10` wystarczy.
    constexpr double lowest = static_cast<double>(std::numeric_limits<int>::min());
    constexpr double beyond = static_cast<double>(std::numeric_limits<int>::max()) + 1.0;

    if (const std::optional<double> one = from.number(); one.has_value()) {
        if (!(*one >= lowest && *one < beyond)) return std::nullopt;

        return static_cast<int>(*one);
    }

    return std::nullopt;
}

template <>
std::optional<double> read<double>(const Value& from) {
    return from.number();
}

template <>
std::optional<std::string> read<std::string>(const Value& from) {
    if (const std::string* one = from.string(); one != nullptr) return *one;

    return std::nullopt;
}

template <>
std::optional<std::vector<std::string>> read<std::vector<std::string>>(const Value& from) {
    const talcite::json::Array* array = from.array();

    if (array == nullptr) return std::nullopt;

    std::vector<std::string> made;

    for (const Value& one : *array) {
        const std::string* text = one.string();

        if (text == nullptr) return std::nullopt;

        made.push_back(*text);
    }

    return made;
}

template <>
std::optional<std::vector<std::map<std::string, std::string>>>
read<std::vector<std::map<std::string, std::string>>>(const Value& from) {
    const talcite::json::Array* array = from.array();

    if (array == nullptr) return std::nullopt;

    std::vector<std::map<std::string, std::string>> made;

    for (const Value& one : *array) {
        const talcite::json::Object* object = one.object();

        if (object == nullptr) return std::nullopt;

        std::map<std::string, std::string> row;

        for (const talcite::json::Member& each : *object) {
            const std::string* text = each.value.string();

            if (text == nullptr) return std::nullopt;

            row[each.name] = *text;
        }

        made.push_back(std::move(row));
    }

    return made;
}

Value written(bool given) { return Value{given}; }

Value written(int given) { return Value{given}; }

Value written(double given) { return Value{given}; }

Value written(const std::string& given) { return Value{given}; }

Value written(const std::vector<std::string>& given) {
    talcite::json::Array made;

    for (const std::string& one : given) made.emplace_back(one);

    return Value{std::move(made)};
}

Value written(const std::vector<std::map<std::string, std::string>>& given) {
    talcite::json::Array made;

    for (const std::map<std::string, std::string>& row : given) {
        talcite::json::Object object;

        for (const auto& [name, text] : row) object.push_back(talcite::json::Member{name, Value{text}});

        made.emplace_back(std::move(object));
    }

    return Value{std::move(made)};
}

}

// `Store` to maszyneria pod `Settings` i `Lang`: **dwa dokumenty JSON i jeden plik**. Dolny trzyma
// to, co program przynosi ze sobą, górny to, co dołożył człowiek — i te dwa **nigdy się nie
// scalają**. Dopiero odczyt patrzy najpierw w górny, potem w dolny.
//
// Rozdział warstw nie jest wygodą, tylko warunkiem jednej reguły: **plik trzyma same odstępstwa**.
// Gdyby warstwy były scalone, nie dałoby się powiedzieć, czy `9418` w dokumencie postawił program,
// czy człowiek — a bez tego zapis musiałby wypisać wszystko i każda zmiana wartości domyślnej
// w nowej wersji programu nie doszłaby do nikogo, kto raz zapisał ustawienia. Stąd `changed()`
// i stąd `reset()` jako „zdejmij odstępstwo", a nie „wpisz domyślne".
//
// Dolna warstwa **nie ma pliku** — wchodzi tekstem przez `lay()`, bo jest wkompilowana
// (`Settings`) albo wczytana przez wołającego z pliku dołączonego do programu (`Lang`). Dlatego
// `Disk` jest jeden i celuje wyłącznie w warstwę użytkownika.
//
// Droga to człony, nie napis z kropkami: rozdzielanie napisu byłoby zgadywaniem, bo nazwa klucza
// miałaby wtedy zakazany znak, o którym nikt by nie wiedział. `Road` to widok na człony, nie ich
// właściciel — wołający trzyma tablicę na stosie, a my po niej tylko chodzimy. Kropki pojawiają
// się w dwóch miejscach i oba są do czytania, nie do zawracania: w `keys()` i w komunikatach.
//
// **Dokumenty mieszkają w `Store`, plik w `Store::Disk`.** Wszystko, co dotyka dysku, siedzi
// w podobiekcie — i nic poza tym tam nie siedzi. Podział jest ostry celowo: po jednej stronie
// rzeczy, które zawsze się udają, po drugiej te, które zależą od świata i dlatego **rzucają**.
//
// Dokumenty są wartościami `talcite::json`, a bajty na dysku i z dysku idą **szwem**: `Store`
// dostaje `codecs::Json` w konstruktorze i nie wie, kto parsuje. Bez dostawcy `read`,
// `write` i `lay` rzucają `Unbound` — jak `Nfo`. Nagłówek nie zna żadnej cudzej biblioteki, bo
// żadnej nie ma w programie: przejściówkę nlohmann linkuje `codecs.cpp`, jedyne miejsce, gdzie
// twa ją wybiera. Wartości typowane obsługują szablony poza linią, z jawnymi instancjacjami na
// dole pliku — lista typów, jakie `get`/`set` znają, jest tu, w jednym miejscu.
struct Store::Held {
    codecs::Json codec;
    Value plain{talcite::json::Object{}};
    Value mine{talcite::json::Object{}};
    Store::Disk disk;
    std::optional<talcite::Promise<void>> written;

    explicit Held(codecs::Json given) : codec(std::move(given)), disk(*this) {}
};

Store::Disk::Disk(Held& held) : held_(held) {}

// Przestawienie na inny plik. `Lang` robi tak przy zmianie języka — dokument zostaje, zmienia się
// tylko to, skąd przyjdzie następny odczyt. Zawartości to nie rusza: od czyszczenia jest `reset()`.
void Store::Disk::where(stdfs::path given) { where_ = std::move(given); }

// **Odczyt oddaje wartość, a niczego nie zmienia.** Pula czyta plik i dekoduje; gotową warstwę
// nakłada dopiero `take`, wołane tam, gdzie magazyn się czyta. Podmiana w puli byłaby wyścigiem:
// `Lang::get` oddaje referencje do środka magazynu i pętla mogłaby właśnie malować z taką w ręku.
// Wołający robi więc `read().here().then(…take…)` — `Settings::read` i `Lang::read` tak właśnie.
//
// **Odrzuca, gdy nie ma czego wczytać albo gdy z pliku nie da się zrobić dokumentu.** Brak pliku
// nie jest odpowiedzią — kto chce wiedzieć, czy plik jest, pyta `talcite::fs::kind` (tak robi
// `Settings::read`); kto nie pyta, ten dowiaduje się głośno.
// Zepsuty plik też odrzuca: wołający **musi** rozstrzygnąć, czy powiedzieć o tym użytkownikowi,
// zamiast dostać fałsz, który wolno zignorować — a był ignorowany, bo „nie ma pliku" i „plik jest
// do wyrzucenia" wyglądały tak samo.
//
// Treść, która nie jest obiektem, jest zepsuciem, a nie treścią: magazyn bez obiektu na wierzchu
// nie ma po czym chodzić, a `overlaid` obiektu wymaga. Zepsuty plik to `Refused` ze zdaniem
// przejściówki — z miejscem błędu; plik nie-obiekt to nasze zdanie.
talcite::Promise<Value> Store::Disk::read() const {
    const stdfs::path where = where_;
    const codecs::Json codec = held_.codec;

    return talcite::fs::read(where).then([where, codec](talcite::Bytes given) {
        Value made = codec.decoded(given);

        if (made.object() == nullptr)
            throw std::runtime_error{"The file is not a JSON object: " + talcite::fs::to_string(where) + "."};

        return made;
    });
}

// Warstwa z pliku **nakłada się** na górną, tak jak dawniej robił to odczyt — wołający, który chce
// zacząć od czysta, woła najpierw `reset()`.
void Store::Disk::take(const Value& layer) {
    if (layer.object() == nullptr) throw std::invalid_argument{"Store::Disk::take: the layer is not an object"};

    overlaid(held_.mine, layer);
}

// Zapis idzie przez `Rewrite`, tą samą drogą co zapis edytora: obok i przemianowanie, a wprost
// tylko wtedy, gdy przemianowanie zerwałoby drugą nazwę pliku albo zmieniło właściciela; za
// dowiązaniem symbolicznym idziemy do celu. Prawa nowego pliku zwężamy do właściciela **przed
// pierwszym bajtem** — w ustawieniach siedzą klucze do usług i ani plik obok, ani plik pod
// właściwą nazwą nie leży przez chwilę otwarty dla wszystkich.
//
// **Treść koduje się od razu**, na wątku wołającego: to migawka warstwy z chwili wołania, a zmiany
// po nim idą już do następnego zapisu. Dysk — katalog, plik, przemianowanie — to praca puli; błąd
// przychodzi odrzuceniem, a plik obok znika.
//
// Na dysk idzie **sama warstwa użytkownika**. Dolnej nie ma po co zapisywać — stoi w programie.
//
// **Zapisy idą po kolei**: każdy następny czeka na poprzedni, udany czy nie (`all_settled`), jak
// zapisy opisu biblioteki w `Panels::after_library_writes`. Dwa zamknięte szybko po sobie okna
// dawały dwa przemianowania na ten sam plik naraz; Linux to znosi, a Windows drugiemu odmawia
// („Cannot rename") i na ekranie stawał komunikat o błędzie zapisu ustawień. Kolejność zapisów
// to kolejność wołań, więc na dysku zostaje migawka najpóźniejsza.
//
// Odmowa kodera (napis, którego adapter nie przyjmie, koder niepodłączony) jest odmową obietnicy,
// nie wyjątkiem z wołania: wołający z okna czeka na obietnicę i pokazuje kłopot zapisu.
talcite::Promise<void> Store::Disk::write() const {
    talcite::Bytes made;

    try {
        made = held_.codec.encoded(held_.mine);
    } catch (...) {
        return talcite::Promise<void>{[why = std::current_exception()](auto, auto reject) { reject(why); }};
    }

    made.push_back(std::byte{'\n'});

    const Rewrite one{where_, Rewrite::Way::automatic, stdfs::perms::owner_read | stdfs::perms::owner_write};

    const stdfs::path folder = where_.parent_path();

    talcite::Promise<void> prior = held_.written.has_value()
                                       ? talcite::Promise<void>::all_settled(talcite::Promise<void>{*held_.written})
                                       : talcite::Promise<void>{[](auto resolve, auto) { resolve(); }};

    talcite::Promise<void> done = prior
                                      .then([folder] {
                                          return folder.empty()
                                                     ? talcite::Promise<void>{[](auto resolve, auto) { resolve(); }}
                                                     : talcite::fs::make_folder(folder);
                                      })
                                      .then([one] { return one.open(); })
                                      .then([one, made = std::move(made)] { return one.write(made); })
                                      .then([one] { return one.seal(); })
                                      .fail([one](const std::exception&) { one.drop(); });

    held_.written.emplace(done);

    return done;
}

Store::Store(stdfs::path where, codecs::Json codec)
    : kept_(std::make_unique<Held>(std::move(codec))) {
    kept_->disk.where(std::move(where));
}

Store::~Store() = default;

Store::Disk& Store::disk() { return kept_->disk; }

const Store::Disk& Store::disk() const { return kept_->disk; }

// Wpisanie warstwy dolnej. Tekst, a nie plik, bo to **program** ją podaje: `Settings` z napisu
// wkompilowanego, `Lang` z pliku dołączonego, który sam wczytał. Zepsuty tekst jest pomyłką
// programisty albo znakiem, że dołączony plik nie doszedł — jedno i drugie ma boleć od razu.
// Rzuca **nie ruszając dotychczasowej warstwy**, więc wołający, który chce ją najpierw wyczyścić,
// woła `lay("{}")` osobno i wie, co robi.
//
// Krzywy tekst to `Refused` przejściówki, tekst nie-obiekt to `invalid_argument` — oba są błędem
// programisty i oba bolą od razu.
void Store::lay(std::string_view given) {
    Value made = kept_->codec.decoded(talcite::bytes(given));

    if (made.object() == nullptr) throw std::invalid_argument{"A store holds an object."};

    kept_->plain = std::move(made);
}

// Odczyt typowany. Górna warstwa pierwsza, ale **tylko gdy da się z niej wziąć to, o co pytano**:
// plik pisze człowiek, więc może w nim stać napis tam, gdzie ma być liczba. Taki wpis nie ma prawa
// wywrócić programu przy starcie — ustępuje wartości dolnej, tak jakby go nie było. Milczy, bo
// o wadze błędu rozstrzyga okno ustawień, a nie odczyt.
//
// Klucza nie ma w warstwie dolnej — czyli nie ma go w programie. To **pomyłka programisty**, nie
// użytkownika, i ma boleć od razu, a nie oddać zero i udawać, że jest dobrze. Komunikat nazywa
// klucz, żeby dało się go dopisać, nie zgadując.
//
// Wartość dolna o złym kształcie też jest pomyłką programisty — `invalid_argument`, nie ciche
// zero: dawniej nlohmann rzucał tu swoim `type_error`, dziś mówimy to własnym zdaniem z drogą.
template <typename Wanted>
Wanted Store::taken(Road road, Reach reach) const {
    if (reach == Reach::whole)
        if (const Value* one = walked(kept_->mine, road); one != nullptr)
            if (std::optional<Wanted> made = read<Wanted>(*one); made.has_value()) return *std::move(made);

    const Value* one = walked(kept_->plain, road);

    if (one == nullptr) throw std::out_of_range{"No such entry: " + spelled(road) + "."};

    std::optional<Wanted> made = read<Wanted>(*one);

    if (!made.has_value()) throw std::invalid_argument{"Wrong shape of the entry: " + spelled(road) + "."};

    return *std::move(made);
}

// To samo, ale **bez kopii**. `Lang` sięga po napisy przy każdym budowaniu ekranu i oddawanie ich
// przez wartość byłoby kopiowaniem wszystkich etykiet programu na każde otwarcie okna. Wartość,
// która nie jest napisem, liczy się tu jak brak — a w warstwie dolnej jak zepsucie i rzuca.
const std::string& Store::text(Road road, Reach reach) const {
    if (reach == Reach::whole)
        if (const Value* one = walked(kept_->mine, road); one != nullptr && one->string() != nullptr)
            return *one->string();

    const Value* one = walked(kept_->plain, road);

    if (one == nullptr || one->string() == nullptr)
        throw std::out_of_range{"No such text: " + spelled(road) + "."};

    return *one->string();
}

// Zapis idzie **zawsze do górnej warstwy** — dolnej nie da się ruszyć i o to chodzi.
template <typename Given>
void Store::keep(Road road, const Given& given) {
    if (!proper(road)) throw std::invalid_argument{"The path is empty or has an empty part."};

    Value* here = &kept_->mine;

    for (const std::string_view one : road) {
        // Po drodze może stać wartość, a nie gałąź — wtedy wygrywa nowy kształt, bo to on wie,
        // czego chce. Inaczej `set("panel", "columns", …)` po tym, jak ktoś wsadził liczbę pod
        // `panel`, nie miałby dokąd wejść. Zamiana na obiekt jest tu, jawnie — `json::insert`
        // sam jej nie robi, bo w bibliotece byłaby zgadywaniem.
        if (here->object() == nullptr) *here = Value{talcite::json::Object{}};

        here = &talcite::json::insert(*here, std::string{one});
    }

    *here = written(given);
}

// Droga jako widok, nie jako człony: dla wołających, którzy trzymają adres w danych — węzeł
// ustawienia dostaje go wektorem i nie zna liczby członów w chwili pisania kodu. Te same
// prywatne wnętrza, co pod wersjami z kluczami.
void Store::reset(Road road) { shed(road); }

bool Store::has(Road road) const { return known(road); }

bool Store::changed(Road road) const { return stirred(road); }

void Store::shed(Road road) {
    if (!proper(road)) return;

    cleared(kept_->mine, road, 0);
}

void Store::reset() { kept_->mine = Value{talcite::json::Object{}}; }

bool Store::known(Road road) const {
    return walked(kept_->plain, road) != nullptr || walked(kept_->mine, road) != nullptr;
}

bool Store::stirred(Road road) const { return walked(kept_->mine, road) != nullptr; }

// Wszystkie klucze, jakie w obu warstwach stoją — po kolei, w głąb, **kropkami**. Wykaz jest do
// pokazania człowiekowi i do zrzutu, a nie do zawrócenia z powrotem do `get`. Wracają **same
// liście**, bo tylko one mają wartość; gałąź `panel` nie jest ustawieniem, a `panel.columns` jest.
// Pusty obiekt liczy się za liść, żeby nie znikał bez śladu.
//
// **Klucze cudze zostają.** Klucz, który ma plik, a którego nie zna program, to najpewniej
// ustawienie nowszej wersji twa i nie do nas należy jego kasowanie.
std::vector<std::string> Store::keys() const {
    std::vector<std::string> made;

    gathered(kept_->plain, {}, made);
    gathered(kept_->mine, {}, made);

    std::sort(made.begin(), made.end());

    made.erase(std::unique(made.begin(), made.end()), made.end());

    return made;
}

template bool Store::taken<bool>(Road, Reach) const;
template int Store::taken<int>(Road, Reach) const;
template double Store::taken<double>(Road, Reach) const;
template std::string Store::taken<std::string>(Road, Reach) const;
template std::vector<std::string> Store::taken<std::vector<std::string>>(Road, Reach) const;
template std::vector<std::map<std::string, std::string>>
Store::taken<std::vector<std::map<std::string, std::string>>>(Road, Reach) const;

template void Store::keep<bool>(Road, const bool&);
template void Store::keep<int>(Road, const int&);
template void Store::keep<double>(Road, const double&);
template void Store::keep<std::string>(Road, const std::string&);
template void Store::keep<std::vector<std::string>>(Road, const std::vector<std::string>&);
template void Store::keep<std::vector<std::map<std::string, std::string>>>(
    Road, const std::vector<std::map<std::string, std::string>>&);

}
