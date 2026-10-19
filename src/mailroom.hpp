#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/promise.hpp"
#include "twa/event.hpp"
#include "twa/hooked.hpp"
#include "twa/mailbox.hpp"
#include "twa/panels.hpp"

namespace twa::ui {

class Panels::Mailroom {
public:
    enum class Why : std::uint8_t { refresh, arrival, written, rest, forced };

    explicit Mailroom(Panels& panels);

    void looked(const std::filesystem::path& where, Why why);

    void open_list();

private:
    class Handover;

    [[nodiscard]] mail::Post post() const;

    [[nodiscard]] talcite::Promise<mail::Post> posted(const mail::Mailbox& box) const;

    [[nodiscard]] std::optional<mail::Mailbox> named(const std::string& name) const;

    void queued(const std::string& name, Why why, bool first = false);

    void next();

    void finished();

    void handled(mail::Post post, mail::Survey survey, Why why);

    void marked(const mail::Mailbox& box, std::size_t much);

    void ask(mail::Post post, mail::Survey survey);

    void ask_drop(mail::Survey survey);

    void deliver(mail::Post post, mail::Survey survey, std::vector<mail::Choice> choices, bool quiet);

    void reread(const mail::Mailbox& box);

    void edit(mail::Mailbox box, bool known);

    void carried(const CarriedEvent& what);

    Panels& panels_;
    std::deque<std::pair<std::string, Why>> queue_;
    bool busy_ = false;
    std::map<std::string, std::size_t> waiting_;
    std::map<std::string, std::vector<mail::Difference>> declined_;
    std::optional<mail::Survey> dropping_;
    Hooks heard_;
};

}
