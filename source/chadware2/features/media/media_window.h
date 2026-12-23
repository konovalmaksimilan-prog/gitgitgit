#pragma once
// Floating media window. Hooks and WndProc read this without pulling ImGui.
// `capture` means the cursor is over the window or a drag/resize is in progress.
// Holding Alt frees the cursor even before the first hover: CS2's relative mouse
// mode pins it to the center, so a hover cannot start otherwise.
#include <Windows.h>
#include <atomic>

namespace MediaWindow {

inline std::atomic<bool> enabled{ false };
inline std::atomic<bool> capture{ false };
inline std::atomic<float> x{ 0.f };
inline std::atomic<float> y{ 0.f };
inline std::atomic<float> w{ 0.f };
inline std::atomic<float> h{ 0.f };

inline bool alt_held()
{
    return (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
}

inline void set_rect(float px, float py, float pw, float ph)
{
    x.store(px, std::memory_order_relaxed);
    y.store(py, std::memory_order_relaxed);
    w.store(pw, std::memory_order_relaxed);
    h.store(ph, std::memory_order_relaxed);
}

inline bool hit(float px, float py)
{
    const float X = x.load(std::memory_order_relaxed);
    const float Y = y.load(std::memory_order_relaxed);
    const float W = w.load(std::memory_order_relaxed);
    const float H = h.load(std::memory_order_relaxed);
    return W > 1.f && H > 1.f && px >= X && py >= Y && px < X + W && py < Y + H;
}

// Menu-closed cursor unlock. Alt is checked here so the lock drops the same
// frame the key goes down, before the render thread has seen a hover.
inline bool wants_cursor()
{
    if (!enabled.load(std::memory_order_relaxed))
        return false;
    if (alt_held())
        return true;
    return capture.load(std::memory_order_relaxed);
}

} // namespace MediaWindow
