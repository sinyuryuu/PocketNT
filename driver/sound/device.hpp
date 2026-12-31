// What the sound process (main.cpp) has from the system: a speaker or a microphone, open as long as it exists.
#pragma once
#include <memory>

#include "../common/sound.hpp"

extern sound::Shared* g_shared;

// From the threads of a device, which decides when: a period at a time where it can.
void mix(sound::Frame* out, uint32_t n);       // the next `n` frames of everything that plays
void record(const float* mono, uint32_t n);    // `n` recorded frames for everybody who records; null: silence
void ticked();                                 // after either: wakes who waits for a place in a ring
void broke();                                  // the device is gone: it is opened anew

struct Device {
    virtual ~Device() = default;
};
std::unique_ptr<Device> open_device(bool recording);  // null: there is none, or it may not be used

int sound_main();
