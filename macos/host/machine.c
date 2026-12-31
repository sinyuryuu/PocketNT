#include "machine.h"

#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <libkrun.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char** environ;

pid_t machine_start(const struct machine* m, int lock) {
    char self[PATH_MAX + 16], log[PATH_MAX + 16], number[16];
    snprintf(self, sizeof self, "%s/pocketnt", m->home);
    snprintf(log, sizeof log, "%s/log", m->folder);
    snprintf(number, sizeof number, "%d", lock);
    posix_spawn_file_actions_t files;
    posix_spawnattr_t how;
    posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_addopen(&files, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&files, 1, log, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    posix_spawn_file_actions_adddup2(&files, 1, 2);
    posix_spawn_file_actions_addinherit_np(&files, lock);
    posix_spawnattr_init(&how);
    sigset_t none, all;
    sigemptyset(&none);
    sigfillset(&all);
    posix_spawnattr_setsigmask(&how, &none);
    posix_spawnattr_setsigdefault(&how, &all);
    // Nothing of what the caller has open: who waits for the end of a pipe would wait for the machine's.
    posix_spawnattr_setflags(&how, POSIX_SPAWN_SETSID | POSIX_SPAWN_CLOEXEC_DEFAULT | POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
    char* args[] = {self, "--machine", (char*)m->disk, (char*)m->folder, number, NULL};
    pid_t p = 0;
    const int e = posix_spawn(&p, self, &files, &how, args, environ);
    if (e) fail("%s: %s", self, strerror(e));
    posix_spawn_file_actions_destroy(&files);
    posix_spawnattr_destroy(&how);
    return p;
}

// libkrun is loaded only here, not by each program that asks for something.
static void* g_krun;

static void* function(const char* name) {
    void* f = dlsym(g_krun, name);
    if (!f) fail("libkrun has no %s", name);
    return f;
}

static bool add_text(void* text, KrunStr s) {
    const size_t have = strlen(text), room = 500 - have;
    snprintf((char*)text + have, room, "%.*s", (int)s.len, s.data);
    return true;
}

static void check(KrunError e, const char* what) {
    if (!e) return;
    char text[512] = "";
    KrunPushStrVtable way = {._num_slots = 1, .push = add_text};
    KrunVtableHandle writer = KRUN_TEMP_OBJ(KRUN_PUSH_STR_TYPE_TAG, &way, text);
    ((krun_error_message_fn)function("krun_error_message"))(e, &writer);
    fail("%s: %s", what, text);
}

#define KRUN(name, ...) ((krun_##name##_fn)function("krun_" #name))(__VA_ARGS__)
// For those whose last argument is where an error goes.
#define TRY(name, ...)                                                  \
    ({                                                                  \
        KrunError e_ = NULL;                                            \
        __auto_type r_ = KRUN(name, __VA_ARGS__ __VA_OPT__(, ) &e_);    \
        check(e_, "krun_" #name);                                       \
        r_;                                                             \
    })

static long setting(const char* name, long low, long high, long usual) {
    const char* v = getenv(name);
    if (!v || !*v) return usual;
    char* end;
    const long n = strtol(v, &end, 10);
    if (*end || n < low || n > high) fail("%s is %s, but has to be from %ld to %ld", name, v, low, high);
    return n;
}

_Noreturn void machine_run(const char* self, const char* disk, const char* folder, int lock) {
    fcntl(lock, F_SETFD, FD_CLOEXEC);  // stays open here for as long as the machine runs
    char lib[PATH_MAX];
    snprintf(lib, sizeof lib, "%s", self);
    snprintf(strrchr(lib, '/'), 8, "/lib");
    char krun[PATH_MAX + 32], kernel[PATH_MAX + 32], files[PATH_MAX + 32], proxy[PATH_MAX + 32];
    snprintf(krun, sizeof krun, "%s/libkrun.dylib", lib);
    snprintf(kernel, sizeof kernel, "%s/linux", lib);
    snprintf(files, sizeof files, "%s/linux.files", lib);
    snprintf(proxy, sizeof proxy, "%s/gvproxy", lib);
    char net[PATH_MAX + 16], door[PATH_MAX + 16], console[PATH_MAX + 16], sound[PATH_MAX + 16], gpu[PATH_MAX + 16], drawer[PATH_MAX + 32];
    snprintf(net, sizeof net, "%s/net", folder);
    snprintf(door, sizeof door, "%s/door", folder);
    snprintf(console, sizeof console, "%s/console", folder);
    snprintf(sound, sizeof sound, "%s/sound", folder);
    snprintf(gpu, sizeof gpu, "%s/gpu", folder);
    snprintf(drawer, sizeof drawer, "%s/pntgpu", lib);
    unlink(net), unlink(door), unlink(console);
    // libkrun makes a socket there, whose path must be short.
    setenv("TMPDIR", folder, 1);
    chdir("/");

    uint64_t memory = 0;
    int processors = 1;
    size_t n = sizeof memory;
    sysctlbyname("hw.memsize", &memory, &n, NULL, 0);
    n = sizeof processors;
    sysctlbyname("hw.ncpu", &processors, &n, NULL, 0);
    // What the Linux does not use is the Mac's, so this is only the most it can take.
    const long own = (long)(memory >> 30), usual = own / 4 < 2 ? 2 : own / 4 > 8 ? 8 : own / 4;
    const long gigabytes = setting("POCKETNT_MEMORY", 1, own, usual), idle = setting("POCKETNT_IDLE", 0, 1000000, 60);
    const long cpus = setting("POCKETNT_CPUS", 1, processors, processors > 64 ? 64 : processors);
    if (!(g_krun = dlopen(krun, RTLD_NOW | RTLD_LOCAL))) fail("%s", dlerror());

    // The network. It ends with this process, however that ends.
    char listen[PATH_MAX + 32];
    snprintf(listen, sizeof listen, "unixgram://%s", net);
    char* args[] = {proxy, "-listen-vfkit", listen, "-ssh-port", "-1", NULL};
    pid_t gvproxy = 0;
    const int e = posix_spawn(&gvproxy, proxy, NULL, NULL, args, environ);
    if (e) fail("%s: %s", proxy, strerror(e));
    int alive[2];
    if (pipe(alive) != 0) fail("pipe: %s", strerror(errno));
    if (fork() == 0) {
        for (int i = 0; i < 256; i++) if (i != alive[0]) close(i);
        // macOS removes temporary files that nobody has touched for days. The sockets are among them.
        struct pollfd p = {alive[0], POLLIN, 0};
        while (poll(&p, 1, 3600 * 1000) <= 0) utimes(net, NULL), utimes(door, NULL), utimes(console, NULL), utimes(sound, NULL), utimes(gpu, NULL), utimes(folder, NULL);
        kill(gvproxy, SIGTERM);
        _exit(0);
    }
    close(alive[0]);
    fcntl(alive[1], F_SETFD, FD_CLOEXEC);
    struct stat st;
    for (int i = 0; stat(net, &st) != 0; i++) {
        if (i == 5000 || waitpid(gvproxy, NULL, WNOHANG) != 0) fail("gvproxy did not start");
        usleep(1000);
    }

    signal(SIGPIPE, SIG_IGN);  // of the sockets, whose other sides hang up when they like
    TRY(init_log, 2, KRUN_LOG_LEVEL_WARN, KRUN_LOG_STYLE_NEVER, 0);
    const KrunMmioDeviceManager devices = KRUN(mmio_device_manager_new);

    const int output = open(console, O_WRONLY | O_CREAT | O_TRUNC, 0600), nothing = open("/dev/null", O_RDONLY);
    const KrunConsoleBuilder consoles = KRUN(console_device_builder);
    TRY(console_builder_add_default_console, consoles, nothing, output, output);
    KRUN(device_manager_add, devices, TRY(console_builder_build, consoles));

    const KrunBlockDevice windows = TRY(block_device_new, KRUN_STR("windows"), KRUN_PATH(disk), KRUN_DISK_FORMAT_RAW);
    KRUN(block_device_set_parallel_reads, windows, true);
    KRUN(device_manager_add, devices, windows);

    // The Mac's folders, at the same paths there: what a path means does not depend on who reads it. All files are the
    // user's there, and are written as the user here.
    static const char* const folders[][2] = {{"users", "/Users"}, {"volumes", "/Volumes"}, {"private", "/private"}};
    for (size_t i = 0; i < sizeof folders / sizeof *folders; i++) {
        const KrunFsDevice f = TRY(fs_device_new, KRUN_STR(folders[i][0]), KRUN_PATH(folders[i][1]));
        TRY(fs_device_set_permission_semantics, f, KRUN_PERMISSION_SEMANTICS_LINUX_SIMPLIFIED_FIXED_OWNER);
        TRY(fs_device_set_fixed_owner, f, getuid(), getgid());
        // Others here change files while programs there run, and what is read has to be what is there now.
        TRY(fs_device_set_cache_policy, f, KRUN_CACHE_POLICY_KEEP_UNCHANGED);
        // Names are remembered for a tenth of a second, which is long for a program that opens many files, one after the other.
        TRY(fs_device_set_cache_timeouts, f, 100, 0);
        KRUN(device_manager_add, devices, f);
    }

    // Its files are memory of both: what programs there draw is in it (../protocol.h). Whatever is left in it is of a machine that has ended.
    char shared[PATH_MAX + 16];
    snprintf(shared, sizeof shared, "%s/shared", folder);
    mkdir(shared, 0700);
    DIR* left = opendir(shared);
    for (struct dirent* e; left && (e = readdir(left));) if (e->d_name[0] != '.') unlinkat(dirfd(left), e->d_name, 0);
    if (left) closedir(left);
    const bool has_gpu = gpu_begin(gpu, drawer, shared);
    const KrunFsDevice s = TRY(fs_device_new, KRUN_STR("shared"), KRUN_PATH(shared));
    TRY(fs_device_set_permission_semantics, s, KRUN_PERMISSION_SEMANTICS_LINUX_SIMPLIFIED_FIXED_OWNER);
    TRY(fs_device_set_fixed_owner, s, getuid(), getgid());
    KRUN(fs_device_set_dax_window_size, s, has_gpu ? 4ull << 30 : 256ull << 20);
    KRUN(device_manager_add, devices, s);

    const uint8_t mac[6] = {0x5a, 0x94, 0xef, 0xe4, 0x0c, 0xee};  // to which gvproxy gives 192.168.127.2
    const uint32_t features = 1u << 0 | 1u << 1 | 1u << 7 | 1u << 10 | 1u << 11 | 1u << 14;  // checksums and segments, both ways
    KRUN(device_manager_add, devices, TRY(net_device_new_unixgram_path, KRUN_STR("net"), KRUN_PATH(net), mac, features, KRUN_NET_FLAGS_VFKIT));

    const KrunVsockDevice vsock = TRY(vsock_device_new, 3, 0);
    KRUN(vsock_device_add_unix_port, vsock, PNT_PORT, KRUN_PATH(door), true);
    KRUN(vsock_device_add_unix_port, vsock, PNT_SOUND_PORT, KRUN_PATH(sound), false);
    sound_begin(sound);
    if (has_gpu) KRUN(vsock_device_add_unix_port, vsock, PNT_GPU_PORT, KRUN_PATH(gpu), false);
    KRUN(device_manager_add, devices, vsock);
    KRUN(device_manager_add, devices, TRY(rng_device_new));
    const KrunBalloonDevice balloon = TRY(balloon_device_new);
    KRUN(balloon_device_set_free_page_reporting_mode, balloon, KRUN_FREE_PAGE_REPORTING_MODE_REPLACE);
    KRUN(device_manager_add, devices, balloon);

    char line[256];
    snprintf(line, sizeof line, "console=hvc0 rdinit=/init quiet panic=-1 pnt_idle=%ld pnt_uid=%u pnt_time=%ld%s", idle, getuid(), time(NULL), has_gpu ? " pnt_gpu=1" : "");
    const KrunVmmBuilder machine = KRUN(vmm_builder_new);
    TRY(vmm_builder_vcpus, machine, (uint8_t)cpus);
    TRY(vmm_builder_ram_mib, machine, (uint32_t)(gigabytes << 10));
    KRUN(vmm_builder_payload, machine, TRY(payload_load_external, KRUN_PATH(kernel), KRUN_KERNEL_FORMAT_RAW, KRUN_PATH(files), KRUN_STR(line)));
    KRUN(vmm_builder_devices, machine, devices);
    const KrunVmm vm = TRY(vmm_builder_build, machine);
    TRY(vmm_run_and_exit, vm);  // ends this process when the Linux turns itself off
    exit(1);
}
