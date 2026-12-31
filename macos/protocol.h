// What the command on the Mac (host/) and the small Linux (guest/init.c) say to each other: frames of a header and
// `size` bytes, over a stream of vsock that is a Unix socket on the Mac. Both are little-endian.
#pragma once
#include <stdint.h>

#define PNT_PORT 7000u  // of vsock
// Sound has its own connections, from the Linux to the Mac (driver/sound/vsock.cpp, macos/host/sound.c): first a u32 from there, 1 to
// record, and a u32 from the Mac, how many frames later it is heard. Then the Mac asks for frames with a u32, how many, and gets
// them, stereo; or sends a u32 and so many that it has recorded, mono. 48000 a second, of 32-bit floats.
#define PNT_SOUND_PORT 7001u
// The GPU has them, too: Remote in driver/common/protocol.hpp.
#define PNT_GPU_PORT 7002u

struct pnt_frame {
    uint32_t type, size;
};

enum {
    // From the Mac.
    PNT_RUN = 1,   // struct pnt_run, then its strings, each with a 0 at its end
    PNT_INPUT,     // for the program's input; no bytes: it has ended
    PNT_SIZE,      // struct pnt_size: the terminal has another size
    PNT_SIGNAL,    // u32: a signal of Linux for the program
    PNT_TIME,      // u64: what time it is, in microseconds since 1970. The Linux stands still while the Mac sleeps
    PNT_TAKEN,     // u32: so many bytes of output are written
    PNT_STOP,      // in place of PNT_RUN: end all programs and turn the machine off
    // From the Linux.
    PNT_READY,     // the program is about to start; before this, the Mac may ask again elsewhere
    PNT_OUTPUT,    // of the program: to descriptor 1
    PNT_ERRORS,    // to descriptor 2
    PNT_TERMINAL,  // to the terminal, whichever descriptor that is: also what it shows of what is typed
    PNT_ACCEPTED,  // u32: so many bytes of input were written
    PNT_ENDED,     // u32: the exit code. The last frame
};

enum { PNT_WINDOW = 256 << 10 };  // so many bytes may be on their way in each direction, for a side that does not read
enum { PNT_FRAME_MAX = 1 << 20 };

struct pnt_size {
    uint16_t rows, columns;
};

struct pnt_run {
    uint32_t version;    // PNT_VERSION: a machine that another version has started is no use
    uint32_t uid, gid;   // of the user on the Mac, whom the files there belong to
    uint8_t terminal[3];  // whether 0, 1 and 2 are the terminal
    uint8_t plain;       // the program is one of the Linux, not for the kernel of PocketNT. 2: it has the connection for itself after PNT_READY
    struct pnt_size size;
    uint32_t arguments, variables;  // the strings: the directory, the arguments, NAME=VALUE
    uint64_t time;       // as PNT_TIME
};

// What the display of a desktop (/init display NAME) sends to the Mac, as frames, too. The other way go the session's lines as they are.
enum {
    PNT_LINE = 'l',     // a line of the session (kernel/src/win32k/host.cpp), without its end
    PNT_PICTURE = 'n',  // the name of the file in PNT_SHARED with the pictures
};
#define PNT_SHARED "/shared"  // in the Linux. On the Mac it is "shared" in the machine's folder; both have the files mapped

#define PNT_VERSION 2u
