#include "troubles.hpp"

#include "twa/source.hpp"
#include "text.hpp"

// A trouble in one sentence for the person: with a source (`troubled`), a refused TLS handshake
// (`handshaken`), any other as it is (`explained`).
namespace twa::ui {

// A trouble with a source in one sentence, for the candidates window and the card. It names no
// source, because a search asks all of them at once. A refused TLS handshake with a known reason
// names the server, and that points to the source.
std::string troubled(const std::exception& why, const Lang& said) {
    if (const talcite::net::TlsTrouble* tls = shelf::insecure(why)) return handshaken(tls->why(), tls->host(), said);

    const auto* trouble = dynamic_cast<const shelf::SourceTrouble*>(&why);

    if (trouble == nullptr) return said.get("candidates", "hitch", "broken");

    switch (trouble->why()) {
        case shelf::SourceTrouble::Why::keyless: return said.get("candidates", "hitch", "keyless");
        case shelf::SourceTrouble::Why::refused: return said.get("candidates", "hitch", "refused");
        case shelf::SourceTrouble::Why::broken: break;
    }

    return said.get("candidates", "hitch", "broken");
}

// A refused TLS handshake in one sentence with the server's name, used when the adapter recognized
// the reason. The keys of the handshake section in `Lang`: no common ciphers or versions, an
// untrusted issuer (on older Windows usually missing current root certificates), an expired
// certificate, a certificate for another name. The "other" reason never arrives here: `insecure`
// filters it out, and such a trouble is told with the plain sentence about a source that does not
// answer.
std::string handshaken(talcite::net::TlsTrouble::Why why, const std::string& host, const Lang& said) {
    using Why = talcite::net::TlsTrouble::Why;

    const char* key = why == Why::ciphers     ? "ciphers"
                      : why == Why::untrusted ? "untrusted"
                      : why == Why::expired   ? "expired"
                                              : "misnamed";

    return filled(said.get("handshake", key), {host});
}

// A trouble to show as it is: a refused handshake with a known reason as a sentence from `Lang`,
// anything else as the exception's own text.
std::string explained(const std::exception& why, const Lang& said) {
    if (const talcite::net::TlsTrouble* tls = shelf::insecure(why)) return handshaken(tls->why(), tls->host(), said);

    return why.what();
}

}
