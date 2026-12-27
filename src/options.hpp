#pragma once

#include <array>
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/node.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/settings.hpp"
#include "tal/views.hpp"

#include "card.hpp"
#include "filter.hpp"
#include "folder.hpp"
#include "skins.hpp"
#include "translations.hpp"
#include "vetting.hpp"
#include "view.hpp"

namespace twa {

class Tiles;

struct OptionsAltered : tal::Event {};

struct SkinTried : tal::Event {};

struct TranslationsRead : tal::Event {};

struct ImdbChanged : tal::Event {};

struct ImdbState {
    std::optional<std::string> date{};
    std::optional<int> loading{};
    bool crew = false;
    bool named = false;

    friend bool operator==(const ImdbState&, const ImdbState&) = default;
};

struct LayoutOption {
    std::string id;
    bool shown = true;
};

inline constexpr std::string_view tmdb_secret = "twa: TMDB";

inline constexpr std::array<std::string_view, 13> source_ids{"tmdb", "wikidata", "tvmaze", "anilist", "imdb", "musicbrainz", "acoustid", "coverart", "bn", "openlibrary", "bn-comics", "anilist-manga", "comicvine"};

struct SourceOption {
    std::string id;
    bool on = true;

    friend bool operator==(const SourceOption&, const SourceOption&) = default;
};

[[nodiscard]] std::string source_named(std::string_view id);

inline constexpr int fewest_kept = 10;
inline constexpr int most_kept = 10000;

inline constexpr int fewest_reads = 1;

inline constexpr int most_reads = 32;

struct KeyEntry {
    std::string id;
    std::string text;
    bool line = false;
};

enum class CardStart { current, home, computer };

enum class Restored { all, folders, none };

enum class Trashless { ask, skip, erase };

struct Rule {
    std::string name;
    std::string application;
    std::string program;

    friend bool operator==(const Rule&, const Rule&) = default;
};

enum class LinkKind { shortcut, symbolic };

struct Editor {
    tal::Path program;
    bool console = false;

    friend bool operator==(const Editor&, const Editor&) = default;
};

class Options {
public:
    Options();

    explicit Options(std::shared_ptr<tal::Settings> settings);

    Options(const Options&) = delete;
    Options& operator=(const Options&) = delete;

    [[nodiscard]] tal::Settings& settings() const { return *settings_; }

    [[nodiscard]] std::vector<LayoutOption> layouts() const;

    [[nodiscard]] std::vector<std::string> offered() const;

    bool toggle(std::size_t at);

    bool shift(std::size_t at, bool up);

    bool move_layout(std::size_t from, std::size_t to);

    [[nodiscard]] std::vector<SourceOption> sources() const;

    bool switch_source(std::size_t at);

    void turn_on(std::string_view source);

    bool move_source(std::size_t from, std::size_t to);

    void tell_touched() const;

    [[nodiscard]] std::map<std::string, Rule, std::less<>> rules() const;

    [[nodiscard]] std::optional<Rule> rule_for(std::string_view extension) const;

    void rule(std::string_view extension, Rule one);

    void unrule(std::string_view extension);

    [[nodiscard]] Filtering filtering() const;

    void set_filtering(Filtering how);

    [[nodiscard]] std::optional<tal::Key> key(std::string_view id) const;

    [[nodiscard]] std::optional<tal::Key> builtin_key(std::string_view id) const;

    [[nodiscard]] bool key_changed(std::string_view id) const;

    [[nodiscard]] bool key_flawed(std::string_view id) const;

    void set_key(std::string_view id, std::optional<tal::Key> one);

    void reset_key(std::string_view id);

    [[nodiscard]] const std::vector<KeyEntry>& catalogue() const { return catalogue_; }

    void set_catalogue(std::vector<KeyEntry> entries);

    [[nodiscard]] int journal_most() const;

    void set_journal_most(int most);

    [[nodiscard]] int reads(bool network) const;

    void set_reads(bool network, int many);

    [[nodiscard]] std::vector<tal::Path> favourites() const;

    void set_favourites(const std::vector<tal::Path>& all);

    [[nodiscard]] std::string console_shell() const;

    [[nodiscard]] Vetting vetting() const;

    void set_endings(Lot list, const std::vector<std::string>& endings);

    [[nodiscard]] Furnish furnish() const;

    void furnish(const Furnish& one);

    void set_console_shell(std::string_view program);

    [[nodiscard]] Editor editor() const;

    void set_editor(const Editor& one);

    [[nodiscard]] static std::vector<LinkKind> link_kinds();

    [[nodiscard]] LinkKind link_kind() const;

    void set_link_kind(LinkKind kind);

    [[nodiscard]] CardStart card_start() const;

    void set_card_start(CardStart one);

    [[nodiscard]] Restored restored() const;

    void set_restored(Restored one);

    [[nodiscard]] Listing listing() const;

    void set_listing(const Listing& how);

    [[nodiscard]] Sorting sorting() const;

    void set_sorting(Sorting how);

    [[nodiscard]] bool trash_asks() const;

    void set_trash_asks(bool on);

    [[nodiscard]] bool erase_asks() const;

    void erase_asks(bool on);

    [[nodiscard]] Trashless trashless() const;

    void set_trashless(Trashless how);

    [[nodiscard]] std::string pack_format() const;

    void set_pack_format(std::string ending);

    [[nodiscard]] Login login() const;

    void set_login(Login how);

    [[nodiscard]] std::string language() const;

    void set_language(std::string_view code);

    [[nodiscard]] const Skins& skins() const { return *skins_; }

    void set_skins(std::shared_ptr<const Skins> given);

    [[nodiscard]] const Translations& translations() const { return *translations_; }

    [[nodiscard]] std::shared_ptr<const Translations> translations_held() const { return translations_; }

    void set_translations(std::shared_ptr<const Translations> given);

    [[nodiscard]] std::string skin() const;

    void set_skin(std::string_view name);

    [[nodiscard]] bool unicode() const;

    void set_unicode(bool on);

    [[nodiscard]] const std::optional<std::string>& tried() const { return tried_; }

    void try_skin(std::optional<std::string> name);

    [[nodiscard]] const Skin& shown_skin() const;

    [[nodiscard]] const ImdbState& imdb() const { return imdb_; }

    void set_imdb(ImdbState given);

    template <typename E>
    [[nodiscard]] tal::Hook on(tal::Fn<E> what) {
        return bell_.on<E>(std::move(what));
    }

private:
    template <typename T>
    void settle(tal::Setting<T> one, const T& value);

    void tell_altered() const;

    void set_rules(const std::map<std::string, Rule, std::less<>>& all);

    std::shared_ptr<tal::Settings> settings_;
    std::vector<KeyEntry> catalogue_;
    std::shared_ptr<const Skins> skins_;
    std::shared_ptr<const Translations> translations_;
    std::optional<std::string> tried_;
    ImdbState imdb_;
    tal::Bell bell_;
};

[[nodiscard]] tal::Path texts_folder(const Options& options);

enum class OptionsPart { look, language, layouts, panes, removing, library, network, keys, opening, journal, console, reading, sources, sieve, furnish };

class OptionsCard : public Card {
public:
    explicit OptionsCard(std::shared_ptr<Options> options, OptionsPart part = OptionsPart::look);

    [[nodiscard]] static std::shared_ptr<OptionsCard> restored(std::shared_ptr<Options> options, const tal::json::Value& record);

    [[nodiscard]] std::string kind() const override { return "options"; }

    [[nodiscard]] std::string title() const override;

    [[nodiscard]] bool programmed() const override { return true; }

    [[nodiscard]] tal::json::Value saved() const override;

    [[nodiscard]] std::shared_ptr<View> viewed() override;

    [[nodiscard]] Options& options() const { return *options_; }

    [[nodiscard]] OptionsPart part() const { return part_; }

    void set_part(OptionsPart one);

    [[nodiscard]] bool removal() const { return removal_; }

    void set_removal(bool asked);

    void ask(OptionAsked::What what, std::string id) const;

    void place(tal::Port<tal::fs::Files> files, tal::Path folder);

    void relook();

    [[nodiscard]] const std::vector<tal::fs::Share>& kept() const { return kept_; }

    void keep_places(std::vector<tal::fs::Share> places);

    void forget(const tal::fs::Share& one) const;

    [[nodiscard]] const tal::Port<tal::fs::Files>& files() const { return files_; }

    [[nodiscard]] const std::optional<tal::Path>& folder() const { return folder_; }

private:
    std::shared_ptr<Options> options_;
    OptionsPart part_;
    tal::Port<tal::fs::Files> files_;
    std::optional<tal::Path> folder_;
    std::vector<tal::fs::Share> kept_;
    bool removal_ = false;
};

class OptionSheet;

class OptionsView : public View {
public:
    explicit OptionsView(std::shared_ptr<OptionsCard> card);

    void focus_in() override;

    [[nodiscard]] tal::List& parts() const { return *parts_; }

    [[nodiscard]] tal::Field& finder() const { return *find_; }

    [[nodiscard]] tal::List* list() const;

    [[nodiscard]] tal::Field* field() const;

    [[nodiscard]] Tiles* tiles() const;

    [[nodiscard]] std::vector<OptionSheet*> sheets() const;

private:
    class Part;
    class Look;
    class Language;
    class Layouts;
    class Choices;
    class Network;
    class Keys;
    class Opening;
    class Numbers;
    class Console;
    class Library;
    class Sources;
    class Sieve;
    class Switches;

    [[nodiscard]] OptionsCard& options_card() const;

    void sync_tree();

    void show_head();

    void show();

    tal::List* parts_ = nullptr;
    tal::Field* find_ = nullptr;
    tal::Label* title_ = nullptr;
    tal::Label* about_ = nullptr;
    tal::Label* keyline_ = nullptr;
    tal::Column* content_ = nullptr;
    Part* part_ = nullptr;
    std::size_t was_ = 0;
    tal::Hooks hooks_;
};

}
