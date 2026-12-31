// The Mac's audio for the sound process in the Linux of its virtual machine: a connection to the machine's process on the Mac
// (macos/host/sound.c), which has CoreAudio. macos/protocol.h says what goes over it.
#include <errno.h>
#include <stdio.h>
#include <sys/socket.h>
#include <unistd.h>

#include <linux/vm_sockets.h>  // needs sys/socket.h before it

#include <algorithm>
#include <atomic>
#include <thread>

#include "../../macos/protocol.h"
#include "device.hpp"

namespace {

using namespace sound;

bool all(int fd, void* p, size_t n, bool out) {
    for (auto* b = static_cast<char*>(p); n;) {
        const ssize_t k = out ? send(fd, b, n, MSG_NOSIGNAL) : recv(fd, b, n, 0);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) return false;
        b += k, n -= static_cast<size_t>(k);
    }
    return true;
}

struct Open : Device {
    int fd;
    std::atomic<bool> ends{false};
    std::thread thread;

    Open(int fd, bool recording) : fd(fd), thread([this, recording] {
        recording ? records() : plays();
        if (!ends) broke();
    }) {}
    ~Open() override {
        ends = true;
        shutdown(fd, SHUT_RDWR);
        thread.join();
        close(fd);
    }
    void plays() {
        Frame period[kPeriod];
        for (uint32_t n; all(fd, &n, sizeof n, false) && n <= kPeriod;) {
            mix(period, n);
            ticked();
            if (!all(fd, period, n * sizeof(Frame), true)) return;
        }
    }
    void records() {
        float period[kPeriod];
        for (uint32_t n; all(fd, &n, sizeof n, false) && n <= kPeriod && all(fd, period, n * sizeof(float), false);) {
            record(period, n);
            ticked();
        }
    }
};

}  // namespace

std::unique_ptr<Device> open_device(bool recording) {
    const int fd = socket(AF_VSOCK, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_vm a{};
    a.svm_family = AF_VSOCK, a.svm_cid = VMADDR_CID_HOST, a.svm_port = PNT_SOUND_PORT;
    uint32_t what = recording, latency = 0;
    if (fd < 0 || connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || !all(fd, &what, sizeof what, true) || !all(fd, &latency, sizeof latency, false)) {
        fprintf(stderr, "[sound] the Mac has no %s for this\n", recording ? "microphone" : "speaker");
        if (fd >= 0) close(fd);
        return nullptr;
    }
    if (!recording) g_shared->latency = latency + kPeriod;
    return std::make_unique<Open>(fd, recording);
}

int main() { return sound_main(); }
