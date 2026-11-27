#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/controls.hpp"
#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/key.hpp"
#include "tal/meta.hpp"
#include "tal/model.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"
#include "tal/views.hpp"

#include "following.hpp"
#include "view.hpp"

namespace twa {

enum class Field {
    marked, name, where, kind, size, modified, created, readonly, hidden, system, rights, target,
    group, reading, damaged,
    dimensions, camera, taken, place, orientation, rating, caption, keywords, author, copyright,
    duration, sampling, channels, bitrate, title, artist, album, year, genre, cover,
    video, audio, subtitles, version, pages, page_size, text_pages, bookmarks, encrypted
};

struct Property {
    Field field = Field::name;
    std::string label;
    std::string value;
    bool editable = false;
};

[[nodiscard]] std::optional<std::chrono::system_clock::time_point> stamped(std::string_view text);

[[nodiscard]] std::string rights_text(std::uint16_t rights);

[[nodiscard]] std::vector<Property> media_properties(const std::vector<std::optional<tal::meta::Description>>& described, std::size_t read, std::size_t files);

[[nodiscard]] std::optional<std::string> taken_stamp(std::string_view taken);

[[nodiscard]] std::vector<Property> properties_of(const std::vector<tal::fs::Entry>& entries, const std::vector<std::optional<tal::meta::Description>>& described, std::size_t read);

struct PropertyAsked : tal::Event {
    enum class What { toggle, set, add, copy };

    PropertyAsked(What given, Field one, std::string said = {}) : what(given), field(one), text(std::move(said)) {}

    What what;
    Field field;
    std::string text;
};

struct PropertyRefused : tal::Event {
    PropertyRefused(Field one, std::string said, std::string why) : field(one), text(std::move(said)), reason(std::move(why)) {}

    Field field;
    std::string text;
    std::string reason;
};

class InfoCard : public Following {
public:
    explicit InfoCard(tal::Port<tal::fs::Files> files, std::optional<tal::fs::Entry> entry = std::nullopt);

    ~InfoCard() override;

    [[nodiscard]] static std::shared_ptr<InfoCard> restored(tal::Port<tal::fs::Files> files, const tal::json::Value& record);

    [[nodiscard]] std::string kind() const override { return "info"; }

    [[nodiscard]] std::string title() const override;

    [[nodiscard]] tal::json::Value saved() const override;

    [[nodiscard]] std::shared_ptr<View> viewed() override;

    [[nodiscard]] const std::vector<tal::fs::Entry>& entries() const { return entries_; }

    [[nodiscard]] const std::vector<std::optional<tal::meta::Description>>& described() const { return described_; }

    [[nodiscard]] bool reading() const;

    [[nodiscard]] const tal::Port<tal::fs::Files>& files() const { return files_; }

    [[nodiscard]] std::vector<Property> properties() const;

    [[nodiscard]] std::vector<std::string> lines() const;

    [[nodiscard]] const std::set<Field>& picked() const { return picked_; }

    void pick(Field one);

    void ask(PropertyAsked::What what, Field one, std::string text = {});

    void refused(Field one, std::string text, std::string why) const;

    void relook();

    void look(tal::Path where);

protected:
    void shown(std::optional<tal::fs::Entry> entry) override;

    void marked() override;

private:
    [[nodiscard]] tal::Task<void> looked(std::vector<tal::Path> where, std::uint64_t generation);

    void held(std::vector<tal::fs::Entry> entries);

    [[nodiscard]] tal::Task<void> read(std::uint64_t generation);

    tal::Port<tal::fs::Files> files_;
    std::vector<tal::fs::Entry> entries_;
    std::vector<std::optional<tal::meta::Description>> described_;
    std::size_t read_ = 0;
    std::set<Field> picked_;
    std::uint64_t generation_ = 0;
    tal::Scope looks_;
};

class InfoView : public View {
public:
    explicit InfoView(std::shared_ptr<InfoCard> card);

    [[nodiscard]] InfoCard& info() const;

    void focus_in() override;

    [[nodiscard]] tal::Table& table() const;

    [[nodiscard]] std::vector<std::string> lines() const;

    [[nodiscard]] tal::Field* editor() const { return editor_; }

    [[nodiscard]] std::optional<Field> editing() const;

    [[nodiscard]] std::string note() const;

private:
    class Rows;
    class Sheet;

    void reshown();

    void edit(const Property& one, std::optional<std::string> text = std::nullopt, std::string why = {});

    [[nodiscard]] bool given(bool replacing = false);

    void ended();

    void keyed(tal::KeyEvent& what);

    std::shared_ptr<Rows> rows_;
    Sheet* sheet_ = nullptr;
    tal::Field* editor_ = nullptr;
    std::shared_ptr<tal::Node> gone_;
    std::string first_;
    std::string digits_;
    tal::Hooks hooks_;
    tal::Hooks editing_;
};

}
