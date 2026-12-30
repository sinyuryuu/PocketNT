#include "optical_volume.hpp"

#include <errno.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <limits>
#include <mutex>
#include <unordered_map>

namespace pn::optical {

namespace {

std::mutex g_mount_mu;
std::unordered_map<char16_t, std::shared_ptr<OpticalVolume>> g_mounts;

char16_t norm_letter(char16_t c) {
    if (c >= u'a' && c <= u'z') return static_cast<char16_t>(c - (u'a' - u'A'));
    return c;
}

}  // namespace

FileBlockDevice::FileBlockDevice(u32 block_size) : block_size_(block_size ? block_size : kSectorSize) {}

FileBlockDevice::~FileBlockDevice() { close(); }

bool FileBlockDevice::open(const std::string& path) {
    close();
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st{};
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) {
        ::close(fd);
        return false;
    }
    fd_ = fd;
    byte_size_ = static_cast<u64>(st.st_size);
    return true;
}

void FileBlockDevice::close() {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
    byte_size_ = 0;
}

bool FileBlockDevice::read_blocks(u64 lba, u32 count, void* out) {
    if (fd_ < 0 || !out || count == 0 || block_size_ == 0) return false;
    if (lba > std::numeric_limits<u64>::max() / block_size_) return false;
    const u64 offset = lba * block_size_;
    if (count > std::numeric_limits<u64>::max() / block_size_) return false;
    const u64 total = u64(count) * block_size_;
    if (offset >= byte_size_ || total > byte_size_ - offset) return false;
    if (offset > static_cast<u64>(std::numeric_limits<off_t>::max())) return false;

    u8* dst = static_cast<u8*>(out);
    u64 done = 0;
    while (done < total) {
        const ssize_t n = ::pread(fd_, dst + done, static_cast<size_t>(total - done), static_cast<off_t>(offset + done));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        done += static_cast<u64>(n);
    }
    return true;
}

bool send_all(int fd, const void* p, size_t n) {
    const auto* b = static_cast<const u8*>(p);
    while (n > 0) {
        ssize_t k = ::send(fd, b, n, MSG_NOSIGNAL);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) return false;
        b += k;
        n -= static_cast<size_t>(k);
    }
    return true;
}

bool recv_all(int fd, void* p, size_t n) {
    auto* b = static_cast<u8*>(p);
    while (n > 0) {
        ssize_t k = ::recv(fd, b, n, 0);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) return false;
        b += k;
        n -= static_cast<size_t>(k);
    }
    return true;
}

#pragma pack(push, 1)
struct RemoteReq {
    u32 op;     // 1 = INFO, 2 = READ_BLOCKS
    u32 count;
    u64 lba;
};
struct RemoteInfoResp {
    i32 status;
    u32 block_size;
    u64 block_count;
    u8 reserved[8];
};
struct RemoteReadResp {
    i32 status;
    u32 bytes;
};
#pragma pack(pop)
static_assert(sizeof(RemoteReq) == 16);
static_assert(sizeof(RemoteInfoResp) == 24);
static_assert(sizeof(RemoteReadResp) == 8);

RemoteBlockDevice::RemoteBlockDevice(std::string abstract_socket) : socket_name_(std::move(abstract_socket)) {}

RemoteBlockDevice::~RemoteBlockDevice() { close(); }

void RemoteBlockDevice::close() {
    std::lock_guard lk(mu_);
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

bool RemoteBlockDevice::ensure_connected() {
    if (fd_ >= 0) return true;
    if (socket_name_.empty() || socket_name_.size() + 1 >= sizeof(sockaddr_un::sun_path)) return false;
    int s = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (s < 0) return false;
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    addr.sun_path[0] = '\0';  // Linux abstract namespace (matches Android LocalServerSocket)
    std::memcpy(addr.sun_path + 1, socket_name_.data(), socket_name_.size());
    const socklen_t len = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + 1 + socket_name_.size());
    if (::connect(s, reinterpret_cast<sockaddr*>(&addr), len) != 0) {
        ::close(s);
        return false;
    }
    fd_ = s;
    return true;
}

bool RemoteBlockDevice::connect() {
    std::lock_guard lk(mu_);
    if (!ensure_connected()) return false;
    RemoteReq req{1, 0, 0};
    RemoteInfoResp resp{};
    if (!send_all(fd_, &req, sizeof(req)) || !recv_all(fd_, &resp, sizeof(resp)) || resp.status != 0) {
        if (fd_ >= 0) { ::close(fd_); fd_ = -1; }
        return false;
    }
    if (resp.block_size < 512 || resp.block_size > (64u << 10) || (resp.block_size & (resp.block_size - 1)) != 0) {
        if (fd_ >= 0) { ::close(fd_); fd_ = -1; }
        return false;
    }
    block_size_ = resp.block_size;
    block_count_ = resp.block_count;
    return true;
}

bool RemoteBlockDevice::read_blocks(u64 lba, u32 count, void* out) {
    std::lock_guard lk(mu_);
    if (!out || count == 0 || block_size_ == 0) return false;
    if (block_count_ && (lba >= block_count_ || count > block_count_ - lba)) return false;
    if (!ensure_connected()) return false;

    u8* dst = static_cast<u8*>(out);
    u32 left = count;
    u64 cur_lba = lba;
    while (left > 0) {
        const u32 chunk = std::min<u32>(left, 32u);  // 64 KiB per transfer at 2048 B/sector
        RemoteReq req{2, chunk, cur_lba};
        RemoteReadResp resp{};
        const u64 want_bytes = u64(chunk) * block_size_;
        if (!send_all(fd_, &req, sizeof(req)) || !recv_all(fd_, &resp, sizeof(resp)) ||
            resp.status != 0 || resp.bytes != want_bytes || !recv_all(fd_, dst, static_cast<size_t>(want_bytes))) {
            if (fd_ >= 0) { ::close(fd_); fd_ = -1; }
            return false;
        }
        dst += want_bytes;
        cur_lba += chunk;
        left -= chunk;
    }
    return true;
}

OpticalVolume::OpticalVolume(std::shared_ptr<BlockDevice> dev) : dev_(std::move(dev)) {}

bool OpticalVolume::mount() {
    mounted_ = false;
    is_udf_ = false;
    udf_.reset();
    iso_.reset();
    if (!dev_) return false;

    // Prefer UDF 1.02+ for commercial video DVDs (VIDEO_TS) and ISO9660/UDF bridge discs.
    auto u = std::make_unique<UdfReader>(*dev_);
    if (u->mount()) {
        sector_size_ = u->sector_size();
        volume_id_ = u->volume_id();
        udf_ = std::move(u);
        is_udf_ = true;
        mounted_ = true;
    } else {
        auto i = std::make_unique<Iso9660Reader>(*dev_);
        if (!i->mount()) return false;
        sector_size_ = i->sector_size();
        volume_id_ = i->volume_id();
        iso_ = std::move(i);
        is_udf_ = false;
        mounted_ = true;
    }
    total_bytes_ = dev_->block_count() * u64(sector_size_);
    return true;
}

bool OpticalVolume::list_dir(const std::string& path, std::vector<OpticalEntry>& out) {
    out.clear();
    if (!mounted_) return false;
    if (is_udf_) {
        std::vector<UdfEntry> items;
        if (!udf_->list_dir(path, items)) return false;
        out.reserve(items.size());
        for (const UdfEntry& u : items) {
            OpticalEntry e;
            e.name = u.name;
            e.size = u.size;
            e.is_dir = u.is_dir;
            e.is_udf = true;
            e.udf = u;
            out.push_back(std::move(e));
        }
        return true;
    }
    std::vector<IsoEntry> items;
    if (!iso_->list_dir(path, items)) return false;
    out.reserve(items.size());
    for (const IsoEntry& it : items) {
        OpticalEntry e;
        e.name = it.name;
        e.size = it.size;
        e.is_dir = it.is_dir;
        e.is_udf = false;
        e.iso = it;
        out.push_back(std::move(e));
    }
    return true;
}

bool OpticalVolume::find_entry(const std::string& path, OpticalEntry& out) {
    if (!mounted_) return false;
    if (is_udf_) {
        UdfEntry u;
        if (!udf_->find_entry(path, u)) return false;
        out = {};
        out.name = u.name;
        out.size = u.size;
        out.is_dir = u.is_dir;
        out.is_udf = true;
        out.udf = u;
        return true;
    }
    IsoEntry it;
    if (!iso_->find_entry(path, it)) return false;
    out = {};
    out.name = it.name;
    out.size = it.size;
    out.is_dir = it.is_dir;
    out.is_udf = false;
    out.iso = it;
    return true;
}

bool OpticalVolume::where(const OpticalEntry& entry, std::vector<DiscExtent>& out, std::vector<u8>& contents) {
    if (!mounted_ || entry.is_dir) return false;
    if (entry.is_udf) return udf_->where(entry.udf, out, contents);
    out = entry.iso.extents;
    for (DiscExtent& e : out) e.at *= sector_size_;
    return true;
}

bool OpticalVolume::read_file(const OpticalEntry& entry, u64 offset, u32 len, void* out, u32& out_read) {
    out_read = 0;
    if (!mounted_ || entry.is_dir) return false;
    if (entry.is_udf) return udf_->read_file(entry.udf, offset, len, out, out_read);
    return iso_->read_file(entry.iso, offset, len, out, out_read);
}

bool optical_mount_device(char16_t letter, std::shared_ptr<BlockDevice> dev) {
    letter = norm_letter(letter);
    if (letter < u'D' || letter > u'Y' || !dev) return false;
    auto vol = std::make_shared<OpticalVolume>(std::move(dev));
    if (!vol->mount()) return false;
    std::lock_guard lk(g_mount_mu);
    g_mounts[letter] = std::move(vol);
    return true;
}

bool optical_mount_usb_socket(char16_t letter, const std::string& abstract_socket) {
    auto dev = std::make_shared<RemoteBlockDevice>(abstract_socket);
    if (!dev->connect()) return false;
    return optical_mount_device(letter, std::move(dev));
}

void optical_unmount(char16_t letter) {
    letter = norm_letter(letter);
    std::lock_guard lk(g_mount_mu);
    g_mounts.erase(letter);
}

std::shared_ptr<OpticalVolume> optical_find(char16_t letter) {
    letter = norm_letter(letter);
    std::lock_guard lk(g_mount_mu);
    auto it = g_mounts.find(letter);
    return it == g_mounts.end() ? nullptr : it->second;
}

}  // namespace pn::optical
