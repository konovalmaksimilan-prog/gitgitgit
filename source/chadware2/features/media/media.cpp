#include "media.hpp"

#include <Windows.h>
#undef WIN32_LEAN_AND_MEAN

#include <cstdarg>
#include <cstdio>

static void mlog(const char* level, const char* fmt, ...) {
    char msg[640];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    CreateDirectoryA("C:\\larphop", nullptr);
    FILE* f = nullptr;
    if (fopen_s(&f, "C:\\larphop\\media.log", "a") != 0 || !f)
        return;
    fprintf(f, "[%s] %s\n", level, msg);
    fclose(f);
}
#define LOGI(...) mlog("INFO", __VA_ARGS__)
#define LOGW(...) mlog("WARN", __VA_ARGS__)


#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>

#include <mmdeviceapi.h>
#include <audiopolicy.h>
#include <TlHelp32.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_set>
#include <vector>

#pragma comment(lib, "windowsapp.lib")
#pragma comment(lib, "ole32.lib")

namespace ui::media {
namespace {

namespace wf = winrt::Windows::Foundation;
namespace wm = winrt::Windows::Media;
namespace wss = winrt::Windows::Storage::Streams;
using winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSession;
using winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionManager;
using winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionPlaybackStatus;

constexpr unsigned long long kWantedMs = 1500; // the player counts as on screen this long after it was last drawn
constexpr unsigned long long kHoldMs = 700;    // a button's effect is shown at once and kept this long, while the app catches up
constexpr unsigned kCallMs = 2000;             // the longest any call to the app may take

struct Queued {
    Command what;
    double seconds = 0.0; // Seek: where to
    bool flag = false;    // Shuffle: on or off
    Repeat repeat = Repeat::None;
};

std::mutex g_m;
std::condition_variable g_cv;
std::thread g_thread;
bool g_stop = false;
bool g_test = false;
Info g_info;                       // what the player shows (under g_m)
std::deque<Queued> g_cmds;         // the buttons pressed, for the helper (under g_m)
unsigned long long g_hold_until = 0; // (under g_m)
std::atomic<unsigned long long> g_wanted_at{0};
std::atomic<int> g_user_repeat{-1};
unsigned long long g_repeat_arm = 0;
std::vector<Source> g_sources;
std::string g_choice;

double seconds_of(wf::TimeSpan t) { return static_cast<double>(t.count()) / 1e7; }

std::string pretty_id(const std::string& id) {
    std::string name = id;
    const auto bang = name.find('!');
    if (bang != std::string::npos)
        name.resize(bang);
    const auto slash = name.find_last_of("\\/");
    if (slash != std::string::npos)
        name.erase(0, slash + 1);
    if (name.size() > 4) {
        const std::string tail = name.substr(name.size() - 4);
        if (tail == ".exe" || tail == ".EXE")
            name.resize(name.size() - 4);
    }
    return name.empty() ? id : name;
}

// An async call to the app, waited for at most kCallMs (the app may hang): false when it did not finish (it is then cancelled).
template <typename Op>
bool finished(Op const& op) {
    if (op.wait_for(std::chrono::milliseconds(kCallMs)) == wf::AsyncStatus::Completed)
        return true;
    try {
        op.Cancel();
    } catch (...) {
    }
    return false;
}

std::vector<uint8_t> read_cover(wss::IRandomAccessStreamReference const& ref) {
    std::vector<uint8_t> out;
    if (!ref)
        return out;
    auto open = ref.OpenReadAsync();
    if (!finished(open))
        return out;
    const auto stream = open.GetResults();
    const uint64_t size = stream.Size();
    if (size == 0 || size > 8u * 1024u * 1024u)
        return out;
    wss::DataReader reader(stream);
    auto load = reader.LoadAsync(static_cast<uint32_t>(size));
    if (!finished(load))
        return out;
    out.resize(load.GetResults());
    reader.ReadBytes(out);
    return out;
}

uint64_t fnv1a(const std::vector<uint8_t>& b) {
    uint64_t h = 1469598103934665603ull;
    for (const uint8_t c : b)
        h = (h ^ c) * 1099511628211ull;
    return h;
}

void warn_once(const char* what, int32_t code) {
    static std::string last;
    char line[160];
    std::snprintf(line, sizeof(line), "media: %s failed (0x%08X)", what, static_cast<unsigned>(code));
    if (last != line)
        LOGW("%s", line);
    last = line;
}

void lower_wide(std::wstring& text) {
    for (wchar_t& c : text) {
        if (c >= L'A' && c <= L'Z')
            c = static_cast<wchar_t>(c - L'A' + L'a');
    }
}

std::wstring widen_bytes(const std::string& text) {
    std::wstring out;
    out.reserve(text.size());
    for (unsigned char c : text)
        out.push_back(static_cast<wchar_t>(c));
    return out;
}

std::wstring file_stem(std::wstring path) {
    const auto slash = path.find_last_of(L"\\/");
    if (slash != std::wstring::npos)
        path.erase(0, slash + 1);
    lower_wide(path);
    if (path.size() > 4 && path.compare(path.size() - 4, 4, L".exe") == 0)
        path.resize(path.size() - 4);
    return path;
}

bool contains_token(const std::wstring& haystack, const std::wstring& needle) {
    return needle.size() >= 3 && haystack.find(needle) != std::wstring::npos;
}

// GSMTC has no volume. The slider drives the source app's render sessions on the default endpoint.
bool session_belongs_to_app(const std::string& aumid, const std::wstring& imagePath, const std::wstring& displayName) {
    if (aumid.size() < 2)
        return false;
    std::wstring id = widen_bytes(aumid);
    lower_wide(id);
    std::wstring path = imagePath;
    lower_wide(path);
    const std::wstring stem = file_stem(imagePath);
    const std::wstring idStem = file_stem(id);
    std::wstring shown = displayName;
    lower_wide(shown);

    if (idStem.size() >= 3 && path.find(idStem) != std::wstring::npos)
        return true;
    if (contains_token(id, stem) || contains_token(stem, id))
        return true;
    if (contains_token(shown, stem) || contains_token(id, shown) || contains_token(shown, id))
        return true;
    if (idStem.size() >= 3 && (contains_token(shown, idStem) || contains_token(idStem, shown)))
        return true;
    if ((stem == L"msedge" || idStem == L"msedge") && (id.find(L"edge") != std::wstring::npos || path.find(L"msedge") != std::wstring::npos))
        return true;
    if ((stem == L"firefox" || idStem == L"firefox") && (id.find(L"firefox") != std::wstring::npos || id.find(L"308046") != std::wstring::npos || path.find(L"firefox") != std::wstring::npos))
        return true;
    return false;
}

std::wstring image_of(DWORD pid) {
    if (pid == 0)
        return {};
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return {};
    wchar_t buf[MAX_PATH]{};
    DWORD count = MAX_PATH;
    std::wstring out;
    if (QueryFullProcessImageNameW(process, 0, buf, &count))
        out.assign(buf, count);
    CloseHandle(process);
    return out;
}

template <typename Fn>
int for_each_on_role(const std::string& aumid, const std::unordered_set<DWORD>& named, ERole role, Fn fn) {
    IMMDeviceEnumerator* enumerator = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator))) || !enumerator)
        return 0;
    IMMDevice* device = nullptr;
    HRESULT hr = enumerator->GetDefaultAudioEndpoint(eRender, role, &device);
    enumerator->Release();
    if (FAILED(hr) || !device)
        return 0;
    IAudioSessionManager2* manager = nullptr;
    hr = device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&manager));
    device->Release();
    if (FAILED(hr) || !manager)
        return 0;
    IAudioSessionEnumerator* sessions = nullptr;
    hr = manager->GetSessionEnumerator(&sessions);
    manager->Release();
    if (FAILED(hr) || !sessions)
        return 0;

    int count = 0;
    sessions->GetCount(&count);
    if (count < 0)
        count = 0;
    if (count > 128)
        count = 128;

    int matched = 0;
    for (int i = 0; i < count; ++i) {
        IAudioSessionControl* control = nullptr;
        if (FAILED(sessions->GetSession(i, &control)) || !control)
            continue;

        DWORD pid = 0;
        std::wstring identifier;
        IAudioSessionControl2* control2 = nullptr;
        if (SUCCEEDED(control->QueryInterface(__uuidof(IAudioSessionControl2), reinterpret_cast<void**>(&control2))) && control2) {
            control2->GetProcessId(&pid);
            LPWSTR sid = nullptr;
            if (SUCCEEDED(control2->GetSessionIdentifier(&sid)) && sid) {
                identifier.assign(sid);
                CoTaskMemFree(sid);
            }
            control2->Release();
        }

        std::wstring display;
        LPWSTR displayRaw = nullptr;
        if (SUCCEEDED(control->GetDisplayName(&displayRaw)) && displayRaw) {
            display.assign(displayRaw);
            CoTaskMemFree(displayRaw);
        }

        const bool match = (pid != 0 && named.contains(pid))
            || session_belongs_to_app(aumid, image_of(pid), display)
            || session_belongs_to_app(aumid, identifier, display);
        if (match) {
            ISimpleAudioVolume* volume = nullptr;
            if (SUCCEEDED(control->QueryInterface(__uuidof(ISimpleAudioVolume), reinterpret_cast<void**>(&volume))) && volume) {
                fn(volume);
                volume->Release();
                ++matched;
            }
        }
        control->Release();
    }
    sessions->Release();
    return matched;
}

template <typename Fn>
void for_each_app_session(const std::string& aumid, Fn fn) {
    std::unordered_set<DWORD> named;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        if (Process32FirstW(snap, &entry)) {
            do {
                if (session_belongs_to_app(aumid, entry.szExeFile, L""))
                    named.insert(entry.th32ProcessID);
            } while (Process32NextW(snap, &entry));
        }
        CloseHandle(snap);
    }

    if (for_each_on_role(aumid, named, eMultimedia, fn) == 0)
        for_each_on_role(aumid, named, eConsole, fn);
}

struct AppVolume {
    bool found = false;
    float level = 1.f;
    bool muted = false;
};

AppVolume read_app_volume(const std::string& aumid) {
    AppVolume out;
    float sum = 0.f;
    int matched = 0;
    bool allMuted = true;
    for_each_app_session(aumid, [&](ISimpleAudioVolume* volume) {
        float level = 1.f;
        BOOL mute = FALSE;
        if (FAILED(volume->GetMasterVolume(&level)))
            return;
        volume->GetMute(&mute);
        sum += level;
        allMuted = allMuted && mute == TRUE;
        ++matched;
    });
    if (matched > 0) {
        out.found = true;
        out.level = sum / static_cast<float>(matched);
        out.muted = allMuted;
    }
    return out;
}

void write_app_volume(const std::string& aumid, float level) {
    level = std::clamp(level, 0.f, 1.f);
    for_each_app_session(aumid, [&](ISimpleAudioVolume* volume) {
        volume->SetMasterVolume(level, nullptr);
        volume->SetMute(level <= 0.001f ? TRUE : FALSE, nullptr);
    });
}

// ---- the helper thread ---------------------------------------------------------------------------------------------------------------
struct Helper {
    GlobalSystemMediaTransportControlsSessionManager manager{nullptr};
    unsigned long long next_manager = 0;
    std::string app_logged;
    // the cover: the track it belongs to, its picture name and bytes' hash; read again a little later (some apps hand the old one first)
    std::string track;
    std::shared_ptr<const std::vector<uint8_t>> picture;
    uint64_t picture_hash = 0;
    bool cover_of_track = false;
    int cover_reads_left = 0;
    unsigned long long next_cover = 0;
    int cover_count = 0;
    int ticks = 0;
    std::string title, artist; // the last media properties read
    struct CachedTitle {
        std::string id;
        std::string title;
        std::string artist;
        unsigned long long until = 0;
    };
    std::vector<CachedTitle> titles;
    unsigned long long next_sources = 0;
    int source_cursor = 0;

    void remember_title(const std::string& id, const std::string& trackTitle, const std::string& trackArtist, unsigned long long now) {
        if (id.empty())
            return;
        for (CachedTitle& cached : titles) {
            if (cached.id != id)
                continue;
            cached.title = trackTitle;
            cached.artist = trackArtist;
            cached.until = now + 5000;
            return;
        }
        titles.push_back(CachedTitle{ id, trackTitle, trackArtist, now + 5000 });
    }

    void refresh_sources(unsigned long long now) {
        if (!manager || now < next_sources)
            return;
        next_sources = now + 700;
        std::vector<GlobalSystemMediaTransportControlsSession> all;
        {
            const auto sessions = manager.GetSessions();
            const uint32_t count = sessions.Size();
            all.reserve(count);
            for (uint32_t i = 0; i < count; ++i)
                all.push_back(sessions.GetAt(i));
        }
        if (!all.empty()) {
            const int index = source_cursor % static_cast<int>(all.size());
            source_cursor = index + 1;
            auto const& session = all[static_cast<std::size_t>(index)];
            const std::string id = winrt::to_string(session.SourceAppUserModelId());
            bool fresh = true;
            for (const CachedTitle& cached : titles) {
                if (cached.id == id && now < cached.until)
                    fresh = false;
            }
            if (fresh) {
                try {
                    auto op = session.TryGetMediaPropertiesAsync();
                    if (finished(op)) {
                        const auto props = op.GetResults();
                        std::string trackTitle;
                        std::string trackArtist;
                        if (props) {
                            trackTitle = winrt::to_string(props.Title());
                            trackArtist = winrt::to_string(props.Artist());
                        }
                        remember_title(id, trackTitle, trackArtist, now);
                    }
                } catch (...) {
                }
            }
        }
        std::vector<Source> fresh;
        fresh.reserve(all.size());
        for (auto const& session : all) {
            Source row;
            row.id = winrt::to_string(session.SourceAppUserModelId());
            for (const CachedTitle& cached : titles) {
                if (cached.id != row.id)
                    continue;
                row.title = cached.title;
                row.artist = cached.artist;
                break;
            }
            if (row.title.empty())
                row.title = pretty_id(row.id);
            fresh.push_back(std::move(row));
        }
        titles.erase(std::remove_if(titles.begin(), titles.end(), [&](const CachedTitle& cached) {
            for (const Source& row : fresh)
                if (row.id == cached.id)
                    return false;
            return true;
        }), titles.end());
        std::lock_guard<std::mutex> lock(g_m);
        g_sources = std::move(fresh);
    }

    GlobalSystemMediaTransportControlsSession pick_session(const std::string& choice) {
        GlobalSystemMediaTransportControlsSession found{ nullptr };
        if (!manager)
            return found;
        if (!choice.empty()) {
            const auto sessions = manager.GetSessions();
            const uint32_t count = sessions.Size();
            for (uint32_t i = 0; i < count; ++i) {
                const auto session = sessions.GetAt(i);
                if (winrt::to_string(session.SourceAppUserModelId()) == choice) {
                    found = session;
                    return found;
                }
            }
        }
        return manager.GetCurrentSession();
    }

    void run_command(GlobalSystemMediaTransportControlsSession const& s, const Queued& q) {
        switch (q.what) {
        case Command::TogglePlay: finished(s.TryTogglePlayPauseAsync()); break;
        case Command::Previous: finished(s.TrySkipPreviousAsync()); break;
        case Command::Next: finished(s.TrySkipNextAsync()); break;
        case Command::Shuffle: finished(s.TryChangeShuffleActiveAsync(q.flag)); break;
        case Command::Repeat: {
            const wm::MediaPlaybackAutoRepeatMode m = q.repeat == Repeat::Track  ? wm::MediaPlaybackAutoRepeatMode::Track
                                                      : q.repeat == Repeat::List ? wm::MediaPlaybackAutoRepeatMode::List
                                                                                 : wm::MediaPlaybackAutoRepeatMode::None;
            finished(s.TryChangeAutoRepeatModeAsync(m));
            break;
        }
        case Command::Seek: {
            const double start = seconds_of(s.GetTimelineProperties().StartTime());
            finished(s.TryChangePlaybackPositionAsync(static_cast<int64_t>((start + q.seconds) * 1e7)));
            break;
        }
        case Command::Volume:
            write_app_volume(winrt::to_string(s.SourceAppUserModelId()), static_cast<float>(q.seconds));
            break;
        }
    }

    void read_cover_of(GlobalSystemMediaTransportControlsSession const& s, unsigned long long now) {
        auto op = s.TryGetMediaPropertiesAsync();
        if (!finished(op))
            return;
        const auto props = op.GetResults();
        if (!props)
            return;
        title = winrt::to_string(props.Title());
        artist = winrt::to_string(props.Artist());
        const std::string key = title + '\x1f' + artist;
        if (key != track) { // another track: its cover now, and twice more a little later
            track = key;
            cover_of_track = false;
            cover_reads_left = 3;
            next_cover = now;
        }
        if (cover_reads_left <= 0 || now < next_cover)
            return;
        --cover_reads_left;
        next_cover = now + (cover_reads_left == 2 ? 1500 : 3000);
        std::vector<uint8_t> bytes = read_cover(props.Thumbnail());
        if (bytes.empty()) {
            if (cover_reads_left == 0 && !cover_of_track && picture) {
                picture.reset();
                picture_hash = 0;
            }
            return;
        }
        cover_of_track = true;
        const uint64_t h = fnv1a(bytes);
        if (h == picture_hash)
            return;
        picture = std::make_shared<const std::vector<uint8_t>>(std::move(bytes));
        picture_hash = h;
    }

    void read(GlobalSystemMediaTransportControlsSession const& s, Info& out, unsigned long long now) {
        out.session = true;
        out.app = winrt::to_string(s.SourceAppUserModelId());
        if (out.app != app_logged) {
            LOGI("media: reading what %s plays", out.app.c_str());
            app_logged = out.app;
            title.clear();
            artist.clear();
            track.clear();
            cover_of_track = false;
            cover_reads_left = 3;
            next_cover = now;
        }
        const auto pb = s.GetPlaybackInfo();
        out.playing = pb.PlaybackStatus() == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing;
        const auto c = pb.Controls();
        out.can_toggle = c.IsPlayPauseToggleEnabled() || c.IsPlayEnabled() || c.IsPauseEnabled();
        out.can_prev = c.IsPreviousEnabled();
        out.can_next = c.IsNextEnabled();
        out.can_seek = c.IsPlaybackPositionEnabled();
        out.can_shuffle = c.IsShuffleEnabled();
        out.can_repeat = c.IsRepeatEnabled();
        if (const auto sh = pb.IsShuffleActive())
            out.shuffle = sh.Value();
        if (const auto rp = pb.AutoRepeatMode())
            out.repeat = rp.Value() == wm::MediaPlaybackAutoRepeatMode::Track  ? Repeat::Track
                         : rp.Value() == wm::MediaPlaybackAutoRepeatMode::List ? Repeat::List
                                                                               : Repeat::None;
        const auto tl = s.GetTimelineProperties();
        const double start = seconds_of(tl.StartTime());
        out.duration = std::max(seconds_of(tl.EndTime()) - start, 0.0);
        double pos = seconds_of(tl.Position()) - start;
        // the position is as of the time the app last said it: while playing, the time since then is added (when that time is sane)
        if (out.playing) {
            const double age = seconds_of(winrt::clock::now() - tl.LastUpdatedTime());
            if (age > 0.0 && age < 6.0 * 3600.0)
                pos += age;
        }
        out.position = std::max(pos, 0.0);
        out.at_ms = now;
        if (ticks++ % 2 == 0) // the title and the cover: twice a second is plenty
            read_cover_of(s, now);
        out.title = title;
        out.artist = artist;
        out.picture = picture;
        out.picture_hash = picture_hash;
        out.cover.clear();
        remember_title(out.app, title, artist, now);
        {
            std::lock_guard<std::mutex> lock(g_m);
            for (Source& src : g_sources) {
                if (src.id != out.app)
                    continue;
                if (!title.empty())
                    src.title = title;
                src.artist = artist;
            }
        }
        const int wish = g_user_repeat.load(std::memory_order_acquire);
        if (wish >= 0)
            out.repeat = static_cast<Repeat>(wish);
        const AppVolume appVolume = read_app_volume(out.app);
        out.can_volume = appVolume.found;
        if (appVolume.found) {
            out.volume = appVolume.level;
            out.muted = appVolume.muted;
        }
    }

    void publish(const Info& info, unsigned long long now) {
        std::lock_guard<std::mutex> l(g_m);
        if (now < g_hold_until) { // a button was just pressed: what it did stays shown until the app has caught up
            Info held = info;
            held.playing = g_info.playing;
            held.shuffle = g_info.shuffle;
            held.repeat = g_info.repeat;
            held.position = g_info.position;
            held.at_ms = g_info.at_ms;
            held.volume = g_info.volume;
            held.muted = g_info.muted;
            held.can_volume = g_info.can_volume;
            g_info = held;
        } else {
            g_info = info;
        }
    }

    void run() {
        for (;;) {
            std::deque<Queued> cmds;
            {
                std::unique_lock<std::mutex> l(g_m);
                g_cv.wait_for(l, std::chrono::milliseconds(250), [] { return g_stop || !g_cmds.empty(); });
                if (g_stop)
                    return;
                cmds.swap(g_cmds);
            }
            const unsigned long long now = GetTickCount64();
            if (cmds.empty() && now - g_wanted_at.load() > kWantedMs)
                continue; // not on screen: nothing is read
            if (!manager) {
                if (now < next_manager)
                    continue;
                next_manager = now + 10000;
                try {
                    auto op = GlobalSystemMediaTransportControlsSessionManager::RequestAsync();
                    if (finished(op))
                        manager = op.GetResults();
                } catch (winrt::hresult_error const& e) {
                    warn_once("opening Windows' media controls", e.code());
                } catch (...) {
                }
                if (!manager)
                    continue;
                LOGI("media: Windows' media controls open");
            }
            try {
                std::string choice;
                {
                    std::lock_guard<std::mutex> lock(g_m);
                    choice = g_choice;
                }
                refresh_sources(GetTickCount64());
                const auto s = pick_session(choice);
                for (const Queued& q : cmds)
                    if (s)
                        run_command(s, q);
                Info info;
                if (s)
                    read(s, info, GetTickCount64());
                const int wish = g_user_repeat.load(std::memory_order_acquire);
                if (s && wish > 0 && info.duration > 1.5 && info.position >= info.duration - 0.40)
                {
                    const unsigned long long armed = GetTickCount64();
                    if (armed - g_repeat_arm > 900)
                    {
                        g_repeat_arm = armed;
                        const double start = seconds_of(s.GetTimelineProperties().StartTime());
                        if (wish == static_cast<int>(Repeat::Track) || !info.can_next)
                        {
                            finished(s.TryChangePlaybackPositionAsync(static_cast<int64_t>(start * 1e7)));
                            info.position = 0.0;
                            info.at_ms = armed;
                        }
                        else
                            finished(s.TrySkipNextAsync());
                    }
                }
                publish(info, GetTickCount64());
            } catch (winrt::hresult_error const& e) {
                warn_once("reading what plays", e.code());
            } catch (...) {
            }
        }
    }
};

void helper_main() {
    SetThreadDescription(GetCurrentThread(), L"larphop media");
    bool apartment = false;
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        apartment = true;
    } catch (...) {
    }
    {
        Helper h;
        h.run();
    } // every WinRT object goes before the apartment does
    winrt::clear_factory_cache();
    if (apartment)
        winrt::uninit_apartment();
}

Repeat next_repeat(Repeat r) { return r == Repeat::None ? Repeat::List : (r == Repeat::List ? Repeat::Track : Repeat::None); }

} // namespace

void request() {
    g_wanted_at = GetTickCount64();
    std::lock_guard<std::mutex> l(g_m);
    if (!g_test && !g_thread.joinable()) {
        g_stop = false;
        g_thread = std::thread(helper_main);
    }
}

Info snapshot() {
    std::lock_guard<std::mutex> l(g_m);
    return g_info;
}

std::vector<Source> sources() {
    std::lock_guard<std::mutex> l(g_m);
    return g_sources;
}

std::string chosen_source() {
    std::lock_guard<std::mutex> l(g_m);
    return g_choice;
}

void choose_source(const std::string& id) {
    std::lock_guard<std::mutex> l(g_m);
    g_choice = id;
    g_cv.notify_one();
}

void command(Command c, double seconds) {
    const unsigned long long now = GetTickCount64();
    std::lock_guard<std::mutex> l(g_m);
    Info& i = g_info;
    if (!i.session)
        return;
    Queued q{c, seconds};
    // shown at once (the helper's next read would only say so a moment later)
    switch (c) {
    case Command::TogglePlay:
        i.position = position_now(i, now);
        i.at_ms = now;
        i.playing = !i.playing;
        break;
    case Command::Seek:
        i.position = std::max(seconds, 0.0);
        i.at_ms = now;
        break;
    case Command::Shuffle: i.shuffle = q.flag = !i.shuffle; break;
    case Command::Repeat: {
        const Repeat next = next_repeat(i.repeat);
        i.repeat = q.repeat = next;
        g_user_repeat.store(static_cast<int>(next), std::memory_order_release);
        break;
    }
    case Command::Previous:
    case Command::Next: break;
    case Command::Volume:
        i.volume = std::clamp(static_cast<float>(seconds), 0.f, 1.f);
        i.muted = i.volume <= 0.001f;
        i.can_volume = true;
        break;
    }
    g_hold_until = now + kHoldMs;
    if (g_test)
        return;
    g_cmds.push_back(q);
    g_cv.notify_one();
}

double position_now(const Info& info, unsigned long long now_ms) {
    double p = info.position;
    if (info.playing && now_ms > info.at_ms)
        p += static_cast<double>(now_ms - info.at_ms) / 1000.0;
    if (info.duration > 0.0 && p > info.duration)
        p = info.duration;
    return p < 0.0 ? 0.0 : p;
}

std::string clock_text(double seconds) {
    const long long t = seconds > 0.0 ? static_cast<long long>(seconds) : 0;
    char buf[24];
    if (t >= 3600)
        std::snprintf(buf, sizeof(buf), "%lld:%02lld:%02lld", t / 3600, (t / 60) % 60, t % 60);
    else
        std::snprintf(buf, sizeof(buf), "%lld:%02lld", t / 60, t % 60);
    return buf;
}

void shutdown() {
    {
        std::lock_guard<std::mutex> l(g_m);
        g_stop = true;
        g_cmds.clear();
    }
    g_cv.notify_all();
    if (g_thread.joinable())
        g_thread.join();
    std::lock_guard<std::mutex> l(g_m);
    g_info = {};
}

void set_for_tests(const Info& info) {
    std::lock_guard<std::mutex> l(g_m);
    g_test = true;
    g_info = info;
}

} // namespace ui::media
