// pocketnt on a Mac with an Apple chip (docs/macos.md). Windows needs a Linux, which runs here in a small virtual machine
// of its own (machine.c). This program has the machine run the kernel of PocketNT and passes on input, output, signals and
// the exit code, as if it ran here. The first one starts the machine, and all others use the same: a disk can belong to one
// Linux only. It turns itself off when nobody has used it for a while.
#include <errno.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <mach/mach_time.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#include "machine.h"

extern char** environ;

static char g_home[PATH_MAX];  // where this program is, with what belongs to it
static struct machine g_machine;

void fail(const char* text, ...) {
    va_list a;
    va_start(a, text);
    fputs("pocketnt: ", stderr);
    vfprintf(stderr, text, a);
    fputs("\n", stderr);
    va_end(a);
    exit(2);
}

static uint64_t now(void) {
    struct timeval t;
    gettimeofday(&t, NULL);
    return (uint64_t)t.tv_sec * 1000000 + (uint64_t)t.tv_usec;
}

// Microseconds while the Mac was awake.
static uint64_t awake(void) {
    static mach_timebase_info_data_t base;
    if (!base.denom) mach_timebase_info(&base);
    return mach_absolute_time() / 1000 * base.numer / base.denom;
}

// ---- the machine ----

// Everybody who means the same disk has to find the same socket, whatever TMPDIR is.
static void find_machine(const char* disk) {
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
    snprintf(g_machine.home, sizeof g_machine.home, "%s", g_home);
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

static bool write_all(int fd, const void* p, size_t n) {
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

static bool read_all(int fd, void* p, size_t n) {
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

static int stop_machine(void) {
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

// ---- the program there ----

static int g_host = -1;
static pthread_mutex_t g_sending = PTHREAD_MUTEX_INITIALIZER;

static void send_frame(uint32_t type, const void* p, size_t n) {
    const struct pnt_frame f = {type, (uint32_t)n};
    pthread_mutex_lock(&g_sending);
    if (write_all(g_host, &f, sizeof f) && n) write_all(g_host, p, n);
    pthread_mutex_unlock(&g_sending);
}

static struct termios g_saved;
static volatile sig_atomic_t g_raw;

static void restore_terminal(void) {
    if (g_raw) tcsetattr(0, TCSANOW, &g_saved);
    g_raw = 0;
}

static void make_raw(void) {
    struct termios t = g_saved;
    cfmakeraw(&t);
    if (tcsetattr(0, TCSANOW, &t) == 0) g_raw = 1;
}

// What came from the machine is taken from it at once, always, and written by a thread of its own: a reader here that
// waits must not make the other programs there wait. The machine sends no more than PNT_WINDOW ahead.
struct piece {
    struct piece* next;
    int fd;
    uint32_t size;
    char data[];
};
static struct piece *g_first, **g_last = &g_first;
static pthread_mutex_t g_pieces = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_changed = PTHREAD_COND_INITIALIZER;
static bool g_no_more;

static void* write_pieces(void* unused) {
    bool gone[3] = {false, false, false};
    for (;;) {
        pthread_mutex_lock(&g_pieces);
        while (!g_first && !g_no_more) pthread_cond_wait(&g_changed, &g_pieces);
        struct piece* p = g_first;
        if (p && !(g_first = p->next)) g_last = &g_first;
        pthread_mutex_unlock(&g_pieces);
        if (!p) return NULL;
        // Nobody reads it any more: what would end a program here ends the one there.
        if (!gone[p->fd] && !write_all(p->fd, p->data, p->size)) {
            gone[p->fd] = true;
            const uint32_t s = SIGTERM;
            if (errno == EPIPE) send_frame(PNT_SIGNAL, &s, sizeof s);
        }
        send_frame(PNT_TAKEN, &p->size, sizeof p->size);
        free(p);
    }
}

static int g_signals[2];  // a byte for each signal; 0: the program has taken input
static void on_signal(int s) {
    const int e = errno;
    const char c = (char)s;
    (void)!write(g_signals[1], &c, 1);
    errno = e;
}

static struct pnt_size terminal_size(void) {
    struct winsize w = {0};
    for (int i = 0; i < 3 && !w.ws_col; i++) ioctl(i, TIOCGWINSZ, &w);
    return (struct pnt_size){w.ws_row, w.ws_col};
}

static void add_string(char** data, size_t* size, const char* s) {
    const size_t n = strlen(s) + 1;
    if (*size + n > PNT_FRAME_MAX) fail("too many arguments");
    if (!(*data = realloc(*data, *size + n))) fail("no memory");
    memcpy(*data + *size, s, n);
    *size += n;
}

static bool g_terminal[3];
static _Atomic size_t g_on_way;  // input that the program has not taken yet

// Input, signals and the time, for the machine. The other direction has a thread of its own: were it to wait here, both
// sides could wait for each other.
static void* send_all(void* unused) {
    static char buffer[64 << 10];
    bool reading = true;
    int64_t difference = (int64_t)(now() - awake());
    for (;;) {
        struct pollfd p[2] = {{g_signals[0], POLLIN, 0}, {reading && g_on_way < PNT_WINDOW ? 0 : -1, POLLIN, 0}};
        poll(p, 2, 10000);
        // The Mac has slept, or its clock was set: the Linux is told.
        const int64_t is = (int64_t)(now() - awake());
        if (is - difference > 500000 || difference - is > 500000) {
            const uint64_t t = now();
            difference = is;
            send_frame(PNT_TIME, &t, sizeof t);
        }
        for (char c; p[0].revents && read(g_signals[0], &c, 1) == 1;) {
            const uint32_t s = (uint32_t)c;
            if (c == SIGWINCH) {
                const struct pnt_size z = terminal_size();
                send_frame(PNT_SIZE, &z, sizeof z);
            } else if (c == SIGCONT) {
                if (g_terminal[0]) make_raw();
            } else if (c) {
                send_frame(PNT_SIGNAL, &s, sizeof s);
            }
        }
        if (p[1].revents) {
            const ssize_t n = read(0, buffer, sizeof buffer);
            if (n > 0) g_on_way += (size_t)n, send_frame(PNT_INPUT, buffer, (size_t)n);
            else if (n == 0 || (errno != EAGAIN && errno != EINTR)) reading = false, send_frame(PNT_INPUT, NULL, 0);
        }
    }
}

static int run(int count, char** arguments, bool plain) {
    struct pnt_run r = {.version = PNT_VERSION, .uid = getuid(), .gid = getgid(), .plain = plain, .size = terminal_size(), .time = now()};
    for (int i = 0; i < 3; i++) r.terminal[i] = g_terminal[i] = isatty(i) == 1;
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
    g_host = ask(data, size);
    free(data);

    if (pipe(g_signals) != 0) fail("pipe: %s", strerror(errno));
    for (int i = 0; i < 2; i++) fcntl(g_signals[i], F_SETFL, O_NONBLOCK), fcntl(g_signals[i], F_SETFD, FD_CLOEXEC);
    struct sigaction sa = {.sa_handler = on_signal, .sa_flags = SA_RESTART};
    for (size_t i = 0; i < 6; i++) sigaction((const int[]){SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGWINCH, SIGCONT}[i], &sa, NULL);
    if (r.terminal[0] && tcgetattr(0, &g_saved) == 0) {
        atexit(restore_terminal);
        make_raw();
    }
    const int terminal = r.terminal[1] ? 1 : r.terminal[2] ? 2 : 0;
    pthread_t writer, sender;
    if (pthread_create(&writer, NULL, write_pieces, NULL) != 0 || pthread_create(&sender, NULL, send_all, NULL) != 0) fail("no thread");
    uint32_t word = 0;
    for (struct pnt_frame g; read_all(g_host, &g, sizeof g) && g.size <= PNT_FRAME_MAX;) {
        if (g.type == PNT_OUTPUT || g.type == PNT_ERRORS || g.type == PNT_TERMINAL) {
            struct piece* q = malloc(sizeof *q + g.size);
            if (!q || !read_all(g_host, q->data, g.size)) break;
            q->next = NULL, q->size = g.size, q->fd = g.type == PNT_OUTPUT ? 1 : g.type == PNT_ERRORS ? 2 : terminal;
            pthread_mutex_lock(&g_pieces);
            *g_last = q, g_last = &q->next;
            pthread_cond_signal(&g_changed);
            pthread_mutex_unlock(&g_pieces);
            continue;
        }
        if (g.size != sizeof word || !read_all(g_host, &word, sizeof word)) break;
        if (g.type == PNT_ACCEPTED) {
            g_on_way -= word;
            on_signal(0);
        }
        if (g.type != PNT_ENDED) continue;
        pthread_mutex_lock(&g_pieces);
        g_no_more = true;
        pthread_cond_signal(&g_changed);
        pthread_mutex_unlock(&g_pieces);
        pthread_join(writer, NULL);
        return (int)word;
    }
    restore_terminal();
    fail("the virtual machine has ended. Its log is in %s", g_machine.folder);
}

static void usage(void) {
    fputs("usage: pocketnt [--disk FILE] [options] PROGRAM [ARGS...]\n"
          "       pocketnt [--disk FILE] --stop    turns the virtual machine off, with all that runs in it\n"
          "  --disk FILE    the disk with Windows (default: windows.img beside this program)\n"
          "  --cwd PATH     current directory of Windows (default C:\\Users\\user)\n"
          "  --drive D=DIR  another drive\n"
          "  --log FILE -v  what the kernel does\n"
          "PROGRAM is a path of Windows (C:\\Windows\\System32\\cmd.exe), a name in Windows' PATH (cmd.exe), or a file of the\n"
          "Mac in /Users, /Volumes or /private. Z: is the root directory, with these three.\n"
          "Environment:\n"
          "  POCKETNT_DISK     the disk, when --disk is not given\n"
          "  POCKETNT_IDLE     so many seconds the machine waits for the next program (default 60; 0: for ever)\n"
          "  POCKETNT_CPUS     its processors (default: all)\n"
          "  POCKETNT_MEMORY   its memory in GB (default: a quarter of the Mac's, 2 to 8)\n"
          "The last three count when the machine starts.\n", stderr);
    exit(2);
}

int main(int argc, char** argv) {
    char self[PATH_MAX];
    uint32_t size = sizeof self;
    if (_NSGetExecutablePath(self, &size) != 0 || !realpath(self, g_home)) fail("where am I?");
    if (argc == 5 && !strcmp(argv[1], "--machine")) machine_run(g_home, argv[2], argv[3], atoi(argv[4]));
    *strrchr(g_home, '/') = 0;

    const char* disk = getenv("POCKETNT_DISK");
    char beside[PATH_MAX + 16];
    snprintf(beside, sizeof beside, "%s/windows.img", g_home);
    int i = 1;
    if (argc > 2 && !strcmp(argv[1], "--disk")) disk = argv[2], i = 3;
    if (i >= argc || !strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) usage();
    find_machine(disk && *disk ? disk : beside);
    if (!strcmp(argv[i], "--stop")) return stop_machine();
    const bool plain = !strcmp(argv[i], "--linux");  // a program of the Linux, for setup.sh
    if (plain && ++i >= argc) usage();
    return run(argc - i, argv + i, plain);
}
