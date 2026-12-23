#pragma once

#include <cstdint>

namespace CustomColor
{
    // Hooks the skin material builders named in patterns.h. Colour variables the
    // finish itself appends (g_vColor0..3 and their aliases) are overwritten in
    // place, then again on the builder's variable vector after it returns.
    void Install();
    void Shutdown();

    // Colour this paint kit actually carried the first time its material was built.
    // False until that variable has been seen.
    bool ObservedColor(int paintKit, int slot, std::uint32_t& rgba);
}
