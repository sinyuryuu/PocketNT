// Byte-range locks on files. The host's open-file-description locks do the work, so they hold
// between processes; they are advisory, unlike Windows': reads and writes do not check them.
#include <errno.h>
#include <fcntl.h>
#include <time.h>
#include <unistd.h>

#include <utility>
#include <vector>

#include "../file.hpp"
#include "../image.hpp"
#include "../ke.hpp"
#include "../syscall.hpp"
#include "../vm.hpp"

namespace pn {

namespace {

constexpr NTSTATUS kNotGranted = 0xC0000055, kNotLocked = 0xC000007E, kInvalidRange = 0xC00001A1;

// Share modes. What a handle was opened for, and what it denies to others, is a shared lock on one of
// these bytes, past those that programs can lock. The locks belong to the open file: they go with the
// handle to other processes and end with its last copy, however that comes about.
constexpr u64 kMarks = 0x7FFFFFFFFFFFFF00ull;
enum Mark : u32 { Uses = 0, Denies = 3, HasSection = 6, HasImage = 7 };  // Uses, Denies: + 0 read, 1 write, 2 delete

bool set_mark(int fd, u32 mark, u32 count = 1) {
    struct flock l = {};
    l.l_type = F_RDLCK;
    l.l_whence = SEEK_SET;
    l.l_start = static_cast<off_t>(kMarks + mark);
    l.l_len = count;
    return fcntl(fd, F_OFD_SETLK, &l) == 0;
}

// Whether another open file has the mark.
bool marked(int fd, u32 mark, u32 count = 1) {
    struct flock l = {};
    l.l_type = F_WRLCK;
    l.l_whence = SEEK_SET;
    l.l_start = static_cast<off_t>(kMarks + mark);
    l.l_len = count;
    return fcntl(fd, F_OFD_GETLK, &l) == 0 && l.l_type != F_UNLCK;
}

// Host offsets are signed: programs do lock ranges near 2^64, which all end up at the last bytes.
bool host_range(u64 at, u64 len, struct flock& l) {
    constexpr u64 kMax = kMarks - 1;
    if (len && at + (len - 1) < at) return false;
    l.l_whence = SEEK_SET;
    l.l_start = static_cast<off_t>(std::min(at, kMax));
    l.l_len = static_cast<off_t>(std::min(len, kMax - static_cast<u64>(l.l_start) + 1));
    return true;
}

int set_lock(int fd, struct flock l) {
    int r;
    do r = fcntl(fd, F_OFD_SETLK, &l); while (r < 0 && errno == EINTR);
    if (r < 0 && errno == EBADF && l.l_type == F_WRLCK) {  // opened for reading only
        l.l_type = F_RDLCK;
        r = fcntl(fd, F_OFD_SETLK, &l);
    }
    return r;
}

using Span = std::pair<u64, u64>;  // inclusive host byte range [start, end]

bool host_span(u64 at, u64 len, Span& out) {
    struct flock l = {};
    if (!len || !host_range(at, len, l)) return false;
    out = {static_cast<u64>(l.l_start), static_cast<u64>(l.l_start + l.l_len - 1)};
    return true;
}

std::vector<Span> subtract_span(std::vector<Span> spans, Span cut) {
    std::vector<Span> out;
    for (auto [s, e] : spans) {
        if (cut.second < s || cut.first > e) {
            out.push_back({s, e});
        } else {
            if (cut.first > s) out.push_back({s, cut.first - 1});
            if (cut.second < e) out.push_back({cut.second + 1, e});
        }
    }
    return out;
}

int set_span_lock(int fd, Span sp, short type) {
    struct flock l = {};
    l.l_type = type;
    l.l_whence = SEEK_SET;
    l.l_start = static_cast<off_t>(sp.first);
    l.l_len = static_cast<off_t>(sp.second - sp.first + 1);
    return set_lock(fd, l);
}

}  // namespace

NTSTATUS share_open(int fd, u32 access, u32 share) {
    constexpr u32 kAll = 0x10000000, kMaximum = 0x02000000;
    u32 uses = 0;  // FILE_SHARE_READ 1, WRITE 2, DELETE 4
    if (access & (0x80000000 | 0x20000000 | kAll | kMaximum | 0x1 | 0x20)) uses |= 1;  // READ_DATA, EXECUTE
    if (access & (0x40000000 | kAll | 0x2 | 0x4)) uses |= 2;                           // WRITE_DATA, APPEND_DATA
    if (access & (0x00010000 | kAll)) uses |= 4;                                       // DELETE
    if (!uses) return st::SUCCESS;  // one that only looks at attributes neither denies nor minds
    // Each bit represents one byte in the lock table. A single OFD lock
    // operation can check or set a contiguous run, even across Uses and Denies.
    auto ranges = [fd](u32 bits, auto op) {
        while (bits) {
            const u32 first = __builtin_ctz(bits);
            const u32 count = __builtin_ctz(~(bits >> first));
            if (op(fd, first, count)) return true;
            bits &= bits + (1u << first);
        }
        return false;
    };
    const u32 denies = ~share & 7;
    ke::Guard g;
    if (ranges((uses << Denies) | denies | ((uses & 2) ? 1u << HasImage : 0), marked))
        return st::SHARING_VIOLATION;
    ranges(uses | (denies << Denies), [](int fd, u32 first, u32 count) {
        set_mark(fd, first, count);
        return false;
    });
    return st::SUCCESS;
}

void section_open(int fd, bool image) {
    set_mark(fd, HasSection);
    if (image) set_mark(fd, HasImage);
}

void section_closed(int fd) {
    struct flock l = {};
    l.l_type = F_UNLCK;
    l.l_whence = SEEK_SET;
    l.l_start = static_cast<off_t>(kMarks);
    l.l_len = 8;
    fcntl(fd, F_OFD_SETLK, &l);
}

// A file is free as soon as its program has ended: whoever waited for that writes it anew at once. So mappings go, too.
void release_files() {
    for (auto& [h, e] : handles().snapshot())
        if (e.obj->type == ObjType::Section || (e.obj->type == ObjType::File && static_cast<File*>(e.obj.get())->dev == Device::Disk))
            handles().close(h);
    for (auto& s : AddressSpace::get().sections())  // the view keeps the host's file open until the very end
        if (s->fd >= 0 && !s->host_path.empty()) section_closed(s->fd);
}

// A program that was ended from outside is over for whoever waited for it, but the host takes a moment to close its files.
bool file_has_section(int fd) {
    bool ends = false;
    for (int ms = 0; marked(fd, HasSection); ++ms) {
        ends = ends || ke::someone_ends();
        if (!ends || ms == 100) return true;
        usleep(1000);
    }
    return false;
}

bool file_has_image(int fd) { return marked(fd, HasImage); }
bool file_can_be_replaced(const std::string& host_path, bool posix) {
    int fd = ::open(host_path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return true;
    bool held = marked(fd, posix ? HasImage : HasSection) || marked(fd, Denies + 2);
    ::close(fd);
    return !held;
}

// NtLockFile(file, event, apc, context, IOSB*, offset*, length*, key, failImmediately, exclusive)
NTSYS(NtLockFile) {
    NTSTATUS s;
    auto f = ref_as<File>(c.arg(0), ObjType::File, s);
    if (!f) return s;
    if (f->dev != Device::Disk || f->directory || !c.arg(5) || !c.arg(6)) return st::INVALID_PARAMETER;
    u64 at = *gp<u64>(c.arg(5)), len = *gp<u64>(c.arg(6));
    bool at_once = c.flag(8), exclusive = c.flag(9);
    struct flock l = {};
    if (!host_range(at, len, l)) return kInvalidRange;
    l.l_type = exclusive ? F_WRLCK : F_RDLCK;
    for (u32 wait_ms = 1;; wait_ms = std::min(wait_ms * 2, 20u)) {
        {
            std::lock_guard lk(f->mu);
            bool clash = false;  // the host lets one handle lock over its own locks; Windows only allows a shared lock over the same handle's exclusive lock
            if (exclusive && len) {
                for (auto& r : f->locks)
                    if (r.len && at <= r.at + (r.len - 1) && r.at <= at + (len - 1))
                        clash = true;
            }
            if (!clash) {
                bool ok = true;
                int err = 0;
                if (len) {
                    if (exclusive) {
                        if (set_lock(f->fd, l) != 0) {
                            ok = false;
                            err = errno;
                        }
                    } else {
                        // Only acquire host read locks on bytes not already locked by this handle, so an existing exclusive lock is not downgraded.
                        Span sp;
                        std::vector<Span> need;
                        if (host_span(at, len, sp)) need.push_back(sp);
                        for (auto& r : f->locks) {
                            Span rs;
                            if (host_span(r.at, r.len, rs)) need = subtract_span(std::move(need), rs);
                        }
                        std::vector<Span> acquired;
                        for (auto part : need) {
                            if (set_span_lock(f->fd, part, F_RDLCK) != 0) {
                                ok = false;
                                err = errno;
                                for (auto done : acquired) set_span_lock(f->fd, done, F_UNLCK);
                                break;
                            }
                            acquired.push_back(part);
                        }
                    }
                }
                if (ok) {
                    f->locks.push_back({at, len, exclusive});
                    break;
                }
                if (err != EAGAIN && err != EACCES) return errno_status(err);
            }
        }
        if (at_once) return kNotGranted;
        timespec ts{0, long(wait_ms) * 1000000};
        nanosleep(&ts, nullptr);
    }
    complete_io(c, c.arg(1), c.arg(4), st::SUCCESS, 0);
    return st::SUCCESS;
}

// NtUnlockFile(file, IOSB*, offset*, length*, key)
NTSYS(NtUnlockFile) {
    NTSTATUS s;
    auto f = ref_as<File>(c.arg(0), ObjType::File, s);
    if (!f) return s;
    if (!c.arg(2) || !c.arg(3)) return st::INVALID_PARAMETER;
    u64 at = *gp<u64>(c.arg(2)), len = *gp<u64>(c.arg(3));
    std::lock_guard lk(f->mu);
    // When both an exclusive and a shared lock match, Windows unlocks the exclusive one first (atomic downgrade).
    auto it = std::find_if(f->locks.begin(), f->locks.end(), [&](auto& r) { return r.at == at && r.len == len && r.exclusive; });
    if (it == f->locks.end())
        it = std::find_if(f->locks.begin(), f->locks.end(), [&](auto& r) { return r.at == at && r.len == len; });
    if (it == f->locks.end()) return kNotLocked;
    const bool was_exclusive = it->exclusive;
    f->locks.erase(it);
    Span sp;
    if (host_span(at, len, sp)) {
        std::vector<Span> none = {sp};
        for (auto& r : f->locks) {
            Span rs;
            if (host_span(r.at, r.len, rs)) none = subtract_span(std::move(none), rs);
        }
        for (auto part : none) set_span_lock(f->fd, part, F_UNLCK);
        if (was_exclusive) {
            // Downgrade bytes that are still held only by shared locks on this handle from F_WRLCK to F_RDLCK.
            std::vector<Span> downgrade = {sp};
            for (auto part : none) downgrade = subtract_span(std::move(downgrade), part);
            for (auto& r : f->locks) {
                Span rs;
                if (r.exclusive && host_span(r.at, r.len, rs)) downgrade = subtract_span(std::move(downgrade), rs);
            }
            for (auto part : downgrade) set_span_lock(f->fd, part, F_RDLCK);
        }
    }
    put_iosb(c.arg(1), st::SUCCESS, 0);
    return st::SUCCESS;
}

}  // namespace pn
