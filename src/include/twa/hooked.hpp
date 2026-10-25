#pragma once

#include <utility>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/event.hpp"
#include "talcite/handler.hpp"

namespace twa::ui {

// The hooks one owner keeps. A hook lasts as long as whoever keeps it: `talcite::ui::Hook` takes
// its listener back when it goes. So every listener of twa has a keeper that lives exactly as long
// as the listener should: a screen, a window or a room.
using Hooks = std::vector<talcite::ui::Hook>;

// A node of the given kind (a form, a message, a screen) that keeps hooks for as long as it stands.
// It keeps the hooks of its own listeners, of the listeners on its children, and of those an opener
// hangs on it, such as the listener of its closing. Such a listener goes together with the node.
template <typename Base>
class Hooked : public Base {
public:
    using Base::Base;

    // Keeps the hook for the rest of the node's life.
    void keep(talcite::ui::Hook one) { heard_.push_back(std::move(one)); }

    // Keeps all the given hooks for the rest of the node's life.
    void keep(Hooks many) {
        for (talcite::ui::Hook& one : many) heard_.push_back(std::move(one));
    }

    // Closes the node when `button` is picked: Cancel, Close, Later, the buttons that only leave.
    // While closing, the node holds itself, because once off the modal stack it could otherwise be
    // destroyed in the middle of the handler. The button is the node's child, so the handler
    // cannot outlive the node.
    void closes(talcite::ui::Button& button) {
        keep(button.on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            const auto held = this->shared_from_this();

            this->close();

            return true;
        }));
    }

private:
    Hooks heard_;
};

}
