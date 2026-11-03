#pragma once

#include <array>
#include <chrono>
#include <filesystem>
#include <memory>
#include <string>

#include "talcite/gauge.hpp"
#include "talcite/node.hpp"
#include "talcite/span.hpp"
#include "talcite/timer.hpp"
#include "twa/event.hpp"

namespace twa::ui {

struct Lookout {
    bool active = false;
    std::filesystem::path root;
    std::string said;
    std::chrono::steady_clock::time_point since;
};

struct Lookouts {
    Lookout library;
    Lookout drop;

    [[nodiscard]] Lookout& of(Work which);

    [[nodiscard]] const Lookout& of(Work which) const;
};

class Looking : public talcite::ui::Node {
public:
    explicit Looking(std::shared_ptr<const Lookouts> lookouts);

    [[nodiscard]] int capacity() const override;

    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size room) const override;

protected:
    void layout(talcite::ui::Size given) override;

    void paint(talcite::Canvas& onto) const override;

    using talcite::ui::Node::handle;

    bool handle(talcite::ui::ClickEvent& what) override;

private:
    struct Part {
        Work which;
        std::shared_ptr<talcite::ui::Span> text;
        std::shared_ptr<talcite::ui::Gauge> bar;
        std::shared_ptr<talcite::ui::Span> cancel;
    };

    [[nodiscard]] static std::string cancelled();

    [[nodiscard]] static int asked(const Lookout& one);

    void beating();

    std::shared_ptr<const Lookouts> lookouts_;
    std::array<Part, 2> parts_;
    talcite::ui::Timer beat_;
};

}
