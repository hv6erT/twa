#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/json.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"

namespace twa::shelf {

struct Intent {
    Step step;
    bool idle = false;
    bool stood = false;
    std::optional<Trace> before{};
};

enum class Result : std::uint8_t { done, idle, missed };

struct Outcome {
    Result result = Result::done;
    Step step{};
    Missed missed{};
};

struct Journal {
    Entry head;
    bool legacy = true;
    std::vector<std::vector<Intent>> planned;
    std::map<Address, Intent> added;
    std::map<Address, Outcome> outcomes;
    std::vector<std::size_t> started;
    std::size_t next = 0;
};

enum class Settling : std::uint8_t { known, started, all };

[[nodiscard]] std::string spelled(const std::filesystem::path& relative);

[[nodiscard]] std::filesystem::path unspelled(const std::string& said);

[[nodiscard]] std::filesystem::path relative_to(const std::filesystem::path& root, const std::filesystem::path& where);

[[nodiscard]] talcite::Bytes coded(const codecs::Json& codec, const talcite::json::Value& value);

[[nodiscard]] const std::string* member_text(const talcite::json::Value& one, std::string_view name);

[[nodiscard]] std::optional<std::int64_t> number_of(const talcite::json::Value& one, std::string_view name);

[[nodiscard]] bool flag_of(const talcite::json::Value& one, std::string_view name);

[[nodiscard]] talcite::json::Value written(const Entry& one);

[[nodiscard]] std::optional<Entry> read_entry(const talcite::json::Value& one);

[[nodiscard]] std::string file_of(std::uint64_t number);

[[nodiscard]] std::optional<std::uint64_t> number_in(const std::filesystem::path& file);

[[nodiscard]] std::optional<Trace> traced_at(const std::filesystem::path& where);

[[nodiscard]] Step left(Step step, const std::filesystem::path& where);

[[nodiscard]] talcite::Bytes planned_record(const codecs::Json& codec, std::size_t at,
                                            const std::vector<std::vector<Intent>>& planned);

[[nodiscard]] talcite::Bytes started_record(const codecs::Json& codec, std::size_t at, std::size_t placement);

[[nodiscard]] talcite::Bytes done_record(const codecs::Json& codec, std::size_t at, Address where, const Step& made);

[[nodiscard]] talcite::Bytes idle_record(const codecs::Json& codec, std::size_t at, Address where);

[[nodiscard]] talcite::Bytes missed_record(const codecs::Json& codec, std::size_t at, Address where, const Missed& why);

[[nodiscard]] talcite::Bytes added_record(const codecs::Json& codec, std::size_t at, Address where, const Intent& intent);

[[nodiscard]] talcite::Bytes alive_record(const codecs::Json& codec, std::size_t at);

void journaled(Journal& into, const codecs::Json& codec, const talcite::Bytes& bytes);

[[nodiscard]] Intent intended(const std::filesystem::path& root, Step step);

[[nodiscard]] bool resolved(const std::filesystem::path& root, std::uint64_t number, const Intent& intent);

[[nodiscard]] Entry settled(const Journal& journal, const std::filesystem::path& root, Settling how);

[[nodiscard]] std::vector<std::filesystem::path> touched_by(const Entry& entry);

[[nodiscard]] std::vector<Entry> entries_after(const std::filesystem::path& root, const codecs::Json& codec, std::uint64_t after);

}
