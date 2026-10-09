#pragma once

#include <vector>

#include "talcite/diff.hpp"
#include "twa/plan.hpp"

namespace twa::ui {

// Gałąź napisów Lang dla przyczyny planu: „plan", „undo" albo „redo".
[[nodiscard]] const char* branch(shelf::Cause cause);

// Wiersze widoku różnic dla jednej pozycji planu — w oknie planu i w podglądzie okna historii.
[[nodiscard]] std::vector<talcite::ui::DiffRow> rowed(const shelf::Placement& one, shelf::Cause cause);

}
