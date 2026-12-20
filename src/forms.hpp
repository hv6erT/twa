#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/action.hpp"
#include "tal/controls.hpp"
#include "tal/key.hpp"
#include "tal/desktop.hpp"
#include "tal/event.hpp"
#include "tal/archive.hpp"
#include "tal/fs.hpp"
#include "tal/model.hpp"
#include "tal/geometry.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"
#include "tal/views.hpp"
#include "tal/window.hpp"

#include "operations.hpp"

namespace twa {

#ifdef _WIN32
inline constexpr bool windows_names = true;
#else
inline constexpr bool windows_names = false;
#endif

[[nodiscard]] std::optional<std::string> flaw(std::string_view name, bool windows = windows_names);

[[nodiscard]] std::string chosen_said(const std::vector<tal::fs::Entry>& chosen);

[[nodiscard]] std::vector<tal::fs::Entry> as_they_were(const std::vector<tal::fs::Binned>& binned);

[[nodiscard]] tal::Button* button_of(tal::Node& from, const tal::Action& one);

void make_primary(tal::Node& within, const tal::Action& one);

[[nodiscard]] tal::Hook standing(tal::Window& window, tal::Node& on);

[[nodiscard]] tal::Path folder_of(std::string_view typed);

struct KeysTold : tal::Event {
    explicit KeysTold(std::string said) : keys(std::move(said)) {}

    std::string keys;
};

struct Offer {
    std::string mark;
    std::string path;
};

struct DestinationChosen : tal::Event {
    explicit DestinationChosen(tal::Path given, std::size_t way_chosen = 0) : folder(std::move(given)), way(way_chosen) {}

    tal::Path folder;
    std::size_t way;
};

struct LinkWay {
    std::string said;
    std::string ending;
};

struct Linking {
    std::vector<LinkWay> ways;
    std::size_t usual = 0;
    std::string name;
};

class DestinationForm : public tal::Form {
public:
    DestinationForm(Operation::Kind kind, const std::vector<tal::fs::Entry>& chosen, tal::Port<tal::fs::Files> files, std::vector<Offer> offered);

    DestinationForm(Linking linking, const std::vector<tal::fs::Entry>& chosen, tal::Port<tal::fs::Files> files, std::vector<Offer> offered);

    [[nodiscard]] std::size_t way() const;

    [[nodiscard]] tal::Field& field() const { return *field_; }

    [[nodiscard]] const std::vector<Offer>& offered() const { return offered_; }

    [[nodiscard]] tal::Label& note() const { return *note_; }

    void drop_offers();

    void take_browsed(const tal::Path& folder);

    void take_pointed(const tal::Path& folder, std::size_t pane);

    void focus_first();

private:
    DestinationForm(std::string named, std::string going, const std::vector<tal::fs::Entry>& chosen, tal::Port<tal::fs::Files> files, std::vector<Offer> offered, Linking linking);

    tal::Task<void> list_folders(tal::Path folder);

    [[nodiscard]] std::string placed(const tal::Path& folder) const;

    [[nodiscard]] std::string ending() const;

    tal::Port<tal::fs::Files> files_;
    std::vector<Offer> offered_;
    std::string name_;
    std::vector<LinkWay> ways_;
    tal::Field* field_ = nullptr;
    tal::Label* ending_ = nullptr;
    tal::Choice* choice_ = nullptr;
    tal::Label* note_ = nullptr;
    std::shared_ptr<tal::Action> browse_;
    std::shared_ptr<tal::Action> go_;
    std::shared_ptr<tal::Action> cancel_;
    std::map<std::string, std::vector<std::string>> folders_;
    tal::Scope lists_;
    tal::Hook standing_;
    tal::Hooks heard_;
};

struct OutsideClicked : tal::Event {
    explicit OutsideClicked(tal::Spot where) : screen(where) {}

    tal::Spot screen;
};

struct BrowseAsked : tal::Event {
    explicit BrowseAsked(tal::Path from) : folder(std::move(from)) {}

    tal::Path folder;
};

struct OpenChosen : tal::Event {
    explicit OpenChosen(tal::Path given) : folder(std::move(given)) {}

    tal::Path folder;
};

class OpenForm : public tal::Form {
public:
    explicit OpenForm(tal::Path folder);

    [[nodiscard]] tal::Field& field() const { return *field_; }

    [[nodiscard]] tal::Label& note() const { return *note_; }

    void refuse(std::string why);

    void take_browsed(const tal::Path& folder);

    void focus_first();

private:
    tal::Field* field_ = nullptr;
    tal::Label* note_ = nullptr;
    std::shared_ptr<tal::Action> browse_;
    std::shared_ptr<tal::Action> go_;
    std::shared_ptr<tal::Action> cancel_;
    tal::Hook standing_;
    tal::Hooks heard_;
};

struct PackChosen : tal::Event {
    PackChosen(std::string given, tal::archive::Format chosen) : name(std::move(given)), format(chosen) {}

    std::string name;
    tal::archive::Format format;
};

class PackForm : public tal::Form {
public:
    PackForm(const std::vector<tal::fs::Entry>& chosen, std::string name, std::vector<tal::archive::Format> formats, tal::archive::Format usual);

    [[nodiscard]] tal::Field& field() const { return *field_; }

    [[nodiscard]] tal::archive::Format format() const;

    [[nodiscard]] tal::Action& packing() const { return *pack_; }

    void refuse(std::string why);

    void focus_first();

private:
    std::vector<tal::archive::Format> formats_;
    tal::Field* field_ = nullptr;
    tal::Label* ending_ = nullptr;
    tal::Choice* choice_ = nullptr;
    tal::Label* note_ = nullptr;
    std::shared_ptr<tal::Action> pack_;
    std::shared_ptr<tal::Action> cancel_;
    tal::Hook standing_;
    tal::Hooks heard_;
};

class QuestionForm : public tal::Form {
public:
    explicit QuestionForm(std::shared_ptr<Operation> asking);

    [[nodiscard]] const std::shared_ptr<Operation>& operation() const { return asking_; }

    [[nodiscard]] tal::Tick* always() const { return always_; }

    void focus_first();

private:
    std::shared_ptr<Operation> asking_;
    tal::Tick* always_ = nullptr;
    tal::Button* first_ = nullptr;
    tal::Hook standing_;
    std::vector<std::shared_ptr<tal::Action>> answers_;
    tal::Hooks heard_;
};

struct ProgramChosen : tal::Event {
    ProgramChosen(tal::Application chosen, bool kept) : program(std::move(chosen)), always(kept) {}

    tal::Application program;
    bool always;
};

struct ProgramNamed : tal::Event {
    explicit ProgramNamed(bool kept) : always(kept) {}

    bool always;
};

struct SystemChosen : tal::Event {};

class Programs : public tal::Model {
public:
    Programs(std::vector<tal::Application> programs, bool system);

    [[nodiscard]] std::size_t rows() const override { return programs_.size() + (system_ ? 2 : 1); }

    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override;

    [[nodiscard]] const std::vector<tal::Application>& programs() const { return programs_; }

    [[nodiscard]] bool system() const { return system_; }

private:
    std::vector<tal::Application> programs_;
    bool system_;
};

class OpenWithForm : public tal::Form {
public:
    OpenWithForm(std::string file, std::string extension, std::vector<tal::Application> programs, bool system);

    [[nodiscard]] tal::List& list() const { return *list_; }

    [[nodiscard]] tal::Tick* always() const { return always_; }

private:
    void pick(std::size_t row);

    std::shared_ptr<Programs> programs_;
    tal::List* list_ = nullptr;
    tal::Tick* always_ = nullptr;
    std::shared_ptr<tal::Action> go_;
    std::shared_ptr<tal::Action> cancel_;
    tal::Hooks heard_;
};

struct KeyGiven : tal::Event {
    KeyGiven(std::string typed, bool check) : key(std::move(typed)), checked(check) {}

    std::string key;
    bool checked;
};

struct KeyForgotten : tal::Event {};

struct KeyAbout {
    std::string source{};
    std::string secret{};
    std::string label{};
    std::string free{};
};

class KeyForm : public tal::Form {
public:
    KeyForm(std::string_view store, const KeyAbout& about);

    [[nodiscard]] tal::Field& field() const { return *field_; }

    void refuse(std::string why);

    void say_unreached(std::string why);

    void focus_first();

private:
    tal::Field* field_ = nullptr;
    tal::Label* note_ = nullptr;
    std::shared_ptr<tal::Action> save_;
    std::shared_ptr<tal::Action> unchecked_;
    bool unchecked_offered_ = false;
    std::shared_ptr<tal::Action> show_;
    std::shared_ptr<tal::Action> forget_;
    std::shared_ptr<tal::Action> cancel_;
    tal::Hook standing_;
    tal::Hooks heard_;
};

struct RemovalConfirmed : tal::Event {};

class RemovalForm : public tal::Form {
public:
    RemovalForm(std::string name, const std::vector<std::string>& lines);

    [[nodiscard]] tal::Field& field() const { return *field_; }

    [[nodiscard]] const tal::Action& removing() const { return *remove_; }

    void focus_first();

private:
    std::string name_;
    tal::Field* field_ = nullptr;
    std::shared_ptr<tal::Action> remove_;
    std::shared_ptr<tal::Action> cancel_;
    tal::Hook standing_;
    tal::Hooks heard_;
};

struct ImdbFetchAsked : tal::Event {
    ImdbFetchAsked(bool with_crew, bool with_names) : crew(with_crew), names(with_names) {}

    bool crew;
    bool names;
};

struct ImdbRemoveAsked : tal::Event {};

class ImdbForm : public tal::Form {
public:
    ImdbForm(bool held, bool crew, bool named, bool adding = false);

    void take_sizes(std::optional<std::uint64_t> files, std::optional<std::uint64_t> crew, std::optional<std::uint64_t> names);

    [[nodiscard]] std::string said() const { return *size_->text; }

    [[nodiscard]] bool ready() const { return fetch_->enabled(); }

    [[nodiscard]] tal::Tick& crew() const { return *crew_; }

    [[nodiscard]] tal::Tick& names() const { return *names_; }

private:
    void show_sum();

    tal::Label* size_ = nullptr;
    tal::Tick* crew_ = nullptr;
    tal::Tick* names_ = nullptr;
    std::shared_ptr<tal::Action> fetch_;
    std::shared_ptr<tal::Action> remove_;
    std::shared_ptr<tal::Action> cancel_;
    std::optional<std::uint64_t> files_bytes_;
    std::optional<std::uint64_t> crew_bytes_;
    std::optional<std::uint64_t> names_bytes_;
    bool sized_ = false;
    bool adding_ = false;
    tal::Hooks heard_;
};

struct LoginGiven : tal::Event {
    LoginGiven(std::string who, std::string secret, bool keep) : user(std::move(who)), password(std::move(secret)), remember(keep) {}

    std::string user;
    std::string password;
    bool remember;
};

class LoginForm : public tal::Form {
public:
    LoginForm(std::string address, std::string server, std::string user, bool rememberable);

    [[nodiscard]] tal::Field& user() const { return *user_; }

    [[nodiscard]] tal::Field& domain() const { return *domain_; }

    [[nodiscard]] tal::Field& password() const { return *password_; }

    [[nodiscard]] tal::Tick* remember() const { return remember_; }

    void refuse(std::string why);

    void focus_first();

private:
    [[nodiscard]] tal::Field& add_field(std::string label);

    tal::Field* user_ = nullptr;
    tal::Field* domain_ = nullptr;
    tal::Field* password_ = nullptr;
    tal::Tick* remember_ = nullptr;
    tal::Label* note_ = nullptr;
    std::shared_ptr<tal::Action> go_;
    std::shared_ptr<tal::Action> show_;
    std::shared_ptr<tal::Action> cancel_;
    tal::Hook standing_;
    tal::Hooks heard_;
};

struct PasswordGiven : tal::Event {
    explicit PasswordGiven(std::string secret) : password(std::move(secret)) {}

    std::string password;
};

class PasswordForm : public tal::Form {
public:
    explicit PasswordForm(std::string archive);

    [[nodiscard]] tal::Field& password() const { return *password_; }

    void refuse(std::string why);

    void focus_first();

private:
    tal::Field* password_ = nullptr;
    tal::Label* note_ = nullptr;
    std::shared_ptr<tal::Action> go_;
    std::shared_ptr<tal::Action> show_;
    std::shared_ptr<tal::Action> cancel_;
    tal::Hook standing_;
    tal::Hooks heard_;
};

struct ShortcutChosen : tal::Event {
    enum class Way { key, builtin, none };

    ShortcutChosen(Way chosen, std::optional<tal::Key> one, std::string owner) : way(chosen), key(one), from(std::move(owner)) {}

    Way way;
    std::optional<tal::Key> key;
    std::string from;
};

struct Holder {
    tal::Key key;
    std::string id;
    std::string text;
};

class RecordForm : public tal::Form {
public:
    RecordForm(std::string command, std::optional<tal::Key> now, std::optional<tal::Key> builtin, std::vector<Holder> holders);

    [[nodiscard]] std::optional<tal::Key> got() const { return got_; }

    [[nodiscard]] const Holder* holder() const { return holder_; }

private:
    void take_recorded(tal::Key one);

    void choose(ShortcutChosen::Way way);

    std::vector<Holder> holders_;
    std::optional<tal::Key> got_;
    const Holder* holder_ = nullptr;
    tal::Label* key_ = nullptr;
    tal::Label* note_ = nullptr;
    std::shared_ptr<tal::Action> assign_;
    std::shared_ptr<tal::Action> builtin_;
    std::shared_ptr<tal::Action> none_;
    std::shared_ptr<tal::Action> cancel_;
    tal::Hooks heard_;
};

}
