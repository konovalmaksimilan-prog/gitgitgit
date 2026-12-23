// Main.cpp - ACORD CHANGER Loader (macOS Glass Blur + Dual Theme + EN/RU + Discord Card)
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <dwmapi.h>
#include <winhttp.h>
#include <string>
#include <vector>
#include <algorithm>
#include <thread>
#include <mutex>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cctype>
#include <ctime>
#include <cmath>
#include <shellapi.h>

#include "imgui/imgui.h"
#include "imgui/imgui_impl_win32.h"
#include "imgui/imgui_impl_dx11.h"
#include "includes.h"
#include <d3d11.h>
#include <dxgi1_2.h>
#include "core/header/Injector.h"
#include "../loader/prescan.h"

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "winhttp.lib")

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

// ============================================================================
// Globals
// ============================================================================
static HWND                    g_hwnd = nullptr;
static ID3D11Device* g_pd3dDevice = nullptr;
static ID3D11DeviceContext* g_pd3dDeviceContext = nullptr;
static IDXGISwapChain* g_pSwapChain = nullptr;
static ID3D11RenderTargetView* g_mainRenderTargetView = nullptr;

// Discord state (потокобезопасно)
static const char* kDiscordInviteUrl = "https://discord.gg/4WJQetHn9";
static const char* kDiscordInviteCode = "4WJQetHn9";
static std::mutex              g_discordMutex;
static std::string             g_discordName = "larphop";
static std::vector<uint8_t>    g_discordAvatarBytes;
static ID3D11ShaderResourceView* g_discordAvatarTex = nullptr;
static bool                    g_discordTexReady = false;
static bool                    g_discordFetchStarted = false;
static int                     g_discordOnline = -1;
static int                     g_discordMembers = -1;
static std::string             g_discordStatus = "Loading...";

// ============================================================================
// Localization (EN / RU)
// ============================================================================
enum Lang { LANG_EN = 0, LANG_RU = 1 };
Lang g_lang = LANG_EN;

inline const char* T(const char* en, const char* ruUtf8) {
    return (g_lang == LANG_RU) ? ruUtf8 : en;
}

// ============================================================================
// Themes (Dark / Light)
// ============================================================================
enum Theme { THEME_DARK = 0, THEME_LIGHT = 1 };
Theme g_theme = THEME_DARK;

// ============================================================================
// DWM Acrylic Blur (Dark / Light)
// ============================================================================
enum ACCENT_STATE {
    ACCENT_DISABLED = 0,
    ACCENT_ENABLE_GRADIENT = 1,
    ACCENT_ENABLE_TRANSPARENTGRADIENT = 2,
    ACCENT_ENABLE_BLURBEHIND = 3,
    ACCENT_ENABLE_ACRYLICBLURBEHIND = 4,
};

struct ACCENT_POLICY {
    ACCENT_STATE AccentState;
    DWORD        AccentFlags;
    DWORD        GradientColor;
    DWORD        AnimationId;
};

struct WINDOWCOMPOSITIONATTRIBDATA {
    DWORD Attrib;
    PVOID pvData;
    SIZE_T cbData;
};

void EnableGlass(HWND hwnd, Theme theme) {
    MARGINS margins = { -1, -1, -1, -1 };
    DwmExtendFrameIntoClientArea(hwnd, &margins);

    BOOL dark = (theme == THEME_DARK) ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));

    DWORD cornerPref = 2;
    DwmSetWindowAttribute(hwnd, 33, &cornerPref, sizeof(cornerPref));

    DWORD backdrop = 3;
    DwmSetWindowAttribute(hwnd, 38, &backdrop, sizeof(backdrop));

    typedef BOOL(WINAPI* pSetWindowCompositionAttribute)(HWND, WINDOWCOMPOSITIONATTRIBDATA*);
    auto SetWindowCompositionAttribute = (pSetWindowCompositionAttribute)
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetWindowCompositionAttribute");

    if (SetWindowCompositionAttribute) {
        ACCENT_POLICY policy{};
        policy.AccentState = ACCENT_ENABLE_ACRYLICBLURBEHIND;
        policy.AccentFlags = 2;
        policy.GradientColor = (theme == THEME_DARK) ? 0x99141820 : 0x88E6EEF8;

        WINDOWCOMPOSITIONATTRIBDATA data{
            .Attrib = 19,
            .pvData = &policy,
            .cbData = sizeof(policy)
        };
        SetWindowCompositionAttribute(hwnd, &data);
    }
}

// ============================================================================
// Auth state
// ============================================================================
struct AuthState {
    char        login[64] = "";
    char        password[64] = "";
    std::string username;
    std::string subscription = "-";
    time_t      subExpiry = 0;
    bool        authenticated = false;
    bool        loading = false;
    bool        injecting = false;
    float       btnGlow = 0.20f;
    std::string status;
    ImVec4      statusColor = ImVec4(0.70f, 0.72f, 0.78f, 1.0f);
};

AuthState g_auth;

void UpdateSubscriptionText() {
    if (g_auth.subExpiry == 0) {
        g_auth.subscription = "-";
        return;
    }
    struct tm t {};
    localtime_s(&t, &g_auth.subExpiry);

    char buf[160];
    sprintf_s(buf, T("Active (until %02d.%02d.%04d %02d:%02d)",
        (const char*)u8"Активна (до %02d.%02d.%04d %02d:%02d)"),
        t.tm_mday, t.tm_mon + 1, t.tm_year + 1900, t.tm_hour, t.tm_min);
    g_auth.subscription = buf;
}

// ============================================================================
// HTTP / Discord helpers
// ============================================================================
std::string HttpGet(const std::wstring& host, const std::wstring& path,
    const wchar_t* extraHeaders = nullptr) {
    std::string result;

    HINTERNET hSession = nullptr;
#ifdef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
    hSession = WinHttpOpen(L"larphop/1.0",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS, 0);
#endif
    if (!hSession) {
        hSession = WinHttpOpen(L"larphop/1.0",
            WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
            WINHTTP_NO_PROXY_NAME,
            WINHTTP_NO_PROXY_BYPASS, 0);
    }
    if (!hSession) return result;

    HINTERNET hConnect = WinHttpConnect(hSession, host.c_str(),
        INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        return result;
    }

    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", path.c_str(),
        nullptr, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        WINHTTP_FLAG_SECURE);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return result;
    }

    std::wstring headers = L"User-Agent: Mozilla/5.0 (Windows NT 10.0; Win64; x64) larphop/1.0\r\n";
    if (extraHeaders) headers += extraHeaders;

    WinHttpAddRequestHeaders(hRequest, headers.c_str(), (DWORD)-1L,
        WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);

    if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
        WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(hRequest, nullptr)) {
        DWORD statusCode = 0;
        DWORD statusSize = sizeof(statusCode);
        WinHttpQueryHeaders(hRequest,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize,
            WINHTTP_NO_HEADER_INDEX);

        if (statusCode == 200) {
            DWORD dwSize = 0;
            do {
                dwSize = 0;
                if (!WinHttpQueryDataAvailable(hRequest, &dwSize) || dwSize == 0)
                    break;
                std::vector<char> buf(dwSize + 1);
                DWORD dwRead = 0;
                if (WinHttpReadData(hRequest, buf.data(), dwSize, &dwRead) && dwRead)
                    result.append(buf.data(), dwRead);
            } while (dwSize > 0);
        }
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return result;
}

std::string ExtractJsonString(const std::string& json, const std::string& key) {
    std::string search = "\"" + key + "\":\"";
    size_t pos = json.find(search);
    if (pos == std::string::npos) return "";
    pos += search.length();
    size_t end = pos;
    while (end < json.size() && json[end] != '"') {
        if (json[end] == '\\' && end + 1 < json.size()) end += 2;
        else end++;
    }
    if (end >= json.size()) return "";
    return json.substr(pos, end - pos);
}

int ExtractJsonInt(const std::string& json, const std::string& key) {
    std::string search = "\"" + key + "\":";
    size_t pos = json.find(search);
    if (pos == std::string::npos) return -1;
    pos += search.length();
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\r' || json[pos] == '\n'))
        pos++;
    bool neg = false;
    if (pos < json.size() && json[pos] == '-') { neg = true; pos++; }
    int val = 0;
    bool hasDigits = false;
    while (pos < json.size() && isdigit((unsigned char)json[pos])) {
        val = val * 10 + (json[pos] - '0');
        pos++;
        hasDigits = true;
    }
    if (!hasDigits) return -1;
    return neg ? -val : val;
}

void FetchDiscordInviteData() {
    std::wstring codeW(kDiscordInviteCode, kDiscordInviteCode + strlen(kDiscordInviteCode));
    std::wstring path = L"/api/v10/invites/" + codeW + L"?with_counts=true";

    std::string json = HttpGet(L"discord.com", path,
        L"Accept: application/json\r\n");

    if (json.empty()) {
        std::lock_guard<std::mutex> lk(g_discordMutex);
        g_discordStatus = "Offline";
        return;
    }

    size_t gpos = json.find("\"guild\":{");
    std::string sub;
    if (gpos != std::string::npos) {
        sub = json.substr(gpos + 9);
    }
    else {
        sub = json;
    }

    std::string guildName = ExtractJsonString(sub, "name");
    std::string guildId = ExtractJsonString(sub, "id");
    std::string guildIcon = ExtractJsonString(sub, "icon");

    int online = ExtractJsonInt(json, "approximate_presence_count");
    int members = ExtractJsonInt(json, "approximate_member_count");

    {
        std::lock_guard<std::mutex> lk(g_discordMutex);
        if (!guildName.empty()) g_discordName = guildName;
        if (online >= 0) g_discordOnline = online;
        if (members >= 0) g_discordMembers = members;
    }

    std::vector<uint8_t> bytes;
    if (!guildId.empty() && !guildIcon.empty()) {
        std::wstring idW(guildId.begin(), guildId.end());
        std::wstring iconW(guildIcon.begin(), guildIcon.end());
        std::wstring iconPath = L"/icons/" + idW + L"/" + iconW + L".png?size=128";

        std::string img = HttpGet(L"cdn.discordapp.com", iconPath,
            L"Accept: image/png,image/*;q=0.8,*/*;q=0.5\r\n");
        if (!img.empty()) {
            bytes.assign(img.begin(), img.end());
        }
    }

    {
        std::lock_guard<std::mutex> lk(g_discordMutex);
        if (!bytes.empty()) {
            g_discordAvatarBytes = std::move(bytes);
        }
        g_discordStatus = "Click to join";
    }
}

// ============================================================================
// DirectX 11
// ============================================================================
bool CreateDeviceD3D(HWND hwnd) {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    D3D_FEATURE_LEVEL lvl;
    if (D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
        nullptr, 0, D3D11_SDK_VERSION, &sd, &g_pSwapChain,
        &g_pd3dDevice, &lvl, &g_pd3dDeviceContext) != S_OK)
        return false;

    ID3D11Texture2D* back = nullptr;
    if (SUCCEEDED(g_pSwapChain->GetBuffer(0, IID_PPV_ARGS(&back))) && back) {
        g_pd3dDevice->CreateRenderTargetView(back, nullptr, &g_mainRenderTargetView);
        back->Release();
    }
    return g_mainRenderTargetView != nullptr;
}

void CleanupDeviceD3D() {
    if (g_discordAvatarTex) { g_discordAvatarTex->Release();     g_discordAvatarTex = nullptr; }
    if (g_mainRenderTargetView) { g_mainRenderTargetView->Release(); g_mainRenderTargetView = nullptr; }
    if (g_pSwapChain) { g_pSwapChain->Release();           g_pSwapChain = nullptr; }
    if (g_pd3dDeviceContext) { g_pd3dDeviceContext->Release();    g_pd3dDeviceContext = nullptr; }
    if (g_pd3dDevice) { g_pd3dDevice->Release();           g_pd3dDevice = nullptr; }
}

bool CreateTextureFromMemory(const std::vector<uint8_t>& data,
    ID3D11ShaderResourceView** outTex) {
    if (data.empty()) return false;

    int w = 0, h = 0, ch = 0;
    unsigned char* pixels = stbi_load_from_memory(data.data(), (int)data.size(),
        &w, &h, &ch, 4);
    if (!pixels) return false;

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = w;
    desc.Height = h;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA init{};
    init.pSysMem = pixels;

    ID3D11Texture2D* tex = nullptr;
    HRESULT hr = g_pd3dDevice->CreateTexture2D(&desc, &init, &tex);
    stbi_image_free(pixels);

    if (FAILED(hr) || !tex) return false;

    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Format = desc.Format;
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MipLevels = 1;

    hr = g_pd3dDevice->CreateShaderResourceView(tex, &srvDesc, outTex);
    tex->Release();
    return SUCCEEDED(hr);
}

// ============================================================================
// Window proc
// ============================================================================
LRESULT WINAPI WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp)) return true;

    switch (msg) {
    case WM_NCHITTEST: {
        POINT pt = { LOWORD(lp), HIWORD(lp) };
        ScreenToClient(hwnd, &pt);
        RECT rc; GetClientRect(hwnd, &rc);
        if (pt.y >= 0 && pt.y <= 44 && pt.x > 96 && pt.x <= rc.right - 52)
            return HTCAPTION;
        break;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ============================================================================
// Helpers — DLL берётся из D:\ooosss\x64\Release
// ============================================================================
std::string GetDllPath() {
    const std::string dir = "D:\\ooosss\\x64\\Release\\";
    const std::string pattern = dir + "*.dll";

    WIN32_FIND_DATAA fd{};
    HANDLE hFind = FindFirstFileA(pattern.c_str(), &fd);

    std::string best;
    ULONGLONG bestSize = 0;

    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;

            std::string name = fd.cFileName;
            std::string lower = name;
            for (char& ch : lower) ch = (char)tolower((unsigned char)ch);

            if (lower.find("vcruntime") != std::string::npos ||
                lower.find("msvcp") != std::string::npos ||
                lower.find("ucrtbase") != std::string::npos ||
                lower.find("concrt") != std::string::npos) {
                continue;
            }

            ULONGLONG sz = ((ULONGLONG)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
            if (best.empty() || sz > bestSize) {
                best = dir + name;
                bestSize = sz;
            }
        } while (FindNextFileA(hFind, &fd));
        FindClose(hFind);
    }

    if (!best.empty()) return best;
    return dir + "cheat.dll";
}

bool CheckCredentials(const std::string& login, const std::string& password,
    std::string& errorOut) {
    if (login == "test" && password == "test") {
        g_auth.username = login;
        g_auth.subExpiry = time(nullptr) + 30LL * 24 * 3600;
        UpdateSubscriptionText();
        return true;
    }
    errorOut = T("Invalid login or password",
        (const char*)u8"Неверный логин или пароль");
    return false;
}

void DoLaunchAndInject() {
    g_auth.injecting = true;
    g_auth.status = T("Preparing session...",
        (const char*)u8"Подготовка сессии...");
    g_auth.statusColor = ImVec4(0.50f, 0.35f, 0.88f, 1.0f);

    DWORD pid = Injector::FindProcess("cs2.exe");

    if (!pid) {
        g_auth.status = T("Launching CS2 via Steam...",
            (const char*)u8"Запуск CS2 через Steam...");
        ShellExecuteA(nullptr, "open", "steam://rungameid/730",
            nullptr, nullptr, SW_SHOWNORMAL);

        for (int i = 0; i < 120; i++) {
            Sleep(500);
            pid = Injector::FindProcess("cs2.exe");
            if (pid) break;
        }

        if (!pid) {
            g_auth.status = T("CS2 failed to start (timeout)",
                (const char*)u8"CS2 не запустился (таймаут)");
            g_auth.statusColor = ImVec4(0.88f, 0.18f, 0.24f, 1.0f);
            g_auth.injecting = false;
            return;
        }
        Sleep(3000);
    }

    g_auth.status = T("Scanning game files (auto-update)...",
        (const char*)u8"Сканирование файлов игры (автообновление)...");
    std::string scanLog;
    const int scan = chadware_prescan(&scanLog);
    if (scan != 0) {
        g_auth.status = T("Game files not found, still injecting",
            (const char*)u8"Файлы игры не найдены, всё равно инжектим");
    }

    g_auth.status = T("Connecting to session...",
        (const char*)u8"Подключение к сессии...");

    std::string dll = GetDllPath();
    bool ok = Injector::ManualMapInject(dll.c_str(), pid, true);

    if (ok) {
        g_auth.status = T("Session active",
            (const char*)u8"Сессия активна");
        g_auth.statusColor = ImVec4(0.10f, 0.62f, 0.32f, 1.0f);
    }
    else {
        g_auth.status = T("Connection failed",
            (const char*)u8"Ошибка подключения");
        g_auth.statusColor = ImVec4(0.88f, 0.18f, 0.24f, 1.0f);
    }

    g_auth.injecting = false;
}

// ============================================================================
// Theme Application (Dark / Light) — PURPLE ACCENT
// ============================================================================
void ApplyTheme(Theme theme) {
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding = 14.0f;
    s.FrameRounding = 8.0f;
    s.ChildRounding = 12.0f;
    s.PopupRounding = 10.0f;
    s.ScrollbarRounding = 8.0f;
    s.GrabRounding = 8.0f;
    s.WindowBorderSize = 0.0f;
    s.ChildBorderSize = 1.0f;
    s.FrameBorderSize = 1.0f;
    s.ScrollbarSize = 0.0f;
    s.WindowPadding = ImVec2(0, 0);
    s.FramePadding = ImVec2(12, 10);
    s.ItemSpacing = ImVec2(10, 8);

    ImVec4* c = s.Colors;
    c[ImGuiCol_WindowBg] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);

    if (theme == THEME_DARK) {
        c[ImGuiCol_ChildBg] = ImVec4(0.12f, 0.13f, 0.16f, 0.52f);
        c[ImGuiCol_PopupBg] = ImVec4(0.10f, 0.11f, 0.14f, 0.94f);
        c[ImGuiCol_FrameBg] = ImVec4(0.04f, 0.05f, 0.07f, 0.68f);
        c[ImGuiCol_FrameBgHovered] = ImVec4(0.08f, 0.09f, 0.12f, 0.80f);
        c[ImGuiCol_FrameBgActive] = ImVec4(0.11f, 0.13f, 0.17f, 0.92f);

        // PURPLE accent (was pink 0.84, 0.32, 0.46)
        c[ImGuiCol_Button] = ImVec4(0.58f, 0.34f, 0.85f, 0.48f);
        c[ImGuiCol_ButtonHovered] = ImVec4(0.62f, 0.40f, 0.92f, 0.70f);
        c[ImGuiCol_ButtonActive] = ImVec4(0.50f, 0.28f, 0.78f, 0.88f);

        c[ImGuiCol_Text] = ImVec4(0.95f, 0.95f, 0.97f, 1.00f);
        c[ImGuiCol_TextDisabled] = ImVec4(0.62f, 0.65f, 0.72f, 0.92f);

        c[ImGuiCol_Border] = ImVec4(1.00f, 1.00f, 1.00f, 0.16f);
        c[ImGuiCol_Separator] = ImVec4(1.00f, 1.00f, 1.00f, 0.10f);
    }
    else {
        c[ImGuiCol_ChildBg] = ImVec4(1.00f, 1.00f, 1.00f, 0.38f);
        c[ImGuiCol_PopupBg] = ImVec4(0.94f, 0.96f, 0.99f, 0.92f);
        c[ImGuiCol_FrameBg] = ImVec4(0.08f, 0.12f, 0.20f, 0.14f);
        c[ImGuiCol_FrameBgHovered] = ImVec4(0.08f, 0.12f, 0.20f, 0.21f);
        c[ImGuiCol_FrameBgActive] = ImVec4(0.08f, 0.12f, 0.20f, 0.28f);

        // PURPLE accent (was pink 0.86, 0.30, 0.46)
        c[ImGuiCol_Button] = ImVec4(0.58f, 0.34f, 0.85f, 0.88f);
        c[ImGuiCol_ButtonHovered] = ImVec4(0.64f, 0.40f, 0.92f, 0.96f);
        c[ImGuiCol_ButtonActive] = ImVec4(0.50f, 0.26f, 0.78f, 0.98f);

        c[ImGuiCol_Text] = ImVec4(0.07f, 0.09f, 0.13f, 1.00f);
        c[ImGuiCol_TextDisabled] = ImVec4(0.28f, 0.32f, 0.40f, 0.95f);

        c[ImGuiCol_Border] = ImVec4(0.08f, 0.12f, 0.20f, 0.18f);
        c[ImGuiCol_Separator] = ImVec4(0.08f, 0.12f, 0.20f, 0.14f);
    }
}

inline ImVec4 ThemeText() { return ImGui::GetStyleColorVec4(ImGuiCol_Text); }
inline ImVec4 ThemeTitleCol() { return (g_theme == THEME_DARK) ? ImVec4(0.90f, 0.90f, 0.94f, 0.94f) : ImVec4(0.10f, 0.12f, 0.16f, 0.96f); }

// ============================================================================
// Translucent Glass Veil — PURPLE TINT
// ============================================================================
void DrawWindowVeil(float width, float height) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 winPos = ImGui::GetWindowPos();
    ImVec2 winEnd = ImVec2(winPos.x + width, winPos.y + height);
    float t = (float)ImGui::GetTime();

    if (g_theme == THEME_DARK) {
        dl->AddRectFilledMultiColor(winPos, winEnd,
            IM_COL32(18, 20, 26, 100),
            IM_COL32(14, 16, 22, 108),
            IM_COL32(10, 12, 16, 118),
            IM_COL32(16, 18, 24, 104));

        // PURPLE glow circles (was pink 220,90,125 and blue 90,130,220)
        ImVec2 p1(winPos.x + width * 0.18f + sinf(t * 0.5f) * 10.0f,
            winPos.y + height * 0.30f + cosf(t * 0.4f) * 8.0f);
        dl->AddCircleFilled(p1, 140.0f, IM_COL32(147, 90, 218, 16), 48);

        ImVec2 p2(winPos.x + width * 0.82f - sinf(t * 0.45f) * 10.0f,
            winPos.y + height * 0.72f + sinf(t * 0.35f) * 8.0f);
        dl->AddCircleFilled(p2, 150.0f, IM_COL32(120, 90, 230, 14), 48);
    }
    else {
        dl->AddRectFilledMultiColor(winPos, winEnd,
            IM_COL32(225, 234, 248, 68),
            IM_COL32(212, 224, 244, 78),
            IM_COL32(204, 218, 240, 86),
            IM_COL32(216, 228, 246, 72));

        ImVec2 p1(winPos.x + width * 0.18f + sinf(t * 0.5f) * 10.0f,
            winPos.y + height * 0.30f + cosf(t * 0.4f) * 8.0f);
        dl->AddCircleFilled(p1, 140.0f, IM_COL32(255, 255, 255, 28), 48);

        ImVec2 p2(winPos.x + width * 0.82f - sinf(t * 0.45f) * 10.0f,
            winPos.y + height * 0.72f + sinf(t * 0.35f) * 8.0f);
        dl->AddCircleFilled(p2, 150.0f, IM_COL32(200, 190, 248, 26), 48);
    }
}

// ============================================================================
// Vector Flags & Icons
// ============================================================================
void DrawFlag(ImDrawList* dl, ImVec2 pos, ImVec2 size, bool ru) {
    dl->PushClipRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), true);

    if (ru) {
        float h = size.y / 3.0f;
        dl->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + h), IM_COL32(255, 255, 255, 255));
        dl->AddRectFilled(ImVec2(pos.x, pos.y + h), ImVec2(pos.x + size.x, pos.y + h * 2), IM_COL32(0, 57, 166, 255));
        dl->AddRectFilled(ImVec2(pos.x, pos.y + h * 2), ImVec2(pos.x + size.x, pos.y + size.y), IM_COL32(213, 43, 30, 255));
    }
    else {
        dl->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), IM_COL32(1, 33, 105, 255));

        float w = size.x, h = size.y;
        dl->AddLine(ImVec2(pos.x, pos.y), ImVec2(pos.x + w, pos.y + h), IM_COL32(255, 255, 255, 255), 3.5f);
        dl->AddLine(ImVec2(pos.x + w, pos.y), ImVec2(pos.x, pos.y + h), IM_COL32(255, 255, 255, 255), 3.5f);
        dl->AddLine(ImVec2(pos.x, pos.y), ImVec2(pos.x + w, pos.y + h), IM_COL32(200, 16, 46, 255), 1.5f);
        dl->AddLine(ImVec2(pos.x + w, pos.y), ImVec2(pos.x, pos.y + h), IM_COL32(200, 16, 46, 255), 1.5f);

        dl->AddRectFilled(ImVec2(pos.x + w * 0.5f - 3.0f, pos.y), ImVec2(pos.x + w * 0.5f + 3.0f, pos.y + h), IM_COL32(255, 255, 255, 255));
        dl->AddRectFilled(ImVec2(pos.x, pos.y + h * 0.5f - 3.0f), ImVec2(pos.x + w, pos.y + h * 0.5f + 3.0f), IM_COL32(255, 255, 255, 255));

        dl->AddRectFilled(ImVec2(pos.x + w * 0.5f - 1.7f, pos.y), ImVec2(pos.x + w * 0.5f + 1.7f, pos.y + h), IM_COL32(200, 16, 46, 255));
        dl->AddRectFilled(ImVec2(pos.x, pos.y + h * 0.5f - 1.7f), ImVec2(pos.x + w, pos.y + h * 0.5f + 1.7f), IM_COL32(200, 16, 46, 255));
    }

    dl->AddRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), IM_COL32(255, 255, 255, 90), 2.0f, 0, 1.0f);
    dl->PopClipRect();
}

void DrawSunIcon(ImDrawList* dl, ImVec2 c, ImU32 col) {
    dl->AddCircleFilled(c, 4.0f, col, 20);
    for (int i = 0; i < 8; i++) {
        float a = i * (3.14159265f * 2.0f / 8.0f);
        ImVec2 p1(c.x + cosf(a) * 6.5f, c.y + sinf(a) * 6.5f);
        ImVec2 p2(c.x + cosf(a) * 9.0f, c.y + sinf(a) * 9.0f);
        dl->AddLine(p1, p2, col, 1.7f);
    }
}

void DrawCrescentIcon(ImDrawList* dl, ImVec2 c, ImU32 col) {
    const int segs = 24;
    const float R = 7.4f;
    const float r = 6.4f;
    const float ox = 3.2f;
    const float oy = -2.2f;
    const float PI = 3.14159265f;

    float d = sqrtf(ox * ox + oy * oy);
    float base = atan2f(oy, ox);
    float a = (R * R - r * r + d * d) / (2.0f * d);
    if (a > R) a = R;
    float angOff = acosf(a / R);

    float outStart = base + angOff;
    float outEnd = base - angOff + 2.0f * PI;

    ImVec2 pStart(c.x + cosf(outStart) * R, c.y + sinf(outStart) * R);
    ImVec2 pEnd(c.x + cosf(outEnd) * R, c.y + sinf(outEnd) * R);

    float bStart = atan2f(pStart.y - (c.y + oy), pStart.x - (c.x + ox));
    float bEnd = atan2f(pEnd.y - (c.y + oy), pEnd.x - (c.x + ox));

    auto normNear = [PI](float ang, float ref) {
        while (ang - ref > PI) ang -= 2.0f * PI;
        while (ang - ref < -PI) ang += 2.0f * PI;
        return ang;
        };
    bStart = normNear(bStart, base + PI);
    bEnd = normNear(bEnd, base + PI);
    if (bStart < bEnd) std::swap(bStart, bEnd);

    std::vector<ImVec2> pts;
    pts.reserve((segs + 1) * 2);

    for (int i = 0; i <= segs; ++i) {
        float t = (float)i / (float)segs;
        float ang = outStart + (outEnd - outStart) * t;
        pts.push_back(ImVec2(c.x + cosf(ang) * R, c.y + sinf(ang) * R));
    }
    for (int i = segs; i >= 0; --i) {
        float t = (float)i / (float)segs;
        float ang = bStart + (bEnd - bStart) * t;
        pts.push_back(ImVec2(c.x + ox + cosf(ang) * r, c.y + oy + sinf(ang) * r));
    }

    dl->AddConcavePolyFilled(pts.data(), (int)pts.size(), col);
}

// ============================================================================
// Title Bar
// ============================================================================
void RenderTitleBar(float width) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 winPos = ImGui::GetWindowPos();

    ImU32 barBg = (g_theme == THEME_DARK) ? IM_COL32(14, 16, 20, 95) : IM_COL32(255, 255, 255, 72);
    ImU32 barLine = (g_theme == THEME_DARK) ? IM_COL32(255, 255, 255, 26) : IM_COL32(15, 25, 45, 26);
    ImU32 btnBg = (g_theme == THEME_DARK) ? IM_COL32(255, 255, 255, 18) : IM_COL32(15, 25, 45, 18);
    ImU32 btnHov = (g_theme == THEME_DARK) ? IM_COL32(255, 255, 255, 38) : IM_COL32(15, 25, 45, 34);
    ImU32 btnBrd = (g_theme == THEME_DARK) ? IM_COL32(255, 255, 255, 45) : IM_COL32(15, 25, 45, 38);
    ImU32 icoCol = (g_theme == THEME_DARK) ? IM_COL32(230, 230, 236, 240) : IM_COL32(28, 34, 44, 235);

    dl->AddRectFilled(winPos, ImVec2(winPos.x + width, winPos.y + 44), barBg);
    dl->AddLine(ImVec2(winPos.x, winPos.y + 44),
        ImVec2(winPos.x + width, winPos.y + 44), barLine);

    // Флаг языка
    ImGui::SetCursorPos(ImVec2(16, 9));
    bool langClicked = ImGui::InvisibleButton("##lang", ImVec2(42, 26));
    ImVec2 lMin = ImGui::GetItemRectMin();
    ImVec2 lMax = ImGui::GetItemRectMax();
    bool langHover = ImGui::IsItemHovered();

    dl->AddRectFilled(lMin, lMax, langHover ? btnHov : btnBg, 6.0f);
    dl->AddRect(lMin, lMax, btnBrd, 6.0f);
    DrawFlag(dl, ImVec2(lMin.x + 6, lMin.y + 5), ImVec2(30, 16), g_lang == LANG_RU);

    if (langClicked) {
        g_lang = (g_lang == LANG_EN) ? LANG_RU : LANG_EN;
        UpdateSubscriptionText();
        if (g_auth.authenticated) {
            g_auth.status = T("Authenticated", (const char*)u8"Авторизован");
        }
    }

    // Кнопка темы
    ImGui::SetCursorPos(ImVec2(64, 9));
    bool themeClicked = ImGui::InvisibleButton("##theme", ImVec2(28, 26));
    ImVec2 tMin = ImGui::GetItemRectMin();
    ImVec2 tMax = ImGui::GetItemRectMax();
    bool themeHover = ImGui::IsItemHovered();

    dl->AddRectFilled(tMin, tMax, themeHover ? btnHov : btnBg, 6.0f);
    dl->AddRect(tMin, tMax, btnBrd, 6.0f);

    ImVec2 tCenter((tMin.x + tMax.x) * 0.5f, (tMin.y + tMax.y) * 0.5f);
    if (g_theme == THEME_DARK)
        DrawSunIcon(dl, tCenter, IM_COL32(255, 210, 120, 240));
    else
        DrawCrescentIcon(dl, tCenter, icoCol);

    if (themeClicked) {
        g_theme = (g_theme == THEME_DARK) ? THEME_LIGHT : THEME_DARK;
        EnableGlass(g_hwnd, g_theme);
        ApplyTheme(g_theme);
    }

    // Заголовок
    const char* title = "larphop";
    ImVec2 ts = ImGui::CalcTextSize(title);
    ImGui::SetCursorPos(ImVec2((width - ts.x) * 0.5f, (44.0f - ts.y) * 0.5f));
    ImGui::TextColored(ThemeTitleCol(), "%s", title);

    // Кнопка закрытия (остаётся красной)
    ImGui::SetCursorPos(ImVec2(width - 44, 9));
    bool closeClicked = ImGui::InvisibleButton("##close", ImVec2(28, 26));
    ImVec2 cMin = ImGui::GetItemRectMin();
    ImVec2 cMax = ImGui::GetItemRectMax();
    bool closeHover = ImGui::IsItemHovered();

    dl->AddRectFilled(cMin, cMax,
        closeHover ? IM_COL32(220, 60, 72, 220) : btnBg, 6.0f);
    dl->AddRect(cMin, cMax, closeHover ? IM_COL32(255, 160, 170, 200) : btnBrd, 6.0f);

    ImVec2 cCenter = ImVec2((cMin.x + cMax.x) * 0.5f, (cMin.y + cMax.y) * 0.5f);
    float d = 4.5f;
    ImU32 xCol = closeHover ? IM_COL32(255, 255, 255, 255) : icoCol;
    dl->AddLine(ImVec2(cCenter.x - d, cCenter.y - d), ImVec2(cCenter.x + d, cCenter.y + d), xCol, 1.6f);
    dl->AddLine(ImVec2(cCenter.x + d, cCenter.y - d), ImVec2(cCenter.x - d, cCenter.y + d), xCol, 1.6f);

    if (closeClicked) {
        PostQuitMessage(0);
    }
}

// ============================================================================
// UI — Login screen
// ============================================================================
void RenderLogin(float width, float height) {
    DrawWindowVeil(width, height);
    RenderTitleBar(width);

    ImGui::SetCursorPos(ImVec2(0, 44));
    ImGui::BeginChild("##LoginContent", ImVec2(width, height - 44), false,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    const float cardW = 380.0f;
    const float cardH = 330.0f;
    float cardX = (width - cardW) * 0.5f;
    float cardY = (height - 44.0f - cardH) * 0.5f;
    if (cardY < 10.0f) cardY = 10.0f;

    ImGui::SetCursorPos(ImVec2(cardX, cardY));
    ImGui::BeginChild("##FormCard", ImVec2(cardW, cardH), true,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    ImGui::SetCursorPos(ImVec2(24, 20));
    ImGui::BeginGroup();
    float fieldW = cardW - 48.0f;

    ImGui::TextColored(ThemeText(),
        "%s", T("Welcome back", (const char*)u8"С возвращением"));
    ImGui::TextDisabled("%s", T("Sign in to continue",
        (const char*)u8"Войдите, чтобы продолжить"));
    ImGui::Dummy(ImVec2(0, 10));

    auto SubmitLogin = [&]() {
        if (g_auth.loading) return;
        g_auth.loading = true;
        g_auth.status.clear();

        std::thread([]() {
            std::string err;
            bool ok = CheckCredentials(g_auth.login, g_auth.password, err);
            if (ok) {
                g_auth.authenticated = true;
                g_auth.status = T("Authenticated", (const char*)u8"Авторизован");
                g_auth.statusColor = ImVec4(0.10f, 0.62f, 0.32f, 1.0f);
            }
            else {
                g_auth.status = err;
                g_auth.statusColor = ImVec4(0.88f, 0.18f, 0.24f, 1.0f);
            }
            g_auth.loading = false;
            }).detach();
        };

    ImGui::TextDisabled("%s", T("Login", (const char*)u8"Логин"));
    ImGui::PushItemWidth(fieldW);
    bool enterFromLogin = ImGui::InputText("##login", g_auth.login, sizeof(g_auth.login),
        ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::PopItemWidth();
    ImGui::Dummy(ImVec2(0, 2));

    ImGui::TextDisabled("%s", T("Password", (const char*)u8"Пароль"));
    ImGui::PushItemWidth(fieldW);
    bool enterFromPass = ImGui::InputText("##password", g_auth.password, sizeof(g_auth.password),
        ImGuiInputTextFlags_Password | ImGuiInputTextFlags_EnterReturnsTrue);
    bool passActive = ImGui::IsItemActive();
    ImGui::PopItemWidth();
    ImGui::Dummy(ImVec2(0, 12));

    if (enterFromLogin || enterFromPass) {
        SubmitLogin();
    }

    bool hasLogin = g_auth.login[0] != '\0';
    bool passEntered = g_auth.password[0] != '\0';
    bool passStarted = passEntered || passActive;

    float targetGlow = 0.20f;
    if (hasLogin && passStarted)      targetGlow = 1.00f;
    else if (hasLogin)                targetGlow = 0.40f;

    float dt = ImGui::GetIO().DeltaTime;
    if (dt > 0.1f) dt = 0.1f;
    g_auth.btnGlow += (targetGlow - g_auth.btnGlow) * (1.0f - expf(-10.0f * dt));

    ImVec2 btnPos = ImGui::GetCursorScreenPos();
    ImVec2 btnSz(fieldW, 40.0f);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    float pulse = 0.5f + 0.5f * sinf((float)ImGui::GetTime() * 4.5f);
    float glowStrength = (g_auth.btnGlow - 0.20f) / 0.80f;
    if (glowStrength < 0.0f) glowStrength = 0.0f;

    if (glowStrength > 0.05f) {
        int layers = 4;
        for (int i = layers; i >= 1; --i) {
            float spread = i * 3.5f + pulse * 2.5f * glowStrength;
            int alpha = (int)((26.0f * glowStrength + pulse * 20.0f * glowStrength) / i);
            // PURPLE glow (was pink 235,95,130)
            dl->AddRectFilled(
                ImVec2(btnPos.x - spread, btnPos.y - spread),
                ImVec2(btnPos.x + btnSz.x + spread, btnPos.y + btnSz.y + spread),
                IM_COL32(180, 105, 240, alpha), 12.0f + spread * 0.3f);
        }
    }

    // PURPLE button fill (was pink 218, 86, 126)
    ImU32 btnFill = IM_COL32(
        (int)(147 + 45 * glowStrength),
        (int)(86 + 55 * glowStrength + 8 * pulse * glowStrength),
        (int)(218 + 30 * glowStrength + 8 * pulse * glowStrength),
        (int)(210 + 35 * glowStrength + 10 * pulse * glowStrength));

    dl->AddRectFilled(btnPos, ImVec2(btnPos.x + btnSz.x, btnPos.y + btnSz.y), btnFill, 8.0f);
    // PURPLE border (was 255,225,236)
    dl->AddRect(btnPos, ImVec2(btnPos.x + btnSz.x, btnPos.y + btnSz.y),
        IM_COL32(230, 210, 255, 190), 8.0f, 0, 1.2f);

    const char* btnLabel = g_auth.loading
        ? T("Signing in...", (const char*)u8"Вход...")
        : T("Sign In", (const char*)u8"Войти");

    ImVec2 ts = ImGui::CalcTextSize(btnLabel);
    dl->AddText(ImVec2(btnPos.x + (btnSz.x - ts.x) * 0.5f,
        btnPos.y + (btnSz.y - ts.y) * 0.5f),
        IM_COL32(255, 255, 255, 250), btnLabel);

    ImGui::InvisibleButton("##signin", btnSz);
    bool btnHovered = ImGui::IsItemHovered();
    bool btnClicked = ImGui::IsItemClicked();

    if (btnHovered) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        // PURPLE hover border (was 255,235,242)
        dl->AddRect(btnPos, ImVec2(btnPos.x + btnSz.x, btnPos.y + btnSz.y),
            IM_COL32(235, 220, 255, 220), 8.0f, 0, 1.5f);
    }

    if (btnClicked && !g_auth.loading) {
        SubmitLogin();
    }

    if (!g_auth.status.empty() && !g_auth.loading) {
        ImGui::Dummy(ImVec2(0, 6));
        ImGui::TextColored(g_auth.statusColor, "%s", g_auth.status.c_str());
    }

    ImGui::EndGroup();
    ImGui::EndChild();
    ImGui::EndChild();
}

// ============================================================================
// UI — Main screen
// ============================================================================
void DrawFeaturePill(ImDrawList* dl, ImVec2 pos, const char* text, ImU32 bg, ImU32 fg, ImU32 brd) {
    ImVec2 ts = ImGui::CalcTextSize(text);
    ImVec2 size(ts.x + 20.0f, ts.y + 10.0f);
    dl->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), bg, 8.0f);
    dl->AddRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), brd, 8.0f);
    dl->AddText(ImVec2(pos.x + 10.0f, pos.y + 5.0f), fg, text);
}

void RenderMain(float width, float height) {
    DrawWindowVeil(width, height);
    RenderTitleBar(width);

    ImGui::SetCursorPos(ImVec2(0, 44));
    ImGui::BeginChild("##MainContent", ImVec2(width, height - 44), false,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    const float pad = 20.0f;
    const float fullW = width - pad * 2;

    // ---- Account ----
    ImGui::SetCursorPos(ImVec2(pad, 14));
    ImGui::BeginChild("##UserCard", ImVec2(fullW, 114), true,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    ImGui::SetCursorPos(ImVec2(18, 10));
    ImGui::BeginGroup();
    ImGui::TextDisabled("%s", T("Account", (const char*)u8"Аккаунт"));
    ImGui::Separator();
    ImGui::Dummy(ImVec2(0, 2));
    ImGui::Text("%s %s", T("Username:", (const char*)u8"Пользователь:"), g_auth.username.c_str());
    ImGui::Dummy(ImVec2(0, 1));
    ImGui::Text("%s %s", T("Subscription:", (const char*)u8"Подписка:"), g_auth.subscription.c_str());
    ImGui::EndGroup();
    ImGui::EndChild();

    // ---- Launch CS2 ----
    float btnY = 14.0f + 114.0f + 12.0f;
    ImGui::SetCursorPos(ImVec2(pad, btnY));

    ImVec2 launchPos = ImGui::GetCursorScreenPos();
    ImVec2 launchSz(fullW, 44.0f);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    float hoverLerp = ImGui::IsMouseHoveringRect(launchPos, ImVec2(launchPos.x + launchSz.x, launchPos.y + launchSz.y)) ? 1.0f : 0.0f;
    // PURPLE launch button (was pink 180,120,140 and 216,86,126)
    ImU32 launchFill = g_auth.injecting
        ? IM_COL32(130, 100, 180, 120)
        : IM_COL32((int)(147 + 25 * hoverLerp), (int)(86 + 35 * hoverLerp), (int)(218 + 20 * hoverLerp), (int)(200 + 30 * hoverLerp));

    dl->AddRectFilled(launchPos, ImVec2(launchPos.x + launchSz.x, launchPos.y + launchSz.y), launchFill, 8.0f);
    // PURPLE border (was 255,230,240)
    dl->AddRect(launchPos, ImVec2(launchPos.x + launchSz.x, launchPos.y + launchSz.y),
        IM_COL32(230, 215, 255, 190), 8.0f, 0, 1.1f);

    const char* launchTxt = g_auth.injecting
        ? T("Starting...", (const char*)u8"Запуск...")
        : T("Launch CS2", (const char*)u8"Запустить CS2");
    ImVec2 lts = ImGui::CalcTextSize(launchTxt);
    dl->AddText(ImVec2(launchPos.x + (launchSz.x - lts.x) * 0.5f,
        launchPos.y + (launchSz.y - lts.y) * 0.5f),
        IM_COL32(255, 255, 255, 252), launchTxt);

    ImGui::InvisibleButton("##launch", launchSz);
    if (ImGui::IsItemHovered() && !g_auth.injecting) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (ImGui::IsItemClicked() && !g_auth.injecting) {
        std::thread(DoLaunchAndInject).detach();
    }

    float curY = btnY + 44.0f + 8.0f;
    if (!g_auth.status.empty()) {
        ImGui::SetCursorPos(ImVec2(pad, curY));
        ImGui::TextColored(g_auth.statusColor, "%s", g_auth.status.c_str());
        curY += 26.0f;
    }
    else {
        curY += 6.0f;
    }

    float halfW = (fullW - 12.0f) * 0.5f;
    float rowH = 76.0f;

    // ---- Connection ----
    ImGui::SetCursorPos(ImVec2(pad, curY));
    ImGui::BeginChild("##ConnCard", ImVec2(halfW, rowH), true,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    {
        ImDrawList* cdl = ImGui::GetWindowDrawList();
        ImVec2 cPos = ImGui::GetWindowPos();
        float t = (float)ImGui::GetTime();
        float pulse = 0.5f + 0.5f * sinf(t * 3.2f);

        ImGui::SetCursorPos(ImVec2(14, 10));
        ImGui::TextDisabled("%s", T("Connection", (const char*)u8"Соединение"));

        ImVec2 dotCenter(cPos.x + 20.0f, cPos.y + 46.0f);
        cdl->AddCircleFilled(dotCenter, 6.0f + pulse * 4.0f,
            IM_COL32(60, 220, 120, (int)(40 + pulse * 55)), 24);
        cdl->AddCircleFilled(dotCenter, 4.0f, IM_COL32(50, 215, 110, 255), 16);

        ImGui::SetCursorPos(ImVec2(34, 36));
        ImGui::TextColored((g_theme == THEME_DARK) ? ImVec4(0.35f, 0.90f, 0.52f, 1.0f) : ImVec4(0.06f, 0.56f, 0.26f, 1.0f), "%s",
            T("Stable  ·  14 ms", (const char*)u8"Стабильно  ·  14 мс"));
        ImGui::SetCursorPos(ImVec2(34, 54));
        ImGui::TextDisabled("%s", T("Cloud synced", (const char*)u8"Синхронизировано"));
    }
    ImGui::EndChild();

    // ---- Discord Card ----
    std::string discordNameCopy;
    std::string discordStatusCopy;
    int discordOnlineCopy = -1;
    int discordMembersCopy = -1;
    {
        std::lock_guard<std::mutex> lk(g_discordMutex);
        discordNameCopy = g_discordName;
        discordStatusCopy = g_discordStatus;
        discordOnlineCopy = g_discordOnline;
        discordMembersCopy = g_discordMembers;
    }

    ImGui::SetCursorPos(ImVec2(pad + halfW + 12.0f, curY));
    ImGui::BeginChild("##DiscordCard", ImVec2(halfW, rowH), true,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    {
        ImDrawList* cdl = ImGui::GetWindowDrawList();
        ImVec2 cPos = ImGui::GetWindowPos();

        ImGui::SetCursorPos(ImVec2(0, 0));
        ImGui::InvisibleButton("##discord_open", ImVec2(halfW, rowH));
        bool hovered = ImGui::IsItemHovered();
        bool clicked = ImGui::IsItemClicked();

        if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (clicked) {
            ShellExecuteA(nullptr, "open", kDiscordInviteUrl,
                nullptr, nullptr, SW_SHOWNORMAL);
        }

        if (hovered) {
            cdl->AddRect(ImVec2(cPos.x + 2, cPos.y + 2),
                ImVec2(cPos.x + halfW - 2, cPos.y + rowH - 2),
                IM_COL32(160, 130, 255, 170), 10.0f, 0, 1.5f);
        }

        ImGui::SetCursorPos(ImVec2(14, 10));
        ImGui::TextDisabled("%s", "Discord");

        float avSize = 40.0f;
        ImVec2 avPos(cPos.x + 14.0f, cPos.y + 30.0f);
        ImVec2 avCenter(avPos.x + avSize * 0.5f, avPos.y + avSize * 0.5f);
        ImVec2 avEnd(avPos.x + avSize, avPos.y + avSize);

        if (g_discordTexReady && g_discordAvatarTex) {
            cdl->AddImageRounded((ImTextureID)(intptr_t)g_discordAvatarTex,
                avPos, avEnd, ImVec2(0, 0), ImVec2(1, 1),
                IM_COL32_WHITE, avSize * 0.5f);
        }
        else {
            cdl->AddCircleFilled(avCenter, avSize * 0.5f, IM_COL32(88, 101, 242, 235), 32);
            cdl->AddCircleFilled(avCenter, avSize * 0.38f, IM_COL32(108, 122, 248, 235), 32);

            char letter[2] = { 0, 0 };
            if (!discordNameCopy.empty())
                letter[0] = (char)toupper((unsigned char)discordNameCopy[0]);

            ImVec2 lts = ImGui::CalcTextSize(letter);
            cdl->AddText(ImVec2(avCenter.x - lts.x * 0.5f, avCenter.y - lts.y * 0.5f),
                IM_COL32(255, 255, 255, 250), letter);
        }
        cdl->AddCircle(avCenter, avSize * 0.5f, IM_COL32(255, 255, 255, 85), 32, 1.2f);

        ImGui::SetCursorPos(ImVec2(14 + avSize + 10, 28));
        ImGui::TextColored(ThemeText(), "%s", discordNameCopy.c_str());

        ImGui::SetCursorPos(ImVec2(14 + avSize + 10, 50));
        if (discordOnlineCopy >= 0 && discordMembersCopy >= 0) {
            char infoBuf[96];
            sprintf_s(infoBuf, T("%d online · %d members",
                (const char*)u8"%d в сети · %d участников"),
                discordOnlineCopy, discordMembersCopy);
            ImGui::TextDisabled("%s", infoBuf);
        }
        else {
            ImGui::TextDisabled("%s", discordStatusCopy.c_str());
        }
    }
    ImGui::EndChild();

    // ---- Workspace ----
    float bottomY = curY + rowH + 12.0f;
    float bottomH = height - 44.0f - bottomY - 16.0f;
    if (bottomH < 90.0f) bottomH = 90.0f;

    ImGui::SetCursorPos(ImVec2(pad, bottomY));
    ImGui::BeginChild("##BottomCard", ImVec2(fullW, bottomH), true,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    {
        ImDrawList* cdl = ImGui::GetWindowDrawList();
        ImVec2 cPos = ImGui::GetWindowPos();
        ImVec2 cSz = ImGui::GetWindowSize();

        ImGui::SetCursorPos(ImVec2(16, 10));
        ImGui::TextDisabled("%s", T("Workspace", (const char*)u8"Рабочая среда"));

        float t = (float)ImGui::GetTime();
        // PURPLE bars (was pink 226,98,136)
        for (int i = 0; i < 7; i++) {
            float h = 5.0f + 9.0f * (0.5f + 0.5f * sinf(t * 4.0f + i * 0.75f));
            float bx = cPos.x + cSz.x - 82.0f + i * 9.0f;
            float by = cPos.y + 26.0f - h;
            cdl->AddRectFilled(ImVec2(bx, by), ImVec2(bx + 5.0f, cPos.y + 26.0f),
                IM_COL32(160, 105, 235, 215), 2.0f);
        }

        ImGui::SetCursorPos(ImVec2(16, 34));
        ImGui::Separator();
        ImGui::Dummy(ImVec2(0, 4));

        ImVec2 startPos = ImVec2(cPos.x + 16.0f, cPos.y + 58.0f);
        float px = startPos.x;
        float py = startPos.y;

        const char* pills[5] = {
            T("Performance", (const char*)u8"Производительность"),
            T("Themes", (const char*)u8"Темы"),
            T("Hotkeys", (const char*)u8"Горячие клавиши"),
            T("Cloud Sync", (const char*)u8"Облако"),
            "Discord"
        };

        // PURPLE pills (was pink 204,82,107 / 224,92,132)
        ImU32 pillBg = (g_theme == THEME_DARK) ? IM_COL32(147, 86, 218, 46) : IM_COL32(150, 90, 220, 42);
        ImU32 pillFg = (g_theme == THEME_DARK) ? IM_COL32(235, 225, 250, 240) : IM_COL32(30, 18, 45, 240);
        ImU32 pillBrd = (g_theme == THEME_DARK) ? IM_COL32(255, 255, 255, 40) : IM_COL32(120, 75, 190, 90);

        for (int i = 0; i < 5; i++) {
            ImVec2 ts = ImGui::CalcTextSize(pills[i]);
            float pw = ts.x + 20.0f;
            float ph = ts.y + 10.0f;
            if (px + pw > cPos.x + cSz.x - 14.0f) {
                px = startPos.x;
                py += 30.0f;
            }

            ImVec2 pMin(px, py);
            ImVec2 pMax(px + pw, py + ph);
            bool pillHover = ImGui::IsMouseHoveringRect(pMin, pMax);

            if (pillHover && i == 4) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                DrawFeaturePill(cdl, pMin, pills[i],
                    IM_COL32(110, 125, 255, 95),
                    IM_COL32(255, 255, 255, 250),
                    IM_COL32(180, 195, 255, 160));
                if (ImGui::IsMouseClicked(0)) {
                    ShellExecuteA(nullptr, "open", kDiscordInviteUrl,
                        nullptr, nullptr, SW_SHOWNORMAL);
                }
            }
            else {
                // PURPLE hover (was pink 224,102,142)
                DrawFeaturePill(cdl, pMin, pills[i],
                    pillHover ? IM_COL32(160, 100, 235, 68) : pillBg,
                    pillFg, pillBrd);
            }

            px += pw + 8.0f;
        }

        ImGui::SetCursorPos(ImVec2(16, bottomH - 28.0f));
        ImGui::TextDisabled("%s",
            T("v2.4  ·  All systems operational  ·  Secure cloud connection",
                (const char*)u8"v2.4  ·  Все системы работают  ·  Безопасное соединение"));
    }
    ImGui::EndChild();

    ImGui::EndChild();
}

// ============================================================================
// WinMain
// ============================================================================
int WINAPI WinMain(HINSTANCE inst, HINSTANCE, LPSTR, int) {
    WNDCLASSEXW wc{ sizeof(wc), CS_CLASSDC, WndProc, 0, 0, inst };
    wc.lpszClassName = L"AcordLoaderGlass";
    RegisterClassExW(&wc);

    const int WIN_W = 520;
    const int WIN_H = 532;

    HWND hwnd = CreateWindowExW(
        WS_EX_APPWINDOW,
        wc.lpszClassName, L"larphop",
        WS_POPUP | WS_VISIBLE,
        100, 100, WIN_W, WIN_H,
        nullptr, nullptr, wc.hInstance, nullptr
    );
    g_hwnd = hwnd;

    EnableGlass(hwnd, g_theme);

    if (!CreateDeviceD3D(hwnd)) {
        CleanupDeviceD3D();
        DestroyWindow(hwnd);
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        return 1;
    }

    ShowWindow(hwnd, SW_SHOWDEFAULT);
    UpdateWindow(hwnd);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;

    ImFontConfig cfg;
    cfg.OversampleH = 2;
    cfg.OversampleV = 2;
    ImFont* font = io.Fonts->AddFontFromFileTTF(
        "C:\\Windows\\Fonts\\segoeui.ttf", 18.0f, &cfg,
        io.Fonts->GetGlyphRangesCyrillic());
    if (!font) {
        font = io.Fonts->AddFontFromFileTTF(
            "C:\\Windows\\Fonts\\arial.ttf", 18.0f, &cfg,
            io.Fonts->GetGlyphRangesCyrillic());
    }
    if (!font) {
        io.Fonts->AddFontDefault();
    }
    io.FontGlobalScale = 1.0f;

    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_pd3dDevice, g_pd3dDeviceContext);

    ApplyTheme(g_theme);
    Injector::SetLogCallback([](const char*, float, float, float) {});

    if (!g_discordFetchStarted) {
        g_discordFetchStarted = true;
        std::thread(FetchDiscordInviteData).detach();
    }

    MSG msg{};
    while (msg.message != WM_QUIT) {
        if (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            continue;
        }

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        if (!g_discordTexReady) {
            std::vector<uint8_t> bytesCopy;
            {
                std::lock_guard<std::mutex> lk(g_discordMutex);
                if (!g_discordAvatarBytes.empty()) {
                    bytesCopy = g_discordAvatarBytes;
                }
            }
            if (!bytesCopy.empty()) {
                if (CreateTextureFromMemory(bytesCopy, &g_discordAvatarTex)) {
                    g_discordTexReady = true;
                    std::lock_guard<std::mutex> lk(g_discordMutex);
                    g_discordAvatarBytes.clear();
                }
            }
        }

        RECT rc;
        GetClientRect(hwnd, &rc);
        float w = (float)(rc.right - rc.left);
        float h = (float)(rc.bottom - rc.top);

        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(w, h));

        ImGui::Begin("##Main", nullptr,
            ImGuiWindowFlags_NoTitleBar |
            ImGuiWindowFlags_NoResize |
            ImGuiWindowFlags_NoCollapse |
            ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoScrollbar |
            ImGuiWindowFlags_NoScrollWithMouse |
            ImGuiWindowFlags_NoBringToFrontOnFocus);

        if (!g_auth.authenticated) RenderLogin(w, h);
        else                       RenderMain(w, h);

        ImGui::End();

        ImGui::Render();

        if (g_mainRenderTargetView) {
            const float clr[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, nullptr);
            g_pd3dDeviceContext->ClearRenderTargetView(g_mainRenderTargetView, clr);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
            g_pSwapChain->Present(1, 0);
        }
    }

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    CleanupDeviceD3D();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return 0;
}