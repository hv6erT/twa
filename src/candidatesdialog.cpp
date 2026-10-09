#include "twa/candidatesdialog.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <exception>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/image.hpp"
#include "talcite/promise.hpp"
#include "talcite/row.hpp"
#include "talcite/span.hpp"
#include "talcite/table.hpp"
#include "twa/lang.hpp"
#include "twa/source.hpp"

#include "dialogs.hpp"
#include "pictures.hpp"
#include "promises.hpp"

// **Okno kandydatów** — wspólne dla okna planu i karty. U góry kandydaci z oceną, pod nimi szczegóły
// kandydata pod kursorem: reżyseria, czas, źródła z adresami i początek zarysu, a pod nimi pola szukania ręcznego (tytuł
// i rok, gdy są źródła). Szczegóły pobiera się **leniwie** — dopiero, gdy kursor stanie na kandydacie —
// i pamięta do zamknięcia okna, więc powrót kursora nie pyta źródła drugi raz. Okno tylko wybiera:
// `answer()` oddaje wybranego kandydata z listą, z której go wybrano (po szukaniu ręcznym to nowa
// lista), albo „żaden z nich"; puste — Anuluj.
//
// **Plakat na życzenie** (U2): P albo przycisk „Plakat" pobiera plakat kandydata pod kursorem,
// sprawdza go tak samo jak plakat do biblioteki (`proven`) i stawia miniaturę obok szczegółów. Nic
// nie idzie na dysk; okno pamięta plakaty do zamknięcia, więc powrót kursora pokazuje je od razu.
// Bez dekodera albo bez źródeł przycisku nie ma.
namespace twa::ui {

namespace {

constexpr int lettering = 40;
constexpr int yearly = 6;

// Szczegóły pod listą: tyle wierszy, żeby zmieścić reżyserię z czasem i dwa-trzy wiersze zarysu.
constexpr int described = 4;

// Miejsce na miniaturę plakatu: obraz bierze z niego tyle, ile pozwala jego kształt. Przy plakacie
// szczegóły rosną do jego wysokości.
constexpr talcite::ui::Size thumbnail{16, 10};

std::string percent(double score) { return std::to_string(std::lround(score * 100.0)) + "%"; }

std::string original_of(const shelf::Candidate& one) {
    const std::string* original = one.card.description.get<std::string>(shelf::Trait::original);

    return original != nullptr && *original != one.card.identity.title ? *original : std::string{};
}

std::string year_of(const shelf::Candidate& one) {
    return one.card.identity.years.from ? std::to_string(*one.card.identity.years.from) : std::string{};
}

// Klucz kandydata w pamięci szczegółów — ten sam kształt co w pamięci dopasowania.
std::string keyed(const shelf::Candidate& one) { return one.source + ":" + one.id; }

// Szczegóły jednym tekstem: reżyseria i czas w pierwszym wierszu, pod nim źródła z adresami, a pod nimi
// zarys (albo fabuła). Źródła stoją przed zarysem, bo zarys bywa dłuższy niż miejsce pod listą.
std::string told(const shelf::Candidate& one, const shelf::Search& search, const Lang& said) {
    const shelf::Card& card = one.card;

    std::string head;

    if (const auto* directors = card.description.get<std::vector<std::string>>(shelf::Trait::director);
        directors != nullptr && !directors->empty()) {
        std::string names;

        for (const std::string& one : *directors) names += (names.empty() ? "" : ", ") + one;

        head = filled(said.get("candidates", "directed"), {names});
    }

    if (const auto* runtime = card.description.get<std::chrono::minutes>(shelf::Trait::runtime)) {
        if (!head.empty()) head += "  ·  ";

        head += filled(said.get("candidates", "minutes"), {std::to_string(runtime->count())});
    }

    std::string story;

    if (const auto* outline = card.description.get<std::string>(shelf::Trait::outline); outline != nullptr && !outline->empty())
        story = *outline;
    else if (const auto* plot = card.description.get<std::string>(shelf::Trait::plot))
        story = *plot;

    std::string made = head;

    for (const std::string& line : {credited(shelf::origins(search, one), said), story}) {
        if (line.empty()) continue;

        if (!made.empty()) made += "\n";

        made += line;
    }

    return made;
}

std::shared_ptr<talcite::ui::Button> buttoned_as(talcite::ui::Form& form, const Lang& said, const char* key) {
    const std::shared_ptr<talcite::ui::Button> made = form.buttons().add(said.get("candidates", key, "text"));

    std::size_t at = 0;

    const std::string& letter = said.get("candidates", key, "key");

    if (!letter.empty()) made->keys().add(talcite::ui::Key{talcite::utf8::decode(letter, at)});

    return made;
}

}

struct CandidatesDialog::Held {
    shelf::Search search;
    std::vector<shelf::Ranked> candidates;

    std::shared_ptr<talcite::ui::Field> title;
    std::shared_ptr<talcite::ui::Field> year;
    std::shared_ptr<talcite::ui::Table> table;
    std::shared_ptr<talcite::ui::Span> detail;
    std::shared_ptr<talcite::ui::Span> status;
    std::shared_ptr<talcite::ui::Button> pick;

    talcite::Seam<talcite::ImageProvider> images;
    std::shared_ptr<talcite::ui::Image> poster;
    std::map<std::string, talcite::Figure> posters;
    std::optional<std::string> posting;
    std::optional<talcite::Promise<void>> picturing;

    std::map<std::string, shelf::Candidate> details;
    std::optional<std::string> fetching;
    std::optional<talcite::Promise<void>> detailing;
    std::optional<talcite::Promise<void>> seeking;

    std::optional<Answer> answer;

    // Lista od nowa — przy otwarciu i po szukaniu ręcznym.
    void listed() {
        const auto rows = std::make_shared<std::vector<talcite::ui::TableRow>>();

        for (const shelf::Ranked& one : candidates)
            rows->push_back(talcite::ui::TableRow{talcite::ui::TableCell{one.candidate.card.identity.title, {}},
                                                  talcite::ui::TableCell{original_of(one.candidate), {}},
                                                  talcite::ui::TableCell{year_of(one.candidate), {}},
                                                  talcite::ui::TableCell{percent(one.score), {}}});

        const std::shared_ptr<const std::vector<talcite::ui::TableRow>> all = rows;

        table->source(
            [all](std::size_t from, std::size_t most) {
                std::vector<talcite::ui::TableRow> made;

                for (std::size_t at = from; at < all->size() && made.size() < most; ++at) made.push_back((*all)[at]);

                return made;
            },
            all->size());

        if (!all->empty()) table->which(0);

        pick->enabled(!candidates.empty());
        status->text(candidates.empty() ? Lang::instance().get("candidates", "empty") : std::string{" "});
    }

    // Miniatura kandydata pod kursorem, gdy okno ją już ma; inaczej miejsce znika.
    void pictured() {
        const std::optional<std::size_t> at = current();

        if (const auto found = at ? posters.find(keyed(candidates[*at].candidate)) : posters.end();
            found != posters.end())
            poster->hold(found->second);
        else
            poster->clear();
    }

    [[nodiscard]] std::optional<std::size_t> current() const {
        const std::optional<std::size_t> at = table->which();

        if (!at || *at >= candidates.size()) return std::nullopt;

        return at;
    }
};

CandidatesDialog::CandidatesDialog(shelf::Identity wanted, std::vector<shelf::Ranked> candidates, shelf::Search search,
                                   talcite::Seam<talcite::ImageProvider> images)
    : talcite::ui::Form(filled(Lang::instance().get("candidates", "title"), {wanted.title})),
      kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.search = std::move(search);
    kept.candidates = std::move(candidates);
    kept.images = std::move(images);

    const bool searchable = !kept.search.sources.empty();
    const bool picturable = searchable && kept.images.bound();

    kept.title = std::make_shared<talcite::ui::Field>(lettering, wanted.title);
    kept.year = std::make_shared<talcite::ui::Field>(yearly, wanted.years.from ? std::to_string(*wanted.years.from) : std::string{});

    kept.table = std::make_shared<talcite::ui::Table>(talcite::ui::TableShape{true, true});
    kept.table->columns({talcite::ui::TableColumn{said.get("candidates", "named"), 0, talcite::ui::Justify::left},
                         talcite::ui::TableColumn{said.get("candidates", "original"), 24, talcite::ui::Justify::left},
                         talcite::ui::TableColumn{said.get("candidates", "released"), 6, talcite::ui::Justify::right},
                         talcite::ui::TableColumn{said.get("candidates", "match"), 6, talcite::ui::Justify::right}});

    const auto listing = std::make_shared<talcite::ui::Box>([](talcite::ui::Size room) {
        return talcite::ui::Size{std::min(room.wide, 76), std::clamp(room.high - described - 4, 3, 10)};
    });

    listing->children().add(kept.table);
    body()->children().add(listing);

    kept.detail = std::make_shared<talcite::ui::Span>(std::string{" "});
    kept.detail->wrapped(true);

    kept.poster = std::make_shared<talcite::ui::Image>();
    kept.poster->role("twa.image");

    const std::weak_ptr<talcite::ui::Image> shown = kept.poster;

    // Miniatura zajmuje miejsce tylko wtedy, gdy ją widać — pusty obraz nie chce nic; szczegóły
    // dostają resztę wiersza.
    const auto framed = std::make_shared<talcite::ui::Box>([shown](talcite::ui::Size room) {
        const auto image = shown.lock();

        if (!image) return talcite::ui::Size{};

        return image->wants({std::min(thumbnail.wide, room.wide), std::min(thumbnail.high, room.high)});
    });

    framed->children().add(kept.poster);

    const auto beside = std::make_shared<talcite::ui::Row>(1);

    beside->children().add(framed);
    beside->children().add(kept.detail);

    const auto telling = std::make_shared<talcite::ui::Box>([shown](talcite::ui::Size room) {
        const auto image = shown.lock();
        const int high = image && image->held() ? thumbnail.high : described;

        return talcite::ui::Size{std::min(room.wide, 76), std::min(high, room.high)};
    });

    telling->children().add(beside);
    body()->children().add(telling);

    // Szukanie ręczne pod listą: ognisko przy otwarciu bierze lista, bo po to okno się otwiera.
    if (searchable) {
        const auto row = std::make_shared<talcite::ui::Row>(1);

        row->children().add(std::make_shared<talcite::ui::Span>(said.get("candidates", "wanted")));
        row->children().add(kept.title);
        row->children().add(std::make_shared<talcite::ui::Span>(said.get("candidates", "year")));
        row->children().add(kept.year);

        body()->children().add(row);
    }

    kept.status = std::make_shared<talcite::ui::Span>(std::string{" "});
    kept.status->role("twa.hint");
    body()->children().add(kept.status);

    kept.pick = buttoned_as(*this, said, "pick");

    const auto none = buttoned_as(*this, said, "none");

    std::shared_ptr<talcite::ui::Button> seek;

    if (searchable) seek = buttoned_as(*this, said, "search");

    std::shared_ptr<talcite::ui::Button> pictured;

    if (picturable) pictured = buttoned_as(*this, said, "poster");

    const auto cancel = buttons().add(said.get("dialog", "cancel", "text"));

    if (std::size_t at = 0; !said.get("dialog", "cancel", "key").empty())
        cancel->keys().add(talcite::ui::Key{talcite::utf8::decode(said.get("dialog", "cancel", "key"), at)});

    kept.pick->primary(true);

    kept.listed();

    // Szczegóły za kursorem: z pamięci okna od razu, a bez niej — pytanie do źródła kandydata. Wynik
    // wchodzi, jeśli kursor wciąż na nim stoi; inaczej czeka w pamięci na powrót kursora.
    const auto followed = [this] {
        Held& mine = *kept_;
        const Lang& words = Lang::instance();

        mine.pictured();

        const std::optional<std::size_t> at = mine.current();

        if (!at) {
            mine.detail->text(" ");

            return;
        }

        const shelf::Candidate& one = mine.candidates[*at].candidate;
        const std::string key = keyed(one);

        if (const auto found = mine.details.find(key); found != mine.details.end()) {
            mine.detail->text(told(found->second, mine.search, words));

            return;
        }

        if (mine.search.sources.empty()) {
            mine.detail->text(" ");

            return;
        }

        if (mine.fetching == key) return;

        mine.detail->text(words.get("candidates", "fetching"));
        mine.fetching = key;

        mine.detailing.emplace(shelf::detailed(mine.search, one)
                                   .here()
                                   .then([this, key](shelf::Candidate got) {
                                       Held& self = *kept_;

                                       self.details[key] = std::move(got);
                                       self.fetching.reset();

                                       if (const std::optional<std::size_t> now = self.current();
                                           now && keyed(self.candidates[*now].candidate) == key)
                                           self.detail->text(told(self.details[key], self.search, Lang::instance()));
                                   })
                                   .fail([this, key](const std::exception& why) {
                                       if (cancelled(why)) return;

                                       Held& self = *kept_;

                                       self.fetching.reset();

                                       if (const std::optional<std::size_t> now = self.current();
                                           now && keyed(self.candidates[*now].candidate) == key)
                                           self.detail->text(troubled(why, Lang::instance()));
                                   }));

        mine.detailing->start();
    };

    followed();

    (void)kept.table->on<talcite::ui::ScrollEvent>([followed](talcite::ui::ScrollEvent&) {
        followed();

        return false;
    });

    const auto picked = [this] {
        Held& mine = *kept_;

        const std::optional<std::size_t> at = mine.current();

        if (!at) return;

        Answer made;

        made.kind = Answer::Kind::picked;
        made.candidates = mine.candidates;
        made.chosen = *at;

        if (const auto found = mine.details.find(keyed(mine.candidates[*at].candidate)); found != mine.details.end())
            made.detail = found->second;

        mine.answer = std::move(made);

        const auto held = shared_from_this();

        close();
    };

    (void)kept.table->on<talcite::ui::KeyEvent>([picked](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::enter) return false;

        picked();

        return true;
    });

    (void)kept.pick->on<talcite::ui::PickEvent>([picked](talcite::ui::PickEvent&) {
        picked();

        return true;
    });

    (void)none->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        Answer made;

        made.kind = Answer::Kind::none;
        made.candidates = kept_->candidates;

        kept_->answer = std::move(made);

        const auto held = shared_from_this();

        close();

        return true;
    });

    // Szukanie ręczne: tytuł i rok z pól, rodzaj z tego, czego szukano na początku. Rok, który nie
    // jest liczbą, zatrzymuje szukanie zdaniem; pusty to brak roku.
    const auto sought = [this, kind = wanted.kind, followed] {
        Held& mine = *kept_;
        const Lang& words = Lang::instance();

        shelf::Identity asked;

        asked.kind = kind;
        asked.title = mine.title->text();

        if (const std::string& text = mine.year->text(); !text.empty()) {
            int year = 0;

            const auto [end, why] = std::from_chars(text.data(), text.data() + text.size(), year);

            if (why != std::errc{} || end != text.data() + text.size()) {
                mine.status->text(words.get("candidates", "badyear"));

                return;
            }

            asked.years.from = year;
        }

        mine.status->text(words.get("candidates", "searching"));

        mine.seeking.emplace(shelf::sought(mine.search, asked)
                                 .here()
                                 .then([this, followed](std::vector<shelf::Ranked> found) {
                                     Held& self = *kept_;

                                     self.candidates = std::move(found);
                                     self.fetching.reset();
                                     self.detailing.reset();
                                     self.listed();

                                     followed();
                                 })
                                 .fail([this](const std::exception& why) {
                                     if (cancelled(why)) return;

                                     kept_->status->text(troubled(why, Lang::instance()));
                                 }));

        mine.seeking->start();
    };

    if (seek)
        (void)seek->on<talcite::ui::PickEvent>([sought](talcite::ui::PickEvent&) {
            sought();

            return true;
        });

    // Enter w polu szukania szuka; pola stoją w oknie tylko wtedy, gdy są źródła.
    (void)on<talcite::ui::SubmitEvent>([sought](talcite::ui::SubmitEvent&) {
        sought();

        return true;
    });

    // Plakat kandydata pod kursorem (albo okładka albumu, L12d): z pamięci okna od razu, inaczej
    // z jego źródła albo ze źródła, które ma obraz dla jego karty. Bajty sprawdza i dekoduje pula;
    // wynik wchodzi do pamięci zawsze, a na ekran — gdy kursor wciąż stoi na nim.
    const auto fetched = [this] {
        Held& mine = *kept_;

        const std::optional<std::size_t> at = mine.current();

        if (!at || !shelf::picturable(mine.search, mine.candidates[*at].candidate)) {
            mine.status->text(Lang::instance().get("candidates", "posterless"));

            return;
        }

        const shelf::Candidate& one = mine.candidates[*at].candidate;
        const std::string key = keyed(one);

        if (mine.posters.contains(key) || mine.posting == key) return;

        mine.status->text(Lang::instance().get("candidates", "posting"));
        mine.posting = key;

        const talcite::Seam<talcite::ImageProvider> images = mine.images;

        mine.picturing.emplace(shelf::posted(mine.search, one)
                                   .then([images](talcite::Bytes got) {
                                       (void)shelf::proven(got, images);

                                       return talcite::figured(std::move(got), images);
                                   })
                                   .here()
                                   .then([this, key](talcite::Figure figure) {
                                       Held& self = *kept_;

                                       self.posters.emplace(key, std::move(figure));
                                       self.posting.reset();
                                       self.status->text(" ");
                                       self.pictured();
                                   })
                                   .fail([this](const std::exception& why) {
                                       if (cancelled(why)) return;

                                       Held& self = *kept_;

                                       self.posting.reset();

                                       // Kłopot ze źródłem — także uścisk TLS z powodem — mówi się jak przy
                                       // szczegółach; plik, który przyszedł, ale nie przeszedł sprawdzenia,
                                       // ma swoje zdanie.
                                       self.status->text(dynamic_cast<const shelf::SourceTrouble*>(&why) != nullptr ||
                                                                 shelf::insecure(why) != nullptr
                                                             ? troubled(why, Lang::instance())
                                                             : Lang::instance().get("candidates", "unpictured"));
                                   }));

        mine.picturing->start();
    };

    if (pictured) {
        (void)pictured->on<talcite::ui::PickEvent>([fetched](talcite::ui::PickEvent&) {
            fetched();

            return true;
        });
    }

    (void)cancel->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        close();

        return true;
    });

    escapable(*this);
    helpful(*this, "candidates");
}

CandidatesDialog::~CandidatesDialog() = default;

std::optional<CandidatesDialog::Answer> CandidatesDialog::answer() const { return kept_->answer; }

}
