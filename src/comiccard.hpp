#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"
#include "tal/views.hpp"

#include "chips.hpp"
#include "comiceditions.hpp"
#include "comicshelf.hpp"
#include "inquiry.hpp"
#include "itemforms.hpp"
#include "sources.hpp"
#include "taggedcard.hpp"
#include "card.hpp"

namespace twa {

class ComicCard : public TaggedCard {
public:
    enum class Stage { none, reading, ready };

    enum class Writing { none, gathering, asking, going };

    explicit ComicCard(tal::Port<tal::fs::Files> files, std::vector<std::shared_ptr<Source>> sources = {});

    ~ComicCard() override;

    [[nodiscard]] static std::shared_ptr<ComicCard> restored(tal::Port<tal::fs::Files> files, const tal::json::Value& record);

    [[nodiscard]] std::string kind() const override { return "comic"; }

    [[nodiscard]] std::string title() const override;

    [[nodiscard]] std::string sign() const override;

    [[nodiscard]] tal::json::Value saved() const override;

    [[nodiscard]] std::shared_ptr<View> viewed() override;

    [[nodiscard]] Stage stage() const { return stage_; }

    [[nodiscard]] const ComicThere& there() const { return there_; }

    [[nodiscard]] const ComicsHeard& heard() const { return heard_; }

    [[nodiscard]] const ComicsJudged& judged() const { return judged_; }

    [[nodiscard]] const ComicEdition* best() const;

    [[nodiscard]] bool asking() const { return asking_; }

    [[nodiscard]] const tal::Bytes& cover() const { return cover_; }

    [[nodiscard]] std::uint64_t pictured() const { return pictured_; }

    [[nodiscard]] const tal::Port<tal::fs::Files>& files() const override { return files_; }

    [[nodiscard]] std::string tagged_name() const override { return comics_titled(there_.known); }

    [[nodiscard]] bool showing(const tal::Path& file) const override;

    void relook() override;

    [[nodiscard]] const ComicVolume* volume() const;

    [[nodiscard]] bool single() const;

    [[nodiscard]] bool writable() const;

    [[nodiscard]] ComicTold told() const;

    [[nodiscard]] ComicTold described() const;

    [[nodiscard]] const Comic& named() const { return named_; }

    [[nodiscard]] Writing writing() const { return writing_; }

    [[nodiscard]] const std::string& trouble() const { return trouble_; }

    [[nodiscard]] std::size_t gathered() const { return steps_.size(); }

    bool type(ComicField field, std::string text);

    void write();

    void answer(bool going);

    void consult(std::vector<std::shared_ptr<Source>> sources);

protected:
    void show(std::optional<tal::fs::Entry> entry) override;

    [[nodiscard]] bool fitting(const FolderCard& source) const override;

private:
    void tell_restated();

    [[nodiscard]] tal::Task<void> read(tal::fs::Entry entry, std::uint64_t generation);

    [[nodiscard]] tal::Task<void> ask_sources(std::uint64_t generation);

    [[nodiscard]] tal::Task<void> take_tagged(tal::Pending<TaggingOutcome> outcome);

    [[nodiscard]] tal::Task<void> gather(std::uint64_t generation);

    void ask_written();

    tal::Port<tal::fs::Files> files_;
    std::vector<std::shared_ptr<Source>> sources_;
    std::shared_ptr<Inquiry> inquiry_;
    std::optional<tal::fs::Entry> entry_;
    tal::Path root_;
    Library library_;
    Comic named_;
    std::map<ComicField, std::string> typed_;
    Writing writing_ = Writing::none;
    std::string trouble_;
    std::vector<Operation::Trace> steps_;
    Stage stage_ = Stage::none;
    ComicThere there_;
    ComicsHeard heard_;
    ComicsJudged judged_;
    bool asking_ = false;
    tal::Bytes cover_;
    std::uint64_t pictured_ = 0;
    std::uint64_t generation_ = 0;
    tal::Scope looks_;
    tal::Scope writes_;
    tal::Scope outcomes_;
};

class ComicView : public View {
public:
    explicit ComicView(std::shared_ptr<ComicCard> card);

    void focus_in() override;

    [[nodiscard]] ComicCard& comic_card() const;

    [[nodiscard]] std::vector<std::string> lines() const;

    [[nodiscard]] const tal::Label& title() const { return *title_; }

    [[nodiscard]] const tal::Label& standing() const { return *standing_; }

    [[nodiscard]] tal::Table& sheet() const;

    [[nodiscard]] const std::string& hint() const { return *hint_->text; }

private:
    class Lines;
    class Sheet;

    void show();

    void show_answers();

    void edit_line();

    void take_entered(const std::string& text);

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
    std::shared_ptr<tal::Action> leave_;
    std::vector<std::shared_ptr<tal::Node>> retired_;
    std::optional<ComicField> editing_;
    std::uint64_t pictured_ = 0;
    tal::Hooks hooks_;
};

}
