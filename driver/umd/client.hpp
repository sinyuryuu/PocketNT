// The driver's side of the ring and of the shared memory (common/protocol.hpp).
#pragma once
#include <windows.h>

#include <vector>

#include "../common/protocol.hpp"

using gpu::u32;
using gpu::u64;
using gpu::u8;

void say(const char* f, ...);

// Memory both the program and the GPU see.
struct Slice {
    u32 arena = 0, offset = 0, size = 0;
    u8 kind = 0;
    explicit operator bool() const { return arena; }
    gpu::Place place(u32 more = 0) const { return {arena, offset + more}; }
};

class Client {
public:
    static Client* get();  // connects; null when there is no GPU process
    static void unload();  // what is left goes back to the system

    // Everything below is under this lock.
    SRWLOCK lock = SRWLOCK_INIT;
    const gpu::Header& header() const { return *header_; }

    // Room for a command of `size` bytes, to be filled in before push().
    void* reserve(u32 size);
    void push();
    template <typename T>
    T* command(gpu::Op op, u32 extra = 0) {
        u32 size = (sizeof(T) + extra + 7) & ~7u;
        T* c = static_cast<T*>(reserve(size));
        c->op = op;
        c->size = size;
        return c;
    }

    u32 serial() const { return serial_; }  // of the submission that is being put together
    u32 flush(bool wake_now = true);        // returns the number of the submission it has ended
    void wake();
    bool done(u32 serial) {
        if (int(cached_completed_ - serial) >= 0) return true;
        cached_completed_ = __atomic_load_n(&header_->completed, __ATOMIC_ACQUIRE);
        return int(cached_completed_ - serial) >= 0;
    }
    bool wait(u32 serial);                  // flushes if it has to
    bool known(u32 allocation) {  // to the kernel: Escape::Known
        u32 b = 0;
        u64 p = 0;
        return escape(gpu::Escape::Known, allocation, b, p) && b;
    }
    gpu::Exchange* crossing(u32 allocation) {  // what other processes have of it, or null: Escape::Crossing
        u32 b = 0;
        u64 p = 0;
        return escape(gpu::Escape::Crossing, allocation, b, p) ? reinterpret_cast<gpu::Exchange*>(p) : nullptr;
    }
    // Waits, for at most that many microseconds, until the kernel has read all frames that were presented: Escape::Shown. Returns for
    // how many microseconds the last one has been in its window: 0 if it came there only now, or has not yet.
    u32 shown(u32 limit = ~0u) {
        u32 b = 0;
        u64 p = 0;
        escape(gpu::Escape::Shown, limit, b, p);
        return b;
    }
    bool lost() const { return __atomic_load_n(&header_->lost, __ATOMIC_RELAXED); }

    Slice take(u32 size, gpu::ArenaKind kind);
    void give(const Slice& s);  // once the current submission is done
    u8* at(const Slice& s) const { return bases_[s.arena] + s.offset; }

    u32 new_id(int table);
    void free_id(int table, u32 id) { ids_[table].free.push_back(id); }
    u32 context = 0;  // whose commands these are

private:
    static BOOL WINAPI init_once(PINIT_ONCE, void*, void**);
    bool connect();
    bool escape(u32 op, u32 a, u32& b, u64& p);
    void publish();
    u32 add_arena(gpu::ArenaKind kind, u64 size);
    void reclaim();
    u32 next_size(gpu::ArenaKind kind) const;
    Slice taken(Slice s);
    void give_back(u32 unused);

    gpu::Header* header_ = nullptr;
    u8* ring_ = nullptr;
    bool wait_wakes_ = false;
    u32 head_ = 0, published_head_ = 0, cached_tail_ = 0, cached_completed_ = 0;
    u32 pending_ = 0, serial_ = 1;
    std::vector<u8*> bases_{nullptr};
    struct Arena { u64 size; u32 used, last; u8 kind; };  // in bytes; when a piece was last taken
    std::vector<Arena> arenas_{1};              // by the same numbers
    u32 looked_ = 0;
    bool keeps_ = false;                        // the kernel takes none back

    struct Range { u32 arena, offset, size; };
    struct Pool {
        std::vector<Slice> free[16];  // of 256 bytes, 512, ... up to 4 MB
        Range bump{};
        std::vector<Range> big;       // free parts of the arenas for larger ones
        u64 size = 0;                 // of its arenas together
    } pools_[2];
    struct Used { Slice slice; u32 serial; };
    std::vector<Used> used_;          // power-of-two ring buffer in submission order
    u32 used_head_ = 0, used_tail_ = 0, used_count_ = 0;
    u64 used_bytes_ = 0;
    struct Ids { u32 next = 1; std::vector<u32> free; } ids_[16];
};

struct Locked {
    Client& c;
    explicit Locked(Client& c) : c(c) { AcquireSRWLockExclusive(&c.lock); }
    ~Locked() { ReleaseSRWLockExclusive(&c.lock); }
};
