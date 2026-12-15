#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "item.hpp"
#include "library.hpp"
#include "shelving.hpp"
#include "stepping.hpp"
#include "tidying.hpp"

namespace twa {

struct Tallied : tal::Event {};

struct FinishAsked : tal::Event {
    FinishAsked(tal::Port<tal::fs::Files> through, tal::Path library, std::shared_ptr<TidyLog> held, bool onward)
        : files(std::move(through)), root(std::move(library)), log(std::move(held)), forward(onward) {}

    tal::Port<tal::fs::Files> files;
    tal::Path root;
    std::shared_ptr<TidyLog> log;
    bool forward;
};

struct Reshelved : tal::Event {
    enum class What { rows, retold, folder };

    explicit Reshelved(What said) : what(said) {}

    What what;
};

class FolderShelf {
public:
    FolderShelf(tal::Port<tal::fs::Files> files, const std::vector<tal::fs::Entry>& entries);

    FolderShelf(const FolderShelf&) = delete;
    FolderShelf& operator=(const FolderShelf&) = delete;

    void shelve(tal::Path folder);

    void leave();

    void mark_again() { again_ = true; }

    [[nodiscard]] Found found() const { return found_; }

    [[nodiscard]] const Recognition* recognition() const { return recognition_.get(); }

    [[nodiscard]] std::shared_ptr<const Recognition> shared() const { return recognition_; }

    [[nodiscard]] bool admits(const tal::fs::Entry& one) const;

    void consult(std::vector<std::shared_ptr<Source>> sources);

    void ask_again();

    void set_reads(Reads how);

    [[nodiscard]] const Reads& at_once() const { return at_once_; }

    [[nodiscard]] std::optional<Standing> sifted() const { return sift_; }

    void sift(std::optional<Standing> one);

    void give_up_recognition();

    [[nodiscard]] const TidyLog* interrupted() const { return interrupted_.get(); }

    void resume();

    void take_back();

    void postpone();

    [[nodiscard]] const std::optional<Aged>& aged() const { return aged_; }

    [[nodiscard]] bool erasing() const { return erasing_; }

    void erase_aged();

    void spare_aged();

    void spare(std::shared_ptr<std::set<std::string>> roots);

    void hold(std::shared_ptr<const std::set<std::string>> roots);

    template <typename E>
    [[nodiscard]] tal::Hook on(tal::Fn<E> what) {
        return bell_.on<E>(std::move(what));
    }

private:
    [[nodiscard]] tal::Task<void> find_library(tal::Path folder, std::uint64_t generation);

    [[nodiscard]] tal::Task<void> erase_for_good(Aged aged);

    void take_recognition();

    void tell_reshelved(Reshelved::What what);

    void tell_restated();

    void tell_tallied();

    tal::Port<tal::fs::Files> files_;
    const std::vector<tal::fs::Entry>& entries_;
    tal::Path folder_;
    std::uint64_t generation_ = 0;
    std::vector<std::shared_ptr<Source>> sources_;
    Reads at_once_;
    bool again_ = false;
    Found found_ = Found::none;
    std::shared_ptr<Recognition> recognition_;
    std::optional<Standing> sift_;
    std::shared_ptr<TidyLog> interrupted_;
    bool postponed_ = false;
    std::optional<Aged> aged_;
    bool erasing_ = false;
    std::shared_ptr<std::set<std::string>> spared_ = std::make_shared<std::set<std::string>>();
    std::shared_ptr<const std::set<std::string>> held_ = std::make_shared<std::set<std::string>>();
    tal::Bell bell_;
    tal::Hook recognizing_;
    tal::Scope shelves_;
    tal::Scope erases_;
};

}
