#include "menu.h"
#include "skinchanger/skinchanger_menu.h"
#include "themes/editor.h"
#include "settings/settings.h"
#include "brand_mark.h"
#include "../features/model_preview/model_preview.h"
#include "../features/movement/bhop.h"
#include "../features/media/media.hpp"
#include "../features/media/media_window.h"
#include "../features/online/online.h"
#include "localization.h"
#include "../profile.h"
#include "accent.h"
#include "..//config/config.h"

#include <wincodec.h>
#include <cmath>
#include <ctime>

#include <fstream>
#include <vector>

void RenderKnivesTab();
void RenderWeaponsTab();
void RenderGlovesTab();
void RenderAgentsTab();
void RenderMusicTab();
void RenderBhopTab();
void RenderMediaWindow();
void RenderConfigTab();

static std::string g_usernameOverride;

namespace
{
    static bool g_darkTheme = true;

#define APPLE_ACCENT LarphopAccent::U32()
#define APPLE_ACCENT_HOVER LarphopAccent::Lift()
#define APPLE_ACCENT_FILL LarphopAccent::U32(78)
    constexpr ImU32 APPLE_PILL_BG = IM_COL32(186, 140, 235, 18);
    constexpr ImU32 APPLE_PILL_BORDER = IM_COL32(186, 140, 235, 42);
    constexpr ImU32 APPLE_PILL_HOVER = IM_COL32(186, 140, 235, 32);
}

static ID3D11ShaderResourceView* DecodeCover(ID3D11Device* device, const std::vector<std::uint8_t>& bytes, unsigned* outW, unsigned* outH) {
    if (outW)
        *outW = 0;
    if (outH)
        *outH = 0;
    if (!device || bytes.empty() || bytes.size() > 8u * 1024u * 1024u)
        return nullptr;

    IWICImagingFactory* factory = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    if (hr == CO_E_NOTINITIALIZED) {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    }
    if (FAILED(hr) || !factory)
        return nullptr;

    IWICStream* stream = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* converter = nullptr;
    ID3D11Texture2D* texture = nullptr;
    ID3D11ShaderResourceView* view = nullptr;

    hr = factory->CreateStream(&stream);
    if (SUCCEEDED(hr))
        hr = stream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()), static_cast<DWORD>(bytes.size()));
    if (SUCCEEDED(hr))
        hr = factory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder);
    if (SUCCEEDED(hr))
        hr = decoder->GetFrame(0, &frame);

    UINT w = 0, h = 0;
    if (SUCCEEDED(hr))
        hr = frame->GetSize(&w, &h);
    if (SUCCEEDED(hr) && (w == 0 || h == 0))
        hr = E_FAIL;

    IWICBitmapScaler* scaler = nullptr;
    IWICBitmapSource* source = frame;
    if (SUCCEEDED(hr) && (w > 768 || h > 768))
    {
        const float fit = 768.f / static_cast<float>(w > h ? w : h);
        const UINT nw = std::max(1u, static_cast<UINT>(static_cast<float>(w) * fit));
        const UINT nh = std::max(1u, static_cast<UINT>(static_cast<float>(h) * fit));
        hr = factory->CreateBitmapScaler(&scaler);
        if (SUCCEEDED(hr))
            hr = scaler->Initialize(frame, nw, nh, WICBitmapInterpolationModeFant);
        if (SUCCEEDED(hr))
        {
            source = scaler;
            w = nw;
            h = nh;
        }
    }
    if (SUCCEEDED(hr))
        hr = factory->CreateFormatConverter(&converter);
    if (SUCCEEDED(hr))
        hr = converter->Initialize(source, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.f, WICBitmapPaletteTypeCustom);

    std::vector<BYTE> rgba;
    if (SUCCEEDED(hr)) {
        rgba.resize(static_cast<std::size_t>(w) * h * 4u);
        hr = converter->CopyPixels(nullptr, w * 4u, static_cast<UINT>(rgba.size()), rgba.data());
    }
    if (SUCCEEDED(hr)) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = w;
        desc.Height = h;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA sub{};
        sub.pSysMem = rgba.data();
        sub.SysMemPitch = w * 4u;
        hr = device->CreateTexture2D(&desc, &sub, &texture);
    }
    if (SUCCEEDED(hr))
        hr = device->CreateShaderResourceView(texture, nullptr, &view);
    if (SUCCEEDED(hr))
    {
        if (outW)
            *outW = w;
        if (outH)
            *outH = h;
    }

    if (texture)
        texture->Release();
    if (converter)
        converter->Release();
    if (scaler)
        scaler->Release();
    if (frame)
        frame->Release();
    if (decoder)
        decoder->Release();
    if (stream)
        stream->Release();
    factory->Release();
    return SUCCEEDED(hr) ? view : nullptr;
}

struct CoverGpu {
    ID3D11Device* device = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    std::uint64_t hash = 0;
    unsigned texW = 0;
    unsigned texH = 0;
    bool failed = false;

    void release_tex() {
        if (srv) {
            srv->Release();
            srv = nullptr;
        }
        hash = 0;
        texW = 0;
        texH = 0;
        failed = false;
    }

    void sync(std::uint64_t h, const std::vector<std::uint8_t>* bytes) {
        if (!bytes || bytes->empty()) {
            release_tex();
            return;
        }
        if (h == hash && (srv || failed))
            return;
        if (srv) {
            srv->Release();
            srv = nullptr;
        }
        hash = h;
        failed = false;
        texW = 0;
        texH = 0;
        if (!device) {
            hash = 0;
            return;
        }
        srv = DecodeCover(device, *bytes, &texW, &texH);
        failed = srv == nullptr;
    }
};

static CoverGpu g_cover;

void ReleaseMediaCover() {
    g_cover.release_tex();
}

static void ApplyAppleStyle(bool dark = true, bool colorsOnly = false)
{
    ImGuiStyle& style = ImGui::GetStyle();

    if (!colorsOnly)
    {
        style.WindowRounding = 12.0f;
        style.ChildRounding = 10.0f;
        style.FrameRounding = 8.0f;
        style.GrabRounding = 8.0f;
        style.TabRounding = 8.0f;
        style.ScrollbarRounding = 8.0f;
        style.PopupRounding = 10.0f;

        style.WindowBorderSize = 1.0f;
        style.ChildBorderSize = 1.0f;
        style.FrameBorderSize = 0.0f;

        style.WindowPadding = ImVec2(16.0f, 16.0f);
        style.FramePadding = ImVec2(10.0f, 6.0f);
        style.ItemSpacing = ImVec2(8.0f, 8.0f);
        style.ItemInnerSpacing = ImVec2(8.0f, 4.0f);
        style.ScrollbarSize = 8.0f;
    }

    ImVec4* c = style.Colors;
    const ImVec4 accent = LarphopAccent::Vec();
    // A loaded preset used to write Style.Alpha and the old purple palette.
    // The swatch owns the colors, and the glass constants own the alpha.
    style.Alpha = 1.0f;

    if (!dark) {
        const ImVec4 line = LarphopAccent::MacSeparator(false);
        c[ImGuiCol_WindowBg] = LarphopAccent::MacWindow(false);
        c[ImGuiCol_WindowBg].w = kMenuGlassWindowLight;
        c[ImGuiCol_ChildBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
        c[ImGuiCol_PopupBg] = ImVec4(1.0f, 1.0f, 1.0f, 0.98f);
        c[ImGuiCol_Border] = ImVec4(0.0f, 0.0f, 0.0f, 0.22f);
        c[ImGuiCol_BorderShadow] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
        c[ImGuiCol_Text] = ImVec4(0.05f, 0.05f, 0.06f, 1.0f);
        c[ImGuiCol_TextDisabled] = ImVec4(0.29f, 0.29f, 0.32f, 1.0f);
        c[ImGuiCol_FrameBg] = ImVec4(0.90f, 0.90f, 0.92f, 1.0f);
        c[ImGuiCol_FrameBgHovered] = ImVec4(0.86f, 0.86f, 0.88f, 1.0f);
        c[ImGuiCol_FrameBgActive] = ImVec4(accent.x, accent.y, accent.z, 0.18f);
        c[ImGuiCol_TitleBg] = LarphopAccent::MacWindow(false);
        c[ImGuiCol_TitleBgActive] = LarphopAccent::MacWindow(false);
        c[ImGuiCol_TitleBgCollapsed] = LarphopAccent::MacWindow(false);
        c[ImGuiCol_MenuBarBg] = LarphopAccent::MacSidebar(false);
        c[ImGuiCol_ScrollbarBg] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
        c[ImGuiCol_ScrollbarGrab] = ImVec4(0.0f, 0.0f, 0.0f, 0.18f);
        c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.0f, 0.0f, 0.0f, 0.28f);
        c[ImGuiCol_ScrollbarGrabActive] = ImVec4(accent.x, accent.y, accent.z, 0.80f);
        c[ImGuiCol_CheckMark] = accent;
        c[ImGuiCol_SliderGrab] = ImVec4(accent.x, accent.y, accent.z, 0.85f);
        c[ImGuiCol_SliderGrabActive] = accent;
        c[ImGuiCol_Button] = ImVec4(0.898f, 0.898f, 0.918f, 1.0f);
        c[ImGuiCol_ButtonHovered] = ImVec4(0.82f, 0.82f, 0.85f, 1.0f);
        c[ImGuiCol_ButtonActive] = ImVec4(accent.x, accent.y, accent.z, 0.22f);
        c[ImGuiCol_Header] = ImVec4(accent.x, accent.y, accent.z, 0.12f);
        c[ImGuiCol_HeaderHovered] = ImVec4(accent.x, accent.y, accent.z, 0.20f);
        c[ImGuiCol_HeaderActive] = ImVec4(accent.x, accent.y, accent.z, 0.28f);
        c[ImGuiCol_Separator] = ImVec4(0.0f, 0.0f, 0.0f, 0.16f);
        c[ImGuiCol_SeparatorHovered] = ImVec4(accent.x, accent.y, accent.z, 0.45f);
        c[ImGuiCol_SeparatorActive] = ImVec4(accent.x, accent.y, accent.z, 0.70f);
        c[ImGuiCol_ResizeGrip] = ImVec4(0.0f, 0.0f, 0.0f, 0.08f);
        c[ImGuiCol_ResizeGripHovered] = ImVec4(accent.x, accent.y, accent.z, 0.40f);
        c[ImGuiCol_ResizeGripActive] = ImVec4(accent.x, accent.y, accent.z, 0.65f);
        c[ImGuiCol_Tab] = ImVec4(0.0f, 0.0f, 0.0f, 0.03f);
        c[ImGuiCol_TabHovered] = ImVec4(0.0f, 0.0f, 0.0f, 0.06f);
        c[ImGuiCol_TabActive] = ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
        c[ImGuiCol_TabUnfocused] = ImVec4(0.0f, 0.0f, 0.0f, 0.02f);
        c[ImGuiCol_TabUnfocusedActive] = ImVec4(1.0f, 1.0f, 1.0f, 0.70f);
        c[ImGuiCol_PlotLines] = ImVec4(0.20f, 0.20f, 0.22f, 1.00f);
        c[ImGuiCol_PlotLinesHovered] = accent;
        c[ImGuiCol_PlotHistogram] = ImVec4(accent.x, accent.y, accent.z, 0.70f);
        c[ImGuiCol_PlotHistogramHovered] = accent;
        c[ImGuiCol_TableHeaderBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.03f);
        c[ImGuiCol_TableBorderStrong] = line;
        c[ImGuiCol_TableBorderLight] = ImVec4(0.0f, 0.0f, 0.0f, 0.06f);
        c[ImGuiCol_TableRowBg] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
        c[ImGuiCol_TableRowBgAlt] = ImVec4(0.0f, 0.0f, 0.0f, 0.03f);
        c[ImGuiCol_TextSelectedBg] = ImVec4(accent.x, accent.y, accent.z, 0.22f);
        c[ImGuiCol_DragDropTarget] = ImVec4(accent.x, accent.y, accent.z, 0.85f);
        c[ImGuiCol_NavHighlight] = ImVec4(accent.x, accent.y, accent.z, 0.75f);
        c[ImGuiCol_NavWindowingHighlight] = ImVec4(1.00f, 1.00f, 1.00f, 0.70f);
        c[ImGuiCol_NavWindowingDimBg] = ImVec4(0.80f, 0.80f, 0.80f, 0.20f);
        c[ImGuiCol_ModalWindowDimBg] = ImVec4(0.80f, 0.80f, 0.80f, 0.35f);
        return;
    }

    const ImVec4 ink = LarphopAccent::MacInk(true);
    const ImVec4 secondary = LarphopAccent::MacSecondaryInk(true);
    const ImVec4 line = LarphopAccent::MacSeparator(true);
    c[ImGuiCol_WindowBg] = LarphopAccent::MacWindow(true);
    c[ImGuiCol_WindowBg].w = kMenuGlassWindow;
    c[ImGuiCol_ChildBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    c[ImGuiCol_PopupBg] = LarphopAccent::MacCard(true);
    c[ImGuiCol_PopupBg].w = 0.98f;
    c[ImGuiCol_Border] = line;
    c[ImGuiCol_BorderShadow] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);

    c[ImGuiCol_Text] = ink;
    c[ImGuiCol_TextDisabled] = secondary;

    c[ImGuiCol_FrameBg] = LarphopAccent::MacFill(true);
    c[ImGuiCol_FrameBgHovered] = ImVec4(1.00f, 1.00f, 1.00f, 0.08f);
    c[ImGuiCol_FrameBgActive] = ImVec4(accent.x, accent.y, accent.z, 0.22f);

    c[ImGuiCol_TitleBg] = LarphopAccent::MacWindow(true);
    c[ImGuiCol_TitleBgActive] = LarphopAccent::MacWindow(true);
    c[ImGuiCol_TitleBgCollapsed] = LarphopAccent::MacWindow(true);

    c[ImGuiCol_MenuBarBg] = LarphopAccent::MacSidebar(true);

    c[ImGuiCol_ScrollbarBg] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    c[ImGuiCol_ScrollbarGrab] = ImVec4(1.00f, 1.00f, 1.00f, 0.22f);
    c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(1.00f, 1.00f, 1.00f, 0.34f);
    c[ImGuiCol_ScrollbarGrabActive] = ImVec4(accent.x, accent.y, accent.z, 0.75f);

    c[ImGuiCol_CheckMark] = accent;
    c[ImGuiCol_SliderGrab] = ImVec4(accent.x, accent.y, accent.z, 0.80f);
    c[ImGuiCol_SliderGrabActive] = accent;

    c[ImGuiCol_Button] = LarphopAccent::MacFill(true);
    c[ImGuiCol_ButtonHovered] = ImVec4(1.00f, 1.00f, 1.00f, 0.10f);
    c[ImGuiCol_ButtonActive] = ImVec4(accent.x, accent.y, accent.z, 0.34f);

    c[ImGuiCol_Header] = ImVec4(accent.x, accent.y, accent.z, 0.16f);
    c[ImGuiCol_HeaderHovered] = ImVec4(accent.x, accent.y, accent.z, 0.24f);
    c[ImGuiCol_HeaderActive] = ImVec4(accent.x, accent.y, accent.z, 0.32f);

    c[ImGuiCol_Separator] = line;
    c[ImGuiCol_SeparatorHovered] = ImVec4(accent.x, accent.y, accent.z, 0.45f);
    c[ImGuiCol_SeparatorActive] = ImVec4(accent.x, accent.y, accent.z, 0.70f);

    c[ImGuiCol_ResizeGrip] = ImVec4(1.00f, 1.00f, 1.00f, 0.08f);
    c[ImGuiCol_ResizeGripHovered] = ImVec4(accent.x, accent.y, accent.z, 0.40f);
    c[ImGuiCol_ResizeGripActive] = ImVec4(accent.x, accent.y, accent.z, 0.65f);

    c[ImGuiCol_Tab] = ImVec4(1.00f, 1.00f, 1.00f, 0.04f);
    c[ImGuiCol_TabHovered] = ImVec4(1.00f, 1.00f, 1.00f, 0.08f);
    c[ImGuiCol_TabActive] = LarphopAccent::MacCard(true);
    c[ImGuiCol_TabUnfocused] = ImVec4(1.00f, 1.00f, 1.00f, 0.03f);
    c[ImGuiCol_TabUnfocusedActive] = LarphopAccent::MacSidebar(true);

    c[ImGuiCol_PlotLines] = ImVec4(0.92f, 0.92f, 0.96f, 1.00f);
    c[ImGuiCol_PlotLinesHovered] = ImVec4(accent.x, accent.y, accent.z, 1.00f);
    c[ImGuiCol_PlotHistogram] = ImVec4(accent.x, accent.y, accent.z, 0.70f);
    c[ImGuiCol_PlotHistogramHovered] = ImVec4(accent.x, accent.y, accent.z, 1.00f);

    c[ImGuiCol_TableHeaderBg] = ImVec4(1.00f, 1.00f, 1.00f, 0.04f);
    c[ImGuiCol_TableBorderStrong] = line;
    c[ImGuiCol_TableBorderLight] = ImVec4(1.00f, 1.00f, 1.00f, 0.06f);
    c[ImGuiCol_TableRowBg] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    c[ImGuiCol_TableRowBgAlt] = ImVec4(1.00f, 1.00f, 1.00f, 0.03f);

    c[ImGuiCol_TextSelectedBg] = ImVec4(accent.x, accent.y, accent.z, 0.28f);
    c[ImGuiCol_DragDropTarget] = ImVec4(accent.x, accent.y, accent.z, 0.85f);
    c[ImGuiCol_NavHighlight] = ImVec4(accent.x, accent.y, accent.z, 0.75f);
    c[ImGuiCol_NavWindowingHighlight] = ImVec4(1.00f, 1.00f, 1.00f, 0.70f);
    c[ImGuiCol_NavWindowingDimBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.40f);
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.45f);
}

static bool RailEntry(const char* label, bool selected, ImVec2* outMin)
{
    const float h = UiScale(40.0f);
    const float w = std::max(1.0f, ImGui::GetContentRegionAvail().x);
    ImGui::PushID(label);
    const bool pressed = ImGui::InvisibleButton("##rail", ImVec2(w, h));
    const bool hovered = ImGui::IsItemHovered();
    ImGui::PopID();

    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    if (outMin)
        *outMin = min;
    const bool lightRail = !g_darkTheme;
    const ImU32 text = selected
        ? (lightRail ? LarphopAccent::Deep() : APPLE_ACCENT)
        : (lightRail
            ? (hovered ? IM_COL32(29, 29, 31, 255) : IM_COL32(110, 110, 115, 255))
            : (hovered ? IM_COL32(255, 255, 255, 255) : IM_COL32(235, 235, 245, 153)));

    if (selected || hovered)
        draw->AddRectFilled(min, max, LarphopAccent::U32(selected ? 42 : 18), UiScale(7.0f));

    ImFont* font = (selected && g_FontContentBold) ? g_FontContentBold : ImGui::GetFont();
    const float fontSize = ImGui::GetFontSize();
    const ImVec2 textSize = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, label);
    draw->AddText(font, fontSize, ImVec2(min.x + UiScale(16.0f), min.y + (h - textSize.y) * 0.5f), text, label);
    return pressed;
}

static void AppendUtf8(std::string& out, const std::string& text, std::size_t& index)
{
    if (index >= text.size())
        return;
    const unsigned char lead = static_cast<unsigned char>(text[index]);
    int count = 1;
    if ((lead & 0xE0) == 0xC0) count = 2;
    else if ((lead & 0xF0) == 0xE0) count = 3;
    else if ((lead & 0xF8) == 0xF0) count = 4;
    if (index + static_cast<std::size_t>(count) > text.size())
        count = 1;
    out.append(text, index, static_cast<std::size_t>(count));
    index += static_cast<std::size_t>(count);
}

static std::string InitialsOf(const std::string& name)
{
    std::string out;
    std::size_t index = 0;
    while (index < name.size() && name[index] == ' ')
        ++index;
    AppendUtf8(out, name, index);
    while (index < name.size() && name[index] != ' ')
        ++index;
    while (index < name.size() && name[index] == ' ')
        ++index;
    if (index < name.size())
        AppendUtf8(out, name, index);
    return out.empty() ? std::string("?") : out;
}

static void RenderSpeedHud()
{
    const float speed = Bhop::currentSpeed.load(std::memory_order_relaxed);

    char text[96]{};
    snprintf(text, sizeof(text), "%.0f", speed);

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImVec2 workPos = viewport->WorkPos;
    const ImVec2 workSize = viewport->WorkSize;

    ImDrawList* draw = ImGui::GetForegroundDrawList();
    ImFont* font = ImGui::GetFont();

    const float fontSize = std::max(11.0f, UiScale(14.0f));
    const ImVec2 textSize = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, text);

    const float padX = UiScale(9.0f);
    const float padY = UiScale(5.0f);
    const float boxW = textSize.x + padX * 2.0f;
    const float boxH = textSize.y + padY * 2.0f;
    const float margin = UiScale(12.0f);

    const ImVec2 min(workPos.x + workSize.x - boxW - margin, workPos.y + margin);
    const ImVec2 max(min.x + boxW, min.y + boxH);

    draw->AddRectFilled(min, max, IM_COL32(18, 18, 24, 210), UiScale(8.0f));

    const ImVec2 textPos(min.x + padX, min.y + padY);
    draw->AddText(font, fontSize, textPos, IM_COL32(255, 255, 255, 255), text);
}

Menu::Menu()
    : showMenu(false)
    , activeTab(TAB_KNIVES)
    , gameWindow(nullptr)
    , centerCursorPending(false)
{
}

void Menu::SetUsername(const std::string& name) {
    g_usernameOverride = name;
}

std::string Menu::GetDisplayUsername() const {
    if (!g_usernameOverride.empty())
        return g_usernameOverride;

    wchar_t wbuf[256]{};
    DWORD len = 256;
    if (GetUserNameW(wbuf, &len) && len > 1) {
        int sizeNeeded = WideCharToMultiByte(CP_UTF8, 0, wbuf, -1, nullptr, 0, nullptr, nullptr);
        if (sizeNeeded > 1) {
            std::string utf8(static_cast<size_t>(sizeNeeded - 1), '\0');
            WideCharToMultiByte(CP_UTF8, 0, wbuf, -1, utf8.data(), sizeNeeded, nullptr, nullptr);
            return utf8;
        }
    }

    return "User";
}

void Menu::toggleMenu() {
    showMenu = !showMenu;
    if (showMenu) {
        centerCursorPending = true;
    }
    else {
        ModelPreview::Close();
    }
}

void Menu::init(HWND& window, ID3D11Device* pDevice, ID3D11DeviceContext* pContext, ID3D11RenderTargetView*) {
    gameWindow = window;
    g_cover.device = pDevice;

    RECT rc{};
    if (GetClientRect(window, &rc))
    {
        const float w = static_cast<float>(rc.right - rc.left);
        const float h = static_cast<float>(rc.bottom - rc.top);
        if (w > 0.0f && h > 0.0f)
        {
            const float scaleW = w / 1920.0f;
            const float scaleH = h / 1080.0f;
            g_UiScale = std::clamp(std::min(scaleW, scaleH), 0.62f, 1.65f);
        }
    }

    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags = ImGuiConfigFlags_NoMouseCursorChange;
    ImGui_ImplWin32_Init(window);
    ImGui_ImplDX11_Init(pDevice, pContext);

    LoadFonts(true, UiScale(26.0f), UiScale(26.0f), UiScale(18.0f), UiScale(18.0f));

    ApplyAppleStyle(true);
    ImGui::GetStyle().ScaleAllSizes(g_UiScale);
}

void Menu::shutdown() {
    ReleaseMediaCover();
    g_cover.device = nullptr;
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    gameWindow = nullptr;
    showMenu = false;
}

void Menu::CenterCursor() {
    if (!gameWindow) return;
    RECT clientRect{};
    if (!GetClientRect(gameWindow, &clientRect)) return;
    POINT center{ (clientRect.right - clientRect.left) / 2, (clientRect.bottom - clientRect.top) / 2 };
    if (!ClientToScreen(gameWindow, &center)) return;
    SetCursorPos(center.x, center.y);
}

void Menu::render() {
    LarphopAccent::Load();
    ApplyAppleStyle(g_darkTheme, true);

    static bool sideSynced = false;
    if (!showMenu)
        sideSynced = false;
    else if (!sideSynced)
        sideSynced = SyncLoadoutSide();

    const ImVec2 curDisplay = ImGui::GetIO().DisplaySize;
    static ImVec2 s_prevDisplay(0.0f, 0.0f);
    static bool s_pendingRecenter = false;

    if (s_prevDisplay.x > 0.0f && s_prevDisplay.y > 0.0f &&
        (std::fabs(s_prevDisplay.x - curDisplay.x) > 1.0f || std::fabs(s_prevDisplay.y - curDisplay.y) > 1.0f))
    {
        s_pendingRecenter = true;
    }
    s_prevDisplay = curDisplay;

    static float openAnim = 0.0f;
    const float dt = std::max(0.0f, ImGui::GetIO().DeltaTime);
    const float stepDt = dt > 0.0f ? dt : (1.0f / 60.0f);
    if (!showMenu)
        openAnim = 0.0f;
    else
        openAnim += (1.0f - openAnim) * std::clamp(stepDt * 14.0f, 0.0f, 1.0f);

    if (openAnim < 0.02f) {
        if (Bhop::showSpeedHud.load(std::memory_order_relaxed)) {
            RenderSpeedHud();
        }
        RenderMediaWindow();
        return;
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float menuW = std::min(UiScale(1040.0f), vp->WorkSize.x * 0.94f);
    const float menuH = std::min(UiScale(660.0f), vp->WorkSize.y * 0.90f);
    const ImVec2 centerPos(
        vp->WorkPos.x + (vp->WorkSize.x - menuW) * 0.5f,
        vp->WorkPos.y + (vp->WorkSize.y - menuH) * 0.5f);

    const ImVec2 kMin(
        std::min(UiScale(820.0f), menuW),
        std::min(UiScale(520.0f), menuH));

    ImGui::SetNextWindowSizeConstraints(kMin, ImVec2(vp->WorkSize.x, vp->WorkSize.y));

    if (s_pendingRecenter || centerCursorPending) {
        ImGui::SetNextWindowPos(centerPos, ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(menuW, menuH), ImGuiCond_Always);
        s_pendingRecenter = false;
    }
    else {
        ImGui::SetNextWindowPos(centerPos, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(menuW, menuH), ImGuiCond_FirstUseEver);
    }

    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, std::clamp(openAnim, 0.0f, 1.0f));
    ImGui::Begin("larphop", &showMenu,
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const bool menuFont = g_FontContentRegular != nullptr;
    if (menuFont)
        ImGui::PushFont(g_FontContentRegular);

    if (centerCursorPending) {
        CenterCursor();
        centerCursorPending = false;
    }

    const ImVec2 windowPos = ImGui::GetWindowPos();
    const ImVec2 windowSize = ImGui::GetWindowSize();
    ImDrawList* windowDraw = ImGui::GetWindowDrawList();
    const ImVec4 ink = ImGui::GetStyleColorVec4(ImGuiCol_Text);
    const bool light = (ink.x + ink.y + ink.z) < 1.5f;
    const ImU32 edge = light ? LarphopAccent::Deep() : APPLE_ACCENT;

    const float close = UiScale(22.0f);
    const float closeInset = UiScale(22.0f);
    const ImVec2 closeMin(windowPos.x + windowSize.x - close - closeInset, windowPos.y + closeInset);
    ImGui::SetCursorScreenPos(windowPos);
    ImGui::InvisibleButton("##drag_menu", ImVec2(std::max(1.0f, windowSize.x - close - closeInset - UiScale(12.0f)), closeInset + close));
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
    {
        const ImVec2 pos = ImGui::GetWindowPos();
        const ImVec2 delta = ImGui::GetIO().MouseDelta;
        ImGui::SetWindowPos(ImVec2(pos.x + delta.x, pos.y + delta.y));
    }

    ImVec2 contentOrigin(UiScale(8.0f), closeInset);
    ImGui::SetCursorPos(contentOrigin);
    RenderMenu();

    ImGui::SetCursorScreenPos(closeMin);
    ImGui::InvisibleButton("##close_menu", ImVec2(close, close));
    const bool closeHovered = ImGui::IsItemHovered();
    if (ImGui::IsItemClicked())
        showMenu = false;
    const ImVec2 closeMax(closeMin.x + close, closeMin.y + close);
    const ImU32 closeInk = closeHovered ? edge : ImGui::GetColorU32(ImGuiCol_TextDisabled);
    windowDraw->AddLine(
        ImVec2(closeMin.x + UiScale(6.0f), closeMin.y + UiScale(6.0f)),
        ImVec2(closeMax.x - UiScale(6.0f), closeMax.y - UiScale(6.0f)),
        closeInk, 1.6f);
    windowDraw->AddLine(
        ImVec2(closeMax.x - UiScale(6.0f), closeMin.y + UiScale(6.0f)),
        ImVec2(closeMin.x + UiScale(6.0f), closeMax.y - UiScale(6.0f)),
        closeInk, 1.6f);

    if (menuFont)
        ImGui::PopFont();
    ImGui::End();
    ImGui::PopStyleVar();

    if (!showMenu) ModelPreview::Close();

    RenderMediaWindow();
}

void RenderProfile(const std::string& who)
{
    MenuUI::BeginCompactContent();

    const LarphopProfile::Session session = LarphopProfile::Read();
    const long long now = LarphopProfile::Now();
    const std::string date = LarphopProfile::Date(session.until);
    char remain[160];
    if (session.until <= 0)
        snprintf(remain, sizeof(remain), "%s", Tr("Срок не задан", "No term set"));
    else if (LarphopProfile::Expired(session, now))
        snprintf(remain, sizeof(remain), "%s", Tr("Подписка закончилась", "The subscription has ended"));
    else
    {
        const int days = static_cast<int>((session.until - now + 86399) / 86400);
        snprintf(remain, sizeof(remain), Tr("Осталось %d дн.   ·   до %s", "%d days left   ·   until %s"), days, date.c_str());
    }

    const ImVec4 ink = ImGui::GetStyleColorVec4(ImGuiCol_Text);
    const bool light = (ink.x + ink.y + ink.z) < 1.5f;
    const float avatar = UiScale(56.0f);
    const ImVec2 avatarPos = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(avatar, avatar));
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 center(avatarPos.x + avatar * 0.5f, avatarPos.y + avatar * 0.5f);
    draw->AddCircleFilled(center, avatar * 0.5f, light ? LarphopAccent::Deep() : APPLE_ACCENT, 40);
    const std::string initials = InitialsOf(who);
    ImFont* font = g_FontContentBold ? g_FontContentBold : ImGui::GetFont();
    const float initialSize = UiScale(20.0f);
    const ImVec2 initialBox = font->CalcTextSizeA(initialSize, FLT_MAX, 0.0f, initials.c_str());
    draw->AddText(font, initialSize, ImVec2(center.x - initialBox.x * 0.5f, center.y - initialBox.y * 0.5f), IM_COL32(255, 255, 255, 255), initials.c_str());

    ImGui::SameLine(0.0f, UiScale(16.0f));
    const float nameBlock = ImGui::GetTextLineHeight() * 2.0f + UiScale(2.0f);
    const float nameLift = std::max(0.0f, (avatar - nameBlock) * 0.5f);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + nameLift);
    ImGui::BeginGroup();
    if (g_FontContentBold)
        ImGui::PushFont(g_FontContentBold);
    ImGui::TextUnformatted(who.c_str());
    if (g_FontContentBold)
        ImGui::PopFont();
    ImGui::TextDisabled("%s", remain);
    ImGui::EndGroup();
    ImGui::Dummy(ImVec2(0.0f, UiScale(8.0f)));

    const Online::LiveState live = Online::State();
    if (MenuUI::BeginCard("##ProfileOnline", Tr("Онлайн", "Online")))
    {
        char count[128];
        const char* caption = Tr("Игра не передаёт состав.", "The game is not reporting a roster.");
        if (live.code == 3)
            caption = Tr("В этой игре", "In this game");
        else if (live.code == 2)
            caption = Tr("Ждём матч", "Waiting for a match");
        else if (live.code == 1)
            caption = Tr("Сеть недоступна", "The network is unavailable");
        else if (live.code == 0)
            caption = Tr("Общий комплект выключен", "The shared look is off");
        snprintf(count, sizeof(count), "%d", live.code == 3 ? live.here : 0);
        if (g_FontContentBold)
            ImGui::PushFont(g_FontContentBold);
        ImGui::TextUnformatted(count);
        if (g_FontContentBold)
            ImGui::PopFont();
        ImGui::SameLine();
        ImGui::TextDisabled("%s", caption);
        if (live.code == 3)
            ImGui::TextDisabled("%d %s", live.share, Tr("с общим комплектом", "sharing a look"));
    }
    MenuUI::EndCard();

    static std::vector<LarphopProfile::HallLine> hall;
    static unsigned long long hallAt = 0;
    static bool stick = false;
    static char draft[240] = {};
    const unsigned long long tick = GetTickCount64();
    if (hallAt == 0 || tick - hallAt > 1200)
    {
        const std::size_t before = hall.size();
        hall = LarphopProfile::LoadHall();
        if (hall.size() != before)
            stick = true;
        hallAt = tick;
    }

    if (MenuUI::BeginCard("##ProfileChat", Tr("Чат", "Chat")))
    {
        ImGui::TextDisabled("%s", Tr(
            "Тот же зал, что в окне запуска. Пока он только на этом компьютере.",
            "The same room as the launch window. It stays on this computer for now."));
        ImGui::BeginChild("##profileHall", ImVec2(0.0f, UiScale(220.0f)), ImGuiChildFlags_None);
        if (hall.empty())
            ImGui::TextDisabled("%s", Tr("Пока пусто.", "Nothing here yet."));
        const ImVec4 nameColor = LarphopAccent::Vec();
        for (const LarphopProfile::HallLine& message : hall)
        {
            ImGui::TextDisabled("%s", message.stamp.c_str());
            ImGui::SameLine();
            ImGui::TextColored(nameColor, "%s", message.name.c_str());
            ImGui::TextWrapped("%s", message.text.c_str());
            ImGui::Dummy(ImVec2(0.0f, UiScale(4.0f)));
        }
        if (stick)
        {
            ImGui::SetScrollHereY(1.0f);
            stick = false;
        }
        ImGui::EndChild();

        const float sendW = UiScale(108.0f);
        ImGui::SetNextItemWidth(std::max(UiScale(40.0f), ImGui::GetContentRegionAvail().x - sendW - UiScale(8.0f)));
        const bool enter = ImGui::InputText("##profileChat", draft, sizeof(draft), ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        if ((ImGui::Button(Tr("Отправить", "Send"), ImVec2(sendW, 0.0f)) || enter) && draft[0] != 0)
        {
            if (LarphopProfile::AppendHall(who, draft))
            {
                draft[0] = 0;
                hall = LarphopProfile::LoadHall();
                hallAt = GetTickCount64();
                stick = true;
            }
        }
    }
    MenuUI::EndCard();

    MenuUI::EndCompactContent();
}

void Menu::RenderMenu()
{
    static bool showProfile = false;
    const char* tabs[] = {
        Tr("Ножи", "Knives"),
        Tr("Оружие", "Weapons"),
        Tr("Перчатки", "Gloves"),
        Tr("Агент", "Agent"),
        Tr("Музыка", "Music"),
        Tr("Баннихоп", "Bunnyhop"),
        Tr("Настройки", "Settings")
    };
    constexpr int tabCount = 7;
    const float railW = UiScale(210.0f);
    const float bodyH = std::max(1.0f, ImGui::GetContentRegionAvail().y);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(UiScale(16.0f), UiScale(18.0f)));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(UiScale(6.0f), UiScale(2.0f)));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    ImGui::BeginChild("##rail", ImVec2(railW, bodyH), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    if (g_FontContentBold)
        ImGui::PushFont(g_FontContentBold);
    const float mark = UiScale(38.0f);
    const ImVec2 markPos = ImGui::GetCursorScreenPos();
    const float wordGap = UiScale(10.0f);
    const float wordW = std::max(24.0f, ImGui::GetContentRegionAvail().x - mark - wordGap);
    DrawLarphopMark(ImGui::GetWindowDrawList(), markPos, mark, APPLE_ACCENT);
    ImFont* wordFont = g_FontContentBold ? g_FontContentBold : ImGui::GetFont();
    const float wordSize = UiScale(20.0f);
    const float wordH = wordFont->CalcTextSizeA(wordSize, FLT_MAX, 0.0f, "l").y;
    const ImU32 wordInk = ImGui::GetColorU32(LarphopAccent::MacInk(g_darkTheme));
    DrawLarphopWord(
        ImGui::GetWindowDrawList(),
        wordFont,
        wordSize,
        ImVec2(markPos.x + mark + wordGap, markPos.y + (mark - wordH) * 0.5f),
        wordW,
        wordInk);
    ImGui::Dummy(ImVec2(std::max(1.0f, ImGui::GetContentRegionAvail().x), mark));
    if (g_FontContentBold)
        ImGui::PopFont();
    ImGui::Dummy(ImVec2(0.0f, UiScale(10.0f)));

    const ImVec2 rule = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddLine(
        rule,
        ImVec2(rule.x + ImGui::GetContentRegionAvail().x, rule.y),
        ImGui::GetColorU32(ImGuiCol_Border),
        1.0f);
    ImGui::Dummy(ImVec2(0.0f, UiScale(10.0f)));

    for (int i = 0; i < tabCount; ++i)
    {
        if (RailEntry(tabs[i], activeTab == i && !showProfile, nullptr))
        {
            activeTab = i;
            showProfile = false;
        }
    }

    ImGui::Dummy(ImVec2(0.0f, UiScale(8.0f)));
    LarphopAccent::DrawSwatches(g_darkTheme);

    const ImVec4 railInk = ImGui::GetStyleColorVec4(ImGuiCol_Text);
    const bool railLight = (railInk.x + railInk.y + railInk.z) < 1.5f;

    const ImVec2 flagSize(UiScale(34.0f), UiScale(22.0f));
    const float avatar = UiScale(26.0f);
    const float rowGap = UiScale(8.0f);
    const float line = ImGui::GetTextLineHeight();
    const float textBlock = line * 2.0f + UiScale(1.0f);
    const float identity = std::max(avatar, textBlock);
    const float bottomPad = UiScale(8.0f);
    const float footer = flagSize.y + rowGap + identity + bottomPad;
    const float footerY = ImGui::GetWindowHeight() - footer - ImGui::GetStyle().WindowPadding.y;
    if (ImGui::GetCursorPosY() + UiScale(8.0f) < footerY)
        ImGui::Dummy(ImVec2(1.0f, footerY - ImGui::GetCursorPosY()));

    ImDrawList* railDraw = ImGui::GetWindowDrawList();
    const ImVec2 block = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(block);
    ImGui::InvisibleButton("##lang", flagSize);
    DrawLegacyFlag(railDraw, block, ImVec2(block.x + flagSize.x, block.y + flagSize.y), g_Language == Language::RU, ImGui::IsItemHovered());
    if (ImGui::IsItemClicked())
        ToggleLanguage();

    const float themeH = flagSize.y;
    const float themeW = themeH * 1.72f;
    const ImVec2 themePos(block.x + flagSize.x + UiScale(8.0f), block.y);
    ImGui::SetCursorScreenPos(themePos);
    ImGui::InvisibleButton("##theme", ImVec2(themeW, themeH));
    const bool themeHover = ImGui::IsItemHovered();
    static float themeShown = -1.0f;
    if (themeShown < 0.0f)
        themeShown = g_darkTheme ? 1.0f : 0.0f;
    const float themeTarget = g_darkTheme ? 1.0f : 0.0f;
    const float themeStep = std::max(0.0f, ImGui::GetIO().DeltaTime);
    themeShown += (themeTarget - themeShown) * std::clamp((themeStep > 0.0f ? themeStep : (1.0f / 60.0f)) * 14.0f, 0.0f, 1.0f);
    const ImU32 themeTrack = railLight ? IM_COL32(188, 188, 196, 255) : IM_COL32(58, 58, 60, 255);
    const float themeRadius = themeH * 0.5f;
    railDraw->AddRectFilled(themePos, ImVec2(themePos.x + themeW, themePos.y + themeH), themeTrack, themeRadius);
    if (themeHover)
        railDraw->AddRect(themePos, ImVec2(themePos.x + themeW, themePos.y + themeH), IM_COL32(255, 255, 255, railLight ? 70 : 40), themeRadius, 0, 1.0f);
    const float knob = themeH - UiScale(4.0f);
    const float travel = themeW - knob - UiScale(4.0f);
    const float knobX = themePos.x + UiScale(2.0f) + travel * themeShown;
    const float knobY = themePos.y + (themeH - knob) * 0.5f;
    railDraw->AddCircleFilled(ImVec2(knobX + knob * 0.5f, knobY + knob * 0.5f), knob * 0.5f, IM_COL32(255, 255, 255, 255), 24);
    if (railLight)
        railDraw->AddCircle(ImVec2(knobX + knob * 0.5f, knobY + knob * 0.5f), knob * 0.5f, IM_COL32(0, 0, 0, 70), 24, 1.0f);
    const char* themeLabel = g_darkTheme ? Tr("Тёмная", "Dark") : Tr("Светлая", "Light");
    const ImU32 themeInk = ImGui::GetColorU32(LarphopAccent::MacSecondaryInk(g_darkTheme));
    const ImVec2 themeLabelPos(themePos.x + themeW + UiScale(8.0f), themePos.y + (themeH - line) * 0.5f);
    railDraw->AddText(themeLabelPos, themeInk, themeLabel);
    if (ImGui::IsItemClicked())
    {
        g_darkTheme = !g_darkTheme;
        ApplyAppleStyle(g_darkTheme, true);
    }

    static LarphopProfile::Session session;
    static unsigned long long sessionReadAt = 0;
    const unsigned long long sessionNow = GetTickCount64();
    if (sessionReadAt == 0 || sessionNow - sessionReadAt > 2000)
    {
        session = LarphopProfile::Read();
        sessionReadAt = sessionNow;
        if (!session.name.empty())
            g_usernameOverride = session.name;
    }

    const std::string who = GetDisplayUsername();
    bool openProfile = false;
    const ImVec2 avatarPos(block.x, block.y + flagSize.y + rowGap);
    ImGui::SetCursorScreenPos(avatarPos);
    ImGui::InvisibleButton("##avatar", ImVec2(avatar, identity));
    if (ImGui::IsItemClicked())
        openProfile = true;
    if (ImGui::IsItemHovered())
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    const ImVec2 avatarCenter(avatarPos.x + avatar * 0.5f, avatarPos.y + identity * 0.5f);
    railDraw->AddCircleFilled(avatarCenter, avatar * 0.5f, railLight ? LarphopAccent::Deep() : APPLE_ACCENT, 24);
    const std::string initials = InitialsOf(who);
    ImFont* avatarFont = g_FontContentBold ? g_FontContentBold : ImGui::GetFont();
    const float avatarSize = UiScale(12.0f);
    const ImVec2 initialsSize = avatarFont->CalcTextSizeA(avatarSize, FLT_MAX, 0.0f, initials.c_str());
    railDraw->AddText(
        avatarFont,
        avatarSize,
        ImVec2(avatarCenter.x - initialsSize.x * 0.5f, avatarCenter.y - initialsSize.y * 0.5f),
        IM_COL32(255, 255, 255, 255),
        initials.c_str());

    char term[96];
    if (session.until <= 0)
        snprintf(term, sizeof(term), "%s", Tr("срок не задан", "no term"));
    else if (LarphopProfile::Expired(session, LarphopProfile::Now()))
        snprintf(term, sizeof(term), "%s", Tr("срок вышел", "ended"));
    else
        snprintf(term, sizeof(term), "%s", LarphopProfile::Date(session.until).c_str());

    const float textX = avatarPos.x + avatar + UiScale(8.0f);
    const float textY = avatarPos.y + (identity - textBlock) * 0.5f;
    const float textMax = ImGui::GetWindowPos().x + ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x;
    const ImU32 nameInk = ImGui::GetColorU32(LarphopAccent::MacInk(g_darkTheme));
    const ImU32 dateInk = ImGui::GetColorU32(LarphopAccent::MacSecondaryInk(g_darkTheme));
    railDraw->PushClipRect(ImVec2(textX, textY), ImVec2(textMax, textY + textBlock), true);
    railDraw->AddText(ImVec2(textX, textY), nameInk, who.c_str());
    railDraw->AddText(ImVec2(textX, textY + line + UiScale(1.0f)), dateInk, term);
    railDraw->PopClipRect();
    ImGui::SetCursorScreenPos(ImVec2(textX, textY));
    ImGui::InvisibleButton("##profile", ImVec2(std::max(UiScale(8.0f), textMax - textX), textBlock));
    if (ImGui::IsItemClicked())
        openProfile = true;
    if (ImGui::IsItemHovered())
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (openProfile)
        showProfile = !showProfile;

    ImGui::SetCursorScreenPos(ImVec2(block.x, avatarPos.y + identity));
    ImGui::Dummy(ImVec2(1.0f, 1.0f));

    ImGui::EndChild();
    {
        const ImVec2 railMin = ImGui::GetItemRectMin();
        const ImVec2 railMax = ImGui::GetItemRectMax();
        LarphopAccent::DrawColumnFrame(ImGui::GetWindowDrawList(), railMin, railMax, UiScale(16.0f));
    }
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);

    ImGui::SameLine(0.0f, UiScale(18.0f));
    const float stageDrop = UiScale(30.0f);
    ImGui::SetCursorPos(ImVec2(railW + UiScale(26.0f), ImGui::GetCursorPosY() + stageDrop));
    static int shownTab = -1;
    static float tabFade = 1.0f;
    if (shownTab != activeTab)
    {
        shownTab = activeTab;
        tabFade = 0.2f;
    }
    const float tabDt = std::max(0.0f, ImGui::GetIO().DeltaTime);
    tabFade += (1.0f - tabFade) * std::clamp(tabDt * 8.0f, 0.0f, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * tabFade);
    ImGui::BeginChild("##stage", ImVec2(0.0f, std::max(1.0f, bodyH - stageDrop)), ImGuiChildFlags_None, ImGuiWindowFlags_None);

    if (showProfile)
        RenderProfile(who);
    else switch (activeTab) {
    case TAB_KNIVES:
        RenderKnivesTab();
        break;
    case TAB_WEAPONS:
        RenderWeaponsTab();
        break;
    case TAB_GLOVES:
        RenderGlovesTab();
        break;
    case TAB_AGENTS:
        RenderAgentsTab();
        break;
    case TAB_MUSIC:
        RenderMusicTab();
        break;
    case TAB_BHOP:
        RenderBhopTab();
        break;
    case TAB_CONFIG:
        RenderConfigTab();
        break;
    default:
        RenderKnivesTab();
        break;
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
}

static bool MediaKeyDown(int vk)
{
    return vk > 0 && vk < 256 && (GetAsyncKeyState(vk) & 0x8000) != 0;
}

static bool MediaKeyIgnored(int vk)
{
    switch (vk)
    {
    case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT:
    case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL:
    case VK_MENU: case VK_LMENU: case VK_RMENU:
    case VK_LWIN: case VK_RWIN:
    case VK_LBUTTON: case VK_RBUTTON:
        return true;
    default:
        return false;
    }
}

struct MediaBindState
{
    int prev = 0;
    int toggle = 0;
    int next = 0;
    int capture = 0;
    int armed = 0;
    bool listen = false;
    bool loaded = false;
    bool was[256]{};
};

static MediaBindState g_mediaBind;

static int* MediaBindSlot(int slot)
{
    if (slot == 1) return &g_mediaBind.prev;
    if (slot == 2) return &g_mediaBind.toggle;
    if (slot == 3) return &g_mediaBind.next;
    return nullptr;
}

static const char* MediaKeyName(int vk)
{
    switch (vk)
    {
    case VK_BACK: return "Bksp";
    case VK_TAB: return "Tab";
    case VK_RETURN: return "Enter";
    case VK_SPACE: return "Space";
    case VK_PRIOR: return "PgUp";
    case VK_NEXT: return "PgDn";
    case VK_END: return "End";
    case VK_HOME: return "Home";
    case VK_LEFT: return "Left";
    case VK_UP: return "Up";
    case VK_RIGHT: return "Right";
    case VK_DOWN: return "Down";
    case VK_INSERT: return "Ins";
    case VK_DELETE: return "Del";
    case VK_MBUTTON: return "M3";
    case VK_XBUTTON1: return "M4";
    case VK_XBUTTON2: return "M5";
    default: break;
    }
    static char buf[8];
    if (vk >= VK_F1 && vk <= VK_F24)
    {
        snprintf(buf, sizeof(buf), "F%d", vk - VK_F1 + 1);
        return buf;
    }
    if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z'))
    {
        buf[0] = static_cast<char>(vk);
        buf[1] = '\0';
        return buf;
    }
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9)
    {
        snprintf(buf, sizeof(buf), "Num%d", vk - VK_NUMPAD0);
        return buf;
    }
    snprintf(buf, sizeof(buf), "%02X", vk);
    return buf;
}

static int ParseBindValue(const std::string& line, const char* key)
{
    const std::string prefix = key;
    if (line.rfind(prefix, 0) != 0)
        return -1;
    int value = 0;
    for (char ch : line.substr(prefix.size()))
    {
        if (ch < '0' || ch > '9')
            break;
        value = value * 10 + (ch - '0');
    }
    if (value <= 0 || value >= 256 || MediaKeyIgnored(value))
        return 0;
    return value;
}

static void MediaBindsSave()
{
    CreateDirectoryA(LarphopProfile::Dir().c_str(), nullptr);
    std::ofstream out(LarphopProfile::Dir() + "\\media_binds.txt", std::ios::trunc);
    if (!out)
        return;
    out << "prev=" << g_mediaBind.prev << "\n";
    out << "toggle=" << g_mediaBind.toggle << "\n";
    out << "next=" << g_mediaBind.next << "\n";
}

static void MediaBindsLoad()
{
    if (g_mediaBind.loaded)
        return;
    g_mediaBind.loaded = true;
    std::ifstream in(LarphopProfile::Dir() + "\\media_binds.txt");
    std::string line;
    while (std::getline(in, line))
    {
        const int prev = ParseBindValue(line, "prev=");
        const int toggle = ParseBindValue(line, "toggle=");
        const int next = ParseBindValue(line, "next=");
        if (prev >= 0) g_mediaBind.prev = prev;
        if (toggle >= 0) g_mediaBind.toggle = toggle;
        if (next >= 0) g_mediaBind.next = next;
    }
    for (int vk = 1; vk < 256; ++vk)
        g_mediaBind.was[vk] = MediaKeyDown(vk);
}

static void MediaBindsSet(int slot, int vk)
{
    int* dst = MediaBindSlot(slot);
    if (!dst)
        return;
    *dst = vk;
    MediaBindsSave();
}

static void MediaBindsTick()
{
    MediaBindsLoad();
    if (g_mediaBind.capture != 0)
    {
        if (!g_mediaBind.listen)
        {
            if (!MediaKeyDown(VK_CONTROL) && !MediaKeyDown(VK_LCONTROL) && !MediaKeyDown(VK_RCONTROL) && !MediaKeyDown(VK_LBUTTON))
                g_mediaBind.listen = true;
        }
        else if (MediaKeyDown(VK_ESCAPE))
        {
            g_mediaBind.capture = 0;
            g_mediaBind.listen = false;
        }
        else if (MediaKeyDown(VK_BACK) || MediaKeyDown(VK_DELETE))
        {
            MediaBindsSet(g_mediaBind.capture, 0);
            g_mediaBind.capture = 0;
            g_mediaBind.listen = false;
        }
        else
        {
            for (int vk = 1; vk < 256; ++vk)
            {
                if (MediaKeyIgnored(vk) || vk == VK_ESCAPE)
                    continue;
                if (!MediaKeyDown(vk))
                    continue;
                MediaBindsSet(g_mediaBind.capture, vk);
                g_mediaBind.was[vk] = true;
                g_mediaBind.capture = 0;
                g_mediaBind.listen = false;
                break;
            }
        }
        return;
    }

    if (ImGui::GetIO().WantTextInput)
        return;

    auto edge = [](int vk, ui::media::Command cmd)
    {
        if (vk <= 0 || vk >= 256)
            return;
        const bool down = MediaKeyDown(vk);
        if (down && !g_mediaBind.was[vk])
            ui::media::command(cmd);
        g_mediaBind.was[vk] = down;
    };
    edge(g_mediaBind.prev, ui::media::Command::Previous);
    edge(g_mediaBind.toggle, ui::media::Command::TogglePlay);
    edge(g_mediaBind.next, ui::media::Command::Next);
}

void RenderMediaWindow() {
    if (!MediaWindow::enabled.load(std::memory_order_relaxed)) {
        MediaWindow::capture.store(false, std::memory_order_relaxed);
        MediaWindow::set_rect(0.f, 0.f, 0.f, 0.f);
        return;
    }

    ui::media::request();
    const ui::media::Info info = ui::media::snapshot();
    const unsigned long long now = GetTickCount64();

    bool open = true;
    const float padX = 8.f;
    const float padY = 7.f;
    const float gap = 6.f;
    const float minArt = 40.f;
    const float minText = 110.f;
    const float minBtn = 20.f;
    const float minButtons = minBtn * 4.f + gap * 3.f;
    const float minW = padX * 2.f + minArt + gap + minText + gap + minButtons;
    const float minH = padY * 2.f + minArt;
    static bool playerPlaced = false;
    if (!playerPlaced)
    {
        ImGui::SetNextWindowSize(ImVec2(minW, minH), ImGuiCond_Always);
        playerPlaced = true;
    }
    ImGui::SetNextWindowSizeConstraints(ImVec2(minW, minH), ImVec2(720.f, 200.f));
    ImGui::SetNextWindowPos(ImVec2(UiScale(24.f), UiScale(24.f)), ImGuiCond_FirstUseEver);

    const bool pushedFont = g_FontContentRegular != nullptr;
    if (pushedFont)
        ImGui::PushFont(g_FontContentRegular);

    static float glass = -1.0f;
    if (glass < 0.0f)
    {
        glass = 0.42f;
        std::ifstream glassIn(LarphopProfile::Dir() + "\\player.txt");
        std::string tag;
        if (glassIn >> tag && tag == "v2")
        {
            float stored = 0.20f;
            if (glassIn >> stored)
                glass = std::clamp(stored, 0.20f, 1.0f);
        }
    }
    const ImVec4 glassBg(0.06f, 0.06f, 0.07f, glass);

    char titleId[96];
    snprintf(titleId, sizeof(titleId), "%s###acord_player", Tr("Медиаплеер", "Media player"));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(padX, padY));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 14.f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, glassBg);
    const bool mediaInteract = MediaWindow::alt_held();
    ImGuiWindowFlags playerFlags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    if (!mediaInteract)
        playerFlags |= ImGuiWindowFlags_NoInputs;
    ImGui::Begin(titleId, &open, playerFlags);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);

    const ImVec2 pos = ImGui::GetWindowPos();
    const ImVec2 size = ImGui::GetWindowSize();
    MediaWindow::set_rect(pos.x, pos.y, size.x, size.y);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    const float innerH = std::max(8.f, size.y - padY * 2.f);
    const float btn = std::clamp(innerH * 0.46f, 18.f, 28.f);
    const float buttonsW = btn * 4.f + gap * 3.f;
    if (info.session)
        g_cover.sync(info.picture_hash, info.picture.get());
    else
        g_cover.release_tex();
    float aspect = 1.f;
    if (g_cover.texW > 0 && g_cover.texH > 0)
        aspect = std::clamp(static_cast<float>(g_cover.texW) / static_cast<float>(g_cover.texH), 0.35f, 4.5f);
    const float maxArtW = std::max(28.f, size.x - padX * 2.f - gap * 2.f - buttonsW - 72.f);
    float artW = innerH * aspect;
    float artH = innerH;
    if (artW > maxArtW)
    {
        artW = maxArtW;
        artH = artW / aspect;
    }

    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const float dropGap = 3.f;
    const float dropH = 72.f;
    static bool volumeDrag = false;
    static bool glassDrag = false;
    static bool dropShown = false;
    const bool overDrop = dropShown
        && mouse.x >= pos.x && mouse.x < pos.x + size.x
        && mouse.y >= pos.y + size.y - 1.f
        && mouse.y < pos.y + size.y + dropGap + dropH;
    const bool hovered = mediaInteract && ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    const bool down = ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::IsMouseDown(ImGuiMouseButton_Right);
    static bool latched = false;
    if (!mediaInteract)
    {
        latched = false;
        volumeDrag = false;
        glassDrag = false;
    }
    else if (hovered || overDrop || volumeDrag || glassDrag)
        latched = true;
    else if (!down)
        latched = false;
    MediaWindow::capture.store(latched, std::memory_order_relaxed);

    auto fit = [](const std::string& in, float maxW) {
        if (in.empty() || ImGui::CalcTextSize(in.c_str()).x <= maxW)
            return in;
        std::string s = in;
        while (!s.empty())
        {
            s.pop_back();
            while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80)
                s.pop_back();
            const std::string trial = s + "...";
            if (ImGui::CalcTextSize(trial.c_str()).x <= maxW)
                return trial;
        }
        return std::string("...");
    };
    auto ink = [&](ImFont* font, float fontSize, ImVec2 at, ImU32 col, const char* text) {
        dl->AddText(font, fontSize, ImVec2(at.x + 1.f, at.y + 1.f), IM_COL32(0, 0, 0, 200), text);
        dl->AddText(font, fontSize, at, col, text);
    };

    const float artX = pos.x + padX;
    const float artY = pos.y + (size.y - artH) * 0.5f;
    const ImVec2 c0(artX, artY);
    const ImVec2 c1(artX + artW, artY + artH);
    const float artRound = std::clamp(artH * 0.22f, 4.f, 12.f);
    dl->AddRectFilled(c0, c1, IM_COL32(255, 255, 255, 24), artRound);
    if (info.session && g_cover.srv)
    {
        dl->AddImageRounded(
            static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(g_cover.srv)),
            c0, c1, ImVec2(0.f, 0.f), ImVec2(1.f, 1.f), IM_COL32_WHITE, artRound);
    }
    if (!info.session || !g_cover.srv)
    {
        const ImVec2 mid((c0.x + c1.x) * 0.5f, (c0.y + c1.y) * 0.5f);
        dl->AddCircleFilled(mid, std::min(artW, artH) * 0.16f, APPLE_ACCENT, 20);
    }

    const float textX = c1.x + gap;
    const float btnX = pos.x + size.x - padX - buttonsW;
    const float textW = std::max(24.f, btnX - gap - textX);
    const std::string rawTitle = !info.session
        ? Tr("Нет музыки", "No music")
        : (info.title.empty() ? Tr("без названия", "untitled") : info.title);
    const std::string rawArtist = info.session ? info.artist : std::string(Tr("нажми, чтобы выбрать", "click to choose"));
    ImFont* bold = g_FontContentBold ? g_FontContentBold : ImGui::GetFont();
    ImFont* body = ImGui::GetFont();
    const std::string shownTitle = fit(rawTitle, textW);
    const std::string shownArtist = fit(rawArtist, textW);
    const float titleSize = bold->LegacySize;
    const float artistSize = body->LegacySize * 0.86f;
    const float blockH = titleSize + 1.f + artistSize + 8.f + 3.f;
    const float titleY = pos.y + std::max(padY, (size.y - blockH) * 0.5f);
    ink(bold, titleSize, ImVec2(textX, titleY), IM_COL32(255, 255, 255, 255), shownTitle.c_str());
    ink(body, artistSize, ImVec2(textX, titleY + titleSize + 1.f), IM_COL32(255, 255, 255, 185), shownArtist.c_str());

    ImGui::SetCursorScreenPos(ImVec2(textX, titleY));
    ImGui::InvisibleButton("##music_hit", ImVec2(textW, titleSize + body->LegacySize));
    if (ImGui::IsItemClicked())
        ImGui::OpenPopup("##music_pick");

    const double position = info.session ? ui::media::position_now(info, now) : 0.0;
    float frac = 0.f;
    if (info.session && info.duration > 0.0)
        frac = std::clamp(static_cast<float>(position / info.duration), 0.f, 1.f);
    const float lineH = 3.f;
    const ImVec2 b0(textX, pos.y + size.y - padY - lineH - 2.f);
    ImGui::SetCursorScreenPos(ImVec2(b0.x, b0.y - 6.f));
    ImGui::InvisibleButton("##PlayerSeek", ImVec2(textW, lineH + 12.f));
    static bool dragging = false;
    static float dragFrac = 0.f;
    if (!mediaInteract)
        dragging = false;
    else if (info.session && info.can_seek && info.duration > 0.0)
    {
        if (ImGui::IsItemActivated())
            dragging = true;
        if (dragging)
        {
            dragFrac = std::clamp((ImGui::GetIO().MousePos.x - b0.x) / textW, 0.f, 1.f);
            frac = dragFrac;
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
            {
                ui::media::command(ui::media::Command::Seek, static_cast<double>(dragFrac) * info.duration);
                dragging = false;
            }
        }
    }
    else
        dragging = false;
    dl->AddRectFilled(b0, ImVec2(b0.x + textW, b0.y + lineH), IM_COL32(255, 255, 255, 40), lineH);
    if (frac > 0.f)
        dl->AddRectFilled(b0, ImVec2(b0.x + textW * frac, b0.y + lineH), APPLE_ACCENT, lineH);

    MediaBindsLoad();
    auto roundButton = [&](const char* id, int slot, bool enabled, auto&& glyph) {
        ImGui::PushID(id);
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const bool pressed = ImGui::InvisibleButton("##hit", ImVec2(btn, btn));
        const int* boundSlot = slot ? MediaBindSlot(slot) : nullptr;
        const int bound = boundSlot ? *boundSlot : 0;
        const bool ctrl = MediaKeyDown(VK_CONTROL) || MediaKeyDown(VK_LCONTROL) || MediaKeyDown(VK_RCONTROL);
        if (slot && ImGui::IsItemActivated())
            g_mediaBind.armed = ctrl ? slot : 0;
        if (slot && ImGui::IsItemClicked(ImGuiMouseButton_Right))
        {
            MediaBindsSet(slot, 0);
            if (g_mediaBind.capture == slot)
            {
                g_mediaBind.capture = 0;
                g_mediaBind.listen = false;
            }
        }
        if (ImGui::IsItemHovered() && slot && bound && g_mediaBind.capture != slot)
            ImGui::SetTooltip("%s", MediaKeyName(bound));
        ImDrawList* mark = ImGui::GetWindowDrawList();
        const ImVec2 center(origin.x + btn * 0.5f, origin.y + btn * 0.5f);
        mark->AddCircleFilled(center, btn * 0.5f, IM_COL32(20, 20, 22, enabled ? 210 : 120), 24);
        mark->AddCircle(center, btn * 0.5f, IM_COL32(255, 255, 255, enabled ? 90 : 36), 24, 1.f);
        glyph(mark, center);
        if (pressed)
        {
            if (slot && g_mediaBind.armed == slot)
            {
                g_mediaBind.capture = slot;
                g_mediaBind.listen = false;
                g_mediaBind.armed = 0;
            }
            else if (enabled)
                ui::media::command(slot == 2 ? ui::media::Command::TogglePlay : slot == 3 ? ui::media::Command::Next : ui::media::Command::Previous);
        }
        ImGui::PopID();
        return pressed;
    };

    const float btnY = pos.y + (size.y - btn) * 0.5f;
    const ImU32 glyph = IM_COL32(255, 255, 255, 245);
    ImGui::SetCursorScreenPos(ImVec2(btnX, btnY));
    roundButton("prev", 1, info.session && info.can_prev, [&](ImDrawList* mark, ImVec2 center) {
        const float s = btn * 0.20f;
        mark->AddRectFilled(ImVec2(center.x - s * 1.05f, center.y - s), ImVec2(center.x - s * 0.72f, center.y + s), glyph, 0.5f);
        mark->AddTriangleFilled(ImVec2(center.x + s, center.y - s), ImVec2(center.x + s, center.y + s), ImVec2(center.x - s * 0.45f, center.y), glyph);
    });
    ImGui::SameLine(0.f, gap);
    roundButton("play", 2, info.session && info.can_toggle, [&](ImDrawList* mark, ImVec2 center) {
        const float s = btn * 0.18f;
        if (info.playing)
        {
            mark->AddRectFilled(ImVec2(center.x - s, center.y - s), ImVec2(center.x - s * 0.28f, center.y + s), glyph, 1.f);
            mark->AddRectFilled(ImVec2(center.x + s * 0.28f, center.y - s), ImVec2(center.x + s, center.y + s), glyph, 1.f);
        }
        else
            mark->AddTriangleFilled(ImVec2(center.x - s * 0.7f, center.y - s), ImVec2(center.x - s * 0.7f, center.y + s), ImVec2(center.x + s, center.y), glyph);
    });
    ImGui::SameLine(0.f, gap);
    roundButton("next", 3, info.session && info.can_next, [&](ImDrawList* mark, ImVec2 center) {
        const float s = btn * 0.20f;
        mark->AddTriangleFilled(ImVec2(center.x - s, center.y - s), ImVec2(center.x - s, center.y + s), ImVec2(center.x + s * 0.45f, center.y), glyph);
        mark->AddRectFilled(ImVec2(center.x + s * 0.72f, center.y - s), ImVec2(center.x + s * 1.05f, center.y + s), glyph, 0.5f);
    });
    ImGui::SameLine(0.f, gap);
    {
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const bool pressed = ImGui::InvisibleButton("##repeat", ImVec2(btn, btn));
        if (pressed && info.session)
            ui::media::command(ui::media::Command::Repeat);
        const bool on = info.session && info.repeat != ui::media::Repeat::None;
        const ImVec2 center(origin.x + btn * 0.5f, origin.y + btn * 0.5f);
        dl->AddCircleFilled(center, btn * 0.5f, on ? APPLE_ACCENT_FILL : IM_COL32(20, 20, 22, 210), 24);
        dl->AddCircle(center, btn * 0.5f, on ? APPLE_ACCENT : IM_COL32(255, 255, 255, 90), 24, 1.f);
        dl->PathArcTo(center, btn * 0.22f, 0.6f, 5.4f, 18);
        dl->PathStroke(glyph, 0, 1.3f);
        dl->AddTriangleFilled(
            ImVec2(center.x + btn * 0.16f, center.y - btn * 0.20f),
            ImVec2(center.x + btn * 0.16f, center.y - btn * 0.02f),
            ImVec2(center.x + btn * 0.30f, center.y - btn * 0.08f),
            glyph);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", Tr("Выкл, затем весь список, затем этот трек.", "Off, then the list, then this track."));
    }

    const ImVec2 grip(pos.x + size.x - 6.f, pos.y + size.y - 6.f);
    const ImU32 gripCol = IM_COL32(255, 255, 255, 110);
    dl->AddLine(ImVec2(grip.x - 8.f, grip.y), grip, gripCol, 1.3f);
    dl->AddLine(ImVec2(grip.x - 4.f, grip.y), ImVec2(grip.x, grip.y - 4.f), gripCol, 1.3f);
    dl->AddLine(ImVec2(grip.x, grip.y - 8.f), grip, gripCol, 1.3f);

    bool picking = false;
    if (ImGui::BeginPopup("##music_pick"))
    {
        picking = true;
        const std::vector<ui::media::Source> music = ui::media::sources();
        const std::string picked = ui::media::chosen_source();
        if (music.empty())
            ImGui::TextUnformatted(Tr("Нет сессий. Запусти Spotify или браузер.", "No sessions. Start Spotify or a browser."));
        for (const ui::media::Source& src : music)
        {
            std::string row = src.title.empty() ? src.id : src.title;
            if (!src.artist.empty())
                row += "  —  " + src.artist;
            const bool on = picked.empty() ? src.id == info.app : src.id == picked;
            ImGui::PushID(src.id.c_str());
            if (ImGui::Selectable(row.c_str(), on))
                ui::media::choose_source(src.id);
            ImGui::PopID();
        }
        ImGui::EndPopup();
    }

    MediaBindsTick();

    ImGui::End();

    const bool showDrop = open && !picking && (hovered || overDrop || volumeDrag || glassDrag);
    dropShown = showDrop;
    if (showDrop)
        MediaWindow::set_rect(pos.x, pos.y, size.x, size.y + dropGap + dropH);

    if (showDrop)
    {
        ImGui::SetNextWindowPos(ImVec2(pos.x, pos.y + size.y + dropGap), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(size.x, dropH), ImGuiCond_Always);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.f, 10.f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 12.f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.f);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.06f, 0.06f, 0.07f, glass));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.f, 1.f, 1.f, std::clamp(glass * 0.40f, 0.04f, 0.20f)));
        ImGui::Begin("###acord_player_drop", nullptr,
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
            ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);

        static float volumeShown = 1.f;
        if (!volumeDrag && info.can_volume)
            volumeShown = info.muted ? 0.f : info.volume;

        const char* volName = Tr("Громкость", "Volume");
        const char* glassName = Tr("Прозрачность", "Opacity");
        const float labelW = std::max(ImGui::CalcTextSize(volName).x, ImGui::CalcTextSize(glassName).x);
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const float pillW = std::max(80.f, size.x - 24.f - labelW - 10.f);

        auto pill = [&](const char* id, float y, const char* label, float* value, float vmin, float vmax, bool enabled, bool* drag) -> bool {
            ImDrawList* mark = ImGui::GetWindowDrawList();
            const ImVec2 labelSize = ImGui::CalcTextSize(label);
            const float hitH = 22.f;
            mark->AddText(ImVec2(origin.x, y + (hitH - labelSize.y) * 0.5f), IM_COL32(255, 255, 255, enabled ? 230 : 110), label);
            const ImVec2 hit(origin.x + labelW + 10.f, y);
            ImGui::SetCursorScreenPos(hit);
            ImGui::PushID(id);
            ImGui::InvisibleButton("##pill", ImVec2(pillW, hitH));
            const bool active = enabled && ImGui::IsItemActive();
            bool changed = false;
            if (active)
            {
                const float next = vmin + (vmax - vmin) * std::clamp((ImGui::GetIO().MousePos.x - hit.x) / pillW, 0.f, 1.f);
                if (next != *value)
                {
                    *value = next;
                    changed = true;
                }
                *drag = true;
            }
            const float span = vmax - vmin;
            const float clamped = span > 0.f ? std::clamp((*value - vmin) / span, 0.f, 1.f) : 0.f;
            const float trackH = 14.f;
            const float knobR = 8.f;
            const float cy = hit.y + hitH * 0.5f;
            const float cx = hit.x + knobR + clamped * (pillW - knobR * 2.f);
            const ImVec2 trackMin(hit.x, cy - trackH * 0.5f);
            const ImVec2 trackMax(hit.x + pillW, cy + trackH * 0.5f);
            const ImU32 white = IM_COL32(244, 244, 246, enabled ? 255 : 140);
            mark->AddRectFilled(trackMin, trackMax, IM_COL32(16, 16, 18, 255), trackH * 0.5f);
            mark->PushClipRect(trackMin, ImVec2(cx, trackMax.y), true);
            mark->AddRectFilled(trackMin, trackMax, white, trackH * 0.5f);
            mark->PopClipRect();
            mark->AddCircleFilled(ImVec2(cx, cy), knobR, IM_COL32(10, 10, 12, 255), 24);
            mark->AddCircle(ImVec2(cx, cy), knobR, IM_COL32(255, 255, 255, enabled ? 235 : 120), 24, 1.5f);
            ImGui::PopID();
            return changed;
        };

        if (pill("vol", origin.y, volName, &volumeShown, 0.f, 1.f, info.can_volume, &volumeDrag))
        {
            static unsigned long long lastVolumeSend = 0;
            const unsigned long long sentAt = GetTickCount64();
            if (sentAt - lastVolumeSend >= 70)
            {
                ui::media::command(ui::media::Command::Volume, static_cast<double>(volumeShown));
                lastVolumeSend = sentAt;
            }
        }
        if (volumeDrag && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            ui::media::command(ui::media::Command::Volume, static_cast<double>(volumeShown));
            volumeDrag = false;
        }

        if (pill("glass", origin.y + 26.f, glassName, &glass, 0.20f, 1.f, true, &glassDrag))
        {
            CreateDirectoryA(LarphopProfile::Dir().c_str(), nullptr);
            std::ofstream glassOut(LarphopProfile::Dir() + "\\player.txt", std::ios::trunc);
            if (glassOut)
                glassOut << "v2 " << glass;
        }
        if (glassDrag && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
            glassDrag = false;

        ImGui::End();
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar(3);
    }

    if (pushedFont)
        ImGui::PopFont();

    if (!open) {
        MediaWindow::enabled.store(false, std::memory_order_relaxed);
        MediaWindow::capture.store(false, std::memory_order_relaxed);
        MediaWindow::set_rect(0.f, 0.f, 0.f, 0.f);
    }
}

void RenderBhopTab() {
    MenuUI::BeginCompactContent();

    if (MenuUI::BeginCard("##BhopGeneral", Tr("Баннихоп", "Bunnyhop"))) {
        bool bhop = Bhop::bhopEnabled.load();
        if (MenuUI::Switch(Tr("Баннихоп", "Bunnyhop"), &bhop)) {
            Bhop::bhopEnabled.store(bhop);
            Config::bhop = bhop;
        }
        ImGui::TextWrapped("%s", Tr(
            "Прыжок сразу после касания. В воздухе камера и стрейф сами набирают скорость, A и D выбирают сторону.",
            "The jump is the subtick after you touch. In the air the camera and strafe build speed; A and D pick the side."));

        bool showSpeed = Bhop::showSpeedHud.load();
        if (MenuUI::Switch(Tr("Показывать текущую скорость", "Show current speed"), &showSpeed))
            Bhop::showSpeedHud.store(showSpeed);
    }
    MenuUI::EndCard();

    if (MenuUI::BeginCard("##BhopSpeed", Tr("Телеметрия скорости", "Speed Telemetry"))) {
        const float maxS = Bhop::maxSpeed.load();
        const float lastJ = Bhop::lastJumpSpeed.load();

        char buf[64]{};

        ImGui::TextUnformatted(Tr("Макс. скорость", "Max Speed"));
        snprintf(buf, sizeof(buf), "%.2f u/s", maxS);
        MenuUI::RightAlignedValue(buf);

        ImGui::TextUnformatted(Tr("Скорость последнего прыжка", "Last Jump Speed"));
        snprintf(buf, sizeof(buf), "%.2f u/s", lastJ);
        MenuUI::RightAlignedValue(buf);
    }
    MenuUI::EndCard();

    if (MenuUI::BeginCard("##BhopJumps", Tr("Статистика прыжков", "Jump Statistics"))) {
        const int jumps = Bhop::jumpCount.load();
        const int streak = Bhop::jumpStreak.load();
        const int best = Bhop::bestStreak.load();
        const float dist = Bhop::distanceTraveled.load();

        char buf[64]{};

        ImGui::TextUnformatted(Tr("Всего прыжков", "Total Jumps"));
        snprintf(buf, sizeof(buf), "%d", jumps);
        MenuUI::RightAlignedValue(buf);

        ImGui::TextUnformatted(Tr("Текущая серия", "Current Streak"));
        snprintf(buf, sizeof(buf), "%d", streak);
        MenuUI::RightAlignedValue(buf);

        ImGui::TextUnformatted(Tr("Лучшая серия", "Best Streak"));
        snprintf(buf, sizeof(buf), "%d", best);
        MenuUI::RightAlignedValue(buf);

        ImGui::TextUnformatted(Tr("Время в прыжке", "Time airborne"));
        const int whole = static_cast<int>(dist);
        if (whole >= 60)
            snprintf(buf, sizeof(buf), "%d:%02d", whole / 60, whole % 60);
        else
            snprintf(buf, sizeof(buf), "%.1f %s", dist, Tr("с", "s"));
        MenuUI::RightAlignedValue(buf);

        ImGui::Spacing();

        if (ImGui::Button(Tr("Сбросить статистику", "Reset Stats"), ImVec2(ImGui::GetContentRegionAvail().x, 0.0f))) {
            Bhop::ResetStats();
        }
    }
    MenuUI::EndCard();

    MenuUI::EndCompactContent();
}

void RenderConfigTab() {
    MenuUI::BeginCompactContent();

    if (MenuUI::BeginCard("##OnlineCard", Tr("Совместный комплект", "Shared look")))
    {
        const bool online = Config::onlineOn;
        ImGui::PushID("online_toggle");
        if (ImGui::Button(
            online ? Tr("Скрыть комплект", "Hide the look") : Tr("Показывать комплект", "Share the look"),
            ImVec2(ImGui::GetContentRegionAvail().x, 0.0f)))
        {
            static ULONGLONG lastToggle = 0;
            const ULONGLONG now = GetTickCount64();
            if (now - lastToggle >= 400)
            {
                Config::onlineOn = !online;
                lastToggle = now;
            }
        }
        ImGui::PopID();

        bool bots = Config::onlineBots;
        if (MenuUI::Switch(Tr("Проверка на ботах", "Preview on bots"), &bots))
            Config::onlineBots = bots;

        const Online::LiveState live = Online::State();
        char status[160];
        if (live.code == 0)
            snprintf(status, sizeof(status), "%s", Tr("Выключено", "Off"));
        else if (live.code == 1)
            snprintf(status, sizeof(status), "%s", Tr("Сеть сейчас недоступна", "The network is not available"));
        else if (live.code == 2)
            snprintf(status, sizeof(status), "%s", Tr("Ждём матч", "Waiting for a match"));
        else
            snprintf(status, sizeof(status), "%s: %d, larphop: %d", Tr("В матче", "In the match"), live.here, live.share);
        ImGui::TextDisabled("%s", status);

        const auto peers = Online::Peers();
        if (!peers.empty())
        {
            ImGui::Separator();
            for (const auto& pv : peers)
            {
                const char* state = pv.lootline ? "larphop" : Tr("в матче", "in the match");
                char line[256];
                snprintf(line, sizeof(line), "%s — %s | %s: %d%s%s%s",
                    pv.name.c_str(), state, Tr("образов", "looks"), pv.skins,
                    pv.knife ? Tr(", нож", ", knife") : "",
                    pv.gloves ? Tr(", перчатки", ", gloves") : "",
                    pv.agent ? Tr(", агент", ", agent") : "");
                ImGui::TextUnformatted(line);
            }
        }
    }
    MenuUI::EndCard();

    if (MenuUI::BeginCard("##UnloadCard", Tr("Приложение", "Application")))
    {
        bool media = MediaWindow::enabled.load(std::memory_order_relaxed);
        if (MenuUI::Switch(Tr("Медиаплеер", "Media player"), &media))
            MediaWindow::enabled.store(media, std::memory_order_relaxed);
        ImGui::TextWrapped("%s", Tr(
            "Узкая полоска. Название справа от обложки, клик по нему выбирает источник. Ctrl и клик по кнопке задаёт бинд, правый клик сбрасывает.",
            "A thin strip. The title sits beside the cover; click it to pick a source. Ctrl-click a button to bind it, right-click to clear."));
        ImGui::Spacing();
        ImGui::TextUnformatted(Tr("Закрыть без перезапуска игры", "Close without restarting the game"));
        ImGui::Spacing();
        const ImVec4 accent = LarphopAccent::Vec();
        const bool lightClose = !g_darkTheme;
        const ImVec4 closeFill = lightClose
            ? ImVec4(accent.x * 0.62f, accent.y * 0.55f, accent.z * 0.72f, 1.0f)
            : ImVec4(accent.x, accent.y, accent.z, 0.42f);
        const ImVec4 closeHover = lightClose
            ? ImVec4(std::min(1.0f, closeFill.x + 0.08f), std::min(1.0f, closeFill.y + 0.06f), std::min(1.0f, closeFill.z + 0.06f), 1.0f)
            : ImVec4(accent.x, accent.y, accent.z, 0.62f);
        const ImVec4 closeDown = lightClose
            ? ImVec4(closeFill.x * 0.86f, closeFill.y * 0.86f, closeFill.z * 0.86f, 1.0f)
            : ImVec4(accent.x, accent.y, accent.z, 0.78f);
        ImGui::PushStyleColor(ImGuiCol_Button, closeFill);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, closeHover);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, closeDown);
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
        if (ImGui::Button(Tr("Закрыть", "Close"), ImVec2(ImGui::GetContentRegionAvail().x, 0.0f)))
            RequestUnload();
        ImGui::PopStyleColor(4);
    }
    MenuUI::EndCard();

    RenderSettingsEditor();
    MenuUI::EndCompactContent();
}