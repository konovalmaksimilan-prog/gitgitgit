#pragma once

#include "imgui.h"

#include <algorithm>
#include <cmath>

// Leaping rabbit, the same idea as the old thick hop mark: one stroke, a round tail, two ears.
// Drawn, not a texture, so the loader and the in-game window stay sharp at any size.

inline void DrawLarphopMark(ImDrawList* draw, ImVec2 min, float size, ImU32 violet)
{
    if (!draw || size < 2.0f)
        return;

    const ImVec2 max(min.x + size, min.y + size);

    const float pulse = 0.90f + 0.10f * std::sin(static_cast<float>(ImGui::GetTime()) * 1.6f);
    ImVec4 tint = ImGui::ColorConvertU32ToFloat4(violet);
    tint.w *= pulse;
    const ImU32 ink = ImGui::ColorConvertFloat4ToU32(tint);

    auto at = [&](float x, float y) {
        return ImVec2(min.x + size * x, min.y + size * y);
    };
    auto cap = [&](ImVec2 center, float radius) {
        draw->AddCircleFilled(center, radius, ink, 16);
    };
    auto limb = [&](ImVec2 a, ImVec2 b, float thick) {
        draw->AddLine(a, b, ink, thick);
        cap(a, thick * 0.5f);
        cap(b, thick * 0.5f);
    };

    draw->PushClipRect(min, max, true);

    const float body = std::max(2.2f, size * 0.20f);
    const float ear = std::max(1.8f, size * 0.13f);

    cap(at(0.30f, 0.70f), size * 0.11f);
    draw->AddBezierCubic(at(0.34f, 0.64f), at(0.42f, 0.34f), at(0.54f, 0.52f), at(0.62f, 0.42f), ink, body, 18);
    cap(at(0.34f, 0.64f), body * 0.55f);
    cap(at(0.62f, 0.42f), body * 0.5f);
    cap(at(0.70f, 0.38f), size * 0.13f);
    limb(at(0.64f, 0.30f), at(0.52f, 0.10f), ear);
    limb(at(0.74f, 0.28f), at(0.90f, 0.10f), ear);
    limb(at(0.76f, 0.44f), at(0.90f, 0.36f), std::max(1.6f, size * 0.08f));

    draw->PopClipRect();
}

inline void DrawLarphopWord(ImDrawList* draw, ImFont* font, float size, ImVec2 origin, float width, ImU32 color)
{
    if (!draw || !font || size < 2.0f || width < 8.0f)
        return;

    const char* word = "larphop";
    constexpr int count = 7;
    float advances[count]{};
    float natural = 0.0f;
    for (int i = 0; i < count; ++i)
    {
        char one[2] = { word[i], 0 };
        advances[i] = font->CalcTextSizeA(size, FLT_MAX, 0.0f, one).x;
        natural += advances[i];
    }

    const float gap = count > 1 && width > natural
        ? std::min((width - natural) / static_cast<float>(count - 1), size * 0.72f)
        : 0.0f;
    const float used = natural + gap * static_cast<float>(count - 1);
    float x = origin.x + std::max(0.0f, (width - used) * 0.5f);
    for (int i = 0; i < count; ++i)
    {
        char one[2] = { word[i], 0 };
        draw->AddText(font, size, ImVec2(x, origin.y), color, one);
        draw->AddText(font, size, ImVec2(x + std::max(0.6f, size * 0.035f), origin.y), color, one);
        x += advances[i] + gap;
    }
}

inline void DrawIconPlate(ImDrawList* draw, ImVec2 min, float size, bool hovered, bool light)
{
    if (!draw || size < 2.0f)
        return;
    const ImVec2 max(min.x + size, min.y + size);
    const ImU32 fill = hovered
        ? (light ? IM_COL32(88, 48, 140, 32) : IM_COL32(255, 255, 255, 30))
        : (light ? IM_COL32(88, 48, 140, 16) : IM_COL32(255, 255, 255, 14));
    draw->AddRectFilled(min, max, fill, size * 0.32f);
}

inline void DrawMoonIcon(ImDrawList* draw, ImVec2 center, float radius, ImU32 color)
{
    if (!draw || radius < 1.0f)
        return;
    draw->PathClear();
    draw->PathArcTo(center, radius, 0.55f, 5.15f, 22);
    draw->PathStroke(color, ImDrawFlags_None, std::max(1.15f, radius * 0.34f));
}

inline void DrawSunIcon(ImDrawList* draw, ImVec2 center, float radius, ImU32 color)
{
    if (!draw || radius < 1.0f)
        return;
    const float thick = std::max(1.1f, radius * 0.16f);
    draw->AddCircle(center, radius * 0.38f, color, 18, thick);
    for (int i = 0; i < 8; ++i)
    {
        const float angle = 6.2831853f * (static_cast<float>(i) / 8.0f);
        const float c = std::cos(angle);
        const float s = std::sin(angle);
        draw->AddLine(
            ImVec2(center.x + c * radius * 0.56f, center.y + s * radius * 0.56f),
            ImVec2(center.x + c * radius, center.y + s * radius),
            color,
            thick);
    }
}

inline void DrawLegacyFlag(ImDrawList* draw, ImVec2 min, ImVec2 max, bool russian, bool hovered)
{
    if (!draw)
        return;
    const float height = max.y - min.y;
    const float width = max.x - min.x;
    if (width < 4.0f || height < 4.0f)
        return;

    const float round = height * 0.42f;
    draw->AddRectFilled(min, max, hovered ? IM_COL32(255, 255, 255, 34) : IM_COL32(255, 255, 255, 12), round);
    draw->AddRect(min, max, hovered ? IM_COL32(255, 255, 255, 70) : IM_COL32(255, 255, 255, 26), round);

    const float inset = std::max(2.0f, height * 0.18f);
    const ImVec2 flagMin(min.x + inset, min.y + inset);
    const ImVec2 flagMax(max.x - inset, max.y - inset);
    const float flagW = flagMax.x - flagMin.x;
    const float flagH = flagMax.y - flagMin.y;
    if (flagW < 2.0f || flagH < 2.0f)
        return;

    draw->PushClipRect(flagMin, flagMax, true);
    if (russian)
    {
        const float band = flagH / 3.0f;
        draw->AddRectFilled(flagMin, ImVec2(flagMax.x, flagMin.y + band), IM_COL32(255, 255, 255, 255));
        draw->AddRectFilled(ImVec2(flagMin.x, flagMin.y + band), ImVec2(flagMax.x, flagMin.y + band * 2.0f), IM_COL32(0, 57, 166, 255));
        draw->AddRectFilled(ImVec2(flagMin.x, flagMin.y + band * 2.0f), flagMax, IM_COL32(213, 43, 30, 255));
    }
    else
    {
        draw->AddRectFilled(flagMin, flagMax, IM_COL32(1, 33, 105, 255));
        const float white = std::max(1.0f, flagH * 0.34f);
        const float red = std::max(1.0f, flagH * 0.18f);
        draw->AddLine(flagMin, flagMax, IM_COL32(255, 255, 255, 255), white * 0.55f);
        draw->AddLine(ImVec2(flagMax.x, flagMin.y), ImVec2(flagMin.x, flagMax.y), IM_COL32(255, 255, 255, 255), white * 0.55f);
        draw->AddLine(flagMin, flagMax, IM_COL32(200, 16, 46, 255), red * 0.45f);
        draw->AddLine(ImVec2(flagMax.x, flagMin.y), ImVec2(flagMin.x, flagMax.y), IM_COL32(200, 16, 46, 255), red * 0.45f);
        draw->AddLine(ImVec2(flagMin.x + flagW * 0.5f, flagMin.y), ImVec2(flagMin.x + flagW * 0.5f, flagMax.y), IM_COL32(255, 255, 255, 255), white);
        draw->AddLine(ImVec2(flagMin.x, flagMin.y + flagH * 0.5f), ImVec2(flagMax.x, flagMin.y + flagH * 0.5f), IM_COL32(255, 255, 255, 255), white);
        draw->AddLine(ImVec2(flagMin.x + flagW * 0.5f, flagMin.y), ImVec2(flagMin.x + flagW * 0.5f, flagMax.y), IM_COL32(200, 16, 46, 255), red);
        draw->AddLine(ImVec2(flagMin.x, flagMin.y + flagH * 0.5f), ImVec2(flagMax.x, flagMin.y + flagH * 0.5f), IM_COL32(200, 16, 46, 255), red);
    }
    draw->PopClipRect();
}
