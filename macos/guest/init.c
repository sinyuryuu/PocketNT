// The first and only program of the small Linux in which PocketNT runs on a Mac (docs/macos.md). It mounts what there is,
// then starts a program for each connection from the Mac and passes on its input, output and exit code (../protocol.h).
// When nobody has asked for anything for a while, it turns the machine off.
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <linux/fs.h>
#include <linux/vm_sockets.h>
#include <net/if.h>
#include <net/route.h>
#include <poll.h>
#include <pty.h>
#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/resource.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/vfs.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#include "../protocol.h"

#define DISK "/data"

static void say(const char* what, const char* of) { printf("[init] %s %s: %s\n", what, of, strerror(errno)); }

static void put(const char* path, const char* text) {
    const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0 || write(fd, text, strlen(text)) < 0) say("cannot write", path);
    if (fd >= 0) close(fd);
}

static bool attach(const char* what, const char* where, const char* type, unsigned long flags, const char* options) {
    mkdir(where, 0755);
    if (mount(what, where, type, flags, options) == 0) return true;
    say("cannot mount", where);
    return false;
}

// ---- turning it on and off ----

static void configure_network(void) {
    const int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    struct ifreq r = {0};
    strcpy(r.ifr_name, "lo");
    r.ifr_flags = IFF_UP;
    ioctl(s, SIOCSIFFLAGS, &r);
    // The network that gvproxy makes on the Mac: it is always this one, with the gateway as name server.
    struct sockaddr_in* a = (struct sockaddr_in*)&r.ifr_addr;
    strcpy(r.ifr_name, "eth0");
    a->sin_family = AF_INET;
    a->sin_addr.s_addr = inet_addr("192.168.127.2");
    if (ioctl(s, SIOCSIFADDR, &r) != 0) say("no network", "eth0");
    a->sin_addr.s_addr = inet_addr("255.255.255.0");
    ioctl(s, SIOCSIFNETMASK, &r);
    r.ifr_flags = IFF_UP;
    ioctl(s, SIOCSIFFLAGS, &r);
    struct rtentry way = {0};
    ((struct sockaddr_in*)&way.rt_dst)->sin_family = AF_INET;
    ((struct sockaddr_in*)&way.rt_genmask)->sin_family = AF_INET;
    a = (struct sockaddr_in*)&way.rt_gateway;
    a->sin_family = AF_INET;
    a->sin_addr.s_addr = inet_addr("192.168.127.1");
    way.rt_flags = RTF_UP | RTF_GATEWAY;
    ioctl(s, SIOCADDRT, &way);
    close(s);
}

_Noreturn static void turn_off(void) {
    kill(-1, SIGKILL);
    while (waitpid(-1, NULL, 0) > 0 || errno == EINTR) {}
    sync();
    for (int i = 0; i < 100 && umount(DISK) != 0 && errno == EBUSY; i++) usleep(20000);
    sync();
    reboot(RB_POWER_OFF);
    for (;;) pause();
}

// The disk comes as a small file system in a big file. It takes the room there is, once.
static void grow(const char* device) {
    const int disk = open(device, O_RDONLY | O_CLOEXEC), files = open(DISK, O_RDONLY | O_CLOEXEC);
    struct statfs s;
    uint64_t bytes = 0;
    if (disk >= 0 && files >= 0 && ioctl(disk, BLKGETSIZE64, &bytes) == 0 && fstatfs(files, &s) == 0) {
        uint64_t blocks = bytes / (uint64_t)s.f_bsize;
        if (blocks > (uint64_t)s.f_blocks + (uint64_t)s.f_blocks / 8 + 65536 && ioctl(files, _IOW('f', 16, uint64_t), &blocks) != 0)  // EXT4_IOC_RESIZE_FS
            say("cannot grow", DISK);
    }
    close(disk), close(files);
}

// The Mac gets the room of files that are deleted back at once ("discard"). This is for what was there before: of an older version, or
// of a machine that did not end by itself. Programs need not wait for it.
static void give_back(void) {
    if (fork() != 0) return;
    struct fstrim_range all = {.len = UINT64_MAX, .minlen = 1 << 20};
    nice(19);
    if (ioctl(open(DISK, O_RDONLY | O_CLOEXEC), FITRIM, &all) != 0) say("cannot give back the room of", DISK);
    _exit(0);
}

static void set_time(uint64_t t) {
    struct timeval now;
    gettimeofday(&now, NULL);
    const int64_t off = (int64_t)(t - ((uint64_t)now.tv_sec * 1000000 + (uint64_t)now.tv_usec));
    if (off > -500000 && off < 500000) return;
    now.tv_sec = (time_t)(t / 1000000);
    now.tv_usec = (suseconds_t)(t % 1000000);
    if (settimeofday(&now, NULL) != 0) say("cannot set", "the time");
}

// ---- one program, for one connection ----

static bool read_all(int fd, void* p, size_t n) {
    for (char* at = p; n;) {
        const ssize_t got = read(fd, at, n);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) return false;
        at += got, n -= (size_t)got;
    }
    return true;
}

// What waits to be written to a descriptor that does not block.
struct queue {
    char* data;
    size_t from, to, room;
};

static void add(struct queue* q, const void* p, size_t n) {
    if (q->from == q->to) q->from = q->to = 0;
    if (q->to + n > q->room) {
        memmove(q->data, q->data + q->from, q->to - q->from);
        q->to -= q->from, q->from = 0;
        if (q->to + n > q->room) {
            q->room = (q->to + n) * 2;
            if (!(q->data = realloc(q->data, q->room))) _exit(1);
        }
    }
    memcpy(q->data + q->to, p, n);
    q->to += n;
}

static size_t waiting(const struct queue* q) { return q->to - q->from; }

static bool flush(struct queue* q, int fd, uint32_t* written) {
    while (waiting(q)) {
        const ssize_t n = write(fd, q->data + q->from, waiting(q));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) return errno == EAGAIN;
        q->from += (size_t)n;
        if (written) *written += (uint32_t)n;
    }
    return true;
}

static void send_frame(struct queue* q, uint32_t type, const void* p, size_t n) {
    const struct pnt_frame f = {type, (uint32_t)n};
    add(q, &f, sizeof f);
    if (n) add(q, p, n);
}

static void not_blocking(int fd) { fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK); }

static bool g_gpu;  // the Mac has one for the programs here

_Noreturn static void run_program(const struct pnt_run* r, char* const* strings, int in, int out, int err, int terminal) {
    static const char* const kernel[] = {"/pocketnt", "--root", DISK "/rootfs"};
    const char** args = calloc(r->arguments + 4, sizeof *args);
    size_t n = 0;
    if (!r->plain) for (; n < 3; n++) args[n] = kernel[n];
    for (uint32_t i = 0; i < r->arguments; i++) args[n++] = strings[1 + i];
    setsid();
    if (terminal >= 0) ioctl(terminal, TIOCSCTTY, 0);
    dup2(in, 0), dup2(out, 1), dup2(err, 2);
    const struct rlimit nice = {40, 40}, files = {65536, 65536};  // as Android: a process may take back a lower priority
    setrlimit(RLIMIT_NICE, &nice);
    setrlimit(RLIMIT_NOFILE, &files);
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, NULL);
    signal(SIGPIPE, SIG_DFL);
    clearenv();
    setenv("PATH", "/", 1);
    setenv("HOME", "/", 1);
    setenv("POCKETNT_HOST", "Mac", 1);
    if (g_gpu) setenv("POCKETNT_GPU_HOST", PNT_SHARED, 1);
    for (uint32_t i = 0; i < r->variables; i++) putenv(strings[1 + r->arguments + i]);
    if (setgroups(0, NULL) != 0 || setresgid(r->gid, r->gid, r->gid) != 0 || setresuid(r->uid, r->uid, r->uid) != 0) _exit(126);
    if (chdir(strings[0]) != 0 && chdir("/") != 0) _exit(126);  // a directory that the Linux does not see
    umask(022);
    execv(args[0], (char* const*)args);
    fprintf(stderr, "pocketnt: cannot start %s: %s\n", args[0], strerror(errno));
    _exit(127);
}

_Noreturn static void serve(int host) {
    struct pnt_frame f;
    struct pnt_run r;
    if (!read_all(host, &f, sizeof f)) _exit(0);
    if (f.type == PNT_STOP) kill(1, SIGTERM), pause();
    if (f.type != PNT_RUN || f.size < sizeof r || f.size > PNT_FRAME_MAX) _exit(0);
    char* data = malloc(f.size + 1);
    if (!data || !read_all(host, data, f.size)) _exit(0);
    data[f.size] = 0;
    memcpy(&r, data, sizeof r);
    if (r.version != PNT_VERSION || r.arguments > f.size || r.variables > f.size) _exit(0);
    const size_t count = 1 + r.arguments + r.variables;
    char** strings = calloc(count + 1, sizeof *strings);
    char* at = data + sizeof r;
    for (size_t i = 0; i < count; i++) {
        if (at >= data + f.size) _exit(0);
        strings[i] = at;
        at += strlen(at) + 1;
    }
    set_time(r.time);

    if (r.plain == 2) {
        const struct pnt_frame ready = {PNT_READY, 0};
        if (write(host, &ready, sizeof ready) == sizeof ready) run_program(&r, strings, host, host, 2, -1);
        _exit(0);
    }
    // The terminal is one here, too. What is none is a pipe.
    int ours[3] = {-1, -1, -1}, theirs[3], terminal = -1, slave = -1;
    if (r.terminal[0] || r.terminal[1] || r.terminal[2]) {
        const struct winsize size = {.ws_row = r.size.rows, .ws_col = r.size.columns};
        if (openpty(&terminal, &slave, NULL, NULL, &size) != 0) _exit(1);
        fchown(slave, r.uid, r.gid);
        fcntl(terminal, F_SETFD, FD_CLOEXEC);
    }
    for (int i = 0; i < 3; i++) {
        int p[2];
        if (r.terminal[i]) {
            theirs[i] = slave;
            continue;
        }
        if (pipe2(p, O_CLOEXEC) != 0) _exit(1);
        ours[i] = p[i == 0], theirs[i] = p[i != 0];
        fchown(theirs[i], r.uid, r.gid);
        not_blocking(ours[i]);
    }
    if (terminal >= 0) not_blocking(terminal);

    sigset_t child;
    sigemptyset(&child);
    sigaddset(&child, SIGCHLD);
    sigprocmask(SIG_BLOCK, &child, NULL);
    signal(SIGPIPE, SIG_IGN);
    const int ended = signalfd(-1, &child, SFD_CLOEXEC | SFD_NONBLOCK);
    const struct pnt_frame ready = {PNT_READY, 0};
    if (write(host, &ready, sizeof ready) != sizeof ready) _exit(0);
    const pid_t program = fork();
    if (program == 0) run_program(&r, strings, theirs[0], theirs[1], theirs[2], slave);
    for (int i = 0; i < 3; i++) if (!r.terminal[i]) close(theirs[i]);
    if (slave >= 0) close(slave);
    not_blocking(host);

    int input = r.terminal[0] ? terminal : ours[0];
    int sources[3] = {terminal, ours[1], ours[2]};
    struct queue to_host = {0}, to_program = {0}, from_host = {0};
    size_t on_way = 0;  // output that the Mac has not written yet
    bool done = false, input_ended = false;
    int status = 0;
    static char buffer[64 << 10];
    for (;;) {
        // The program has ended, and what it had written is on its way: others that it left behind may hold its output open.
        const bool was_done = done;
        bool more = false;
        const bool room = on_way < PNT_WINDOW;
        struct pollfd p[6] = {{host, POLLIN | (waiting(&to_host) ? POLLOUT : 0), 0},
                              {done ? -1 : ended, POLLIN, 0},
                              {waiting(&to_program) ? input : -1, POLLOUT, 0}};
        for (int i = 0; i < 3; i++) p[3 + i] = (struct pollfd){room ? sources[i] : -1, POLLIN, 0};
        if (poll(p, 6, done && room ? 0 : -1) < 0 && errno != EINTR) break;

        if (p[1].revents) {
            struct signalfd_siginfo si;
            int how;
            while (read(ended, &si, sizeof si) == sizeof si) {}
            for (pid_t w; (w = waitpid(-1, &how, WNOHANG)) > 0;)
                if (w == program) done = true, status = how;
        }
        for (int i = 0; i < 3 && on_way < PNT_WINDOW; i++) {
            if (!p[3 + i].revents) continue;
            const ssize_t n = read(sources[i], buffer, sizeof buffer);
            if (n > 0) {
                send_frame(&to_host, i == 0 ? PNT_TERMINAL : i == 1 ? PNT_OUTPUT : PNT_ERRORS, buffer, (size_t)n);
                on_way += (size_t)n;
                more = true;
            } else if (n == 0 || (errno != EAGAIN && errno != EINTR)) {
                // A terminal that nobody has open says so with EIO; until the program has ended, somebody may open it again.
                if (i || done) sources[i] = -1;
                else usleep(1000);
            }
        }
        if (p[2].revents) {
            uint32_t written = 0;
            const bool ok = flush(&to_program, input, &written);
            if (!ok) written += (uint32_t)waiting(&to_program), to_program.from = to_program.to = 0;  // nobody reads it any more
            if (written) send_frame(&to_host, PNT_ACCEPTED, &written, sizeof written);
        }
        if (p[0].revents & (POLLIN | POLLHUP | POLLERR)) {
            const ssize_t n = read(host, buffer, sizeof buffer);
            if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {  // the command on the Mac is gone, and so is its program
                kill(program, SIGTERM);
                for (int i = 0; i < 50 && !done && waitpid(program, NULL, WNOHANG) == 0; i++) usleep(20000);
                kill(-program, SIGKILL);
                _exit(0);
            }
            if (n > 0) add(&from_host, buffer, (size_t)n);
        }
        while (waiting(&from_host) >= sizeof f) {
            memcpy(&f, from_host.data + from_host.from, sizeof f);
            if (f.size > PNT_FRAME_MAX) _exit(1);
            if (waiting(&from_host) < sizeof f + f.size) break;
            const char* body = from_host.data + from_host.from + sizeof f;
            from_host.from += sizeof f + f.size;
            uint32_t word = 0;
            if (f.size >= 4) memcpy(&word, body, 4);
            switch (f.type) {
                case PNT_INPUT:
                    if (f.size) add(&to_program, body, f.size);
                    else input_ended = true;
                    break;
                case PNT_SIZE: {
                    const struct winsize size = {.ws_row = (uint16_t)word, .ws_col = (uint16_t)(word >> 16)};
                    if (terminal >= 0) ioctl(terminal, TIOCSWINSZ, &size);
                    break;
                }
                case PNT_SIGNAL:
                    // Ctrl+C is for all programs there; an end from outside only for the first, which takes the others with it.
                    if (!done) kill(word == SIGINT || word == SIGQUIT ? -program : program, (int)word);
                    break;
                case PNT_TIME: {
                    uint64_t t;
                    if (f.size == sizeof t) memcpy(&t, body, sizeof t), set_time(t);
                    break;
                }
                case PNT_TAKEN: on_way -= word < on_way ? word : on_way; break;
                default: break;
            }
        }
        if (input_ended && !waiting(&to_program) && input >= 0) {
            if (!r.terminal[0]) close(input);
            input = -1;
        }
        if (was_done && !more && on_way < PNT_WINDOW) {
            const uint32_t code = WIFEXITED(status) ? (uint32_t)WEXITSTATUS(status) : 128u + (uint32_t)WTERMSIG(status);
            send_frame(&to_host, PNT_ENDED, &code, sizeof code);
            fcntl(host, F_SETFL, fcntl(host, F_GETFL) & ~O_NONBLOCK);
            flush(&to_host, host, NULL);
            shutdown(host, SHUT_WR);
            while (read(host, buffer, sizeof buffer) > 0) {}  // until the Mac has it all
            _exit(0);
        }
        if (!flush(&to_host, host, NULL)) continue;  // the next read says that it is gone
    }
    _exit(1);
}

// init display NAME: a display of the session with this name, for the Mac (../protocol.h). Lines go through both ways. The
// pictures do not come this way: the Mac maps the file that they are in.
static bool write_all(int fd, const void* p, size_t n) {
    for (const char* at = p; n;) {
        const ssize_t w = write(fd, at, n);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return false;
        at += w, n -= (size_t)w;
    }
    return true;
}

static bool tell_mac(uint32_t type, const char* text, size_t n) {
    const struct pnt_frame f = {type, (uint32_t)n};
    return write_all(1, &f, sizeof f) && write_all(1, text, n);
}

static int display(const char* name) {
    struct sockaddr_un a = {.sun_family = AF_UNIX};
    const size_t length = strlen(name);
    if (length > sizeof a.sun_path - 1) return 2;
    memcpy(a.sun_path + 1, name, length);
    int s = -1;
    for (int i = 0; i < 1500 && s < 0; i++) {  // the session is still starting
        s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (connect(s, (struct sockaddr*)&a, (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + length)) == 0) break;
        close(s), s = -1, usleep(10000);
    }
    if (s < 0) return 1;
    static char b[65536];
    if (fork() == 0) {
        for (ssize_t n; (n = read(0, b, sizeof b)) > 0;) if (!write_all(s, b, (size_t)n)) break;
        shutdown(s, SHUT_RDWR);
        _exit(0);
    }
    char* line = NULL;
    size_t have = 0, room = 0;
    for (;;) {
        char control[CMSG_SPACE(sizeof(int))];
        struct iovec io = {b, sizeof b};
        struct msghdr m = {.msg_iov = &io, .msg_iovlen = 1, .msg_control = control, .msg_controllen = sizeof control};
        const ssize_t n = recvmsg(s, &m, MSG_CMSG_CLOEXEC);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return 0;
        const struct cmsghdr* c = CMSG_FIRSTHDR(&m);
        if (c && c->cmsg_type == SCM_RIGHTS) {
            static bool told;
            int file;
            char link[64], path[256];
            memcpy(&file, CMSG_DATA(c), sizeof file);
            snprintf(link, sizeof link, "/proc/self/fd/%d", file);
            const ssize_t size = readlink(link, path, sizeof path);
            close(file);
            const size_t folder = sizeof PNT_SHARED;  // with the slash
            if (!told && size > (ssize_t)folder && !memcmp(path, PNT_SHARED "/", folder)) {
                told = true;
                if (!tell_mac(PNT_PICTURE, path + folder, (size_t)size - folder)) return 0;
            }
        }
        if (have + (size_t)n > room && !(line = realloc(line, room = (have + (size_t)n) * 2))) return 1;
        memcpy(line + have, b, (size_t)n);
        size_t from = 0;
        for (size_t i = have; i < have + (size_t)n; i++) {
            if (line[i] != '\n') continue;
            if (!tell_mac(PNT_LINE, line + from, i - from)) return 0;
            from = i + 1;
        }
        have += (size_t)n - from;
        memmove(line, line + from, have);
    }
}

// init copy FROM TO [NAME]: the files of one directory, or this one, into another, for setup.sh.
static int copy_files(const char* from, const char* to, const char* only) {
    DIR* d = opendir(from);
    if (!d) return perror(from), 1;
    mkdir(to, 0755);
    static char buffer[1 << 20], a[4096], b[4096], part[4096];
    for (struct dirent* e; (e = readdir(d));) {
        if (e->d_name[0] == '.' || (only && strcmp(only, e->d_name))) continue;
        snprintf(a, sizeof a, "%s/%s", from, e->d_name);
        snprintf(b, sizeof b, "%s/%s", to, e->d_name);
        snprintf(part, sizeof part, "%s/%s.part", to, e->d_name);
        const int in = open(a, O_RDONLY | O_CLOEXEC), out = open(part, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0755);
        ssize_t n = -1;
        while (in >= 0 && out >= 0 && (n = read(in, buffer, sizeof buffer)) > 0)
            if (write(out, buffer, (size_t)n) != n) n = -1, close(out), close(in), errno = EIO;
        if (n != 0 || fsync(out) != 0 || rename(part, b) != 0) return perror(b), 1;
        close(in), close(out);
    }
    closedir(d);
    return 0;
}

int main(int argc, char** argv) {
    if (getpid() != 1 && argc == 3 && !strcmp(argv[1], "display")) return display(argv[2]);
    if (getpid() != 1) return argc >= 4 && !strcmp(argv[1], "copy") ? copy_files(argv[2], argv[3], argv[4]) : 2;
    attach("proc", "/proc", "proc", 0, NULL);
    attach("sysfs", "/sys", "sysfs", 0, NULL);
    attach("devtmpfs", "/dev", "devtmpfs", 0, NULL);
    const int console = open("/dev/hvc0", O_RDWR);
    if (console >= 0) dup2(console, 0), dup2(console, 1), dup2(console, 2);
    if (console > 2) close(console);
    setvbuf(stdout, NULL, _IONBF, 0);
    attach("devpts", "/dev/pts", "devpts", 0, "mode=600,ptmxmode=666");
    attach("tmpfs", "/dev/shm", "tmpfs", 0, "mode=1777");
    chmod("/dev/ptmx", 0666);
    symlink("/proc/self/fd", "/dev/fd");

    const char* value = getenv("pnt_idle");  // what the Linux does not know of its command line becomes a variable
    const int idle = value ? atoi(value) : 60;
    value = getenv("pnt_uid");
    const unsigned uid = value ? (unsigned)atoi(value) : 501;

    g_gpu = getenv("pnt_gpu") != NULL;
    if ((value = getenv("pnt_time"))) set_time((uint64_t)atoll(value) * 1000000);

    if (!attach("/dev/vda", DISK, "ext4", MS_NOATIME, "discard")) turn_off();
    grow("/dev/vda");
    give_back();
    chown(DISK, uid, 0);
    attach("shared", PNT_SHARED, "virtiofs", MS_NOSUID | MS_NODEV | MS_NOEXEC, "dax=always");
    // The Mac's own folders, where they are there: so a path means the same on both sides.
    static const char* const folders[][2] = {{"users", "/Users"}, {"volumes", "/Volumes"}, {"private", "/private"}};
    for (size_t i = 0; i < sizeof folders / sizeof *folders; i++) attach(folders[i][0], folders[i][1], "virtiofs", MS_NOSUID | MS_NODEV, NULL);
    symlink("private/tmp", "/tmp");
    symlink("private/var", "/var");
    mkdir("/usr", 0755), mkdir("/usr/share", 0755), mkdir("/etc", 0755), mkdir("/etc/ssl", 0755);
    symlink("/private/var/db/timezone/zoneinfo", "/usr/share/zoneinfo");
    symlink("/private/etc/localtime", "/etc/localtime");
    symlink("/private/etc/ssl/cert.pem", "/etc/ssl/cert.pem");
    symlink("/private/etc/hosts", "/etc/hosts");
    put("/etc/resolv.conf", "nameserver 192.168.127.1\n");
    put("/proc/sys/net/ipv4/ping_group_range", "0 2147483647");
    configure_network();
    signal(SIGPIPE, SIG_IGN);

    const int door = socket(AF_VSOCK, SOCK_STREAM | SOCK_CLOEXEC, 0);
    const struct sockaddr_vm a = {.svm_family = AF_VSOCK, .svm_cid = VMADDR_CID_ANY, .svm_port = PNT_PORT};
    if (door < 0 || bind(door, (const struct sockaddr*)&a, sizeof a) != 0 || listen(door, 64) != 0) {
        say("cannot listen", "for the Mac");
        turn_off();
    }
    sigset_t child;
    sigemptyset(&child);
    sigaddset(&child, SIGCHLD);
    sigaddset(&child, SIGTERM);
    sigprocmask(SIG_BLOCK, &child, NULL);
    const int ended = signalfd(-1, &child, SFD_CLOEXEC);
    printf("[init] ready\n");
    pid_t served[256];
    size_t programs = 0;
    for (;;) {
        struct pollfd p[2] = {{programs < 256 ? door : -1, POLLIN, 0}, {ended, POLLIN, 0}};
        const int n = poll(p, 2, programs || idle <= 0 ? -1 : idle * 1000);
        if (n == 0) break;
        if (p[1].revents) {
            struct signalfd_siginfo si;
            if (read(ended, &si, sizeof si) == sizeof si && si.ssi_signo == SIGTERM) break;
            for (pid_t w; (w = waitpid(-1, NULL, WNOHANG)) > 0;)
                for (size_t i = 0; i < programs; i++)
                    if (served[i] == w) served[i] = served[--programs];
        }
        if (p[0].revents) {
            const int c = accept4(door, NULL, NULL, SOCK_CLOEXEC);
            if (c < 0) continue;
            const pid_t w = fork();
            if (w == 0) {
                close(door), close(ended);
                sigprocmask(SIG_UNBLOCK, &child, NULL);
                serve(c);
            }
            if (w > 0) served[programs++] = w;
            close(c);
        }
    }
    printf("[init] turning off\n");
    turn_off();
}
