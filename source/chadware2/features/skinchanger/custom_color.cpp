#include "custom_color.h"

#include <Windows.h>

#include <atomic>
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
#include "../../utils/schema/schema.h"
#include "../../../cs2/entity/C_EconEntity/C_EconEntity.h"
#include "../../../cs2/entity/C_CSPlayerPawn/C_CSPlayerPawn.h"

namespace
{
    // CompositeMaterialInputLooseVariable_t is 648 bytes (client schema, 2026-11-24).
    // A finish's g_vColor is stored three ways at once: 0-255 ints, 0-1 floats, and
    // Color m_cValueColor4. The live schema replaces these positions in ResolveLayout.
    // Writing only the Color, and only onto a duplicate appended after wear, does not
    // change the variable the finish already put in the list.
    constexpr int kVariableSize = 0x288;
    constexpr int kFloat3 = 7;
    constexpr int kFloat4 = 8;
    constexpr int kColor4 = 9;
    constexpr int kMaxDepth = 8;
    constexpr int kMaxPaintKit = 32768;

    struct Layout
    {
        int type = 0x40;
        int intX = 0x48;
        int intY = 0x4C;
        int intZ = 0x50;
        int intW = 0x54;
        int floatX = 0x5C;
        int floatY = 0x68;
        int floatZ = 0x74;
        int floatW = 0x80;
        int color = 0x8C;
    };

    static_assert(0x40 + 4 <= kVariableSize);
    static_assert(0x8C + 4 <= kVariableSize);

    Layout g_layout{};

    // Learned from the append call itself: which dword grew by one, where the
    // element pointer sits, and whether elements are inline structs or pointers.
    // 0 means not learned yet.
    std::atomic<int> g_vecReady{ 0 };
    int g_countOffset = -1;
    int g_dataOffset = -1;
    int g_stride = 0;
    thread_local std::uint8_t g_vectorBefore[32]{};
    thread_local bool g_haveVectorBefore = false;

    // The four defaults the menu used to invent. They are not part of any finish.
    constexpr std::uint32_t kPlaceholder[4] = {
        0xFF292824u, 0xFFACA39Eu, 0xFFCC8118u, 0xFF141210u
    };

    struct Observed
    {
        std::atomic<std::uint32_t> rgba{ 0 };
        std::atomic<std::uint8_t> seen{ 0 };
    };

    Observed g_observed[kMaxPaintKit][4]{};

    using BuildModernFn = void(__fastcall*)(C_EconItemView*, void*, std::int64_t, int, char, char, void*);
    using AppendFn = void(__fastcall*)(void*, void*);

    BuildModernFn g_originalBuild = nullptr;
    AppendFn g_originalAppend = nullptr;

    void* g_buildTarget = nullptr;
    void* g_appendTarget = nullptr;
    void* g_gloveTarget = nullptr;
    void* g_legacyTarget = nullptr;
    void* g_stubPage = nullptr;
    void* g_leaveStub = nullptr;
    std::int32_t g_glovePawnDisplacement = 0;

    struct Frame
    {
        bool watch = false;
        bool apply = false;
        bool injected = false;
        int paintKit = 0;
        std::uint32_t colors[4]{};
        bool wrote[4]{};
        void* vector = nullptr;
    };

    thread_local Frame g_frame{};
    thread_local Frame g_saved[kMaxDepth]{};
    thread_local int g_depth = 0;
    thread_local void* g_wrapReturn[kMaxDepth]{};
    thread_local int g_wrapDepth = 0;

    constexpr int kWrapItem = 0;
    constexpr int kWrapGlove = 1;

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
        g_frame = {};
        if (!skin)
            return;

        bool placeholder = true;
        for (int i = 0; i < 4; ++i)
        {
            g_frame.colors[i] = skin->colors[i];
            if (skin->colors[i] != kPlaceholder[i])
                placeholder = false;
        }

        g_frame.watch = true;
        g_frame.apply = skin->customColors && !placeholder;
        g_frame.paintKit = skin->paintKit;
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
            if (!skin.enabled || skin.paintKit <= 0)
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

    // Exact aliases win. A slot digit still counts when the name is a colour
    // ("g_vColor0", "g_vColorTint2"): gunsmith kits do not all use one spelling.
    int SlotOf(const char* name)
    {
        if (!name || !name[0])
            return -1;

        for (int slot = 0; slot < 4; ++slot)
        {
            for (const char* alias : kSlotNames[slot])
            {
                if (!alias)
                    break;
                if (std::strcmp(name, alias) == 0)
                    return slot;
            }
        }

        bool colorish = false;
        int digit = -1;
        for (const char* cursor = name; *cursor; ++cursor)
        {
            if (std::strncmp(cursor, "Color", 5) == 0 || std::strncmp(cursor, "Tint", 4) == 0)
                colorish = true;

            if (*cursor >= '0' && *cursor <= '3')
            {
                if (digit >= 0)
                    digit = -2;
                else if (digit != -2)
                    digit = *cursor - '0';
            }
        }

        if (colorish && digit >= 0)
            return digit;

        return -1;
    }

    std::uint32_t PackBytes(int red, int green, int blue)
    {
        const auto channel = [](int value)
        {
            if (value < 0)
                return 0;
            if (value > 255)
                return 255;
            return value;
        };

        return 0xFF000000u
            | (static_cast<std::uint32_t>(channel(blue)) << 16)
            | (static_cast<std::uint32_t>(channel(green)) << 8)
            | static_cast<std::uint32_t>(channel(red));
    }

    bool UnitFloat(float value)
    {
        return value >= 0.0f && value <= 1.0f;
    }

    std::uint32_t PackFromFields(int type, int intX, int intY, int intZ, float floatX, float floatY, float floatZ, std::uint32_t color)
    {
        const bool floatsOk = UnitFloat(floatX) && UnitFloat(floatY) && UnitFloat(floatZ);
        const bool intsOk = intX >= 0 && intX <= 255 && intY >= 0 && intY <= 255 && intZ >= 0 && intZ <= 255;
        const bool floatSet = floatsOk && (floatX > 0.001f || floatY > 0.001f || floatZ > 0.001f);
        const bool intSet = intsOk && (intX | intY | intZ) != 0;
        const std::uint32_t fromColor = (color & 0x00FFFFFFu) != 0
            ? PackBytes(static_cast<int>(color & 0xFFu), static_cast<int>((color >> 8) & 0xFFu), static_cast<int>((color >> 16) & 0xFFu))
            : 0u;

        if (type == kFloat3 || type == kFloat4)
        {
            if (!floatsOk)
                return fromColor;
            return PackBytes(
                static_cast<int>(floatX * 255.0f + 0.5f),
                static_cast<int>(floatY * 255.0f + 0.5f),
                static_cast<int>(floatZ * 255.0f + 0.5f));
        }

        if (type == kColor4 && fromColor != 0)
            return fromColor;

        if (floatSet && !intSet)
        {
            return PackBytes(
                static_cast<int>(floatX * 255.0f + 0.5f),
                static_cast<int>(floatY * 255.0f + 0.5f),
                static_cast<int>(floatZ * 255.0f + 0.5f));
        }

        if (intSet)
            return PackBytes(intX, intY, intZ);

        if (fromColor != 0)
            return fromColor;

        if (floatsOk && (type == kColor4 || intX == 0))
        {
            return PackBytes(
                static_cast<int>(floatX * 255.0f + 0.5f),
                static_cast<int>(floatY * 255.0f + 0.5f),
                static_cast<int>(floatZ * 255.0f + 0.5f));
        }

        return 0;
    }

    void Remember(int paintKit, int slot, std::uint32_t rgba)
    {
        if (paintKit <= 0 || paintKit >= kMaxPaintKit || slot < 0 || slot > 3)
            return;
        if ((rgba & 0x00FFFFFFu) == 0)
            return;

        Observed& cell = g_observed[paintKit][slot];
        std::uint8_t expected = 0;
        if (cell.seen.compare_exchange_strong(expected, 1, std::memory_order_acq_rel))
            cell.rgba.store(rgba, std::memory_order_release);
    }

    bool FieldInRange(int offset)
    {
        return offset >= 0 && offset + 4 <= kVariableSize;
    }

    bool ReadVariable(void* variable, int& slot, std::uint32_t& packed)
    {
        char local[32]{};
        int type = 0;
        int intX = 0;
        int intY = 0;
        int intZ = 0;
        float floatX = 0.0f;
        float floatY = 0.0f;
        float floatZ = 0.0f;
        std::uint32_t color = 0;
        const Layout layout = g_layout;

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

            auto* base = static_cast<unsigned char*>(variable);
            if (FieldInRange(layout.type))
                std::memcpy(&type, base + layout.type, sizeof(type));
            if (FieldInRange(layout.intX))
                std::memcpy(&intX, base + layout.intX, sizeof(intX));
            if (FieldInRange(layout.intY))
                std::memcpy(&intY, base + layout.intY, sizeof(intY));
            if (FieldInRange(layout.intZ))
                std::memcpy(&intZ, base + layout.intZ, sizeof(intZ));
            if (FieldInRange(layout.floatX))
                std::memcpy(&floatX, base + layout.floatX, sizeof(floatX));
            if (FieldInRange(layout.floatY))
                std::memcpy(&floatY, base + layout.floatY, sizeof(floatY));
            if (FieldInRange(layout.floatZ))
                std::memcpy(&floatZ, base + layout.floatZ, sizeof(floatZ));
            if (FieldInRange(layout.color))
                std::memcpy(&color, base + layout.color, sizeof(color));
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }

        local[31] = '\0';
        slot = SlotOf(local);
        if (slot < 0)
            return false;

        packed = PackFromFields(type, intX, intY, intZ, floatX, floatY, floatZ, color);
        return true;
    }

    void WriteVariable(void* variable, std::uint32_t rgba)
    {
        const int red = static_cast<int>(rgba & 0xFFu);
        const int green = static_cast<int>((rgba >> 8) & 0xFFu);
        const int blue = static_cast<int>((rgba >> 16) & 0xFFu);
        const std::uint32_t color = rgba | 0xFF000000u;
        const float floatR = static_cast<float>(red) / 255.0f;
        const float floatG = static_cast<float>(green) / 255.0f;
        const float floatB = static_cast<float>(blue) / 255.0f;
        const float floatA = 1.0f;
        const int alpha = 255;
        const Layout layout = g_layout;

        __try
        {
            if (!variable)
                return;

            auto* base = static_cast<unsigned char*>(variable);
            if (FieldInRange(layout.intX))
                std::memcpy(base + layout.intX, &red, sizeof(red));
            if (FieldInRange(layout.intY))
                std::memcpy(base + layout.intY, &green, sizeof(green));
            if (FieldInRange(layout.intZ))
                std::memcpy(base + layout.intZ, &blue, sizeof(blue));
            if (FieldInRange(layout.intW))
                std::memcpy(base + layout.intW, &alpha, sizeof(alpha));
            if (FieldInRange(layout.floatX))
                std::memcpy(base + layout.floatX, &floatR, sizeof(floatR));
            if (FieldInRange(layout.floatY))
                std::memcpy(base + layout.floatY, &floatG, sizeof(floatG));
            if (FieldInRange(layout.floatZ))
                std::memcpy(base + layout.floatZ, &floatB, sizeof(floatB));
            if (FieldInRange(layout.floatW))
                std::memcpy(base + layout.floatW, &floatA, sizeof(floatA));
            if (FieldInRange(layout.color))
                std::memcpy(base + layout.color, &color, sizeof(color));
            // Weapon paints read these slots as FLOAT3 (0-1), not as Color at 0x8C.
            if (FieldInRange(layout.type))
            {
                const int floatType = kFloat3;
                std::memcpy(base + layout.type, &floatType, sizeof(floatType));
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }

    bool CopyName(const void* variable, char* out, int outSize)
    {
        if (!out || outSize <= 1)
            return false;

        out[0] = '\0';
        __try
        {
            if (!variable)
                return false;

            const char* name = *reinterpret_cast<const char* const*>(variable);
            if (!name)
                return false;

            for (int i = 0; i < outSize - 1; ++i)
            {
                out[i] = name[i];
                if (out[i] == '\0')
                    return out[0] != '\0';
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }

        out[outSize - 1] = '\0';
        return out[0] != '\0';
    }

    bool ElementNameIs(const void* element, const char* expected)
    {
        char local[32]{};
        if (!CopyName(element, local, sizeof(local)) || !expected)
            return false;
        return std::strcmp(local, expected) == 0;
    }

    void PublishVectorLayout(int countOffset, int dataOffset, int stride)
    {
        if (g_vecReady.load(std::memory_order_acquire) != 0)
            return;

        g_countOffset = countOffset;
        g_dataOffset = dataOffset;
        g_stride = stride;
        g_vecReady.store(1, std::memory_order_release);
    }

    void SnapshotVector(void* list)
    {
        g_haveVectorBefore = false;
        if (!list)
            return;

        __try
        {
            std::memcpy(g_vectorBefore, list, sizeof(g_vectorBefore));
            g_haveVectorBefore = true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            g_haveVectorBefore = false;
        }
    }

    void LearnVector(void* list, void* variable)
    {
        if (!g_haveVectorBefore || !list || !variable || g_vecReady.load(std::memory_order_acquire) != 0)
            return;

        char expected[32]{};
        if (!CopyName(variable, expected, sizeof(expected)))
            return;

        unsigned char after[32]{};
        __try
        {
            std::memcpy(after, list, sizeof(after));
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return;
        }

        const int countOffsets[] = { 0x10, 0x00, 0x08, 0x0C, 0x14, 0x18, 0x04 };
        const int dataOffsets[] = { 0x00, 0x08, 0x10, 0x18 };
        for (int countIndex = 0; countIndex < 7; ++countIndex)
        {
            const int countOffset = countOffsets[countIndex];
            int beforeCount = 0;
            int afterCount = 0;
            std::memcpy(&beforeCount, g_vectorBefore + countOffset, sizeof(beforeCount));
            std::memcpy(&afterCount, after + countOffset, sizeof(afterCount));
            if (afterCount != beforeCount + 1 || afterCount <= 0 || afterCount > 40)
                continue;

            for (int dataIndex = 0; dataIndex < 4; ++dataIndex)
            {
                const int dataOffset = dataOffsets[dataIndex];
                if (dataOffset == countOffset)
                    continue;

                std::uintptr_t data = 0;
                std::memcpy(&data, after + dataOffset, sizeof(data));
                if (!Plausible(reinterpret_cast<void*>(data)))
                    continue;

                auto* bytes = reinterpret_cast<unsigned char*>(data);
                void* lastInline = bytes + static_cast<std::size_t>(afterCount - 1) * kVariableSize;
                if (ElementNameIs(lastInline, expected))
                {
                    PublishVectorLayout(countOffset, dataOffset, kVariableSize);
                    return;
                }

                void* lastPointer = nullptr;
                __try
                {
                    lastPointer = *reinterpret_cast<void**>(bytes + static_cast<std::size_t>(afterCount - 1) * sizeof(void*));
                }
                __except (EXCEPTION_EXECUTE_HANDLER)
                {
                    lastPointer = nullptr;
                }

                if (lastPointer == variable || (Plausible(lastPointer) && ElementNameIs(lastPointer, expected)))
                {
                    PublishVectorLayout(countOffset, dataOffset, static_cast<int>(sizeof(void*)));
                    return;
                }
            }
        }
    }

    bool ChosenColor(int slot, std::uint32_t& chosen)
    {
        if (slot < 0 || slot > 3 || !g_frame.apply)
            return false;

        chosen = g_frame.colors[slot];
        // The old menu stored these four when it had not read the finish. They are
        // not a colour the user picked, and writing them flattens the other slots.
        if (chosen == 0 || chosen == kPlaceholder[slot])
            return false;

        return true;
    }

    void ObserveAndPaint(void* variable)
    {
        int slot = -1;
        std::uint32_t original = 0;
        if (!ReadVariable(variable, slot, original))
            return;

        const std::uint32_t stored = g_frame.colors[slot];
        std::uint32_t chosen = 0;
        const bool paint = ChosenColor(slot, chosen);
        const bool ourPaint = g_frame.wrote[slot]
            && stored != 0
            && (stored & 0x00FFFFFFu) == (original & 0x00FFFFFFu);
        if (!ourPaint)
            Remember(g_frame.paintKit, slot, original);
        if (!paint)
            return;

        WriteVariable(variable, chosen);
        g_frame.wrote[slot] = true;
    }

    void HarvestVector(void* list)
    {
        if (!g_frame.watch || !list || g_vecReady.load(std::memory_order_acquire) == 0)
            return;

        const int countOffset = g_countOffset;
        const int dataOffset = g_dataOffset;
        const int stride = g_stride;
        if (countOffset < 0 || dataOffset < 0 || (stride != 8 && stride != kVariableSize))
            return;

        int count = 0;
        void* data = nullptr;
        __try
        {
            count = *reinterpret_cast<int*>(static_cast<unsigned char*>(list) + countOffset);
            data = *reinterpret_cast<void**>(static_cast<unsigned char*>(list) + dataOffset);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return;
        }

        if (count <= 0 || count > 40 || !Plausible(data))
            return;

        for (int i = 0; i < count; ++i)
        {
            void* element = nullptr;
            if (stride == 8)
            {
                __try
                {
                    element = reinterpret_cast<void**>(data)[i];
                }
                __except (EXCEPTION_EXECUTE_HANDLER)
                {
                    continue;
                }
            }
            else
            {
                element = static_cast<unsigned char*>(data) + static_cast<std::size_t>(i) * static_cast<std::size_t>(stride);
            }

            if (element)
                ObserveAndPaint(element);
        }
    }

    char* DuplicateName(const char* text)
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

    // The finish often never appends a g_vColor of its own (gunsmith / custom paint).
    // Add FLOAT3 slots ourselves, once per build. Floats at the schema offsets are what
    // the weapon shader reads; the two sentinels and 512 match a parameter the game accepts.
    void AppendUserColors(void* list)
    {
        if (!list || !g_originalAppend || g_frame.injected || !g_frame.apply)
            return;

        bool any = false;
        for (int slot = 0; slot < 4; ++slot)
        {
            std::uint32_t chosen = 0;
            if (ChosenColor(slot, chosen))
                any = true;
        }
        if (!any)
            return;

        g_frame.injected = true;
        const Layout layout = g_layout;
        const int sentinel = static_cast<int>(0xC0000008u);
        const int panorama = 512;

        for (int slot = 0; slot < 4; ++slot)
        {
            std::uint32_t chosen = 0;
            if (!ChosenColor(slot, chosen))
                continue;

            const int red = static_cast<int>(chosen & 0xFFu);
            const int green = static_cast<int>((chosen >> 8) & 0xFFu);
            const int blue = static_cast<int>((chosen >> 16) & 0xFFu);
            const int alpha = 255;
            const float floatR = static_cast<float>(red) / 255.0f;
            const float floatG = static_cast<float>(green) / 255.0f;
            const float floatB = static_cast<float>(blue) / 255.0f;
            const float floatA = 1.0f;
            const std::uint32_t packed = chosen | 0xFF000000u;
            const int type = kFloat3;

            for (const char* alias : kSlotNames[slot])
            {
                if (!alias)
                    break;

                char* name = DuplicateName(alias);
                if (!name)
                    continue;

                alignas(16) unsigned char raw[kVariableSize]{};
                std::memcpy(raw, &name, sizeof(name));
                if (FieldInRange(layout.type))
                    std::memcpy(raw + layout.type, &type, sizeof(type));
                if (FieldInRange(layout.intX))
                    std::memcpy(raw + layout.intX, &red, sizeof(red));
                if (FieldInRange(layout.intY))
                    std::memcpy(raw + layout.intY, &green, sizeof(green));
                if (FieldInRange(layout.intZ))
                    std::memcpy(raw + layout.intZ, &blue, sizeof(blue));
                if (FieldInRange(layout.intW))
                    std::memcpy(raw + layout.intW, &alpha, sizeof(alpha));
                if (FieldInRange(layout.floatX))
                    std::memcpy(raw + layout.floatX, &floatR, sizeof(floatR));
                if (FieldInRange(layout.floatY))
                    std::memcpy(raw + layout.floatY, &floatG, sizeof(floatG));
                if (FieldInRange(layout.floatZ))
                    std::memcpy(raw + layout.floatZ, &floatB, sizeof(floatB));
                if (FieldInRange(layout.floatW))
                    std::memcpy(raw + layout.floatW, &floatA, sizeof(floatA));
                if (FieldInRange(layout.color))
                    std::memcpy(raw + layout.color, &packed, sizeof(packed));
                if (0x9C + 4 <= kVariableSize)
                    std::memcpy(raw + 0x9C, &sentinel, sizeof(sentinel));
                if (0x184 + 4 <= kVariableSize)
                    std::memcpy(raw + 0x184, &sentinel, sizeof(sentinel));
                if (0x280 + 4 <= kVariableSize)
                    std::memcpy(raw + 0x280, &panorama, sizeof(panorama));

                g_originalAppend(list, raw);
            }
        }
    }

    void __fastcall HookAppend(void* list, void* variable)
    {
        const bool watching = g_frame.watch;
        if (watching)
        {
            SnapshotVector(list);
            int slot = -1;
            std::uint32_t original = 0;
            if (ReadVariable(variable, slot, original))
            {
                Remember(g_frame.paintKit, slot, original);
                std::uint32_t chosen = 0;
                if (ChosenColor(slot, chosen))
                {
                    WriteVariable(variable, chosen);
                    g_frame.wrote[slot] = true;
                }
                g_frame.vector = list;
            }
            else if (!g_frame.vector)
            {
                g_frame.vector = list;
            }
        }

        if (g_originalAppend)
            g_originalAppend(list, variable);

        if (watching)
        {
            LearnVector(list, variable);
            AppendUserColors(list);
        }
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
        HarvestVector(g_frame.vector);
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

    // CompositeGloves and CompositeLegacyWeapon do not have a known argument count in
    // patterns.h. The stub only reads rcx (the builder / the item), swaps the return
    // address for a leave thunk, and jumps to the trampoline. Register and stack
    // arguments stay where the game put them.
    void __fastcall EnterWrap(void* self, void** returnSlot, int kind)
    {
        if (!returnSlot || !g_leaveStub || g_wrapDepth >= kMaxDepth || g_depth >= kMaxDepth)
            return;

        g_wrapReturn[g_wrapDepth++] = *returnSlot;
        *returnSlot = g_leaveStub;

        const Config::item_skin_t* skin = kind == kWrapGlove
            ? SkinFromGloveBuilder(self)
            : SkinFromItem(static_cast<C_EconItemView*>(self));
        PushFrame(skin);
    }

    void* __fastcall LeaveWrap()
    {
        HarvestVector(g_frame.vector);
        PopFrame();
        if (g_wrapDepth <= 0)
            return nullptr;

        return g_wrapReturn[--g_wrapDepth];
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

    // Leave thunk. Entered by the original function's ret, so rsp % 16 == 0 and rax/xmm0
    // are the return values. One push plus sub 0x38 puts rsp back on a call boundary.
    std::vector<std::uint8_t> BuildLeaveStub()
    {
        std::vector<std::uint8_t> code;
        code.reserve(64);
        Emit(code, { 0x50 });
        Emit(code, { 0x48, 0x83, 0xEC, 0x38 });
        Emit(code, { 0x0F, 0x11, 0x44, 0x24, 0x20 });
        EmitAbsCall(code, reinterpret_cast<const void*>(&LeaveWrap));
        Emit(code, { 0x49, 0x89, 0xC3 });
        Emit(code, { 0x0F, 0x10, 0x44, 0x24, 0x20 });
        Emit(code, { 0x48, 0x83, 0xC4, 0x38 });
        Emit(code, { 0x58 });
        Emit(code, { 0x41, 0xFF, 0xE3 });
        return code;
    }

    // Entry stub. kind is an immediate. The imm64 of `mov r11, trampoline` is patched
    // after MinHook builds the trampoline, and the stub then jumps to it.
    std::vector<std::uint8_t> BuildEntryStub(int kind, std::size_t& trampolineAt)
    {
        std::vector<std::uint8_t> code;
        code.reserve(160);

        Emit(code, { 0x50, 0x51, 0x52, 0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53 });
        Emit(code, { 0x48, 0x81, 0xEC });
        EmitU32(code, 0x60);
        Emit(code, { 0x0F, 0x11, 0x04, 0x24 });
        Emit(code, { 0x0F, 0x11, 0x4C, 0x24, 0x10 });
        Emit(code, { 0x0F, 0x11, 0x54, 0x24, 0x20 });
        Emit(code, { 0x0F, 0x11, 0x5C, 0x24, 0x30 });
        Emit(code, { 0x0F, 0x11, 0x64, 0x24, 0x40 });
        Emit(code, { 0x0F, 0x11, 0x6C, 0x24, 0x50 });
        Emit(code, { 0x48, 0x83, 0xEC, 0x20 });
        Emit(code, { 0x48, 0x8B, 0x8C, 0x24 });
        EmitU32(code, 0xA8);
        Emit(code, { 0x48, 0x8D, 0x94, 0x24 });
        EmitU32(code, 0xB8);
        Emit(code, { 0x41, 0xB8 });
        EmitU32(code, static_cast<std::uint32_t>(kind));
        EmitAbsCall(code, reinterpret_cast<const void*>(&EnterWrap));
        Emit(code, { 0x48, 0x83, 0xC4, 0x20 });
        Emit(code, { 0x0F, 0x10, 0x04, 0x24 });
        Emit(code, { 0x0F, 0x10, 0x4C, 0x24, 0x10 });
        Emit(code, { 0x0F, 0x10, 0x54, 0x24, 0x20 });
        Emit(code, { 0x0F, 0x10, 0x5C, 0x24, 0x30 });
        Emit(code, { 0x0F, 0x10, 0x64, 0x24, 0x40 });
        Emit(code, { 0x0F, 0x10, 0x6C, 0x24, 0x50 });
        Emit(code, { 0x48, 0x81, 0xC4 });
        EmitU32(code, 0x60);
        Emit(code, { 0x41, 0x5B, 0x41, 0x5A, 0x41, 0x59, 0x41, 0x58, 0x5A, 0x59, 0x58 });
        Emit(code, { 0x49, 0xBB });
        trampolineAt = code.size();
        EmitU64(code, 0);
        Emit(code, { 0x41, 0xFF, 0xE3 });
        return code;
    }

    bool EnsureStubPage()
    {
        if (g_stubPage)
            return g_leaveStub != nullptr;

        auto* page = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (!page)
            return false;

        const std::vector<std::uint8_t> leave = BuildLeaveStub();
        if (leave.empty() || leave.size() > 256)
        {
            VirtualFree(page, 0, MEM_RELEASE);
            return false;
        }

        std::memcpy(page, leave.data(), leave.size());
        FlushInstructionCache(GetCurrentProcess(), page, leave.size());
        g_stubPage = page;
        g_leaveStub = page;
        return true;
    }

    bool HookPreserving(std::uint8_t* target, int kind, void*& hooked)
    {
        if (!target || !EnsureStubPage())
            return false;

        auto* page = static_cast<std::uint8_t*>(g_stubPage);
        auto* stub = page + (kind == kWrapGlove ? 512 : 1024);
        std::size_t trampolineAt = 0;
        const std::vector<std::uint8_t> code = BuildEntryStub(kind, trampolineAt);
        if (code.size() > 480 || trampolineAt + 8 > code.size())
            return false;

        std::memcpy(stub, code.data(), code.size());

        void* trampoline = nullptr;
        if (MH_CreateHook(target, stub, &trampoline) != MH_OK || !trampoline)
        {
            MH_RemoveHook(target);
            return false;
        }

        std::memcpy(stub + trampolineAt, &trampoline, sizeof(trampoline));
        FlushInstructionCache(GetCurrentProcess(), stub, code.size());

        if (MH_EnableHook(target) != MH_OK)
        {
            MH_RemoveHook(target);
            return false;
        }

        hooked = target;
        return true;
    }

    bool Hook(void* target, void* detour, void** original)
    {
        if (!target || !detour || !original)
            return false;

        if (MH_CreateHook(target, detour, original) != MH_OK)
            return false;

        if (MH_EnableHook(target) != MH_OK)
        {
            MH_RemoveHook(target);
            return false;
        }

        return true;
    }

    int LiveField(const char* name, int fallback)
    {
        const std::uint32_t found = SchemaFinder::Get(hash_32_fnv1a_const(name));
        if (found == 0 || (found & 3u) != 0 || found + 4 > static_cast<std::uint32_t>(kVariableSize))
            return fallback;
        return static_cast<int>(found);
    }

    // client.dll schema is already loaded. Field positions follow that schema;
    // the constants above are only the fallback when the class is not in it.
    void ResolveLayout()
    {
        const std::uint32_t type = SchemaFinder::Get(hash_32_fnv1a_const("CompositeMaterialInputLooseVariable_t->m_nVariableType"));
        const std::uint32_t intX = SchemaFinder::Get(hash_32_fnv1a_const("CompositeMaterialInputLooseVariable_t->m_nValueIntX"));
        if (type == 0 || intX == 0)
            return;
        if ((type & 3u) != 0 || (intX & 3u) != 0)
            return;
        if (type + 4 > static_cast<std::uint32_t>(kVariableSize) || intX + 4 > static_cast<std::uint32_t>(kVariableSize))
            return;

        g_layout.type = static_cast<int>(type);
        g_layout.intX = static_cast<int>(intX);
        g_layout.intY = LiveField("CompositeMaterialInputLooseVariable_t->m_nValueIntY", 0x4C);
        g_layout.intZ = LiveField("CompositeMaterialInputLooseVariable_t->m_nValueIntZ", 0x50);
        g_layout.intW = LiveField("CompositeMaterialInputLooseVariable_t->m_nValueIntW", 0x54);
        g_layout.floatX = LiveField("CompositeMaterialInputLooseVariable_t->m_flValueFloatX", 0x5C);
        g_layout.floatY = LiveField("CompositeMaterialInputLooseVariable_t->m_flValueFloatY", 0x68);
        g_layout.floatZ = LiveField("CompositeMaterialInputLooseVariable_t->m_flValueFloatZ", 0x74);
        g_layout.floatW = LiveField("CompositeMaterialInputLooseVariable_t->m_flValueFloatW", 0x80);

        const std::uint32_t color = SchemaFinder::Get(hash_32_fnv1a_const("CompositeMaterialInputLooseVariable_t->m_cValueColor4"));
        if (color == 0)
            g_layout.color = -1;
        else if ((color & 3u) == 0 && color + 4 <= static_cast<std::uint32_t>(kVariableSize))
            g_layout.color = static_cast<int>(color);
    }
}

bool CustomColor::ObservedColor(int paintKit, int slot, std::uint32_t& rgba)
{
    if (paintKit <= 0 || paintKit >= kMaxPaintKit || slot < 0 || slot > 3)
        return false;

    const Observed& cell = g_observed[paintKit][slot];
    if (cell.seen.load(std::memory_order_acquire) == 0)
        return false;

    rgba = cell.rgba.load(std::memory_order_acquire);
    return rgba != 0;
}

void CustomColor::Install()
{
    ResolveLayout();

    // M::scan reads the loaded module. patterns.txt replaces a built-in signature by the
    // name in Patterns::All, and a miss is healed once from that same list. The loader
    // scans every name in that list against the CS2 DLLs on disk before inject and logs
    // any that are not unique. Nothing here is a client.dll RVA.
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
        // CompositeLooseVariable: append's rel32 is at +31 (patterns.h). The call
        // target is resolved from those bytes, not from a fixed address.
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
            if (!HookPreserving(gloves, kWrapGlove, g_gloveTarget))
                g_glovePawnDisplacement = 0;
        }
    }

    std::uint8_t* legacy = M::scan("client.dll", Patterns::CompositeLegacyWeapon);
    // Same opening as BuildModernSkin: test rcx, rcx / jz. rcx is the item view.
    // Other arguments are not read.
    if (legacy && legacy[0] == 0x48 && legacy[1] == 0x85 && legacy[2] == 0xC9)
    {
        M::RememberHooked(Patterns::CompositeLegacyWeapon, legacy);
        HookPreserving(legacy, kWrapItem, g_legacyTarget);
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
    if (g_legacyTarget)
        MH_DisableHook(g_legacyTarget);

    g_buildTarget = nullptr;
    g_appendTarget = nullptr;
    g_gloveTarget = nullptr;
    g_legacyTarget = nullptr;
    g_originalBuild = nullptr;
    g_originalAppend = nullptr;
    g_glovePawnDisplacement = 0;
    // The stub page stays mapped: a composite thread may still be returning through it.
}
