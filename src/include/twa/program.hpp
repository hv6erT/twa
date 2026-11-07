#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "talcite/clipboard.hpp"
#include "talcite/picture.hpp"
#include "talcite/seam.hpp"
#include "talcite/term.hpp"
#include "twa/codecs.hpp"
#include "twa/panels.hpp"
#include "twa/screens.hpp"
#include "twa/settings.hpp"
#include "twa/source.hpp"

namespace twa::ui {

class Program {
public:
    Program(talcite::Term& term, Settings& settings, codecs::Readers readers = {},
            talcite::Seam<talcite::ImageProvider> images = {},
            talcite::Seam<talcite::Clipboard> clipboard = talcite::clipboard(),
            std::vector<talcite::Seam<shelf::Source>> sources = {},
            std::vector<std::filesystem::path> asked = {}, std::filesystem::path cache = {},
            std::filesystem::path state = {});

    ~Program();

    Program(const Program&) = delete;
    Program& operator=(const Program&) = delete;
    Program(Program&&) = delete;
    Program& operator=(Program&&) = delete;

    [[nodiscard]] Panels& panels() const;

    [[nodiscard]] const Screens& screens() const;

    void fatal(const std::string& said);

    [[nodiscard]] int exit_code() const;

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
