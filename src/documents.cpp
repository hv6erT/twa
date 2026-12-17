#include "documents.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <system_error>
#include <utility>

#include "tal/event.hpp"
#include "tal/key.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "said.hpp"

namespace twa {

namespace {

// The zoom of the pages in per cents, step by step as `tal::Leaves` takes them: the page that
// fits, then 1.25, 1.5, 2, 3 and 4 times it.
constexpr std::array<int, 6> zoomed{100, 125, 150, 200, 300, 400};

}

// What `file`, of `size` bytes, holds, read where it is asked.
FileReader::FileReader(tal::fs::File file, std::uint64_t size) : file_(std::move(file)), size_(size) {}

// How many bytes the file holds.
tal::Task<std::uint64_t> FileReader::size() { co_return size_; }

// At most `much` bytes from `at`.
tal::Task<tal::Bytes> FileReader::read(std::uint64_t at, std::size_t much) {
    tal::Task<tal::Bytes> reading = file_.read(at, much);

    co_return co_await std::move(reading);
}

// A pager of the text `text`, which lights what was found.
PagesText::PagesText(std::shared_ptr<tal::Text> text) : Pager(std::move(text)) {}

// Lights the stretches `all` and brings `here` into the view.
void PagesText::light(std::vector<tal::Range> all, std::optional<tal::Range> here) {
    light_stretches(std::move(all));

    if (here) show(here->from);
}

// A document read through `from`, in the class "document": its pages drawn by `renderer`
// (`tal::Leaves`), or, where no engine draws them, the text of its pages under the line that says
// why; under it the page shown of how many (and the zoom of drawn pages) and the keys. Ctrl+G asks
// for a page to go to, Ctrl+F for words to find: they are sought as they are typed in the text of
// every page, the text version lit where they are, Enter going to the next place, Shift+Enter to
// the one before, Esc giving up the question. A document that cannot be read says why.
DocumentView::DocumentView(std::shared_ptr<tal::meta::Reader> from, std::shared_ptr<tal::docs::Renderer> renderer)
    : from_(std::move(from)), renderer_(std::move(renderer)) {
    add_class("document");
    reason_ = &children().add<tal::Label>();
    reason_->wrap = true;
    reason_->add_class("hint");
    body_ = &children().add<tal::Column>();
    body_->set_share(tal::Share{1, 0});
    foot_ = &children().add<tal::Label>(said::documents::reading());
    keys_ = &children().add<tal::Label>();
    keys_->add_class("hint");
    hooks_.add(on<tal::KeyEvent>([this](tal::KeyEvent& what) { answer_key(what); }));
    reads_.run(open());
}

// Its reading, and a foot waiting to be said, end with it.
DocumentView::~DocumentView() {
    reads_.cancel();
    feet_.cancel();
}

// The page shown: of the drawn pages, the one in the view; of the text, the one whose text the top
// line belongs to.
std::size_t DocumentView::page() const {
    if (leaves_ != nullptr) return leaves_->page();

    if (text_ == nullptr || starts_.empty()) return 0;

    const std::size_t top = text_->first();
    std::size_t made = 0;

    for (std::size_t at = 0; at < starts_.size(); ++at)
        if (starts_[at] <= top) made = at;

    return made;
}

// How many pages the document has.
std::size_t DocumentView::pages() const { return pages_; }

// The focus goes to what shows the document, or to the question asked.
void DocumentView::focus_in() {
    if (field_ != nullptr) field_->focus();
    else if (leaves_ != nullptr) leaves_->focus();
    else if (text_ != nullptr) text_->focus();
}

// Opens the document: its pages drawn when the renderer opens it; when it refuses for want of an
// engine, the text of its pages, read one by one and added as they come; a document that cannot
// be read either says why in place of it.
tal::Task<void> DocumentView::open() {
    std::shared_ptr<tal::docs::Document> document;
    std::string refused;
    std::string failed;

    try {
        tal::Task<std::shared_ptr<tal::docs::Document>> opening = renderer_->opened(from_, {});

        document = co_await std::move(opening);
    } catch (const tal::Trouble& why) {
        if (why.kind() == tal::Kind::unsupported) refused = why.what();
        else failed = why.what();
    }

    if (document) {
        const bool focused = this->focused();

        pages_ = document->pages().size();
        document_ = document;
        leaves_ = &body_->children().add<tal::Leaves>(std::move(document));
        leaves_->set_share(tal::Share{1, 0});
        shown_.add(leaves_->on<tal::Turned>([this](tal::Turned&) { show_foot(); }));
        shown_.add(leaves_->on<tal::Changed>([this](tal::Changed& what) {
            if (what.of(leaves_->zoom)) show_foot();
        }));
        keys_->text = said::documents::keys_pages();
        ready_ = true;
        show_foot();

        if (focused) leaves_->focus();

        co_return;
    }

    std::shared_ptr<tal::docs::Prose> prose;

    if (failed.empty()) {
        try {
            tal::Task<std::shared_ptr<tal::docs::Prose>> reading = tal::docs::prose(from_);

            prose = co_await std::move(reading);
        } catch (const tal::Trouble& why) {
            failed = why.what();
        }
    }

    if (!prose) {
        body_->children().add<tal::Label>(said::documents::unread(failed)).add_class("note");
        foot_->text = std::string{};
        ready_ = true;

        co_return;
    }

    auto text = std::make_shared<tal::Text>();

    written_ = text;
    reason_->text = said::documents::as_text(refused);
    pages_ = prose->pages();
    text_ = &body_->children().add<PagesText>(text);
    text_->set_share(tal::Share{1, 0});
    text_->wrap = true;
    shown_.add(text_->on<tal::Scrolled>([this](tal::Scrolled&) {
        feet_.cancel();
        feet_.run(show_foot_soon());
    }));
    keys_->text = said::documents::keys_text();
    show_foot();

    for (std::size_t which = 0; which < pages_; ++which) {
        tal::docs::Plain page;
        std::string trouble;

        try {
            tal::Task<tal::docs::Plain> reading = prose->page(which);

            page = co_await std::move(reading);
        } catch (const tal::Trouble& why) {
            trouble = why.what();
        }

        std::string piece = trouble.empty() ? tal::written(page).text : said::documents::page_unread(std::to_string(which + 1), trouble);
        const std::size_t last = text->lines() - 1;
        const bool first = last == 0 && text->line(0).empty();

        starts_.push_back(first ? 0 : last + 2);
        (void)text->insert(tal::Place{last, text->line(last).size()}, first ? piece : "\n\n" + piece);
        words_.push_back(std::move(piece));
        show_foot();
    }

    ready_ = true;

    if (asking_ == Asking::words) seek();
}

// The text of every page, for finding words in drawn pages: read once, then the words asked are
// sought again. The letters the renderer gives come with where they stand, so what is found can
// be lit; a renderer that gives none leaves the text of the pages as tal reads it, without places.
// A page whose letters cannot be read has no text.
tal::Task<void> DocumentView::read_words() {
    bool lettered = true;

    for (std::size_t which = 0; lettered && which < pages_; ++which) {
        std::vector<tal::docs::Letter> got;

        try {
            tal::Task<std::vector<tal::docs::Letter>> reading = document_->letters(which);

            got = co_await std::move(reading);
        } catch (const tal::Trouble& why) {
            lettered = why.kind() != tal::Kind::unsupported;
        }

        if (!lettered) break;

        std::string piece;
        std::vector<std::size_t> starts;

        for (const tal::docs::Letter& one : got) {
            starts.push_back(piece.size());
            tal::text::append_utf8(piece, one.code);
        }

        words_.push_back(std::move(piece));
        letter_starts_.push_back(std::move(starts));
        letters_.push_back(std::move(got));

        if (asking_ == Asking::words) seek(true);
    }

    if (lettered) co_return;

    words_.clear();
    letters_.clear();
    letter_starts_.clear();

    std::shared_ptr<tal::docs::Prose> prose;

    try {
        tal::Task<std::shared_ptr<tal::docs::Prose>> reading = tal::docs::prose(from_);

        prose = co_await std::move(reading);
    } catch (const tal::Trouble&) {
    }

    for (std::size_t which = 0; prose && which < prose->pages(); ++which) {
        std::string piece;

        try {
            tal::Task<tal::docs::Plain> reading = prose->page(which);

            piece = tal::written(co_await std::move(reading)).text;
        } catch (const tal::Trouble&) {
        }

        words_.push_back(std::move(piece));
    }

    if (asking_ == Asking::words) seek();
}

// The keys before those of the pages: Ctrl+G and Ctrl+F ask; in the field of a question Enter takes
// the page or goes to the next place found, Shift+Enter to the one before, Esc gives up.
void DocumentView::answer_key(tal::KeyEvent& what) {
    if (what.key == tal::Key{U'g', tal::Mods{.ctrl = true}} || what.key == tal::Key{U'f', tal::Mods{.ctrl = true}}) {
        what.take();
        ask(what.key.letter() == U'g' ? Asking::page : Asking::words);

        return;
    }

    if (field_ == nullptr || &what.target() != field_) return;

    if (what.key == tal::Key{tal::Code::enter}) {
        what.take();
        take_answer();
    } else if (what.key == tal::Key{tal::Code::enter, tal::Mods{.shift = true}} && asking_ == Asking::words) {
        what.take();
        step_found(true);
    } else if (what.key == tal::Key{tal::Code::escape}) {
        what.take();
        ask(Asking::none);
    }
}

// Asks `what` (a page, words) in a field over the foot, its focus there once it is laid out; none
// takes the question away, the focus back on the document. Words keep what was sought last.
void DocumentView::ask(Asking what) {
    if (ask_ != nullptr) {
        gone_ = children().remove(*ask_);
        ask_ = nullptr;
        field_ = nullptr;
        asking_ = Asking::none;
    }

    if (what == Asking::none) {
        if (text_ != nullptr) text_->light({}, std::nullopt);

        if (leaves_ != nullptr) leaves_->set_lights({});

        show_foot();
        focus_in();

        return;
    }

    std::size_t at = 0;

    for (tal::Node& one : children()) {
        if (&one == foot_) break;

        ++at;
    }

    auto row = std::make_shared<tal::Row>(1);

    ask_ = row.get();
    asking_ = what;
    ask_label_ = &ask_->children().add<tal::Label>(what == Asking::page ? said::documents::ask_page() : said::documents::ask_words());
    field_ = &ask_->children().add<tal::Field>();
    field_->set_share(tal::Share{1, 0});

    if (what == Asking::words) field_->text = sought_;

    (void)children().insert(at, row);
    focusing_ = true;
    shown_.add(field_->on<tal::Arranged>([this](tal::Arranged&) {
        if (field_ == nullptr || !focusing_ || !field_->focusable()) return;

        focusing_ = false;
        field_->focus();
    }));
    shown_.add(field_->on<tal::Changed>([this](tal::Changed& changed) {
        if (field_ != nullptr && asking_ == Asking::words && changed.of(field_->text)) seek();
    }));

    if (what == Asking::words && !wording_ && leaves_ != nullptr) {
        wording_ = true;
        reads_.run(read_words());
    }

    if (what == Asking::words) seek();

    show_foot();
}

// The answer given: a page number goes to that page (the first or the last for one beyond them)
// and the question goes; words go to the next place found.
void DocumentView::take_answer() {
    if (asking_ == Asking::words) {
        step_found(false);

        return;
    }

    const std::string text = *field_->text;
    std::size_t number = 0;
    const auto [end, fault] = std::from_chars(text.data(), text.data() + text.size(), number);

    if (fault == std::errc{} && end == text.data() + text.size() && pages_ > 0) go_to_page(std::clamp<std::size_t>(number, 1, pages_) - 1);

    ask(Asking::none);
}

// Seeks the words of the field, case aside, in the text of every page: in the text version each
// place lit, in drawn pages each place in the text of its page (its bytes there), lit where its
// letters stand when the renderer told it; the first place from the page shown on becomes the
// current one. When `keeping`, as the text of more pages comes, the current place stays where it
// is and the view does not move.
void DocumentView::seek(bool keeping) {
    // Where the current place stood, its page and range: all it takes to find it again.
    struct Stood {
        std::size_t page;
        tal::Range range;
    };

    const std::optional<Stood> was = finding_ ? std::optional<Stood>{Stood{findings_[*finding_].page, findings_[*finding_].range}} : std::nullopt;

    sought_ = field_ != nullptr ? *field_->text : sought_;
    findings_.clear();
    finding_.reset();

    if (!sought_.empty()) {
        const tal::Comb comb{sought_, tal::Sift{}};

        if (comb.ready() && text_ != nullptr) {
            const std::shared_ptr<tal::Text>& text = written_;

            for (std::size_t line = 0; line < text->lines(); ++line)
                for (const tal::Hit& hit : comb.all(text->line(line))) {
                    std::size_t page = 0;

                    for (std::size_t at = 0; at < starts_.size(); ++at)
                        if (starts_[at] <= line) page = at;

                    findings_.push_back(Finding{page, tal::Range{tal::Place{line, hit.from}, tal::Place{line, hit.upto}}, {}});
                }
        } else if (comb.ready()) {
            for (std::size_t page = 0; page < words_.size(); ++page)
                for (const tal::Hit& hit : comb.all(words_[page]))
                    findings_.push_back(Finding{page, tal::Range{tal::Place{0, hit.from}, tal::Place{0, hit.upto}}, boxed(page, hit)});
        }
    }

    if (keeping && was) {
        for (std::size_t at = 0; at < findings_.size() && !finding_; ++at)
            if (findings_[at].page == was->page && findings_[at].range == was->range) finding_ = at;

        if (finding_) {
            if (leaves_ != nullptr) light_found();

            show_foot();

            return;
        }
    }

    const std::size_t from = page();

    for (std::size_t at = 0; at < findings_.size() && !finding_; ++at)
        if (findings_[at].page >= from) finding_ = at;

    if (!finding_ && !findings_.empty()) finding_ = 0;

    step_found(false, true);
}

// Goes to the next place found (the one before, `back`), round from the end to the start; `staying`
// shows the current one again.
void DocumentView::step_found(bool back, bool staying) {
    if (!findings_.empty() && !staying) finding_ = back ? (*finding_ + findings_.size() - 1) % findings_.size() : (*finding_ + 1) % findings_.size();

    if (text_ != nullptr) {
        std::vector<tal::Range> all;

        for (const Finding& one : findings_) all.push_back(one.range);

        text_->light(std::move(all), finding_ ? std::optional<tal::Range>{findings_[*finding_].range} : std::nullopt);
    } else if (leaves_ != nullptr) {
        if (finding_) leaves_->set_page(findings_[*finding_].page);

        light_found();
    }

    show_foot();
}

// Goes to the page `which`.
void DocumentView::go_to_page(std::size_t which) {
    if (leaves_ != nullptr) leaves_->set_page(which);
    else if (text_ != nullptr && which < starts_.size()) text_->set_first(starts_[which]);

    show_foot();
}

// The foot: the page shown of how many, the zoom of drawn pages or that it is text, and while words
// are sought the place found of how many, or that there is none.
void DocumentView::show_foot() {
    if (pages_ == 0 && !ready_) return;

    std::string made = said::documents::page(std::to_string(page() + 1), std::to_string(pages_));

    if (leaves_ != nullptr) made += " · " + said::documents::zoom(std::to_string(zoomed[std::min<std::size_t>(*leaves_->zoom, zoomed.size() - 1)]));
    else made += " · " + said::documents::text();

    if (asking_ == Asking::words && !sought_.empty())
        made += " · " + (finding_ ? said::documents::found(std::to_string(*finding_ + 1), std::to_string(findings_.size())) : said::documents::none());

    if (asking_ == Asking::words) made += " · " + said::documents::find_keys();

    foot_->text = made;
}

// The foot as the text stands, once the turn that moved it is over: the text tells `Scrolled` while
// it is laid out too, when nothing may change yet.
tal::Task<void> DocumentView::show_foot_soon() {
    co_await tal::after(std::chrono::milliseconds{0});

    show_foot();
}

// Where the place `hit` in the text of the drawn page `page` stands: the boxes of its letters,
// those on one line joined into one; none where the renderer told no letters or a letter has no
// box.
std::vector<tal::docs::Region> DocumentView::boxed(std::size_t page, const tal::Hit& hit) const {
    std::vector<tal::docs::Region> made;

    if (page >= letters_.size()) return made;

    const std::vector<std::size_t>& starts = letter_starts_[page];
    const auto first = static_cast<std::size_t>(std::upper_bound(starts.begin(), starts.end(), hit.from) - starts.begin());
    const auto last = static_cast<std::size_t>(std::lower_bound(starts.begin(), starts.end(), hit.upto) - starts.begin());

    for (std::size_t at = first > 0 ? first - 1 : 0; at < last; ++at) {
        const tal::docs::Region& box = letters_[page][at].box;

        if (box.width <= 0 || box.height <= 0) continue;

        if (!made.empty() && box.top < made.back().top + made.back().height && made.back().top < box.top + box.height) {
            tal::docs::Region& line = made.back();
            const double left = std::min(line.left, box.left);
            const double top = std::min(line.top, box.top);

            line = tal::docs::Region{left, top, std::max(line.left + line.width, box.left + box.width) - left, std::max(line.top + line.height, box.top + box.height) - top};
        } else {
            made.push_back(box);
        }
    }

    return made;
}

// Lights on the drawn pages what was found, the current place most.
void DocumentView::light_found() {
    std::vector<tal::Light> all;

    for (std::size_t at = 0; at < findings_.size(); ++at)
        for (const tal::docs::Region& box : findings_[at].boxes) all.push_back(tal::Light{findings_[at].page, box, finding_ == at});

    leaves_->set_lights(std::move(all));
}

// The cover of a song or a film read through `from`, beside the lines `lines` of what it is, in the
// class "media": the first picture it holds, or a line that it has none.
MediaView::MediaView(std::shared_ptr<tal::meta::Reader> from, std::vector<std::string> lines) : Row(2), from_(std::move(from)) {
    add_class("media");
    cover_ = &children().add<tal::Image>();
    cover_->set_share(tal::Share{0, 16});

    tal::Column& rows = children().add<tal::Column>();

    rows.set_share(tal::Share{1, 0});

    for (std::string& one : lines) rows.children().add<tal::Label>(std::move(one));

    reads_.run(read_cover());
}

// Reads the first picture into the cover; without one the cover stays empty.
tal::Task<void> MediaView::read_cover() {
    tal::Bytes bytes;

    try {
        tal::Task<tal::Bytes> reading = tal::meta::pictured(*from_, 0);

        bytes = co_await std::move(reading);
    } catch (const tal::Trouble&) {
    }

    if (!bytes.empty()) cover_->hold(std::move(bytes));
}

}
