// Textures that several devices of a program use, and the keyed mutexes that say whose turn it is. Qt's web pages
// are drawn by one device and shown by another, for one.
//
// Objects belong to a process. A handle that another process is given makes them there anew, on memory that both have (gpu::Exchange):
// the driver of each brings its image there and takes what the other has drawn. The older kind of number is for one process only.
#include <fcntl.h>
#include <linux/futex.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstring>

#include "../log.hpp"
#include "../syscall.hpp"
#include "../vm.hpp"
#include "dxgk.hpp"
#include "gpu.hpp"
#include "win32k.hpp"
#include "window.hpp"

namespace pn::win32k {
using namespace dxgk;

namespace {

std::shared_ptr<Object> of_type(const std::vector<std::shared_ptr<Object>>& all, Object::Type type) {
    for (auto& o : all)
        if (o->type == type) return o;
    return nullptr;
}

u32 driver_bytes(const Object& r) {
    u32 n = 0;
    for (auto& a : r.whole) n += u32(a->driver.size());
    return n;
}

// Gives as much as there is room for, and how much there is.
void give_back(const std::vector<u8>& data, u64 to, u32& size) {
    if (to && size) std::memcpy(gp<void>(to), data.data(), std::min<size_t>(size, data.size()));
    size = u32(data.size());
}

// Where the fields of the calls lie: those for handles, and the older ones for global numbers.
struct Fields { u32 count, infos, runtime, runtime_size, driver, driver_size, all, all_size, resource; };

// entry: how long one of D3DDDI_OPENALLOCATIONINFO or its successor is; both begin {hAllocation, data*@8, size@0x10}
NTSTATUS open_resource(u64 p, const std::shared_ptr<Object>& r, const Fields& f, u32 entry) {
    u32 n = u32(r->whole.size()), all = driver_bytes(*r);
    if (*gp<u32>(p + f.count) < n || *gp<u32>(p + f.all_size) < all || *gp<u32>(p + f.driver_size) < r->driver.size()) return st::BUFFER_TOO_SMALL;
    auto mine = std::make_shared<Object>();
    mine->type = Object::Resource;
    mine->whole = r->whole;
    mine->crossing = r->crossing;
    mine->runtime = r->runtime;
    mine->driver = r->driver;
    u64 info = *gp<u64>(p + f.infos), to = *gp<u64>(p + f.all);
    for (auto& a : r->whole) {
        std::memset(gp<void>(info), 0, entry);
        mine->parts.push_back(*gp<u32>(info) = add(a));
        std::memcpy(gp<void>(to), a->driver.data(), a->driver.size());
        *gp<u64>(info + 8) = to;
        *gp<u32>(info + 0x10) = u32(a->driver.size());
        to += a->driver.size();
        info += entry;
    }
    give_back(r->runtime, *gp<u64>(p + f.runtime), *gp<u32>(p + f.runtime_size));
    give_back(r->driver, *gp<u64>(p + f.driver), *gp<u32>(p + f.driver_size));
    *gp<u32>(p + f.count) = n;
    *gp<u32>(p + f.all_size) = all;
    *gp<u32>(p + f.resource) = add(mine);
    return st::SUCCESS;
}

}  // namespace

// D3DKMT_QUERYRESOURCEINFOFROMNTHANDLE {hDevice, handle@8, runtime data*@0x10, size@0x18, the allocations' data@0x1C,
// the resource's@0x20, allocations@0x24}
NTSYS(NtGdiDdDDIQueryResourceInfoFromNtHandle) {
    u64 p = c.arg(0);
    if (!p) return st::INVALID_PARAMETER;
    NTSTATUS s = st::INVALID_HANDLE;
    auto r = of_type(shared_objects(*gp<u64>(p + 8), s), Object::Resource);
    if (!r) return nt_success(s) ? st::INVALID_PARAMETER : s;
    give_back(r->runtime, *gp<u64>(p + 0x10), *gp<u32>(p + 0x18));
    *gp<u32>(p + 0x1C) = driver_bytes(*r);
    *gp<u32>(p + 0x20) = u32(r->driver.size());
    *gp<u32>(p + 0x24) = u32(r->whole.size());
    return st::SUCCESS;
}
// D3DKMT_QUERYRESOURCEINFO {hDevice, hGlobalShare, runtime data*@8, size@0x10, the allocations' data@0x14, the resource's@0x18,
// allocations@0x1C}
NTSYS(NtGdiDdDDIQueryResourceInfo) {
    u64 p = c.arg(0);
    auto r = p ? find_global(gp<u32>(p)[1], Object::Resource) : nullptr;
    if (!r) return st::INVALID_PARAMETER;
    give_back(r->runtime, *gp<u64>(p + 8), *gp<u32>(p + 0x10));
    *gp<u32>(p + 0x14) = driver_bytes(*r);
    *gp<u32>(p + 0x18) = u32(r->driver.size());
    *gp<u32>(p + 0x1C) = u32(r->whole.size());
    return st::SUCCESS;
}

// D3DKMT_OPENRESOURCEFROMNTHANDLE: the fields below, then hKeyedMutex@0x54, its runtime data*@0x58, size@0x60, hSyncObject@0x64
NTSYS(NtGdiDdDDIOpenResourceFromNtHandle) {
    u64 p = c.arg(0);
    if (!p) return st::INVALID_PARAMETER;
    NTSTATUS s = st::INVALID_HANDLE;
    auto all = shared_objects(*gp<u64>(p + 8), s);
    auto r = of_type(all, Object::Resource), mutex = of_type(all, Object::KeyedMutex), fence = of_type(all, Object::Fence);
    if (!r) return nt_success(s) ? st::INVALID_PARAMETER : s;
    s = open_resource(p, r, {0x10, 0x18, 0x28, 0x20, 0x38, 0x30, 0x48, 0x40, 0x50}, 0x50);
    if (!nt_success(s)) return s;
    *gp<u32>(p + 0x54) = mutex ? add(mutex) : 0;
    if (mutex) {
        std::lock_guard lk(g_mu);
        give_back(mutex->runtime, *gp<u64>(p + 0x58), *gp<u32>(p + 0x60));
    }
    *gp<u32>(p + 0x64) = fence ? add(fence) : 0;
    return st::SUCCESS;
}
// D3DKMT_OPENRESOURCE {hDevice, hGlobalShare, ...}
static NTSTATUS open_global(u64 p, u32 entry) {
    auto r = p ? find_global(gp<u32>(p)[1], Object::Resource) : nullptr;
    return r ? open_resource(p, r, {8, 0x10, 0x18, 0x20, 0x28, 0x30, 0x38, 0x40, 0x44}, entry) : st::INVALID_PARAMETER;
}
NTSYS(NtGdiDdDDIOpenResource) { return open_global(c.arg(0), 0x18); }
NTSYS(NtGdiDdDDIOpenResource2) { return open_global(c.arg(0), 0x50); }

// ---- keyed mutexes ------------------------------------------------------------------------

namespace {

NTSTATUS create_mutex(u64 p, bool later) {
    if (!p) return st::INVALID_PARAMETER;
    auto o = std::make_shared<Object>();
    o->type = Object::KeyedMutex;
    o->key = *gp<u64>(p);
    bool by_handle = false;
    if (later) {
        if (u64 data = *gp<u64>(p + 0x10)) o->runtime.assign(gp<u8>(data), gp<u8>(data) + *gp<u32>(p + 0x18));
        by_handle = *gp<u32>(p + 0x1C) & 1;  // NtSecuritySharing
    }
    *gp<u32>(p + 8) = by_handle ? 0 : add_global(o);
    *gp<u32>(p + 0xC) = add(o);
    return st::SUCCESS;
}

NTSTATUS open_mutex(const std::shared_ptr<Object>& o, u64 to, u64 data, u32 size) {
    if (!o) return st::INVALID_PARAMETER;
    *gp<u32>(to) = add(o);
    std::lock_guard lk(g_mu);
    if (data) give_back(o->runtime, data, size);
    return st::SUCCESS;
}

// ---- between processes ----

using gpu::Exchange;

bool gone(u32 pid) { return kill(pid_t(pid), 0) != 0 && errno == ESRCH; }

// The state of a mutex that several processes have, for as long as this is there. Who ended in here held it for no reason.
struct Guarded {
    Exchange& x;
    explicit Guarded(Exchange& x) : x(x) {
        const u32 me = u32(getpid());
        for (u32 tries = 0;; ++tries) {
            u32 seen = 0;
            if (__atomic_compare_exchange_n(&x.guard, &seen, me, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return;
            if (tries > 50) usleep(200);
            if (tries > 100 && seen != me && gone(seen) && __atomic_compare_exchange_n(&x.guard, &seen, me, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return;
        }
    }
    ~Guarded() { __atomic_store_n(&x.guard, 0, __ATOMIC_RELEASE); }
};

void its_turn(Exchange& x) {
    __atomic_fetch_add(&x.turns, 1, __ATOMIC_SEQ_CST);
    syscall(SYS_futex, &x.turns, FUTEX_WAKE, INT32_MAX, nullptr, nullptr, 0);
}

// Direct3D gives the mutex back first and has the driver flush then; the GPU of who gets it waits for a fence until that is drawn. Here
// it is this wait: until the other's driver has brought the pixels. It does so at once, so that one that takes long has been stopped.
void wait_for_pixels(Exchange& x) {
    u32 who = 0;
    for (int i = 0; i < 10'000; ++i) {
        who = __atomic_load_n(&x.drawing, __ATOMIC_ACQUIRE);
        if (!who || who == current_pid()) return;
        usleep(100);
    }
    __atomic_compare_exchange_n(&x.drawing, &who, 0, false, __ATOMIC_RELEASE, __ATOMIC_RELAXED);  // once is enough
}

// left: how long to wait, in 100 ns; negative: for ever
NTSTATUS acquire_crossed(Exchange& x, u64 key, i64 left) {
    using clock = std::chrono::steady_clock;
    const auto end = clock::now() + std::chrono::microseconds(std::max<i64>(left, 0) / 10);
    for (;;) {
        const u32 seen = __atomic_load_n(&x.turns, __ATOMIC_SEQ_CST);
        {
            Guarded g(x);
            // Who had it has ended: nobody knows what is in the texture, and Direct3D says so to the program.
            const bool lost = x.held && gone(x.held);
            if (lost || (!x.held && x.key == key)) {
                x.held = u32(getpid());
                return lost ? st::ABANDONED : st::SUCCESS;
            }
        }
        i64 wait = 100'000;  // microseconds; then it looks whether the other is still there
        if (left >= 0) {
            const i64 rest = std::chrono::duration_cast<std::chrono::microseconds>(end - clock::now()).count();
            if (rest <= 0) return st::TIMEOUT;
            wait = std::min(wait, rest);
        }
        const timespec t{0, long(wait * 1000)};
        syscall(SYS_futex, &x.turns, FUTEX_WAIT, seen, &t, nullptr, 0);
    }
}

// {hKeyedMutex, key@8, timeout*@0x10, fence value@0x18 out, runtime data*@0x20, size@0x28}
NTSTATUS acquire(u64 p, bool later) {
    auto o = p ? find(*gp<u32>(p), Object::KeyedMutex) : nullptr;
    if (!o) return st::INVALID_PARAMETER;
    u64 key = *gp<u64>(p + 8);
    i64 left = -1;
    if (u64 t = *gp<u64>(p + 0x10)) {
        i64 at = *gp<i64>(t);  // in 100 ns, negative from now on
        timespec now;
        clock_gettime(CLOCK_REALTIME, &now);
        left = std::max<i64>(at <= 0 ? -at : at - (i64(now.tv_sec) * 10'000'000 + now.tv_nsec / 100 + 116444736000000000), 0);
    }
    const auto began = std::chrono::steady_clock::now();
    NTSTATUS s = st::SUCCESS;
    if (duplicate_frame(o, key, left, s)) {
        if (!nt_success(s) || s == st::TIMEOUT) return s;
        // It is the program's turn now, as when another had given the mutex back with this key.
        std::lock_guard lk(g_mu);
        if (o->crossed) {
            if (auto with = o->mutex_crossing.lock()) {
                Guarded g(*with->at);
                if (!with->at->held) with->at->key = key;
            }
        } else if (!o->held) {
            o->key = key;
        }
    }
    std::unique_lock lk(g_mu);
    auto free = [&] { return o->crossed || (!o->held && o->key == key); };
    if (left < 0) g_work_done.wait(lk, free);
    else if (!g_work_done.wait_for(lk, std::chrono::microseconds(left / 10), free)) return st::TIMEOUT;
    if (o->crossed) {
        auto with = o->mutex_crossing.lock();
        if (!with) return st::INVALID_PARAMETER;  // its texture is gone
        lk.unlock();
        if (left >= 0) left = std::max<i64>(left - std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - began).count() * 10, 0);
        s = acquire_crossed(*with->at, key, left);
        if (s == st::TIMEOUT) return s;
        wait_for_pixels(*with->at);
        lk.lock();
        const Exchange& x = *with->at;
        o->fence = x.fence;
        o->runtime.assign(x.data, x.data + std::min<size_t>(x.data_size, sizeof x.data));
    } else {
        o->held = true;
    }
    *gp<u64>(p + 0x18) = o->fence;
    if (later && *gp<u64>(p + 0x20)) {
        u32 size = *gp<u32>(p + 0x28);
        give_back(o->runtime, *gp<u64>(p + 0x20), size);
    }
    return s;
}

// {hKeyedMutex, key@8, fence value@0x10, runtime data*@0x18, size@0x20}
NTSTATUS release(u64 p, bool later) {
    auto o = p ? find(*gp<u32>(p), Object::KeyedMutex) : nullptr;
    if (!o) return st::INVALID_PARAMETER;
    {
        std::lock_guard lk(g_mu);
        const u64 data = later ? *gp<u64>(p + 0x18) : 0;
        if (o->crossed) {
            auto with = o->mutex_crossing.lock();
            if (!with) return st::INVALID_PARAMETER;
            Exchange& x = *with->at;
            Guarded g(x);
            if (x.held != u32(getpid())) return st::INVALID_PARAMETER;
            x.key = *gp<u64>(p + 8);
            x.fence = *gp<u64>(p + 0x10);
            if (data) x.data_size = std::min<u32>(*gp<u32>(p + 0x20), sizeof x.data), std::memcpy(x.data, gp<void>(data), x.data_size);
            x.held = 0;
            its_turn(x);
            return st::SUCCESS;
        }
        if (!o->held) return st::INVALID_PARAMETER;
        o->held = false;
        o->key = *gp<u64>(p + 8);
        o->fence = *gp<u64>(p + 0x10);
        if (data) o->runtime.assign(gp<u8>(data), gp<u8>(data) + *gp<u32>(p + 0x20));
    }
    g_work_done.notify_all();
    return st::SUCCESS;
}

// Maps the memory where the driver sees it too.
std::shared_ptr<Crossing> map_crossing(int fd, u64 size) {
    auto c = std::make_shared<Crossing>();
    u64 base = 0;
    if (!nt_success(AddressSpace::get().map_view(base, size, MEM_MAPPED, PAGE_READWRITE, fd, 0, true, nullptr))) return nullptr;
    c->at = reinterpret_cast<Exchange*>(base);
    return c;
}

}  // namespace

namespace dxgk {
Crossing::~Crossing() {
    if (at) AddressSpace::get().unmap_view(reinterpret_cast<u64>(at));
    if (fd >= 0) ::close(fd);
}
u64 crossing_of(u32 allocation) {
    auto o = find(allocation, Object::Allocation);
    if (!o) o = shared_allocation(allocation);
    std::lock_guard lk(g_mu);
    return o && o->crossing ? reinterpret_cast<u64>(o->crossing->at) : 0;
}
}  // namespace dxgk

// What stands for a texture on its way to another process; the descriptor stays this process's. -1: it cannot go. That is so for what
// WARP draws, for fences, and for resources with several allocations.
int texture_to_send(const pn::Object& handle) {
    auto all = shared_objects(handle);
    auto r = of_type(all, Object::Resource), mutex = of_type(all, Object::KeyedMutex);
    if (!r || r->whole.size() != 1) return -1;
    auto& a = *r->whole[0];
    static auto& one_at_a_time = *new std::mutex;
    std::lock_guard once(one_at_a_time);
    if (r->crossing) return r->crossing->fd;
    if (!(a.what.mips & gpu::kDirectTail) || !a.what.size) return -1;
    const std::vector<u8>* parts[] = {&r->runtime, &r->driver, &a.driver};
    Exchange x{};
    x.magic = Exchange::kMagic;
    u32 at = sizeof x;
    for (int i = 0; i < 3; ++i) x.parts[i * 2] = at, x.parts[i * 2 + 1] = u32(parts[i]->size()), at += (u32(parts[i]->size()) + 15) & ~15u;
    x.pixels = (at + 4095) & ~4095u;
    x.bytes = a.what.size;
    x.size = (x.pixels + x.bytes + 0xFFFF) & ~0xFFFFu;
    static_assert(sizeof x.what == sizeof a.what);
    std::memcpy(x.what, &a.what, sizeof x.what);
    x.version = 2;
    const int fd = int(syscall(SYS_memfd_create, "pnt-texture", 1 /*MFD_CLOEXEC*/));
    auto c = fd >= 0 && ftruncate(fd, x.size) == 0 ? map_crossing(fd, x.size) : nullptr;
    if (!c) return fd >= 0 ? ::close(fd) : 0, -1;
    c->fd = fd;
    auto* to = reinterpret_cast<u8*>(c->at);
    for (int i = 0; i < 3; ++i) std::memcpy(to + x.parts[i * 2], parts[i]->data(), parts[i]->size());
    // The driver has the picture copied to the allocation's memory whenever the program flushes.
    gpu_wait(gpu_submitted());
    std::memcpy(to + x.pixels, gp<void>(a.memory), x.bytes);
    {
        std::lock_guard lk(g_mu);
        if (mutex) {
            x.has_mutex = 1;
            x.key = mutex->key, x.fence = mutex->fence, x.held = mutex->held ? u32(getpid()) : 0;
            x.data_size = u32(std::min(mutex->runtime.size(), sizeof x.data));
            std::memcpy(x.data, mutex->runtime.data(), x.data_size);
            mutex->mutex_crossing = c, mutex->crossed = true;
        }
        std::memcpy(to, &x, sizeof x);
        r->crossing = a.crossing = c;
    }
    g_work_done.notify_all();
    gpu_crossed();
    PN_INFO("[dxgk] a texture of %ux%u, format %u, goes to another process", a.what.width, a.what.height, a.what.format);
    return fd;
}

std::shared_ptr<pn::Object> texture_received(int fd) {
    struct stat st {};
    Exchange x;
    auto refuse = [&] { return fd >= 0 ? ::close(fd) : 0, nullptr; };
    if (fd < 0 || fstat(fd, &st) || pread(fd, &x, sizeof x, 0) != sizeof x || x.magic != Exchange::kMagic || u64(st.st_size) < x.size) return refuse();
    if (u64(x.pixels) + x.bytes > x.size) return refuse();
    for (int i = 0; i < 3; ++i)
        if (u64(x.parts[i * 2]) + x.parts[i * 2 + 1] > x.pixels) return refuse();
    auto c = map_crossing(fd, x.size);
    if (!c) return refuse();
    c->fd = fd;
    const u8* from = reinterpret_cast<u8*>(c->at);
    auto part = [&](int i) { return std::vector<u8>(from + x.parts[i * 2], from + x.parts[i * 2] + x.parts[i * 2 + 1]); };
    auto r = std::make_shared<Object>(), a = std::make_shared<Object>();
    r->type = Object::Resource;
    r->runtime = part(0), r->driver = part(1);
    a->type = Object::Allocation;
    a->driver = part(2);
    std::memcpy(&a->what, x.what, sizeof x.what);
    a->what.mips &= ~gpu::kDirectTail;  // there is no such thing behind these pixels
    a->memory = reinterpret_cast<u64>(from) + x.pixels, a->size = x.bytes;
    r->crossing = a->crossing = c;
    r->whole.push_back(a);
    std::vector<std::shared_ptr<Object>> all{r};
    if (x.has_mutex) {
        auto m = std::make_shared<Object>();
        m->type = Object::KeyedMutex;
        m->runtime.assign(x.data, x.data + std::min<size_t>(x.data_size, sizeof x.data));
        m->mutex_crossing = c, m->crossed = true;
        all.push_back(m);
        // Direct3D wants one to signal and to wait for; the waiting is wait_for_pixels'.
        if (auto f = new_fence(x.fence)) all.push_back(f);
    }
    return handle_for(std::move(all));
}

// D3DKMT_CREATEKEYEDMUTEX2 {first key, hSharedHandle@8 out, hKeyedMutex@0xC out, runtime data*@0x10, size@0x18, flags@0x1C}
NTSYS(NtGdiDdDDICreateKeyedMutex) { return create_mutex(c.arg(0), false); }
NTSYS(NtGdiDdDDICreateKeyedMutex2) { return create_mutex(c.arg(0), true); }
// {hSharedHandle, hKeyedMutex@4 out, runtime data*@8, size@0x10}
NTSYS(NtGdiDdDDIOpenKeyedMutex) {
    u64 p = c.arg(0);
    return p ? open_mutex(find_global(*gp<u32>(p), Object::KeyedMutex), p + 4, 0, 0) : st::INVALID_PARAMETER;
}
NTSYS(NtGdiDdDDIOpenKeyedMutex2) {
    u64 p = c.arg(0);
    return p ? open_mutex(find_global(*gp<u32>(p), Object::KeyedMutex), p + 4, *gp<u64>(p + 8), *gp<u32>(p + 0x10)) : st::INVALID_PARAMETER;
}
// {handle, hKeyedMutex@8 out, runtime data*@0x10, size@0x18}
NTSYS(NtGdiDdDDIOpenKeyedMutexFromNtHandle) {
    u64 p = c.arg(0);
    if (!p) return st::INVALID_PARAMETER;
    NTSTATUS s = st::INVALID_HANDLE;
    return open_mutex(of_type(shared_objects(*gp<u64>(p), s), Object::KeyedMutex), p + 8, *gp<u64>(p + 0x10), *gp<u32>(p + 0x18));
}
NTSYS(NtGdiDdDDIDestroyKeyedMutex) { return c.arg(0) && drop(*gp<u32>(c.arg(0))) ? st::SUCCESS : st::INVALID_PARAMETER; }
NTSYS(NtGdiDdDDIAcquireKeyedMutex) { return acquire(c.arg(0), false); }
NTSYS(NtGdiDdDDIAcquireKeyedMutex2) { return acquire(c.arg(0), true); }
NTSYS(NtGdiDdDDIReleaseKeyedMutex) { return release(c.arg(0), false); }
NTSYS(NtGdiDdDDIReleaseKeyedMutex2) { return release(c.arg(0), true); }

}  // namespace pn::win32k
