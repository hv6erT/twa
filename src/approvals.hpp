#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "talcite/json.hpp"
#include "talcite/promise.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/source.hpp"

namespace twa::shelf {

[[nodiscard]] std::optional<std::filesystem::path> principal(const std::filesystem::path& root, const std::filesystem::path& from);

[[nodiscard]] std::optional<std::string> printed(const std::filesystem::path& where);

class Prints {
public:
    enum class Keeping { asked, all };

    [[nodiscard]] static Prints recalled(const std::filesystem::path& root, const codecs::Json& codec);

    [[nodiscard]] std::optional<std::string> of(const std::filesystem::path& root, const std::filesystem::path& from,
                                                Listings* listings = nullptr);

    [[nodiscard]] std::optional<std::string> known(const std::filesystem::path& root, const std::filesystem::path& from,
                                                   Listings* listings = nullptr) const;

    [[nodiscard]] std::vector<std::optional<std::string>> all_of(const std::filesystem::path& root, const std::vector<std::filesystem::path>& froms,
                                                                 bool reading, const std::shared_ptr<Listings>& listings);

    [[nodiscard]] bool changed() const { return changed_; }

    [[nodiscard]] talcite::Promise<void> kept(const std::filesystem::path& root, const codecs::Json& codec, Keeping which) const;

private:
    struct Mark {
        std::int64_t size = 0;
        std::int64_t written = 0;
        std::string print;
    };

    struct Looked {
        std::string key;
        Mark mark;
        bool fresh = false;
    };

    [[nodiscard]] static std::optional<Looked> looked(const std::filesystem::path& root, const std::filesystem::path& from, Listings* listings,
                                                      const std::map<std::string, Mark>& marks, bool reading);

    std::map<std::string, Mark> marks_;
    std::set<std::string> seen_;
    bool changed_ = false;
};

[[nodiscard]] talcite::json::Value approval_value(const Approval& one);

[[nodiscard]] std::optional<Approval> approval_from(const talcite::json::Value& one);

[[nodiscard]] Approval approval_of(const Candidate& one);

[[nodiscard]] Candidate candidate_of(const Approval& one);

struct Ledger {
    std::map<std::string, Approval> approvals;
    std::uint64_t through = 0;

    [[nodiscard]] const Approval* find(const std::string& print) const;
};

void folded(Ledger& into, const Entry& entry);

struct Ledgered {
    Ledger whole;
    std::optional<Ledger> settled;
};

[[nodiscard]] Ledgered ledgered(const std::filesystem::path& root, const codecs::Json& codec, Prints& prints);

[[nodiscard]] Ledgered ledgered(const std::filesystem::path& root, const codecs::Json& codec);

[[nodiscard]] talcite::Promise<void> ledger_kept(const std::filesystem::path& root, const Ledger& ledger, const codecs::Json& codec);

[[nodiscard]] talcite::Promise<void> reprinted(std::filesystem::path root, std::vector<std::filesystem::path> places, codecs::Json codec);

}
