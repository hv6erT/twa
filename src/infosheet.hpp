#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/archive.hpp"
#include "talcite/fs.hpp"
#include "talcite/mark.hpp"
#include "talcite/meta.hpp"
#include "talcite/skin.hpp"
#include "twa/clash.hpp"
#include "twa/infoview.hpp"
#include "twa/plan.hpp"
#include "twa/shelf.hpp"

#include "census.hpp"
#include "meter.hpp"
#include "posterpage.hpp"
#include "prose.hpp"

namespace twa::ui {

struct Said {
    std::string label;
    bool fact = false;
    Inked text;
    std::vector<Change> changes{};
    bool beside = false;
};

using Facts = std::vector<Said>;

struct Chance {
    std::size_t line = 0;
    std::size_t from = 0;
    std::size_t upto = 0;
    Change what = Change::name;
};

struct Written {
    std::string text;
    std::vector<talcite::ui::Mark> marks;
    std::vector<Chance> chances{};
};

struct Changeable {
    bool name = false;
    bool time = false;
    bool rights = false;
};

struct FolderCount {
    std::size_t files = 0;
    std::size_t folders = 0;
};

struct Song {
    std::filesystem::path where;
    std::string title;
    std::optional<std::chrono::milliseconds> length;
    std::uintmax_t size = 0;
};

[[nodiscard]] Written written(const Facts& all, const Room& room = {});

[[nodiscard]] bool same(const Written& one, const Written& two);

void ruled(Facts& into, const std::string& title, const Inked& badge, const talcite::ui::Skin& skin);

void fact(Facts& into, std::string label, Inked value, std::vector<Change> changes = {});

void line(Facts& into, Inked text);

void buttons(Facts& into, std::vector<Change> changes);

void paragraph(Facts& into, std::string_view text, const Room& room);

void beside_poster(Facts& into, std::size_t from);

[[nodiscard]] bool roomy(const Room& room);

[[nodiscard]] Inked inked(std::string_view text, const std::string& role = {});

[[nodiscard]] std::vector<Inked> framed(std::uint32_t wide, std::uint32_t high, const std::string& label, bool outlined,
                                        const talcite::ui::Skin& skin);

[[nodiscard]] std::vector<Inked> sampled(std::uint32_t rate, std::uint16_t depth, const talcite::ui::Skin& skin);

void beside(Facts& into, const std::vector<Inked>& left, std::size_t left_wide, const std::vector<Inked>& right);

[[nodiscard]] Inked barred(double fraction, std::size_t cells, const std::string& role, const talcite::ui::Skin& skin);

[[nodiscard]] Inked stacked(const std::vector<std::pair<std::string, std::size_t>>& parts, std::size_t cells, const talcite::ui::Skin& skin);

[[nodiscard]] Inked sparked(const std::vector<std::size_t>& values, const std::string& role, const talcite::ui::Skin& skin);

[[nodiscard]] std::string lasted(std::chrono::milliseconds much);

[[nodiscard]] std::string ratio_of(std::uint32_t wide, std::uint32_t high);

[[nodiscard]] std::string pdf_date(std::string_view said);

void file_facts(Facts& into, const talcite::fs::Entry& one, const std::string& owner, const std::string& group, const talcite::ui::Skin& skin,
                Changeable can = {});

void archive_facts(Facts& into, const talcite::archive::Archive& archive, const std::filesystem::path& place, const talcite::fs::Entry* one,
                   const talcite::archive::Member* member, const talcite::ui::Skin& skin);

void folder_facts(Facts& into, const std::filesystem::path& where, const talcite::fs::Entry* one, std::optional<std::uintmax_t> weight,
                  const std::optional<FolderCount>& contents, const std::string& owner, const std::string& group, const talcite::ui::Skin& skin,
                  std::size_t beat, Changeable can = {}, bool brief = false);

void headline(Facts& into, const shelf::Item& one, const std::optional<shelf::Judgment>& judgment, const talcite::ui::Skin& skin,
              const Room& room);

void item_facts(Facts& into, const shelf::Item& one, const std::optional<shelf::Judgment>& judgment, const talcite::ui::Skin& skin,
                bool changeable = false, const Room& room = {});

void plot_facts(Facts& into, const shelf::Item& one, const talcite::ui::Skin& skin, const Room& room);

void named_by_layout(Facts& into);

void picture_facts(Facts& into, const shelf::Look& one, const talcite::ui::Skin& skin);

void sound_facts(Facts& into, const shelf::Look& one, const talcite::ui::Skin& skin);

void subtitle_facts(Facts& into, const shelf::Look& one, const talcite::ui::Skin& skin);

void content_facts(Facts& into, const shelf::Look& one, const talcite::ui::Skin& skin);

void track_facts(Facts& into, const shelf::Look& one, const std::optional<shelf::Judgment>& judgment, bool shelved,
                 const talcite::ui::Skin& skin);

void album_facts(Facts& into, const std::vector<Song>& songs, const std::filesystem::path& current, bool complete,
                 const talcite::ui::Skin& skin, std::size_t beat);

void document_facts(Facts& into, const talcite::meta::Description& told, const talcite::ui::Skin& skin);

void prose_facts(Facts& into, const Prose& one, const talcite::ui::Skin& skin);

void volume_facts(Facts& into, const std::filesystem::path& where, const std::optional<talcite::fs::Volume>& volume,
                  const talcite::ui::Skin& skin, bool brief = false);

void episode_facts(Facts& into, const std::vector<shelf::Episode>& episodes, const Pictures& pictures, const talcite::ui::Skin& skin,
                   std::size_t beat);

void library_facts(Facts& into, const Census& census, const shelf::Library& library, const talcite::ui::Skin& skin, std::size_t beat);

}
