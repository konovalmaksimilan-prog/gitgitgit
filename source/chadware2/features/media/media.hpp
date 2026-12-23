#pragma once
// The media player: what Windows says is playing (Spotify, a browser, the system player), read through the
// WinRT media session manager on its own helper thread, plus the commands the buttons send. The render thread
// never waits on it.
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ui::media {

enum class Repeat { None, Track, List };

struct Info {
    bool session = false;
    std::string title, artist;
    std::string app;
    bool playing = false;
    double position = 0.0;
    double duration = 0.0;
    unsigned long long at_ms = 0;
    bool can_toggle = false, can_prev = false, can_next = false, can_seek = false, can_shuffle = false, can_repeat = false;
    bool shuffle = false;
    Repeat repeat = Repeat::None;
    std::string cover;
    // JPEG/PNG bytes of the track thumbnail. Shared, so a frame that does not change the picture does not copy them.
    std::shared_ptr<const std::vector<std::uint8_t>> picture;
    std::uint64_t picture_hash = 0;
    // Volume of the source app's WASAPI sessions, 0..1. can_volume is false when none matched;
    // that is not the same as a real zero.
    bool can_volume = false;
    float volume = 1.f;
    bool muted = false;
};

enum class Command { TogglePlay, Previous, Next, Shuffle, Repeat, Seek, Volume };

// One Windows media session the user can switch the player to. `id` is the app id Windows gives;
// `title` and `artist` are whatever that session is playing.
struct Source {
    std::string id;
    std::string title;
    std::string artist;
};

void request();
Info snapshot();
std::vector<Source> sources();
std::string chosen_source();
void choose_source(const std::string& id);
void command(Command c, double seconds = 0.0);
double position_now(const Info& info, unsigned long long now_ms);
std::string clock_text(double seconds);
void shutdown();
void set_for_tests(const Info& info);

} // namespace ui::media
