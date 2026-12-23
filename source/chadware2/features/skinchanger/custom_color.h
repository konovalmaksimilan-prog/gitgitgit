#pragma once

namespace CustomColor
{
    // Hooks the skin material builders already named in patterns.h and appends
    // g_vColor0..3 while a configured item is compositing. No-op if those
    // signatures are not in this client.dll.
    void Install();
    void Shutdown();
}
