#pragma once

#include <filesystem>
#include <memory>
#include <optional>

#include "talcite/form.hpp"
#include "twa/hooked.hpp"
#include "twa/shelf.hpp"

namespace twa::ui {

class LibraryDialog : public Hooked<talcite::ui::Form> {
public:
    LibraryDialog(std::filesystem::path root, shelf::Inspection guess, std::optional<shelf::Library> known);

    ~LibraryDialog() override;

    [[nodiscard]] shelf::Library value() const;

    [[nodiscard]] bool forgotten() const;

    [[nodiscard]] bool changed() const;

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
