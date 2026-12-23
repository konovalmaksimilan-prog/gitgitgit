#include "custom_color.h"

#include <Windows.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <vector>

#include "../../../patterns.h"
#include "../../config/config.h"
#include "../../interfaces/interfaces.h"
#include "../../utils/memory/patternscan/patternscan.h"
#include "../../../../external/kiero/minhook/include/MinHook.h"
#include "../../../../cs2/entity/C_EconEntity/C_EconEntity.h"
#include "../../../../cs2/entity/C_CSPlayerPawn/C_CSPlayerPawn.h"

namespace
{
    // Loose composite variable, size 0x288. Colour lives at 0x8C, type at 0x40.
    // Same layout the material builder packs into the 648-byte parameter block
    // (type 9 = color4). Not a schema field.
    struct LooseColor
    {
        char* name;
        std::uint8_t pad0[0x38];
        std::int32_t type;
        std::uint8_t pad1[0x48];
        std::uint32_t color;
        std::uint8_t pad2[0x288 - 0x90];
    };

    static_assert(offsetof(LooseColor, type) == 0x40);
    static_assert(offsetof(LooseColor, color) == 0x8C);
    static_assert(sizeof(LooseColor) == 0x288);

    constexpr int kColor4 = 9;
    constexpr int kMaxDepth = 8;

    using BuildModernFn = void(__fastcall*)(C_EconItemView*, void*, std::int64_t, int, char, char, void*);
    using AppendFn = void(__fastcall*)(void*, void*);

    BuildModernFn g_originalBuild = nullptr;
    AppendFn g_originalAppend = nullptr;

    void* g_buildTarget = nullptr;
    void* g_appendTarget = nullptr;
    void* g_gloveTarget = nullptr;
    void* g_gloveStub = nullptr;
    std::int32_t g_glovePawnDisplacement = 0;

    struct Frame
    {
        bool active = false;
        bool injected = false;
        std::uint32_t colors[4]{};
    };

    thread_local Frame g_frame{};
    thread_local Frame g_saved[kMaxDepth]{};
    thread_local int g_depth = 0;

    const char* const kSlotNames[4][5] = {
        { "g_vColor0", "g_vColorA", "g_vColorTint", "g_vColorBase", "g_vColor" },
        { "g_vColor1", "g_vColorB", "g_vColorDetail", "g_vColorDetail1", nullptr },
        { "g_vColor2", "g_vColorC", "g_vColorWear", "g_vColorPatina", "g_vColorPatina2" },
        { "g_vColor3", "g_vColorD", "g_vColorGrime", "g_vColorAccent", "g_vColorAccent3" },
    };

    void PushFrame(const Config::item_skin_t* skin)
    {
        if (g_depth >= kMaxDepth)
            return;

        g_saved[g_depth++] = g_frame;
        g_frame.injected = false;
        g_frame.active = skin != nullptr;
        if (!skin)
            return;

        for (int i = 0; i < 4; ++i)
            g_frame.colors[i] = skin->colors[i];
    }

    void PopFrame()
    {
        if (g_depth <= 0)
            return;

        g_frame = g_saved[--g_depth];
    }

    bool Plausible(const void* pointer)
    {
        const auto address = reinterpret_cast<std::uintptr_t>(pointer);
        return address >= 0x10000ull && address < 0x00007FFFFFFFFFFFull && (address & 7u) == 0;
    }

    const Config::item_skin_t* FindSkin(std::uint16_t definition)
    {
        if (definition == 0)
            return nullptr;

        Config::skin_changer_t& live = Config::GameLive();
        const auto pick = [&](std::unordered_map<std::uint16_t, Config::item_skin_t>& table) -> const Config::item_skin_t*
        {
            const auto it = table.find(definition);
            if (it == table.end())
                return nullptr;
            const Config::item_skin_t& skin = it->second;
            if (!skin.enabled || !skin.customColors || skin.paintKit <= 0)
                return nullptr;
            return &skin;
        };

        if (const Config::item_skin_t* skin = pick(live.weapons))
            return skin;
        if (const Config::item_skin_t* skin = pick(live.knives))
            return skin;
        return pick(live.gloves);
    }

    class ColorScope
    {
    public:
        explicit ColorScope(const Config::item_skin_t* skin)
        {
            PushFrame(skin);
        }

        ~ColorScope()
        {
            PopFrame();
        }

        ColorScope(const ColorScope&) = delete;
        ColorScope& operator=(const ColorScope&) = delete;
    };

    char* AllocateName(const char* text)
    {
        if (!text || !I::MemAlloc)
            return nullptr;

        const std::size_t size = std::strlen(text) + 1;
        auto* copy = static_cast<char*>(I::MemAlloc(size));
        if (!copy)
            return nullptr;

        std::memcpy(copy, text, size);
        return copy;
    }

    void AppendConfiguredColors(void* list)
    {
        if (!g_frame.active || g_frame.injected || !g_originalAppend || !list)
            return;

        g_frame.injected = true;

        for (int slot = 0; slot < 4; ++slot)
        {
            for (const char* name : kSlotNames[slot])
            {
                if (!name)
                    break;

                LooseColor variable{};
                variable.name = AllocateName(name);
                if (!variable.name)
                    continue;

                variable.type = kColor4;
                variable.color = g_frame.colors[slot] | 0xFF000000u;
                g_originalAppend(list, &variable);
            }
        }
    }

    bool IsWearVariable(void* variable)
    {
        char local[32]{};
        __try
        {
            if (!variable)
                return false;

            const char* name = *reinterpret_cast<char**>(variable);
            if (!name)
                return false;

            for (int i = 0; i < 31; ++i)
            {
                local[i] = name[i];
                if (local[i] == '\0')
                    break;
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }

        local[31] = '\0';
        return std::strcmp(local, "g_flWearAmount") == 0;
    }

    void __fastcall HookAppend(void* list, void* variable)
    {
        if (g_originalAppend)
            g_originalAppend(list, variable);

        if (!g_frame.active || g_frame.injected || !IsWearVariable(variable))
            return;

        AppendConfiguredColors(list);
    }

    const Config::item_skin_t* SkinFromItem(C_EconItemView* item)
    {
        __try
        {
            if (!Plausible(item))
                return nullptr;

            return FindSkin(item->m_iItemDefinitionIndex());
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return nullptr;
        }
    }

    void __fastcall HookBuildModern(C_EconItemView* item, void* model, std::int64_t mode, int size, char a, char b, void* extra)
    {
        const ColorScope scope(SkinFromItem(item));
        if (g_originalBuild)
            g_originalBuild(item, model, mode, size, a, b, extra);
    }

    const Config::item_skin_t* SkinFromGloveBuilder(void* self)
    {
        if (!Plausible(self) || g_glovePawnDisplacement <= 0)
            return nullptr;

        __try
        {
            C_CSPlayerPawn* pawn = *reinterpret_cast<C_CSPlayerPawn**>(static_cast<std::uint8_t*>(self) + g_glovePawnDisplacement);
            if (!Plausible(pawn))
                return nullptr;

            C_EconItemView* item = pawn->m_EconGloves();
            if (!Plausible(item))
                return nullptr;

            return FindSkin(item->m_iItemDefinitionIndex());
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return nullptr;
        }
    }

    // Called from the glove stub with the builder object in rcx. Kept separate from
    // the shellcode so the unknown extra arguments of CompositeGloves stay intact.
    void __fastcall EnterGlove(void* self)
    {
        PushFrame(SkinFromGloveBuilder(self));
    }

    void __fastcall LeaveGlove()
    {
        PopFrame();
    }

    void Emit(std::vector<std::uint8_t>& code, std::initializer_list<std::uint8_t> bytes)
    {
        code.insert(code.end(), bytes.begin(), bytes.end());
    }

    void EmitU32(std::vector<std::uint8_t>& code, std::uint32_t value)
    {
        for (int i = 0; i < 4; ++i)
            code.push_back(static_cast<std::uint8_t>((value >> (8 * i)) & 0xFFu));
    }

    void EmitU64(std::vector<std::uint8_t>& code, std::uint64_t value)
    {
        for (int i = 0; i < 8; ++i)
            code.push_back(static_cast<std::uint8_t>((value >> (8 * i)) & 0xFFu));
    }

    void EmitAbsCall(std::vector<std::uint8_t>& code, const void* target)
    {
        Emit(code, { 0x48, 0xB8 });
        EmitU64(code, static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(target)));
        Emit(code, { 0xFF, 0xD0 });
    }

    // CompositeGloves' arity is not in patterns.h (only "pawn at +disp32 @+24").
    // A C detour would drop undeclared register/xmm arguments, so the detour is a
    // stub: save volatile regs, enter the colour frame, call the trampoline with
    // the original rcx/rdx/r8/r9/xmm0-5, then leave the frame. Stack arguments
    // past the four registers are not forwarded.
    bool HookGloves(std::uint8_t* target)
    {
        if (!target)
            return false;

        auto* stub = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 512, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (!stub)
            return false;

        std::vector<std::uint8_t> code;
        code.reserve(320);

        Emit(code, { 0x50, 0x51, 0x52, 0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53 });
        Emit(code, { 0x48, 0x81, 0xEC });
        EmitU32(code, 0x60);
        Emit(code, { 0x0F, 0x29, 0x04, 0x24 });
        Emit(code, { 0x0F, 0x29, 0x4C, 0x24, 0x10 });
        Emit(code, { 0x0F, 0x29, 0x54, 0x24, 0x20 });
        Emit(code, { 0x0F, 0x29, 0x5C, 0x24, 0x30 });
        Emit(code, { 0x0F, 0x29, 0x64, 0x24, 0x40 });
        Emit(code, { 0x0F, 0x29, 0x6C, 0x24, 0x50 });
        Emit(code, { 0x48, 0x83, 0xEC, 0x20 });
        Emit(code, { 0x48, 0x8B, 0x8C, 0x24 });
        EmitU32(code, 0xA8);
        EmitAbsCall(code, reinterpret_cast<const void*>(&EnterGlove));
        Emit(code, { 0x48, 0x83, 0xC4, 0x20 });
        Emit(code, { 0x0F, 0x28, 0x04, 0x24 });
        Emit(code, { 0x0F, 0x28, 0x4C, 0x24, 0x10 });
        Emit(code, { 0x0F, 0x28, 0x54, 0x24, 0x20 });
        Emit(code, { 0x0F, 0x28, 0x5C, 0x24, 0x30 });
        Emit(code, { 0x0F, 0x28, 0x64, 0x24, 0x40 });
        Emit(code, { 0x0F, 0x28, 0x6C, 0x24, 0x50 });
        Emit(code, { 0x48, 0x81, 0xC4 });
        EmitU32(code, 0x60);
        Emit(code, { 0x41, 0x5B, 0x41, 0x5A, 0x41, 0x59, 0x41, 0x58, 0x5A, 0x59, 0x58 });

        Emit(code, { 0x48, 0x83, 0xEC, 0x28 });
        Emit(code, { 0x48, 0xB8 });
        const std::size_t originalAt = code.size();
        EmitU64(code, 0);
        Emit(code, { 0xFF, 0xD0 });
        Emit(code, { 0x48, 0x83, 0xC4, 0x28 });

        // rsp % 16 == 8 here. Two pushes keep that, sub 0x38 aligns the call.
        // xmm0 sits past the 32-byte shadow so LeaveGlove cannot clobber a float return.
        Emit(code, { 0x50, 0x52 });
        Emit(code, { 0x48, 0x83, 0xEC, 0x38 });
        Emit(code, { 0x0F, 0x11, 0x44, 0x24, 0x28 });
        EmitAbsCall(code, reinterpret_cast<const void*>(&LeaveGlove));
        Emit(code, { 0x0F, 0x10, 0x44, 0x24, 0x28 });
        Emit(code, { 0x48, 0x83, 0xC4, 0x38 });
        Emit(code, { 0x5A, 0x58, 0xC3 });

        if (code.size() > 480 || originalAt + 8 > code.size())
        {
            VirtualFree(stub, 0, MEM_RELEASE);
            return false;
        }

        std::memcpy(stub, code.data(), code.size());

        void* trampoline = nullptr;
        if (MH_CreateHook(target, stub, &trampoline) != MH_OK || !trampoline)
        {
            MH_RemoveHook(target);
            VirtualFree(stub, 0, MEM_RELEASE);
            return false;
        }

        std::memcpy(stub + originalAt, &trampoline, sizeof(trampoline));
        FlushInstructionCache(GetCurrentProcess(), stub, code.size());

        if (MH_EnableHook(target) != MH_OK)
        {
            MH_RemoveHook(target);
            VirtualFree(stub, 0, MEM_RELEASE);
            return false;
        }

        g_gloveStub = stub;
        g_gloveTarget = target;
        return true;
    }

    bool Hook(void* target, void* detour, void** original)
    {
        if (!target || !detour || !original)
            return false;

        if (MH_CreateHook(target, detour, original) != MH_OK)
            return false;

        return MH_EnableHook(target) == MH_OK;
    }
}

void CustomColor::Install()
{
    std::uint8_t* build = M::scan("client.dll", Patterns::BuildModernSkin);
    if (build)
    {
        M::RememberHooked(Patterns::BuildModernSkin, build);
        if (Hook(build, reinterpret_cast<void*>(&HookBuildModern), reinterpret_cast<void**>(&g_originalBuild)))
            g_buildTarget = build;
    }

    std::uint8_t* wearSite = M::scan("client.dll", Patterns::CompositeLooseVariable);
    if (wearSite && wearSite[30] == 0xE8)
    {
        // CompositeLooseVariable: append's rel32 is at +31 (patterns.h).
        auto* append = M::GetAbsoluteAddress(wearSite + 30, 1);
        if (Hook(append, reinterpret_cast<void*>(&HookAppend), reinterpret_cast<void**>(&g_originalAppend)))
            g_appendTarget = append;
    }

    std::uint8_t* gloves = M::scan("client.dll", Patterns::CompositeGloves);
    // "pawn at +disp32 @+24": mov r14, [rcx+disp32] is 4C 8B B1 disp32. Read it
    // before MinHook overwrites the prologue.
    if (gloves && gloves[21] == 0x4C && gloves[22] == 0x8B && gloves[23] == 0xB1)
    {
        std::memcpy(&g_glovePawnDisplacement, gloves + 24, sizeof(g_glovePawnDisplacement));
        if (g_glovePawnDisplacement > 0)
        {
            M::RememberHooked(Patterns::CompositeGloves, gloves);
            if (!HookGloves(gloves))
            {
                g_gloveTarget = nullptr;
                g_glovePawnDisplacement = 0;
            }
        }
    }
}

void CustomColor::Shutdown()
{
    if (g_buildTarget)
        MH_DisableHook(g_buildTarget);
    if (g_appendTarget)
        MH_DisableHook(g_appendTarget);
    if (g_gloveTarget)
        MH_DisableHook(g_gloveTarget);

    g_buildTarget = nullptr;
    g_appendTarget = nullptr;
    g_gloveTarget = nullptr;
    g_originalBuild = nullptr;
    g_originalAppend = nullptr;
    g_glovePawnDisplacement = 0;
    // The stub stays mapped: a composite thread may still be returning through it.
}
