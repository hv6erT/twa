#pragma once

#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/clipboard.hpp"
#include "tal/desktop.hpp"
#include "tal/process.hpp"
#include "tal/secrets.hpp"
#include "tal/executor.hpp"
#include "tal/fs.hpp"
#include "tal/geometry.hpp"
#include "tal/controls.hpp"
#include "tal/node.hpp"
#include "tal/http.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/settings.hpp"
#include "tal/task.hpp"
#include "tal/testing.hpp"

#include "web.hpp"

#define QUIETED(loop) UNTIL((loop), ::tal::pool().idle() && ::tal::io().idle() && !(loop).turn())

namespace twa::trial {

class Slow : public tal::fs::Files {
public:
    explicit Slow(std::shared_ptr<tal::fs::Memory> memory) : memory_(std::move(memory)) {}

    [[nodiscard]] std::string_view name() const override { return "slow"; }

    void hold() { held_ = true; }

    std::map<std::string, std::uint64_t> sizes;

    std::map<std::string, std::optional<std::chrono::system_clock::time_point>> born;

    std::vector<std::pair<std::string, tal::fs::Range>> reads;

    void release();

    void freeze() { frozen_ = true; }

    void thaw();

    bool trashless = false;

    std::chrono::milliseconds late{0};

    std::size_t portion = 0;

    bool rest_held = false;

    bool rest_broken = false;

    bool remote = false;

    bool rightless = false;

    bool volumes_held = false;

    std::uint64_t volume_size = 0;

    std::uint64_t volume_free = 0;

    bool known_held = false;

    bool unwatched = false;

    std::map<std::string, std::string> roots;

    std::vector<tal::fs::Volume> added;

    std::set<std::string> guarded;

    bool fastening = false;

    std::vector<tal::fs::Connection> connected;

    std::map<std::string, std::string> shared;

    std::set<std::string> locked;

    std::set<std::string> offline;

    std::set<std::string> silent;

    std::set<std::string> held_folders;

    std::set<std::string> held_files;

    bool admits = true;

    bool windowless = false;

    std::string login;

    int logged = 0;

    bool remembered = false;

    int prompted = 0;

    int prompted_again = 0;

    [[nodiscard]] int waiting() const { return waiting_; }

    [[nodiscard]] int stalled() const { return stalled_; }

    [[nodiscard]] tal::Task<std::vector<tal::fs::Entry>> list(const tal::Path& folder) override { return do_list(folder); }

    [[nodiscard]] tal::Task<std::vector<tal::fs::Entry>> walk(const tal::Path& folder) override { return do_walk(folder); }

    [[nodiscard]] tal::Task<std::optional<tal::fs::Entry>> look(const tal::Path& one) override { return do_look(one); }

    [[nodiscard]] tal::fs::Listing listing(const tal::Path& folder, std::size_t most = 256) override;

    [[nodiscard]] tal::Task<std::optional<tal::Bytes>> read(const tal::Path& file, tal::fs::Range part = {}) override { return do_read(file, part); }

    [[nodiscard]] tal::Task<void> write(const tal::Path& file, tal::Bytes what, tal::fs::Writing how = {}) override { return do_write(file, std::move(what), std::move(how)); }

    [[nodiscard]] tal::Task<tal::fs::File> open(const tal::Path& file, tal::fs::Mode how = tal::fs::Mode::read) override { return do_open(file, how); }

    [[nodiscard]] tal::Task<void> make(const tal::Path& folder) override { return do_make(folder); }

    [[nodiscard]] tal::Task<void> move(const tal::Path& from, const tal::Path& to, tal::fs::Moving how = {}) override { return do_move(from, to, how); }

    [[nodiscard]] tal::Task<void> copy(const tal::Path& from, const tal::Path& to, tal::fs::Copying how = {}) override { return do_copy(from, to, how); }

    [[nodiscard]] tal::Task<void> remove(const tal::Path& what, tal::fs::Removing how = {}) override { return do_remove(what, how); }

    [[nodiscard]] tal::Task<tal::fs::Trashed> trash(const tal::Path& what) override { return do_trash(what); }

    [[nodiscard]] tal::Task<void> restore(const tal::fs::Trashed& one, tal::fs::Conflict how = tal::fs::Conflict::fail) override { return do_restore(one, how); }

    [[nodiscard]] tal::Task<std::vector<tal::fs::Binned>> binned() override { return memory_->binned(); }

    [[nodiscard]] tal::Task<void> erase(const tal::fs::Trashed& one) override { return do_erase(one); }

    [[nodiscard]] tal::Task<tal::fs::Watch> watch_trash() override;

    [[nodiscard]] tal::Task<void> change(const tal::Path& what, tal::fs::Changing how) override { return do_change(what, std::move(how)); }

    [[nodiscard]] tal::Task<void> link(const tal::Path& where, const tal::Path& onto) override { return do_link(where, onto); }

    [[nodiscard]] tal::Task<tal::Path> canonical(const tal::Path& one) override { return memory_->canonical(one); }

    [[nodiscard]] tal::Task<tal::fs::Volume> volume(const tal::Path& one) override { return do_volume(one); }

    [[nodiscard]] tal::Task<std::vector<tal::fs::Volume>> volumes() override;

    [[nodiscard]] tal::Task<std::optional<tal::Path>> known(tal::fs::Known which) override;

    [[nodiscard]] tal::Task<tal::fs::Watch> watch(const tal::Path& folder, bool deep = false) override { return do_watch(folder, deep); }

    [[nodiscard]] tal::Task<std::vector<tal::fs::Connection>> connections() override;

    [[nodiscard]] tal::Task<tal::Path> reach(tal::fs::Share one) override;

    [[nodiscard]] tal::Task<tal::Path> connect(tal::fs::Share one, bool again) override;

    [[nodiscard]] tal::Task<tal::Path> connect(tal::fs::Share one, std::string user, std::string password, bool remember) override;

    [[nodiscard]] tal::Task<std::vector<std::string>> shares(tal::fs::Share server) override;

private:
    [[nodiscard]] tal::Task<std::vector<tal::fs::Entry>> do_list(tal::Path folder);

    [[nodiscard]] tal::Task<std::optional<tal::Bytes>> do_read(tal::Path file, tal::fs::Range part);

    [[nodiscard]] tal::Task<tal::fs::Watch> do_watch(tal::Path folder, bool deep);

    [[nodiscard]] tal::Task<std::vector<tal::fs::Entry>> do_walk(tal::Path folder);

    [[nodiscard]] tal::Task<std::optional<tal::fs::Entry>> do_look(tal::Path one);

    [[nodiscard]] tal::Task<tal::fs::Volume> do_volume(tal::Path one);

    [[nodiscard]] tal::Task<void> do_move(tal::Path from, tal::Path to, tal::fs::Moving how);

    [[nodiscard]] tal::Task<void> do_copy(tal::Path from, tal::Path to, tal::fs::Copying how);

    [[nodiscard]] tal::Task<void> do_write(tal::Path file, tal::Bytes what, tal::fs::Writing how);

    [[nodiscard]] tal::Task<void> do_remove(tal::Path what, tal::fs::Removing how);

    [[nodiscard]] tal::Task<tal::fs::Trashed> do_trash(tal::Path what);

    [[nodiscard]] tal::Task<tal::fs::File> do_open(tal::Path file, tal::fs::Mode how);

    [[nodiscard]] tal::Task<void> do_make(tal::Path folder);

    [[nodiscard]] tal::Task<void> do_change(tal::Path what, tal::fs::Changing how);

    [[nodiscard]] tal::Task<void> do_link(tal::Path where, tal::Path onto);

    [[nodiscard]] tal::Task<void> do_restore(tal::fs::Trashed one, tal::fs::Conflict how);

    [[nodiscard]] tal::Task<void> do_erase(tal::fs::Trashed one);

    std::shared_ptr<tal::fs::Memory> memory_;
    [[nodiscard]] tal::Task<void> stall();

    [[nodiscard]] tal::Task<void> wait_at_gate();

    void refuse_guarded(const tal::Path& one) const;

    [[nodiscard]] tal::Task<void> refuse_fastened(tal::Path what);

    friend class Parted;

    std::vector<tal::Pending<void>> gates_;
    std::vector<tal::Pending<void>> dams_;
    bool held_ = false;
    bool frozen_ = false;
    int waiting_ = 0;
    int stalled_ = 0;
};

class ScriptedWeb : public twa::Web {
public:
    struct Line {
        std::string piece;
        int status = 200;
        std::string body;
        std::vector<tal::net::Header> headers{};
        int times = -1;
    };

    [[nodiscard]] std::string_view name() const override { return "scripted"; }

    [[nodiscard]] tal::Task<tal::net::Response> fetched(tal::net::Request one) override;

    void hold() { held_ = true; }

    void pass() { held_ = false; }

    void release();

    std::vector<Line> script;
    std::vector<tal::net::Request> asked;

private:
    bool held_ = false;
    std::vector<tal::Pending<void>> gates_;
};

struct Desk {
    Desk();

    ~Desk();

    Desk(const Desk&) = delete;
    Desk& operator=(const Desk&) = delete;

    void make_folder(std::string_view where);

    void write_file(std::string_view where, std::string_view text);

    void remove(std::string_view where);

    tal::Loop loop;
    std::shared_ptr<tal::fs::Memory> memory = std::make_shared<tal::fs::Memory>();
    std::shared_ptr<Slow> slow = std::make_shared<Slow>(memory);
    std::shared_ptr<tal::ScriptedClipboard> clipboard = std::make_shared<tal::ScriptedClipboard>();
    std::shared_ptr<tal::Scripted> processes = std::make_shared<tal::Scripted>(loop);
    std::shared_ptr<tal::ScriptedDesktop> desktop = std::make_shared<tal::ScriptedDesktop>();
    std::shared_ptr<tal::fs::Files> before = tal::defaults().held<tal::fs::Files>();
    std::shared_ptr<tal::MemorySecrets> secrets = std::make_shared<tal::MemorySecrets>();
    std::shared_ptr<tal::Secrets> secrets_before = tal::defaults().held<tal::Secrets>();
    std::shared_ptr<ScriptedWeb> web = std::make_shared<ScriptedWeb>();
    std::shared_ptr<twa::Web> web_before = tal::defaults().held<twa::Web>();
    std::shared_ptr<tal::Processes> processes_before = tal::defaults().held<tal::Processes>();
};

[[nodiscard]] std::shared_ptr<tal::Settings> settings_of(Desk& desk, std::optional<std::string_view> text = std::nullopt);

[[nodiscard]] std::string mp3(const std::vector<std::pair<std::string, std::string>>& frames);

[[nodiscard]] std::string mp3(const std::vector<std::pair<std::string, std::string>>& frames, std::chrono::milliseconds length);

[[nodiscard]] std::string film_mkv();

[[nodiscard]] std::string keep_settings(Desk& desk, const tal::Settings& settings);

[[nodiscard]] tal::Spot spot_of(const tal::Node& one);

[[nodiscard]] const tal::Button* button_said(const tal::Node& within, const std::string& said);

[[nodiscard]] char32_t menu_letter(std::string_view id, bool folder = false);

[[nodiscard]] bool spinner_first(std::string_view text);

[[nodiscard]] std::string toward(const std::string& carried, const std::string& where);

[[nodiscard]] std::string held(const std::string& said);

}
