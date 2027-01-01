// Standalone Android test: what the kernel tells the app of the pointer when somebody chooses another one in the
// Mouse settings. Build it for Android or as a static Linux program, and tests/guest/src/otherpointer.cpp for
// Windows (-luser32 -ladvapi32), and run both as the same user, in the kernel's directory:
//   ./pocketnt --root rootfs --no-console --session pnt-pointer & ./pointer pnt-pointer 'C:\t\otherpointer.exe'; kill $!
#include <poll.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

// An arrow as the app draws it, the chosen one's picture, and the app's own again for a file that is not there.
static const char* const kExpected[] = {"q 32512", "r ", "q 1", "q 32512"};
enum { kLines = sizeof kExpected / sizeof *kExpected };

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    struct sockaddr_un a = {.sun_family = AF_UNIX};
    strncpy(a.sun_path + 1, argv[1], sizeof a.sun_path - 2);
    const socklen_t size = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + strlen(a.sun_path + 1));
    int s = -1;
    for (int i = 0; i < 100 && s < 0; ++i) {
        s = socket(AF_UNIX, SOCK_STREAM, 0);
        if (connect(s, (struct sockaddr*)&a, size) == 0) break;
        close(s);
        s = -1;
        usleep(100000);
    }
    if (s < 0) return puts("no connection"), 1;
    dprintf(s, "F 1\nz 1280 800 144\ng\nr\t%s\n", argv[2]);

    static char buf[65536], line[256];  // of a picture, its start is enough
    size_t n = 0;
    int step = 0, moves = 0;
    const double end = now() + 30;
    double next = 0;
    while (now() < end && step < kLines) {
        if (now() > next) {
            dprintf(s, "m %d 250 0\n", 200 + (moves++ & 31));
            next = now() + 0.1;
        }
        struct pollfd p = {s, POLLIN, 0};
        if (poll(&p, 1, 50) <= 0) continue;
        const ssize_t got = recv(s, buf, sizeof buf, 0);
        if (got <= 0) break;
        for (ssize_t i = 0; i < got; ++i) {
            if (buf[i] != '\n') {
                if (n + 1 < sizeof line) line[n++] = buf[i];
                continue;
            }
            line[n] = 0;
            n = 0;
            if (line[0] == 'd' || line[0] == 'f') dprintf(s, "g\n");  // drawn, as the app says it
            if ((line[0] != 'q' && line[0] != 'r') || !strcmp(line, "q 0")) continue;  // 0: nothing is there yet
            printf("%.16s\n", line);
            if (step < kLines && (line[0] == 'r' ? strncmp(line, kExpected[step], 2) : strcmp(line, kExpected[step])))
                return printf("expected %s\n", kExpected[step]), 1;
            ++step;
        }
    }
    sleep(3);  // the program puts the setting back
    close(s);
    if (step < kLines) return printf("missing: %s\n", kExpected[step]), 1;
    return puts("ok"), 0;
}
