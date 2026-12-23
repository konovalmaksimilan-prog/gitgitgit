#pragma once
#include "../bhop.h"

// Dog's cfg surface, wired to this project's checkbox. The planner only looks at bhop.live.
namespace cfg {

struct Bind {
    int key = 0;
    int mode = 0;
    bool toggled = false;
};

struct Feature {
    bool enabled = false;
    Bind bind{};
    bool live = false;
};

struct Settings {
    bool master = true;
    Feature bhop{};
    bool paranoid = true;
};

inline Settings& get() {
    static Settings s;
    return s;
}

inline void update_binds() {
    auto& s = get();
    s.master = true;
    s.bhop.enabled = Bhop::bhopEnabled.load(std::memory_order_relaxed);
    s.bhop.live = s.master && s.bhop.enabled;
}

inline bool active(const Feature& f) { return f.live; }

} // namespace cfg
