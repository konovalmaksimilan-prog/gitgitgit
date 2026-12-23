#pragma once

// Dog's input layer. Binds are not used: jump is the command's own button bit.
// The only thing the planner asks is whether our menu is open.
namespace input {

void update(bool menu_is_open);
void set_menu_open(bool open);
bool menu_open();

} // namespace input
