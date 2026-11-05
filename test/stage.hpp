#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "talcite/bell.hpp"
#include "talcite/clipboard.hpp"
#include "talcite/console.hpp"
#include "talcite/event.hpp"
#include "talcite/loop.hpp"
#include "talcite/node.hpp"
#include "talcite/promise.hpp"
#include "talcite/root.hpp"
#include "talcite/snapshot.hpp"
#include "twa/source.hpp"
#include "twa/store.hpp"

[[nodiscard]] std::string read(const talcite::Snapshot& one, int y);

[[nodiscard]] bool anywhere(const talcite::Snapshot& one, std::string_view said);

[[nodiscard]] bool pictured(talcite::ui::Node& under);

[[nodiscard]] std::optional<std::vector<twa::shelf::Candidate>> linked_by(twa::shelf::Source& one, std::string_view address, twa::shelf::Kind wanted);

[[nodiscard]] std::string row(const talcite::Snapshot& one, std::string_view said);

[[nodiscard]] std::string listed(const talcite::Snapshot& one, std::string_view box, std::string_view name);

[[nodiscard]] std::string marked(const talcite::Snapshot& one, std::string_view box, std::string_view name);

[[nodiscard]] std::optional<std::pair<int, int>> metered(const talcite::Snapshot& one, std::string_view said, char32_t lit = U'\u25AC',
                                                         char32_t empty = U'\u25AC');

[[nodiscard]] std::string native(std::string_view relative);

[[nodiscard]] std::string peeked(const std::filesystem::path& where);

[[nodiscard]] talcite::ui::KeyEvent keyed(char32_t letter, talcite::ui::Mods mods = {});

bool pressed(talcite::ui::Root& top, talcite::ui::Code code, talcite::ui::Mods mods = {});

bool pressed(talcite::ui::Root& top, char32_t letter, talcite::ui::Mods mods = {});

void typed(talcite::ui::Root& top, std::string_view what);

[[nodiscard]] std::filesystem::path nooked(std::string_view name);

void stretched(const std::filesystem::path& where, std::uintmax_t size, std::error_code& why);

[[nodiscard]] bool symlinked(const std::filesystem::path& where, const std::filesystem::path& onto, bool folder = false);

void shipped(std::string_view skin);

class Bundled {
public:
    explicit Bundled(std::string_view code);

    ~Bundled();

    Bundled(const Bundled&) = delete;
    Bundled& operator=(const Bundled&) = delete;

private:
    std::filesystem::path file_;
};

class Utc {
public:
    Utc();

    ~Utc();

    Utc(const Utc&) = delete;
    Utc& operator=(const Utc&) = delete;

private:
    static void zoned(const std::optional<std::string>& one);

    std::optional<std::string> was_;
};

[[nodiscard]] bool awaited(talcite::Loop& loop, const std::function<bool()>& until);

void settled(talcite::Loop& loop, int turns = 20);

[[nodiscard]] std::string outcome(talcite::Loop& loop, talcite::Promise<void> what);

class Mute : public talcite::Console {
public:
    [[nodiscard]] std::string_view name() const override;

    [[nodiscard]] std::optional<std::string> variable(std::string_view name) const override;

    [[nodiscard]] bool lively() const override;

    [[nodiscard]] bool vt() const override;

    [[nodiscard]] std::optional<talcite::ui::Size> size() const override;

    [[nodiscard]] std::chrono::milliseconds double_click() const override;

    void raw(bool on) override;

    void write(std::string_view bytes) override;

    [[nodiscard]] std::string hear(std::optional<std::chrono::milliseconds> patience,
                                   const talcite::Bell* also) override;
};

class Pocket : public talcite::Clipboard {
public:
    std::optional<std::string> kept;
    int copies = 0;
    std::optional<talcite::Files> files;
    bool system = true;

    [[nodiscard]] std::string_view name() const override;

    [[nodiscard]] bool copy(std::string_view what) override;

    [[nodiscard]] std::optional<std::string> paste() override;

    [[nodiscard]] bool give(const talcite::Files& what) override;

    [[nodiscard]] std::optional<talcite::Files> taken() override;
};

[[nodiscard]] talcite::Seam<talcite::Console> muted();

[[nodiscard]] talcite::Seam<talcite::Clipboard> pocketed();

[[nodiscard]] const twa::Store& defaults();
