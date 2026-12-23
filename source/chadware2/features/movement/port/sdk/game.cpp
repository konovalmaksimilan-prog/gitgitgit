#include "game.hpp"

#include "../core/log.hpp"
#include "../core/memory.hpp"
#include "offsets.hpp"
#include "../../../../interfaces/interfaces.h"
#include "../../../../utils/offsets/offsets.h"
#include "../../../../utils/memory/patternscan/patternscan.h"

#include <Windows.h>
#include <cmath>
#include <cstring>
#include <string>

namespace game {
namespace {

enum class Mode { DIRECT, CALL, RIP };

struct SigDef {
    const char* name;
    const char* module;
    const char* pattern;
    Mode mode;
    int off;
};

constexpr SigDef kSigs[] = {
#define SIG(name, module, pattern, mode, off) {#name, module, pattern, Mode::mode, off},
#include "signatures.inc"
#undef SIG
};
static_assert(sizeof(kSigs) / sizeof(kSigs[0]) == static_cast<size_t>(Sig::Count));

uintptr_t g_addr[static_cast<size_t>(Sig::Count)] = {};
mem::Module g_client;
void** g_cmd_slot = nullptr;
uintptr_t g_crc_fn = 0;

bool resolve_one(const SigDef& d, uintptr_t& out, bool talk) {
    mem::Module m;
    if (!mem::get_module(d.module, m)) {
        if (talk)
            LOGE("sig %-18s module %s not loaded", d.name, d.module);
        return false;
    }
    size_t count = 0;
    // patterns.txt (embedded with the game-update kit) replaces a built-in byte string by the name in Patterns::All.
    // The replacement is whatever was written in that file, not a pattern made up here.
    std::string replacement;
    const char* pattern = d.pattern;
    if (const std::string* over = Offsets::PatternOverride(d.pattern)) {
        replacement = *over;
        pattern = replacement.c_str();
        LOGI("sig %-18s using patterns.txt", d.name);
    }
    const uintptr_t exact = mem::find_pattern(m, pattern, &count);
    uintptr_t hit = exact;
    if (count == 0) {
        // Exact bytes missed (a game update). FindPattern heals a Patterns::All entry once and only
        // returns an address when that looser match is unique. It does not invent a new signature.
        // The built-in string is passed so KnownSignature hits; patterns.txt is applied inside FindPattern.
        // More than one exact match is still a failure: ScanAll(..., 1) would keep the first and could hook the wrong function.
        if (std::uint8_t* again = M::FindPattern(d.module, d.pattern)) {
            const auto candidate = reinterpret_cast<uintptr_t>(again);
            if (candidate >= m.text && candidate < m.text + m.text_size) {
                hit = candidate;
                count = 1;
                LOGI("sig %-18s exact 0, %s -> %s+0x%llX", d.name, M::WasHealed(d.pattern) ? "healed" : "rescan", d.module,
                     static_cast<unsigned long long>(hit - m.base));
            } else if (talk) {
                LOGE("sig %-18s heal address outside .text", d.name);
            }
        }
    }
    if (count != 1 || !hit) {
        if (talk)
            LOGE("sig %-18s %zu matches (need exactly 1) - the game was probably updated", d.name, count);
        return false;
    }

    switch (d.mode) {
    case Mode::DIRECT:
        out = hit + d.off;
        break;
    case Mode::CALL: {
        const uintptr_t at = hit + d.off;
        if (mem::read_or<uint8_t>(at) != 0xE8) {
            if (talk)
                LOGE("sig %-18s expected E8 at +%d", d.name, d.off);
            return false;
        }
        out = mem::rel32(at + 1);
        if (out < m.text || out >= m.text + m.text_size) {
            if (talk)
                LOGE("sig %-18s call target outside .text", d.name);
            return false;
        }
        break;
    }
    case Mode::RIP:
        out = mem::rel32(hit + d.off);
        if (!m.contains(out)) {
            if (talk)
                LOGE("sig %-18s rip target outside the module", d.name);
            return false;
        }
        break;
    }
    LOGI("sig %-18s -> %s+0x%llX", d.name, d.module, static_cast<unsigned long long>(out - m.base));
    return true;
}

bool find_input_vtable(bool talk) {
    const uintptr_t fn = g_addr[static_cast<size_t>(Sig::CreateMoveCmd)];
    if (!fn || !g_client.rdata)
        return false;

    size_t pos = 0;
    for (int guard = 0; guard < 8; ++guard) {
        const uintptr_t slot = mem::find_qword(g_client.rdata, g_client.rdata_size, fn, pos);
        if (!slot)
            break;
        pos = static_cast<size_t>(slot - g_client.rdata) + 8;

        if (slot < g_client.rdata + kVtSlotCmdStage * 8)
            continue;
        const uintptr_t vt = slot - kVtSlotCmdStage * 8;

        uint64_t create_move = 0, crc = 0, rtti = 0;
        if (!mem::read(vt + kVtSlotCreateMove * 8, create_move) || !mem::read(vt + kVtSlotCrc * 8, crc) || !mem::read(vt - 8, rtti))
            continue;
        const auto in_text = [](uint64_t a) { return a >= g_client.text && a < g_client.text + g_client.text_size; };
        if (!in_text(create_move) || !in_text(crc) || rtti < g_client.rdata || rtti >= g_client.rdata + g_client.rdata_size)
            continue;

        g_cmd_slot = reinterpret_cast<void**>(slot);
        g_crc_fn = static_cast<uintptr_t>(crc);
        LOGI("CCSGOInput vtable @ client+0x%llX (cmd stage slot[%d], crc fn client+0x%llX)", static_cast<unsigned long long>(vt - g_client.base), kVtSlotCmdStage,
             static_cast<unsigned long long>(g_crc_fn - g_client.base));
        return true;
    }
    if (talk)
        LOGE("could not locate the CCSGOInput vtable");
    return false;
}

// I::Input is the same CCSGOInput the menu already resolved (MouseInputEnabled is vfunc 23 on it).
// Slot 25 is the command stage this tree already hooks. Not a new index.
// When CreateMoveCmd was resolved, the slot must be that function. When it was not, the slot is
// accepted only if it and CreateMove / the crc builder (slots 5 and 6) all sit in client.dll .text.
bool adopt_known_input(bool talk) {
    if (!I::Input || !g_client.text)
        return false;
    uintptr_t vt = 0;
    if (!mem::read(reinterpret_cast<uintptr_t>(I::Input), vt) || vt < 0x10000)
        return false;
    const uintptr_t slot = vt + static_cast<uintptr_t>(kVtSlotCmdStage) * 8;
    uint64_t cmd = 0, create_move = 0, crc = 0;
    if (!mem::read(slot, cmd) || !mem::read(vt + static_cast<uintptr_t>(kVtSlotCreateMove) * 8, create_move) ||
        !mem::read(vt + static_cast<uintptr_t>(kVtSlotCrc) * 8, crc))
        return false;
    const auto in_text = [](uint64_t a) { return a >= g_client.text && a < g_client.text + g_client.text_size; };
    if (!in_text(cmd) || !in_text(create_move) || !in_text(crc))
        return false;
    const uintptr_t wanted = g_addr[static_cast<size_t>(Sig::CreateMoveCmd)];
    if (wanted && cmd != wanted)
        return false;
    g_cmd_slot = reinterpret_cast<void**>(slot);
    g_crc_fn = static_cast<uintptr_t>(crc);
    LOGI("CCSGOInput from the existing input pointer, slot[%d] client+0x%llX%s", kVtSlotCmdStage,
         static_cast<unsigned long long>(cmd - g_client.base), wanted ? "" : " (signature missed, slot checked)");
    (void)talk;
    return true;
}

// --- SEH-guarded engine calls (no C++ objects with destructors in these frames) ---------------------------------
uintptr_t call_local_pawn(uintptr_t fn, int slot) {
    __try {
        return reinterpret_cast<uintptr_t (*)(int)>(fn)(slot);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

void* call_subtick_alloc(uintptr_t fn, void* arena) {
    __try {
        return reinterpret_cast<void* (*)(void*)>(fn)(arena);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

bool call_repeated_add(uintptr_t fn, void* field, void* elem) {
    __try {
        reinterpret_cast<void* (*)(void*, void*)>(fn)(field, elem);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool call_crc(uintptr_t fn, void* input, void* cmd) {
    __try {
        reinterpret_cast<void (*)(void*, void*)>(fn)(input, cmd);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool call_filter_init(uintptr_t fn, void* filter, void* entity, uint64_t mask, int group) {
    __try {
        reinterpret_cast<void (*)(void*, void*, uint64_t, int)>(fn)(filter, entity, mask, group);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool call_trace_hull(uintptr_t fn, void* ctx, void* result, const Vec3* start, const Vec3* end, const void* bbox, void* filter) {
    __try {
        reinterpret_cast<void (*)(void*, void*, const Vec3*, const Vec3*, const void*, void*)>(fn)(ctx, result, start, end, bbox, filter);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

} // namespace

bool init() {
    if (g_cmd_slot && (g_addr[static_cast<size_t>(Sig::GetLocalPawn)] || I::HasLocalPawnAccessor()))
        return true;

    static int logs_left = 4;
    const bool talk = logs_left > 0;

    if (!mem::get_module("client.dll", g_client)) {
        if (talk)
            LOGE("client.dll not loaded");
        return false;
    }
    if (logs_left > 0)
        --logs_left;

    for (size_t i = 0; i < static_cast<size_t>(Sig::Count); ++i) {
        if (g_addr[i])
            continue;
        if (!resolve_one(kSigs[i], g_addr[i], talk))
            g_addr[i] = 0;
    }

    bool vt = g_cmd_slot != nullptr;
    if (!vt && g_addr[static_cast<size_t>(Sig::CreateMoveCmd)])
        vt = find_input_vtable(talk);
    if (!vt)
        vt = adopt_known_input(talk);
    if (!vt)
        return false;

    if (!g_addr[static_cast<size_t>(Sig::GetLocalPawn)] && !I::HasLocalPawnAccessor()) {
        if (talk)
            LOGE("local pawn: dog signature missed and the skinchanger accessor is not ready");
        return false;
    }
    return true;
}

uintptr_t addr(Sig s) { return g_addr[static_cast<size_t>(s)]; }
void** cmd_stage_slot() { return g_cmd_slot; }
void** input_slot(int index) { return g_cmd_slot ? g_cmd_slot - kVtSlotCmdStage + index : nullptr; }

void refresh_move_crc(void* input, void* cmd) {
    if (g_crc_fn)
        call_crc(g_crc_fn, input, cmd);
}

bool plausible_cmd(const void* cmd) {
    const uintptr_t p = reinterpret_cast<uintptr_t>(cmd);
    if (p < 0x10000 || (p & 7))
        return false;
    // cmd+0x00 is a vtable pointer (the engine's own reset routine does `call [[cmd]+0x18]`), cmd+0x40 the base message.
    const uintptr_t vtable = mem::read_or<uintptr_t>(p);
    if (!g_client.contains(vtable))
        return false;
    const uintptr_t base = mem::read_or<uintptr_t>(p + 0x40);
    uint8_t probe[0x70]; // a guarded read, not VirtualQuery (this runs on every command call)
    return base >= 0x10000 && mem::read_raw(base, probe, sizeof(probe));
}

uintptr_t local_pawn(int slot) {
    if (const uintptr_t fn = addr(Sig::GetLocalPawn))
        return call_local_pawn(fn, slot);
    if (slot != 0)
        return 0;
    return reinterpret_cast<uintptr_t>(I::GetLocalPawn());
}

void* subtick_alloc(void* arena) {
    const uintptr_t fn = addr(Sig::SubtickStepAlloc);
    return fn ? call_subtick_alloc(fn, arena) : nullptr;
}

void repeated_add(void* field, void* element) {
    const uintptr_t fn = addr(Sig::RepeatedAddAlloc);
    if (fn)
        call_repeated_add(fn, field, element);
}

int tick_count() {
    const uintptr_t pp = addr(Sig::GlobalVars);
    if (!pp)
        return -1;
    const uintptr_t globals = mem::read_or<uintptr_t>(pp);
    return globals ? mem::read_or<int>(globals + 0x44, -1) : -1;
}

bool trace_available() { return ok(Sig::TraceHull) && ok(Sig::TraceFilterInit); }

bool trace_hull(uintptr_t pawn, uintptr_t ms, const Vec3& start, const Vec3& end, const Vec3& mins, const Vec3& maxs, TraceOut& out) {
    if (!trace_available() || !pawn || !ms)
        return false;

    // Same filter the movement code builds: interacts-with mask of the pawn's collision attribute, +0x20 when
    // (m_fFlags & 0x10) - mirrors the engine's GetMovementTraceMask() - collision group 11 (player movement).
    const uintptr_t attr = pawn + off::C_BaseModelEntity_m_Collision + off::CCollisionProperty_m_collisionAttribute;
    uint64_t mask = mem::read_or<uint64_t>(attr + off::VPhysicsCollisionAttribute_t_m_nInteractsWith);
    const uint32_t flags = mem::read_or<uint32_t>(pawn + off::C_BaseEntity_m_fFlags);
    if (flags & 0x10)
        mask |= 0x20;

    alignas(16) uint8_t filter[0x80] = {};
    alignas(16) uint8_t result[0x400] = {};
    struct {
        Vec3 mins, maxs;
    } bbox{mins, maxs};
    const Vec3 s = start, e = end;

    if (!call_filter_init(addr(Sig::TraceFilterInit), filter, reinterpret_cast<void*>(pawn), mask, 11))
        return false;
    if (!call_trace_hull(addr(Sig::TraceHull), reinterpret_cast<void*>(ms + off::kMovementTraceContext), result, &s, &e, &bbox, filter))
        return false;

    // CGameTrace layout (verified against the engine's own readers): hit entity +8, end +0x84, normal +0x90,
    // hit point +0x9C, fraction +0xAC. The "stuck in solid" flag is the byte at +0xBB in 1.41.9.0: the engine tests it right after
    // its TraceHull calls (`cmp byte [result+0xBB], 0 / jne bail`) and never reads +0xB6, where the previous build's notes had it.
    memcpy(&out.hit_entity, result + 0x08, sizeof(uintptr_t));
    memcpy(&out.end_pos, result + 0x84, sizeof(Vec3));
    memcpy(&out.normal, result + 0x90, sizeof(Vec3));
    memcpy(&out.hit_pos, result + 0x9C, sizeof(Vec3));
    memcpy(&out.fraction, result + 0xAC, sizeof(float));
    out.all_solid = result[0xBB] != 0;
    out.started = true;

    // Reject garbage rather than steering the player with it.
    if (!std::isfinite(out.fraction) || out.fraction < -0.01f || out.fraction > 1.01f)
        return false;
    if (out.fraction < 1.f) {
        const float n2 = out.normal.dot(out.normal);
        if (!(n2 > 0.8f && n2 < 1.2f))
            return false;
    }
    return true;
}

} // namespace game
