// The virtual machine with the small Linux: libkrun on the Mac's own hypervisor, with a disk, a network and the Mac's folders.
#pragma once
#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <sys/types.h>

#include "../protocol.h"

struct machine {
    char home[PATH_MAX];    // the directory with lib/
    char disk[PATH_MAX];    // the file with Windows
    char folder[PATH_MAX];  // for its sockets and logs
};

// Starts it as a process of its own that outlives this one, and hands it the descriptor with the lock of the disk.
pid_t machine_start(const struct machine* m, int lock);
// That process. Does not return.
_Noreturn void machine_run(const char* self, const char* disk, const char* folder, int lock);

_Noreturn void fail(const char* text, ...) __attribute__((format(printf, 1, 2)));
bool gpu_begin(const char* at, const char* program, const char* shared);  // gpu.c: a pntgpu for each program that comes to this socket
void sound_begin(const char* at);  // sound.c: waits at this socket for what the machine plays and records
