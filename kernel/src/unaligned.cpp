#ifdef __aarch64__
#include "unaligned.hpp"

#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstring>
#include <mutex>
#include <unordered_map>

#include "image.hpp"
#include "log.hpp"
#include "oldcpu.hpp"
#include "vm.hpp"

// The encodings are those of the Arm Architecture Reference Manual (DDI 0487), "Loads and stores".

namespace pn {

namespace {

constexpr u32 kDetour = 16, kPoolBytes = 256 << 10, kPools = 32;
constexpr u32 kOften = 8;               // so many times at one place, and it is worth a detour
constexpr u64 kCache = u64(128) << 20;  // what the translator reserves for its code, in one piece
constexpr i64 kReach = i64(kCache) - 0x100;  // of a jump, less a little

struct Pool {
    std::atomic<u64> start{0};
    std::atomic<u32> used{0};  // bytes
};
Pool g_pools[kPools];
std::mutex g_lock;
std::unordered_map<u64, u64> g_detours;  // by the address of the instruction; under g_lock
std::unordered_map<u64, u32> g_stores;   // the exclusive stores in whose place a breakpoint may stand; under g_lock

constexpr u32 kStoreStop = 0xD4200000 | 0xF7A1 << 5;  // brk
constexpr u32 kLoopReach = 32;                        // instructions from an exclusive load to its store
bool is_exclusive_load(u32 w) { return (w & 0x3FFF7C00) == 0x085F7C00; }    // LDXR, LDAXR
bool is_exclusive_store(u32 w) { return (w & 0x3FE07C00) == 0x08007C00; }  // STXR, STLXR

// What an exclusive load of this thread found, for the store that follows it.
struct Loaded {
    u64 at, value;
    u32 bytes;
};
thread_local Loaded t_loaded;

// The ones with an offset: STLUR, LDAPUR, and the loads that extend the sign, of which not every size has both.
bool has_offset(u32 w) { return (w & 0x3F200C00) == 0x19000000 && (w >> 22 & 3) + (w >> 30) < 5; }
bool is_load(u32 w) {  // LDAR, LDAPR, LDAPUR
    return (w & 0x3FFFFC00) == 0x08DFFC00 || (w & 0x3FFFFC00) == 0x38BFC000 || (has_offset(w) && (w >> 22 & 3));
}
bool is_store(u32 w) { return (w & 0x3FFFFC00) == 0x089FFC00 || (has_offset(w) && !(w >> 22 & 3)); }  // STLR, STLUR
// The same access without an order: LDUR or STUR and their like, which differ in these bits only, or LDR or STR.
u32 plain_of(u32 w) { return has_offset(w) ? (w & ~0x3F000000u) | 0x38000000 : (w & 0xC00003FF) | (is_load(w) ? 0x39400000 : 0x39000000); }
u32 word_at(u64 at) { return __atomic_load_n(gp<u32>(at), __ATOMIC_ACQUIRE); }
u32 jump(u64 from, u64 to) { return 0x14000000 | (u32(i64(to - from) / 4) & 0x3FFFFFF); }
u64 target(u64 at, u32 w) { return at + u64(i64(i32(w << 6) >> 6) * 4); }

// Replace one instruction word safely, handling kernels that disallow /proc/self/mem writes
// and Android's restriction against executing modified file-backed pages.
static bool remap_patched_page(u64 at, u32 w) {
    const u64 page = align_down(at, kPage);
    void* room = mmap(nullptr, 3 * kPage, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (room == MAP_FAILED) return false;
    u8* p = static_cast<u8*>(room) + kPage;
    bool ok = false;
    if (mprotect(p, kPage, PROT_READ | PROT_WRITE) == 0) {
        std::memcpy(p, gp<void>(page), kPage);
        std::memcpy(p + (at - page), &w, 4);
        __builtin___clear_cache(reinterpret_cast<char*>(p), reinterpret_cast<char*>(p + kPage));
        if (mprotect(p, kPage, PROT_READ | PROT_EXEC) == 0 &&
            mremap(p, kPage, kPage, MREMAP_MAYMOVE | MREMAP_FIXED, gp<void>(page)) != MAP_FAILED) {
            ok = true;
        }
    }
    if (ok) {
        munmap(room, kPage);
        munmap(p + kPage, kPage);
        __builtin___clear_cache(gp<char>(at), gp<char>(at + 4));
    } else {
        munmap(room, 3 * kPage);
    }
    return ok;
}

static int win_prot_to_host(u32 prot) {
    switch (prot & 0xFF) {
    case PAGE_EXECUTE: return PROT_EXEC;
    case PAGE_EXECUTE_READ: return PROT_READ | PROT_EXEC;
    case PAGE_EXECUTE_READWRITE:
    case PAGE_EXECUTE_WRITECOPY: return PROT_READ | PROT_WRITE | PROT_EXEC;
    case PAGE_READONLY: return PROT_READ;
    case PAGE_READWRITE:
    case PAGE_WRITECOPY: return PROT_READ | PROT_WRITE;
    default: return PROT_READ | PROT_EXEC;
    }
}

void put_word(u64 at, u32 w) {
    MemInfo m{};
    const bool known = AddressSpace::get().query(at, m);
    if (known && m.Type == MEM_IMAGE) {
        remap_patched_page(at, w);
        return;
    }
    static const int fd = ::open("/proc/self/mem", O_RDWR | O_CLOEXEC);
    if (fd >= 0 && pwrite(fd, &w, 4, static_cast<off_t>(at)) == 4) {
        __builtin___clear_cache(gp<char>(at), gp<char>(at + 4));
        return;
    }
    const u64 page = align_down(at, kPage);
    const int orig = known ? win_prot_to_host(m.Protect) : (PROT_READ | PROT_EXEC);
    if (orig & PROT_WRITE) {
        __atomic_store_n(gp<u32>(at), w, __ATOMIC_RELEASE);
        __builtin___clear_cache(gp<char>(at), gp<char>(at + 4));
        return;
    }
    if (mprotect(gp<void>(page), kPage, PROT_READ | PROT_WRITE | PROT_EXEC) == 0) {
        __atomic_store_n(gp<u32>(at), w, __ATOMIC_RELEASE);
        __builtin___clear_cache(gp<char>(at), gp<char>(at + 4));
        mprotect(gp<void>(page), kPage, orig);
        return;
    }
    remap_patched_page(at, w);
}

bool in_pool(u64 at) {
    for (Pool& p : g_pools) {
        const u64 start = p.start.load();
        if (!start) return false;
        if (at >= start && at < start + kPoolBytes) return true;
    }
    return false;
}

u64 new_pool(Pool& p, u64 lowest, u64 highest) {
    VmPlacement near;
    near.lowest = lowest;
    near.highest = highest;
    u64 start = 0, size = kPoolBytes;
    if (!nt_success(AddressSpace::get().allocate(start, size, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE, near))) return 0;
    p.start.store(start);
    return start;
}

// Room for one more that pc can jump to, or 0.
u64 room_near(u64 pc) {
    static std::unordered_map<u64, u32> none;  // where nothing was free, by 16 MB: the search is slow, and seldom has another result later
    for (Pool& p : g_pools) {
        u64 start = p.start.load();
        if (!start) {
            if (u32& n = none[pc >> 24]; n && n++ % 1024) return 0;
            start = new_pool(p, pc > u64(kReach) + 0x10000 ? align_up(pc - kReach, 0x10000) : 0x10000, align_down(pc + kReach, 0x10000) - 1);
            if (!start) return none[pc >> 24] = 1, 0;
        }
        const u32 used = p.used.load();  // under g_lock
        const i64 way = i64(start + used - pc);
        if (used >= kPoolBytes || way <= -kReach || way >= kReach) continue;
        p.used.store(used + kDetour);
        return start + used;
    }
    return 0;
}

}  // namespace

// Of a file that is a program's, and not the translator's.
static bool programs(u64 pc) {
    auto s = AddressSpace::get().section_at(pc);
    return s && !s->translated;
}

bool run_unaligned_exclusive(ucontext_t* uc) {
    auto& m = uc->uc_mcontext;
    const u64 pc = m.pc;
    const u32 w = word_at(pc);
    if (!is_exclusive_load(w)) return false;
    const u32 n = w >> 5 & 31, t = w & 31, bytes = 1u << (w >> 30);
    const u64 at = n == 31 ? u64(m.sp) : u64(m.regs[n]);
    auto& as = AddressSpace::get();
    if (!(at & (bytes - 1)) || !as.readable(at, bytes) || programs(pc)) return false;
    u64 store = 0;
    u32 found = 0;
    for (u64 p = pc + 4; p < pc + 4 * kLoopReach && as.readable(p, 4); p += 4) {
        const u32 s = word_at(p);
        std::lock_guard lk(g_lock);
        if (s == kStoreStop) {  // another thread's
            auto it = g_stores.find(p);
            if (it == g_stores.end()) continue;
            found = it->second;
        } else {
            found = s;
        }
        if (is_exclusive_store(found) && (found >> 5 & 31) == n && found >> 30 == w >> 30) {
            g_stores[p] = found;
            put_word(p, kStoreStop);
            store = p;
            break;
        }
    }
    if (!store) return false;
    u64 v = 0;
    std::memcpy(&v, gp<void>(at), bytes);
    std::atomic_thread_fence(std::memory_order_acquire);
    t_loaded = {at, v, bytes};
    if (t != 31) m.regs[t] = v;
    m.pc += 4;
    return true;
}

// A thread comes here from the breakpoint, or from the store itself: another thread may have put that back since, and there
// are processors that stop it for its address. By then a third thread may have the breakpoint there again, which the
// translator must not see. The instruction is put back at once, whoever got here: a thread with an aligned address, whose
// load was the processor's own, is only told that its store was not done, and finds the store in its place when it tries again.
bool run_stopped_store(ucontext_t* uc) {
    auto& m = uc->uc_mcontext;
    const u64 pc = m.pc;
    u32 w;
    {
        std::lock_guard lk(g_lock);
        auto it = g_stores.find(pc);
        if (it == g_stores.end()) return false;
        w = it->second;
        const u32 now = word_at(pc);
        if (now != w && now != kStoreStop) return false;  // other code has come here since
        if (now != w) put_word(pc, w);
    }
    const u32 s = w >> 16 & 31, n = w >> 5 & 31, t = w & 31, bytes = 1u << (w >> 30);
    const u64 at = n == 31 ? u64(m.sp) : u64(m.regs[n]);
    bool stored = false;
    if (t_loaded.at == at && t_loaded.bytes == bytes && AddressSpace::get().writable(at, bytes))
        stored = store_if_same(at, bytes, t_loaded.value, t == 31 ? 0 : u64(m.regs[t]) & (~0ull >> (64 - 8 * bytes)));
    t_loaded = {};
    if (s != 31) m.regs[s] = !stored;
    m.pc += 4;
    return true;
}

void room_for_detours(u64 base, u64 size) {
    // Translators reserve a contiguous JIT code cache whose size varies across Windows releases.
    if ((g_ec || g_wow) && size >= (u64(32) << 20) && size <= kCache) room_behind(base, size);
}

void room_behind(u64 base, u64 size) {
    std::lock_guard lk(g_lock);
    for (Pool& p : g_pools) {
        const u64 s = p.start.load();
        if (!s) break;
        const i64 lo = i64(s) - i64(base), hi = i64(s) - i64(base + size);
        if (lo > -kReach && lo < kReach && hi > -kReach && hi < kReach) return;
    }
    for (Pool& p : g_pools) {
        if (p.start.load()) continue;
        u64 start = new_pool(p, base + size, base + size + (4u << 20) - 1);
        if (!start && base > (4u << 20) + 0x10000) start = new_pool(p, base - (4u << 20), base - 1);
        if (g_verbose >= 1) logf("[trap] room for detours at %llx, behind %llx", (unsigned long long)start, (unsigned long long)base);
        return;
    }
}

void unaligned_again(u64 pc) {
    u32 w = word_at(pc);
    if (!is_load(w) && !is_store(w)) return;
    static std::atomic<u8> seen[4096];
    auto& n = seen[(pc >> 2) * 0x9E3779B97F4A7C15ull >> 52];
    if (n.fetch_add(1, std::memory_order_relaxed) + 1u < kOften) return;
    n.store(0, std::memory_order_relaxed);
    if (programs(pc)) return;
    std::lock_guard lk(g_lock);
    w = word_at(pc);
    const bool load = is_load(w);
    if (!load && !is_store(w)) return;
    u64& at = g_detours[pc];
    if (!at || word_at(at + 12) != w) {
        const u64 room = room_near(pc);
        if (!room) return;
        at = room;
        const u32 plain = plain_of(w);
        u32* code = gp<u32>(at);
        code[0] = load ? plain : 0xD5033BBF;  // dmb ish
        code[1] = load ? 0xD50339BF : plain;  // dmb ishld
        code[2] = jump(at + 8, pc + 4);
        code[3] = w;
        __builtin___clear_cache(gp<char>(at), gp<char>(at + kDetour));
    }
    put_word(pc, jump(pc, at));
}

void change_code(u64 at, u32 w) {
    std::lock_guard lk(g_lock);
    put_word(at, w);
}

bool has_detour(u64 pc) {
    const u32 w = word_at(pc);
    return w >> 26 == 5 && in_pool(target(pc, w));  // B
}

void leave_detour(ucontext_t* uc, bool fault) {
    auto& pc = uc->uc_mcontext.pc;
    if (!in_pool(pc)) return;
    const u64 at = align_down(pc, kDetour), site = target(at + 8, word_at(at + 8)) - 4;
    const u32 w = word_at(at + 12);
    const bool done = pc >= at + (is_load(w) ? 4 : 8);
    if (done) std::atomic_thread_fence(std::memory_order_seq_cst);  // the barrier may still be ahead
    pc = done ? site + 4 : site;
    if (fault && !done && word_at(site) == jump(site, at)) put_word(site, w);
}

}  // namespace pn
#endif
