// The subtick bhop: the planner in bhop_core.hpp (the user's subtick bhop.txt), fed from the game and written back into the command.
#include "bhop.hpp"

#include "../config.hpp"
#include "../core/log.hpp"
#include "../input.hpp"
#include "../sdk/cvars.hpp"
#include "../../bhop.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace feat {
namespace {

bhop::Controller g_controller;
bool g_warned_clock = false;

// The command's existing steps as the planner sees them: when, and whether it is a jump button step (those are dropped while the
// planner owns the jump; every other step - other buttons, analog movement, view deltas - is kept as it is).
std::vector<bhop::NativeStep> read_native(const sdk::BaseCmd& base) {
    std::vector<bhop::NativeStep> out;
    const int n = base.subtick_count();
    out.reserve(n > 0 ? static_cast<size_t>(n) : 0);
    for (int i = 0; i < n; ++i) {
        uint8_t* s = base.subtick(i);
        bhop::NativeStep step;
        if (s) {
            const uint32_t bits = *reinterpret_cast<uint32_t*>(s + sdk::layout::kStepHasBits);
            step.when = (bits & sdk::layout::kStepHasWhen) ? *reinterpret_cast<float*>(s + sdk::layout::kStepWhen) : 0.f;
            step.jump = (bits & sdk::layout::kStepHasButton) && *reinterpret_cast<uint64_t*>(s + sdk::layout::kStepButton) == sdk::Buttons::jump;
        }
        out.push_back(step);
    }
    return out;
}

// A time the movement code recorded (tick + fraction), or none when it has not recorded one (a tick below 0). The movement code stamps
// these with the ticks of the commands it ran, so one later than this command's own tick cannot be in the same numbering: it is left
// out rather than allowed to block every press (and logged once).
std::optional<bhop::Time> recorded(int tick, float fraction, std::int64_t now, const char* what) {
    if (tick < 0)
        return std::nullopt;
    if (tick > now) {
        if (!g_warned_clock) {
            g_warned_clock = true;
            LOGW("bhop: the last %s is stamped tick %d, after this command's tick %lld - left out", what, tick, static_cast<long long>(now));
        }
        return std::nullopt;
    }
    return bhop::Time{tick, fraction};
}

} // namespace

void reset_bhop() { g_controller.reset(); }

void run_bhop_with(Ctx& c, const BhopTrace& trace) {
    using sdk::Buttons;
    const Env& e = *c.env;

    // The tick this command runs on, in the numbering the movement code stamps the landing and the jump press with (the jump bug uses
    // the same clock).
    std::int64_t tick = c.base.client_tick();
    if (tick <= 0)
        tick = game::tick_count();
    // The tick's own velocity and origin when they still match the predicted pawn.
    // On a listen server (lobby with bots) the networked sample and the predicted
    // pawn are the same, so the trace is unchanged. On a matchmaking client the
    // networked sample lags by the latency. Tracing from it lands early, the jump
    // is sent while the server still has you in the air, and that hop comes out short.
    const float velGap = std::fabs(c.s.tick_vel.z - c.s.vel.z);
    const float originGap = (c.s.tick_origin - c.s.origin).length();
    const bool netAgrees = c.s.has_tick && velGap < 30.f && originGap < 4.f;
    const sdk::Vec3 vel = netAgrees ? c.s.tick_vel : c.s.vel;
    const sdk::Vec3 origin = netAgrees ? c.s.tick_origin : c.s.origin;

    bhop::Frame frame;
    frame.command = static_cast<std::uint32_t>(c.cmd.sequence());
    frame.tick = tick;
    frame.readable = c.s.valid && tick > 0;
    frame.enabled = true;                  // checked by the caller
    frame.held = c.holding(Buttons::jump); // what the player is doing, not what earlier features wrote
    frame.movement_allowed = !input::menu_open();
    frame.grounded = c.s.on_ground;
    frame.falling = vel.z < 0.f;
    frame.jump_owned_elsewhere = false;
    frame.penalty = e.jump_spam_penalty;
    frame.actual_press = recorded(c.s.jump_press_tick, c.s.jump_press_frac, tick, "jump press");
    frame.landed = recorded(c.s.landed_tick, c.s.landed_frac, tick, "landing");

    bhop::Motion motion;
    motion.origin = {origin.x, origin.y, origin.z};
    motion.velocity = {vel.x, vel.y, vel.z};
    motion.hull.mins = {c.s.mins.x, c.s.mins.y, c.s.mins.z};
    motion.hull.maxs = {c.s.maxs.x, c.s.maxs.y, c.s.maxs.z};
    motion.gravity = e.gravity;
    motion.gravity_scale = c.s.gravity_scale;
    motion.standable_normal = e.standable_normal;

    const std::vector<bhop::NativeStep> native = read_native(c.base);

    bool owns = false, down = false;
    const auto write = [&](const bhop::Batch& batch) {
        sdk::StepSpec specs[bhop::capacity];
        for (size_t i = 0; i < batch.count; ++i) {
            const bhop::Step& s = batch.steps[i];
            if (s.source >= 0)
                specs[i] = {s.source, s.when, 0, false};
            else
                specs[i] = {-1, s.when, Buttons::jump, s.down};
        }
        if (!sdk::subtick_replace(c.base, specs, batch.count))
            return false;
        // While the planner owns the jump, the button the command ends the tick with is its own: held after its press, up otherwise.
        if (batch.owns_jump)
            set_button(c, Buttons::jump, batch.jump_down);
        owns = batch.owns_jump;
        down = batch.jump_down;
        return true;
    };

    // The controller keeps the last press / first press / follow-up; it only decides on a new command number.
    const bhop::Result result = g_controller.run_with_prediction(frame, motion, std::span<const bhop::NativeStep>(native.data(), native.size()), trace, write);
    if (result == bhop::Result::restore_required) {
        g_controller.reset(); // the command number went backwards (new map / reconnect): start over
        return;
    }
    if (result != bhop::Result::written || !owns)
        return;
    c.bhop_active = true; // the other features keep their hands off the jump button this tick
    if (down) {
        c.jump_this_tick = true;
        c.fired_bhop = true;
    }
}

// Subtick bhop (bhop_core.hpp). Holding jump: on the ground it presses at the start of the tick; falling onto a surface this tick it
// presses just after the predicted touchdown; a landing that did not take off gets the follow-up press. Between presses the jump is up.
void run_bhop(Ctx& c) {
    if (!cfg::active(cfg::get().bhop))
        return;
    if (!game::ok(game::Sig::SubtickStepAlloc) || !game::ok(game::Sig::RepeatedAddAlloc)) {
        // The subtick arena was not resolved. Still drive the command's own jump bit: press on the
        // ground, release in the air. This does not write the engine +jump button.
        static bool noted = false;
        if (!noted) {
            noted = true;
            LOGW("subtick alloc signatures missing; jump is the command bit (ground press, air release)");
        }
        if (!c.holding(sdk::Buttons::jump) || input::menu_open())
            return;
        const bool down = c.s.on_ground;
        set_button(c, sdk::Buttons::jump, down);
        c.bhop_active = true;
        if (down) {
            c.jump_this_tick = true;
            c.fired_bhop = true;
        }
        return;
    }

    const BhopTrace trace = [&](const bhop::Vec3& a, const bhop::Vec3& b, const bhop::Hull& h) -> std::optional<bhop::Hit> {
        game::TraceOut t;
        if (!game::trace_hull(c.s.pawn, c.s.ms, sdk::Vec3{a.x, a.y, a.z}, sdk::Vec3{b.x, b.y, b.z}, sdk::Vec3{h.mins.x, h.mins.y, h.mins.z},
                              sdk::Vec3{h.maxs.x, h.maxs.y, h.maxs.z}, t))
            return std::nullopt;
        // The engine trace exposes all-solid; a start inside solid always comes back with fraction 0, which the planner rejects.
        return bhop::Hit{t.fraction, {t.normal.x, t.normal.y, t.normal.z}, t.all_solid, t.all_solid};
    };
    run_bhop_with(c, trace);
}

namespace {

float air_or(const char* name, float fallback, float lo, float hi) {
    const float v = cvars::get_float(name, fallback);
    return (v >= lo && v <= hi) ? v : fallback;
}

// Drop mouse-yaw and WASD deltas on the steps this command already has. The base
// yaw and sidemove written below are the move the server should integrate.
void mute_air_steps(const sdk::BaseCmd& base) {
    using namespace sdk::layout;
    const int n = base.subtick_count();
    for (int i = 0; i < n; ++i) {
        uint8_t* s = base.subtick(i);
        if (!s)
            continue;
        uint32_t& bits = *reinterpret_cast<uint32_t*>(s + kStepHasBits);
        if (bits & (kStepHasFwd | kStepHasLeft | kStepHasYaw)) {
            *reinterpret_cast<float*>(s + kStepFwdDelta) = 0.f;
            *reinterpret_cast<float*>(s + kStepLeftDelta) = 0.f;
            *reinterpret_cast<float*>(s + kStepYawDelta) = 0.f;
            bits &= ~(kStepHasFwd | kStepHasLeft | kStepHasYaw);
        }
        if ((bits & kStepHasButton) == 0)
            continue;
        const uint64_t button = *reinterpret_cast<uint64_t*>(s + kStepButton);
        if ((button & sdk::Buttons::move_keys()) || button == sdk::Buttons::sprint) {
            bits &= ~(kStepHasButton | kStepHasPressed);
        }
    }
}

} // namespace

bool run_airstrafe(Ctx& c) {
    if (!cfg::active(cfg::get().bhop))
        return false;
    if (!c.holding(sdk::Buttons::jump) || input::menu_open() || c.s.on_ground || !c.base.has_view())
        return false;

    const sdk::Vec3 vel = c.s.vel;
    const float speed = vel.length2d();
    if (!(speed > 40.f) || !std::isfinite(speed))
        return false;

    static int side = 1;
    static std::int64_t sideTick = -2;
    if (c.tick != sideTick) {
        sideTick = c.tick;
        const bool left = c.holding(sdk::Buttons::moveleft);
        const bool right = c.holding(sdk::Buttons::moveright);
        if (left != right)
            side = left ? 1 : -1;
    }

    // Wish a hair inside the air-accelerate cap: cos(theta) = (wish - accel*wish*dt) / speed.
    // Sidemove is 90 degrees off the view, so the view sits (theta - 90) off the velocity.
    const float wish = air_or("sv_air_max_wishspeed", 30.f, 1.f, 200.f);
    const float airAccel = air_or("sv_airaccelerate", 12.f, 0.1f, 1000.f);
    const float add = airAccel * wish * sdk::kTickInterval;
    const float along = std::clamp((wish - add) / speed, -1.f, 1.f);
    const float theta = std::acos(along) * sdk::kRad2Deg;
    const float velYaw = std::atan2(vel.y, vel.x) * sdk::kRad2Deg;
    const float yaw = sdk::normalize_yaw(velYaw + static_cast<float>(side) * (theta - 90.f));
    if (!c.base.set_view_yaw(yaw))
        return false;

    c.base.set_forward(0.f);
    c.base.set_left(side > 0 ? 1.f : -1.f);

    using sdk::Buttons;
    set_button(c, Buttons::forward, false);
    set_button(c, Buttons::back, false);
    set_button(c, Buttons::sprint, false);
    set_button(c, Buttons::moveleft, side > 0);
    set_button(c, Buttons::moveright, side < 0);
    mute_air_steps(c.base);
    Bhop::autoStrafeEnabled.store(true, std::memory_order_relaxed);
    return true;
}

} // namespace feat
