#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/event.hpp"
#include "talcite/frame.hpp"
#include "talcite/node.hpp"
#include "twa/directorytree.hpp"
#include "twa/hooked.hpp"
#include "twa/shortcuts.hpp"

namespace twa::ui {

class TreeEvent : public talcite::ui::Event {
public:
    TreeEvent(Twig act, std::filesystem::path folder) : act_(act), folder_(std::move(folder)) {}

    [[nodiscard]] Twig act() const { return act_; }

    [[nodiscard]] const std::filesystem::path& folder() const { return folder_; }

private:
    Twig act_;
    std::filesystem::path folder_;
};

class FolderEvent : public talcite::ui::Event {
public:
    explicit FolderEvent(std::filesystem::path folder) : folder_(std::move(folder)) {}

    [[nodiscard]] const std::filesystem::path& folder() const { return folder_; }

private:
    std::filesystem::path folder_;
};

class FileEvent : public talcite::ui::Event {
public:
    explicit FileEvent(std::filesystem::path file) : file_(std::move(file)) {}

    [[nodiscard]] const std::filesystem::path& file() const { return file_; }

private:
    std::filesystem::path file_;
};

class ListingEvent : public talcite::ui::Event {
public:
    explicit ListingEvent(std::filesystem::path folder) : folder_(std::move(folder)) {}

    [[nodiscard]] const std::filesystem::path& folder() const { return folder_; }

private:
    std::filesystem::path folder_;
};

class TreeView : public Hooked<talcite::ui::Frame> {
public:
    explicit TreeView(std::shared_ptr<const DirectoryTree> tree);

    ~TreeView() override;

    TreeView(const TreeView&) = delete;
    TreeView& operator=(const TreeView&) = delete;
    TreeView(TreeView&&) = delete;
    TreeView& operator=(TreeView&&) = delete;

    void keys(Twigs given);

    [[nodiscard]] const Twigs& keys() const;

    void follow(const std::filesystem::path& folder);

    void select(const std::filesystem::path& folder);

    [[nodiscard]] std::filesystem::path selected();

    void dynamic(bool given);

    [[nodiscard]] bool dynamic() const;

    void hidden(bool given);

    [[nodiscard]] bool hidden() const;

    void enter();

    [[nodiscard]] bool entered() const;

    [[nodiscard]] bool searching() const;

    [[nodiscard]] const std::string& sought() const;

    void acted(Twig act);

    void aimed(std::filesystem::path rest);

    [[nodiscard]] bool aiming() const;

    void programs();

    [[nodiscard]] bool filing() const;

    void files(const std::filesystem::path& folder, const std::vector<DirectoryTree::Child>& found);

    [[nodiscard]] std::optional<std::filesystem::path> file();

    void open();

    void reword();

    [[nodiscard]] std::vector<std::filesystem::path> shown();

    [[nodiscard]] const std::shared_ptr<talcite::ui::Node>& body() const;

    void aside(std::shared_ptr<talcite::ui::Node> one);

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
