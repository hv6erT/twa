#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/elevation.hpp"
#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"
#include "tal/trouble.hpp"

namespace twa {

struct Lending {
    std::optional<tal::Port<tal::fs::Files>> files;
    std::string refusal;
};

struct RightsAsked : tal::Event {
    RightsAsked(std::string titled, tal::Port<tal::fs::Files> given, tal::Trouble met, tal::Path about) : title(std::move(titled)), files(std::move(given)), trouble(std::move(met)), where(std::move(about)) {}

    std::string title;
    tal::Port<tal::fs::Files> files;
    tal::Trouble trouble;
    tal::Path where;
    tal::Pending<Lending> lending;
};

class LentFiles : public tal::fs::Files {
public:
    [[nodiscard]] tal::Task<std::vector<tal::fs::Entry>> list(const tal::Path& folder) override { return own_->list(folder); }

    [[nodiscard]] tal::fs::Listing listing(const tal::Path& folder, std::size_t most = 256) override { return own_->listing(folder, most); }

    [[nodiscard]] tal::Task<std::vector<tal::fs::Entry>> walk(const tal::Path& folder) override { return own_->walk(folder); }

    [[nodiscard]] tal::Task<std::optional<tal::fs::Entry>> look(const tal::Path& one) override { return own_->look(one); }

    [[nodiscard]] tal::Task<std::optional<tal::Bytes>> read(const tal::Path& file, tal::fs::Range part = {}) override { return own_->read(file, part); }

    [[nodiscard]] tal::Task<void> write(const tal::Path& file, tal::Bytes what, tal::fs::Writing how = {}) override;

    [[nodiscard]] tal::Task<tal::fs::File> open(const tal::Path& file, tal::fs::Mode how = tal::fs::Mode::read) override;

    [[nodiscard]] tal::Task<void> make(const tal::Path& folder) override;

    [[nodiscard]] tal::Task<void> move(const tal::Path& from, const tal::Path& to, tal::fs::Moving how = {}) override;

    [[nodiscard]] tal::Task<void> copy(const tal::Path& from, const tal::Path& to, tal::fs::Copying how = {}) override;

    [[nodiscard]] tal::Task<void> remove(const tal::Path& what, tal::fs::Removing how = {}) override;

    [[nodiscard]] tal::Task<tal::fs::Trashed> trash(const tal::Path& what) override;

    [[nodiscard]] tal::Task<void> restore(const tal::fs::Trashed& one, tal::fs::Conflict how = tal::fs::Conflict::fail) override;

    [[nodiscard]] tal::Task<void> change(const tal::Path& what, tal::fs::Changing how) override;

    [[nodiscard]] tal::Task<void> link(const tal::Path& where, const tal::Path& onto) override;

    [[nodiscard]] tal::Task<tal::Path> canonical(const tal::Path& one) override { return own_->canonical(one); }

    [[nodiscard]] tal::Task<tal::fs::Volume> volume(const tal::Path& one) override { return own_->volume(one); }

    [[nodiscard]] tal::Task<std::vector<tal::fs::Volume>> volumes() override { return own_->volumes(); }

    [[nodiscard]] tal::Task<std::optional<tal::Path>> known(tal::fs::Known which) override { return own_->known(which); }

    [[nodiscard]] tal::Task<tal::fs::Watch> watch(const tal::Path& folder, bool deep = false) override { return own_->watch(folder, deep); }

protected:
    explicit LentFiles(tal::Port<tal::fs::Files> own) : own_(std::move(own)) {}

    [[nodiscard]] const tal::Port<tal::fs::Files>& own() const { return own_; }

    [[nodiscard]] virtual tal::Task<std::optional<tal::Port<tal::fs::Files>>> lent(tal::Trouble met) = 0;

private:
    template <typename T, typename Doing>
    [[nodiscard]] tal::Task<T> done(Doing doing);

    tal::Port<tal::fs::Files> own_;
};

class BackedFiles final : public LentFiles {
public:
    BackedFiles(tal::Port<tal::fs::Files> own, tal::Port<tal::fs::Elevation> elevation);

    [[nodiscard]] std::string_view name() const override { return "backed"; }

    void set_elevation(tal::Port<tal::fs::Elevation> one) { elevation_ = std::move(one); }

protected:
    [[nodiscard]] tal::Task<std::optional<tal::Port<tal::fs::Files>>> lent(tal::Trouble met) override;

private:
    tal::Port<tal::fs::Elevation> elevation_;
};

class AskingFiles final : public LentFiles {
public:
    AskingFiles(tal::Port<tal::fs::Files> own, std::string title);

    [[nodiscard]] std::string_view name() const override { return "asking"; }

    [[nodiscard]] bool agreed() const { return answer_ && answer_->files; }

    template <typename E>
    [[nodiscard]] tal::Hook on(tal::Fn<E> what) {
        return bell_.on<E>(std::move(what));
    }

protected:
    [[nodiscard]] tal::Task<std::optional<tal::Port<tal::fs::Files>>> lent(tal::Trouble met) override;

private:
    std::string title_;
    std::optional<Lending> answer_;
    tal::Bell bell_;
};

}
