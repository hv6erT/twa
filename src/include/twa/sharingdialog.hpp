#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "talcite/form.hpp"
#include "twa/friendspage.hpp"
#include "twa/hooked.hpp"
#include "twa/invitationspage.hpp"
#include "twa/receivedpage.hpp"
#include "twa/sharing.hpp"

namespace twa::ui {

class SharingDialog : public Hooked<talcite::ui::Form> {
public:
    enum class Page : std::uint8_t { invitations, received, friends };

    SharingDialog(const Seen& seen, Page shown, std::string pointed);

    ~SharingDialog() override;

    void refreshed(const Seen& seen);

    void told(const std::string& text);

    void shown(Page one);

    void sought(Page one, const std::string& id);

    [[nodiscard]] Page shown() const;

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
