#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "tal/clipboard.hpp"
#include "tal/controls.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"
#include "tal/trouble.hpp"

#include "forms.hpp"
#include "checks.hpp"
#include "edits.hpp"
#include "bookcard.hpp"
#include "properties.hpp"
#include "journal.hpp"
#include "naming.hpp"
#include "operations.hpp"
#include "options.hpp"
#include "queue.hpp"
#include "screenpart.hpp"

namespace twa {

struct NamingShown : tal::Event {
    enum class What { none, renaming, making, creating };

    NamingShown(What doing, std::string why, std::string fresh) : what(doing), flaw(std::move(why)), unnamed(std::move(fresh)) {}

    What what;
    std::string flaw;
    std::string unnamed;
};

struct LiftChanged : tal::Event {};

struct EditAsked : tal::Event {
    explicit EditAsked(std::vector<tal::Path> given) : files(std::move(given)) {}

    std::vector<tal::Path> files;
};

struct RewriteAsked : tal::Event {
    RewriteAsked(tal::Port<tal::fs::Files> through, Rewrite wanted) : files(std::move(through)), job(std::move(wanted)) {}

    tal::Port<tal::fs::Files> files;
    Rewrite job;
};

struct LibraryRemovalAsked : tal::Event {
    explicit LibraryRemovalAsked(tal::Path where) : root(std::move(where)) {}

    tal::Path root;
};

enum class Leaving { trash, erase, move };

enum class Copying { path, name };

class FileActions : public ScreenPart {
public:
    FileActions(Workspace& workspace, std::shared_ptr<Operations> operations, std::shared_ptr<Journal> journal, std::shared_ptr<Checks> checks, std::shared_ptr<Options> options,
                tal::Port<tal::Clipboard> clipboard, tal::Label& summary, TaskBar& tasks);

    void say_read_only(const tal::Path& archive);

    [[nodiscard]] std::vector<tal::fs::Entry> chosen() const;

    void discard(bool erase);

    void trash(tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, bool erase, bool asking);

    void give_back(tal::Port<tal::fs::Files> files, std::vector<tal::fs::Binned> binned);

    void erase_binned(tal::Port<tal::fs::Files> files, std::vector<tal::fs::Binned> binned, bool whole);

    void ask_about_den(tal::Port<tal::fs::Files> files, tal::Path root, std::vector<tal::fs::Entry> entries, Leaving how, tal::Path to = {});

    void rename();

    void create_folder();

    void create_file();

    void carry_over();

    void start_save(const SaveAsked& asked);

    void start_tagging(const TaggingAsked& asked);

    void start_check(PropertiesCard& card);

    void look_up(PropertiesCard& card);

    void lend_rights(RightsAsked& asked);

    void show_journal();

    void show_queue();

    void ask(std::shared_ptr<Operation> one = nullptr);

    void ask_again(std::shared_ptr<Operation> one);

    [[nodiscard]] tal::Task<void> tell_waiting(std::weak_ptr<const std::string> told);

    void show_sum();

    void stop(const std::shared_ptr<Operation>& one);

    void queue_shelving(const std::shared_ptr<Operation>& one, std::size_t items, bool reviewing = false);

    void note(std::string text);

    [[nodiscard]] std::shared_ptr<const std::string> start_waiting(std::string text);

    void end_waiting(std::shared_ptr<const std::string>& told);

    void show_clipped();

    void hand(tal::Handing how);

    void copy_as_text(Copying what);

    [[nodiscard]] std::vector<std::string> copied_texts(Copying what) const;

    void give_text(std::vector<std::string> lines, Copying what);

    void paste();

private:
    void forget_place(const std::optional<Place>& place);

    void queue_arrival(Operation::Kind kind, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, tal::Path to);

    void throw_away(tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, bool erase, bool asking);

    void remove_from_archive(tal::Port<tal::fs::Files> files, tal::Path archive, std::vector<tal::fs::Entry> entries, bool erase);

    [[nodiscard]] tal::Task<void> weigh_den(tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, bool erase, bool asking);

    void follow_naming(Card& card, NamingShown::What doing);

    void tell_naming(const std::weak_ptr<Card>& card, NamingShown::What doing);

    [[nodiscard]] tal::Task<void> give_name(std::weak_ptr<Card> card, tal::Port<tal::fs::Files> files, std::optional<tal::Path> from, tal::Path to, bool file, bool lifted, tal::Pending<NameOutcome> outcome);

    [[nodiscard]] tal::Task<std::optional<tal::Trouble>> rename_entry(tal::Port<tal::fs::Files> files, std::weak_ptr<Card> card, std::optional<tal::Path> from, tal::Path to, bool file);

    [[nodiscard]] tal::Task<Lending> lend();

    [[nodiscard]] tal::Task<void> ask_rights(std::string title, tal::Port<tal::fs::Files> files, tal::Trouble trouble, tal::Path where, tal::Pending<Lending> lending);

    void offer_lift(std::weak_ptr<Card> card, std::optional<tal::Path> from, tal::Path to, bool file, std::string why);

    [[nodiscard]] tal::Task<void> give_name_lifted(std::weak_ptr<Card> card, std::optional<tal::Path> from, tal::Path to, bool file);

    void say_unnamed(const std::string& title, const std::string& why);

    [[nodiscard]] tal::Task<void> save(std::weak_ptr<PropertiesCard> card, tal::Port<tal::fs::Files> files, std::vector<Change> changes, std::vector<Edited> targets, std::optional<Item> item,
                                       tal::Pending<SaveOutcome> outcome);

    [[nodiscard]] tal::Task<void> tag(tal::Port<tal::fs::Files> files, std::vector<Operation::Trace> steps, std::string label, tal::Pending<TaggingOutcome> outcome);

    [[nodiscard]] tal::Task<void> paste_into(tal::Port<tal::fs::Files> files, tal::Path to);

    [[nodiscard]] tal::Task<void> check(std::weak_ptr<PropertiesCard> card, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, std::vector<bool> sounds);

    [[nodiscard]] tal::Task<void> find_more(std::weak_ptr<PropertiesCard> card, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, std::vector<std::optional<tal::meta::Description>> described);

    std::shared_ptr<Operations> operations_;
    std::shared_ptr<Journal> journal_;
    std::shared_ptr<Checks> checks_;
    std::shared_ptr<Options> options_;
    tal::Port<tal::Clipboard> clipboard_;
    tal::Label& summary_;
    TaskBar& tasks_;
    std::optional<tal::Handed> handed_;
    std::weak_ptr<QuestionForm> asking_;
    std::weak_ptr<Operation> waived_;
    std::weak_ptr<Operation> shelved_;
    std::size_t shelved_items_ = 0;
    bool shelved_review_ = false;
    std::string note_;
    std::weak_ptr<const std::string> waiting_;
    std::vector<std::weak_ptr<Operation>> seen_ended_;
    std::weak_ptr<Operation> last_ended_;
    std::string ended_note_;
    tal::Timer ended_timer_;
    tal::Hooks naming_;
};

}
