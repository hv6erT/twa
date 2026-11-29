#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "tal/clipboard.hpp"
#include "tal/controls.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "forms.hpp"
#include "info.hpp"
#include "journal.hpp"
#include "operations.hpp"
#include "options.hpp"
#include "screenpart.hpp"

namespace twa {

class FileActions : public ScreenPart {
public:
    FileActions(Workspace& workspace, std::shared_ptr<Operations> operations, std::shared_ptr<Journal> journal, std::shared_ptr<Options> options, tal::Port<tal::Clipboard> clipboard,
                tal::Label& summary);

    [[nodiscard]] std::vector<tal::fs::Entry> chosen() const;

    void discarded(bool erase);

    void renamed();

    void created();

    void propertied(const PropertyAsked& what);

    void carried_over();

    void journaled();

    void queued();

    void asked(std::shared_ptr<Operation> one = nullptr);

    void recalled(std::shared_ptr<Operation> one);

    void summed();

    void clipped();

    void handed(tal::Handing how);

    void pasted();

private:
    void forgetting(const std::optional<Place>& place);

    void carried_none();

    void arriving(Operation::Kind kind, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, tal::Path to);

    [[nodiscard]] tal::Task<void> named(std::weak_ptr<NameForm> form, tal::Port<tal::fs::Files> files, std::weak_ptr<Card> card, std::optional<tal::Path> from, tal::Path to);

    [[nodiscard]] tal::Task<std::string> renaming(tal::Port<tal::fs::Files> files, std::weak_ptr<Card> card, std::optional<tal::Path> from, tal::Path to);

    [[nodiscard]] tal::Task<void> carrying(std::weak_ptr<InfoCard> info, tal::Port<tal::fs::Files> files, tal::fs::Entry from, std::vector<tal::fs::Entry> onto, std::vector<Field> fields,
                                           std::size_t pane);

    [[nodiscard]] tal::Task<void> altered(std::weak_ptr<InfoCard> info, tal::Port<tal::fs::Files> files, std::vector<std::pair<tal::Path, Alteration>> changes);

    [[nodiscard]] tal::Task<void> pasting(tal::Port<tal::fs::Files> files, tal::Path to);

    std::shared_ptr<Operations> operations_;
    std::shared_ptr<Journal> journal_;
    std::shared_ptr<Options> options_;
    tal::Port<tal::Clipboard> clipboard_;
    tal::Label& summary_;
    std::optional<tal::Handed> handed_;
    std::weak_ptr<QuestionForm> asking_;
    std::weak_ptr<Operation> waived_;
};

}
