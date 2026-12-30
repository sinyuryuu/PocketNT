// Finds the virtual machine of a disk, starts it if it does not run, and has it start programs: for the command (pocketnt.c)
// and for the app (../app/).
#include "client.h"

#include <errno.h>
#include <fcntl.h>
#include <mach/mach_time.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

struct machine g_machine;
void (*g_failed)(const char* text);

void fail(const char* text, ...) {
    va_list a;
    va_start(a, text);
    char all[2048];
    vsnprintf(all, sizeof all, text, a);
    va_end(a);
    fprintf(stderr, "pocketnt: %s\n", all);
    if (g_failed) g_failed(all);
    exit(2);
}

uint64_t now(void) {
    struct timeval t;
    gettimeofday(&t, NULL);
    return (uint64_t)t.tv_sec * 1000000 + (uint64_t)t.tv_usec;
}

// Microseconds while the Mac was awake.
uint64_t awake(void) {
    static mach_timebase_info_data_t base;
    if (!base.denom) mach_timebase_info(&base);
    return mach_absolute_time() / 1000 * base.numer / base.denom;
}

// ---- the machine ----

// Everybody who means the same disk has to find the same socket, whatever TMPDIR is.
void find_machine(const char* home, const char* disk) {
    struct stat st;
    if (!realpath(disk, g_machine.disk) || stat(g_machine.disk, &st) != 0)
        fail("There is no Windows in %s.\nInstall it with setup.sh, or say where it is with --disk or POCKETNT_DISK.", disk);
    char folder[PATH_MAX], id[64];
    if (!confstr(_CS_DARWIN_USER_TEMP_DIR, folder, sizeof folder)) fail("this user has no directory for temporary files");
    snprintf(id, sizeof id, "%llx.%llx", (unsigned long long)st.st_dev, (unsigned long long)st.st_ino);
    snprintf(g_machine.folder, sizeof g_machine.folder, "%spocketnt-%s", folder, id);
    if (mkdir(g_machine.folder, 0700) != 0 && errno != EEXIST) fail("%s: %s", g_machine.folder, strerror(errno));
    struct stat own;
    if (lstat(g_machine.folder, &own) != 0 || !S_ISDIR(own.st_mode) || own.st_uid != getuid()) fail("%s is not mine", g_machine.folder);
    snprintf(g_machine.home, sizeof g_machine.home, "%s", home);
}

static int connect_to_machine(void) {
    struct sockaddr_un a = {.sun_family = AF_UNIX};
    if (snprintf(a.sun_path, sizeof a.sun_path, "%s/door", g_machine.folder) >= (int)sizeof a.sun_path) fail("%s: too long", g_machine.folder);
    const int s = socket(AF_UNIX, SOCK_STREAM, 0);
    if (s < 0) fail("socket: %s", strerror(errno));
    fcntl(s, F_SETFD, FD_CLOEXEC);
    const int on = 1;
    setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
    if (connect(s, (struct sockaddr*)&a, sizeof a) == 0) return s;
    close(s);
    return -1;
}

bool write_all(int fd, const void* p, size_t n) {
    for (const char* at = p; n;) {
        const ssize_t put = write(fd, at, n);
        if (put < 0 && errno == EINTR) continue;
        if (put < 0 && errno == EAGAIN) {
            struct pollfd w = {fd, POLLOUT, 0};
            poll(&w, 1, -1);
            continue;
        }
        if (put <= 0) return false;
        at += put, n -= (size_t)put;
    }
    return true;
}

bool read_all(int fd, void* p, size_t n) {
    for (char* at = p; n;) {
        const ssize_t got = read(fd, at, n);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) return false;
        at += got, n -= (size_t)got;
    }
    return true;
}

// The end of what the machine has said, where it did not come up.
static void show_log(void) {
    for (int i = 0; i < 2; i++) {
        char path[PATH_MAX + 16], text[2000];
        snprintf(path, sizeof path, "%s/%s", g_machine.folder, i ? "console" : "log");
        const int fd = open(path, O_RDONLY);
        if (fd < 0) continue;
        const off_t end = lseek(fd, 0, SEEK_END);
        lseek(fd, end > (off_t)sizeof text ? end - (off_t)sizeof text : 0, SEEK_SET);
        const ssize_t n = read(fd, text, sizeof text);
        if (n > 0) fwrite(text, 1, (size_t)n, stderr);
        close(fd);
    }
}

// Has the machine take the request, and starts it if it does not run. It may be turning itself off just now, or on.
static int ask(const void* request, size_t size) {
    pid_t started = 0;
    const uint64_t begin = awake();
    for (;;) {
        const int s = connect_to_machine();
        if (s >= 0) {
            struct pnt_frame f;
            if (write_all(s, request, size) && read_all(s, &f, sizeof f) && f.type == PNT_READY) return s;
            close(s);
        }
        if (started && waitpid(started, NULL, WNOHANG) == started) {
            show_log();
            fail("the virtual machine did not start");
        }
        if (!started) {
            // Whoever has the lock of the disk is the machine. It goes to the new one with the descriptor.
            const int disk = open(g_machine.disk, O_RDONLY | O_CLOEXEC);
            if (disk < 0) fail("%s: %s", g_machine.disk, strerror(errno));
            if (flock(disk, LOCK_EX | LOCK_NB) == 0) started = machine_start(&g_machine, disk);
            close(disk);
        }
        if (awake() - begin > 30000000)
            fail(started ? "the virtual machine does not answer. Its log is in %s"
                         : "%s is in use, by another user or another version of PocketNT. pocketnt --stop ends that.",
                 started ? g_machine.folder : g_machine.disk);
        usleep(3000);
    }
}

int stop_machine(void) {
    const uint64_t begin = awake();
    const int disk = open(g_machine.disk, O_RDONLY | O_CLOEXEC);
    while (disk >= 0 && flock(disk, LOCK_EX | LOCK_NB) != 0) {
        const int s = connect_to_machine();
        if (s >= 0) {
            const struct pnt_frame f = {PNT_STOP, 0};
            char c;
            if (write_all(s, &f, sizeof f)) while (read(s, &c, 1) > 0) {}
            close(s);
        }
        if (awake() - begin > 20000000) fail("the virtual machine of %s does not stop", g_machine.disk);
        usleep(20000);
    }
    return 0;
}

static void add_string(char** data, size_t* size, const char* s) {
    const size_t n = strlen(s) + 1;
    if (*size + n > PNT_FRAME_MAX) fail("too many arguments");
    if (!(*data = realloc(*data, *size + n))) fail("no memory");
    memcpy(*data + *size, s, n);
    *size += n;
}

int start_program(int count, char** arguments, int how, const bool* terminal, struct pnt_size window) {
    struct pnt_run r = {.version = PNT_VERSION, .uid = getuid(), .gid = getgid(), .plain = (uint8_t)how, .size = window, .time = now()};
    for (int i = 0; i < 3 && terminal; i++) r.terminal[i] = terminal[i];
    char* data = NULL;
    size_t size = sizeof(struct pnt_frame) + sizeof r;
    if (!(data = calloc(1, size))) fail("no memory");
    char here[PATH_MAX];
    add_string(&data, &size, getcwd(here, sizeof here) ? here : "/");
    for (int i = 0; i < count; i++) add_string(&data, &size, arguments[i]);
    r.arguments = (uint32_t)count;
    // The settings of the kernel, and nothing else of the Mac's.
    for (char** e = environ; *e; e++) {
        static const char* const mine[] = {"POCKETNT_DISK=", "POCKETNT_CPUS=", "POCKETNT_MEMORY=", "POCKETNT_IDLE=", "POCKETNT_ROOT="};
        bool pass = !strncmp(*e, "POCKETNT_", 9) || !strncmp(*e, "TZ=", 3);
        for (size_t i = 0; i < sizeof mine / sizeof *mine; i++) pass &= strncmp(*e, mine[i], strlen(mine[i])) != 0;
        if (pass) add_string(&data, &size, *e), r.variables++;
    }
    const struct pnt_frame f = {PNT_RUN, (uint32_t)(size - sizeof f)};
    memcpy(data, &f, sizeof f);
    memcpy(data + sizeof f, &r, sizeof r);
    signal(SIGPIPE, SIG_IGN);
    const int s = ask(data, size);
    free(data);
    return s;
}
