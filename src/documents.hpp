#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/controls.hpp"
#include "tal/docs.hpp"
#include "tal/editing.hpp"
#include "tal/fs.hpp"
#include "tal/layout.hpp"
#include "tal/leaves.hpp"
#include "tal/meta.hpp"
#include "tal/pages.hpp"
#include "tal/task.hpp"

namespace twa {

class FileReader final : public tal::meta::Reader {
public:
    FileReader(tal::fs::File file, std::uint64_t size);

    [[nodiscard]] tal::Task<std::uint64_t> size() override;

    [[nodiscard]] tal::Task<tal::Bytes> read(std::uint64_t at, std::size_t much) override;

private:
    tal::fs::File file_;
    std::uint64_t size_;
};

class PagesText : public tal::Pager {
public:
    explicit PagesText(std::shared_ptr<tal::Text> text);

    void light(std::vector<tal::Range> all, std::optional<tal::Range> here);
};

struct Finding {
    std::size_t page = 0;
    tal::Range range;
    std::vector<tal::docs::Region> boxes;

    friend bool operator==(const Finding&, const Finding&) = default;
};

class DocumentView : public tal::Column {
public:
    DocumentView(std::shared_ptr<tal::meta::Reader> from, std::shared_ptr<tal::docs::Renderer> renderer);

    ~DocumentView() override;

    [[nodiscard]] tal::Leaves* leaves() const { return leaves_; }

    [[nodiscard]] PagesText* text() const { return text_; }

    [[nodiscard]] tal::Label& foot() const { return *foot_; }

    [[nodiscard]] tal::Field* asking() const { return field_; }

    [[nodiscard]] std::size_t page() const;

    [[nodiscard]] std::size_t pages() const;

    [[nodiscard]] const std::vector<Finding>& findings() const { return findings_; }

    [[nodiscard]] std::optional<std::size_t> finding() const { return finding_; }

    [[nodiscard]] bool ready() const { return ready_; }

    void focus_in();

private:
    enum class Asking { none, page, words };

    [[nodiscard]] tal::Task<void> open();

    [[nodiscard]] tal::Task<void> read_words();

    void answer_key(tal::KeyEvent& what);

    void ask(Asking what);

    void take_answer();

    void seek(bool keeping = false);

    void step_found(bool back, bool staying = false);

    void go_to_page(std::size_t which);

    void show_foot();

    [[nodiscard]] tal::Task<void> show_foot_soon();

    [[nodiscard]] std::vector<tal::docs::Region> boxed(std::size_t page, const tal::Hit& hit) const;

    void light_found();

    std::shared_ptr<tal::meta::Reader> from_;
    std::shared_ptr<tal::docs::Renderer> renderer_;
    std::shared_ptr<tal::docs::Document> document_;
    tal::Label* reason_ = nullptr;
    tal::Column* body_ = nullptr;
    tal::Leaves* leaves_ = nullptr;
    PagesText* text_ = nullptr;
    std::shared_ptr<tal::Text> written_;
    tal::Row* ask_ = nullptr;
    std::shared_ptr<tal::Node> gone_;
    bool focusing_ = false;
    tal::Label* ask_label_ = nullptr;
    tal::Field* field_ = nullptr;
    tal::Label* foot_ = nullptr;
    tal::Label* keys_ = nullptr;
    Asking asking_ = Asking::none;
    std::vector<std::string> words_;
    std::vector<std::vector<tal::docs::Letter>> letters_;
    std::vector<std::vector<std::size_t>> letter_starts_;
    std::vector<std::size_t> starts_;
    std::size_t pages_ = 0;
    bool wording_ = false;
    bool ready_ = false;
    std::vector<Finding> findings_;
    std::optional<std::size_t> finding_;
    std::string sought_;
    tal::Scope reads_;
    tal::Scope feet_;
    tal::Hooks hooks_;
    tal::Hooks shown_;
};

class MediaView : public tal::Row {
public:
    MediaView(std::shared_ptr<tal::meta::Reader> from, std::vector<std::string> lines);

    [[nodiscard]] tal::Image* cover() const { return cover_; }

private:
    [[nodiscard]] tal::Task<void> read_cover();

    std::shared_ptr<tal::meta::Reader> from_;
    tal::Image* cover_ = nullptr;
    tal::Scope reads_;
};

}
