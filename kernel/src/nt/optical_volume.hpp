// Unified read-only optical/ISO volume abstraction (prefers UDF 1.02+ for video DVDs and
// bridge discs, falls back to ISO9660) with 64-bit offsets for DVD-9 / >4 GiB images.
#pragma once

#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "iso9660.hpp"
#include "udf.hpp"

namespace pn::optical {

struct OpticalEntry {
    std::string name;
    u64 size = 0;
    bool is_dir = false;
    bool is_udf = false;
    IsoEntry iso{};
    UdfEntry udf{};
};

// BlockDevice backed by a host ISO/image file using 64-bit pread() (supports >4 GiB DVD-9 ISOs).
class FileBlockDevice final : public BlockDevice {
public:
    explicit FileBlockDevice(u32 block_size = kSectorSize);
    ~FileBlockDevice() override;

    bool open(const std::string& path);
    void close();
    bool is_open() const { return fd_ >= 0; }
    u64 byte_size() const { return byte_size_; }

    u32 block_size() const override { return block_size_; }
    u64 block_count() const override { return block_size_ ? byte_size_ / block_size_ : 0; }
    bool read_blocks(u64 lba, u32 count, void* out) override;

private:
    int fd_ = -1;
    u32 block_size_ = kSectorSize;
    u64 byte_size_ = 0;
};

// BlockDevice proxying sector reads over an abstract AF_UNIX socket to Android's UsbOpticalBridge.
// Keeps one USB BOT connection serialized inside the app process so multiple Windows processes
// can read a physical USB optical drive simultaneously without tag collisions.
class RemoteBlockDevice final : public BlockDevice {
public:
    explicit RemoteBlockDevice(std::string abstract_socket);
    ~RemoteBlockDevice() override;

    bool connect();
    void close();
    const std::string& socket_name() const { return socket_name_; }

    u32 block_size() const override { return block_size_; }
    u64 block_count() const override { return block_count_; }
    bool read_blocks(u64 lba, u32 count, void* out) override;

private:
    bool ensure_connected();

    std::mutex mu_;
    std::string socket_name_;
    int fd_ = -1;
    u32 block_size_ = kSectorSize;
    u64 block_count_ = 0;
};

class OpticalVolume {
public:
    // Takes ownership of `dev` (or borrows via shared_ptr).
    explicit OpticalVolume(std::shared_ptr<BlockDevice> dev);

    bool mount();
    bool mounted() const { return mounted_; }
    bool is_udf() const { return is_udf_; }
    const std::string& volume_id() const { return volume_id_; }
    u32 sector_size() const { return sector_size_; }
    u64 total_bytes() const { return total_bytes_; }

    bool list_dir(const std::string& path, std::vector<OpticalEntry>& out);
    bool find_entry(const std::string& path, OpticalEntry& out);
    bool where(const OpticalEntry& entry, std::vector<DiscExtent>& out, std::vector<u8>& contents);
    bool read_file(const OpticalEntry& entry, u64 offset, u32 len, void* out, u32& out_read);

private:
    std::shared_ptr<BlockDevice> dev_;
    std::unique_ptr<UdfReader> udf_;
    std::unique_ptr<Iso9660Reader> iso_;
    bool mounted_ = false;
    bool is_udf_ = false;
    u32 sector_size_ = kSectorSize;
    u64 total_bytes_ = 0;
    std::string volume_id_;
};

// Global mount table mapping uppercase drive letters ('D'..'Y') to mounted optical volumes.
bool optical_mount_usb_socket(char16_t letter, const std::string& abstract_socket);
bool optical_mount_device(char16_t letter, std::shared_ptr<BlockDevice> dev);
void optical_unmount(char16_t letter);
std::shared_ptr<OpticalVolume> optical_find(char16_t letter);

}  // namespace pn::optical
