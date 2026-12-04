#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/meta.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "item.hpp"
#include "journal.hpp"

namespace twa {

enum class Field { nfo_title, nfo_original, nfo_year, nfo_director, nfo_genre, nfo_runtime, nfo_plot };

enum class Medium { none, photo, video, sound, pdf };

[[nodiscard]] std::optional<std::chrono::system_clock::time_point> stamped(std::string_view text);

[[nodiscard]] std::string kind_of(const tal::fs::Entry& one);

[[nodiscard]] std::string paged(const tal::meta::Sheet& one);

[[nodiscard]] std::string turned_text(std::uint8_t one);

[[nodiscard]] std::string starred(std::optional<std::int64_t> rating);

[[nodiscard]] Medium medium_of(const tal::meta::Description& one);

[[nodiscard]] std::string rights_text(std::uint16_t rights);

[[nodiscard]] std::optional<std::string> taken_stamp(std::string_view taken);

class Recognition;

struct Journaled : tal::Event {
    Journaled(Journal::Act done, std::vector<Operation::Trace> made) : act(done), traces(std::move(made)) {}

    Journal::Act act;
    std::vector<Operation::Trace> traces;
};

[[nodiscard]] std::string field_said(Field one);

[[nodiscard]] std::string_view nfo_tag(Field one);

[[nodiscard]] std::vector<Field> nfo_fields(NfoKind kind);

[[nodiscard]] std::string detail_of(const Details& from, Field one);

[[nodiscard]] std::string nfo_value(const Nfo& nfo, Field one);

[[nodiscard]] std::vector<Identity> item_identities(const Item& item, const Recognition* known);

[[nodiscard]] std::string item_standing(const Item& item, const Recognition* known);

[[nodiscard]] bool item_placed(const Item& item, const Recognition* known);

struct Itemized {
    std::optional<Item> item;
    tal::Bytes poster;
};

[[nodiscard]] tal::Task<Itemized> item_read(tal::Port<tal::fs::Files> files, tal::fs::Entry entry);

}
