#include "spinner.hpp"

#include <array>
#include <chrono>
#include <string>

#include "tal/controls.hpp"
#include "tal/document.hpp"

namespace twa {

// The frame `tick` of the spinner of work under way, the frames turning one every tenth of a
// second as the views that show it step `tick`.
std::string_view spinner_frame(std::size_t tick) {
    static constexpr std::array<std::string_view, 10> frames{"⠋", "⠙", "⠹", "⠸", "⠼", "⠴", "⠦", "⠧", "⠇", "⠏"};

    return frames[tick % frames.size()];
}

// The frame of the spinner at the time `now`: the next one every tenth of a second, so that all the
// spinners on the screen turn in step.
std::string_view spinner_at(std::chrono::steady_clock::time_point now) {
    const auto tenths = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() / 100;

    return spinner_frame(static_cast<std::size_t>(tenths));
}

// The frame of the spinner now by the clock of the document `on` is in (`spinner_at`); out of a
// document the first.
std::string_view spinner_now(const tal::Node& on) {
    const tal::Document* in = on.document();

    return in != nullptr ? spinner_at(in->now()) : spinner_frame(0);
}

// The frame of the spinner at `at` in `text` turned to `frame`; whether one stood there. The frames
// are all as long, so what stands after it keeps its place.
bool frame_turned(std::string& text, std::size_t at, std::string_view frame) {
    for (std::size_t tick = 0; tick < 10; ++tick) {
        const std::string_view one = spinner_frame(tick);

        if (text.compare(at, one.size(), one) != 0 || one.size() != frame.size()) continue;

        text.replace(at, one.size(), frame);

        return true;
    }

    return false;
}

// The spinners in the labels under `within` (itself too) turned to `frame`: where a mark of the
// part "busy" starts with a frame, and in a label of the class "busy" its first frame past the
// spaces; whether any turned.
bool turn_spinners_in(tal::Node& within, std::string_view frame) {
    bool any = false;

    if (auto* label = dynamic_cast<tal::Label*>(&within)) {
        std::string text = *label->text;
        bool turned = false;

        for (const tal::Mark& one : *label->marks)
            if (one.part == "busy" && one.from < text.size()) turned = frame_turned(text, one.from, frame) || turned;

        if (!turned && label->has_class("busy")) {
            const std::size_t first = text.find_first_not_of(' ');

            turned = first != std::string::npos && frame_turned(text, first, frame);
        }

        if (turned) label->text = std::move(text);

        any = turned;
    }

    for (tal::Node& one : within.children()) any = turn_spinners_in(one, frame) || any;

    return any;
}


// The spinners among the cells of `rows` (those of the part "busy" that start with a frame) turned
// to `frame`: the first line of them and how many lines from it to the last, if there was any.
std::optional<std::pair<std::size_t, std::size_t>> rows_turned(std::vector<std::vector<tal::Entry>>& rows, std::string_view frame) {
    std::optional<std::size_t> first;
    std::size_t last = 0;

    for (std::size_t row = 0; row < rows.size(); ++row)
        for (tal::Entry& one : rows[row])
            if (one.part == "busy" && frame_turned(one.text, 0, frame)) {
                if (!first) first = row;

                last = row;
            }

    if (!first) return std::nullopt;

    return std::pair{*first, last - *first + 1};
}

}
