#pragma once

#include "../profile.h"
#include "localization.h"

#include "../../../external/imgui/imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <string>

// Four plant accents, one file. Both windows read it, so a swatch in the loader
// is the same swatch in the menu.
namespace LarphopAccent
{
    struct Swatch
    {
        const char* ru;
        const char* en;
        float r, g, b;
    };

    inline const Swatch kSwatches[] = {
        {"Мак", "Poppy", 0.902f, 0.282f, 0.333f},
        {"Ирис", "Iris", 0.455f, 0.510f, 1.000f},
        {"Орхидея", "Orchid", 0.780f, 0.455f, 0.980f},
        {"Мята", "Mint", 0.298f, 0.780f, 0.545f},
    };
    inline constexpr int kCount = 4;

    inline int& Index()
    {
        static int index = -1;
        return index;
    }

    inline std::string Path()
    {
        return LarphopProfile::Dir() + "\\accent.txt";
    }

    inline void Load()
    {
        if (Index() >= 0)
            return;
        Index() = 0;
        std::ifstream in(Path());
        int value = 0;
        if (in >> value && value >= 0 && value < kCount)
            Index() = value;
    }

    inline void Save()
    {
        CreateDirectoryA(LarphopProfile::Dir().c_str(), nullptr);
        std::ofstream out(Path(), std::ios::trunc);
        if (out)
            out << Index();
    }

    inline const Swatch& Current()
    {
        Load();
        return kSwatches[Index()];
    }

    inline ImVec4 Vec(float alpha = 1.0f)
    {
        const Swatch& swatch = Current();
        return ImVec4(swatch.r, swatch.g, swatch.b, alpha);
    }

    inline ImU32 U32(int alpha = 255)
    {
        const Swatch& swatch = Current();
        return IM_COL32(
            static_cast<int>(swatch.r * 255.0f),
            static_cast<int>(swatch.g * 255.0f),
            static_cast<int>(swatch.b * 255.0f),
            alpha);
    }

    inline ImU32 Lift(int alpha = 255)
    {
        const Swatch& swatch = Current();
        const auto up = [](float channel) { return std::min(1.0f, channel + 0.14f); };
        return IM_COL32(
            static_cast<int>(up(swatch.r) * 255.0f),
            static_cast<int>(up(swatch.g) * 255.0f),
            static_cast<int>(up(swatch.b) * 255.0f),
            alpha);
    }

    inline ImU32 Deep(int alpha = 255)
    {
        const Swatch& swatch = Current();
        return IM_COL32(
            static_cast<int>(swatch.r * 0.62f * 255.0f),
            static_cast<int>(swatch.g * 0.55f * 255.0f),
            static_cast<int>(swatch.b * 0.72f * 255.0f),
            alpha);
    }

    // One shell, one stage, one card. The menu and the loader both read these,
    // so a swatch cannot drift between the two windows.
    inline ImVec4 Shell()
    {
        return ImVec4(0.055f, 0.048f, 0.078f, 1.0f);
    }

    inline ImVec4 Stage(bool dark)
    {
        const Swatch& swatch = Current();
        if (!dark)
        {
            return ImVec4(
                0.97f * 0.86f + swatch.r * 0.14f,
                0.96f * 0.86f + swatch.g * 0.14f,
                0.99f * 0.84f + swatch.b * 0.16f,
                1.0f);
        }
        return ImVec4(swatch.r * 0.110f, swatch.g * 0.094f, swatch.b * 0.141f, 1.0f);
    }

    inline ImVec4 Paper()
    {
        return ImVec4(0.965f, 0.958f, 0.978f, 1.0f);
    }

    // Menu chrome only. The loader keeps Shell / Card / Paper above.
    // Values are Apple's system background materials, not a pure black.
    inline ImVec4 MacWindow(bool dark)
    {
        return dark ? ImVec4(0.110f, 0.110f, 0.118f, 1.0f) : ImVec4(0.961f, 0.961f, 0.969f, 1.0f);
    }

    inline ImVec4 MacSidebar(bool dark)
    {
        return dark ? ImVec4(0.173f, 0.173f, 0.180f, 1.0f) : ImVec4(0.949f, 0.949f, 0.969f, 1.0f);
    }

    inline ImVec4 MacCard(bool dark)
    {
        return dark ? ImVec4(0.227f, 0.227f, 0.235f, 1.0f) : ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
    }

    inline ImVec4 MacInk(bool dark)
    {
        return dark ? ImVec4(1.0f, 1.0f, 1.0f, 1.0f) : ImVec4(0.114f, 0.114f, 0.122f, 1.0f);
    }

    inline ImVec4 MacSecondaryInk(bool dark)
    {
        return dark ? ImVec4(0.922f, 0.922f, 0.961f, 0.60f) : ImVec4(0.431f, 0.431f, 0.451f, 1.0f);
    }

    inline ImVec4 MacSeparator(bool dark)
    {
        return dark ? ImVec4(1.0f, 1.0f, 1.0f, 0.12f) : ImVec4(0.0f, 0.0f, 0.0f, 0.10f);
    }

    inline ImVec4 MacFill(bool dark)
    {
        return dark ? ImVec4(0.471f, 0.471f, 0.502f, 0.24f) : ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
    }

    inline ImVec4 Card(bool dark)
    {
        if (!dark)
            return ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
        const ImVec4 stage = Stage(dark);
        const ImVec4 accent = Vec();
        const float mix = 0.18f;
        return ImVec4(
            stage.x * (1.0f - mix) + accent.x * mix,
            stage.y * (1.0f - mix) + accent.y * mix,
            stage.z * (1.0f - mix) + accent.z * mix,
            1.0f);
    }

    inline ImVec4 Line(bool dark)
    {
        const ImVec4 accent = Vec();
        return ImVec4(accent.x, accent.y, accent.z, dark ? 0.42f : 0.32f);
    }

    inline ImU32 StageU32(bool dark)
    {
        const ImVec4 stage = Stage(dark);
        return IM_COL32(
            static_cast<int>(stage.x * 255.0f),
            static_cast<int>(stage.y * 255.0f),
            static_cast<int>(stage.z * 255.0f),
            255);
    }

    inline bool DrawSwatches(bool onDark = false)
    {
        Load();
        bool changed = false;
        const float rowH = 28.0f;
        const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x);
        const ImU32 nameIdle = onDark ? IM_COL32(214, 206, 228, 255) : IM_COL32(48, 36, 68, 255);
        for (int i = 0; i < kCount; ++i)
        {
            ImGui::PushID(i);
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const bool pressed = ImGui::InvisibleButton("##swatch", ImVec2(width, rowH));
            const bool hovered = ImGui::IsItemHovered();
            if (pressed && Index() != i)
            {
                Index() = i;
                Save();
                changed = true;
            }
            ImDrawList* draw = ImGui::GetWindowDrawList();
            const bool on = Index() == i;
            if (on || hovered)
                draw->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + rowH), U32(on ? 42 : 22), 8.0f);
            const Swatch& swatch = kSwatches[i];
            const ImU32 fill = IM_COL32(
                static_cast<int>(swatch.r * 255.0f),
                static_cast<int>(swatch.g * 255.0f),
                static_cast<int>(swatch.b * 255.0f),
                255);
            const float radius = 6.5f;
            const ImVec2 center(origin.x + 18.0f, origin.y + rowH * 0.5f);
            draw->AddCircleFilled(center, radius, fill, 20);
            if (on)
                draw->AddCircle(center, radius + 3.0f, U32(230), 20, 1.5f);
            const char* name = Tr(swatch.ru, swatch.en);
            const ImVec2 textSize = ImGui::CalcTextSize(name);
            draw->AddText(
                ImVec2(center.x + radius + 12.0f, origin.y + (rowH - textSize.y) * 0.5f),
                on ? (onDark ? Lift() : Deep()) : nameIdle,
                name);
            ImGui::PopID();
        }
        return changed;
    }

    // Rounded stroke around a column, with a slow breath and a bright segment
    // that walks the perimeter. Menu and loader call the same function, so the
    // swatch and the motion stay identical.
    inline void DrawColumnFrame(ImDrawList* draw, ImVec2 min, ImVec2 max, float rounding)
    {
        if (!draw)
            return;
        const float width = max.x - min.x;
        const float height = max.y - min.y;
        if (width < 8.0f || height < 8.0f)
            return;

        const float radius = std::min(rounding, std::min(width, height) * 0.5f);
        const float time = static_cast<float>(ImGui::GetTime());
        const float breath = 0.70f + 0.30f * std::sin(time * 1.7f);

        for (int layer = 3; layer >= 1; --layer)
        {
            const float grow = static_cast<float>(layer) * 1.4f;
            const int alpha = static_cast<int>((14.0f + 8.0f * static_cast<float>(4 - layer)) * breath);
            draw->AddRect(
                ImVec2(min.x - grow, min.y - grow),
                ImVec2(max.x + grow, max.y + grow),
                U32(std::clamp(alpha, 0, 80)),
                radius + grow,
                0,
                1.15f);
        }
        draw->AddRect(min, max, U32(static_cast<int>(128.0f + 70.0f * breath)), radius, 0, 1.35f);

        const float inset = 0.7f;
        const ImVec2 a(min.x + inset, min.y + inset);
        const ImVec2 b(max.x - inset, max.y - inset);
        const float arcRadius = std::max(1.0f, radius - inset);
        const float horiz = std::max(0.0f, (b.x - a.x) - arcRadius * 2.0f);
        const float vert = std::max(0.0f, (b.y - a.y) - arcRadius * 2.0f);
        const float arc = 1.5707963f * arcRadius;
        const float perimeter = horiz * 2.0f + vert * 2.0f + arc * 4.0f;
        if (perimeter < 1.0f)
            return;

        auto pointAt = [&](float distance) -> ImVec2 {
            distance = std::fmod(distance, perimeter);
            if (distance < 0.0f)
                distance += perimeter;
            auto take = [&](float length) {
                if (distance <= length)
                    return true;
                distance -= length;
                return false;
            };
            if (take(horiz))
                return ImVec2(a.x + arcRadius + distance, a.y);
            if (take(arc))
            {
                const float angle = -1.5707963f + (distance / arc) * 1.5707963f;
                return ImVec2(b.x - arcRadius + std::cos(angle) * arcRadius, a.y + arcRadius + std::sin(angle) * arcRadius);
            }
            if (take(vert))
                return ImVec2(b.x, a.y + arcRadius + distance);
            if (take(arc))
            {
                const float angle = (distance / arc) * 1.5707963f;
                return ImVec2(b.x - arcRadius + std::cos(angle) * arcRadius, b.y - arcRadius + std::sin(angle) * arcRadius);
            }
            if (take(horiz))
                return ImVec2(b.x - arcRadius - distance, b.y);
            if (take(arc))
            {
                const float angle = 1.5707963f + (distance / arc) * 1.5707963f;
                return ImVec2(a.x + arcRadius + std::cos(angle) * arcRadius, b.y - arcRadius + std::sin(angle) * arcRadius);
            }
            if (take(vert))
                return ImVec2(a.x, b.y - arcRadius - distance);
            const float angle = 3.1415926f + (distance / std::max(arc, 0.001f)) * 1.5707963f;
            return ImVec2(a.x + arcRadius + std::cos(angle) * arcRadius, a.y + arcRadius + std::sin(angle) * arcRadius);
        };

        const float head = std::fmod(time * 110.0f, perimeter);
        const float span = std::min(perimeter * 0.18f, 150.0f);
        const int steps = 16;
        ImVec2 previous = pointAt(head);
        for (int step = 1; step <= steps; ++step)
        {
            const float along = static_cast<float>(step) / static_cast<float>(steps);
            const ImVec2 point = pointAt(head - span * along);
            const int alpha = static_cast<int>((1.0f - along) * 230.0f);
            draw->AddLine(previous, point, Lift(std::clamp(alpha, 0, 255)), 2.1f);
            previous = point;
        }
    }
}
