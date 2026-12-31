// The GPU of the Mac for the programs in the machine: for each of them a pntgpu (driver/gpu), beside this one's other files.
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include "machine.h"

extern char** environ;
static const char *g_program, *g_shared;

static void* wait_for_end(void* p) {
    while (waitpid((pid_t)(intptr_t)p, NULL, 0) < 0 && errno == EINTR) {}
    return NULL;
}

static bool start(const char* what, const char* more, int fd, bool quiet, pid_t* child) {
    posix_spawn_file_actions_t files;
    posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_addopen(&files, 0, "/dev/null", O_RDONLY, 0);
    if (quiet) posix_spawn_file_actions_addopen(&files, 2, "/dev/null", O_WRONLY, 0);
    else posix_spawn_file_actions_adddup2(&files, 2, 2);
    posix_spawn_file_actions_adddup2(&files, 2, 1);
    if (fd >= 0) posix_spawn_file_actions_adddup2(&files, fd, 3);
    posix_spawnattr_t how;
    posix_spawnattr_init(&how);
    posix_spawnattr_setflags(&how, POSIX_SPAWN_CLOEXEC_DEFAULT);  // nothing else of this process
    char* args[] = {(char*)g_program, (char*)what, (char*)more, NULL};
    const int e = posix_spawn(child, g_program, &files, &how, args, environ);
    posix_spawn_file_actions_destroy(&files);
    posix_spawnattr_destroy(&how);
    if (e) fprintf(stderr, "%s: %s\n", g_program, strerror(e));
    return !e;
}

static void* wait_for_programs(void* p) {
    const int door = (int)(intptr_t)p;
    for (;;) {
        const int fd = accept(door, NULL, NULL);
        if (fd < 0) {
            if (errno != EINTR && errno != ECONNABORTED) usleep(100000);
            continue;
        }
        pid_t child;
        pthread_t t;
        if (start("--serve", g_shared, fd, false, &child) && !pthread_create(&t, NULL, wait_for_end, (void*)(intptr_t)child)) pthread_detach(t);
        close(fd);
    }
}

// Once for each machine, whether all of it works on this Mac: otherwise Windows draws with the processor.
static bool works(void) {
    const char* wanted = getenv("POCKETNT_GPU");
    if (wanted && !strcmp(wanted, "0")) return false;
    if (access(g_program, X_OK)) return false;
    pid_t child;
    int how = 1;
    if (!start("--probe", NULL, -1, true, &child)) return false;
    while (waitpid(child, &how, 0) < 0 && errno == EINTR) {}
    return WIFEXITED(how) && WEXITSTATUS(how) == 0;
}

bool gpu_begin(const char* at, const char* program, const char* shared) {
    g_program = strdup(program), g_shared = strdup(shared);
    // What the driver has made of the programs' shaders, for the next time.
    char cache[1024];
    snprintf(cache, sizeof cache, "%s/Library/Caches/PocketNT", getenv("HOME") ?: "/tmp");
    mkdir(cache, 0700);
    strlcat(cache, "/gpu.cache", sizeof cache);
    setenv("POCKETNT_GPU_CACHE", cache, 0);
    if (!works()) return false;
    struct sockaddr_un a = {.sun_family = AF_UNIX};
    snprintf(a.sun_path, sizeof a.sun_path, "%s", at);
    unlink(at);
    const int door = socket(AF_UNIX, SOCK_STREAM, 0);
    pthread_t t;
    if (door < 0 || bind(door, (struct sockaddr*)&a, sizeof a) || listen(door, 16) || pthread_create(&t, NULL, wait_for_programs, (void*)(intptr_t)door)) {
        perror("gpu");
        return false;
    }
    pthread_detach(t);
    return true;
}
