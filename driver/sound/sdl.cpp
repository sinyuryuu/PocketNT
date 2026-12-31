// The audio of Linux for the sound process: PipeWire, PulseAudio or ALSA, whichever SDL finds. Part of linux/desktop's program,
// which is this one under the name pntsound.
#include <SDL3/SDL.h>

#include <algorithm>

#include "device.hpp"

namespace {

using namespace sound;

void SDLCALL plays(void*, SDL_AudioStream* s, int more, int) {
    Frame period[kPeriod];
    for (int left = more / static_cast<int>(sizeof(Frame)); left > 0;) {
        const int n = std::min<int>(left, kPeriod);
        mix(period, static_cast<uint32_t>(n));
        SDL_PutAudioStreamData(s, period, n * static_cast<int>(sizeof(Frame)));
        left -= n;
    }
    ticked();
}

void SDLCALL records(void*, SDL_AudioStream* s, int, int) {
    float period[kPeriod];
    for (int n; (n = SDL_GetAudioStreamData(s, period, sizeof period)) > 0;) record(period, static_cast<uint32_t>(n) / sizeof(float));
    ticked();
}

struct Open : Device {
    SDL_AudioStream* s;
    explicit Open(SDL_AudioStream* s) : s(s) {}
    ~Open() override { SDL_DestroyAudioStream(s); }
};

}  // namespace

std::unique_ptr<Device> open_device(bool recording) {
    static const bool ready = [] {
        SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
        SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "480");
        SDL_SetHint(SDL_HINT_AUDIO_DEVICE_STREAM_NAME, "Windows");
        SDL_SetAppMetadata("PocketNT", nullptr, "com.pocketnt.linux");
        return true;
    }();
    (void)ready;
    // An audio service that was not there may have come: nothing is kept of a try that failed.
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) return SDL_Log("[sound] %s", SDL_GetError()), nullptr;
    const SDL_AudioSpec spec{SDL_AUDIO_F32, recording ? 1 : 2, static_cast<int>(kRate)};
    SDL_AudioStream* s = SDL_OpenAudioDeviceStream(recording ? SDL_AUDIO_DEVICE_DEFAULT_RECORDING : SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, recording ? records : plays, nullptr);
    if (!s) {
        SDL_Log("[sound] %s: %s", recording ? "microphone" : "speaker", SDL_GetError());
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return nullptr;
    }
    if (!recording) {
        SDL_AudioSpec there;
        int frames = 0;
        SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(s), &there, &frames);
        g_shared->latency = static_cast<uint32_t>(std::max(frames, 0)) * 2 + kPeriod;
    }
    SDL_ResumeAudioStreamDevice(s);
    return std::make_unique<Open>(s);
}
