#pragma once

#include <cstddef>
#include <cstdint>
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

#include "bookshelf.hpp"
#include "chips.hpp"
#include "editions.hpp"
#include "following.hpp"
#include "inquiry.hpp"
#include "itemforms.hpp"
#include "library.hpp"
#include "shelving.hpp"
#include "sources.hpp"
#include "view.hpp"

namespace twa {

class BookCard : public Following {
public:
    enum class Stage { none, reading, ready };

    explicit BookCard(tal::Port<tal::fs::Files> files, std::vector<std::shared_ptr<Source>> sources = {});

    ~BookCard() override;

    [[nodiscard]] static std::shared_ptr<BookCard> restored(tal::Port<tal::fs::Files> files, const tal::json::Value& record);

    [[nodiscard]] std::string kind() const override { return "book"; }

    [[nodiscard]] std::string title() const override;

    [[nodiscard]] std::string sign() const override;

    [[nodiscard]] tal::json::Value saved() const override;

    [[nodiscard]] std::shared_ptr<View> viewed() override;

    [[nodiscard]] Stage stage() const { return stage_; }

    [[nodiscard]] Holding holding() const { return library_.holding; }

    [[nodiscard]] const BookFound& found() const { return found_; }

    [[nodiscard]] const Recognized& known() const { return known_; }

    [[nodiscard]] const BooksHeard& heard() const { return heard_; }

    [[nodiscard]] const BookJudged& judged() const { return judged_; }

    [[nodiscard]] bool asking() const { return asking_; }

    [[nodiscard]] const tal::Bytes& cover() const { return cover_; }

    [[nodiscard]] const std::string& cover_name() const { return cover_name_; }

    [[nodiscard]] std::uint64_t pictured() const { return pictured_; }

    void consult(std::vector<std::shared_ptr<Source>> sources);

protected:
    void show(std::optional<tal::fs::Entry> entry) override;

    [[nodiscard]] bool fitting(const FolderCard& source) const override;

private:
    void tell_restated();

    [[nodiscard]] tal::Task<void> read(tal::fs::Entry entry, std::uint64_t generation);

    [[nodiscard]] tal::Task<void> read_cover(std::uint64_t generation);

    [[nodiscard]] tal::Task<void> ask_sources(std::uint64_t generation);

    tal::Port<tal::fs::Files> files_;
    std::vector<std::shared_ptr<Source>> sources_;
    std::shared_ptr<Inquiry> inquiry_;
    std::optional<tal::fs::Entry> entry_;
    tal::Path root_;
    Library library_;
    Stage stage_ = Stage::none;
    BookFound found_;
    Recognized known_;
    BooksHeard heard_;
    BookJudged judged_;
    bool asking_ = false;
    tal::Bytes cover_;
    std::string cover_name_;
    std::uint64_t pictured_ = 0;
    std::uint64_t generation_ = 0;
    tal::Scope looks_;
};

class BookView : public View {
public:
    explicit BookView(std::shared_ptr<BookCard> card);

    void focus_in() override;

    [[nodiscard]] BookCard& book() const;

    [[nodiscard]] std::vector<std::string> lines() const;

    [[nodiscard]] const tal::Label& title() const { return *title_; }

    [[nodiscard]] const ChipFlow& chips() const { return *chips_; }

    [[nodiscard]] const tal::Label& standing() const { return *standing_; }

private:
    class Lines;

    void show();

    std::shared_ptr<Lines> lines_;
    tal::Table* sheet_ = nullptr;
    HeadPicture* picture_ = nullptr;
    tal::Label* title_ = nullptr;
    tal::Label* year_ = nullptr;
    ChipFlow* chips_ = nullptr;
    tal::Label* standing_ = nullptr;
    std::uint64_t pictured_ = 0;
    tal::Hooks hooks_;
};

}
