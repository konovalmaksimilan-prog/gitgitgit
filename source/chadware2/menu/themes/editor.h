#pragma once
#include <string>
#include <vector>
#include "../menu.h"

struct ThemePreset {
    float alpha = 0.95f;
    float aWin = 0.95f;
    float aChild = 0.90f;
    float aFrame = 0.85f;
    float aTitle = 0.95f;
    float aPopup = 0.95f;
    float aMenu = 0.95f;
    float rWin = 12.0f;
    float rChild = 8.0f;
    float rFrame = 6.0f;
    float rPopup = 6.0f;
    float rScroll = 8.0f;
    float rGrab = 8.0f;
    float rTab = 8.0f;
    ImVec2 framePadding = ImVec2(10.0f, 8.0f);
    ImVec4 colors[ImGuiCol_COUNT]{};
    float fontScale = 1.0f;

    void FromCurrentStyle();
    void ApplyToImGui() const;
};

ThemePreset MakeDefaultPreset();
ThemePreset MakeDarkPinkPreset();

bool SavePresetToFile(const ThemePreset& T, const std::string& name);
bool LoadPresetFromFile(ThemePreset& T, const std::string& name);
void ListPresetFiles(std::vector<std::string>& outNames);
bool ApplyThemePresetByName(const std::string& name);

void RenderThemeEditor();
void DrawStyleEditor();