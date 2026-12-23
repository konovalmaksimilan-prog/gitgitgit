// Window for Chadware2Loader. The scan and LoadLibrary path stay in loader.cpp.
#include <Windows.h>
#include <d3d11.h>
#include <dwmapi.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"

#include <mutex>
#include <winhttp.h>

#include "prescan.h"
#include "chadware2/menu/localization.h"
#include "chadware2/menu/brand_mark.h"
#include "chadware2/menu/accent.h"
#include "chadware2/profile.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "winhttp.lib")

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace {

HWND g_hwnd = nullptr;
ID3D11Device* g_device = nullptr;
ID3D11DeviceContext* g_context = nullptr;
IDXGISwapChain* g_swap = nullptr;
ID3D11RenderTargetView* g_rtv = nullptr;

ImFont* g_regular = nullptr;
ImFont* g_bold = nullptr;
ImFont* g_display = nullptr;
ImFont* g_mono = nullptr;

bool g_dark = true;
bool g_register = false;
bool g_authed = false;
char g_name[64] = {};
char g_pass[64] = {};
char g_pass2[64] = {};
std::string g_error;
std::string g_log;
std::atomic<int> g_phase{-1};
std::thread g_worker;
int g_page = 0;
char g_chat[240] = {};
bool g_chatScroll = false;
std::vector<LarphopProfile::HallLine> g_hall;
unsigned long long g_hallReadAt = 0;
char g_vkToken[280] = {};
char g_vkPeer[24] = {};
bool g_vkLoaded = false;
std::mutex g_vkMu;
std::atomic<bool> g_vkBusy{false};
std::string g_vkResult;
int g_plan = 30;

void apply_style(bool dark) {
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 0.0f;
    style.ChildRounding = 14.0f;
    style.FrameRounding = 10.0f;
    style.GrabRounding = 10.0f;
    style.PopupRounding = 10.0f;
    style.WindowBorderSize = 0.0f;
    style.ChildBorderSize = 0.0f;
    style.FrameBorderSize = 0.0f;
    style.WindowPadding = ImVec2(22.0f, 20.0f);
    style.FramePadding = ImVec2(14.0f, 10.0f);
    style.ItemSpacing = ImVec2(12.0f, 12.0f);
    style.ItemInnerSpacing = ImVec2(8.0f, 8.0f);

    const ImVec4 accent = LarphopAccent::Vec();
    ImVec4* c = style.Colors;
    if (!dark) {
        c[ImGuiCol_WindowBg] = LarphopAccent::Paper();
        c[ImGuiCol_ChildBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
        c[ImGuiCol_PopupBg] = ImVec4(1.0f, 1.0f, 1.0f, 0.98f);
        c[ImGuiCol_Border] = LarphopAccent::Line(false);
        c[ImGuiCol_Text] = ImVec4(0.12f, 0.10f, 0.16f, 1.0f);
        c[ImGuiCol_TextDisabled] = ImVec4(0.42f, 0.38f, 0.50f, 1.0f);
        c[ImGuiCol_FrameBg] = ImVec4(0.93f, 0.92f, 0.96f, 1.0f);
        c[ImGuiCol_FrameBgHovered] = ImVec4(0.90f, 0.88f, 0.95f, 1.0f);
        c[ImGuiCol_FrameBgActive] = ImVec4(accent.x, accent.y, accent.z, 0.22f);
    } else {
        c[ImGuiCol_WindowBg] = LarphopAccent::Shell();
        c[ImGuiCol_ChildBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
        c[ImGuiCol_Border] = LarphopAccent::Line(true);
        c[ImGuiCol_Text] = ImVec4(0.96f, 0.95f, 0.98f, 1.0f);
        c[ImGuiCol_TextDisabled] = ImVec4(0.64f, 0.60f, 0.72f, 1.0f);
        c[ImGuiCol_FrameBg] = ImVec4(accent.x, accent.y, accent.z, 0.10f);
        c[ImGuiCol_FrameBgHovered] = ImVec4(accent.x, accent.y, accent.z, 0.16f);
        c[ImGuiCol_FrameBgActive] = ImVec4(accent.x, accent.y, accent.z, 0.22f);
        c[ImGuiCol_PopupBg] = LarphopAccent::Card(true);
    }
    c[ImGuiCol_Button] = dark ? ImVec4(1.0f, 1.0f, 1.0f, 0.06f) : ImVec4(0.93f, 0.92f, 0.96f, 1.0f);
    c[ImGuiCol_ButtonHovered] = ImVec4(accent.x, accent.y, accent.z, 0.28f);
    c[ImGuiCol_ButtonActive] = ImVec4(accent.x, accent.y, accent.z, 0.42f);
    c[ImGuiCol_SliderGrab] = ImVec4(accent.x, accent.y, accent.z, 0.85f);
    c[ImGuiCol_SliderGrabActive] = accent;
    c[ImGuiCol_CheckMark] = accent;
    c[ImGuiCol_Header] = ImVec4(accent.x, accent.y, accent.z, 0.18f);
    c[ImGuiCol_HeaderHovered] = ImVec4(accent.x, accent.y, accent.z, 0.28f);
    c[ImGuiCol_HeaderActive] = ImVec4(accent.x, accent.y, accent.z, 0.36f);
    c[ImGuiCol_Separator] = c[ImGuiCol_Border];
}

std::string trim_copy(const char* text) {
    std::string s = text ? text : "";
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t'))
        s.pop_back();
    std::size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t'))
        ++i;
    return s.substr(i);
}

bool known_account(const std::string& name, const std::string& pass) {
    return name == "test" && pass == "test";
}

void try_auth() {
    const std::string name = trim_copy(g_name);
    const std::string pass = trim_copy(g_pass);
    if (name.empty() || pass.empty()) {
        g_error = Tr("Введите имя и пароль.", "Enter a name and a password.");
        return;
    }
    if (g_register && pass != trim_copy(g_pass2)) {
        g_error = Tr("Пароли не совпадают.", "The passwords do not match.");
        return;
    }
    if (!known_account(name, pass)) {
        g_error = Tr(
            "База ещё не подключена. Пока открывается только test / test.",
            "The database is not connected yet. Only test / test opens for now.");
        return;
    }
    g_error.clear();
    const LarphopProfile::Session existing = LarphopProfile::Read();
    long long until = LarphopProfile::LicenseUntil(existing.until);
    if (until <= 0)
        until = LarphopProfile::Now() + 30LL * 86400LL;
    LarphopProfile::Write(name, until);
    g_authed = true;
}

void start_job() {
    if (g_phase.load() == -2)
        return;
    const LarphopProfile::Session session = LarphopProfile::Read();
    if (LarphopProfile::Expired(session, LarphopProfile::Now())) {
        g_error = Tr("Подписка закончилась.", "The subscription has ended.");
        return;
    }
    if (g_worker.joinable())
        g_worker.join();
    g_log.clear();
    g_error.clear();
    g_phase.store(-2);
    g_worker = std::thread([] {
        const int code = chadware_scan_and_inject(true);
        g_phase.store(code);
    });
}

void cleanup_rtv() {
    if (g_rtv) {
        g_rtv->Release();
        g_rtv = nullptr;
    }
}

void create_rtv() {
    ID3D11Texture2D* back = nullptr;
    if (SUCCEEDED(g_swap->GetBuffer(0, IID_PPV_ARGS(&back))) && back) {
        g_device->CreateRenderTargetView(back, nullptr, &g_rtv);
        back->Release();
    }
}

bool create_device(HWND hwnd) {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    const D3D_FEATURE_LEVEL levels[2] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL got{};
    HRESULT hr = D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &sd, &g_swap, &g_device, &got, &g_context);
    if (hr == DXGI_ERROR_UNSUPPORTED)
        hr = D3D11CreateDeviceAndSwapChain(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &sd, &g_swap, &g_device, &got, &g_context);
    if (FAILED(hr))
        return false;
    create_rtv();
    return g_rtv != nullptr;
}

void cleanup_device() {
    cleanup_rtv();
    if (g_swap) {
        g_swap->Release();
        g_swap = nullptr;
    }
    if (g_context) {
        g_context->Release();
        g_context = nullptr;
    }
    if (g_device) {
        g_device->Release();
        g_device = nullptr;
    }
}

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam))
        return 1;
    switch (msg) {
    case WM_SIZE:
        if (g_device && wParam != SIZE_MINIMIZED) {
            cleanup_rtv();
            g_swap->ResizeBuffers(0, LOWORD(lParam), HIWORD(lParam), DXGI_FORMAT_UNKNOWN, 0);
            create_rtv();
        }
        return 0;
    case WM_SYSCOMMAND:
        if ((wParam & 0xfff0) == SC_KEYMENU)
            return 0;
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void push_font(ImFont* font) {
    if (font)
        ImGui::PushFont(font, font->LegacySize);
}

void pop_font(ImFont* font) {
    if (font)
        ImGui::PopFont();
}

bool solid_button(const char* label, const ImVec2& size, bool enabled) {
    const ImVec4 accent = LarphopAccent::Vec();
    ImGui::BeginDisabled(!enabled);
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(accent.x, accent.y, accent.z, enabled ? 1.0f : 0.35f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(
        std::min(1.0f, accent.x + 0.08f),
        std::min(1.0f, accent.y + 0.08f),
        std::min(1.0f, accent.z + 0.04f),
        1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(accent.x * 0.82f, accent.y * 0.82f, accent.z * 0.82f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
    const bool pressed = ImGui::Button(label, size);
    ImGui::PopStyleColor(4);
    ImGui::EndDisabled();
    return pressed && enabled;
}

void refresh_hall() {
    const unsigned long long now = GetTickCount64();
    if (g_hallReadAt != 0 && now - g_hallReadAt <= 1200)
        return;
    const std::size_t before = g_hall.size();
    g_hall = LarphopProfile::LoadHall();
    g_hallReadAt = GetTickCount64();
    if (g_hall.size() != before)
        g_chatScroll = true;
}

void send_chat() {
    std::string text = trim_copy(g_chat);
    if (text.empty())
        return;
    const LarphopProfile::Session session = LarphopProfile::Read();
    const std::string name = session.name.empty() ? std::string("larphop") : session.name;
    if (!LarphopProfile::AppendHall(name, text))
        return;
    g_chat[0] = 0;
    g_hall = LarphopProfile::LoadHall();
    g_hallReadAt = GetTickCount64();
    g_chatScroll = true;
}

bool rail_entry(const char* id, const char* label, bool selected, bool badge = false) {
    const float h = 44.0f;
    const float w = std::max(1.0f, ImGui::GetContentRegionAvail().x);
    ImGui::PushID(id);
    const bool pressed = ImGui::InvisibleButton("##entry", ImVec2(w, h));
    const bool hovered = ImGui::IsItemHovered();
    ImGui::PopID();

    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    const ImU32 accent = g_dark ? LarphopAccent::Lift() : LarphopAccent::Deep();
    const ImU32 text = selected ? accent : ImGui::GetColorU32(hovered ? ImGuiCol_Text : ImGuiCol_TextDisabled);
    if (selected || hovered) {
        const ImU32 wash = LarphopAccent::U32(selected ? 36 : 16);
        draw->AddRectFilled(min, max, wash, 8.0f);
    }
    ImFont* font = (selected && g_bold) ? g_bold : ImGui::GetFont();
    const float fontSize = ImGui::GetFontSize();
    const ImVec2 textSize = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, label);
    draw->AddText(font, fontSize, ImVec2(min.x + 12.0f, min.y + (h - textSize.y) * 0.5f), text, label);
    if (badge)
        draw->AddCircleFilled(ImVec2(max.x - 14.0f, min.y + h * 0.5f), 4.0f, accent);
    return pressed;
}

void draw_icon_pair() {
    const float flagW = 36.0f;
    const float flagH = 22.0f;
    const bool light = !g_dark;
    const ImU32 ink = light ? IM_COL32(72, 40, 120, 255) : IM_COL32(236, 226, 255, 255);
    ImDrawList* draw = ImGui::GetWindowDrawList();

    const ImVec2 langPos = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##lang", ImVec2(flagW, flagH));
    DrawLegacyFlag(draw, langPos, ImVec2(langPos.x + flagW, langPos.y + flagH), g_Language == Language::RU, ImGui::IsItemHovered());
    if (ImGui::IsItemClicked())
        ToggleLanguage();

    ImGui::SameLine(0.0f, 8.0f);
    const ImVec2 themePos = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##theme", ImVec2(flagH, flagH));
    DrawIconPlate(draw, themePos, flagH, ImGui::IsItemHovered(), light);
    const ImVec2 center(themePos.x + flagH * 0.5f, themePos.y + flagH * 0.5f);
    if (g_dark)
        DrawMoonIcon(draw, center, flagH * 0.26f, ink);
    else
        DrawSunIcon(draw, center, flagH * 0.26f, ink);
    if (ImGui::IsItemClicked()) {
        g_dark = !g_dark;
        apply_style(g_dark);
    }
}

void draw_mode_tabs() {
    const char* labels[2] = {Tr("Вход", "Sign in"), Tr("Регистрация", "Register")};
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float height = 32.0f;
    float x = origin.x;
    const ImU32 accent = g_dark ? LarphopAccent::Lift() : LarphopAccent::Deep();
    const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text);
    const ImU32 quiet = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    ImFont* font = g_bold ? g_bold : ImGui::GetFont();
    const float fontSize = ImGui::GetFontSize();

    for (int i = 0; i < 2; ++i) {
        const ImVec2 textSize = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, labels[i]);
        const ImVec2 box(textSize.x + 2.0f, height);
        ImGui::SetCursorScreenPos(ImVec2(x, origin.y));
        ImGui::PushID(i);
        ImGui::InvisibleButton("##mode", box);
        if (ImGui::IsItemClicked())
            g_register = i == 1;
        ImGui::PopID();
        const bool on = g_register == (i == 1);
        ImGui::GetWindowDrawList()->AddText(font, fontSize, ImVec2(x, origin.y + (height - textSize.y) * 0.5f), on ? text : quiet, labels[i]);
        if (on)
            ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(x, origin.y + height - 2.0f), ImVec2(x + textSize.x, origin.y + height), accent);
        x += textSize.x + 22.0f;
    }
    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + height + 16.0f));
}

void draw_auth() {
    push_font(g_display);
    ImGui::TextUnformatted(g_register ? Tr("Регистрация", "Register") : Tr("Вход", "Sign in"));
    pop_font(g_display);
    ImGui::TextDisabled("%s", Tr("Одна сессия. База будет позже.", "One session. The database comes later."));
    ImGui::Dummy(ImVec2(0.0f, 8.0f));
    draw_mode_tabs();

    const float avail = ImGui::GetContentRegionAvail().x;
    const float formW = avail < 420.0f ? avail : 420.0f;
    ImGui::TextUnformatted(Tr("Имя", "Name"));
    ImGui::SetNextItemWidth(formW);
    ImGui::InputText("##name", g_name, sizeof(g_name));
    ImGui::TextUnformatted(Tr("Пароль", "Password"));
    ImGui::SetNextItemWidth(formW);
    ImGui::InputText("##pass", g_pass, sizeof(g_pass), ImGuiInputTextFlags_Password);
    if (g_register) {
        ImGui::TextUnformatted(Tr("Пароль ещё раз", "Password again"));
        ImGui::SetNextItemWidth(formW);
        ImGui::InputText("##pass2", g_pass2, sizeof(g_pass2), ImGuiInputTextFlags_Password);
    }
    ImGui::Dummy(ImVec2(0.0f, 6.0f));
    const bool enter = ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter);
    if (solid_button(g_register ? Tr("Создать", "Create") : Tr("Войти", "Sign in"), ImVec2(formW, 42.0f), true) || enter)
        try_auth();
    if (!g_error.empty()) {
        ImGui::Dummy(ImVec2(0.0f, 4.0f));
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + formW);
        ImGui::TextColored(ImVec4(0.86f, 0.55f, 0.72f, 1.0f), "%s", g_error.c_str());
        ImGui::PopTextWrapPos();
    }
    ImGui::Dummy(ImVec2(0.0f, 10.0f));
    ImGui::TextDisabled("%s", Tr("Сейчас открыт только test / test.", "Only test / test is open right now."));
}

const char* phase_line(int phase) {
    switch (phase) {
    case -2: return Tr("Готовим сессию.", "Preparing the session.");
    case 0: return Tr("Можно переключаться в игру.", "You can switch to the game.");
    case 1: return Tr("Файлы игры не прочитались.", "The game files could not be read.");
    case 2: return Tr("Игра не открылась.", "The game did not open.");
    case 3: return Tr("Не получилось подключиться.", "Could not connect.");
    default: return Tr("Когда будешь готов.", "Whenever you are ready.");
    }
}

void draw_steps() {
    struct Step {
        int stage;
        const char* ru;
        const char* en;
    };
    const Step steps[] = {
        {1, "Проверяем, что Counter-Strike 2 установлена", "Checking that Counter-Strike 2 is installed"},
        {2, "Сверяем файлы с текущей версией", "Matching the files to this version"},
        {3, "Загружаем обновления", "Loading updates"},
        {4, "Открываем игру", "Opening the game"},
        {5, "Ждём, пока клиент будет готов", "Waiting until the client is ready"},
        {6, "Подключаем larphop", "Connecting larphop"},
    };
    const int stage = chadware_stage();
    const float dt = std::max(0.0f, ImGui::GetIO().DeltaTime);
    static float shown = 0.0f;
    float target = 0.0f;
    if (stage >= 7 && stage < 8)
        target = 1.0f;
    else if (stage > 0 && stage < 7)
        target = static_cast<float>(stage) / 6.0f;
    else if (stage >= 8)
        target = shown;
    shown += (target - shown) * std::clamp(dt * 5.0f, 0.0f, 1.0f);

    const float width = ImGui::GetContentRegionAvail().x;
    const ImVec2 barPos = ImGui::GetCursorScreenPos();
    const float barH = 4.0f;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(barPos, ImVec2(barPos.x + width, barPos.y + barH), LarphopAccent::U32(36), 2.0f);
    draw->AddRectFilled(barPos, ImVec2(barPos.x + width * std::clamp(shown, 0.0f, 1.0f), barPos.y + barH), LarphopAccent::U32(230), 2.0f);
    ImGui::Dummy(ImVec2(1.0f, barH + 12.0f));

    for (const Step& step : steps) {
        const bool failed = stage >= 8;
        const bool done = !failed && (stage == 7 || stage > step.stage);
        const bool current = !failed && stage == step.stage;
        const float pulse = current ? (0.65f + 0.35f * std::sin(static_cast<float>(ImGui::GetTime()) * 4.0f)) : 1.0f;
        ImVec4 color = done
            ? LarphopAccent::Vec()
            : (current ? ImVec4(0.96f, 0.95f, 0.98f, pulse) : ImVec4(0.55f, 0.52f, 0.62f, 0.85f));
        if (!g_dark && current)
            color = LarphopAccent::Vec();
        if (!g_dark && done)
            color = ImVec4(LarphopAccent::Vec().x * 0.62f, LarphopAccent::Vec().y * 0.55f, LarphopAccent::Vec().z * 0.72f, 1.0f);
        if (!g_dark && !done && !current)
            color = ImVec4(0.35f, 0.30f, 0.42f, 0.75f);
        ImGui::TextColored(color, "%s  %s", done ? "—" : (current ? "·" : " "), Tr(step.ru, step.en));
        ImGui::Dummy(ImVec2(0.0f, 4.0f));
    }
}

std::string url_encode(const std::string& value)
{
    std::string out;
    char hex[8];
    for (unsigned char ch : value)
    {
        if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' || ch == '.')
            out.push_back(static_cast<char>(ch));
        else
        {
            std::snprintf(hex, sizeof(hex), "%%%02X", ch);
            out += hex;
        }
    }
    return out;
}

void load_vk()
{
    if (g_vkLoaded)
        return;
    g_vkLoaded = true;
    std::ifstream in(LarphopProfile::Dir() + "\\vk.txt");
    std::string line;
    while (std::getline(in, line))
    {
        if (line.rfind("token=", 0) == 0)
            std::snprintf(g_vkToken, sizeof(g_vkToken), "%s", line.c_str() + 6);
        else if (line.rfind("peer=", 0) == 0)
            std::snprintf(g_vkPeer, sizeof(g_vkPeer), "%s", line.c_str() + 5);
    }
}

void save_vk()
{
    CreateDirectoryA(LarphopProfile::Dir().c_str(), nullptr);
    std::ofstream out(LarphopProfile::Dir() + "\\vk.txt", std::ios::trunc);
    if (!out)
        return;
    out << "token=" << g_vkToken << "\n";
    out << "peer=" << g_vkPeer << "\n";
}

long long notify_stamp(const char* key)
{
    std::ifstream in(LarphopProfile::Dir() + "\\notify.txt");
    std::string line;
    const std::string prefix = std::string(key) + "=";
    while (std::getline(in, line))
    {
        if (line.rfind(prefix, 0) == 0)
            return std::atoll(line.c_str() + prefix.size());
    }
    return 0;
}

void touch_notify(const char* key)
{
    long long renew = notify_stamp("renew");
    long long news = notify_stamp("news");
    const long long now = LarphopProfile::Now();
    if (std::string(key) == "renew")
        renew = now;
    else
        news = now;
    CreateDirectoryA(LarphopProfile::Dir().c_str(), nullptr);
    std::ofstream out(LarphopProfile::Dir() + "\\notify.txt", std::ios::trunc);
    if (out)
    {
        out << "renew=" << renew << "\n";
        out << "news=" << news << "\n";
    }
}

bool notify_cooled(const char* key)
{
    const long long stamp = notify_stamp(key);
    return stamp <= 0 || LarphopProfile::Now() - stamp >= 20LL * 3600LL;
}

std::string vk_exchange(const std::string& token, const std::string& peer, const std::string& message, std::string& error)
{
    error.clear();
    if (token.empty() || peer.empty())
    {
        error = "empty";
        return {};
    }
    for (char ch : peer)
    {
        if (ch < '0' || ch > '9')
        {
            error = "peer";
            return {};
        }
    }

    const std::string body = "peer_id=" + peer
        + "&random_id=" + std::to_string(GetTickCount64() & 0x7fffffffULL)
        + "&message=" + url_encode(message)
        + "&access_token=" + url_encode(token)
        + "&v=5.199";

    HINTERNET session = WinHttpOpen(L"larphop", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session)
    {
        error = "open";
        return {};
    }
    WinHttpSetTimeouts(session, 4000, 4000, 8000, 8000);
    HINTERNET connect = WinHttpConnect(session, L"api.vk.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET request = connect
        ? WinHttpOpenRequest(connect, L"POST", L"/method/messages.send", nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
        : nullptr;
    std::string response;
    if (request)
    {
        const wchar_t* headers = L"Content-Type: application/x-www-form-urlencoded\r\n";
        const BOOL sent = WinHttpSendRequest(
            request,
            headers,
            static_cast<DWORD>(-1),
            const_cast<char*>(body.data()),
            static_cast<DWORD>(body.size()),
            static_cast<DWORD>(body.size()),
            0);
        if (sent && WinHttpReceiveResponse(request, nullptr))
        {
            char buffer[1024];
            DWORD read = 0;
            while (WinHttpReadData(request, buffer, sizeof(buffer), &read) && read > 0)
            {
                response.append(buffer, buffer + read);
                if (response.size() > 4000)
                    break;
                read = 0;
            }
        }
        WinHttpCloseHandle(request);
    }
    if (connect)
        WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);

    if (response.find("\"error\"") != std::string::npos)
    {
        const std::string marker = "\"error_msg\":\"";
        const std::size_t at = response.find(marker);
        if (at != std::string::npos)
        {
            const std::size_t start = at + marker.size();
            const std::size_t end = response.find('"', start);
            error = end == std::string::npos ? response.substr(start) : response.substr(start, end - start);
        }
        else
            error = response;
        return {};
    }
    if (response.find("\"response\"") == std::string::npos)
    {
        error = response.empty() ? "no answer" : response;
        return {};
    }
    return response;
}

void send_vk_async(const std::string& message, const char* stampKey)
{
    if (g_vkBusy.exchange(true))
        return;
    const std::string token = g_vkToken;
    const std::string peer = g_vkPeer;
    const std::string key = stampKey ? stampKey : "";
    std::thread([message, token, peer, key]() {
        std::string error;
        const std::string response = vk_exchange(token, peer, message, error);
        std::string note;
        if (!response.empty())
        {
            note = "sent";
            if (!key.empty())
                touch_notify(key.c_str());
        }
        else if (error == "empty")
            note = "empty";
        else if (error == "peer")
            note = "peer";
        else
            note = error.empty() ? "fail" : error;
        {
            std::lock_guard<std::mutex> lock(g_vkMu);
            g_vkResult = note;
        }
        g_vkBusy.store(false);
    }).detach();
}

std::string renew_message(const std::string& name, int days, long long until)
{
    const char* term = until > 0 ? LarphopProfile::Date(until).c_str() : "none";
    char buffer[320];
    std::snprintf(
        buffer,
        sizeof(buffer),
        "larphop\n%s asks to extend access by %d days.\nCurrent term: %s.",
        name.c_str(),
        days,
        term);
    if (g_Language == Language::RU)
    {
        std::snprintf(
            buffer,
            sizeof(buffer),
            "larphop\n%s просит продлить доступ на %d дн.\nСрок сейчас: %s.",
            name.c_str(),
            days,
            until > 0 ? LarphopProfile::Date(until).c_str() : "не задан");
    }
    return buffer;
}

void ask_renew(const LarphopProfile::Session& session, int days)
{
    g_plan = days;
    const std::string name = session.name.empty() ? std::string("larphop") : session.name;
    const std::string message = renew_message(name, days, session.until);
    ImGui::SetClipboardText(message.c_str());
    load_vk();
    send_vk_async(message, "renew");
}

const char* kNewsId = "2026-12-21";

bool news_unseen()
{
    std::ifstream in(LarphopProfile::Dir() + "\\news_seen.txt");
    std::string seen;
    std::getline(in, seen);
    return seen != kNewsId;
}

void mark_news()
{
    CreateDirectoryA(LarphopProfile::Dir().c_str(), nullptr);
    std::ofstream out(LarphopProfile::Dir() + "\\news_seen.txt", std::ios::trunc);
    if (out)
        out << kNewsId;
}

void draw_renew(const LarphopProfile::Session& session)
{
    const int days = LarphopProfile::DaysLeft(session, LarphopProfile::Now());
    const bool urgent = days >= 0 && days <= 7;
    push_font(g_bold);
    if (days < 0)
        ImGui::TextUnformatted(Tr("Доступ без даты", "Access has no date"));
    else if (days == 0)
        ImGui::TextUnformatted(Tr("Срок закончился", "The term has ended"));
    else
        ImGui::Text(Tr("Осталось %d дн.", "%d days left"), days);
    pop_font(g_bold);
    ImGui::TextWrapped("%s", urgent
        ? Tr("Продление на 30 дней — один шаг. Заявка уходит в VK, текст ещё и копируется.", "30 days is one step. The request goes to VK, and the text is copied too.")
        : Tr("30 дней уже выбраны. 7 и 90 — если нужен другой срок.", "30 days is already selected. 7 and 90 are there if you want another term."));

    const char* primary = days == 0
        ? Tr("Вернуть доступ на 30 дней", "Restore 30 days")
        : Tr("Продлить на 30 дней", "Extend by 30 days");
    if (solid_button(primary, ImVec2(std::max(1.0f, ImGui::GetContentRegionAvail().x), urgent ? 40.0f : 36.0f), !g_vkBusy.load()))
        ask_renew(session, 30);

    if (ImGui::SmallButton(Tr("7 дней", "7 days")) && !g_vkBusy.load())
        ask_renew(session, 7);
    ImGui::SameLine();
    if (ImGui::SmallButton(Tr("90 дней", "90 days")) && !g_vkBusy.load())
        ask_renew(session, 90);

    std::string note;
    {
        std::lock_guard<std::mutex> lock(g_vkMu);
        note = g_vkResult;
    }
    if (g_vkBusy.load())
        ImGui::TextDisabled("%s", Tr("Отправляем в VK…", "Sending to VK..."));
    else if (note == "sent")
        ImGui::TextDisabled("%s", Tr("Заявка ушла в VK. Текст также в буфере.", "The request reached VK. The text is on the clipboard too."));
    else if (note == "empty")
        ImGui::TextDisabled("%s", Tr("Текст в буфере. Токен VK ещё не задан — вставь его на вкладке Update.", "The text is on the clipboard. The VK token is not set yet — add it on Update."));
    else if (note == "peer")
        ImGui::TextDisabled("%s", Tr("peer_id должен быть числом.", "peer_id has to be a number."));
    else if (!note.empty())
        ImGui::TextWrapped("%s", note.c_str());
}

void page_title(const char* title, const char* subtitle);

void draw_update()
{
    load_vk();
    if (news_unseen())
        mark_news();

    page_title("Update", Tr("Что изменилось в этой сборке.", "What changed in this build."));

    struct Note
    {
        const char* ru;
        const char* en;
    };
    const Note notes[] = {
        {"Агенты открываются только для выбранной стороны.", "Agents open only for the selected side."},
        {"Время в прыжке считается в воздухе, а не по пройденным юнитам.", "Air time counts time off the ground, not units walked."},
        {"Плеер умеет повтор: выключен, весь список, один трек.", "The player can repeat: off, the whole list, one track."},
        {"Код комплекта копирует оба набора и вставляется у другого человека.", "A look code copies both sets and pastes for someone else."},
    };
    for (const Note& note : notes)
    {
        ImGui::TextWrapped("·  %s", Tr(note.ru, note.en));
        ImGui::Dummy(ImVec2(0.0f, 6.0f));
    }

    ImGui::Dummy(ImVec2(0.0f, 10.0f));
    ImGui::Separator();
    ImGui::Dummy(ImVec2(0.0f, 8.0f));
    push_font(g_bold);
    ImGui::TextUnformatted(Tr("Уведомления VK", "VK notifications"));
    pop_font(g_bold);
    ImGui::Dummy(ImVec2(0.0f, 4.0f));
    ImGui::TextWrapped("%s", Tr(
        "Сюда уходит заявка на продление и короткое сообщение, если до конца срока три дня или меньше. Нужен токен, которому разрешены сообщения, и peer_id диалога.",
        "Renewal requests go here, and a short note when three days or fewer remain. It needs a token allowed to send messages, and the dialog peer_id."));
    const float field = std::min(460.0f, ImGui::GetContentRegionAvail().x);
    ImGui::TextUnformatted(Tr("Токен", "Token"));
    ImGui::SetNextItemWidth(field);
    ImGui::InputText("##vk_token", g_vkToken, sizeof(g_vkToken), ImGuiInputTextFlags_Password);
    ImGui::TextUnformatted("peer_id");
    ImGui::SetNextItemWidth(field);
    ImGui::InputText("##vk_peer", g_vkPeer, sizeof(g_vkPeer));
    if (ImGui::Button(Tr("Сохранить", "Save")))
        save_vk();
    ImGui::SameLine();
    if (ImGui::Button(Tr("Проверить", "Test")) && !g_vkBusy.load())
    {
        save_vk();
        send_vk_async(g_Language == Language::RU ? "larphop: проверка уведомлений." : "larphop: notification check.", nullptr);
    }
    ImGui::Dummy(ImVec2(0.0f, 8.0f));
}

void maybe_notify(const LarphopProfile::Session& session)
{
    static bool once = false;
    if (once || g_vkBusy.load())
        return;
    load_vk();
    if (g_vkToken[0] == 0 || g_vkPeer[0] == 0)
        return;
    once = true;
    const int days = LarphopProfile::DaysLeft(session, LarphopProfile::Now());
    if (days >= 0 && days <= 3 && notify_cooled("renew"))
    {
        const std::string name = session.name.empty() ? std::string("larphop") : session.name;
        char buffer[240];
        if (g_Language == Language::RU)
            std::snprintf(buffer, sizeof(buffer), "larphop\n%s: до конца доступа %d дн.", name.c_str(), days);
        else
            std::snprintf(buffer, sizeof(buffer), "larphop\n%s: %d days of access left.", name.c_str(), days);
        send_vk_async(buffer, "renew");
        return;
    }
    if (news_unseen() && notify_cooled("news"))
        send_vk_async(g_Language == Language::RU ? "larphop: на вкладке Update есть новая запись." : "larphop: Update has a new note.", "news");
}

void page_title(const char* title, const char* subtitle)
{
    push_font(g_display);
    ImGui::TextUnformatted(title);
    pop_font(g_display);
    if (subtitle && subtitle[0])
    {
        ImGui::Dummy(ImVec2(0.0f, 2.0f));
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("%s", subtitle);
        ImGui::PopTextWrapPos();
    }
    ImGui::Dummy(ImVec2(0.0f, 16.0f));
}

void draw_ready() {
    const LarphopProfile::Session session = LarphopProfile::Read();
    maybe_notify(session);
    const std::string who = session.name.empty() ? std::string("larphop") : session.name;
    char subtitle[160];
    if (session.until <= 0)
        std::snprintf(subtitle, sizeof(subtitle), "%s", who.c_str());
    else if (LarphopProfile::Expired(session, LarphopProfile::Now()))
        std::snprintf(subtitle, sizeof(subtitle), "%s — %s", who.c_str(), Tr("подписка закончилась", "subscription ended"));
    else
        std::snprintf(subtitle, sizeof(subtitle), "%s — %s %s", who.c_str(), Tr("до", "until"), LarphopProfile::Date(session.until).c_str());
    page_title(Tr("Сессия", "Session"), subtitle);

    const int phase = g_phase.load();
    const bool busy = phase == -2;
    const bool expired = LarphopProfile::Expired(session, LarphopProfile::Now());
    const float avail = ImGui::GetContentRegionAvail().x;
    const float formW = avail < 420.0f ? avail : 420.0f;
    const char* button = busy
        ? Tr("Секунду…", "One moment...")
        : (expired ? Tr("Подписка закончилась", "Subscription ended") : Tr("Открыть", "Open"));
    if (solid_button(button, ImVec2(formW, 46.0f), !busy && !expired))
        start_job();
    ImGui::Dummy(ImVec2(0.0f, 4.0f));
    if (!g_error.empty())
        ImGui::TextColored(ImVec4(0.86f, 0.55f, 0.72f, 1.0f), "%s", g_error.c_str());
    else
        ImGui::TextUnformatted(phase_line(phase));
    ImGui::Dummy(ImVec2(0.0f, 12.0f));
    if (ImGui::Button(Tr("Выйти", "Sign out"), ImVec2(132.0f, 34.0f)) && !busy) {
        g_authed = false;
        g_pass[0] = 0;
        g_pass2[0] = 0;
    }

    ImGui::Dummy(ImVec2(0.0f, 16.0f));
    draw_steps();
}

void draw_chat() {
    refresh_hall();
    page_title(Tr("Чат", "Chat"), Tr(
        "Сообщения остаются на этом компьютере, пока общая база не подключена.",
        "Messages stay on this computer until the shared database is connected."));

    const float listH = std::max(120.0f, ImGui::GetContentRegionAvail().y - 58.0f);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, g_dark ? ImVec4(1.0f, 1.0f, 1.0f, 0.03f) : ImVec4(0.22f, 0.14f, 0.34f, 0.04f));
    ImGui::BeginChild("##hall", ImVec2(0.0f, listH), ImGuiChildFlags_None);
    if (g_hall.empty()) {
        ImGui::TextDisabled("%s", Tr("Пока пусто. Напиши первое сообщение.", "Nothing here yet. Write the first message."));
    }
    const ImVec4 nameColor = g_dark ? ImVec4(0.72f, 0.52f, 0.94f, 1.0f) : ImVec4(0.42f, 0.24f, 0.68f, 1.0f);
    for (const LarphopProfile::HallLine& message : g_hall) {
        ImGui::TextDisabled("%s", message.stamp.c_str());
        ImGui::SameLine();
        ImGui::TextColored(nameColor, "%s", message.name.c_str());
        ImGui::TextWrapped("%s", message.text.c_str());
        ImGui::Dummy(ImVec2(0.0f, 6.0f));
    }
    if (g_chatScroll) {
        ImGui::SetScrollHereY(1.0f);
        g_chatScroll = false;
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();

    const float sendW = 108.0f;
    const float inputW = std::max(40.0f, ImGui::GetContentRegionAvail().x - sendW - 10.0f);
    ImGui::SetNextItemWidth(inputW);
    const bool enter = ImGui::InputText("##chat", g_chat, sizeof(g_chat), ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if (solid_button(Tr("Отправить", "Send"), ImVec2(sendW, 0.0f), g_chat[0] != 0) || (enter && g_chat[0] != 0))
        send_chat();
}

void draw_online() {
    const LarphopProfile::Presence presence = LarphopProfile::ReadPresence();
    page_title(Tr("Онлайн", "Online"), Tr("Сколько человек сейчас в этой игре.", "How many people are in this game right now."));
    ImGui::Dummy(ImVec2(0.0f, 8.0f));

    const int shown = presence.live && presence.code == 3 ? presence.here : 0;
    char number[16];
    std::snprintf(number, sizeof(number), "%d", shown);
    push_font(g_display);
    ImGui::SetWindowFontScale(1.35f);
    ImGui::TextUnformatted(number);
    ImGui::SetWindowFontScale(1.0f);
    pop_font(g_display);
    ImGui::Dummy(ImVec2(0.0f, 4.0f));

    const char* caption = Tr("Игра не открыта", "The game is not open");
    if (presence.live && presence.code == 3)
        caption = Tr("В этой игре", "In this game");
    else if (presence.live && presence.code == 2)
        caption = Tr("Ждём матч", "Waiting for a match");
    else if (presence.live && presence.code == 1)
        caption = Tr("Сеть недоступна", "The network is unavailable");
    else if (presence.live && presence.code == 0)
        caption = Tr("Общий комплект выключен", "The shared look is off");
    ImGui::TextDisabled("%s", caption);
    if (presence.live && presence.code == 3)
        ImGui::TextDisabled("%d %s", presence.share, Tr("с общим комплектом", "sharing a look"));
    ImGui::Dummy(ImVec2(0.0f, 8.0f));
    ImGui::TextWrapped("%s", Tr(
        "Число берётся из открытой игры. Если окно запуска одно, здесь ноль.",
        "The number comes from the open game. With only this window running, it stays at zero."));
}

void draw_plan()
{
    const LarphopProfile::Session session = LarphopProfile::Read();
    const int days = LarphopProfile::DaysLeft(session, LarphopProfile::Now());
    page_title(Tr("Подписка", "Subscription"), Tr("Срок на этом компьютере. База подключится позже.", "The term lives on this computer. The database comes later."));
    ImGui::Dummy(ImVec2(0.0f, 8.0f));

    const float gap = 16.0f;
    const float availW = std::max(1.0f, ImGui::GetContentRegionAvail().x);
    const float availH = std::max(1.0f, ImGui::GetContentRegionAvail().y);
    const float cellW = std::floor((availW - gap) * 0.5f);
    const float cellH = std::max(196.0f, std::floor((availH - gap) * 0.5f));
    const ImVec4 card = LarphopAccent::Card(g_dark);
    const ImVec4 line = LarphopAccent::Line(g_dark);
    const ImVec4 accent = LarphopAccent::Vec();

    auto begin_box = [&](const char* id, bool right) {
        if (right)
            ImGui::SameLine(0.0f, gap);
        ImGui::PushStyleColor(ImGuiCol_ChildBg, card);
        ImGui::PushStyleColor(ImGuiCol_Border, line);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20.0f, 18.0f));
        ImGui::BeginChild(id, ImVec2(cellW, cellH), ImGuiChildFlags_Borders);
    };
    auto end_box = []() {
        ImGui::EndChild();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
    };

    begin_box("##plan_now", false);
    ImGui::TextDisabled("%s", Tr("Сейчас", "Now"));
    char number[16] = "—";
    if (days >= 0)
        std::snprintf(number, sizeof(number), "%d", days);
    push_font(g_display);
    ImGui::SetWindowFontScale(1.7f);
    ImGui::TextUnformatted(number);
    ImGui::SetWindowFontScale(1.0f);
    pop_font(g_display);
    ImGui::TextDisabled("%s", days < 0 ? Tr("Дата не задана", "No date set") : Tr("дней осталось", "days left"));
    end_box();

    begin_box("##plan_until", true);
    ImGui::TextDisabled("%s", Tr("Срок", "Term"));
    push_font(g_bold);
    if (session.until > 0)
        ImGui::TextUnformatted(LarphopProfile::Date(session.until).c_str());
    else
        ImGui::TextUnformatted(Tr("Не задан", "Not set"));
    pop_font(g_bold);
    ImGui::Dummy(ImVec2(0.0f, 6.0f));
    ImGui::TextDisabled("%s", session.name.empty() ? "larphop" : session.name.c_str());
    end_box();

    begin_box("##plan_includes", false);
    push_font(g_bold);
    ImGui::TextUnformatted(Tr("В срок входит", "Included"));
    pop_font(g_bold);
    ImGui::Dummy(ImVec2(0.0f, 8.0f));
    const char* lines[] = {
        Tr("Комплект: ножи, оружие, перчатки, агент", "The look: knives, weapons, gloves, agent"),
        Tr("Баннихоп и плеер", "Bunnyhop and the player"),
        Tr("Чат и онлайн на этом компьютере", "Chat and online on this computer"),
        Tr("Смена цвета и сохранений", "Accent and saves"),
    };
    for (const char* item : lines)
    {
        ImGui::TextColored(accent, "%s", "·");
        ImGui::SameLine(0.0f, 8.0f);
        ImGui::TextUnformatted(item);
    }
    end_box();

    begin_box("##plan_renew", true);
    draw_renew(session);
    end_box();
}

void draw_ui() {
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(display);
    ImGui::Begin(
        "##larphop",
        nullptr,
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);

    const ImVec2 windowPos = ImGui::GetWindowPos();
    const ImVec2 windowSize = ImGui::GetWindowSize();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImU32 edge = g_dark ? LarphopAccent::U32() : LarphopAccent::Deep();

    const float close = 22.0f;
    ImGui::SetCursorScreenPos(windowPos);
    ImGui::InvisibleButton("##drag", ImVec2(windowSize.x > 80.0f ? windowSize.x - 80.0f : 1.0f, 32.0f));
    if (ImGui::IsItemActivated()) {
        ReleaseCapture();
        SendMessageW(g_hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
    }

    const ImVec2 minBtn(windowPos.x + windowSize.x - close * 2.0f - 28.0f, windowPos.y + 12.0f);
    ImGui::SetCursorScreenPos(minBtn);
    ImGui::InvisibleButton("##min", ImVec2(close, close));
    if (ImGui::IsItemClicked())
        ShowWindow(g_hwnd, SW_MINIMIZE);
    const ImU32 minInk = ImGui::IsItemHovered() ? edge : ImGui::GetColorU32(ImGuiCol_TextDisabled);
    draw->AddLine(ImVec2(minBtn.x + 5.0f, minBtn.y + 12.0f), ImVec2(minBtn.x + close - 5.0f, minBtn.y + 12.0f), minInk, 1.4f);

    const ImVec2 closeMin(windowPos.x + windowSize.x - close - 16.0f, windowPos.y + 12.0f);
    ImGui::SetCursorScreenPos(closeMin);
    ImGui::InvisibleButton("##close", ImVec2(close, close));
    if (ImGui::IsItemClicked())
        PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
    const ImU32 closeInk = ImGui::IsItemHovered() ? edge : ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const ImVec2 closeMax(closeMin.x + close, closeMin.y + close);
    draw->AddLine(ImVec2(closeMin.x + 6.0f, closeMin.y + 6.0f), ImVec2(closeMax.x - 6.0f, closeMax.y - 6.0f), closeInk, 1.4f);
    draw->AddLine(ImVec2(closeMax.x - 6.0f, closeMin.y + 6.0f), ImVec2(closeMin.x + 6.0f, closeMax.y - 6.0f), closeInk, 1.4f);

    if (!g_authed) {
        const float formW = std::min(460.0f, windowSize.x - 96.0f);
        const float formX = std::max(36.0f, (windowSize.x - formW) * 0.5f);
        ImGui::SetCursorPos(ImVec2(formX, 72.0f));
        ImGui::BeginChild("##auth", ImVec2(formW, windowSize.y - 140.0f), ImGuiChildFlags_None);
        draw_auth();
        ImGui::EndChild();
        ImGui::SetCursorPos(ImVec2(28.0f, windowSize.y - 48.0f));
        draw_icon_pair();
        ImGui::End();
        return;
    }

    ImGui::SetCursorPos(ImVec2(18.0f, 36.0f));
    const float railW = 248.0f;
    const float bodyH = ImGui::GetContentRegionAvail().y;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f, 14.0f));
    ImGui::BeginChild("##rail", ImVec2(railW, bodyH), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleVar();
    push_font(g_bold);
    const float mark = 40.0f;
    const float wordGap = 12.0f;
    const float wordSize = 22.0f;
    const float wordW = 132.0f;
    const float inner = ImGui::GetContentRegionAvail().x;
    const float shift = std::max(0.0f, (inner - (mark + wordGap + wordW)) * 0.5f);
    if (shift > 0.0f)
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + shift);
    const ImVec2 markPos = ImGui::GetCursorScreenPos();
    DrawLarphopMark(draw, markPos, mark, edge);
    ImFont* wordFont = g_bold ? g_bold : ImGui::GetFont();
    const float wordH = wordFont->CalcTextSizeA(wordSize, FLT_MAX, 0.0f, "l").y;
    DrawLarphopWord(draw, wordFont, wordSize, ImVec2(markPos.x + mark + wordGap, markPos.y + (mark - wordH) * 0.5f), wordW, ImGui::GetColorU32(ImGuiCol_Text));
    ImGui::Dummy(ImVec2(std::max(1.0f, inner - shift), mark));
    pop_font(g_bold);
    ImGui::Dummy(ImVec2(0.0f, 18.0f));
    const ImVec2 rule = ImGui::GetCursorScreenPos();
    draw->AddLine(rule, ImVec2(rule.x + ImGui::GetContentRegionAvail().x, rule.y), ImGui::GetColorU32(ImGuiCol_Border), 1.0f);
    ImGui::Dummy(ImVec2(0.0f, 16.0f));
    if (rail_entry("open", Tr("Открыть", "Open"), g_page == 0))
        g_page = 0;
    if (rail_entry("chat", Tr("Чат", "Chat"), g_page == 1))
        g_page = 1;
    if (rail_entry("online", Tr("Онлайн", "Online"), g_page == 2))
        g_page = 2;
    const int left = LarphopProfile::DaysLeft(LarphopProfile::Read(), LarphopProfile::Now());
    if (rail_entry("plan", Tr("Подписка", "Subscription"), g_page == 4, left >= 0 && left <= 7))
        g_page = 4;
    if (rail_entry("update", "Update", g_page == 3, news_unseen()))
        g_page = 3;

    ImGui::Dummy(ImVec2(0.0f, 22.0f));
    LarphopAccent::DrawSwatches(g_dark);

    const float footerY = ImGui::GetWindowHeight() - 64.0f;
    if (ImGui::GetCursorPosY() < footerY)
        ImGui::Dummy(ImVec2(1.0f, footerY - ImGui::GetCursorPosY()));
    draw_icon_pair();
    ImGui::EndChild();
    {
        const ImVec2 railMin = ImGui::GetItemRectMin();
        const ImVec2 railMax = ImGui::GetItemRectMax();
        LarphopAccent::DrawColumnFrame(ImGui::GetWindowDrawList(), railMin, railMax, 14.0f);
    }

    ImGui::SameLine(0.0f, 12.0f);
    ImGui::BeginChild("##body", ImVec2(0.0f, bodyH), ImGuiChildFlags_None);
    ImGui::Indent(28.0f);
    ImGui::Dummy(ImVec2(0.0f, 18.0f));
    if (g_page == 1)
        draw_chat();
    else if (g_page == 2)
        draw_online();
    else if (g_page == 3)
        draw_update();
    else if (g_page == 4)
        draw_plan();
    else
        draw_ready();
    ImGui::Unindent(28.0f);
    ImGui::EndChild();
    ImGui::End();
}

ImFont* add_font(ImGuiIO& io, const char* path, float size, const ImWchar* ranges) {
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES)
        return nullptr;
    return io.Fonts->AddFontFromFileTTF(path, size, nullptr, ranges);
}

} // namespace

extern "C" int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    ImGui_ImplWin32_EnableDpiAwareness();
    g_Language = Language::RU;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_CLASSDC;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = instance;
    wc.lpszClassName = L"Larphop";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);

    const int width = 1080;
    const int height = 720;
    const int x = (GetSystemMetrics(SM_CXSCREEN) - width) / 2;
    const int y = (GetSystemMetrics(SM_CYSCREEN) - height) / 2;
    g_hwnd = CreateWindowExW(
        WS_EX_APPWINDOW,
        wc.lpszClassName,
        L"larphop",
        WS_POPUP | WS_MINIMIZEBOX | WS_SYSMENU,
        x,
        y,
        width,
        height,
        nullptr,
        nullptr,
        instance,
        nullptr);

    const int corners = 2;
    DwmSetWindowAttribute(g_hwnd, 33, &corners, sizeof(corners));

    if (!create_device(g_hwnd)) {
        cleanup_device();
        UnregisterClassW(wc.lpszClassName, instance);
        return 1;
    }

    ShowWindow(g_hwnd, SW_SHOWDEFAULT);
    UpdateWindow(g_hwnd);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    const ImWchar* ranges = io.Fonts->GetGlyphRangesCyrillic();
    g_regular = add_font(io, "C:\\Windows\\Fonts\\segoeui.ttf", 18.0f, ranges);
    g_bold = add_font(io, "C:\\Windows\\Fonts\\segoeuib.ttf", 18.0f, ranges);
    g_display = add_font(io, "C:\\Windows\\Fonts\\segoeuib.ttf", 30.0f, ranges);
    g_mono = add_font(io, "C:\\Windows\\Fonts\\consola.ttf", 15.0f, io.Fonts->GetGlyphRangesDefault());
    if (!g_regular)
        g_regular = io.Fonts->AddFontDefault();
    apply_style(g_dark);

    ImGui_ImplWin32_Init(g_hwnd);
    ImGui_ImplDX11_Init(g_device, g_context);

    bool done = false;
    while (!done) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT)
                done = true;
        }
        if (done)
            break;
        if (!g_rtv)
            continue;

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        static int accentSeen = -2;
        LarphopAccent::Load();
        if (accentSeen != LarphopAccent::Index())
        {
            accentSeen = LarphopAccent::Index();
            apply_style(g_dark);
        }
        draw_ui();
        ImGui::Render();

        const float clear[4] = {
            g_dark ? 0.070f : 0.968f,
            g_dark ? 0.064f : 0.960f,
            g_dark ? 0.090f : 0.988f,
            1.0f};
        g_context->OMSetRenderTargets(1, &g_rtv, nullptr);
        g_context->ClearRenderTargetView(g_rtv, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        g_swap->Present(1, 0);
    }

    if (g_worker.joinable()) {
        chadware_cancel_job();
        g_worker.join();
    }

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    cleanup_device();
    DestroyWindow(g_hwnd);
    UnregisterClassW(wc.lpszClassName, instance);
    return 0;
}
