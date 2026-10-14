#include "witnessed.hpp"

#include <utility>

// A key agreement that remembers how far it went, so that its failure can be told apart: the other
// side's message refused (a wrong word or key, the only failure that is a refusal), or the
// conversation cut before that (a broken stream, a timeout), which is a trouble like any other. A
// side that answered what it heard has spent one guess of the other side's word, while a side that
// was hung up on before has spent none. talcite reports every failure as the same `Trouble`, so the
// difference is seen here, in the order of the messages.
namespace twa::share {

// Wraps the agreement that does the work.
Witnessed::Witnessed(std::shared_ptr<talcite::net::Handshake> inner) : inner_(std::move(inner)) {}

// The next message of the wrapped agreement; one sent after hearing the other side is an answer.
std::optional<talcite::Bytes> Witnessed::said() {
    std::optional<talcite::Bytes> made = inner_->said();

    if (made && heard_.load()) answered_.store(true);

    return made;
}

// The other side's message for the wrapped agreement; one it does not accept is a refusal.
void Witnessed::heard(const talcite::Bytes& one) {
    try {
        inner_->heard(one);
    } catch (...) {
        refused_.store(true);

        throw;
    }

    heard_.store(true);
}

// Whether the wrapped agreement is done.
bool Witnessed::ready() const { return inner_->ready(); }

// The keys of the wrapped agreement.
const talcite::net::Keying& Witnessed::keys() const { return inner_->keys(); }

// Whether the other side's message was refused.
bool Witnessed::refused() const { return refused_.load(); }

// Whether this side answered what it heard from the other.
bool Witnessed::answered() const { return answered_.load(); }

}
