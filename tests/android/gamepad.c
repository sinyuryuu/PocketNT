// A game controller for tests, plugged into a real phone: adb's shell may make input devices through /dev/uhid. It is what an Xbox
// controller is over Bluetooth, so Android's own driver and key layout apply, and the motors come back as output reports.
//
//   gamepad < commands      each line is one state: BUTTONS LT RT LX LY RX RY HAT, or "wait MILLISECONDS"
//
// BUTTONS: 1 A, 2 B, 4 X, 8 Y, 16 LB, 32 RB, 64 back, 128 start, 256 and 512 the sticks. LT, RT: 0 to 1023. LX to RY: 0 to 65535,
// up and left are 0. HAT: 0 nothing, 1 up and on clockwise to 8. The controller is gone at the end of the commands.
#include <fcntl.h>
#include <linux/uhid.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static const unsigned char kDescriptor[] = {
    0x05, 0x01, 0x09, 0x05, 0xA1, 0x01, 0x85, 0x01,                                      // a gamepad, report 1
    0x15, 0x00, 0x27, 0xFF, 0xFF, 0x00, 0x00, 0x75, 0x10, 0x95, 0x04,                    // four of 16 bits:
    0x09, 0x30, 0x09, 0x31, 0x09, 0x33, 0x09, 0x34, 0x81, 0x02,                          // X, Y, Rx, Ry
    0x26, 0xFF, 0x03, 0x95, 0x02, 0x09, 0x32, 0x09, 0x35, 0x81, 0x02,                    // Z and Rz, the triggers
    0x15, 0x01, 0x25, 0x08, 0x35, 0x00, 0x46, 0x3B, 0x01, 0x65, 0x14, 0x75, 0x08, 0x95, 0x01, 0x09, 0x39, 0x81, 0x42,  // the hat
    0x65, 0x00, 0x05, 0x09, 0x19, 0x01, 0x29, 0x0A, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x0A, 0x81, 0x02,        // ten buttons
    0x95, 0x06, 0x81, 0x03,
    0x05, 0x0F, 0x09, 0x21, 0x85, 0x03, 0xA1, 0x02, 0x09, 0x97, 0x15, 0x00, 0x25, 0x64, 0x75, 0x08, 0x95, 0x08, 0x91, 0x02, 0xC0,  // motors
    0xC0};

static void listen_for(int fd, int ms) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    const long long end = t.tv_sec * 1000LL + t.tv_nsec / 1000000 + ms;
    for (;;) {
        clock_gettime(CLOCK_MONOTONIC, &t);
        const long long left = end - (t.tv_sec * 1000LL + t.tv_nsec / 1000000);
        struct pollfd p = {fd, POLLIN, 0};
        if (left <= 0 || poll(&p, 1, (int)left) <= 0) return;
        struct uhid_event e;
        if (read(fd, &e, sizeof e) <= 0) return;
        if (e.type == UHID_OUTPUT && e.u.output.size >= 6)  // {3, which motors, the triggers', heavy, light, ...}
            printf("motors %d %d\n", e.u.output.data[4], e.u.output.data[5]), fflush(stdout);
    }
}

int main(void) {
    const int fd = open("/dev/uhid", O_RDWR | O_CLOEXEC);
    if (fd < 0) return perror("/dev/uhid"), 1;
    struct uhid_event e;
    memset(&e, 0, sizeof e);
    e.type = UHID_CREATE2;
    strcpy((char*)e.u.create2.name, "PocketNT test controller");
    memcpy(e.u.create2.rd_data, kDescriptor, e.u.create2.rd_size = sizeof kDescriptor);
    e.u.create2.bus = 5;  // Bluetooth
    e.u.create2.vendor = 0x045E;
    e.u.create2.product = 0x02E0;
    if (write(fd, &e, sizeof e) != sizeof e) return perror("create"), 1;
    listen_for(fd, 1500);
    char line[256];
    while (fgets(line, sizeof line, stdin)) {
        int v[8];
        if (sscanf(line, "wait %d", &v[0]) == 1) {
            listen_for(fd, v[0]);
            continue;
        }
        if (sscanf(line, "%d %d %d %d %d %d %d %d", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]) != 8) continue;
        const int order[6] = {v[3], v[4], v[5], v[6], v[1], v[2]};
        memset(&e, 0, sizeof e);
        e.type = UHID_INPUT2;
        unsigned char* r = e.u.input2.data;
        r[0] = 1;
        for (int i = 0; i < 6; ++i) r[1 + i * 2] = (unsigned char)order[i], r[2 + i * 2] = (unsigned char)(order[i] >> 8);
        r[13] = (unsigned char)v[7], r[14] = (unsigned char)v[0], r[15] = (unsigned char)(v[0] >> 8);
        e.u.input2.size = 16;
        if (write(fd, &e, sizeof e) != sizeof e) return perror("input"), 1;
        listen_for(fd, 20);
    }
    return 0;
}
