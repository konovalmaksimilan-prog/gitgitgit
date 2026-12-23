#include "input.hpp"

#include "chadware2/chadware2.h"

namespace input {

void update(bool) {}
void set_menu_open(bool) {}

bool menu_open() { return chadware.renderer.menu.showMenu; }

} // namespace input
