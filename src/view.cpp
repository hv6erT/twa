#include "view.hpp"

namespace twa {

// Tells `Retitled` to the view's own hooks: its title changed, and the tab that shows it takes the
// new one.
void View::retitled() {
    Retitled told;

    notified(told);
}

}
