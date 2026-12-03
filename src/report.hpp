#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "tal/fs.hpp"
#include "tal/meta.hpp"
#include "tal/path.hpp"

namespace twa {

struct ReportField {
    std::string key;
    std::string text;
    std::string raw;

    friend bool operator==(const ReportField&, const ReportField&) = default;
};

struct ReportSection {
    std::string kind;
    std::size_t order = 0;
    std::vector<ReportField> fields;

    friend bool operator==(const ReportSection&, const ReportSection&) = default;
};

struct Report {
    std::string where;
    std::vector<ReportSection> sections;

    friend bool operator==(const Report&, const Report&) = default;
};

struct ReportLine {
    std::string text;
    bool heading = false;
    std::size_t report = 0;
    std::size_t section = 0;

    friend bool operator==(const ReportLine&, const ReportLine&) = default;
};

[[nodiscard]] std::string bytes_reported(std::uint64_t bytes);

[[nodiscard]] std::string time_reported(std::chrono::milliseconds length);

[[nodiscard]] std::string bitrate_reported(std::uint64_t bits, bool sound);

[[nodiscard]] std::string sampling_reported(std::uint32_t hertz);

[[nodiscard]] std::string grouped(std::uint64_t number);

[[nodiscard]] std::string decimal_of(std::string_view hex);

[[nodiscard]] Report report_of(const tal::fs::Entry& entry, const tal::meta::Description& one);

[[nodiscard]] std::string field_name(std::string_view key);

[[nodiscard]] std::string section_title(const ReportSection& one);

[[nodiscard]] std::string report_line(std::string_view name, std::string_view value);

[[nodiscard]] std::vector<ReportLine> report_lines(const std::vector<Report>& reports);

[[nodiscard]] std::string report_json(const std::vector<Report>& reports);

[[nodiscard]] std::string report_text(const std::vector<Report>& reports);

[[nodiscard]] tal::Path report_destination(const std::vector<tal::fs::Entry>& entries, bool json);

}
