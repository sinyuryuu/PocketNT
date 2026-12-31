// The speaker and the microphone of the Mac for the programs in the machine: driver/sound/vsock.cpp is the other side.
#include <AudioToolbox/AudioToolbox.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "../protocol.h"
#include "client.h"
#include "machine.h"

enum { PERIOD = 480, BUFFERS = 4 };  // 10 ms each, so many of them on their way

struct stream {
    int fd;
    AudioQueueRef queue;
    dispatch_semaphore_t broken;
};

// Fetches what is played next. Without the other side there is silence until the end.
static void plays(void* p, AudioQueueRef q, AudioQueueBufferRef b) {
    struct stream* s = p;
    const uint32_t n = PERIOD;
    b->mAudioDataByteSize = PERIOD * 8;
    if (!write_all(s->fd, &n, sizeof n) || !read_all(s->fd, b->mAudioData, PERIOD * 8)) {
        memset(b->mAudioData, 0, PERIOD * 8);
        dispatch_semaphore_signal(s->broken);
    }
    AudioQueueEnqueueBuffer(q, b, 0, NULL);
}

static void records(void* p, AudioQueueRef q, AudioQueueBufferRef b, const AudioTimeStamp* when, UInt32 packets, const AudioStreamPacketDescription* d) {
    struct stream* s = p;
    const char* at = b->mAudioData;
    for (uint32_t left = b->mAudioDataByteSize / 4; left;) {
        const uint32_t n = left < PERIOD ? left : PERIOD;
        if (!write_all(s->fd, &n, sizeof n) || !write_all(s->fd, at, n * 4)) {
            dispatch_semaphore_signal(s->broken);
            return;
        }
        at += n * 4, left -= n;
    }
    AudioQueueEnqueueBuffer(q, b, 0, NULL);
}

static void* serve(void* p) {
    struct stream s = {.fd = (int)(intptr_t)p, .broken = dispatch_semaphore_create(0)};
    uint32_t recording = 0, latency = PERIOD * BUFFERS;
    if (read_all(s.fd, &recording, sizeof recording)) {
        const uint32_t frame = recording ? 4 : 8;
        const AudioStreamBasicDescription f = {48000, kAudioFormatLinearPCM, kAudioFormatFlagsNativeFloatPacked, frame, 1, frame, frame / 4, 32, 0};
        OSStatus e = recording ? AudioQueueNewInput(&f, records, &s, NULL, NULL, 0, &s.queue) : AudioQueueNewOutput(&f, plays, &s, NULL, NULL, 0, &s.queue);
        if (!e && write_all(s.fd, &latency, sizeof latency)) {
            for (int i = 0; i < BUFFERS && !e; i++) {
                AudioQueueBufferRef b;
                if ((e = AudioQueueAllocateBuffer(s.queue, PERIOD * frame, &b))) break;
                if (recording) AudioQueueEnqueueBuffer(s.queue, b, 0, NULL);
                else plays(&s, s.queue, b);
            }
            if (!e && !(e = AudioQueueStart(s.queue, NULL))) {
                // Until the other side has closed the connection. A speaker that is unplugged is followed by the next one.
                dispatch_semaphore_wait(s.broken, DISPATCH_TIME_FOREVER);
            }
        }
        if (e) fprintf(stderr, "%s: error %d of CoreAudio\n", recording ? "microphone" : "speaker", (int)e);
        shutdown(s.fd, SHUT_RDWR);
        if (s.queue) AudioQueueDispose(s.queue, true);
    }
    close(s.fd);
    dispatch_release(s.broken);
    return NULL;
}

static void* wait_for_streams(void* p) {
    const int door = (int)(intptr_t)p;
    for (int fd; (fd = accept(door, NULL, NULL)) >= 0;) {
        pthread_t t;
        if (pthread_create(&t, NULL, serve, (void*)(intptr_t)fd)) close(fd);
        else pthread_detach(t);
    }
    return NULL;
}

void sound_begin(const char* at) {
    struct sockaddr_un a = {.sun_family = AF_UNIX};
    snprintf(a.sun_path, sizeof a.sun_path, "%s", at);
    unlink(at);
    const int door = socket(AF_UNIX, SOCK_STREAM, 0);
    pthread_t t;
    if (door < 0 || bind(door, (struct sockaddr*)&a, sizeof a) || listen(door, 8) || pthread_create(&t, NULL, wait_for_streams, (void*)(intptr_t)door)) perror("sound");
    else pthread_detach(t);
}
