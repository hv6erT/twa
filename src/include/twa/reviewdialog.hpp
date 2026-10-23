#pragma once

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "talcite/event.hpp"
#include "talcite/form.hpp"
#include "talcite/picture.hpp"
#include "talcite/seam.hpp"
#include "twa/hooked.hpp"
#include "twa/plan.hpp"
#include "twa/store.hpp"

namespace twa::ui {

struct Resumed {
    std::vector<std::pair<std::filesystem::path, shelf::Change>> changes;
    std::map<std::filesystem::path, bool> ticks;
    std::set<std::filesystem::path> answered;
    bool widened = false;
};

class ApartEvent : public talcite::ui::Event {
public:
    ApartEvent(std::filesystem::path folder, Resumed resumed) : folder_(std::move(folder)), resumed_(std::move(resumed)) {}

    [[nodiscard]] const std::filesystem::path& folder() const { return folder_; }

    [[nodiscard]] const Resumed& resumed() const { return resumed_; }

private:
    std::filesystem::path folder_;
    Resumed resumed_;
};

class RecheckEvent : public talcite::ui::Event {
public:
    explicit RecheckEvent(Resumed resumed) : resumed_(std::move(resumed)) {}

    [[nodiscard]] const Resumed& resumed() const { return resumed_; }

private:
    Resumed resumed_;
};

class ReviewDialog : public Hooked<talcite::ui::Form> {
public:
    ReviewDialog(const Store& settings, shelf::Plan plan, std::optional<shelf::Search> search = {},
                 talcite::Seam<talcite::ImageProvider> images = {}, std::optional<Resumed> resumed = {});

    ~ReviewDialog() override;

    [[nodiscard]] std::optional<shelf::Plan> chosen() const;

    [[nodiscard]] const shelf::Plan& plan() const;

    [[nodiscard]] bool asking() const;

    void finished(std::string said);

    void keep_in_phase(talcite::ui::Hook one);

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
