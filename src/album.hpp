#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"
#include "tal/views.hpp"

#include "albums.hpp"
#include "chips.hpp"
#include "following.hpp"
#include "inquiry.hpp"
#include "itemforms.hpp"
#include "library.hpp"
#include "music.hpp"
#include "shelving.hpp"
#include "sources.hpp"
#include "view.hpp"

namespace twa {

class AlbumCard;

struct CoverAsked : tal::Event {
    explicit CoverAsked(AlbumCard& from) : card(from) {}

    AlbumCard& card;
};

struct AlbumSearchAsked : tal::Event {
    explicit AlbumSearchAsked(AlbumCard& from) : card(from) {}

    AlbumCard& card;
};

[[nodiscard]] tal::meta::Edit tags_edit(const Track& now, const Track& after);

[[nodiscard]] tal::meta::Edit tags_before(const Track& now, const tal::meta::Edit& after);

class AlbumCard : public Following {
public:
    enum class Stage { none, reading, ready, writing };

    explicit AlbumCard(tal::Port<tal::fs::Files> files, std::vector<std::shared_ptr<Source>> sources = {});

    ~AlbumCard() override;

    [[nodiscard]] static std::shared_ptr<AlbumCard> restored(tal::Port<tal::fs::Files> files, const tal::json::Value& record);

    [[nodiscard]] std::string kind() const override { return "album"; }

    [[nodiscard]] std::string title() const override;

    [[nodiscard]] std::string sign() const override;

    [[nodiscard]] tal::json::Value saved() const override;

    [[nodiscard]] std::shared_ptr<View> viewed() override;

    [[nodiscard]] bool busy() const override { return stage_ == Stage::writing; }

    [[nodiscard]] const tal::Port<tal::fs::Files>& files() const { return files_; }

    [[nodiscard]] const std::optional<tal::Path>& folder() const { return folder_; }

    [[nodiscard]] const tal::Path& root() const { return root_; }

    [[nodiscard]] Stage stage() const { return stage_; }

    [[nodiscard]] const std::string& trouble() const { return trouble_; }

    [[nodiscard]] const std::vector<Track>& tracks() const { return tracks_; }

    [[nodiscard]] const Recognized& known() const { return known_; }

    [[nodiscard]] const std::vector<AlbumRelease>& releases() const { return releases_; }

    [[nodiscard]] const AlbumJudged& judged() const { return judged_; }

    [[nodiscard]] std::optional<std::size_t> picked() const { return picked_; }

    [[nodiscard]] bool asking() const { return asking_; }

    [[nodiscard]] bool silent() const { return silent_; }

    [[nodiscard]] const std::shared_ptr<Inquiry>& inquiry() const { return inquiry_; }

    [[nodiscard]] std::vector<Identity> identities() const;

    [[nodiscard]] const tal::Bytes& cover() const { return cover_; }

    [[nodiscard]] bool cover_there() const { return cover_there_; }

    [[nodiscard]] std::uint64_t pictured() const { return pictured_; }

    [[nodiscard]] std::vector<Track> planned() const;

    [[nodiscard]] std::size_t changes() const;

    [[nodiscard]] std::size_t written() const { return written_; }

    void consult(std::vector<std::shared_ptr<Source>> sources);

    void pick(std::size_t release);

    void retitle(std::size_t track, std::string title);

    void write();

    void ask_again();

    void ask_cover();

    void ask_search();

    void take(AlbumRelease chosen);

    void relook();

protected:
    void shown(std::optional<tal::fs::Entry> entry) override;

    [[nodiscard]] bool fitting(const FolderCard& source) const override;

private:
    void restated();

    [[nodiscard]] tal::Task<void> read(tal::fs::Entry entry, std::uint64_t generation);

    [[nodiscard]] tal::Task<void> asked(std::uint64_t generation, bool again);

    [[nodiscard]] tal::Task<void> writing(std::vector<Track> after);

    tal::Port<tal::fs::Files> files_;
    std::vector<std::shared_ptr<Source>> sources_;
    std::shared_ptr<Inquiry> inquiry_;
    std::optional<tal::fs::Entry> entry_;
    std::optional<tal::Path> folder_;
    tal::Path root_;
    Stage stage_ = Stage::none;
    std::string trouble_;
    std::vector<Track> tracks_;
    Recognized known_;
    std::vector<AlbumRelease> releases_;
    AlbumJudged judged_;
    std::optional<std::size_t> picked_;
    std::map<std::size_t, std::string> typed_;
    bool asking_ = false;
    bool silent_ = false;
    tal::Bytes cover_;
    bool cover_there_ = false;
    std::uint64_t pictured_ = 0;
    std::size_t written_ = 0;
    std::uint64_t generation_ = 0;
    tal::Scope looks_;
    tal::Scope writes_;
};

class AlbumView : public View {
public:
    explicit AlbumView(std::shared_ptr<AlbumCard> card);

    void focus_in() override;

    [[nodiscard]] AlbumCard& album() const;

    [[nodiscard]] tal::Table& table() const;

    [[nodiscard]] std::vector<std::string> lines() const;

    [[nodiscard]] const HeadPicture& picture() const { return *picture_; }

    [[nodiscard]] const tal::Label& title() const { return *title_; }

    [[nodiscard]] const tal::Label& year() const { return *year_; }

    [[nodiscard]] const ChipFlow& chips() const { return *chips_; }

    [[nodiscard]] const tal::Label& standing() const { return *standing_; }

    [[nodiscard]] tal::Field* editor() const { return editor_; }

private:
    class Lines;
    class Sheet;

    void shown();

    void edit(std::size_t track);

    void ended(bool taking);

    std::shared_ptr<Lines> lines_;
    Sheet* sheet_ = nullptr;
    HeadPicture* picture_ = nullptr;
    tal::Label* title_ = nullptr;
    tal::Label* year_ = nullptr;
    ChipFlow* chips_ = nullptr;
    tal::Label* standing_ = nullptr;
    tal::Label* hint_ = nullptr;
    tal::Row* answers_ = nullptr;
    std::shared_ptr<tal::Action> save_;
    std::shared_ptr<tal::Action> cover_;
    std::shared_ptr<tal::Action> again_;
    std::shared_ptr<tal::Action> search_;
    std::vector<std::optional<std::size_t>> tracks_of_;
    std::vector<std::shared_ptr<tal::Node>> retired_;
    tal::Field* editor_ = nullptr;
    std::optional<std::size_t> editing_;
    std::uint64_t pictured_ = 0;
    tal::Hooks hooks_;
    tal::Hooks edits_;
};

}
