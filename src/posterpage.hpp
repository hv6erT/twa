#pragma once

#include <memory>

#include "talcite/event.hpp"
#include "talcite/image.hpp"
#include "talcite/node.hpp"
#include "talcite/viewer.hpp"

namespace twa::ui {

struct Room {
    int wide = 0;
    talcite::ui::Size poster{};

    friend bool operator==(const Room&, const Room&) = default;
};

[[nodiscard]] int text_column(const Room& room);

[[nodiscard]] int poster_rows(const Room& room);

class RoomEvent : public talcite::ui::Event {
public:
    explicit RoomEvent(Room room) : room_(room) {}

    [[nodiscard]] const Room& room() const { return room_; }

private:
    Room room_;
};

class PosterPage final : public talcite::ui::Node {
public:
    PosterPage(std::shared_ptr<talcite::ui::Viewer> page, std::shared_ptr<talcite::ui::Image> poster);

    [[nodiscard]] const Room& room() const { return room_; }

    [[nodiscard]] int capacity() const override { return 2; }

    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size room) const override;

protected:
    void layout(talcite::ui::Size given) override;

    void paint(talcite::Canvas& onto) const override;

private:
    [[nodiscard]] talcite::ui::Size placed(talcite::ui::Size given) const;

    std::shared_ptr<talcite::ui::Viewer> page_;
    std::shared_ptr<talcite::ui::Image> poster_;
    Room room_;
};

}
