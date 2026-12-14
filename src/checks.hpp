#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/checksums.hpp"
#include "tal/clock.hpp"
#include "tal/fs.hpp"
#include "tal/meta.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/progress.hpp"
#include "tal/task.hpp"

namespace twa {

struct Checked {
    bool sound = false;
    tal::meta::Check::Verdict verdict = tal::meta::Check::Verdict::unsupported;
    std::uint64_t frames = 0;
    std::uint64_t damaged = 0;
    std::optional<std::uint64_t> damaged_at;
    std::optional<std::chrono::milliseconds> damaged_when;
    std::optional<std::uint64_t> samples;
    std::string sound_md5;
    std::optional<double> loudness;
    std::optional<double> peak;
    std::vector<std::uint32_t> histogram;
    std::string crc32;
    std::string md5;
    std::string sha1;
    std::string sha256;
    std::string sha512;
    std::chrono::system_clock::time_point when;

    friend bool operator==(const Checked&, const Checked&) = default;
};

[[nodiscard]] tal::meta::Loudness loudness_of(const Checked& one);

[[nodiscard]] const std::string& sum_of(const Checked& one, tal::checksums::Kind kind);

class Checks {
public:
    explicit Checks(std::size_t most = 20000);

    Checks(const Checks&) = delete;
    Checks& operator=(const Checks&) = delete;

    [[nodiscard]] bool read(std::string_view text);

    [[nodiscard]] std::string written() const;

    void keep(tal::Port<tal::fs::Files> files, tal::Path file);

    [[nodiscard]] std::optional<Checked> find(const tal::fs::Entry& one) const;

    void put(const tal::fs::Entry& one, Checked made);

    void carry(const tal::fs::Entry& before, const tal::fs::Entry& after);

    [[nodiscard]] std::size_t size() const { return kept_.size(); }

    [[nodiscard]] bool saving() const { return saving_; }

private:
    struct Kept {
        std::uint64_t size = 0;
        std::int64_t modified = 0;
        Checked checked;
        std::uint64_t order = 0;
    };

    using Age = std::pair<std::chrono::system_clock::time_point, std::uint64_t>;

    [[nodiscard]] const Kept* found(const tal::fs::Entry& one) const;

    void stored(std::string where, Kept made);

    void save();

    [[nodiscard]] tal::Task<void> saved();

    std::size_t most_;
    std::map<std::string, Kept, std::less<>> kept_;
    std::map<Age, std::string> aged_;
    std::uint64_t order_ = 0;
    tal::Port<tal::fs::Files> files_;
    tal::Path file_;
    bool keeping_ = false;
    bool saving_ = false;
    bool again_ = false;
    tal::Scope scope_;
};

struct Beside {
    std::string file;
    std::string kind;
    std::string sum;
    std::optional<bool> agrees;

    friend bool operator==(const Beside&, const Beside&) = default;
};

[[nodiscard]] std::vector<std::pair<std::string, std::string>> sums_in(std::string_view text, std::string_view kind);

[[nodiscard]] std::string kind_of_sums(std::string_view name);

[[nodiscard]] std::vector<Beside> beside_of(const std::vector<std::pair<std::string, std::string>>& files, std::string_view name);

[[nodiscard]] std::optional<bool> agreeing(const Beside& one, const Checked& checked);

[[nodiscard]] tal::Task<std::vector<Beside>> sums_beside(tal::Port<tal::fs::Files> files, tal::fs::Entry entry);

[[nodiscard]] std::optional<std::string> compared(std::string_view given, const Checked& checked);

[[nodiscard]] std::string clean_sum(std::string_view given);

[[nodiscard]] tal::Task<Checked> checked_whole(tal::Port<tal::fs::Files> files, tal::fs::Entry entry, bool sound, tal::Progress& progress, tal::Port<tal::Clock> clock = {});

}
