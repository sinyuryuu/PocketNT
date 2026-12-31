// Android's audio for the sound process.
#include <aaudio/AAudio.h>
#include <stdio.h>

#include <algorithm>

#include "device.hpp"

namespace {

using namespace sound;

aaudio_data_callback_result_t play_callback(AAudioStream*, void*, void* data, int32_t n) {
    mix(static_cast<Frame*>(data), static_cast<uint32_t>(n));
    ticked();
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

aaudio_data_callback_result_t record_callback(AAudioStream*, void*, void* data, int32_t n) {
    record(static_cast<const float*>(data), static_cast<uint32_t>(n));
    ticked();
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

void error_callback(AAudioStream*, void*, aaudio_result_t) { broke(); }  // headphones came or went

AAudioStream* try_stream(bool recording, bool low_latency) {
    AAudioStreamBuilder* b = nullptr;
    if (AAudio_createStreamBuilder(&b) != AAUDIO_OK) return nullptr;
    AAudioStreamBuilder_setDirection(b, recording ? AAUDIO_DIRECTION_INPUT : AAUDIO_DIRECTION_OUTPUT);
    AAudioStreamBuilder_setSampleRate(b, kRate);
    AAudioStreamBuilder_setChannelCount(b, recording ? 1 : 2);
    AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_FLOAT);
    AAudioStreamBuilder_setSharingMode(b, AAUDIO_SHARING_MODE_SHARED);
    if (low_latency) AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setFramesPerDataCallback(b, kPeriod);
    AAudioStreamBuilder_setDataCallback(b, recording ? record_callback : play_callback, nullptr);
    AAudioStreamBuilder_setErrorCallback(b, error_callback, nullptr);
    if (!recording) {
        AAudioStreamBuilder_setUsage(b, AAUDIO_USAGE_MEDIA);
        AAudioStreamBuilder_setContentType(b, AAUDIO_CONTENT_TYPE_MUSIC);
    }
    AAudioStream* s = nullptr;
    aaudio_result_t r = AAudioStreamBuilder_openStream(b, &s);
    AAudioStreamBuilder_delete(b);
    const char* stage = r == AAUDIO_OK ? "start" : "open";
    if (r == AAUDIO_OK) r = AAudioStream_requestStart(s);
    if (r != AAUDIO_OK) {
        fprintf(stderr, "[sound] %s %s (%s): %s\n", stage, recording ? "microphone" : "speaker",
                low_latency ? "low latency" : "default", AAudio_convertResultToText(r));
        if (s) AAudioStream_close(s);
        return nullptr;
    }
    if (!recording) {
        AAudioStream_setBufferSizeInFrames(s, std::max(AAudioStream_getFramesPerBurst(s) * 3, static_cast<int32_t>(kPeriod * 3)));
        g_shared->latency = AAudioStream_getBufferSizeInFrames(s) + kPeriod;
    }
    return s;
}

struct Open : Device {
    AAudioStream* s;
    explicit Open(AAudioStream* s) : s(s) {}
    ~Open() override {
        AAudioStream_requestStop(s);
        AAudioStream_close(s);
    }
};

}  // namespace

std::unique_ptr<Device> open_device(bool recording) {
    // Keep the mixer's sample format and callback period when the fast path is unavailable.
    for (bool low_latency : {true, false})
        if (AAudioStream* s = try_stream(recording, low_latency)) return std::make_unique<Open>(s);
    return nullptr;
}

int main() { return sound_main(); }
