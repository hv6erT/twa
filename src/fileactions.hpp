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

#include "forms.hpp"
#include "checks.hpp"
#include "edits.hpp"
#include "properties.hpp"
#include "journal.hpp"
#include "naming.hpp"
#include "operations.hpp"
#include "options.hpp"
#include "queue.hpp"
#include "screenpart.hpp"

namespace twa {

struct NamingShown : tal::Event {
    enum class What { none, renaming, making };

    NamingShown(What doing, std::string why, std::string fresh) : what(doing), flaw(std::move(why)), unnamed(std::move(fresh)) {}

    What what;
    std::string flaw;
    std::string unnamed;
};

struct LibraryRemovalAsked : tal::Event {
    explicit LibraryRemovalAsked(tal::Path where) : root(std::move(where)) {}

    tal::Path root;
};

enum class Leaving { trash, erase, move };

class FileActions : public ScreenPart {
public:
    FileActions(Workspace& workspace, std::shared_ptr<Operations> operations, std::shared_ptr<Journal> journal, std::shared_ptr<Checks> checks, std::shared_ptr<Options> options,
                tal::Port<tal::Clipboard> clipboard, tal::Label& summary, TaskBar& tasks);

    [[nodiscard]] std::vector<tal::fs::Entry> chosen() const;

    void discarded(bool erase);

    void trashing(tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, bool erase, bool asking);

    void den_asked(tal::Port<tal::fs::Files> files, tal::Path root, std::vector<tal::fs::Entry> entries, Leaving how, tal::Path to = {});

    void renamed();

    void created();

    void carried_over();

    void saving(PropertiesCard& card, std::vector<Change> changes);

    void checking(PropertiesCard& card);

    void looked_up(PropertiesCard& card);

    void journaled();

    void queued();

    void asked(std::shared_ptr<Operation> one = nullptr);

    void recalled(std::shared_ptr<Operation> one);

    void summed();

    void stopping(const std::shared_ptr<Operation>& one);

    void shelving(const std::shared_ptr<Operation>& one, std::size_t items, bool reviewing = false);

    void noted(std::string text);

    void clipped();

    void handed(tal::Handing how);

    void pasted();

private:
    void forgetting(const std::optional<Place>& place);

    void arriving(Operation::Kind kind, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, tal::Path to);

    void thrown(tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, bool erase, bool asking);

    [[nodiscard]] tal::Task<void> den_weighed(tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, bool erase, bool asking);

    void watched(Card& card, bool making);

    void naming_told(const std::weak_ptr<Card>& card, bool making);

    [[nodiscard]] tal::Task<void> given(std::weak_ptr<Card> card, tal::Port<tal::fs::Files> files, std::optional<tal::Path> from, tal::Path to);

    [[nodiscard]] tal::Task<std::string> renaming(tal::Port<tal::fs::Files> files, std::weak_ptr<Card> card, std::optional<tal::Path> from, tal::Path to);

    [[nodiscard]] tal::Task<void> saved(std::weak_ptr<PropertiesCard> card, tal::Port<tal::fs::Files> files, std::vector<Change> changes, std::vector<Edited> targets, std::optional<Item> item);

    [[nodiscard]] tal::Task<void> pasting(tal::Port<tal::fs::Files> files, tal::Path to);

    [[nodiscard]] tal::Task<void> checked(std::weak_ptr<PropertiesCard> card, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, std::vector<bool> sounds);

    [[nodiscard]] tal::Task<void> found(std::weak_ptr<PropertiesCard> card, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, std::vector<std::optional<tal::meta::Description>> described);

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
    std::vector<std::weak_ptr<Operation>> seen_ended_;
    std::weak_ptr<Operation> last_ended_;
    std::string ended_note_;
    tal::Timer ended_timer_;
    tal::Hooks naming_;
};

}
