// Reads the installed CS2 files, scans every signature in patterns.h, and reads the bhop netvars out of
// client.dll the same way source/tools/verify_sigs.py does. Then it injects Chadware2SkinChanger.dll.
// A number that was not read out of the file is not written. This exe was not run here (no Windows, no CS2).
#include <Windows.h>
#include <TlHelp32.h>
#include <psapi.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

#include "patterns.h"
#include "chadware2/features/movement/port/sdk/offsets_generated.hpp"

#include <shellapi.h>

#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "shell32.lib")

namespace fs = std::filesystem;

namespace {

std::ofstream g_log;
std::string* g_summary = nullptr;
std::atomic<bool> g_cancel{false};

std::atomic<int> g_user_stage{0};

void say(const std::string& line) {
    if (g_log)
        g_log << line << "\n";
    if (g_summary)
        *g_summary += line + "\n";
}

void set_stage(int stage) {
    g_user_stage.store(stage);
}

struct Image {
    bool ok = false;
    std::string path;
    std::uint64_t image_base = 0;
    std::vector<std::uint8_t> img;
    std::uint32_t text = 0, text_n = 0;
    std::uint32_t rdata = 0, rdata_n = 0;
    std::uint32_t data = 0, data_n = 0;

    bool load(const fs::path& file) {
        path = file.string();
        std::ifstream in(file, std::ios::binary);
        if (!in)
            return false;
        std::vector<std::uint8_t> disk((std::istreambuf_iterator<char>(in)), {});
        if (disk.size() < sizeof(IMAGE_DOS_HEADER))
            return false;
        auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(disk.data());
        if (dos->e_magic != IMAGE_DOS_SIGNATURE)
            return false;
        if (disk.size() < static_cast<std::size_t>(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS64))
            return false;
        auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(disk.data() + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
            return false;
        image_base = nt->OptionalHeader.ImageBase;
        img.assign(nt->OptionalHeader.SizeOfImage, 0);
        const std::size_t headers = nt->OptionalHeader.SizeOfHeaders;
        if (headers > disk.size() || headers > img.size())
            return false;
        std::memcpy(img.data(), disk.data(), headers);
        auto* sec = IMAGE_FIRST_SECTION(nt);
        for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
            const std::uint32_t va = sec[i].VirtualAddress;
            const std::uint32_t raw = sec[i].PointerToRawData;
            const std::uint32_t n = sec[i].SizeOfRawData;
            if (raw + n > disk.size() || va + n > img.size())
                continue;
            std::memcpy(img.data() + va, disk.data() + raw, n);
            char name[9]{};
            std::memcpy(name, sec[i].Name, 8);
            const std::uint32_t virt = sec[i].Misc.VirtualSize;
            if (!std::strcmp(name, ".text")) {
                text = va;
                text_n = virt;
            } else if (!std::strcmp(name, ".rdata")) {
                rdata = va;
                rdata_n = virt;
            } else if (!std::strcmp(name, ".data")) {
                data = va;
                data_n = virt;
            }
        }
        ok = text_n != 0;
        return ok;
    }

    std::uint64_t qword(std::uint32_t rva) const {
        std::uint64_t v = 0;
        if (rva + 8 <= img.size())
            std::memcpy(&v, img.data() + rva, 8);
        return v;
    }

    std::int32_t rel32(std::uint32_t disp_at) const {
        std::int32_t d = 0;
        if (disp_at + 4 <= img.size())
            std::memcpy(&d, img.data() + disp_at, 4);
        return d;
    }

    std::vector<std::uint32_t> scan(const char* pattern) const {
        std::vector<int> bytes;
        const char* s = pattern;
        while (*s) {
            while (*s == ' ')
                ++s;
            if (!*s)
                break;
            if (*s == '?') {
                bytes.push_back(-1);
                while (*s == '?')
                    ++s;
            } else {
                char* end = nullptr;
                const long v = std::strtol(s, &end, 16);
                if (end == s || v < 0 || v > 255)
                    return {};
                bytes.push_back(static_cast<int>(v));
                s = end;
            }
        }
        std::vector<std::uint32_t> hits;
        if (bytes.empty() || text_n < bytes.size())
            return hits;
        const auto* hay = img.data() + text;
        const std::size_t n = text_n;
        const std::size_t plen = bytes.size();
        for (std::size_t i = 0; i + plen <= n; ++i) {
            bool match = true;
            for (std::size_t k = 0; k < plen; ++k) {
                if (bytes[k] != -1 && hay[i + k] != static_cast<std::uint8_t>(bytes[k])) {
                    match = false;
                    break;
                }
            }
            if (match)
                hits.push_back(text + static_cast<std::uint32_t>(i));
        }
        return hits;
    }
};

fs::path module_file(const fs::path& game, const char* module) {
    const fs::path a = game / "csgo" / "bin" / "win64" / module;
    if (fs::exists(a))
        return a;
    const fs::path b = game / "bin" / "win64" / module;
    if (fs::exists(b))
        return b;
    return {};
}

void remember_dir(std::vector<fs::path>& out, const fs::path& dir) {
    std::error_code ec;
    if (!dir.empty() && fs::is_directory(dir, ec))
        out.push_back(dir);
}

std::wstring reg_sz(HKEY root, const wchar_t* sub, const wchar_t* name) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, sub, 0, KEY_READ | KEY_WOW64_32KEY, &key) != ERROR_SUCCESS)
        return {};
    wchar_t buf[MAX_PATH * 2]{};
    DWORD n = sizeof(buf);
    const LSTATUS st = RegGetValueW(key, nullptr, name, RRF_RT_REG_SZ, nullptr, buf, &n);
    RegCloseKey(key);
    return st == ERROR_SUCCESS ? std::wstring(buf) : std::wstring();
}

void paths_from_vdf(const fs::path& vdf, std::vector<fs::path>& out) {
    std::ifstream in(vdf);
    if (!in)
        return;
    std::string line;
    while (std::getline(in, line)) {
        const auto q1 = line.find('"');
        if (q1 == std::string::npos)
            continue;
        const auto q2 = line.find('"', q1 + 1);
        const auto q3 = q2 == std::string::npos ? std::string::npos : line.find('"', q2 + 1);
        const auto q4 = q3 == std::string::npos ? std::string::npos : line.find('"', q3 + 1);
        if (q4 == std::string::npos)
            continue;
        const std::string key = line.substr(q1 + 1, q2 - q1 - 1);
        if (key != "path")
            continue;
        std::string val = line.substr(q3 + 1, q4 - q3 - 1);
        std::string clean;
        for (std::size_t i = 0; i < val.size(); ++i) {
            if (val[i] == '\\' && i + 1 < val.size() && val[i + 1] == '\\') {
                clean.push_back('\\');
                ++i;
            } else {
                clean.push_back(val[i]);
            }
        }
        remember_dir(out, fs::path(clean));
    }
}

fs::path find_game() {
    std::vector<fs::path> roots;
    const std::wstring steam = reg_sz(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath");
    if (!steam.empty())
        remember_dir(roots, fs::path(steam));
    remember_dir(roots, fs::path(LR"(C:\Program Files (x86)\Steam)"));
    remember_dir(roots, fs::path(LR"(C:\Program Files\Steam)"));

    std::vector<fs::path> libs = roots;
    for (const fs::path& root : roots)
        paths_from_vdf(root / "steamapps" / "libraryfolders.vdf", libs);

    for (const fs::path& lib : libs) {
        const fs::path game = lib / "steamapps" / "common" / "Counter-Strike Global Offensive" / "game";
        if (fs::exists(game / "csgo" / "bin" / "win64" / "client.dll"))
            return game;
    }
    return {};
}

// Same layout constants as source/tools/verify_sigs.py section 4. If they no longer describe the file,
// the count/pointer check fails and the field is left out. Nothing is guessed.
bool class_fields(const Image& client, const char* cls, std::uint32_t& count, std::uint32_t& fields_rva) {
    const std::size_t n = std::strlen(cls);
    for (std::uint32_t h = client.rdata; h + n + 1 < client.rdata + client.rdata_n && h + n + 1 < client.img.size(); ++h) {
        if (std::memcmp(client.img.data() + h, cls, n) != 0 || client.img[h + n] != 0)
            continue;
        if (h == 0)
            continue;
        const unsigned prev = client.img[h - 1];
        if (prev < 128 && (std::isalnum(prev) || prev == '_'))
            continue;
        const std::uint64_t want = client.image_base + h;
        std::uint8_t needle[8];
        std::memcpy(needle, &want, 8);
        const std::uint32_t begin = client.data;
        const std::uint32_t end = client.data + client.data_n;
        for (std::uint32_t j = begin; j + 8 <= end && j + 8 <= client.img.size(); ++j) {
            if (std::memcmp(client.img.data() + j, needle, 8) != 0)
                continue;
            if (j < 8)
                continue;
            const std::uint32_t info = j - 8;
            if (info + 0x38 > client.img.size())
                continue;
            std::uint16_t cnt = 0;
            std::memcpy(&cnt, client.img.data() + info + 0x24, 2);
            std::uint64_t fields = 0;
            std::memcpy(&fields, client.img.data() + info + 0x30, 8);
            const std::uint64_t fr = fields - client.image_base;
            if (cnt > 0 && cnt < 4096 && fr > 0 && fr < client.img.size()) {
                count = cnt;
                fields_rva = static_cast<std::uint32_t>(fr);
                return true;
            }
        }
    }
    return false;
}

int field_offset(const Image& client, std::uint32_t count, std::uint32_t fields, const char* field) {
    for (std::uint32_t k = 0; k < count; ++k) {
        const std::uint32_t e = fields + k * 0x20;
        if (e + 0x14 > client.img.size())
            return -1;
        const std::uint64_t nm = client.qword(e) - client.image_base;
        if (nm == 0 || nm >= client.img.size())
            continue;
        if (std::strcmp(reinterpret_cast<const char*>(client.img.data() + nm), field) != 0)
            continue;
        std::int32_t got = 0;
        std::memcpy(&got, client.img.data() + e + 0x10, 4);
        return got;
    }
    return -1;
}

void write_netvars(const Image& client) {
    CreateDirectoryA("C:\\larphop", nullptr);
    std::ofstream out("C:\\larphop\\prescan_netvars.txt", std::ios::trunc);
    out << "# bhop netvars read from " << client.path << "\n";
    out << "# a missing line means the file parser did not find that field; the DLL keeps the dog dump\n";
    struct Nv {
        const char* cls;
        const char* field;
    };
    const Nv rows[] = {
#define X(cls, field, def) {#cls, #field},
        SCHEMA_FIELDS(X)
#undef X
    };
    int found = 0;
    int missed = 0;
    for (const Nv& row : rows) {
        std::uint32_t count = 0, fields = 0;
        if (!class_fields(client, row.cls, count, fields)) {
            ++missed;
            say(std::string("netvar ") + row.cls + "::" + row.field + " class table not in the file");
            continue;
        }
        const int got = field_offset(client, count, fields, row.field);
        if (got <= 0 || got >= 0x10000) {
            ++missed;
            say(std::string("netvar ") + row.cls + "::" + row.field + " not read (left for the dog dump / live schema)");
            continue;
        }
        char hex[16];
        std::snprintf(hex, sizeof(hex), "%X", got);
        out << row.cls << " " << row.field << " 0x" << hex << "\n";
        ++found;
    }
    say("netvars read from client.dll: " + std::to_string(found) + " found, " + std::to_string(missed) + " not in the file");
}

bool vtable_ok(const Image& client, std::uint32_t fn) {
    if (client.rdata_n < 8 || client.text_n == 0)
        return false;
    const std::uint64_t needle = client.image_base + fn;
    std::uint8_t bytes[8];
    std::memcpy(bytes, &needle, 8);
    for (std::uint32_t j = 0; j + 8 <= client.rdata_n; j += 8) {
        const std::uint32_t at = client.rdata + j;
        if (at + 8 > client.img.size() || std::memcmp(client.img.data() + at, bytes, 8) != 0)
            continue;
        if (at < client.rdata + 25 * 8)
            continue;
        const std::uint32_t vt = at - 25 * 8;
        if (vt < 8)
            continue;
        auto in_text = [&](std::uint64_t abs) {
            const std::uint64_t r = abs - client.image_base;
            return r >= client.text && r < client.text + client.text_n;
        };
        const std::uint64_t rtti = client.qword(vt - 8);
        const std::uint64_t rr = rtti - client.image_base;
        if (in_text(client.qword(vt + 5 * 8)) && in_text(client.qword(vt + 6 * 8)) && rr >= client.rdata && rr < client.rdata + client.rdata_n)
            return true;
    }
    return false;
}

bool trace_context_ok(const Image& client, std::uint32_t fn) {
    int callers = 0;
    int with_ctx = 0;
    const auto* hay = client.img.data() + client.text;
    for (std::uint32_t i = 0; i + 5 <= client.text_n; ++i) {
        if (hay[i] != 0xE8)
            continue;
        std::int32_t rel = 0;
        std::memcpy(&rel, hay + i + 1, 4);
        const std::uint32_t target = client.text + i + 5 + rel;
        if (target != fn)
            continue;
        ++callers;
        const std::uint32_t from = i > 0x90 ? i - 0x90 : 0;
        for (std::uint32_t k = from; k + 7 <= i; ++k) {
            if (hay[k] == 0x48 && hay[k + 1] == 0x8D && hay[k + 2] >= 0x80 && hay[k + 2] <= 0x8F && hay[k + 3] == 0xB0 && hay[k + 4] == 0x07 &&
                hay[k + 5] == 0x00 && hay[k + 6] == 0x00) {
                ++with_ctx;
                break;
            }
        }
    }
    if (callers == 0) {
        say("trace context: no direct callers of BhopTraceHull in the file");
        return false;
    }
    say("trace context +0x7B0 at " + std::to_string(with_ctx) + "/" + std::to_string(callers) + " TraceHull call sites");
    return with_ctx >= std::max(1, callers / 2);
}

DWORD find_pid() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return 0;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    DWORD pid = 0;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"cs2.exe") == 0) {
                pid = pe.th32ProcessID;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return pid;
}

bool process_has_module(DWORD pid, const wchar_t* file) {
    HANDLE process = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!process)
        return false;
    HMODULE mods[1024];
    DWORD need = 0;
    bool found = false;
    if (EnumProcessModules(process, mods, sizeof(mods), &need)) {
        const unsigned n = need / sizeof(HMODULE);
        for (unsigned i = 0; i < n && i < 1024; ++i) {
            wchar_t name[MAX_PATH]{};
            if (GetModuleFileNameExW(process, mods[i], name, MAX_PATH) && wcsstr(name, file)) {
                found = true;
                break;
            }
        }
    }
    CloseHandle(process);
    return found;
}

bool already_loaded(HANDLE process) {
    HMODULE mods[1024];
    DWORD need = 0;
    if (!EnumProcessModules(process, mods, sizeof(mods), &need))
        return false;
    const unsigned n = need / sizeof(HMODULE);
    for (unsigned i = 0; i < n && i < 1024; ++i) {
        wchar_t name[MAX_PATH]{};
        if (GetModuleFileNameExW(process, mods[i], name, MAX_PATH) &&
            (wcsstr(name, L"larphop.dll") || wcsstr(name, L"Chadware2SkinChanger.dll")))
            return true;
    }
    return false;
}

bool inject(DWORD pid, const fs::path& dll) {
    const std::wstring path = dll.wstring();
    HANDLE process = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ, FALSE, pid);
    if (!process) {
        say("OpenProcess failed " + std::to_string(GetLastError()));
        return false;
    }
    if (already_loaded(process)) {
        say("larphop.dll is already in the game, leaving it there");
        CloseHandle(process);
        return true;
    }
    const std::size_t bytes = (path.size() + 1) * sizeof(wchar_t);
    void* remote = VirtualAllocEx(process, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote || !WriteProcessMemory(process, remote, path.c_str(), bytes, nullptr)) {
        say("could not write the dll path into cs2.exe");
        CloseHandle(process);
        return false;
    }
    const auto load = reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));
    HANDLE thread = CreateRemoteThread(process, nullptr, 0, load, remote, 0, nullptr);
    if (!thread) {
        say("CreateRemoteThread failed " + std::to_string(GetLastError()));
        CloseHandle(process);
        return false;
    }
    WaitForSingleObject(thread, 20000);
    CloseHandle(thread);
    const bool ok = already_loaded(process);
    CloseHandle(process);
    say(ok ? "larphop.dll is in the game" : "the module did not stay in the game");
    return ok;
}

} // namespace

int chadware_prescan(std::string* summary) {
    set_stage(1);
    CreateDirectoryA("C:\\larphop", nullptr);
    g_log.open("C:\\larphop\\prescan.log", std::ios::trunc);
    g_summary = summary;
    say("larphop: read the game files");

    const fs::path game = find_game();
    if (game.empty()) {
        set_stage(8);
        say("CS2 game folder not found (Steam libraryfolders.vdf / Counter-Strike Global Offensive\\game)");
        g_summary = nullptr;
        g_log.close();
        return 1;
    }
    set_stage(2);
    say(std::string("game ") + game.string());
    set_stage(3);

    std::unordered_map<std::string, Image> mods;
    int missed = 0;
    std::uint32_t create_move = 0;
    std::uint32_t trace_hull = 0;
    bool create_ok = false;
    bool pawn_ok = false;
    for (const Patterns::Entry& entry : Patterns::All) {
        if (!mods.count(entry.module)) {
            Image image;
            const fs::path file = module_file(game, entry.module);
            if (!file.empty())
                image.load(file);
            if (!image.ok)
                say(std::string("module missing ") + entry.module);
            mods.emplace(entry.module, std::move(image));
        }
        const Image& image = mods[entry.module];
        const std::vector<std::uint32_t> hits = image.ok ? image.scan(entry.pattern) : std::vector<std::uint32_t>{};
        char line[256];
        std::snprintf(line, sizeof(line), "%-22s %-20s %zu hit(s)%s", entry.name, entry.module, hits.size(), hits.size() == 1 ? "" : "  NEED 1");
        say(line);
        if (hits.size() != 1)
            ++missed;
        if (std::strcmp(entry.name, "BhopCreateMoveCmd") == 0 && hits.size() == 1) {
            create_move = hits[0];
            create_ok = true;
        }
        if (std::strcmp(entry.name, "BhopGetLocalPawn") == 0 && hits.size() == 1)
            pawn_ok = true;
        if (std::strcmp(entry.name, "BhopTraceHull") == 0 && hits.size() == 1)
            trace_hull = hits[0];
    }
    say(missed ? std::to_string(missed) + " signature(s) are not unique in this build" : "every signature in patterns.h matched once");

    const auto client = mods.find("client.dll");
    if (client == mods.end() || !client->second.ok) {
        set_stage(9);
        say("client.dll was not mapped");
        g_summary = nullptr;
        g_log.close();
        return 1;
    }
    if (create_ok)
        say(std::string("CCSGOInput vtable slot 25 ") + (vtable_ok(client->second, create_move) ? "found in the file" : "NOT found in the file"));
    else
        say("BhopCreateMoveCmd did not match once, vtable not checked");
    if (trace_hull)
        say(std::string("kMovementTraceContext 0x7B0 ") + (trace_context_ok(client->second, trace_hull) ? "still at the call sites" : "NOT confirmed, the DLL will keep 0x7B0 (not guessing a new one)"));
    if (!create_ok || !pawn_ok)
        say("subtick bhop signatures are not unique on disk. the dll still injects, retries live, then uses the existing CCSGOInput pointer");

    write_netvars(client->second);
    g_summary = nullptr;
    g_log.close();
    return 0;
}

void chadware_copy_status(std::string& out) {
    out.clear();
}

int chadware_stage() {
    return g_user_stage.load();
}

void chadware_cancel_job() {
    g_cancel.store(true);
}

int chadware_scan_and_inject(bool launch_game) {
    g_cancel.store(false);

    const int scan = chadware_prescan(nullptr);
    g_log.open("C:\\larphop\\prescan.log", std::ios::app);
    if (g_cancel.load()) {
        say("stopped");
        g_log.close();
        return 2;
    }
    if (scan != 0) {
        say("the game files could not be read");
        g_log.close();
        return 1;
    }

    wchar_t self[MAX_PATH]{};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    const fs::path folder = fs::path(self).parent_path();
    fs::path dll = folder / "larphop.dll";
    if (!fs::exists(dll))
        dll = folder / "Chadware2SkinChanger.dll";
    if (!fs::exists(dll)) {
        set_stage(9);
        say(std::string("module not next to the app: ") + (folder / "larphop.dll").string());
        g_log.close();
        return 1;
    }

    if (launch_game && find_pid() == 0) {
        set_stage(4);
        say("opening the game");
        ShellExecuteW(nullptr, L"open", L"steam://rungameid/730", nullptr, nullptr, SW_SHOWNORMAL);
    }

    set_stage(5);
    say("waiting for the game");
    DWORD pid = 0;
    for (int i = 0; i < 90 && !g_cancel.load() && !(pid = find_pid()); ++i)
        Sleep(2000);
    if (!pid) {
        set_stage(g_cancel.load() ? 10 : 8);
        say(g_cancel.load() ? "stopped" : "the game did not open");
        g_log.close();
        return 2;
    }
    say("game pid " + std::to_string(pid));
    set_stage(6);
    say("waiting until the game is ready");
    bool mapped = false;
    for (int i = 0; i < 60 && !g_cancel.load() && !(mapped = process_has_module(pid, L"client.dll")); ++i)
        Sleep(2000);
    if (!mapped) {
        set_stage(10);
        say(g_cancel.load() ? "stopped" : "the game was not ready");
        g_log.close();
        return 2;
    }
    say("game is ready, connecting");
    const bool ok = inject(pid, dll);
    set_stage(ok ? 7 : 10);
    g_log.close();
    return ok ? 0 : 3;
}
