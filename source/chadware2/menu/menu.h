#pragma once

#include <Windows.h>
#include <d3d11.h>
#include <atomic>
#include <span>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#include "../../../external/imgui/imgui.h"
#include "../../../external/imgui/imgui_impl_dx11.h"
#include "../../../external/imgui/imgui_impl_win32.h"

#include "fonts/LoadFonts.hpp"
#include "accent.h"

inline std::atomic_bool g_unloadRequested{ false };
inline void RequestUnload() { g_unloadRequested.store(true, std::memory_order_release); }
inline bool IsUnloadRequested() { return g_unloadRequested.load(std::memory_order_acquire); }

inline float g_UiScale = 1.0f;
inline float UiScale(float v) { return v * g_UiScale; }

// Soft glass, not a theme. Loading a config must not replace these.
constexpr float kMenuGlassWindow = 0.90f;
constexpr float kMenuGlassCard = 0.96f;
constexpr float kMenuGlassRail = 0.92f;
constexpr float kMenuGlassWindowLight = 0.96f;
constexpr float kMenuGlassCardLight = 1.0f;

enum MenuTab
{
    TAB_KNIVES = 0,
    TAB_WEAPONS,
    TAB_GLOVES,
    TAB_AGENTS,
    TAB_MUSIC,
    TAB_BHOP,
    TAB_CONFIG
};

struct IconGlyph
{
    ImWchar codepoint;
    ImVec2 offset = ImVec2(0.0f, 0.0f);
};

inline constexpr IconGlyph ICON_HOME = { 0xE9B2 };
inline constexpr IconGlyph ICON_INFO = { 0xE88E };
inline constexpr IconGlyph ICON_EDIT_PENCIL = { 0xF097 };
inline constexpr IconGlyph ICON_EDIT_SLIDERS = { 0xE429 };
inline constexpr IconGlyph ICON_RELOAD_SPINNER = { 0xE5D5 };
inline constexpr IconGlyph ICON_RELOAD_SPINNER_2 = { 0xF053 };
inline constexpr IconGlyph ICON_SEARCH_MAGNIFIER = { 0xEF7A };
inline constexpr IconGlyph ICON_SETTINGS_COG = { 0xE8B8 };
inline constexpr IconGlyph ICON_CLOSE = { 0xE5CD };
inline constexpr IconGlyph ICON_CHEVRON_DOWN = { 0xE5CF };
inline constexpr IconGlyph ICON_CHEVRON_LEFT = { 0xE5CB };
inline constexpr IconGlyph ICON_CHEVRON_RIGHT = { 0xE5CC };
inline constexpr IconGlyph ICON_CHEVRON_UP = { 0xE5CE };
inline constexpr IconGlyph ICON_CANCEL_CROSS = { 0xE5CD };
inline constexpr IconGlyph ICON_SAVE = { 0xE161 };
inline constexpr IconGlyph ICON_FOLDER_OPEN = { 0xE2C8 };
inline constexpr IconGlyph ICON_LOAD = { 0xE2C4 };
inline constexpr IconGlyph ICON_SKINS = { 0xE273 };
inline constexpr IconGlyph ICON_THEME = { 0xE40A };
inline constexpr IconGlyph ICON_SETTINGS = { 0xE8B8 };

class Menu
{
public:
    Menu();

    void init(HWND& window, ID3D11Device* pDevice, ID3D11DeviceContext* pContext, ID3D11RenderTargetView* mainRenderTargetView);
    void render();
    void toggleMenu();
    void shutdown();

    static void SetUsername(const std::string& name);
    std::string GetDisplayUsername() const;

    bool showMenu;

private:
    void RenderMenu();
    void CenterCursor();

    int activeTab;
    HWND gameWindow = nullptr;
    bool centerCursorPending = false;
};

void ReleaseMediaCover();

inline void DrawCenteredIcon(ImDrawList* drawList, ImFont* font, float fontSize, const IconGlyph& icon, const ImVec2& min, const ImVec2& max, ImU32 color)
{
    if (!drawList || !font)
        return;

    ImFontBaked* baked = font->GetFontBaked(fontSize);
    if (!baked)
        return;

    ImFontGlyph* glyph = baked->FindGlyphNoFallback(icon.codepoint);
    if (!glyph)
        return;

    const float glyphWidth = glyph->X1 - glyph->X0;
    const float glyphHeight = glyph->Y1 - glyph->Y0;
    const float boxWidth = max.x - min.x;
    const float boxHeight = max.y - min.y;

    ImVec2 pos(
        min.x + (boxWidth - glyphWidth) * 0.5f - glyph->X0 + UiScale(icon.offset.x),
        min.y + (boxHeight - glyphHeight) * 0.5f - glyph->Y0 + UiScale(icon.offset.y)
    );

    font->RenderChar(drawList, fontSize, pos, color, icon.codepoint);
}

inline bool NavButton(const IconGlyph& icon, const char* label, bool selected)
{
    ImGuiStyle& style = ImGui::GetStyle();

    const float height = UiScale(42.0f);
    const float width = ImGui::GetContentRegionAvail().x;
    const ImVec2 size(width, height);

    ImGui::InvisibleButton(label, size);

    const bool hovered = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();
    const bool pressed = ImGui::IsItemClicked();

    ImDrawList* drawList = ImGui::GetWindowDrawList();
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();

    ImVec4 bg;
    if (selected)
        bg = held ? style.Colors[ImGuiCol_TabActive] : hovered ? style.Colors[ImGuiCol_TabHovered] : style.Colors[ImGuiCol_TabActive];
    else
        bg = held ? style.Colors[ImGuiCol_ButtonActive] : hovered ? style.Colors[ImGuiCol_ButtonHovered] : style.Colors[ImGuiCol_Button];

    drawList->AddRectFilled(min, max, ImGui::GetColorU32(bg), UiScale(10.0f));

    const ImU32 textColor = ImGui::GetColorU32(ImGuiCol_Text);
    const float leftPadding = style.FramePadding.x;
    const float iconAreaWidth = UiScale(28.0f);
    const float spacing = style.ItemInnerSpacing.x;
    const ImVec2 iconMin(min.x + leftPadding, min.y);
    const ImVec2 iconMax(min.x + leftPadding + iconAreaWidth, max.y);

    DrawCenteredIcon(drawList, ImGui::GetFont(), ImGui::GetFontSize(), icon, iconMin, iconMax, textColor);

    const ImVec2 textSize = ImGui::CalcTextSize(label);
    const ImVec2 textPos(iconMax.x + spacing, min.y + ((max.y - min.y) - textSize.y) * 0.5f);
    drawList->AddText(textPos, textColor, label);

    return pressed;
}

inline bool IconButton(const char* id, const IconGlyph& icon, const ImVec2& size)
{
    ImGui::PushID(id);
    const bool pressed = ImGui::Button("##icon", size);

    DrawCenteredIcon(
        ImGui::GetWindowDrawList(),
        ImGui::GetFont(),
        ImGui::GetFontSize(),
        icon,
        ImGui::GetItemRectMin(),
        ImGui::GetItemRectMax(),
        ImGui::GetColorU32(ImGuiCol_Text));

    ImGui::PopID();
    return pressed;
}

inline void IconText(const IconGlyph& icon, const char* text)
{
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    ImFont* font = ImGui::GetFont();
    const float fontSize = ImGui::GetFontSize();
    const float lineHeight = ImGui::GetTextLineHeight();
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const ImVec2 textSize = ImGui::CalcTextSize(text);
    const float iconAreaWidth = lineHeight;
    const float spacing = ImGui::GetStyle().ItemInnerSpacing.x;

    DrawCenteredIcon(drawList, font, fontSize, icon, start, ImVec2(start.x + iconAreaWidth, start.y + lineHeight), ImGui::GetColorU32(ImGuiCol_Text));

    const ImVec2 textPos(start.x + iconAreaWidth + spacing, start.y + (lineHeight - textSize.y) * 0.5f);
    drawList->AddText(textPos, ImGui::GetColorU32(ImGuiCol_Text), text);

    ImGui::Dummy(ImVec2(iconAreaWidth + spacing + textSize.x, lineHeight));
}

inline void RenderSubTabSelector(const char* id, std::span<const char* const> tabs, int& selectedTab, float height = -1.0f)
{
    if (tabs.empty())
        return;

    if (height < 0.0f)
        height = UiScale(30.0f);

    selectedTab = std::clamp(selectedTab, 0, static_cast<int>(tabs.size()) - 1);

    const ImVec4 ink = ImGui::GetStyleColorVec4(ImGuiCol_Text);
    const bool light = (ink.x + ink.y + ink.z) < 1.5f;
    const ImU32 accent = light ? LarphopAccent::Deep() : LarphopAccent::Lift();
    const ImU32 quiet = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text);
    const ImU32 rule = light ? LarphopAccent::Deep(48) : LarphopAccent::Lift(42);

    ImGui::PushID(id);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    float x = origin.x;
    const float gap = UiScale(18.0f);
    const float fontSize = ImGui::GetFontSize();

    for (int i = 0; i < static_cast<int>(tabs.size()); ++i)
    {
        ImFont* font = (selectedTab == i && g_FontContentBold) ? g_FontContentBold : ImGui::GetFont();
        const ImVec2 textSize = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, tabs[i]);
        const ImVec2 size(textSize.x + UiScale(2.0f), height);
        ImGui::SetCursorScreenPos(ImVec2(x, origin.y));
        ImGui::PushID(i);
        ImGui::InvisibleButton("##tab", size);
        const bool hovered = ImGui::IsItemHovered();
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
            selectedTab = i;
        ImGui::PopID();

        const bool selected = selectedTab == i;
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddText(font, fontSize, ImVec2(x, origin.y + (height - textSize.y) * 0.5f), selected || hovered ? text : quiet, tabs[i]);
        if (selected)
            draw->AddRectFilled(ImVec2(x, origin.y + height - UiScale(2.0f)), ImVec2(x + textSize.x, origin.y + height), accent);

        x += textSize.x + gap;
    }

    const float lineRight = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
    ImGui::GetWindowDrawList()->AddLine(ImVec2(origin.x, origin.y + height), ImVec2(lineRight, origin.y + height), rule, 1.0f);
    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + height + UiScale(10.0f)));
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
    ImGui::PopID();
}

namespace MenuUI
{
    inline void BeginCompactContent()
    {
        if (g_FontContentRegular)
            ImGui::PushFont(g_FontContentRegular);

        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(UiScale(10.0f), UiScale(6.0f)));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(UiScale(8.0f), UiScale(8.0f)));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemInnerSpacing, ImVec2(UiScale(8.0f), UiScale(4.0f)));
    }

    inline void EndCompactContent()
    {
        ImGui::PopStyleVar(3);
        if (g_FontContentRegular)
            ImGui::PopFont();
    }

    inline void BeginTwoColumnGrid(const char* id)
    {
        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(UiScale(5.0f), 0.0f));
        ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoSavedSettings);
        ImGui::TableSetupColumn("##Left", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("##Right", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
    }

    inline void NextGridColumn()
    {
        ImGui::TableSetColumnIndex(1);
    }

    inline void EndTwoColumnGrid()
    {
        ImGui::EndTable();
        ImGui::PopStyleVar();
    }

    inline bool BeginCard(const char* id, const char* title)
    {
        const ImVec4 ink = ImGui::GetStyleColorVec4(ImGuiCol_Text);
        const bool light = (ink.x + ink.y + ink.z) < 1.5f;
        const bool dark = !light;
        const ImVec4 cardBg = LarphopAccent::MacCard(dark);
        const ImVec4 glassCard(
            cardBg.x, cardBg.y, cardBg.z, light ? kMenuGlassCardLight : kMenuGlassCard);
        const ImVec4 borderCol = light ? ImVec4(0.0f, 0.0f, 0.0f, 0.20f) : LarphopAccent::MacSeparator(dark);

        ImGui::PushStyleColor(ImGuiCol_ChildBg, glassCard);
        ImGui::PushStyleColor(ImGuiCol_Border, borderCol);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(UiScale(16.0f), UiScale(14.0f)));
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, UiScale(10.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.0f);

        const bool visible = ImGui::BeginChild(id, ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

        if (visible)
        {
            if (g_FontContentBold)
                ImGui::PushFont(g_FontContentBold);

            ImGui::TextUnformatted(title);

            if (g_FontContentBold)
                ImGui::PopFont();

            const ImVec2 rule = ImGui::GetCursorScreenPos();
            const float ruleW = ImGui::GetContentRegionAvail().x;
            ImGui::GetWindowDrawList()->AddLine(
                rule, ImVec2(rule.x + ruleW, rule.y), ImGui::GetColorU32(borderCol), 1.0f);
            ImGui::Dummy(ImVec2(1.0f, UiScale(8.0f)));
        }

        return visible;
    }

    inline void EndCard()
    {
        ImGui::EndChild();
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(2);
        ImGui::Dummy(ImVec2(0.0f, UiScale(10.0f)));
    }

    inline bool BeginSizedCard(const char* id, const char* title, const ImVec2& size, ImGuiWindowFlags flags = ImGuiWindowFlags_None)
    {
        const ImVec4 ink = ImGui::GetStyleColorVec4(ImGuiCol_Text);
        const bool light = (ink.x + ink.y + ink.z) < 1.5f;
        const bool dark = !light;
        const ImVec4 cardBg = LarphopAccent::MacCard(dark);
        const ImVec4 glassCard(
            cardBg.x, cardBg.y, cardBg.z, light ? kMenuGlassCardLight : kMenuGlassCard);
        const ImVec4 borderCol = light ? ImVec4(0.0f, 0.0f, 0.0f, 0.20f) : LarphopAccent::MacSeparator(dark);

        ImGui::PushStyleColor(ImGuiCol_ChildBg, glassCard);
        ImGui::PushStyleColor(ImGuiCol_Border, borderCol);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(UiScale(16.0f), UiScale(14.0f)));
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, UiScale(10.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.0f);

        const bool visible = ImGui::BeginChild(id, size, ImGuiChildFlags_Borders, flags);

        if (visible)
        {
            if (g_FontContentBold)
                ImGui::PushFont(g_FontContentBold);

            ImGui::TextUnformatted(title);

            if (g_FontContentBold)
                ImGui::PopFont();

            const ImVec2 rule = ImGui::GetCursorScreenPos();
            const float ruleW = ImGui::GetContentRegionAvail().x;
            ImGui::GetWindowDrawList()->AddLine(
                rule, ImVec2(rule.x + ruleW, rule.y), ImGui::GetColorU32(borderCol), 1.0f);
            ImGui::Dummy(ImVec2(1.0f, UiScale(8.0f)));
        }

        return visible;
    }

    inline void EndSizedCard()
    {
        ImGui::EndChild();
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(2);
    }

    inline bool ColorButtonPopup(const char* id, ImVec4& color, const ImVec4* previewColor = nullptr)
    {
        ImGui::PushID(id);

        const ImVec4 preview = previewColor ? *previewColor : color;
        const float size = ImGui::GetFrameHeight();
        const bool pressed = ImGui::ColorButton("##Colour", preview, ImGuiColorEditFlags_AlphaPreviewHalf, ImVec2(size, size));
        const ImVec2 buttonMin = ImGui::GetItemRectMin();
        const ImVec2 buttonMax = ImGui::GetItemRectMax();

        if (pressed)
            ImGui::OpenPopup("##ColourPopup");

        const float popupWidth = UiScale(360.0f);
        const float estimatedPopupHeight = UiScale(390.0f);

        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        const float workLeft = viewport->WorkPos.x + UiScale(8.0f);
        const float workTop = viewport->WorkPos.y + UiScale(8.0f);
        const float workRight = viewport->WorkPos.x + viewport->WorkSize.x - UiScale(8.0f);
        const float workBottom = viewport->WorkPos.y + viewport->WorkSize.y - UiScale(8.0f);

        float popupX = buttonMax.x - popupWidth;
        popupX = std::clamp(popupX, workLeft, std::max(workLeft, workRight - popupWidth));

        float popupY = buttonMax.y + UiScale(5.0f);
        if (popupY + estimatedPopupHeight > workBottom)
            popupY = std::max(workTop, buttonMin.y - estimatedPopupHeight - UiScale(5.0f));

        ImGui::SetNextWindowPos(ImVec2(popupX, popupY), ImGuiCond_Appearing);
        ImGui::SetNextWindowSizeConstraints(ImVec2(popupWidth, 0.0f), ImVec2(popupWidth, FLT_MAX));

        if (ImGui::BeginPopup("##ColourPopup", ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings))
        {
            if (g_FontContentBold)
                ImGui::PushFont(g_FontContentBold);

            ImGui::TextUnformatted("Colour");

            if (g_FontContentBold)
                ImGui::PopFont();

            ImGui::Separator();
            ImGui::Spacing();

            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::ColorPicker4("##Picker", reinterpret_cast<float*>(&color), ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_DisplayRGB | ImGuiColorEditFlags_DisplayHSV | ImGuiColorEditFlags_DisplayHex);
            ImGui::EndPopup();
        }

        ImGui::PopID();
        return pressed;
    }

    inline bool Switch(const char* label, bool* value)
    {
        if (!value)
            return false;

        ImGui::PushID(label);
        const float height = UiScale(22.0f);
        const float width = height * 1.72f;
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const bool pressed = ImGui::InvisibleButton("##switch", ImVec2(width, height));
        const bool hovered = ImGui::IsItemHovered();
        if (pressed)
            *value = !*value;

        const ImGuiID id = ImGui::GetItemID();
        ImGuiStorage* storage = ImGui::GetStateStorage();
        float shown = storage ? storage->GetFloat(id, *value ? 1.0f : 0.0f) : (*value ? 1.0f : 0.0f);
        const float target = *value ? 1.0f : 0.0f;
        const float step = ImGui::GetIO().DeltaTime > 0.0f ? ImGui::GetIO().DeltaTime : (1.0f / 60.0f);
        shown += (target - shown) * std::clamp(step * 14.0f, 0.0f, 1.0f);
        if (storage)
            storage->SetFloat(id, shown);

        const ImVec4 ink = ImGui::GetStyleColorVec4(ImGuiCol_Text);
        const bool light = (ink.x + ink.y + ink.z) < 1.5f;
        const ImU32 off = light ? IM_COL32(188, 188, 196, 255) : IM_COL32(255, 255, 255, 36);
        const ImU32 on = light ? LarphopAccent::Deep() : LarphopAccent::U32();
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + height), off, height * 0.5f);
        if (shown > 0.01f)
        {
            const int alpha = static_cast<int>(std::clamp(shown, 0.0f, 1.0f) * 255.0f);
            draw->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + height), (on & 0x00FFFFFFu) | (static_cast<ImU32>(alpha) << 24), height * 0.5f);
        }
        if (hovered)
            draw->AddRect(origin, ImVec2(origin.x + width, origin.y + height), IM_COL32(255, 255, 255, light ? 40 : 28), height * 0.5f, 0, 1.0f);

        const float knob = height - UiScale(4.0f);
        const float travel = width - knob - UiScale(4.0f);
        const float knobX = origin.x + UiScale(2.0f) + travel * shown;
        const float knobY = origin.y + (height - knob) * 0.5f;
        draw->AddCircleFilled(ImVec2(knobX + knob * 0.5f, knobY + knob * 0.5f), knob * 0.5f, IM_COL32(255, 255, 255, 255), 28);
        if (light)
            draw->AddCircle(ImVec2(knobX + knob * 0.5f, knobY + knob * 0.5f), knob * 0.5f, IM_COL32(0, 0, 0, 70), 28, 1.0f);

        ImGui::SameLine(0.0f, UiScale(10.0f));
        const ImVec2 labelSize = ImGui::CalcTextSize(label);
        ImGui::SetCursorScreenPos(ImVec2(origin.x + width + UiScale(10.0f), origin.y));
        const bool labelPressed = ImGui::InvisibleButton("##switch_label", ImVec2(std::max(labelSize.x, 1.0f), height));
        const ImVec2 labelMin = ImGui::GetItemRectMin();
        draw->AddText(
            ImVec2(labelMin.x, labelMin.y + (height - labelSize.y) * 0.5f),
            ImGui::GetColorU32(ImGuiCol_Text),
            label);
        if (labelPressed)
            *value = !*value;
        ImGui::PopID();
        return pressed || labelPressed;
    }

    inline bool ToggleRow(const char* id, const char* label, bool* value)
    {
        ImGui::PushID(id);
        const bool changed = Switch(label, value);
        ImGui::PopID();
        return changed;
    }

    inline void RightAlignedValue(const char* text)
    {
        if (!text || !text[0])
            return;

        const ImVec2 prevMin = ImGui::GetItemRectMin();
        const ImVec2 prevMax = ImGui::GetItemRectMax();
        const float textH = ImGui::GetTextLineHeight();
        const float width = ImGui::CalcTextSize(text).x;
        const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
        const float x = std::max(prevMax.x + UiScale(12.0f), right - width);
        const float rowH = std::max(textH, prevMax.y - prevMin.y);
        const float y = prevMin.y + (rowH - textH) * 0.5f;
        ImGui::GetWindowDrawList()->AddText(ImVec2(x, y), ImGui::GetColorU32(ImGuiCol_TextDisabled), text);
    }

    inline bool SliderFloat(const char* id, const char* label, float* value, float minValue, float maxValue, const char* valueFormat)
    {
        ImGui::PushID(id);
        ImGui::TextUnformatted(label);

        char valueText[64]{};
        snprintf(valueText, sizeof(valueText), valueFormat, *value);
        RightAlignedValue(valueText);

        ImGui::SetNextItemWidth(-FLT_MIN);
        const bool changed = ImGui::SliderFloat("##Slider", value, minValue, maxValue, "");
        ImGui::PopID();
        return changed;
    }

    inline float RightAlignedControlX(float width, float rightReserve = 0.0f)
    {
        return std::max(ImGui::GetCursorPosX(), ImGui::GetWindowContentRegionMax().x - rightReserve - width);
    }

    inline void ColorRow(const char* id, const char* label, ImVec4& color, const ImVec4* previewColor = nullptr)
    {
        ImGui::PushID(id);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label);
        ImGui::SameLine();

        const float buttonSize = ImGui::GetFrameHeight();
        ImGui::SetCursorPosX(RightAlignedControlX(buttonSize));
        ColorButtonPopup("Colour", color, previewColor);

        ImGui::PopID();
    }
}