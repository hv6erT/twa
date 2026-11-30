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
#include "tal/bytes.hpp"
#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/image.hpp"
#include "tal/json.hpp"
#include "tal/key.hpp"
#include "tal/meta.hpp"
#include "tal/model.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"
#include "tal/views.hpp"

#include "following.hpp"
#include "inquiry.hpp"
#include "item.hpp"
#include "journal.hpp"
#include "mediasaid.hpp"
#include "view.hpp"

namespace twa {

enum class Field {
    marked, name, where, kind, size, modified, created, readonly, hidden, system, rights, target,
    group, reading, damaged,
    dimensions, camera, taken, place, orientation, rating, caption, keywords, author, copyright,
    duration, sampling, channels, bitrate, title, artist, album, year, genre, cover,
    video, audio, subtitles, container, application, encoded, profile, frames, aspect, chroma, hdr, colours, bitrate_mode, encoder, settings, chapters, attachments, version, pages, page_size, text_pages, bookmarks, encrypted,
    item, nfo_title, nfo_original, nfo_year, nfo_director, nfo_genre, nfo_runtime, nfo_plot, nfo_foreign, nfo_fill, nfo_identify,
    identity, companion, poster, season, episode, missing, twin
};

struct Property {
    Field field = Field::name;
    std::string label;
    std::string value;
    bool editable = false;
    std::string key{};
};

[[nodiscard]] std::optional<std::chrono::system_clock::time_point> stamped(std::string_view text);

[[nodiscard]] std::string rights_text(std::uint16_t rights);

[[nodiscard]] std::vector<Property> media_properties(const std::vector<std::optional<tal::meta::Description>>& described, std::size_t read, std::size_t files);

[[nodiscard]] std::optional<std::string> taken_stamp(std::string_view taken);

[[nodiscard]] std::vector<Property> properties_of(const std::vector<tal::fs::Entry>& entries, const std::vector<std::optional<tal::meta::Description>>& described, std::size_t read);

struct PropertyAsked : tal::Event {
    enum class What { toggle, set, add, copy };

    PropertyAsked(What given, Field one, std::string said = {}, std::string keyed = {}) : what(given), field(one), text(std::move(said)), key(std::move(keyed)) {}

    What what;
    Field field;
    std::string text;
    std::string key;
};

struct PropertyRefused : tal::Event {
    PropertyRefused(Field one, std::string said, std::string why, std::string keyed = {}) : field(one), text(std::move(said)), reason(std::move(why)), key(std::move(keyed)) {}

    Field field;
    std::string text;
    std::string reason;
    std::string key;
};

class InfoCard;

class Recognition;

struct ItemAsked : tal::Event {
    enum class What { poster, fill, identify };

    ItemAsked(InfoCard& from, What given) : card(from), what(given) {}

    InfoCard& card;
    What what;
};

struct Journaled : tal::Event {
    Journaled(Journal::Act done, std::vector<Operation::Trace> made) : act(done), traces(std::move(made)) {}

    Journal::Act act;
    std::vector<Operation::Trace> traces;
};

[[nodiscard]] std::string field_said(Field one);

[[nodiscard]] std::vector<Field> nfo_fields(NfoKind kind);

[[nodiscard]] std::string nfo_value(const Nfo& nfo, Field one);

[[nodiscard]] std::vector<Identity> item_identities(const Item& item, const Recognition* known);

[[nodiscard]] std::string item_standing(const Item& item, const Recognition* known);

[[nodiscard]] bool item_placed(const Item& item, const Recognition* known);

struct Itemized {
    std::optional<Item> item;
    tal::Bytes poster;
};

[[nodiscard]] tal::Task<Itemized> item_read(tal::Port<tal::fs::Files> files, tal::fs::Entry entry);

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

    void ask(PropertyAsked::What what, Field one, std::string text = {}, std::string key = {});

    void refused(Field one, std::string text, std::string why, std::string key = {}) const;

    [[nodiscard]] const std::optional<Item>& item() const { return item_; }

    [[nodiscard]] const std::vector<Telecast>& telecasts() const { return telecasts_; }

    [[nodiscard]] const tal::Bytes& poster_picture() const { return poster_picture_; }

    [[nodiscard]] std::uint64_t pictured() const { return pictured_; }

    [[nodiscard]] std::shared_ptr<Inquiry> inquiry() const;

    [[nodiscard]] std::vector<Identity> identities() const;

    void toggle_season(int season);

    void open(const std::string& key);

    void ask_item(ItemAsked::What what);

    void describe(std::vector<std::pair<Field, std::string>> fields, std::vector<Identity> known = {});

    void relook();

    void look(tal::Path where);

protected:
    void shown(std::optional<tal::fs::Entry> entry) override;

    void marked() override;

private:
    [[nodiscard]] tal::Task<void> looked(std::vector<tal::Path> where, std::uint64_t generation);

    void held(std::vector<tal::fs::Entry> entries);

    [[nodiscard]] tal::Task<void> read(std::uint64_t generation);

    [[nodiscard]] tal::Task<void> itemized(tal::fs::Entry entry, std::uint64_t generation);

    [[nodiscard]] tal::Task<void> described_anew(std::vector<std::pair<Field, std::string>> fields, std::vector<Identity> known);

    [[nodiscard]] tal::Task<void> episode_named(std::string key, std::string title);

    [[nodiscard]] std::vector<Property> item_properties() const;

    [[nodiscard]] std::string standing_said() const;

    void journaled(Journal::Act act, std::vector<Operation::Trace> traces);

    tal::Port<tal::fs::Files> files_;
    std::vector<tal::fs::Entry> entries_;
    std::vector<std::optional<tal::meta::Description>> described_;
    std::size_t read_ = 0;
    std::set<Field> picked_;
    std::uint64_t generation_ = 0;
    std::optional<Item> item_;
    std::vector<Telecast> telecasts_;
    tal::Bytes poster_picture_;
    std::uint64_t pictured_ = 0;
    std::set<int> open_seasons_;
    tal::Scope looks_;
    tal::Scope writes_;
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

    [[nodiscard]] bool item_picked(const Property& one);

    std::shared_ptr<Rows> rows_;
    Sheet* sheet_ = nullptr;
    tal::Image* poster_ = nullptr;
    tal::Label* hint_ = nullptr;
    std::uint64_t pictured_ = 0;
    tal::Field* editor_ = nullptr;
    std::shared_ptr<tal::Node> gone_;
    std::string first_;
    std::string digits_;
    std::string key_;
    tal::Hooks hooks_;
    tal::Hooks editing_;
};

}
