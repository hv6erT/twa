#include "going.hpp"

#include <algorithm>
#include <utility>

#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/path.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "forms.hpp"
#include "said.hpp"

namespace twa {

namespace {

// The suggestions the window shows at most.
constexpr std::size_t most_suggested = 6;

// Whether `text` begins with `start`, in any case of letters (ASCII).
bool begins(std::string_view text, std::string_view start) {
    if (start.size() > text.size()) return false;

    for (std::size_t at = 0; at < start.size(); ++at) {
        const auto lowered = [](char one) { return one >= 'A' && one <= 'Z' ? static_cast<char>(one - 'A' + 'a') : one; };

        if (lowered(text[at]) != lowered(start[at])) return false;
    }

    return true;
}

// Whether `one` and `other` are the same, in any case of letters (ASCII).
bool same(std::string_view one, std::string_view other) { return one.size() == other.size() && begins(one, other); }

// Whether `typed` ends with a separator of paths.
bool ended(const std::string& typed) { return !typed.empty() && (typed.back() == '/' || typed.back() == '\\'); }

}

// The share an address typed names, in \\server\share, //server/share or smb:// form (a server
// alone has no name); nothing for a path of this computer, which "/" or a letter begins.
std::optional<tal::fs::Share> share_of(const std::string& typed) {
    if (!typed.starts_with("\\\\") && !typed.starts_with("//") && !typed.starts_with("smb://")) return std::nullopt;

    return tal::fs::addressed(typed);
}

// The suggestions under the field, a row each: the text and a note of what it is.
class GoForm::Rows : public tal::Model {
public:
    [[nodiscard]] std::size_t rows() const override { return shown_.size(); }

    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override {
        const Completion& one = shown_.at(row);

        return column == 0 ? tal::Entry{one.text, "folder", {}, tal::Elide::middle, false} : tal::Entry{one.note, "hint", {}, tal::Elide::end, false};
    }

    // Shows `made` in place of what it showed.
    void set(std::vector<Completion> made) {
        shown_ = std::move(made);
        tell(tal::Changes{tal::Changes::Kind::reset});
    }

private:
    std::vector<Completion> shown_;
};

// The window "Go to" (or, `adding`, "Add a network location"), in the class "going": a field
// starting with `start`, under it what the text typed may go on to (`suggestions`: the folders of
// `files` in the folder typed whose names begin as the last one typed; for \\server\ the shares of
// the server, said connected or not), at most six, and a hint of what may be typed. ↑ and ↓ choose
// a suggestion, Tab puts it in the field; Enter or "Go" ("Add") tells `GoChosen` with the text,
// which the screen goes to, or refuses (`refuse`, said under the hint), the window staying open.
GoForm::GoForm(tal::Port<tal::fs::Files> files, std::string start, bool adding)
    : Form(adding ? said::network::place() : said::network::go()), files_(std::move(files)), adding_(adding), rows_(std::make_shared<Rows>()) {
    add_class("going");

    field_ = &body().children().add<tal::Row>().children().add<tal::Field>(std::move(start));
    field_->set_share(tal::Share{1, 48});
    field_->cursor = field_->text->size();
    list_ = &body().children().add<tal::Table>(rows_, std::vector<tal::Heading>{{std::string{}, tal::Share{1, 24}, tal::Edge::start}, {std::string{}, tal::Share{0, 22}, tal::Edge::start}});
    list_->heading = false;
    note_ = &body().children().add<tal::Label>(said::network::hint());
    note_->add_class("hint");
    note_->elide = tal::Elide::end;
    trouble_ = &body().children().add<tal::Label>();
    trouble_->add_class("error");
    trouble_->wrap = true;
    go_ = std::make_shared<tal::Action>(adding ? said::network::adding() : said::network::going(), std::nullopt, tal::Key{tal::Code::enter});
    cancel_ = std::make_shared<tal::Action>(said::forms::cancel());
    answer(go_);
    answer(cancel_);
    make_primary(*this, *go_);

    heard_.add(go_->on<tal::Run>([this](tal::Run&) {
        if (field_->text->empty()) return;

        GoChosen chosen{*field_->text};

        notify(chosen);
    }));
    heard_.add(cancel_->on<tal::Run>([this](tal::Run&) { close(); }));
    heard_.add(field_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(field_->text)) take_typed();
    }));
    heard_.add(field_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        const bool up = what.key == tal::Key{tal::Code::up};
        const bool down = what.key == tal::Key{tal::Code::down};

        if (what.key == tal::Key{tal::Code::tab} && !suggestions_.empty()) {
            what.take();
            complete();
        } else if ((up || down) && !suggestions_.empty()) {
            what.take();

            const std::size_t now = *list_->current;

            list_->current = up ? (now == 0 ? 0 : now - 1) : std::min(now + 1, suggestions_.size() - 1);
        }
    }));
    take_typed();
}

// Shows why the text was refused (no such folder, say) under the hint; the window stays open.
void GoForm::refuse(std::string why) { trouble_->text = std::move(why); }

// The focus goes to the field once the window is shown.
void GoForm::focus_first() { standing_ = standing(*this, *field_); }

// The text changed: why it was refused goes, and the suggestions are looked for anew.
void GoForm::take_typed() {
    trouble_->text = std::string{};
    ++generation_;
    works_.cancel();
    works_.run(suggest(*field_->text, generation_));
}

// Tab: the suggestion chosen goes into the field, a folder or a share with a separator after it,
// so that its own suggestions follow.
void GoForm::complete() {
    const std::size_t at = std::min<std::size_t>(*list_->current, suggestions_.size() - 1);
    const std::string& text = suggestions_[at].text;
    const char separator = text.find('\\') != std::string::npos ? '\\' : '/';

    field_->text = ended(text) ? text : text + separator;
    field_->cursor = field_->text->size();
}

// Looks for what `typed` may go on to: the shares of its server for \\server\ and a share begun,
// said connected or not; else the folders in the folder it names (up to its last separator) whose
// names begin as its last name. Nothing once the text changed again (`generation`), or for what is
// not there.
tal::Task<void> GoForm::suggest(std::string typed, std::uint64_t generation) {
    std::vector<Completion> made;
    const std::optional<tal::fs::Share> share = share_of(typed);

    try {
        if (share && !share->server.empty() && share->rest.empty() && (share->name.empty() || !ended(typed))) {
            tal::fs::Share server = *share;

            server.name.clear();

            const std::vector<std::string> names = co_await files_->shares(server);
            const std::vector<tal::fs::Connection> connections = co_await files_->connections();

            for (const std::string& name : names) {
                if (!begins(name, share->name)) continue;

                tal::fs::Share one = server;

                one.name = name;

                const bool connected = std::any_of(connections.begin(), connections.end(), [&one](const tal::fs::Connection& there) {
                    return there.connected && same(there.share.server, one.server) && same(there.share.name, one.name);
                });

                made.push_back(Completion{tal::fs::written(one), connected ? said::network::share_on() : said::network::share_off()});
            }
        } else if (!typed.empty() && !share) {
            const std::size_t cut = typed.find_last_of("/\\");
            const std::string folder = cut == std::string::npos ? std::string{} : typed.substr(0, cut + 1);
            const std::string start = cut == std::string::npos ? typed : typed.substr(cut + 1);

            if (!folder.empty()) {
                const std::vector<tal::fs::Entry> entries = co_await files_->list(tal::Path{folder});

                for (const tal::fs::Entry& one : entries) {
                    const bool foldered = one.type == tal::fs::Type::folder || (one.type == tal::fs::Type::link && one.reach == tal::fs::Type::folder);

                    if (foldered && begins(one.where.name(), start)) made.push_back(Completion{folder + std::string{one.where.name()}, said::network::folder()});
                }

                const tal::text::Collation collation;

                std::sort(made.begin(), made.end(), [&collation](const Completion& one, const Completion& other) { return collation.compare(one.text, other.text) < 0; });
            }
        }
    } catch (const tal::Trouble&) {
        made.clear();
    }

    if (generation != generation_) co_return;

    if (made.size() > most_suggested) made.resize(most_suggested);

    suggestions_ = made;
    rows_->set(std::move(made));
    list_->current = 0;
}

}
