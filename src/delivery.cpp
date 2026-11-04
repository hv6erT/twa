#include "delivery.hpp"

#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/promise.hpp"
#include "twa/lang.hpp"
#include "twa/mailbox.hpp"
#include "twa/syncdialog.hpp"

// A mailbox's sync as a job of the queue: it waits its turn behind the file operations and the
// plans, since it moves files too, counts in the hint line with Cancel beside the bar, and hands
// its end to whoever started it (`arrived`, `broken`): the mailroom for a mailbox on this computer,
// the postroom for one shared with a friend.
namespace twa::ui {

// A delivery of the `choices` from the survey of a mailbox; `remote` is the listing of the far side
// when it lies with a friend. The quit question names the mailbox as its window does (`addressed`),
// not by its record's name, which for a mailbox on this computer is a random id.
Panels::Delivery::Delivery(Panels& panels, mail::Post post, mail::Survey survey, std::vector<mail::Choice> choices,
                           std::optional<mail::Listing> remote)
    : panels_(panels), post_(std::move(post)), survey_(std::move(survey)), choices_(std::move(choices)),
      remote_(std::move(remote)), box_(addressed(survey_.box)) {}

// The job's turn has come: the meter counts what goes across by the tally, under the word of the
// sync, and the pool carries it. The end goes to the owner, then the next job takes its turn.
void Panels::Delivery::begin(std::shared_ptr<Meter> meter) {
    meter->tally = tally_;
    meter->word = "mail";

    const auto self = shared_from_this();

    panels_.tend(paced(mail::delivered(std::move(post_), std::move(survey_), std::move(choices_), tally_, std::move(remote_))
                           .here()
                           .then([self](const mail::Delivery& made) {
                               self->arrived(made);
                               self->panels_.queue_->ended();
                           })
                           .recover([self](const std::exception& why) {
                               self->broken(why.what());
                               self->panels_.queue_->ended();
                           })),
                 {});
}

// Cancel beside the bar, or Stop: the sync stops after what goes across now.
void Panels::Delivery::aborted() { tally_->halt(); }

// The sync in a sentence of the question before quitting, by the mailbox's folder, named when the
// job was made: its turn takes the post away (`begin`).
std::string Panels::Delivery::described() const { return filled(Lang::instance().get("leave", "mail"), {box_}); }

}
