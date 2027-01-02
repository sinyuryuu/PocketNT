#include "client.hpp"
#include "../common/moment.hpp"

#include <stdio.h>

#include <algorithm>

extern "C" __declspec(dllimport) long WINAPI NtDisplayString(void*);
void say(const char* f, ...) {
    char s[300];
    va_list a;
    va_start(a, f);
    vsnprintf(s, sizeof s, f, a);
    va_end(a);
    WCHAR w[300];
    int n = 0;
    for (; s[n]; ++n) w[n] = WCHAR(s[n]);
    struct { USHORT size, room; WCHAR* text; } u = {USHORT(n * 2), USHORT(n * 2), w};
    NtDisplayString(&u);
}

namespace {
struct KmtEscape {  // D3DKMT_ESCAPE
    UINT adapter, device, type, flags;
    void* data;
    UINT size, context;
};
LONG(WINAPI* g_escape)(const KmtEscape*);
constexpr u32 kFirst = 16u << 20, kArena = 64u << 20, kLargest = 4u << 20;
constexpr u32 kUnused = 3000, kLook = 500;  // milliseconds
}  // namespace

bool Client::escape(u32 op, u32 a, u32& b, u64& p) {
    gpu::Escape e{gpu::Escape::kMagic, op, a, b, p};
    KmtEscape k{gpu::kGpuAdapter, 0, 0, 0, &e, sizeof e, 0};
    LONG s = g_escape(&k);
    b = e.b;
    p = e.p;
    return s >= 0;
}

bool Client::connect() {
    g_escape = reinterpret_cast<decltype(g_escape)>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"gdi32.dll"), "D3DKMTEscape")));
    u32 b = 0;
    u64 p = 0;
    if (!g_escape || !escape(gpu::Escape::Connect, 0, b, p)) return false;
    header_ = reinterpret_cast<gpu::Header*>(p);
    ring_ = reinterpret_cast<u8*>(p) + gpu::kHeader;
    head_ = published_head_ = __atomic_load_n(&header_->head, __ATOMIC_ACQUIRE);
    cached_tail_ = __atomic_load_n(&header_->tail, __ATOMIC_ACQUIRE);
    cached_completed_ = __atomic_load_n(&header_->completed, __ATOMIC_ACQUIRE);
    serial_ = __atomic_load_n(&header_->submitted, __ATOMIC_ACQUIRE) + 1;
    wait_wakes_ = (b & 1) != 0;
    used_.resize(8192);
    for (auto& pool : pools_)
        for (auto& fl : pool.free) fl.reserve(256);
    return true;
}

static Client* g_client = nullptr;
BOOL WINAPI Client::init_once(PINIT_ONCE, void*, void**) {
    auto* c = new Client;
    if (c->connect()) g_client = c;
    else delete c;
    return TRUE;
}

Client* Client::get() {
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    InitOnceExecuteOnce(&once, &Client::init_once, nullptr, nullptr);
    return g_client;
}

// Windows unloads the driver with the last device, and loads it again for the next, which knows nothing of the memory that this one had.
void Client::unload() {
    if (!g_client) return;
    g_client->wait(g_client->flush());
    g_client->reclaim();
    g_client->give_back(0);
    g_client->wake();
    delete g_client;
    g_client = nullptr;
}

extern "C" BOOL WINAPI DllMain(HINSTANCE, DWORD reason, void* process_ends) {
    if (reason == DLL_PROCESS_DETACH && !process_ends) Client::unload();
    return TRUE;
}

void Client::publish() {
    if (published_head_ == head_) return;
    __atomic_store_n(&header_->head, head_, __ATOMIC_RELEASE);
    published_head_ = head_;
}

void Client::wake() {
    publish();
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (!__atomic_load_n(&header_->sleeping, __ATOMIC_RELAXED) || !__atomic_exchange_n(&header_->sleeping, 0u, __ATOMIC_RELAXED)) return;
    u32 b = 0;
    u64 p = 0;
    escape(gpu::Escape::Wake, 0, b, p);
}

void* Client::reserve(u32 size) {
    auto wait_room = [&](u32 need) {
        if (gpu::kRingSize - (head_ - cached_tail_) >= need) return;
        cached_tail_ = __atomic_load_n(&header_->tail, __ATOMIC_ACQUIRE);
        for (int spins = 0; gpu::kRingSize - (head_ - cached_tail_) < need; ++spins) {
            wake();
            if (lost()) header_->tail = head_, cached_tail_ = head_;  // nobody reads: what is written does not matter
            else if (spins > 100) wait_a_moment();
            else YieldProcessor();
            cached_tail_ = __atomic_load_n(&header_->tail, __ATOMIC_ACQUIRE);
        }
    };
    u32 at = head_ & (gpu::kRingSize - 1), left = gpu::kRingSize - at;
    if (size > left) {
        wait_room(left);
        auto* pad = reinterpret_cast<gpu::Command*>(ring_ + at);
        pad->op = gpu::Op::Pad;
        pad->size = left;
        head_ += left;
        at = 0;
    }
    wait_room(size);
    pending_ = size;
    return ring_ + at;
}

void Client::push() {
    head_ += pending_;
    // A kilobyte at a time, so the Vulkan process works alongside without sharing the cache line of head on every command.
    if (head_ - published_head_ >= 1024) wake();
}

u32 Client::flush(bool wake_now) {
    reclaim();  // even if there is enough: the same pieces are used again, and whole arenas stay free
    if (GetTickCount() - looked_ >= kLook) give_back(kUnused);
    auto* c = command<gpu::FlushCmd>(gpu::Op::Flush);
    c->serial = serial_;
    head_ += pending_;
    publish();
    __atomic_store_n(&header_->submitted, serial_, __ATOMIC_RELEASE);
    if (wake_now) wake();
    return serial_++;
}

bool Client::wait(u32 serial) {
    const bool flushed = int(serial - serial_) >= 0;
    if (!flushed && done(serial)) return true;
    if (flushed) {
        flush(!wait_wakes_);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
    } else if (published_head_ != head_) {
        publish();
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        if (!wait_wakes_) wake();
    }
    if (!__atomic_load_n(&header_->sleeping, __ATOMIC_RELAXED)) {
        for (int i = 0; i < 500; ++i) {
            if (done(serial)) return true;
            YieldProcessor();
        }
    }
    while (!done(serial)) {
        if (lost()) return false;
        u32 b = 1000;
        u64 p = 0;
        escape(gpu::Escape::Wait, serial, b, p);
    }
    return true;
}

u32 Client::add_arena(gpu::ArenaKind kind, u64 size) {
    u32 b = 0;
    u64 p = size;
    if (lost() || !escape(gpu::Escape::AddArena, kind, b, p)) {
        say("[pntd3d] no memory for %u MB", u32(size >> 20));
        return 0;
    }
    if (bases_.size() <= b) bases_.resize(b + 1), arenas_.resize(b + 1);
    bases_[b] = reinterpret_cast<u8*>(p);
    arenas_[b] = {size, 0, GetTickCount(), u8(kind)};
    pools_[kind].size += size;
    return b;
}

void Client::reclaim() {
    if (!used_count_) return;
    cached_completed_ = __atomic_load_n(&header_->completed, __ATOMIC_ACQUIRE);
    const u32 mask = u32(used_.size() - 1);
    while (used_count_ && int(cached_completed_ - used_[used_head_].serial) >= 0) {
        const Slice s = used_[used_head_].slice;
        used_head_ = (used_head_ + 1) & mask;
        --used_count_;
        used_bytes_ -= s.size;
        arenas_[s.arena].used -= s.size;
        Pool& p = pools_[s.kind];
        if (s.size <= kLargest) {
            p.free[__builtin_ctz(s.size) - 8].push_back(s);
            continue;
        }
        size_t i = 0;
        while (i < p.big.size() && (p.big[i].arena < s.arena || (p.big[i].arena == s.arena && p.big[i].offset < s.offset))) ++i;
        p.big.insert(p.big.begin() + long(i), {s.arena, s.offset, s.size});
        auto join = [&](size_t a) {
            auto &x = p.big[a], &y = p.big[a + 1];
            if (x.arena != y.arena || x.offset + x.size != y.offset) return;
            x.size += y.size;
            p.big.erase(p.big.begin() + long(a) + 1);
        };
        if (i + 1 < p.big.size()) join(i);
        if (i > 0) join(i - 1);
    }
}

// A program needs much at once when it loads something or plays a video, and Android cannot swap that memory out. What has not been used
// for some seconds goes back to the system.
void Client::give_back(u32 unused) {
    looked_ = GetTickCount();
    if (keeps_ || lost()) return;
    // The next pieces come from the first arenas, so that the others have a chance to stay free.
    for (auto& p : pools_)
        for (auto& f : p.free)
            if (f.size() <= 4096) std::sort(f.begin(), f.end(), [](const Slice& a, const Slice& b) { return a.arena > b.arena; });
    for (u32 n = 1; n < arenas_.size(); ++n) {
        Arena& a = arenas_[n];
        if (!bases_[n] || a.used || looked_ - a.last < unused) continue;
        u32 b = 0;
        u64 at = reinterpret_cast<u64>(bases_[n]);
        if (!escape(gpu::Escape::FreeArena, a.kind, b, at)) {
            keeps_ = true;
            return;
        }
        bases_[n] = nullptr;
        Pool& p = pools_[a.kind];
        p.size -= a.size;
        if (p.bump.arena == n) p.bump = {};
        auto there = [n](const auto& s) { return s.arena == n; };
        for (auto& f : p.free) f.erase(std::remove_if(f.begin(), f.end(), there), f.end());
        p.big.erase(std::remove_if(p.big.begin(), p.big.end(), there), p.big.end());
        auto* c = command<gpu::ObjectCmd>(gpu::Op::FreeArena);
        c->id = n, c->value = 0;
        head_ += pending_;
    }
}

// Of the next arena: as much as the pool has already. Most programs need little, and all of an arena is taken at once.
u32 Client::next_size(gpu::ArenaKind kind) const {
    const u64 size = pools_[kind].size;
    return size < kFirst ? kFirst : size > kArena ? kArena : u32(size);
}

Slice Client::taken(Slice s) {
    Arena& a = arenas_[s.arena];
    a.used += s.size;
    a.last = GetTickCount();
    return s;
}

Slice Client::take(u32 size, gpu::ArenaKind kind) {
    Pool& p = pools_[kind];
    if (size < 256) size = 256;
    if (size <= kLargest) {
        u32 c = 32 - u32(__builtin_clz(size - 1));  // rounded up to a power of two
        size = 1u << c;
        auto& f = p.free[c - 8];
        if (f.empty()) reclaim();
        if (f.empty() && used_bytes_ > 256u << 20 && used_count_) wait(used_[used_head_].serial), reclaim();
        if (!f.empty()) {
            Slice s = f.back();
            f.pop_back();
            return taken(s);
        }
        if (p.bump.size < size) {  // what is left of the old one goes to the lists
            while (p.bump.size >= 256) {
                u32 part = 1u << (31 - __builtin_clz(p.bump.size));
                if (part > kLargest) part = kLargest;
                p.free[__builtin_ctz(part) - 8].push_back({p.bump.arena, p.bump.offset, part, u8(kind)});
                p.bump.offset += part, p.bump.size -= part;
            }
            const u32 all = next_size(kind), a = add_arena(kind, all);
            if (!a) return {};
            p.bump = {a, 0, all - gpu::kArenaTail};
        }
        Slice s{p.bump.arena, p.bump.offset, size, u8(kind)};
        p.bump.offset += size, p.bump.size -= size;
        return taken(s);
    }
    size = (size + 0xFFFF) & ~0xFFFFu;
    for (int pass = 0; pass < 3; ++pass) {
        for (size_t i = 0; i < p.big.size(); ++i) {
            Range& r = p.big[i];
            if (r.size < size) continue;
            Slice s{r.arena, r.offset, size, u8(kind)};
            r.offset += size, r.size -= size;
            if (!r.size) p.big.erase(p.big.begin() + long(i));
            return taken(s);
        }
        if (pass == 0) {
            reclaim();
            if (used_bytes_ > 256u << 20 && used_count_) wait(used_[used_head_].serial), reclaim();
        } else if (pass == 1) {
            const u32 usual = next_size(kind) - gpu::kArenaTail, room = size > usual ? size : usual;
            u32 a = add_arena(kind, u64(room) + gpu::kArenaTail);
            if (!a) return {};
            p.big.push_back({a, 0, room});
        }
    }
    return {};
}

void Client::give(const Slice& s) {
    if (!s) return;
    if (used_count_ == used_.size()) {
        reclaim();
        if (used_count_ == used_.size()) {
            const size_t old_cap = used_.size();
            std::vector<Used> grown(old_cap * 2);
            const u32 mask = u32(old_cap - 1);
            for (u32 i = 0; i < used_count_; ++i) grown[i] = used_[(used_head_ + i) & mask];
            used_.swap(grown);
            used_head_ = 0;
            used_tail_ = used_count_;
        }
    }
    used_[used_tail_] = {s, serial_};
    used_tail_ = (used_tail_ + 1) & u32(used_.size() - 1);
    ++used_count_;
    used_bytes_ += s.size;
}

u32 Client::new_id(int table) {
    auto& t = ids_[table];
    if (t.free.empty()) return t.next++;
    u32 id = t.free.back();
    t.free.pop_back();
    return id;
}
