// A card that is taken out while Windows runs. Android ends every process that still has something of it open (SIGINT from vold,
// which is root, after 5 s SIGTERM, and then SIGKILL), and with the first of them all of Windows. So let go of what is open there: later uses of it
// fail, as Windows' own do when a stick is pulled. Only who runs its program from the card ends, as it would there.
#include "cpu.hpp"
#include "fs.hpp"

#include <fcntl.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <iterator>

namespace pn {

namespace {

// All of this runs in a signal handler: no allocation, no locks, and nothing big on the stack.
constexpr size_t kPath = 256;
char g_links[8][kPath];  // DIR/at and DIR/gone of each card's drive
char g_folders[8][kPath];
size_t g_count;
char g_text[16384];
std::atomic_flag g_busy = ATOMIC_FLAG_INIT;

bool on_card(const char* path) {
    for (size_t i = 0; i < g_count; ++i) {
        const size_t n = strlen(g_folders[i]);
        if (n && strncmp(path, g_folders[i], n) == 0 && (path[n] == '/' || path[n] == ' ' || !path[n])) return true;
    }
    return false;
}

struct Entry {  // linux_dirent64
    u64 inode, next;
    unsigned short size;
    unsigned char type;
    char name[];
};

int let_go_of_files() {
    const int nothing = open("/", O_PATH | O_CLOEXEC), dir = open("/proc/self/fd", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    int found = 0;
    if (nothing >= 0 && dir >= 0) {
        for (long n; (n = syscall(SYS_getdents64, dir, g_text, sizeof g_text)) > 0;)
            for (long at = 0; at < n; at += reinterpret_cast<Entry*>(g_text + at)->size) {
                const char* name = reinterpret_cast<Entry*>(g_text + at)->name;
                char path[kPath];
                const ssize_t len = readlinkat(dir, name, path, sizeof path - 1);
                if (len <= 0) continue;
                path[len] = 0;
                if (!on_card(path)) continue;
                int fd = 0;
                for (const char* p = name; *p; ++p) fd = fd * 10 + (*p - '0');
                dup3(nothing, fd, O_CLOEXEC);
                ++found;
            }
    }
    close(dir);
    close(nothing);
    return found;
}

// -1 if there is code among it.
int let_go_of_memory() {
    const int maps = open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
    int found = 0;
    size_t have = 0;
    for (ssize_t n; maps >= 0 && found >= 0 && (n = read(maps, g_text + have, sizeof g_text - 1 - have)) > 0;) {
        have += static_cast<size_t>(n);
        g_text[have] = 0;
        char* line = g_text;
        for (char* end; (end = strchr(line, '\n')); line = end + 1) {
            *end = 0;
            const char* path = strchr(line, '/');
            if (!path || !on_card(path)) continue;
            char* p;
            const u64 from = strtoull(line, &p, 16), to = strtoull(p + 1, &p, 16);
            if (p[3] == 'x') {
                found = -1;
                break;
            }
            const int prot = (p[1] == 'r' ? PROT_READ : 0) | (p[2] == 'w' ? PROT_WRITE : 0);
            mmap(reinterpret_cast<void*>(from), to - from, prot, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
            ++found;
        }
        have = static_cast<size_t>(g_text + have - line);
        memmove(g_text, line, have);
    }
    close(maps);
    return found;
}

void asked_to_end(int sig, siginfo_t* info, void*) {
    const int error = errno;
    bool stay = false;
    if (info->si_uid == 0) {
        if (g_busy.test_and_set()) return;  // this thread or another is at it
        for (size_t i = 0; i < g_count; ++i) {
            const ssize_t n = readlink(g_links[i], g_folders[i], kPath - 1);
            g_folders[i][n > 0 ? n : 0] = 0;
        }
        const int memory = let_go_of_memory();
        stay = memory >= 0 && let_go_of_files() + memory > 0;
        g_busy.clear();
    }
    if (!stay && sig == SIGTERM) {
        signal(SIGTERM, SIG_DFL);
        kill(getpid(), SIGTERM);
    }
    errno = error;
}

}  // namespace

void cards_may_go() {
    for (const Volume& v : volumes()) {
        if (v.card.empty()) continue;
        for (const char* name : {"/at", "/gone"}) {
            const std::string link = v.card + name;
            if (link.size() < kPath && g_count < std::size(g_links)) std::memcpy(g_links[g_count++], link.c_str(), link.size() + 1);
        }
    }
    if (g_count) for (int sig : {SIGINT, SIGTERM}) handle_signal(sig, asked_to_end, SA_RESTART);
}

}  // namespace pn
