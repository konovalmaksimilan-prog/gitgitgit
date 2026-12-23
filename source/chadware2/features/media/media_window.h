#pragma once
// Floating media window. Hooks and WndProc read this without pulling ImGui.
// The player is clickable only while Alt is held. A plain hover must not unlock
// the cursor: in a match the buy menu owns the cursor, and taking it on hover
// then forcing relative mouse back on makes that cursor disappear.
#include <Windows.h>
#include <atomic>

namespace MediaWindow {

inline std::atomic<bool> enabled{ false };
inline std::atomic<bool> capture{ false };
inline std::atomic<float> x{ 0.f };
inline std::atomic<float> y{ 0.f };
inline std::atomic<float> w{ 0.f };
inline std::atomic<float> h{ 0.f };
// Last value the game passed to IsRelativeMouseMode, before our override.
// Restoring relative mouse is correct in a match, and wrong while the buy menu
// (or any other game UI) has asked for a cursor.
inline std::atomic<bool> game_wants_relative{ true };

inline bool alt_held()
{
    return (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
}

inline void note_game_relative(bool active)
{
    game_wants_relative.store(active, std::memory_order_relaxed);
}

inline bool should_restore_relative()
{
    return game_wants_relative.load(std::memory_order_relaxed);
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

// Cursor unlock for the floating player. Alt only: hover must not steal the
// buy-menu cursor. Alt is checked here so the lock drops the same frame the
// key goes down, before the render thread has seen a hover.
inline bool wants_cursor()
{
    return enabled.load(std::memory_order_relaxed) && alt_held();
}

} // namespace MediaWindow
