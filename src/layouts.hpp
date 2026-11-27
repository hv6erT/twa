#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tal/geometry.hpp"
#include "tal/node.hpp"

namespace twa {

struct Shape {
    std::optional<tal::Axis> axis;
    std::vector<double> parts;
    std::vector<Shape> kids;
};

struct Layout {
    std::string id;
    Shape shape;
};

struct Seat {
    std::optional<std::size_t> pane;
    std::vector<std::size_t> joined;
};

[[nodiscard]] const std::vector<Layout>& layouts();

[[nodiscard]] const Layout* layout_of(std::string_view id);

[[nodiscard]] std::size_t panes_of(const Shape& shape);

[[nodiscard]] std::shared_ptr<tal::Node> built(const Shape& shape, const std::vector<std::shared_ptr<tal::Node>>& panes);

[[nodiscard]] std::vector<tal::Area> cells(const Shape& shape, tal::Area room);

[[nodiscard]] std::vector<Seat> seated(std::size_t had, std::size_t many, std::optional<std::size_t> chosen);

}
