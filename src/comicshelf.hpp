#pragma once

#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "comiceditions.hpp"
#include "comics.hpp"
#include "decisions.hpp"
#include "library.hpp"
#include "shelving.hpp"

namespace twa {

struct ComicFound {
    Comic comic{};
    tal::fs::Entry entry{};
    std::string ending{};
    std::size_t pages = 0;
    bool broken = false;
    bool guessed = false;
    bool decided = false;
    bool manga = false;
    bool sealed = false;
    std::optional<ComicTold> told{};
};

struct ComicsFound {
    std::vector<ComicFound> all{};
    std::vector<tal::fs::Entry> rest{};
    std::size_t scans = 0;
};

struct ComicPages {
    std::size_t count = 0;
    int wide = 0;
    int high = 0;

    friend bool operator==(const ComicPages&, const ComicPages&) = default;
};

struct ComicThere {
    Recognized known{};
    tal::Path first{};
    std::optional<ComicTold> told{};
    ComicPages pages{};
};

[[nodiscard]] tal::Task<ComicsFound> comics_read(tal::Port<tal::fs::Files> files, tal::fs::Entry entry, std::vector<std::string> above, int now, std::vector<tal::fs::Entry>& folders);

[[nodiscard]] tal::Task<SeriesFolders> series_folders(tal::Port<tal::fs::Files> files, tal::Path root, int now);

[[nodiscard]] tal::Task<std::string> comic_home(tal::Port<tal::fs::Files> files, tal::Path root, Comic one, std::shared_ptr<SeriesFolders> folders, int now);

[[nodiscard]] ComicsFound comics_decided(ComicsFound found, const tal::Path& root, const Decisions& decisions, int now);

[[nodiscard]] tal::Task<Recognized> comics_recognized(tal::Port<tal::fs::Files> files, tal::Path root, tal::fs::Entry entry, ComicsFound found, std::shared_ptr<SeriesFolders> folders, bool converting, int now);

[[nodiscard]] std::string folder_among(const Comic& one, const SeriesFolders& folders);

[[nodiscard]] Recognized comics_shelved(std::string now, bool foldered, ShelvedComics comics);

[[nodiscard]] std::optional<Recognized> comics_retitled(Recognized known, const SeriesFolders& folders, const std::string& given, int now);

[[nodiscard]] Recognized comics_renamed(Recognized known, std::vector<Comic> as, const SeriesFolders& folders);

[[nodiscard]] Recognized comics_doubled(Recognized known, int number);

[[nodiscard]] std::string untaken(std::string to, std::set<std::string>& taken);

[[nodiscard]] std::vector<Comic> comics_of(const Recognized& known);

[[nodiscard]] ComicClues comic_clues(const Recognized& known);

[[nodiscard]] std::string comic_decision_key(const std::string& place);

[[nodiscard]] bool unnamed_scans(const Recognized& known);

[[nodiscard]] std::string comics_titled(const Recognized& known);

[[nodiscard]] tal::Task<std::vector<ShelvedVolume>> volumes_there(tal::Port<tal::fs::Files> files, tal::Path root, std::string folder, int now);

[[nodiscard]] tal::Task<tal::Bytes> comic_cover(tal::Port<tal::fs::Files> files, tal::Path where);

[[nodiscard]] tal::Task<std::optional<ComicTold>> comic_info(tal::Port<tal::fs::Files> files, tal::Path where, int now);

[[nodiscard]] tal::Task<ComicPages> comic_pages(tal::Port<tal::fs::Files> files, tal::Path where);

[[nodiscard]] tal::Task<std::optional<ComicThere>> comic_there(tal::Port<tal::fs::Files> files, tal::Path root, tal::fs::Entry entry, bool converting, int now);

[[nodiscard]] std::string numbers_said(const std::vector<Comic>& all);

[[nodiscard]] std::string comic_field_said(ComicField field);

[[nodiscard]] std::string field_value_said(ComicField field, const std::string& value);

[[nodiscard]] std::vector<ComicChange> changes_together(const std::map<std::string, std::vector<ComicChange>>& all);

[[nodiscard]] std::string gaps_said(const ComicGaps& gaps);

[[nodiscard]] std::string gap_numbers(ComicForm form, int from, int to);

[[nodiscard]] std::string gap_said(ComicForm form, int from, int to);

[[nodiscard]] std::vector<std::string> unevenness_said(const ComicGaps& gaps);

}
