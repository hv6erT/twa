#pragma once

#include <algorithm>
#include <deque>
#include <optional>
#include <string>
#include <utility>

namespace twa::ui {

// The queue of surveys of mailboxes, one at a time: the local ones (`Panels::Mailroom`) and those
// shared with friends (`Panels::Postroom`) wait by the same rule. A box waits once: queued again,
// it keeps its place and takes the stronger of the two reasons (`Why` is ordered from the weakest),
// so a "Synchronize now" that comes while another survey runs is not lost but makes the waiting
// turn a forced one.
template <typename Why>
class Turns {
public:
    // Puts the box `key` in the queue, at the front when `first` is set.
    void queued(const std::string& key, Why why, bool first = false) {
        for (auto& [waiting, reason] : queue_) {
            if (waiting != key) continue;

            reason = std::max(reason, why);

            return;
        }

        if (first) queue_.emplace_front(key, why);
        else queue_.emplace_back(key, why);
    }

    // The next turn, which then runs until `finished`; nothing while one runs or none waits.
    [[nodiscard]] std::optional<std::pair<std::string, Why>> next() {
        if (busy_ || queue_.empty()) return std::nullopt;

        std::pair<std::string, Why> made = std::move(queue_.front());

        queue_.pop_front();

        busy_ = true;

        return made;
    }

    // Ends the running turn, so that the next one may start.
    void finished() { busy_ = false; }

private:
    std::deque<std::pair<std::string, Why>> queue_;
    bool busy_ = false;
};

}
