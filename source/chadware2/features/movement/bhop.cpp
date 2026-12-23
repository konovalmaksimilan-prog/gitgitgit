// Subtick bhop from dog. The old worker thread that wrote JUMP_PRESS/JUMP_RELEASE into the engine +jump
// button is gone. Jump is the command's own button bit (Buttons::jump), owned by the planner in port/.
#include "bhop.h"

#include "../../config/config.h"
#include "../../utils/schema/schema.h"
#include "port/core/hooks.hpp"
#include "port/core/log.hpp"
#include "port/features/cmd_hook.hpp"
#include "port/sdk/cvars.hpp"
#include "port/sdk/game.hpp"
#include "port/sdk/offsets.hpp"

#include <Windows.h>
#include <cstdint>

namespace {

    std::atomic<bool> g_started{ false };
    std::atomic<bool> g_hooked{ false };
    std::atomic<unsigned long long> g_next_try{ 0 };
    std::atomic<unsigned long long> g_last_jump_ms{ 0 };
    template <std::uint32_t Hash>
    void take(int& slot, const char* name) {
        const std::uint32_t v = SchemaFinder::GetCached<Hash>();
        if (!v) {
            LOGW("schema miss %s, keeping dumped 0x%X", name, static_cast<unsigned>(slot));
            return;
        }
        if (slot != static_cast<int>(v)) {
            LOGI("schema %s 0x%X -> 0x%X", name, static_cast<unsigned>(slot), static_cast<unsigned>(v));
            slot = static_cast<int>(v);
        }
    }

} // namespace

void Bhop::RefreshSchema() {
    // prescan_netvars.txt is not applied. A wrong class match in that file was kept whenever schema
    // later returned 0 for the same field, and the pawn / on_ground reads then failed. Dog dump first,
    // live schema overwrites a field only when it actually has one.
    // 0 = not started, 1 = applying, 2 = done. No mutex: this runs under the command SEH guard,
    // and a lock_guard would not unwind if a schema read faults.
    static std::atomic<int> state{ 0 };
    if (state.load(std::memory_order_acquire) != 0)
        return;
    // 0 means "not in the table yet", not a real offset. Schema::init runs on the first present,
    // which can be after this DLL's command hook is already live, so keep the dog dump until then.
    if (SchemaFinder::GetCached<hash_32_fnv1a_const("C_BaseEntity->m_iHealth")>() == 0)
        return;
    int expected = 0;
    if (!state.compare_exchange_strong(expected, 1, std::memory_order_acq_rel))
        return;

#define TAKE(cls, field, def) take<hash_32_fnv1a_const(#cls "->" #field)>(off::cls##_##field, #cls "->" #field);
    SCHEMA_FIELDS(TAKE)
#undef TAKE

        state.store(2, std::memory_order_release);
    LOGI("schema overlay done; fields the schema did not have kept the dog dump");
}

void Bhop::ResetStats() {
    currentSpeed.store(0.0f, std::memory_order_relaxed);
    maxSpeed.store(0.0f, std::memory_order_relaxed);
    lastJumpSpeed.store(0.0f, std::memory_order_relaxed);
    distanceTraveled.store(0.0f, std::memory_order_relaxed);
    jumpCount.store(0, std::memory_order_relaxed);
    jumpStreak.store(0, std::memory_order_relaxed);
    bestStreak.store(0, std::memory_order_relaxed);
    g_last_jump_ms.store(0, std::memory_order_relaxed);
}

void Bhop::Initialize() {
    // Present calls Poll. Scanning here races the first frame: the present hook is already enabled
    // when InstallPresentBootstrap reaches this, and a failed call_once used to stick forever.
}
void Bhop::UpdateStats(float speed, bool jumpedThisTick) {
    currentSpeed.store(speed, std::memory_order_relaxed);
    float prev = maxSpeed.load(std::memory_order_relaxed);
    while (speed > prev && !maxSpeed.compare_exchange_weak(prev, speed)) {}

    if (!jumpedThisTick)
        return;

    // Один хоп в CS длится ~0.5–0.7 c. Всё, что чаще 250 мс, — это тики одного и того же прыжка.
    const unsigned long long now = GetTickCount64();
    unsigned long long last = g_last_jump_ms.load(std::memory_order_relaxed);
    if (now - last < 250)
        return;
    if (!g_last_jump_ms.compare_exchange_strong(last, now))
        return;

    lastJumpSpeed.store(speed, std::memory_order_relaxed);

    jumpCount.fetch_add(1, std::memory_order_relaxed);
    const int streak = jumpStreak.fetch_add(1, std::memory_order_relaxed) + 1;
    int best = bestStreak.load(std::memory_order_relaxed);
    while (streak > best && !bestStreak.compare_exchange_weak(best, streak)) {}
}
void Bhop::Poll() {
    if (g_hooked.load(std::memory_order_acquire))
        return;
    const unsigned long long now = GetTickCount64();
    if (now < g_next_try.load(std::memory_order_relaxed))
        return;
    g_next_try.store(now + 500, std::memory_order_relaxed);

    if (!g_started.exchange(true, std::memory_order_acq_rel)) {
        bhopEnabled.store(Config::bhop, std::memory_order_relaxed);
        logger::init();
        cvars::init();
    }
    RefreshSchema();
    if (!game::init())
        return;
    // vtable slot only. hooks::init() is MinHook and must not run: Shutdown would then MH_Uninitialize
    // and tear down the skinchanger's hooks. g_mh_ready stays false.
    if (cmdhook::install()) {
        g_hooked.store(true, std::memory_order_release);
        LOGI("subtick bhop hook is live");
    }
}

void Bhop::Shutdown() {
    if (g_hooked.exchange(false, std::memory_order_acq_rel))
        hooks::shutdown();
    if (g_started.exchange(false, std::memory_order_acq_rel))
        logger::shutdown();
}
