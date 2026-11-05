#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/event.hpp"
#include "talcite/frame.hpp"
#include "talcite/fs.hpp"
#include "talcite/image.hpp"
#include "talcite/picture.hpp"
#include "talcite/promise.hpp"
#include "talcite/seam.hpp"
#include "talcite/viewer.hpp"
#include "twa/codecs.hpp"
#include "twa/panel.hpp"
#include "twa/shelf.hpp"

namespace twa::ui {

struct InfoState;

class Sheet;

class PosterPage;

enum class Change : std::uint8_t { name, time, rights, attributes, recognize, card, open, open_with };

class ChangeEvent : public talcite::ui::Event {
public:
    ChangeEvent(Change what, Pointed pointed) : what_(what), pointed_(std::move(pointed)) {}

    [[nodiscard]] Change what() const { return what_; }

    [[nodiscard]] const Pointed& pointed() const { return pointed_; }

private:
    Change what_;
    Pointed pointed_;
};

class InfoView : public talcite::ui::Frame {
public:
    InfoView(codecs::Readers readers, talcite::Seam<talcite::ImageProvider> images);

    ~InfoView() override;

    InfoView(const InfoView&) = delete;
    InfoView& operator=(const InfoView&) = delete;
    InfoView(InfoView&&) = delete;
    InfoView& operator=(InfoView&&) = delete;

    void look(const Pointed& what);

    void recall_at(std::filesystem::path folder);

    void reword();

    void enter();

    [[nodiscard]] const std::string& text() const;

    [[nodiscard]] const std::shared_ptr<talcite::ui::Viewer>& viewer() const { return viewer_; }

    [[nodiscard]] bool counting() const;

    [[nodiscard]] bool reading() const;

private:
    void noted();

    void rested();

    void began();

    void owned(const talcite::fs::Entry& one);

    void item_began(const shelf::Item& item, bool boxed);

    void looked_at(const std::filesystem::path& one);

    void sung_in(const std::filesystem::path& folder);

    void described_at(const std::filesystem::path& one);

    void prosed(const std::filesystem::path& one);

    void counted_from(const Pointed& what);

    [[nodiscard]] talcite::Promise<std::vector<shelf::Item>> scanned_root(shelf::Library library);

    void told();

    void folder_of(const std::filesystem::path& where, bool weigh);

    void library_of(const std::filesystem::path& where);

    [[nodiscard]] talcite::Promise<void> censused(shelf::Library library, std::shared_ptr<const std::vector<shelf::Item>> items);

    [[nodiscard]] talcite::Promise<void> seriesed(shelf::Item item);

    [[nodiscard]] talcite::Promise<void> sung(std::filesystem::path folder);

    codecs::Readers readers_;
    talcite::Seam<talcite::ImageProvider> images_;
    std::shared_ptr<Sheet> sheet_;
    std::shared_ptr<talcite::ui::Viewer> viewer_;
    std::shared_ptr<talcite::ui::Image> poster_;
    std::shared_ptr<PosterPage> page_;
    std::filesystem::path recall_folder_;
    std::unique_ptr<InfoState> state_;
    talcite::ui::Hook chosen_;
    talcite::ui::Hook roomed_;
};

}
