#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/controls.hpp"
#include "tal/docs.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/layout.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "following.hpp"
#include "card.hpp"

namespace twa {

enum class Showing { nothing, folder, empty, text, image, document, media, binary, large, trouble };

class PreviewCard : public Following {
public:
    explicit PreviewCard(tal::Port<tal::fs::Files> files, std::optional<tal::fs::Entry> entry = std::nullopt);

    ~PreviewCard() override;

    [[nodiscard]] static std::shared_ptr<PreviewCard> restored(tal::Port<tal::fs::Files> files, const tal::json::Value& record);

    [[nodiscard]] std::string kind() const override { return "preview"; }

    [[nodiscard]] std::string title() const override;

    [[nodiscard]] tal::json::Value saved() const override;

    [[nodiscard]] std::shared_ptr<View> viewed() override;

    [[nodiscard]] const std::optional<tal::fs::Entry>& entry() const { return entry_; }

    [[nodiscard]] const tal::Port<tal::fs::Files>& files() const { return files_; }

    [[nodiscard]] const std::shared_ptr<tal::docs::Renderer>& renderer() const { return renderer_; }

    void set_renderer(std::shared_ptr<tal::docs::Renderer> given);

protected:
    void show(std::optional<tal::fs::Entry> entry) override;

private:
    [[nodiscard]] tal::Task<void> look_up(tal::Path where);

    tal::Port<tal::fs::Files> files_;
    std::shared_ptr<tal::docs::Renderer> renderer_;
    std::optional<tal::fs::Entry> entry_;
    tal::Scope looks_;
};

class PreviewView : public View {
public:
    explicit PreviewView(std::shared_ptr<PreviewCard> card);

    ~PreviewView() override;

    [[nodiscard]] PreviewCard& preview() const;

    void focus_in() override;

    [[nodiscard]] Showing showing() const { return showing_; }

private:
    void show_again();

    [[nodiscard]] tal::Task<void> load(tal::fs::Entry entry, std::uint64_t generation);

    void show_note(Showing what, std::string said);

    tal::Column* body_ = nullptr;
    Showing showing_ = Showing::nothing;
    std::uint64_t generation_ = 0;
    tal::Scope loads_;
    tal::Hooks hooks_;
};

}
