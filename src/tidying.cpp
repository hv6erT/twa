#include "tidying.hpp"

#include <algorithm>
#include <utility>

#include "tal/bytes.hpp"
#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "forms.hpp"
#include "said.hpp"

namespace twa {

namespace {

// The names of `relative`, a path under a root parted by "/".
std::vector<std::string> names_of(const std::string& relative) {
    std::vector<std::string> made;
    std::size_t at = 0;

    while (at <= relative.size()) {
        const std::size_t end = std::min(relative.find('/', at), relative.size());

        if (end > at) made.push_back(relative.substr(at, end - at));

        at = end + 1;
    }

    return made;
}

// `root` with the names of `relative` under it.
tal::Path joined(tal::Path root, const std::string& relative) {
    for (const std::string& one : names_of(relative)) root = root / one;

    return root;
}

// Whether `where` is there on `files`.
tal::Task<bool> there(tal::Port<tal::fs::Files> files, tal::Path where) {
    try {
        (void)co_await files->look(where);
    } catch (const tal::Trouble&) {
        co_return false;
    }

    co_return true;
}

// Writes `log` to its file under `root`.
tal::Task<void> kept(tal::Port<tal::fs::Files> files, tal::Path root, const TidyLog& log) {
    co_await files->write(tidy_log(root), tal::bytes(tal::json::written(log.saved(), true)));
}

// The traces of the steps of `log` that were done and changed something, as the journal keeps them.
std::vector<Operation::Trace> traced(const TidyLog& log) {
    std::vector<Operation::Trace> made;

    for (const TidyStep& one : log.steps) {
        if (!one.done || one.doing) continue;

        if (one.deed == TidyStep::Deed::move) made.push_back(Operation::Trace{Operation::Deed::moved, one.from, one.to, {}, {}, {}});
        else made.push_back(Operation::Trace{Operation::Deed::made, {}, one.to, {}, {}, {}});
    }

    return made;
}

// "Title (Year)" of `name`, or the title alone.
std::string titled(const Named& name) { return name.title + (name.year ? " (" + std::to_string(*name.year) + ")" : std::string{}); }

}

// How many steps are done.
std::size_t TidyLog::done() const { return static_cast<std::size_t>(std::count_if(steps.begin(), steps.end(), [](const TidyStep& one) { return one.done; })); }

// The log as its file keeps it: when it began, why it stopped, and every step with whether it was
// begun and done. A folder there was already is a step done that made nothing ("doing" stays on).
tal::json::Value TidyLog::saved() const {
    tal::json::Value made = tal::json::Value::object();
    tal::json::Value list = tal::json::Value::array();

    for (const TidyStep& one : steps) {
        tal::json::Value step = tal::json::Value::object();

        step.put("deed", std::string{one.deed == TidyStep::Deed::make ? "make" : "move"});
        step.put("from", std::string{one.from.stored()});
        step.put("to", std::string{one.to.stored()});
        step.put("doing", one.doing);
        step.put("done", one.done);
        list.push(std::move(step));
    }

    made.put("when", static_cast<std::int64_t>(std::chrono::duration_cast<std::chrono::seconds>(when.time_since_epoch()).count()));
    made.put("trouble", trouble);
    made.put("steps", std::move(list));

    return made;
}

// The log in `record` (`saved`), or none for what is not one.
std::optional<TidyLog> TidyLog::read(const tal::json::Value& record) {
    if (record.kind() != tal::json::Kind::object) return std::nullopt;

    const tal::json::Value* steps = record.find("steps");

    if (steps == nullptr || steps->kind() != tal::json::Kind::array) return std::nullopt;

    TidyLog made;

    if (const tal::json::Value* at = record.find("when"); at != nullptr && at->kind() == tal::json::Kind::integer) made.when = std::chrono::system_clock::time_point{std::chrono::seconds{at->integer()}};

    if (const tal::json::Value* why = record.find("trouble"); why != nullptr && why->kind() == tal::json::Kind::string) made.trouble = why->string();

    for (std::size_t at = 0; at < steps->size(); ++at) {
        const tal::json::Value& one = steps->at(at);
        const tal::json::Value* deed = one.kind() == tal::json::Kind::object ? one.find("deed") : nullptr;
        const tal::json::Value* from = deed != nullptr ? one.find("from") : nullptr;
        const tal::json::Value* to = deed != nullptr ? one.find("to") : nullptr;

        if (deed == nullptr || from == nullptr || to == nullptr || deed->kind() != tal::json::Kind::string || from->kind() != tal::json::Kind::string || to->kind() != tal::json::Kind::string) return std::nullopt;

        TidyStep step{deed->string() == "make" ? TidyStep::Deed::make : TidyStep::Deed::move, tal::Path::restored(from->string()), tal::Path::restored(to->string())};

        if (const tal::json::Value* doing = one.find("doing"); doing != nullptr && doing->kind() == tal::json::Kind::boolean) step.doing = doing->boolean();

        if (const tal::json::Value* done = one.find("done"); done != nullptr && done->kind() == tal::json::Kind::boolean) step.done = done->boolean();

        made.steps.push_back(std::move(step));
    }

    return made;
}

// The file of the log of the tidying of the library at `root`, in its `.twa`.
tal::Path tidy_log(const tal::Path& root) { return root / den / "tidy.json"; }

// The steps that put the film `known` lying at `where` under `root` (a folder of it, `foldered`)
// where its layout wants it: a file goes into the folder of its target, made first; a folder is
// moved to the name of the target's folder and its film then renamed, except a series, whose
// episodes keep their names. Nothing for what is in place or has no target.
std::vector<TidyStep> planned(const tal::Path& root, const tal::Path& where, bool foldered, const Recognized& known) {
    std::vector<TidyStep> made;
    const std::vector<std::string> target = names_of(known.target);

    if (target.empty() || known.now == known.target) return made;

    const tal::Path to = joined(root, known.target);

    if (!foldered) {
        tal::Path folder = root;

        for (std::size_t at = 0; at + 1 < target.size(); ++at) {
            folder = folder / target[at];
            made.push_back(TidyStep{TidyStep::Deed::make, {}, folder});
        }

        made.push_back(TidyStep{TidyStep::Deed::move, where, to});

        return made;
    }

    const tal::Path folder = root / target.front();

    if (!where.same(folder)) made.push_back(TidyStep{TidyStep::Deed::move, where, folder});

    if (known.episodes > 0) return made;

    std::vector<std::string> now = names_of(known.now);

    if (now.empty()) return made;

    now.front() = target.front();

    tal::Path film = root;

    for (const std::string& one : now) film = film / one;

    tal::Path inside = folder;

    for (std::size_t at = 1; at + 1 < target.size(); ++at) {
        inside = inside / target[at];
        made.push_back(TidyStep{TidyStep::Deed::make, {}, inside});
    }

    if (!film.same(to)) made.push_back(TidyStep{TidyStep::Deed::move, film, to});

    return made;
}

// The log of a tidying of the library at `root` that did not end, or none.
tal::Task<std::optional<TidyLog>> pending_tidy(tal::Port<tal::fs::Files> files, tal::Path root) {
    std::string text;

    try {
        const tal::Bytes bytes = co_await files->read(tidy_log(root));

        text = tal::text::of(bytes);
    } catch (const tal::Trouble&) {
        co_return std::nullopt;
    }

    try {
        co_return TidyLog::read(tal::json::parsed(text));
    } catch (const tal::Trouble&) {
    }

    co_return std::nullopt;
}

// Carries out the steps of `log` not done, in order, the log written before each step and after
// it, so that a step cut short is known: one begun whose result is there and whose source is gone
// counts as done. A folder there already is done without making it. Once all are done, the log
// goes and the traces of the whole tidying come back, for the journal; a step that fails stops it,
// the log keeping why, and throws its trouble.
tal::Task<std::vector<Operation::Trace>> carried_out(tal::Port<tal::fs::Files> files, tal::Path root, std::shared_ptr<TidyLog> log) {
    for (TidyStep& step : log->steps) {
        if (step.done) continue;

        const bool reached = co_await there(files, step.to);
        bool left = true;

        if (step.deed == TidyStep::Deed::move) left = !co_await there(files, step.from);

        if (step.doing && reached && left) {
            step.done = true;
            step.doing = false;
            co_await kept(files, root, *log);

            continue;
        }

        if (step.deed == TidyStep::Deed::make && reached) {
            step.done = true;
            step.doing = true;
            co_await kept(files, root, *log);

            continue;
        }

        step.doing = true;
        co_await kept(files, root, *log);

        std::optional<tal::Trouble> failed;

        try {
            if (step.deed == TidyStep::Deed::make) co_await files->make(step.to);
            else co_await files->move(step.from, step.to, tal::fs::Conflict::fail);
        } catch (const tal::Trouble& why) {
            failed = why;
        }

        if (failed) {
            step.doing = false;
            log->trouble = failed->what();
            co_await kept(files, root, *log);

            throw *failed;
        }

        step.doing = false;
        step.done = true;
        co_await kept(files, root, *log);
    }

    std::vector<Operation::Trace> made = traced(*log);

    try {
        co_await files->remove(tidy_log(root));
    } catch (const tal::Trouble&) {
    }

    co_return made;
}

// Takes back the steps of `log` that were done, the last first: what was moved goes back, a folder
// made goes when it is empty; then the log goes.
tal::Task<void> taken_back(tal::Port<tal::fs::Files> files, tal::Path root, std::shared_ptr<TidyLog> log) {
    for (auto step = log->steps.rbegin(); step != log->steps.rend(); ++step) {
        if (!step->done && !step->doing) continue;

        const bool reached = co_await there(files, step->to);

        try {
            if (step->deed == TidyStep::Deed::move && reached) co_await files->move(step->to, step->from, tal::fs::Conflict::fail);
            else if (step->deed == TidyStep::Deed::make && !step->doing && reached) co_await files->remove(step->to);
        } catch (const tal::Trouble&) {
        }

        step->done = false;
        step->doing = false;
    }

    try {
        co_await files->remove(tidy_log(root));
    } catch (const tal::Trouble&) {
    }
}

// The tidying of the library at `root` of `files`, which holds as `library` says, for the films
// and folders `items` recognized there: those to be moved are chosen, those to be decided and
// unknown wait for a title, those in place are only counted. Running carries out the steps of the
// chosen ones (`planned`) through a log in the library (`carried_out`), then tells `Tidied` with
// their traces, for the journal, and shows what was done; a step that fails stops it, and "Undo"
// takes back what was done.
TidyCard::TidyCard(tal::Port<tal::fs::Files> files, tal::Path root, Library library, std::vector<Item> items)
    : files_(std::move(files)), root_(std::move(root)), library_(library), items_(std::move(items)) {
    for (Item& one : items_) one.chosen = one.known.standing == Standing::moving;
}

// "Tidying: Films".
std::string TidyCard::title() const { return said::tidy::title(root_.name().empty() ? root_.text() : std::string{root_.name()}); }

// A view of the card for a pane.
std::shared_ptr<View> TidyCard::viewed() { return std::make_shared<TidyView>(std::static_pointer_cast<TidyCard>(shared_from_this())); }

// How many items are chosen to be tidied.
std::size_t TidyCard::chosen() const { return static_cast<std::size_t>(std::count_if(items_.begin(), items_.end(), [](const Item& one) { return one.chosen; })); }

// Space on the item `item`: one to be moved is chosen or not; any other stays as it is.
void TidyCard::toggle(std::size_t item) {
    if (stage_ != Stage::planning || item >= items_.size() || items_[item].known.standing != Standing::moving) return;

    items_[item].chosen = !items_[item].chosen;

    Restated made;

    told(made);
}

// Enter on the item `item` to be decided or unknown: asks for its title and year (`TitleAsked`).
void TidyCard::ask(std::size_t item) {
    if (stage_ != Stage::planning || item >= items_.size()) return;

    const Standing standing = items_[item].known.standing;

    if (standing != Standing::deciding && standing != Standing::unknown) return;

    TitleAsked asked{items_[item].name};

    told(asked);
}

// The title and year `given` for the item named `item` ("Heat (1995)"): read as a name would be,
// it is to be moved there and chosen; a title without a year leaves it to be decided.
void TidyCard::name(const std::string& item, const std::string& given) {
    const auto found = std::find_if(items_.begin(), items_.end(), [&item](const Item& one) { return one.name == item; });

    if (found == items_.end()) return;

    const std::string extension{found->foldered ? tal::Path{found->known.now}.extension() : found->where.extension()};
    Named made = named(tal::Path{given + (extension.empty() ? ".mkv" : extension)});

    if (made.title.empty() || !made.year) return;

    if (found->known.episodes > 0) {
        made.season = found->known.name.season;
        made.episode = found->known.name.episode;
        made.episode_title = found->known.name.episode_title;
    }

    std::string now = found->known.now.empty() ? under(root_, found->where) : found->known.now;

    found->known.name = made;
    found->known.now = now;
    found->known.target = placed(made, library_.server, extension.empty() ? ".mkv" : extension);
    found->known.standing = found->known.now == found->known.target ? Standing::placed : Standing::moving;
    found->chosen = found->known.standing == Standing::moving;

    Restated told_on;

    told(told_on);
}

// Carries out the tidying of the chosen items.
void TidyCard::run() {
    if (stage_ != Stage::planning || chosen() == 0) return;

    log_ = std::make_shared<TidyLog>();
    log_->when = std::chrono::system_clock::now();

    for (const Item& one : items_)
        if (one.chosen)
            for (TidyStep& step : planned(root_, one.where, one.foldered, one.known)) log_->steps.push_back(std::move(step));

    stage_ = Stage::running;

    Restated made;

    told(made);
    works_.run(running());
}

// Takes back what a tidying that stopped did.
void TidyCard::undo() {
    if (stage_ != Stage::broken || log_ == nullptr) return;

    stage_ = Stage::running;

    Restated made;

    told(made);
    works_.run(undoing());
}

// Runs the steps of the log; done, tells `Tidied`; stopped, says so.
tal::Task<void> TidyCard::running() {
    std::vector<Operation::Trace> traces;
    bool went = true;

    try {
        traces = co_await carried_out(files_, root_, log_);
    } catch (const tal::Trouble&) {
        went = false;
    }

    stage_ = went ? Stage::done : Stage::broken;

    if (went) {
        Tidied tidied{std::move(traces)};

        told(tidied);
    }

    Restated made;

    told(made);
}

// Takes back the steps done; then the card plans anew from nothing chosen.
tal::Task<void> TidyCard::undoing() {
    co_await taken_back(files_, root_, log_);

    stage_ = Stage::planning;
    log_.reset();

    for (Item& one : items_) one.chosen = false;

    Restated made;

    told(made);
}

// The lines of the card, given whole: a group or an item, its note under it.
class TidyView::Lines : public tal::Model {
public:
    [[nodiscard]] std::size_t rows() const override { return rows_.size(); }

    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override { return column == 0 ? rows_.at(row) : tal::Entry{}; }

    // Holds `made` in place of the lines there were.
    void set(std::vector<tal::Entry> made) {
        rows_ = std::move(made);
        told(tal::Changes{tal::Changes::Kind::reset});
    }

private:
    std::vector<tal::Entry> rows_;
};

// The view of the card, in the class "tidy": the items in groups (to be decided, ready, unknown,
// with the count of those in place), each "[x]" when chosen and a note under it of what it is and
// what Enter does; while it runs, how far it is; done, what was done and what is left, and that
// the journal takes it all back at once; stopped, why, with "Undo". Space chooses, Enter asks for a
// title (`TidyCard::ask`), "Carry out" runs. A button taken out as the card changes is kept until
// the view is laid out again, since it may be telling the press that changed it.
TidyView::TidyView(std::shared_ptr<TidyCard> card) : View(card), lines_(std::make_shared<Lines>()) {
    add_class("tidy");

    tal::Column& column = children().add<tal::Column>();

    table_ = &column.children().add<tal::Table>(lines_, std::vector<tal::Heading>{{std::string{}, tal::Share{1, 30}, tal::Edge::start}});
    table_->heading = false;
    table_->share(tal::Share{1, 0});
    hint_ = &column.children().add<tal::Label>();
    hint_->add_class("hint");
    hint_->wrap = true;
    answers_ = &column.children().add<tal::Row>(2);
    run_ = std::make_shared<tal::Action>(said::tidy::run("0"));
    undo_ = std::make_shared<tal::Action>(said::tidy::undo());

    hooks_.add(run_->on<tal::Run>([this](tal::Run&) { tidy().run(); }));
    hooks_.add(undo_->on<tal::Run>([this](tal::Run&) { tidy().undo(); }));
    hooks_.add(card->on<Restated>([this](Restated&) { shown(); }));
    hooks_.add(on<tal::Arranged>([this](tal::Arranged&) { retired_.clear(); }));
    hooks_.add(table_->on<tal::Picked>([this](tal::Picked& what) {
        what.take();

        if (what.row < items_of_.size() && items_of_[what.row]) tidy().ask(*items_of_[what.row]);
    }));
    hooks_.add(table_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (what.key != *tal::Key::from_string("Space")) return;

        what.take();

        const std::size_t row = *table_->current;

        if (row < items_of_.size() && items_of_[row]) tidy().toggle(*items_of_[row]);
    }));
    shown();
}

// The focus goes to the lines.
void TidyView::focus_in() { table_->focus(); }

// The card shown.
TidyCard& TidyView::tidy() const { return static_cast<TidyCard&>(card()); }

// Shows the lines, the hint and the answers as the card stands.
void TidyView::shown() {
    const TidyCard& card = tidy();
    std::vector<tal::Entry> made;
    std::vector<std::optional<std::size_t>> items;
    const auto line = [&made, &items](std::string text, std::string part = {}, std::optional<std::size_t> item = std::nullopt) {
        made.push_back(tal::Entry{std::move(text), std::move(part), {}, tal::Elide::end, false});
        items.push_back(item);
    };
    const auto group = [&card](Standing one) {
        std::vector<std::size_t> made_of;

        for (std::size_t at = 0; at < card.items().size(); ++at)
            if (card.items()[at].known.standing == one) made_of.push_back(at);

        return made_of;
    };

    while (!answers_->children().empty()) retired_.push_back(answers_->children().remove(*answers_->children().begin()));

    if (card.stage() == TidyCard::Stage::done || card.stage() == TidyCard::Stage::broken || card.stage() == TidyCard::Stage::running) {
        const TidyLog& log = *card.log();
        const std::string count = std::to_string(log.done());
        const std::string all = std::to_string(log.steps.size());

        if (card.stage() == TidyCard::Stage::running) line(said::tidy::running(count, all), "group");
        else if (card.stage() == TidyCard::Stage::broken) line(said::tidy::broken(count, all, log.trouble), "group");
        else line(said::tidy::done(count, all, tal::text::date(log.when, tal::text::Style::time)), "group");

        for (const TidyCard::Item& one : card.items())
            if (one.chosen) {
                line(std::string{card.stage() == TidyCard::Stage::done ? "✔ " : "  "} + titled(one.known.name), {});
                line("    " + one.name, "hint");
            }

        bool left = false;

        for (const TidyCard::Item& one : card.items())
            if (!one.chosen && one.known.standing != Standing::placed) {
                if (!left) line(said::tidy::left(), "group");

                left = true;
                line(std::string{standing_sign(one.known.standing)} + " " + one.name, {});
            }

        if (card.stage() == TidyCard::Stage::done) hint_->text = said::tidy::undo_hint();
        else hint_->text = std::string{};

        if (card.stage() == TidyCard::Stage::broken) (void)answers_->children().add<tal::Button>(undo_);
    } else {
        const std::vector<std::size_t> deciding = group(Standing::deciding);
        const std::vector<std::size_t> moving = group(Standing::moving);
        const std::vector<std::size_t> unknown = group(Standing::unknown);
        const std::vector<std::size_t> placed_ones = group(Standing::placed);

        if (!deciding.empty()) line(said::tidy::deciding(std::to_string(deciding.size())), "group");

        for (const std::size_t at : deciding) {
            line("[ ] " + card.items()[at].name, {}, at);
            line("    " + said::tidy::no_year(), "hint", at);
        }

        if (!moving.empty()) line(said::tidy::ready(std::to_string(moving.size())), "group");

        for (const std::size_t at : moving) {
            const TidyCard::Item& one = card.items()[at];

            line(std::string{one.chosen ? "[x] " : "[ ] "} + said::tidy::going(one.name, titled(one.known.name)), {}, at);
            line("    " + said::tidy::from_name(), "hint", at);
        }

        if (!unknown.empty()) line(said::tidy::unknown(std::to_string(unknown.size())), "group");

        for (const std::size_t at : unknown) {
            line("    " + card.items()[at].name, {}, at);
            line("    " + said::tidy::says_nothing(), "hint", at);
        }

        line(said::tidy::placed(std::to_string(placed_ones.size())), "group");
        hint_->text = said::tidy::hint();
        run_->text(said::tidy::run(std::to_string(card.chosen())));
        (void)answers_->children().add<tal::Button>(run_);
    }

    items_of_ = std::move(items);
    lines_->set(std::move(made));
}

// The window asking the title and year of `name` (in the class "titling"), a field and a note of
// what it wants; Enter or "OK" tells `TitleGiven` with the text, which may be refused
// (`refused`), the window staying open.
TitleForm::TitleForm(std::string name) : Form(said::tidy::ask(name)), name_(std::move(name)) {
    add_class("titling");

    field_ = &body().children().add<tal::Field>();
    field_->share(tal::Share{1, 40});
    note_ = &body().children().add<tal::Label>(said::tidy::example());
    note_->add_class("hint");
    go_ = std::make_shared<tal::Action>(said::tidy::set(), std::nullopt, tal::Key{tal::Code::enter});
    cancel_ = std::make_shared<tal::Action>(said::forms::cancel());
    answer(go_);
    answer(cancel_);

    heard_.add(go_->on<tal::Run>([this](tal::Run&) {
        if (field_->text->empty()) return;

        TitleGiven given{*field_->text};

        notified(given);
    }));
    heard_.add(cancel_->on<tal::Run>([this](tal::Run&) { close(); }));
}

// Says why the text was refused; the window stays open.
void TitleForm::refused(std::string why) { note_->text = std::move(why); }

// The focus goes to the field once the window is shown.
void TitleForm::focused() { standing_ = standing(*this, *field_); }

}
