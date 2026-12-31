// pntvk: Android-side Vulkan daemon for Windows Vulkan programs (driver/vulkan).
// Mirrors pntgpu (driver/gpu/server.cpp):
//   descriptor 3: SOCK_SEQPACKET control socket to the kernel (queries + memory FD passing)
//   descriptor 4: shared memfd containing pntvk::Header + pntvk::kRingSize command ring
//
// Supports `pntvk --probe` to check Vulkan availability and print basic device info.
#include <fcntl.h>
#include <linux/dma-buf.h>
#include <linux/futex.h>
#include <linux/memfd.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>
#ifdef __ANDROID__
#include "../common/vk_loader.hpp"
#else
#include <vulkan/vulkan.h>
#endif

#include <algorithm>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "../common/vk_protocol.hpp"
#include "daemon_loop.hpp"
#include "handle_table.hpp"
#include "ring.hpp"
#include "server_dispatch.hpp"
#include "triangle.hpp"

using namespace pntvk;

namespace {

void wake_all(volatile u32* word) {
    syscall(SYS_futex, word, FUTEX_WAKE, INT32_MAX, nullptr, nullptr, 0);
}

bool is_adreno_618() {
#ifdef __ANDROID__
    if (FILE* f = std::fopen("/sys/class/kgsl/kgsl-3d0/gpu_model", "rb")) {
        char buf[128]{};
        const size_t n = std::fread(buf, 1, sizeof(buf) - 1, f);
        std::fclose(f);
        buf[n] = '\0';
        return std::strstr(buf, "618") != nullptr;
    }
#endif
    return false;
}

bool host_diag_enabled() {
    static const bool v = []() {
        const char* e = std::getenv("POCKETNT_VK_DIAG");
        return e && e[0] && e[0] != '0';
    }();
    return v;
}

void host_diag_once(const std::string& key, const char* fmt, ...) {
    if (!host_diag_enabled()) return;
    static std::mutex mu;
    static std::unordered_set<std::string> seen;
    {
        std::lock_guard lk(mu);
        if (!seen.insert(key).second) return;
    }
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    std::fprintf(stderr, "[host-diag] %s\n", msg);
    std::fflush(stderr);
}

u32 clamp_api_version(u32 v) {
    if (VK_API_VERSION_MAJOR(v) > 1 || (VK_API_VERSION_MAJOR(v) == 1 && VK_API_VERSION_MINOR(v) > 1)) {
        return VK_MAKE_API_VERSION(0, 1, 1, 0);
    }
    return v;
}

VkImageLayout sanitize_layout(u32 layout) {
    // Swapchain images are backed by offscreen VkImages without Android VK_KHR_swapchain enabled.
    // Presenting maps PRESENT_SRC_KHR directly to TRANSFER_SRC_OPTIMAL so readback is valid everywhere.
    if (layout == static_cast<u32>(VK_IMAGE_LAYOUT_PRESENT_SRC_KHR) || layout == 1000111000u) {
        return VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    }
    return static_cast<VkImageLayout>(layout);
}

struct PhysicalDeviceState {
    VkPhysicalDevice device = VK_NULL_HANDLE;
    VkPhysicalDeviceProperties props{};
    VkPhysicalDeviceFeatures features{};
    VkPhysicalDeviceMemoryProperties memory{};
    std::vector<VkQueueFamilyProperties> queues;
    std::vector<VkExtensionProperties> device_exts;
    // Real queried extension + feature support (never spoofed).
    bool has_ext_dynamic_rendering = false;
    bool has_ext_timeline_semaphore = false;
    bool has_ext_buffer_device_address = false;
    bool has_ext_separate_depth_stencil_layouts = false;
    bool has_ext_scalar_block_layout = false;
    bool has_ext_depth_stencil_resolve = false;
    bool has_ext_create_renderpass2 = false;
    bool has_ext_external_memory = false;
    bool has_ext_external_memory_fd = false;
    bool has_ext_external_memory_dma_buf = false;
    VkExternalMemoryHandleTypeFlagBits export_buffer_handle_type = static_cast<VkExternalMemoryHandleTypeFlagBits>(0);
    bool feat_dynamic_rendering = false;
    bool feat_timeline_semaphore = false;
    bool feat_buffer_device_address = false;
    bool feat_buffer_device_address_capture_replay = false;
    bool feat_buffer_device_address_multi_device = false;
    bool feat_separate_depth_stencil_layouts = false;
    bool feat_scalar_block_layout = false;
    u64 max_timeline_semaphore_value_difference = 0;
    u32 supported_depth_resolve_modes = 0;
    u32 supported_stencil_resolve_modes = 0;
    u32 independent_resolve_none = 0;
    u32 independent_resolve = 0;
    u32 driver_id = 0;
    char driver_name[256]{};
    char driver_info[256]{};
    u8 conformance[4]{};
};

struct LogicalDeviceState {
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    u32 queue_family = 0;
    VkPhysicalDeviceMemoryProperties memory{};
    u64 non_coherent_atom = 64;
    bool dynamic_rendering_enabled = false;
    bool timeline_semaphore_enabled = false;
    bool buffer_device_address_enabled = false;
    bool separate_depth_stencil_layouts_enabled = false;
    bool scalar_block_layout_enabled = false;
    PFN_vkCmdBeginRendering p_cmd_begin_rendering = nullptr;
    PFN_vkCmdEndRendering p_cmd_end_rendering = nullptr;
    PFN_vkSignalSemaphore p_signal_semaphore = nullptr;
    PFN_vkWaitSemaphores p_wait_semaphores = nullptr;
    PFN_vkGetSemaphoreCounterValue p_get_semaphore_counter = nullptr;
    PFN_vkGetBufferDeviceAddress p_get_buffer_device_address = nullptr;
    PFN_vkCreateRenderPass2 p_create_render_pass2 = nullptr;
    PFN_vkGetMemoryFdKHR p_get_memory_fd = nullptr;
    VkExternalMemoryHandleTypeFlagBits export_handle_type = static_cast<VkExternalMemoryHandleTypeFlagBits>(0);
};

struct SurfaceState {
    u64 owner_instance = 0;
    u64 hwnd = 0;
};

struct SwapchainState {
    u64 owner_device = 0;
    u64 surface = 0;
    VkDevice device = VK_NULL_HANDLE;
    u32 width = 0;
    u32 height = 0;
    u32 format = 0;
    u32 next_index = 0;
    std::vector<u64> image_handles;
    std::vector<u64> memory_handles;
    VkCommandPool present_pool = VK_NULL_HANDLE;
    VkCommandBuffer present_cmd = VK_NULL_HANDLE;
    VkFence present_fence = VK_NULL_HANDLE;
    VkBuffer staging_buf = VK_NULL_HANDLE;
    VkDeviceMemory staging_mem = VK_NULL_HANDLE;
    void* staging_ptr = nullptr;
    bool staging_coherent = true;
    int present_fd = -1;
    void* present_ptr = nullptr;
    u32 present_mem_id = 0;
    u32 present_mem_size = 0;
    bool present_pending = false;
};

struct ShaderModuleState {
    u64 owner_device = 0;
    VkDevice device = VK_NULL_HANDLE;
    VkShaderModule module = VK_NULL_HANDLE;
};

struct BufferState {
    u64 owner_device = 0;
    VkDevice device = VK_NULL_HANDLE;
    VkBuffer buffer = VK_NULL_HANDLE;
    u64 size = 0;
    u32 usage = 0;
    u32 sharing_mode = 0;
    bool has_external_memory = false;
    u32 bound_memory_flags = 0;
    u64 bound_memory = 0;
    u64 bound_offset = 0;
};

struct MemoryState {
    u64 owner_device = 0;
    VkDevice device = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    u64 size = 0;
    u64 mapped_size = 0;
    u32 alloc_flags = 0;
    bool coherent = true;
    bool has_export_info = false;
    bool exportable = false;
    u64 non_coherent_atom = 64;
    void* mapped_ptr = nullptr;
    int export_fd = -1;
    u32 export_map_id = 0;
};

struct ImageState {
    u64 owner_device = 0;
    VkDevice device = VK_NULL_HANDLE;
    VkImage image = VK_NULL_HANDLE;
    u32 format = 0;
    u32 width = 0;
    u32 height = 0;
    u32 depth = 1;
    u32 mip_levels = 1;
    u64 bound_memory = 0;
};

struct ImageViewState {
    u64 owner_device = 0;
    VkDevice device = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    u64 image_handle = 0;
};

struct FenceState {
    u64 owner_device = 0;
    VkDevice device = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
};

struct SemaphoreState {
    u64 owner_device = 0;
    VkDevice device = VK_NULL_HANDLE;
    VkSemaphore semaphore = VK_NULL_HANDLE;
    bool is_timeline = false;
};

struct CommandPoolState {
    u64 owner_device = 0;
    VkDevice device = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
};

struct RenderPassState {
    u64 owner_device = 0;
    VkDevice device = VK_NULL_HANDLE;
    VkRenderPass rp = VK_NULL_HANDLE;
};

struct FramebufferState {
    u64 owner_device = 0;
    VkDevice device = VK_NULL_HANDLE;
    VkFramebuffer fb = VK_NULL_HANDLE;
};

struct PipelineLayoutState {
    u64 owner_device = 0;
    VkDevice device = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
};

struct PipelineState {
    u64 owner_device = 0;
    VkDevice device = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
};

struct CommandBufferState {
    u64 owner_device = 0;
    VkDevice device = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
};

struct SamplerState {
    u64 owner_device = 0;
    VkDevice device = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
};

struct DescriptorSetLayoutState {
    u64 owner_device = 0;
    VkDevice device = VK_NULL_HANDLE;
    VkDescriptorSetLayout layout = VK_NULL_HANDLE;
};

struct DescriptorPoolState {
    u64 owner_device = 0;
    VkDevice device = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
};

struct DescriptorSetState {
    u64 owner_device = 0;
    u64 owner_pool = 0;
    VkDevice device = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
};

struct BufferViewState {
    u64 owner_device = 0;
    VkDevice device = VK_NULL_HANDLE;
    VkBufferView view = VK_NULL_HANDLE;
};

struct QueryPoolState {
    u64 owner_device = 0;
    VkDevice device = VK_NULL_HANDLE;
    VkQueryPool pool = VK_NULL_HANDLE;
};

struct VulkanDaemon final : ControlHandler, Backend {
    Header* header = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
    u32 api_version = VK_API_VERSION_1_0;
    std::vector<VkExtensionProperties> instance_exts;
    std::vector<u64> physical_handles;
    HandleTable<PhysicalDeviceState> physicals;
    HandleTable<LogicalDeviceState> devices;
    HandleTable<ShaderModuleState> shaders;
    HandleTable<BufferState> buffers;
    HandleTable<MemoryState> memories;
    HandleTable<ImageState> images;
    HandleTable<ImageViewState> image_views;
    HandleTable<FenceState> fences;
    HandleTable<SemaphoreState> semaphores;
    HandleTable<CommandPoolState> command_pools;
    HandleTable<RenderPassState> render_passes;
    HandleTable<FramebufferState> framebuffers;
    HandleTable<PipelineLayoutState> pipeline_layouts;
    HandleTable<PipelineState> pipelines;
    HandleTable<CommandBufferState> command_buffers;
    HandleTable<SurfaceState> surfaces;
    HandleTable<SwapchainState> swapchains;
    HandleTable<SamplerState> samplers;
    HandleTable<DescriptorSetLayoutState> descriptor_set_layouts;
    HandleTable<DescriptorPoolState> descriptor_pools;
    HandleTable<DescriptorSetState> descriptor_sets;
    HandleTable<BufferViewState> buffer_views;
    HandleTable<QueryPoolState> query_pools;
    std::unordered_map<u32, std::shared_ptr<SwapchainState>> present_maps;
    std::unordered_map<u32, std::shared_ptr<MemoryState>> exported_maps;
    u32 next_mem_id = 1;

    void release_swapchain_resources(SwapchainState& sw) {
        if (sw.present_mem_id) {
            present_maps.erase(sw.present_mem_id);
            sw.present_mem_id = 0;
        }
        if (sw.present_ptr) {
            munmap(sw.present_ptr, sw.present_mem_size);
            sw.present_ptr = nullptr;
        }
        if (sw.present_fd >= 0) {
            ::close(sw.present_fd);
            sw.present_fd = -1;
        }
        if (sw.device != VK_NULL_HANDLE) {
            if (sw.staging_ptr && sw.staging_mem != VK_NULL_HANDLE) {
                vkUnmapMemory(sw.device, sw.staging_mem);
                sw.staging_ptr = nullptr;
            }
            if (sw.staging_buf != VK_NULL_HANDLE) {
                vkDestroyBuffer(sw.device, sw.staging_buf, nullptr);
                sw.staging_buf = VK_NULL_HANDLE;
            }
            if (sw.staging_mem != VK_NULL_HANDLE) {
                vkFreeMemory(sw.device, sw.staging_mem, nullptr);
                sw.staging_mem = VK_NULL_HANDLE;
            }
            if (sw.present_fence != VK_NULL_HANDLE) {
                vkDestroyFence(sw.device, sw.present_fence, nullptr);
                sw.present_fence = VK_NULL_HANDLE;
            }
            if (sw.present_pool != VK_NULL_HANDLE) {
                vkDestroyCommandPool(sw.device, sw.present_pool, nullptr);
                sw.present_pool = VK_NULL_HANDLE;
                sw.present_cmd = VK_NULL_HANDLE;
            }
        }
    }

    bool init(bool probe) {
        // Mesa Turnip v26.0.0 R8 on Adreno 618 triggers a KGSL IOMMU page fault at addr=0
        // during GMEM binning (e.g. Blender's overlay_grid pass) and 8x8 UBWC tile corruption
        // in sysmem mode. Limit this workaround to Adreno 618 and respect any caller TU_DEBUG.
        if (is_adreno_618()) {
            setenv("TU_DEBUG", "sysmem,noubwc", 0);
        }

#ifdef __ANDROID__
        if (!pnt_vk_loader::init(probe)) {
            if (probe) std::printf("no: vulkan loader init failed (%s)\n", pnt_vk_loader::last_error());
            return false;
        }
        std::vector<VkPhysicalDevice> devs;
        for (int attempt = 0; attempt < 2; ++attempt) {
            api_version = VK_API_VERSION_1_0;
            instance_exts.clear();
            if (vkGetInstanceProcAddr) {
                if (auto enum_ver = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(
                        vkGetInstanceProcAddr(nullptr, "vkEnumerateInstanceVersion"))) {
                    if (enum_ver(&api_version) != VK_SUCCESS) api_version = VK_API_VERSION_1_0;
                }
            }
            u32 ext_count = 0;
            if (vkEnumerateInstanceExtensionProperties &&
                vkEnumerateInstanceExtensionProperties(nullptr, &ext_count, nullptr) == VK_SUCCESS && ext_count) {
                instance_exts.resize(ext_count);
                if (vkEnumerateInstanceExtensionProperties(nullptr, &ext_count, instance_exts.data()) != VK_SUCCESS) {
                    instance_exts.clear();
                } else {
                    instance_exts.resize(ext_count);
                }
            }

            VkApplicationInfo app{};
            app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
            app.pApplicationName = "PocketNT pntvk";
            app.apiVersion = api_version;

            VkInstanceCreateInfo ci{};
            ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
            ci.pApplicationInfo = &app;
            instance = VK_NULL_HANDLE;
            if (vkCreateInstance(&ci, nullptr, &instance) != VK_SUCCESS || instance == VK_NULL_HANDLE) {
                if (attempt == 0 && pnt_vk_loader::fallback_to_system("vkCreateInstance failed")) continue;
                if (probe) std::puts("no: vkCreateInstance failed");
                return false;
            }
            if (!pnt_vk_loader::load_instance(instance)) {
                if (vkDestroyInstance) vkDestroyInstance(instance, nullptr);
                instance = VK_NULL_HANDLE;
                if (attempt == 0 && pnt_vk_loader::fallback_to_system("load_instance failed")) continue;
                if (probe) std::puts("no: load_instance failed");
                return false;
            }

            u32 dev_count = 0;
            if (vkEnumeratePhysicalDevices(instance, &dev_count, nullptr) != VK_SUCCESS || dev_count == 0) {
                if (vkDestroyInstance) vkDestroyInstance(instance, nullptr);
                instance = VK_NULL_HANDLE;
                if (attempt == 0 && pnt_vk_loader::fallback_to_system("no Vulkan physical device")) continue;
                if (probe) std::puts("no: no Vulkan physical device");
                return false;
            }
            devs.resize(dev_count);
            if (vkEnumeratePhysicalDevices(instance, &dev_count, devs.data()) != VK_SUCCESS || dev_count == 0) {
                if (vkDestroyInstance) vkDestroyInstance(instance, nullptr);
                instance = VK_NULL_HANDLE;
                if (attempt == 0 && pnt_vk_loader::fallback_to_system("vkEnumeratePhysicalDevices failed")) continue;
                if (probe) std::puts("no: vkEnumeratePhysicalDevices failed");
                return false;
            }
            devs.resize(dev_count);
            break;
        }
#else
        api_version = VK_API_VERSION_1_0;
        instance_exts.clear();
        if (auto enum_ver = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(
                vkGetInstanceProcAddr(nullptr, "vkEnumerateInstanceVersion"))) {
            if (enum_ver(&api_version) != VK_SUCCESS) api_version = VK_API_VERSION_1_0;
        }
        u32 ext_count = 0;
        if (vkEnumerateInstanceExtensionProperties(nullptr, &ext_count, nullptr) == VK_SUCCESS && ext_count) {
            instance_exts.resize(ext_count);
            if (vkEnumerateInstanceExtensionProperties(nullptr, &ext_count, instance_exts.data()) != VK_SUCCESS) {
                instance_exts.clear();
            } else {
                instance_exts.resize(ext_count);
            }
        }

        VkApplicationInfo app{};
        app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        app.pApplicationName = "PocketNT pntvk";
        app.apiVersion = api_version;

        VkInstanceCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        ci.pApplicationInfo = &app;
        instance = VK_NULL_HANDLE;
        if (vkCreateInstance(&ci, nullptr, &instance) != VK_SUCCESS || instance == VK_NULL_HANDLE) {
            if (probe) std::puts("no: vkCreateInstance failed");
            return false;
        }

        u32 dev_count = 0;
        if (vkEnumeratePhysicalDevices(instance, &dev_count, nullptr) != VK_SUCCESS || dev_count == 0) {
            vkDestroyInstance(instance, nullptr);
            instance = VK_NULL_HANDLE;
            if (probe) std::puts("no: no Vulkan physical device");
            return false;
        }
        std::vector<VkPhysicalDevice> devs(dev_count);
        if (vkEnumeratePhysicalDevices(instance, &dev_count, devs.data()) != VK_SUCCESS || dev_count == 0) {
            vkDestroyInstance(instance, nullptr);
            instance = VK_NULL_HANDLE;
            if (probe) std::puts("no: vkEnumeratePhysicalDevices failed");
            return false;
        }
        devs.resize(dev_count);
#endif

        auto p_ext_buf_props = reinterpret_cast<PFN_vkGetPhysicalDeviceExternalBufferProperties>(
            vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceExternalBufferProperties"));
        auto p_features2 = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(
            vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2"));
        auto p_props2 = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(
            vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceProperties2"));

        for (VkPhysicalDevice pd : devs) {
            auto st = std::make_shared<PhysicalDeviceState>();
            st->device = pd;
            vkGetPhysicalDeviceProperties(pd, &st->props);
            vkGetPhysicalDeviceFeatures(pd, &st->features);
            vkGetPhysicalDeviceMemoryProperties(pd, &st->memory);
            u32 qn = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(pd, &qn, nullptr);
            if (qn) {
                st->queues.resize(qn);
                vkGetPhysicalDeviceQueueFamilyProperties(pd, &qn, st->queues.data());
                st->queues.resize(qn);
            }
            u32 dex_n = 0;
            if (vkEnumerateDeviceExtensionProperties(pd, nullptr, &dex_n, nullptr) == VK_SUCCESS && dex_n) {
                st->device_exts.resize(dex_n);
                if (vkEnumerateDeviceExtensionProperties(pd, nullptr, &dex_n, st->device_exts.data()) != VK_SUCCESS) {
                    st->device_exts.clear();
                } else {
                    st->device_exts.resize(dex_n);
                }
            }
            auto has_ext = [&](const char* name) {
                for (const auto& e : st->device_exts) {
                    if (std::strcmp(e.extensionName, name) == 0) return true;
                }
                return false;
            };
            st->has_ext_dynamic_rendering = has_ext(VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME);
            st->has_ext_timeline_semaphore = has_ext(VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
            st->has_ext_buffer_device_address = has_ext(VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME);
            st->has_ext_separate_depth_stencil_layouts = has_ext(VK_KHR_SEPARATE_DEPTH_STENCIL_LAYOUTS_EXTENSION_NAME);
            st->has_ext_scalar_block_layout = has_ext(VK_EXT_SCALAR_BLOCK_LAYOUT_EXTENSION_NAME);
            st->has_ext_depth_stencil_resolve = has_ext(VK_KHR_DEPTH_STENCIL_RESOLVE_EXTENSION_NAME);
            st->has_ext_create_renderpass2 = has_ext(VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME);
            st->has_ext_external_memory = has_ext(VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME);
            st->has_ext_external_memory_fd = has_ext(VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME);
            st->has_ext_external_memory_dma_buf = has_ext(VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME);
            if (st->has_ext_external_memory && st->has_ext_external_memory_fd) {
                const VkExternalMemoryHandleTypeFlagBits candidates[] = {
                    st->has_ext_external_memory_dma_buf ? VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT
                                                        : VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT,
                    VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT,
                };
                for (VkExternalMemoryHandleTypeFlagBits htype : candidates) {
                    if (p_ext_buf_props) {
                        VkPhysicalDeviceExternalBufferInfo ebi{
                            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_BUFFER_INFO,
                            nullptr,
                            0,
                            VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                            htype,
                        };
                        VkExternalBufferProperties ebp{VK_STRUCTURE_TYPE_EXTERNAL_BUFFER_PROPERTIES};
                        p_ext_buf_props(pd, &ebi, &ebp);
                        if (ebp.externalMemoryProperties.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT) {
                            st->export_buffer_handle_type = htype;
                            break;
                        }
                    } else {
                        st->export_buffer_handle_type = htype;
                        break;
                    }
                }
            }
            if (p_features2) {
                VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
                VkPhysicalDeviceDynamicRenderingFeatures dr{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES};
                VkPhysicalDeviceTimelineSemaphoreFeatures ts{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES};
                VkPhysicalDeviceBufferDeviceAddressFeatures bda{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES};
                VkPhysicalDeviceSeparateDepthStencilLayoutsFeatures sdsl{
                    VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SEPARATE_DEPTH_STENCIL_LAYOUTS_FEATURES};
                VkPhysicalDeviceScalarBlockLayoutFeatures sbl{
                    VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SCALAR_BLOCK_LAYOUT_FEATURES};
                void** tail = &f2.pNext;
                auto chain = [&](auto& s) { *tail = &s; tail = &s.pNext; };
                if (st->has_ext_dynamic_rendering || st->props.apiVersion >= VK_API_VERSION_1_3) chain(dr);
                if (st->has_ext_timeline_semaphore || st->props.apiVersion >= VK_API_VERSION_1_2) chain(ts);
                if (st->has_ext_buffer_device_address || st->props.apiVersion >= VK_API_VERSION_1_2) chain(bda);
                if (st->has_ext_separate_depth_stencil_layouts || st->props.apiVersion >= VK_API_VERSION_1_2) chain(sdsl);
                if (st->has_ext_scalar_block_layout || st->props.apiVersion >= VK_API_VERSION_1_2) chain(sbl);
                p_features2(pd, &f2);
                st->feat_dynamic_rendering = dr.dynamicRendering != VK_FALSE;
                st->feat_timeline_semaphore = ts.timelineSemaphore != VK_FALSE;
                st->feat_buffer_device_address = bda.bufferDeviceAddress != VK_FALSE;
                st->feat_buffer_device_address_capture_replay = bda.bufferDeviceAddressCaptureReplay != VK_FALSE;
                st->feat_buffer_device_address_multi_device = bda.bufferDeviceAddressMultiDevice != VK_FALSE;
                st->feat_separate_depth_stencil_layouts = sdsl.separateDepthStencilLayouts != VK_FALSE;
                st->feat_scalar_block_layout = sbl.scalarBlockLayout != VK_FALSE;
            }
            if (p_props2) {
                VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
                VkPhysicalDeviceTimelineSemaphoreProperties tsp{
                    VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_PROPERTIES};
                VkPhysicalDeviceDriverProperties dp{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
                VkPhysicalDeviceDepthStencilResolveProperties dsr{
                    VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_STENCIL_RESOLVE_PROPERTIES};
                void** ptail = &p2.pNext;
                auto pchain = [&](auto& s) { *ptail = &s; ptail = &s.pNext; };
                const bool want_tsp = st->has_ext_timeline_semaphore || st->props.apiVersion >= VK_API_VERSION_1_2;
                const bool want_dp = has_ext(VK_KHR_DRIVER_PROPERTIES_EXTENSION_NAME) || st->props.apiVersion >= VK_API_VERSION_1_2;
                const bool want_dsr = st->has_ext_depth_stencil_resolve || st->props.apiVersion >= VK_API_VERSION_1_2;
                if (want_tsp) pchain(tsp);
                if (want_dp) pchain(dp);
                if (want_dsr) pchain(dsr);
                p_props2(pd, &p2);
                if (want_tsp) st->max_timeline_semaphore_value_difference = tsp.maxTimelineSemaphoreValueDifference;
                if (want_dsr) {
                    st->supported_depth_resolve_modes = dsr.supportedDepthResolveModes;
                    st->supported_stencil_resolve_modes = dsr.supportedStencilResolveModes;
                    st->independent_resolve_none = dsr.independentResolveNone ? 1u : 0u;
                    st->independent_resolve = dsr.independentResolve ? 1u : 0u;
                }
                if (want_dp) {
                    st->driver_id = static_cast<u32>(dp.driverID);
                    std::strncpy(st->driver_name, dp.driverName, sizeof(st->driver_name) - 1);
                    std::strncpy(st->driver_info, dp.driverInfo, sizeof(st->driver_info) - 1);
                    st->conformance[0] = dp.conformanceVersion.major;
                    st->conformance[1] = dp.conformanceVersion.minor;
                    st->conformance[2] = dp.conformanceVersion.subminor;
                    st->conformance[3] = dp.conformanceVersion.patch;
                }
            }
            const u64 h = physicals.insert(std::move(st));
            if (h) physical_handles.push_back(h);
        }

        auto first = physical_handles.empty() ? nullptr : physicals.get(physical_handles[0]);
        const u32 v = first ? first->props.apiVersion : api_version;
        if (probe) {
#ifdef __ANDROID__
            std::printf("gpu %s\nvulkan %u.%u.%u\nvk_driver %s (%s, %s)\ndevices %zu\n",
                        first ? first->props.deviceName : "unknown",
                        VK_API_VERSION_MAJOR(v), VK_API_VERSION_MINOR(v), VK_API_VERSION_PATCH(v),
                        pnt_vk_loader::driver_path(), pnt_vk_loader::driver_source(), pnt_vk_loader::driver_abi(),
                        physical_handles.size());
#else
            std::printf("gpu %s\nvulkan %u.%u.%u\ndevices %zu\n",
                        first ? first->props.deviceName : "unknown",
                        VK_API_VERSION_MAJOR(v), VK_API_VERSION_MINOR(v), VK_API_VERSION_PATCH(v),
                        physical_handles.size());
#endif
            if (first) {
                std::printf("feat dynamicRendering ext=%d feat=%d\n",
                            first->has_ext_dynamic_rendering ? 1 : 0, first->feat_dynamic_rendering ? 1 : 0);
                std::printf("feat timelineSemaphore ext=%d feat=%d\n",
                            first->has_ext_timeline_semaphore ? 1 : 0, first->feat_timeline_semaphore ? 1 : 0);
                std::printf("feat bufferDeviceAddress ext=%d feat=%d captureReplay=%d multiDevice=%d\n",
                            first->has_ext_buffer_device_address ? 1 : 0, first->feat_buffer_device_address ? 1 : 0,
                            first->feat_buffer_device_address_capture_replay ? 1 : 0,
                            first->feat_buffer_device_address_multi_device ? 1 : 0);
                std::printf("feat separateDepthStencilLayouts ext=%d feat=%d\n",
                            first->has_ext_separate_depth_stencil_layouts ? 1 : 0,
                            first->feat_separate_depth_stencil_layouts ? 1 : 0);
                std::printf("feat scalarBlockLayout ext=%d feat=%d\n",
                            first->has_ext_scalar_block_layout ? 1 : 0, first->feat_scalar_block_layout ? 1 : 0);
                std::printf("ext depthStencilResolve=%d createRenderpass2=%d core[geom=%d fragStore=%d cubeArr=%d dualSrc=%d]\n",
                            first->has_ext_depth_stencil_resolve ? 1 : 0, first->has_ext_create_renderpass2 ? 1 : 0,
                            first->features.geometryShader ? 1 : 0, first->features.fragmentStoresAndAtomics ? 1 : 0,
                            first->features.imageCubeArray ? 1 : 0, first->features.dualSrcBlend ? 1 : 0);
                auto has_dext = [&](const char* n) {
                    for (const auto& e : first->device_exts) if (std::strcmp(e.extensionName, n) == 0) return 1;
                    return 0;
                };
                std::printf("ext extMem=%d extMemFd=%d extMemDmaBuf=%d extMemHost=%d\n",
                            has_dext("VK_KHR_external_memory"), has_dext("VK_KHR_external_memory_fd"),
                            has_dext("VK_EXT_external_memory_dma_buf"), has_dext("VK_EXT_external_memory_host"));
                std::printf("memTypes=%u memHeaps=%u nonCoherentAtom=%llu\n",
                            first->memory.memoryTypeCount, first->memory.memoryHeapCount,
                            (unsigned long long)first->props.limits.nonCoherentAtomSize);
                for (u32 i = 0; i < first->memory.memoryTypeCount; ++i) {
                    std::printf("  memType[%u]: flags=0x%x heap=%u\n", i,
                                first->memory.memoryTypes[i].propertyFlags, first->memory.memoryTypes[i].heapIndex);
                }
                for (u32 i = 0; i < first->memory.memoryHeapCount; ++i) {
                    std::printf("  memHeap[%u]: size=%lluMB flags=0x%x\n", i,
                                (unsigned long long)(first->memory.memoryHeaps[i].size >> 20),
                                first->memory.memoryHeaps[i].flags);
                }
            }
            std::puts("ok");
        } else if (host_diag_enabled() || std::getenv("POCKETNT_VK_TRACE")) {
            std::fprintf(stderr, "[vk] %s, Vulkan %u.%u.%u\n",
                         first ? first->props.deviceName : "unknown",
                         VK_API_VERSION_MAJOR(v), VK_API_VERSION_MINOR(v), VK_API_VERSION_PATCH(v));
        }
        return !physical_handles.empty();
    }

    ~VulkanDaemon() override {
        // The process ends with it, and the driver frees what programs left behind, devices too.
        instance = VK_NULL_HANDLE;
    }

    static bool is_advertised_device_ext(const PhysicalDeviceState& st, const char* name) {
        if (!name || !name[0]) return false;
        if (std::strcmp(name, "VK_KHR_swapchain") == 0) return true;
        bool host_has = false;
        for (const auto& e : st.device_exts) {
            if (std::strcmp(e.extensionName, name) == 0) { host_has = true; break; }
        }
        if (!host_has) return false;
        static const char* const kAllowed[] = {
            "VK_KHR_maintenance1", "VK_KHR_maintenance2",
            "VK_KHR_get_memory_requirements2", "VK_KHR_dedicated_allocation", "VK_KHR_bind_memory2",
            "VK_KHR_image_format_list", "VK_KHR_sampler_mirror_clamp_to_edge",
            "VK_KHR_storage_buffer_storage_class", "VK_KHR_shader_draw_parameters",
            "VK_KHR_relaxed_block_layout", "VK_KHR_variable_pointers", "VK_KHR_16bit_storage",
            "VK_KHR_driver_properties",
            "VK_KHR_shader_float16_int8", "VK_KHR_8bit_storage", "VK_KHR_uniform_buffer_standard_layout",
        };
        for (const char* ok_name : kAllowed) {
            if (std::strcmp(name, ok_name) == 0) return true;
        }
        if (std::strcmp(name, VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME) == 0)
            return st.has_ext_dynamic_rendering && st.feat_dynamic_rendering;
        if (std::strcmp(name, VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME) == 0)
            return st.has_ext_timeline_semaphore && st.feat_timeline_semaphore;
        if (std::strcmp(name, VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME) == 0)
            return st.has_ext_buffer_device_address && st.feat_buffer_device_address;
        if (std::strcmp(name, VK_KHR_SEPARATE_DEPTH_STENCIL_LAYOUTS_EXTENSION_NAME) == 0)
            return st.has_ext_separate_depth_stencil_layouts && st.feat_separate_depth_stencil_layouts;
        if (std::strcmp(name, VK_EXT_SCALAR_BLOCK_LAYOUT_EXTENSION_NAME) == 0)
            return st.has_ext_scalar_block_layout && st.feat_scalar_block_layout;
        if (std::strcmp(name, VK_KHR_DEPTH_STENCIL_RESOLVE_EXTENSION_NAME) == 0)
            return st.has_ext_depth_stencil_resolve;
        if (std::strcmp(name, VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME) == 0)
            return st.has_ext_create_renderpass2;
        return false;
    }

    // Verifies that an exported memory FD maps directly to the same backing pages at offset 0 as
    // vkMapMemory. Some drivers (e.g. Mesa llvmpipe OPAQUE_FD) place driver-private metadata at the
    // start of the exported FD; when detected, disable direct FD export so vkMapMemory cleanly falls
    // back to ReadMemory/WriteMemory via host vkMapMemory.
    static bool verify_direct_export_fd(LogicalDeviceState& dev) {
        if (!dev.p_get_memory_fd || dev.export_handle_type == 0) return false;
        constexpr u64 kProbeBytes = 4096;
        VkExternalMemoryBufferCreateInfo embci{
            VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO, nullptr,
            static_cast<VkExternalMemoryHandleTypeFlags>(dev.export_handle_type)};
        VkBufferCreateInfo bci{};
        bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bci.pNext = &embci;
        bci.size = kProbeBytes;
        bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VkBuffer buf = VK_NULL_HANDLE;
        if (vkCreateBuffer(dev.device, &bci, nullptr, &buf) != VK_SUCCESS || buf == VK_NULL_HANDLE) return false;

        VkMemoryRequirements mr{};
        vkGetBufferMemoryRequirements(dev.device, buf, &mr);
        u32 mem_type = ~0u;
        bool coherent = false;
        for (int pass = 0; pass < 2 && mem_type == ~0u; ++pass) {
            const VkMemoryPropertyFlags want = pass == 0
                ? (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)
                : VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
            for (u32 i = 0; i < dev.memory.memoryTypeCount; ++i) {
                if ((mr.memoryTypeBits & (1u << i)) && (dev.memory.memoryTypes[i].propertyFlags & want) == want) {
                    mem_type = i;
                    coherent = (dev.memory.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;
                    break;
                }
            }
        }
        if (mem_type == ~0u) {
            vkDestroyBuffer(dev.device, buf, nullptr);
            return false;
        }
        const u64 alloc_size = (std::max<u64>(mr.size, kProbeBytes) + 4095ull) & ~4095ull;
        VkExportMemoryAllocateInfo emai{
            VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, nullptr,
            static_cast<VkExternalMemoryHandleTypeFlags>(dev.export_handle_type)};
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &emai, alloc_size, mem_type};
        VkDeviceMemory mem = VK_NULL_HANDLE;
        if (vkAllocateMemory(dev.device, &mai, nullptr, &mem) != VK_SUCCESS || mem == VK_NULL_HANDLE) {
            vkDestroyBuffer(dev.device, buf, nullptr);
            return false;
        }
        bool same = false;
        int fd = -1;
        void* m = nullptr;
        void* other = MAP_FAILED;
        if (vkBindBufferMemory(dev.device, buf, mem, 0) == VK_SUCCESS) {
            VkMemoryGetFdInfoKHR gi{VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR, nullptr, mem, dev.export_handle_type};
            if (dev.p_get_memory_fd(dev.device, &gi, &fd) == VK_SUCCESS && fd >= 0 &&
                vkMapMemory(dev.device, mem, 0, VK_WHOLE_SIZE, 0, &m) == VK_SUCCESS && m != nullptr) {
                other = mmap(nullptr, static_cast<size_t>(alloc_size), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
                if (other != MAP_FAILED) {
                    auto* here = static_cast<volatile u32*>(m);
                    auto* there = static_cast<volatile u32*>(other);
                    const u64 last = kProbeBytes / 4 - 1;
                    same = true;
                    for (u64 at : {u64(0), last / 2, last}) {
                        const u32 pat1 = 0x504E5400u + static_cast<u32>(at);
                        here[at] = pat1;
                        __sync_synchronize();
                        if (!coherent) {
                            VkMappedMemoryRange rng{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, mem, 0, VK_WHOLE_SIZE};
                            vkFlushMappedMemoryRanges(dev.device, 1, &rng);
                        }
                        if (there[at] != pat1) { same = false; break; }
                        const u32 pat2 = 0xA5A50000u + static_cast<u32>(at);
                        there[at] = pat2;
                        __sync_synchronize();
                        if (!coherent) {
                            VkMappedMemoryRange rng{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, mem, 0, VK_WHOLE_SIZE};
                            vkInvalidateMappedMemoryRanges(dev.device, 1, &rng);
                        }
                        if (here[at] != pat2) { same = false; break; }
                        here[at] = 0;
                    }
                    munmap(other, static_cast<size_t>(alloc_size));
                }
            }
        }
        if (m) vkUnmapMemory(dev.device, mem);
        if (fd >= 0) ::close(fd);
        vkDestroyBuffer(dev.device, buf, nullptr);
        vkFreeMemory(dev.device, mem, nullptr);
        if (!same) {
            host_diag_once("export_fd_mismatch", "direct export FD does not match vkMapMemory at offset 0; using shadow fallback");
        }
        return same;
    }

    static u64 read_handle(const u8* in, u32 in_size) {
        if (in_size < sizeof(u64)) return 0;
        u64 h = 0;
        std::memcpy(&h, in, sizeof(h));
        return h;
    }

    i32 on_query(Op op, const u8* in, u32 in_size, std::vector<u8>& out) override {
        const i32 rc = dispatch_query(op, in, in_size, out);
        if (rc < 0) {
            if (host_diag_enabled()) {
                host_diag_once("op_fail_" + std::to_string(static_cast<u32>(op)), "dispatch_query FAILED op=%u in_size=%u",
                               static_cast<unsigned>(op), in_size);
            } else if (std::getenv("POCKETNT_VK_TRACE")) {
                std::fprintf(stderr, "[vk] op=%u failed (in_size=%u)\n", static_cast<unsigned>(op), in_size);
            }
        }
        return rc;
    }

    i32 dispatch_query(Op op, const u8* in, u32 in_size, std::vector<u8>& out) {
        out.clear();
        switch (op) {
        case Op::Ping:
            return 0;
        case Op::GetInstanceVersion: {
            const u32 ver = clamp_api_version(api_version);
            out.resize(sizeof(u32));
            std::memcpy(out.data(), &ver, sizeof(u32));
            return 0;
        }
        case Op::EnumerateInstanceExtensions: {
            std::vector<ExtensionPropertyPayload> exts;
            auto add_ext = [&](const char* name, u32 spec) {
                for (const auto& e : exts) {
                    if (std::strcmp(e.name, name) == 0) return;
                }
                ExtensionPropertyPayload p{};
                std::strncpy(p.name, name, sizeof(p.name) - 1);
                p.spec_version = spec;
                exts.push_back(p);
            };
            add_ext("VK_KHR_surface", 25);
            add_ext("VK_KHR_win32_surface", 6);
            add_ext("VK_KHR_get_physical_device_properties2", 2);
            for (const auto& e : instance_exts) {
                if (std::strstr(e.extensionName, "android") || std::strstr(e.extensionName, "ANDROID")) continue;
                if (std::strcmp(e.extensionName, "VK_KHR_surface") == 0 ||
                    std::strcmp(e.extensionName, "VK_KHR_get_physical_device_properties2") == 0 ||
                    std::strcmp(e.extensionName, "VK_KHR_device_group_creation") == 0 ||
                    std::strcmp(e.extensionName, "VK_KHR_external_memory_capabilities") == 0 ||
                    std::strcmp(e.extensionName, "VK_KHR_external_semaphore_capabilities") == 0 ||
                    std::strcmp(e.extensionName, "VK_KHR_external_fence_capabilities") == 0) {
                    add_ext(e.extensionName, e.specVersion);
                }
            }
            const size_t max_items = kMaxQueryBytes / sizeof(ExtensionPropertyPayload);
            const size_t count = std::min(exts.size(), max_items);
            out.resize(count * sizeof(ExtensionPropertyPayload));
            if (count) std::memcpy(out.data(), exts.data(), out.size());
            return 0;
        }
        case Op::EnumerateDeviceExtensions: {
            auto st = physicals.get(read_handle(in, in_size));
            if (!st) return -1;
            std::vector<ExtensionPropertyPayload> exts;
            auto add_ext = [&](const char* name, u32 spec) {
                for (const auto& e : exts) {
                    if (std::strcmp(e.name, name) == 0) return;
                }
                ExtensionPropertyPayload p{};
                std::strncpy(p.name, name, sizeof(p.name) - 1);
                p.spec_version = spec;
                exts.push_back(p);
            };
            add_ext("VK_KHR_swapchain", 70);
            for (const auto& e : st->device_exts) {
                if (is_advertised_device_ext(*st, e.extensionName)) {
                    add_ext(e.extensionName, e.specVersion);
                }
            }
            const size_t max_items = kMaxQueryBytes / sizeof(ExtensionPropertyPayload);
            const size_t count = std::min(exts.size(), max_items);
            out.resize(count * sizeof(ExtensionPropertyPayload));
            if (count) std::memcpy(out.data(), exts.data(), out.size());
            return 0;
        }
        case Op::GetPhysicalDeviceExtendedFeatures: {
            auto st = physicals.get(read_handle(in, in_size));
            if (!st) return -1;
            ExtendedFeaturesPayload p{};
            p.dynamic_rendering = (st->has_ext_dynamic_rendering && st->feat_dynamic_rendering) ? 1u : 0u;
            p.timeline_semaphore = (st->has_ext_timeline_semaphore && st->feat_timeline_semaphore) ? 1u : 0u;
            p.buffer_device_address = (st->has_ext_buffer_device_address && st->feat_buffer_device_address) ? 1u : 0u;
            p.buffer_device_address_capture_replay =
                (st->has_ext_buffer_device_address && st->feat_buffer_device_address_capture_replay) ? 1u : 0u;
            p.buffer_device_address_multi_device =
                (st->has_ext_buffer_device_address && st->feat_buffer_device_address_multi_device) ? 1u : 0u;
            p.separate_depth_stencil_layouts =
                (st->has_ext_separate_depth_stencil_layouts && st->feat_separate_depth_stencil_layouts) ? 1u : 0u;
            p.scalar_block_layout = (st->has_ext_scalar_block_layout && st->feat_scalar_block_layout) ? 1u : 0u;
            p.host_api_version = st->props.apiVersion;
            p.driver_id = st->driver_id;
            p.supported_depth_resolve_modes = st->supported_depth_resolve_modes;
            p.supported_stencil_resolve_modes = st->supported_stencil_resolve_modes;
            p.independent_resolve_none = st->independent_resolve_none;
            p.independent_resolve = st->independent_resolve;
            p.max_timeline_semaphore_value_difference = st->max_timeline_semaphore_value_difference;
            std::memcpy(p.driver_name, st->driver_name, sizeof(p.driver_name));
            std::memcpy(p.driver_info, st->driver_info, sizeof(p.driver_info));
            std::memcpy(p.conformance, st->conformance, sizeof(p.conformance));
            out.resize(sizeof(p));
            std::memcpy(out.data(), &p, sizeof(p));
            return 0;
        }
        case Op::GetPhysicalDeviceFormatProperties: {
            if (in_size < sizeof(GetFormatPropertiesReq)) return -1;
            GetFormatPropertiesReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = physicals.get(req.physical_device);
            if (!st) return -1;
            VkFormatProperties fp{};
            vkGetPhysicalDeviceFormatProperties(st->device, static_cast<VkFormat>(req.format), &fp);
            FormatPropertiesPayload p{fp.linearTilingFeatures, fp.optimalTilingFeatures, fp.bufferFeatures, 0};
            out.resize(sizeof(p));
            std::memcpy(out.data(), &p, sizeof(p));
            return 0;
        }
        case Op::GetPhysicalDeviceImageFormatProperties: {
            if (in_size < sizeof(GetImageFormatPropertiesReq)) return -1;
            GetImageFormatPropertiesReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = physicals.get(req.physical_device);
            if (!st) return -1;
            VkImageFormatProperties ifp{};
            const VkResult r = vkGetPhysicalDeviceImageFormatProperties(
                st->device, static_cast<VkFormat>(req.format), static_cast<VkImageType>(req.type),
                static_cast<VkImageTiling>(req.tiling), req.usage, req.flags, &ifp);
            ImageFormatPropertiesPayload p{};
            p.max_width = ifp.maxExtent.width;
            p.max_height = ifp.maxExtent.height;
            p.max_depth = ifp.maxExtent.depth;
            p.max_mip_levels = ifp.maxMipLevels;
            p.max_array_layers = ifp.maxArrayLayers;
            p.sample_counts = ifp.sampleCounts;
            p.max_resource_size = ifp.maxResourceSize;
            p.vk_result = static_cast<i32>(r);
            out.resize(sizeof(p));
            std::memcpy(out.data(), &p, sizeof(p));
            return 0;
        }
        case Op::EnumeratePhysicalDevices: {
            out.resize(physical_handles.size() * sizeof(u64));
            if (!physical_handles.empty()) {
                std::memcpy(out.data(), physical_handles.data(), out.size());
            }
            return 0;
        }
        case Op::GetPhysicalDeviceProperties: {
            auto st = physicals.get(read_handle(in, in_size));
            if (!st) return -1;
            PhysicalDevicePropsPayload p{};
            p.api_version = clamp_api_version(st->props.apiVersion);
            p.driver_version = st->props.driverVersion;
            p.vendor_id = st->props.vendorID;
            p.device_id = st->props.deviceID;
            p.device_type = static_cast<u32>(st->props.deviceType);
            p.max_image_dimension_2d = st->props.limits.maxImageDimension2D;
            p.max_bound_descriptor_sets = st->props.limits.maxBoundDescriptorSets;
            p.max_push_constants_size = st->props.limits.maxPushConstantsSize;
            p.min_uniform_buffer_offset_alignment = st->props.limits.minUniformBufferOffsetAlignment;
            p.min_storage_buffer_offset_alignment = st->props.limits.minStorageBufferOffsetAlignment;
            std::strncpy(p.device_name, st->props.deviceName, sizeof(p.device_name) - 1);
            std::memcpy(p.pipeline_cache_uuid, st->props.pipelineCacheUUID, sizeof(p.pipeline_cache_uuid));
            static_assert(sizeof(st->props.limits) == sizeof(p.limits));
            std::memcpy(p.limits, &st->props.limits, sizeof(p.limits));
            out.resize(sizeof(p));
            std::memcpy(out.data(), &p, sizeof(p));
            return 0;
        }
        case Op::GetPhysicalDeviceQueueFamilies: {
            auto st = physicals.get(read_handle(in, in_size));
            if (!st) return -1;
            const size_t max_items = kMaxQueryBytes / sizeof(QueueFamilyPropsPayload);
            const size_t count = std::min(st->queues.size(), max_items);
            out.resize(count * sizeof(QueueFamilyPropsPayload));
            for (size_t i = 0; i < count; ++i) {
                QueueFamilyPropsPayload p{};
                p.queue_flags = st->queues[i].queueFlags;
                p.queue_count = st->queues[i].queueCount;
                p.timestamp_valid_bits = st->queues[i].timestampValidBits;
                p.min_image_transfer_granularity[0] = st->queues[i].minImageTransferGranularity.width;
                p.min_image_transfer_granularity[1] = st->queues[i].minImageTransferGranularity.height;
                p.min_image_transfer_granularity[2] = st->queues[i].minImageTransferGranularity.depth;
                std::memcpy(out.data() + i * sizeof(p), &p, sizeof(p));
            }
            return 0;
        }
        case Op::GetPhysicalDeviceMemoryProperties: {
            auto st = physicals.get(read_handle(in, in_size));
            if (!st) return -1;
            MemoryPropertiesPayload p{};
            p.memory_type_count = std::min<u32>(st->memory.memoryTypeCount, kMaxMemoryTypes);
            p.memory_heap_count = std::min<u32>(st->memory.memoryHeapCount, kMaxMemoryHeaps);
            for (u32 i = 0; i < p.memory_type_count; ++i) {
                p.memory_types[i].property_flags = st->memory.memoryTypes[i].propertyFlags;
                p.memory_types[i].heap_index = st->memory.memoryTypes[i].heapIndex;
            }
            for (u32 i = 0; i < p.memory_heap_count; ++i) {
                p.memory_heaps[i].size = st->memory.memoryHeaps[i].size;
                p.memory_heaps[i].flags = st->memory.memoryHeaps[i].flags;
            }
            out.resize(sizeof(p));
            std::memcpy(out.data(), &p, sizeof(p));
            return 0;
        }
        case Op::GetPhysicalDeviceFeatures: {
            auto st = physicals.get(read_handle(in, in_size));
            if (!st) return -1;
            PhysicalDeviceFeaturesPayload p{};
            // Pack the 55 VkBool32 fields of VkPhysicalDeviceFeatures into 64 bits.
            const auto* fields = reinterpret_cast<const VkBool32*>(&st->features);
            for (u32 i = 0; i < 55; ++i) {
                if (fields[i]) p.bitmask_lo |= (1ull << i);
            }
            out.resize(sizeof(p));
            std::memcpy(out.data(), &p, sizeof(p));
            return 0;
        }
        case Op::CreateDevice: {
            auto pd = physicals.get(read_handle(in, in_size));
            if (!pd) return -1;
            u32 qfam = 0;
            for (u32 i = 0; i < pd->queues.size(); ++i) {
                if (pd->queues[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
                    qfam = i;
                    break;
                }
            }
            const float prio = 1.0f;
            VkDeviceQueueCreateInfo qci{};
            qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
            qci.queueFamilyIndex = qfam;
            qci.queueCount = 1;
            qci.pQueuePriorities = &prio;
            std::vector<const char*> simple_exts;
            const VkExternalMemoryHandleTypeFlagBits export_htype = pd->export_buffer_handle_type;
            if (export_htype != 0) {
                simple_exts.push_back(VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME);
                simple_exts.push_back(VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME);
                if (export_htype == VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT) {
                    simple_exts.push_back(VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME);
                }
            }
            VkDeviceCreateInfo dci{};
            dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
            dci.queueCreateInfoCount = 1;
            dci.pQueueCreateInfos = &qci;
            dci.enabledExtensionCount = static_cast<u32>(simple_exts.size());
            dci.ppEnabledExtensionNames = simple_exts.empty() ? nullptr : simple_exts.data();
            VkDevice dev = VK_NULL_HANDLE;
            if (vkCreateDevice(pd->device, &dci, nullptr, &dev) != VK_SUCCESS || dev == VK_NULL_HANDLE) return -1;
#ifdef __ANDROID__
            if (!pnt_vk_loader::load_device(dev)) return -1;
#endif
            auto st = std::make_shared<LogicalDeviceState>();
            st->device = dev;
            st->queue_family = qfam;
            st->memory = pd->memory;
            st->non_coherent_atom = pd->props.limits.nonCoherentAtomSize ? pd->props.limits.nonCoherentAtomSize : 1ull;
            if (export_htype) {
                st->p_get_memory_fd = reinterpret_cast<PFN_vkGetMemoryFdKHR>(vkGetDeviceProcAddr(dev, "vkGetMemoryFdKHR"));
                if (st->p_get_memory_fd) {
                    st->export_handle_type = export_htype;
                    if (!verify_direct_export_fd(*st)) {
                        st->export_handle_type = static_cast<VkExternalMemoryHandleTypeFlagBits>(0);
                    }
                }
            }
            vkGetDeviceQueue(dev, qfam, 0, &st->queue);
            const u64 dh = devices.insert(std::move(st));
            if (!dh) {
                vkDestroyDevice(dev, nullptr);
                return -1;
            }
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &dh, sizeof(u64));
            return 0;
        }
        case Op::CreateDeviceEx: {
            if (in_size < sizeof(CreateDeviceExReq)) return -1;
            CreateDeviceExReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto pd = physicals.get(req.physical_device);
            if (!pd) return -1;
            u32 qfam = req.queue_family_index;
            if (qfam >= pd->queues.size()) {
                qfam = 0;
                for (u32 i = 0; i < pd->queues.size(); ++i) {
                    if (pd->queues[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { qfam = i; break; }
                }
            }
            const float prio = 1.0f;
            VkDeviceQueueCreateInfo qci{};
            qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
            qci.queueFamilyIndex = qfam;
            qci.queueCount = 1;
            qci.pQueuePriorities = &prio;

            std::vector<const char*> enabled_exts;
            std::vector<std::string> ext_storage;
            auto add_device_ext = [&](const char* name) {
                if (!name || !name[0] || std::strcmp(name, "VK_KHR_swapchain") == 0) return;
                for (const auto& existing : ext_storage) {
                    if (existing == name) return;
                }
                for (const auto& de : pd->device_exts) {
                    if (std::strcmp(de.extensionName, name) == 0) {
                        ext_storage.emplace_back(name);
                        return;
                    }
                }
            };
            const u32 n_ext = std::min<u32>(req.ext_count, kMaxDeviceExts);
            for (u32 i = 0; i < n_ext; ++i) {
                char name[65]{};
                std::memcpy(name, req.exts[i], 64);
                if (!name[0]) continue;
                if (!is_advertised_device_ext(*pd, name)) return -1;
                add_device_ext(name);
            }

            const u32 ef = req.ext_features_mask;
            const bool want_dr = (ef & kExtFeatDynamicRendering) != 0;
            const bool want_ts = (ef & kExtFeatTimelineSemaphore) != 0;
            const bool want_bda = (ef & kExtFeatBufferDeviceAddress) != 0;
            const bool want_bda_cr = (ef & kExtFeatBufferDeviceAddressCaptureReplay) != 0;
            const bool want_bda_md = (ef & kExtFeatBufferDeviceAddressMultiDevice) != 0;
            const bool want_sdsl = (ef & kExtFeatSeparateDepthStencilLayouts) != 0;
            const bool want_sbl = (ef & kExtFeatScalarBlockLayout) != 0;

            if ((want_dr && !pd->feat_dynamic_rendering) ||
                (want_ts && !pd->feat_timeline_semaphore) ||
                (want_bda && !pd->feat_buffer_device_address) ||
                (want_bda_cr && !pd->feat_buffer_device_address_capture_replay) ||
                (want_bda_md && !pd->feat_buffer_device_address_multi_device) ||
                (want_sdsl && !pd->feat_separate_depth_stencil_layouts) ||
                (want_sbl && !pd->feat_scalar_block_layout)) {
                return -1;
            }
            if (want_dr) add_device_ext(VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME);
            if (want_ts) add_device_ext(VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
            if (want_bda || want_bda_cr || want_bda_md) add_device_ext(VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME);
            if (want_sdsl) add_device_ext(VK_KHR_SEPARATE_DEPTH_STENCIL_LAYOUTS_EXTENSION_NAME);
            if (want_sbl) add_device_ext(VK_EXT_SCALAR_BLOCK_LAYOUT_EXTENSION_NAME);
            const VkExternalMemoryHandleTypeFlagBits export_htype = pd->export_buffer_handle_type;
            if (export_htype != 0) {
                add_device_ext(VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME);
                add_device_ext(VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME);
                if (export_htype == VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT) {
                    add_device_ext(VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME);
                }
            }
            for (const auto& s : ext_storage) enabled_exts.push_back(s.c_str());

            VkPhysicalDeviceFeatures feats{};
            if (req.has_features) {
                const auto* avail = reinterpret_cast<const VkBool32*>(&pd->features);
                auto* dst = reinterpret_cast<VkBool32*>(&feats);
                for (u32 i = 0; i < 55; ++i) {
                    if (req.features_lo & (1ull << i)) {
                        if (!avail[i]) return -1;
                        dst[i] = VK_TRUE;
                    }
                }
            }

            VkPhysicalDeviceDynamicRenderingFeatures dr_feat{
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES, nullptr, VK_TRUE};
            VkPhysicalDeviceTimelineSemaphoreFeatures ts_feat{
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES, nullptr, VK_TRUE};
            VkPhysicalDeviceBufferDeviceAddressFeatures bda_feat{
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES, nullptr,
                want_bda ? VK_TRUE : VK_FALSE, want_bda_cr ? VK_TRUE : VK_FALSE, want_bda_md ? VK_TRUE : VK_FALSE};
            VkPhysicalDeviceSeparateDepthStencilLayoutsFeatures sdsl_feat{
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SEPARATE_DEPTH_STENCIL_LAYOUTS_FEATURES, nullptr, VK_TRUE};
            VkPhysicalDeviceScalarBlockLayoutFeatures sbl_feat{
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SCALAR_BLOCK_LAYOUT_FEATURES, nullptr, VK_TRUE};

            VkDeviceCreateInfo dci{};
            dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
            dci.queueCreateInfoCount = 1;
            dci.pQueueCreateInfos = &qci;
            dci.enabledExtensionCount = static_cast<u32>(enabled_exts.size());
            dci.ppEnabledExtensionNames = enabled_exts.empty() ? nullptr : enabled_exts.data();
            dci.pEnabledFeatures = req.has_features ? &feats : nullptr;
            const void** tail = &dci.pNext;
            auto chain_dev = [&](auto& s) { *tail = &s; tail = const_cast<const void**>(&s.pNext); };
            if (want_dr) chain_dev(dr_feat);
            if (want_ts) chain_dev(ts_feat);
            if (want_bda || want_bda_cr || want_bda_md) chain_dev(bda_feat);
            if (want_sdsl) chain_dev(sdsl_feat);
            if (want_sbl) chain_dev(sbl_feat);

            VkDevice dev = VK_NULL_HANDLE;
            if (vkCreateDevice(pd->device, &dci, nullptr, &dev) != VK_SUCCESS || dev == VK_NULL_HANDLE) return -1;
            auto st = std::make_shared<LogicalDeviceState>();
            st->device = dev;
            st->queue_family = qfam;
            st->memory = pd->memory;
            st->non_coherent_atom = pd->props.limits.nonCoherentAtomSize ? pd->props.limits.nonCoherentAtomSize : 1ull;
            st->dynamic_rendering_enabled = want_dr;
            st->timeline_semaphore_enabled = want_ts;
            st->buffer_device_address_enabled = want_bda;
            st->separate_depth_stencil_layouts_enabled = want_sdsl;
            st->scalar_block_layout_enabled = want_sbl;
            auto load_dev_proc = [&](auto& fn, const char* core_name, const char* khr_name) {
                PFN_vkVoidFunction p = vkGetDeviceProcAddr(dev, core_name);
                if (!p && khr_name) p = vkGetDeviceProcAddr(dev, khr_name);
                fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(p);
            };
            if (want_dr) {
                load_dev_proc(st->p_cmd_begin_rendering, "vkCmdBeginRendering", "vkCmdBeginRenderingKHR");
                load_dev_proc(st->p_cmd_end_rendering, "vkCmdEndRendering", "vkCmdEndRenderingKHR");
            }
            if (want_ts) {
                load_dev_proc(st->p_signal_semaphore, "vkSignalSemaphore", "vkSignalSemaphoreKHR");
                load_dev_proc(st->p_wait_semaphores, "vkWaitSemaphores", "vkWaitSemaphoresKHR");
                load_dev_proc(st->p_get_semaphore_counter, "vkGetSemaphoreCounterValue", "vkGetSemaphoreCounterValueKHR");
            }
            if (want_bda) {
                load_dev_proc(st->p_get_buffer_device_address, "vkGetBufferDeviceAddress", "vkGetBufferDeviceAddressKHR");
            }
            load_dev_proc(st->p_create_render_pass2, "vkCreateRenderPass2", "vkCreateRenderPass2KHR");
            if (export_htype) {
                load_dev_proc(st->p_get_memory_fd, "vkGetMemoryFdKHR", nullptr);
                if (st->p_get_memory_fd) {
                    st->export_handle_type = export_htype;
                    if (!verify_direct_export_fd(*st)) {
                        st->export_handle_type = static_cast<VkExternalMemoryHandleTypeFlagBits>(0);
                    }
                }
            }
            vkGetDeviceQueue(dev, qfam, 0, &st->queue);
            const u64 dh = devices.insert(std::move(st));
            if (!dh) {
                vkDestroyDevice(dev, nullptr);
                return -1;
            }
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &dh, sizeof(u64));
            return 0;
        }
        case Op::DestroyDevice: {
            const u64 dh = read_handle(in, in_size);
            auto st = devices.get(dh);
            if (!st) return -1;
            devices.erase(dh);
            if (st->device != VK_NULL_HANDLE) {
                vkDeviceWaitIdle(st->device);
                auto owned = [dh](const auto& o) { return o.owner_device == dh; };
                for (auto& sw : swapchains.take_if(owned)) release_swapchain_resources(*sw);
                (void)command_buffers.take_if(owned);
                (void)descriptor_sets.take_if(owned);
                for (auto& dp : descriptor_pools.take_if(owned)) vkDestroyDescriptorPool(dp->device, dp->pool, nullptr);
                for (auto& dsl : descriptor_set_layouts.take_if(owned))
                    vkDestroyDescriptorSetLayout(dsl->device, dsl->layout, nullptr);
                for (auto& smp : samplers.take_if(owned)) vkDestroySampler(smp->device, smp->sampler, nullptr);
                for (auto& p : command_pools.take_if(owned)) vkDestroyCommandPool(p->device, p->pool, nullptr);
                for (auto& pl : pipelines.take_if(owned)) vkDestroyPipeline(pl->device, pl->pipeline, nullptr);
                for (auto& lo : pipeline_layouts.take_if(owned)) vkDestroyPipelineLayout(lo->device, lo->layout, nullptr);
                for (auto& fb : framebuffers.take_if(owned)) vkDestroyFramebuffer(fb->device, fb->fb, nullptr);
                for (auto& rp : render_passes.take_if(owned)) vkDestroyRenderPass(rp->device, rp->rp, nullptr);
                for (auto& iv : image_views.take_if(owned)) vkDestroyImageView(iv->device, iv->view, nullptr);
                for (auto& im : images.take_if(owned)) vkDestroyImage(im->device, im->image, nullptr);
                for (auto& bv : buffer_views.take_if(owned)) vkDestroyBufferView(bv->device, bv->view, nullptr);
                for (auto& qp : query_pools.take_if(owned)) vkDestroyQueryPool(qp->device, qp->pool, nullptr);
                for (auto& b : buffers.take_if(owned)) vkDestroyBuffer(b->device, b->buffer, nullptr);
                for (auto& sh : shaders.take_if(owned)) vkDestroyShaderModule(sh->device, sh->module, nullptr);
                for (auto& f : fences.take_if(owned)) vkDestroyFence(f->device, f->fence, nullptr);
                for (auto& s : semaphores.take_if(owned)) vkDestroySemaphore(s->device, s->semaphore, nullptr);
                for (auto& m : memories.take_if(owned)) {
                    if (m->export_map_id) exported_maps.erase(m->export_map_id);
                    if (m->export_fd >= 0) { ::close(m->export_fd); m->export_fd = -1; }
                    if (m->mapped_ptr && m->memory != VK_NULL_HANDLE) vkUnmapMemory(m->device, m->memory);
                    vkFreeMemory(m->device, m->memory, nullptr);
                }
                vkDestroyDevice(st->device, nullptr);
            }
            return 0;
        }
        case Op::DeviceWaitIdle: {
            auto st = devices.get(read_handle(in, in_size));
            if (!st || st->device == VK_NULL_HANDLE) return -1;
            return vkDeviceWaitIdle(st->device) == VK_SUCCESS ? 0 : -1;
        }
        case Op::QueueWaitIdle: {
            auto st = devices.get(read_handle(in, in_size));
            if (!st || st->queue == VK_NULL_HANDLE) return -1;
            return vkQueueWaitIdle(st->queue) == VK_SUCCESS ? 0 : -1;
        }
        case Op::RunTriangleTest: {
            const u64 ph = in_size >= sizeof(u64) ? read_handle(in, in_size)
                                                  : (physical_handles.empty() ? 0 : physical_handles[0]);
            auto pd = physicals.get(ph);
            if (!pd) return -1;
            TriangleTestPayload res{};
            (void)run_triangle_test(pd->device, &res);
            out.resize(sizeof(res));
            std::memcpy(out.data(), &res, sizeof(res));
            return 0;
        }
        case Op::CreateShaderModule: {
            if (in_size < sizeof(CreateShaderModuleReq)) return -1;
            CreateShaderModuleReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto dev = devices.get(req.device);
            if (!dev || req.code_size < 20 || (req.code_size & 3u) != 0) return -1;
            if (sizeof(req) + req.code_size > in_size) return -1;
            u32 magic = 0;
            std::memcpy(&magic, in + sizeof(req), sizeof(magic));
            if (magic != 0x07230203u) return -1;
            VkShaderModuleCreateInfo smci{};
            smci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
            smci.codeSize = req.code_size;
            smci.pCode = reinterpret_cast<const uint32_t*>(in + sizeof(req));
            VkShaderModule mod = VK_NULL_HANDLE;
            if (vkCreateShaderModule(dev->device, &smci, nullptr, &mod) != VK_SUCCESS || mod == VK_NULL_HANDLE) return -1;
            auto st = std::make_shared<ShaderModuleState>();
            st->owner_device = req.device;
            st->device = dev->device;
            st->module = mod;
            const u64 h = shaders.insert(std::move(st));
            if (!h) {
                vkDestroyShaderModule(dev->device, mod, nullptr);
                return -1;
            }
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(u64));
            return 0;
        }
        case Op::DestroyShaderModule: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = shaders.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            shaders.erase(req.handle);
            if (st->module != VK_NULL_HANDLE) vkDestroyShaderModule(st->device, st->module, nullptr);
            return 0;
        }
        case Op::CreateBuffer: {
            if (in_size < sizeof(CreateBufferReq)) return -1;
            CreateBufferReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto dev = devices.get(req.device);
            if (!dev || !req.size) return -1;
            if ((req.usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) && !dev->buffer_device_address_enabled) return -1;
            VkExternalMemoryBufferCreateInfo embci{};
            embci.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO;
            embci.handleTypes = dev->export_handle_type;
            VkBufferCreateInfo bci{};
            bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
            bci.pNext = dev->export_handle_type ? &embci : nullptr;
            bci.size = req.size;
            bci.usage = req.usage;
            bci.sharingMode = static_cast<VkSharingMode>(req.sharing_mode);
            VkBuffer buf = VK_NULL_HANDLE;
            if (vkCreateBuffer(dev->device, &bci, nullptr, &buf) != VK_SUCCESS || buf == VK_NULL_HANDLE) {
                if (bci.pNext) {
                    bci.pNext = nullptr;
                    if (vkCreateBuffer(dev->device, &bci, nullptr, &buf) != VK_SUCCESS || buf == VK_NULL_HANDLE) return -1;
                } else {
                    return -1;
                }
            }
            auto st = std::make_shared<BufferState>();
            st->owner_device = req.device;
            st->device = dev->device;
            st->buffer = buf;
            st->size = req.size;
            st->usage = req.usage;
            st->sharing_mode = req.sharing_mode;
            st->has_external_memory = (bci.pNext != nullptr);
            const u64 h = buffers.insert(std::move(st));
            if (!h) {
                vkDestroyBuffer(dev->device, buf, nullptr);
                return -1;
            }
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(u64));
            return 0;
        }
        case Op::DestroyBuffer: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = buffers.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            buffers.erase(req.handle);
            if (st->buffer != VK_NULL_HANDLE) vkDestroyBuffer(st->device, st->buffer, nullptr);
            return 0;
        }
        case Op::GetBufferMemoryRequirements: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = buffers.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            VkMemoryRequirements mr{};
            vkGetBufferMemoryRequirements(st->device, st->buffer, &mr);
            MemoryRequirementsPayload p{};
            p.size = mr.size;
            p.alignment = mr.alignment;
            p.memory_type_bits = mr.memoryTypeBits;
            out.resize(sizeof(p));
            std::memcpy(out.data(), &p, sizeof(p));
            return 0;
        }
        case Op::AllocateMemory: {
            if (in_size < sizeof(AllocateMemoryReq)) return -1;
            AllocateMemoryReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto dev = devices.get(req.device);
            if (!dev || !req.size || req.size > kMaxMemoryMapBytes) return -1;
            if ((req.flags & VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT) && !dev->buffer_device_address_enabled) return -1;
            bool host_visible = false;
            bool coherent = true;
            bool lazily_allocated = false;
            if (req.memory_type_index < dev->memory.memoryTypeCount) {
                const VkMemoryPropertyFlags pf = dev->memory.memoryTypes[req.memory_type_index].propertyFlags;
                host_visible = (pf & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0;
                coherent = (pf & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;
                lazily_allocated = (pf & VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT) != 0;
            }
            const u64 page_aligned_size = (req.size + 4095ull) & ~4095ull;
            // Try exportable allocation on all non-lazy memory types so buffers created with
            // VkExternalMemoryBufferCreateInfo stay spec-compliant even on non-UMA DEVICE_LOCAL heaps.
            const bool try_export = !lazily_allocated && dev->export_handle_type != 0 &&
                                    page_aligned_size <= kMaxMemoryMapBytes;
            VkMemoryAllocateFlagsInfo mafi{};
            mafi.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO;
            mafi.flags = req.flags;
            VkExportMemoryAllocateInfo emai{};
            emai.sType = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO;
            emai.handleTypes = dev->export_handle_type;
            VkMemoryAllocateInfo mai{};
            mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
            mai.allocationSize = try_export ? page_aligned_size : req.size;
            mai.memoryTypeIndex = req.memory_type_index;
            const void** pnext_tail = &mai.pNext;
            if (req.flags) { *pnext_tail = &mafi; pnext_tail = &mafi.pNext; }
            if (try_export) { *pnext_tail = &emai; }
            VkDeviceMemory mem = VK_NULL_HANDLE;
            bool exported_ok = try_export;
            if (vkAllocateMemory(dev->device, &mai, nullptr, &mem) != VK_SUCCESS || mem == VK_NULL_HANDLE) {
                if (try_export) {
                    exported_ok = false;
                    mai.allocationSize = req.size;
                    mai.pNext = req.flags ? &mafi : nullptr;
                    mafi.pNext = nullptr;
                    if (vkAllocateMemory(dev->device, &mai, nullptr, &mem) != VK_SUCCESS || mem == VK_NULL_HANDLE)
                        return -1;
                } else {
                    return -1;
                }
            }
            auto st = std::make_shared<MemoryState>();
            st->owner_device = req.device;
            st->device = dev->device;
            st->memory = mem;
            st->size = req.size;
            st->mapped_size = exported_ok ? page_aligned_size : req.size;
            st->alloc_flags = req.flags;
            st->coherent = coherent;
            st->has_export_info = exported_ok;
            st->exportable = exported_ok && host_visible;
            st->non_coherent_atom = dev->non_coherent_atom ? dev->non_coherent_atom : 1ull;
            const u64 h = memories.insert(std::move(st));
            if (!h) {
                vkFreeMemory(dev->device, mem, nullptr);
                return -1;
            }
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(u64));
            return 0;
        }
        case Op::FreeMemory: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = memories.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            memories.erase(req.handle);
            if (st->export_map_id) {
                exported_maps.erase(st->export_map_id);
                st->export_map_id = 0;
            }
            if (st->export_fd >= 0) {
                ::close(st->export_fd);
                st->export_fd = -1;
            }
            if (st->mapped_ptr && st->memory != VK_NULL_HANDLE) {
                vkUnmapMemory(st->device, st->memory);
                st->mapped_ptr = nullptr;
            }
            if (st->memory != VK_NULL_HANDLE) vkFreeMemory(st->device, st->memory, nullptr);
            return 0;
        }
        case Op::BindBufferMemory: {
            if (in_size < sizeof(BindBufferMemoryReq)) return -1;
            BindBufferMemoryReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto bst = buffers.get(req.buffer);
            auto mst = memories.get(req.memory);
            if (!bst || !mst || bst->owner_device != req.device || mst->owner_device != req.device) return -1;
            if (req.offset > mst->size) return -1;
            // If AllocateMemory fell back to non-exportable memory (e.g. a non-UMA DEVICE_LOCAL heap),
            // recreate the unbound VkBuffer without VkExternalMemoryBufferCreateInfo so vkBindBufferMemory
            // complies with VUID-vkBindBufferMemory-memory-02726.
            if (bst->has_external_memory && !mst->has_export_info && !bst->bound_memory) {
                VkBufferCreateInfo bci{};
                bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
                bci.size = bst->size;
                bci.usage = bst->usage;
                bci.sharingMode = static_cast<VkSharingMode>(bst->sharing_mode);
                VkBuffer plain_buf = VK_NULL_HANDLE;
                if (vkCreateBuffer(bst->device, &bci, nullptr, &plain_buf) == VK_SUCCESS && plain_buf != VK_NULL_HANDLE) {
                    vkDestroyBuffer(bst->device, bst->buffer, nullptr);
                    bst->buffer = plain_buf;
                    bst->has_external_memory = false;
                }
            }
            if (vkBindBufferMemory(bst->device, bst->buffer, mst->memory, req.offset) != VK_SUCCESS) return -1;
            bst->bound_memory_flags = mst->alloc_flags;
            bst->bound_memory = req.memory;
            bst->bound_offset = req.offset;
            return 0;
        }
        case Op::CreateImage: {
            if (in_size < sizeof(CreateImageReq)) return -1;
            CreateImageReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto dev = devices.get(req.device);
            if (!dev || !req.width || !req.height || !req.depth || !req.mip_levels || !req.array_layers) return -1;
            VkImageCreateInfo ici{};
            ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
            ici.flags = req.flags;
            ici.imageType = static_cast<VkImageType>(req.image_type);
            ici.format = static_cast<VkFormat>(req.format);
            ici.extent = {req.width, req.height, req.depth};
            ici.mipLevels = req.mip_levels;
            ici.arrayLayers = req.array_layers;
            ici.samples = static_cast<VkSampleCountFlagBits>(req.samples ? req.samples : 1);
            ici.tiling = static_cast<VkImageTiling>(req.tiling);
            ici.usage = req.usage;
            ici.sharingMode = static_cast<VkSharingMode>(req.sharing_mode);
            ici.initialLayout = static_cast<VkImageLayout>(req.initial_layout);
            VkImage img = VK_NULL_HANDLE;
            if (vkCreateImage(dev->device, &ici, nullptr, &img) != VK_SUCCESS || img == VK_NULL_HANDLE) return -1;
            auto st = std::make_shared<ImageState>();
            st->owner_device = req.device;
            st->device = dev->device;
            st->image = img;
            st->format = req.format;
            st->width = req.width;
            st->height = req.height;
            st->depth = req.depth;
            st->mip_levels = req.mip_levels;
            const u64 h = images.insert(std::move(st));
            if (!h) {
                vkDestroyImage(dev->device, img, nullptr);
                return -1;
            }
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(u64));
            return 0;
        }
        case Op::DestroyImage: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = images.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            images.erase(req.handle);
            if (st->image != VK_NULL_HANDLE) vkDestroyImage(st->device, st->image, nullptr);
            return 0;
        }
        case Op::GetImageMemoryRequirements: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = images.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            VkMemoryRequirements mr{};
            vkGetImageMemoryRequirements(st->device, st->image, &mr);
            MemoryRequirementsPayload p{};
            p.size = mr.size;
            p.alignment = mr.alignment;
            p.memory_type_bits = mr.memoryTypeBits;
            out.resize(sizeof(p));
            std::memcpy(out.data(), &p, sizeof(p));
            return 0;
        }
        case Op::BindImageMemory: {
            if (in_size < sizeof(BindImageMemoryReq)) return -1;
            BindImageMemoryReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto ist = images.get(req.image);
            auto mst = memories.get(req.memory);
            if (!ist || !mst || ist->owner_device != req.device || mst->owner_device != req.device) return -1;
            if (req.offset > mst->size) return -1;
            if (vkBindImageMemory(ist->device, ist->image, mst->memory, req.offset) != VK_SUCCESS) return -1;
            ist->bound_memory = req.memory;
            return 0;
        }
        case Op::CreateImageView: {
            if (in_size < sizeof(CreateImageViewReq)) return -1;
            CreateImageViewReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto ist = images.get(req.image);
            if (!ist || ist->owner_device != req.device) return -1;
            VkImageViewCreateInfo ivci{};
            ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            ivci.image = ist->image;
            ivci.viewType = static_cast<VkImageViewType>(req.view_type);
            ivci.format = static_cast<VkFormat>(req.format);
            ivci.components = {
                static_cast<VkComponentSwizzle>(req.swizzle[0]),
                static_cast<VkComponentSwizzle>(req.swizzle[1]),
                static_cast<VkComponentSwizzle>(req.swizzle[2]),
                static_cast<VkComponentSwizzle>(req.swizzle[3]),
            };
            ivci.subresourceRange = {req.aspect_mask, req.base_mip_level, req.level_count,
                                     req.base_array_layer, req.layer_count};
            if (req.swizzle[0] || req.swizzle[1] || req.swizzle[2] || req.swizzle[3]) {
                char k[64];
                std::snprintf(k, sizeof(k), "hiv_swz_%u_%u_%u_%u_%u_%u", ist->format, req.format,
                              req.swizzle[0], req.swizzle[1], req.swizzle[2], req.swizzle[3]);
                host_diag_once(k, "CreateImageView imgFmt=%u viewFmt=%u swizzle=(%u,%u,%u,%u) aspect=0x%x",
                               ist->format, req.format, req.swizzle[0], req.swizzle[1], req.swizzle[2], req.swizzle[3], req.aspect_mask);
            }
            VkImageView view = VK_NULL_HANDLE;
            if (vkCreateImageView(ist->device, &ivci, nullptr, &view) != VK_SUCCESS || view == VK_NULL_HANDLE) return -1;
            auto st = std::make_shared<ImageViewState>();
            st->owner_device = req.device;
            st->device = ist->device;
            st->view = view;
            st->image_handle = req.image;
            const u64 h = image_views.insert(std::move(st));
            if (!h) {
                vkDestroyImageView(ist->device, view, nullptr);
                return -1;
            }
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(u64));
            return 0;
        }
        case Op::DestroyImageView: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = image_views.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            image_views.erase(req.handle);
            if (st->view != VK_NULL_HANDLE) vkDestroyImageView(st->device, st->view, nullptr);
            return 0;
        }
        case Op::CreateFence: {
            if (in_size < sizeof(CreateFenceReq)) return -1;
            CreateFenceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto dev = devices.get(req.device);
            if (!dev) return -1;
            VkFenceCreateInfo fci{};
            fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
            fci.flags = req.flags;
            VkFence f = VK_NULL_HANDLE;
            if (vkCreateFence(dev->device, &fci, nullptr, &f) != VK_SUCCESS || f == VK_NULL_HANDLE) return -1;
            auto st = std::make_shared<FenceState>();
            st->owner_device = req.device;
            st->device = dev->device;
            st->fence = f;
            const u64 h = fences.insert(std::move(st));
            if (!h) {
                vkDestroyFence(dev->device, f, nullptr);
                return -1;
            }
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(u64));
            return 0;
        }
        case Op::DestroyFence: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = fences.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            fences.erase(req.handle);
            if (st->fence != VK_NULL_HANDLE) vkDestroyFence(st->device, st->fence, nullptr);
            return 0;
        }
        case Op::GetFenceStatus: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = fences.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            const i32 status = static_cast<i32>(vkGetFenceStatus(st->device, st->fence));
            out.resize(sizeof(i32));
            std::memcpy(out.data(), &status, sizeof(status));
            return 0;
        }
        case Op::WaitForFences: {
            if (in_size < sizeof(WaitFenceReq)) return -1;
            WaitFenceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = fences.get(req.fence);
            if (!st || st->owner_device != req.device) return -1;
            const i32 res = static_cast<i32>(vkWaitForFences(st->device, 1, &st->fence, VK_TRUE, req.timeout_ns));
            out.resize(sizeof(i32));
            std::memcpy(out.data(), &res, sizeof(res));
            return 0;
        }
        case Op::ResetFences: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = fences.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            return vkResetFences(st->device, 1, &st->fence) == VK_SUCCESS ? 0 : -1;
        }
        case Op::CreateSemaphore: {
            const u64 dh = read_handle(in, in_size);
            auto dev = devices.get(dh);
            if (!dev) return -1;
            VkSemaphoreCreateInfo sci{};
            sci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
            VkSemaphore sem = VK_NULL_HANDLE;
            if (vkCreateSemaphore(dev->device, &sci, nullptr, &sem) != VK_SUCCESS || sem == VK_NULL_HANDLE) return -1;
            auto st = std::make_shared<SemaphoreState>();
            st->owner_device = dh;
            st->device = dev->device;
            st->semaphore = sem;
            const u64 h = semaphores.insert(std::move(st));
            if (!h) {
                vkDestroySemaphore(dev->device, sem, nullptr);
                return -1;
            }
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(u64));
            return 0;
        }
        case Op::DestroySemaphore: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = semaphores.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            semaphores.erase(req.handle);
            if (st->semaphore != VK_NULL_HANDLE) vkDestroySemaphore(st->device, st->semaphore, nullptr);
            return 0;
        }
        case Op::CreateCommandPool: {
            if (in_size < sizeof(CreateCommandPoolReq)) return -1;
            CreateCommandPoolReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto dev = devices.get(req.device);
            if (!dev) return -1;
            VkCommandPoolCreateInfo cpci{};
            cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
            cpci.queueFamilyIndex = req.queue_family_index;
            cpci.flags = req.flags;
            VkCommandPool pool = VK_NULL_HANDLE;
            if (vkCreateCommandPool(dev->device, &cpci, nullptr, &pool) != VK_SUCCESS || pool == VK_NULL_HANDLE) return -1;
            auto st = std::make_shared<CommandPoolState>();
            st->owner_device = req.device;
            st->device = dev->device;
            st->pool = pool;
            const u64 h = command_pools.insert(std::move(st));
            if (!h) {
                vkDestroyCommandPool(dev->device, pool, nullptr);
                return -1;
            }
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(u64));
            return 0;
        }
        case Op::DestroyCommandPool: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = command_pools.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            command_pools.erase(req.handle);
            (void)command_buffers.take_if([&](const CommandBufferState& c) { return c.pool == st->pool; });  // they go with it
            if (st->pool != VK_NULL_HANDLE) vkDestroyCommandPool(st->device, st->pool, nullptr);
            return 0;
        }
        case Op::ResetCommandPool: {
            if (in_size < sizeof(ResetCommandPoolReq)) return -1;
            ResetCommandPoolReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = command_pools.get(req.pool);
            if (!st || st->owner_device != req.device) return -1;
            return vkResetCommandPool(st->device, st->pool, req.flags) == VK_SUCCESS ? 0 : -1;
        }
        case Op::CreateRenderPass: {
            if (in_size < sizeof(CreateRenderPassReq)) return -1;
            CreateRenderPassReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto dev = devices.get(req.device);
            if (!dev) return -1;
            VkAttachmentDescription att{};
            att.format = static_cast<VkFormat>(req.color_format);
            att.samples = VK_SAMPLE_COUNT_1_BIT;
            att.loadOp = static_cast<VkAttachmentLoadOp>(req.load_op);
            att.storeOp = static_cast<VkAttachmentStoreOp>(req.store_op);
            att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            att.initialLayout = sanitize_layout(req.initial_layout);
            att.finalLayout = sanitize_layout(req.final_layout);
            VkAttachmentReference cref{0, sanitize_layout(req.attachment_layout)};
            VkSubpassDescription sub{};
            sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
            sub.colorAttachmentCount = 1;
            sub.pColorAttachments = &cref;
            VkRenderPassCreateInfo rci{};
            rci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
            rci.attachmentCount = 1;
            rci.pAttachments = &att;
            rci.subpassCount = 1;
            rci.pSubpasses = &sub;
            VkRenderPass rp = VK_NULL_HANDLE;
            if (vkCreateRenderPass(dev->device, &rci, nullptr, &rp) != VK_SUCCESS || rp == VK_NULL_HANDLE) return -1;
            auto st = std::make_shared<RenderPassState>();
            st->owner_device = req.device;
            st->device = dev->device;
            st->rp = rp;
            const u64 h = render_passes.insert(std::move(st));
            if (!h) { vkDestroyRenderPass(dev->device, rp, nullptr); return -1; }
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(h));
            return 0;
        }
        case Op::DestroyRenderPass: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = render_passes.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            render_passes.erase(req.handle);
            vkDestroyRenderPass(st->device, st->rp, nullptr);
            return 0;
        }
        case Op::CreateFramebuffer: {
            if (in_size < sizeof(CreateFramebufferReq)) return -1;
            CreateFramebufferReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto rps = render_passes.get(req.render_pass);
            auto ivs = image_views.get(req.color_view);
            if (!rps || !ivs || rps->owner_device != req.device || ivs->owner_device != req.device) return -1;
            if (!req.width || !req.height || !req.layers) return -1;
            VkFramebufferCreateInfo fci{};
            fci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
            fci.renderPass = rps->rp;
            fci.attachmentCount = 1;
            fci.pAttachments = &ivs->view;
            fci.width = req.width;
            fci.height = req.height;
            fci.layers = req.layers;
            VkFramebuffer fb = VK_NULL_HANDLE;
            if (vkCreateFramebuffer(rps->device, &fci, nullptr, &fb) != VK_SUCCESS || fb == VK_NULL_HANDLE) return -1;
            auto st = std::make_shared<FramebufferState>();
            st->owner_device = req.device;
            st->device = rps->device;
            st->fb = fb;
            const u64 h = framebuffers.insert(std::move(st));
            if (!h) { vkDestroyFramebuffer(rps->device, fb, nullptr); return -1; }
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(h));
            return 0;
        }
        case Op::DestroyFramebuffer: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = framebuffers.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            framebuffers.erase(req.handle);
            vkDestroyFramebuffer(st->device, st->fb, nullptr);
            return 0;
        }
        case Op::CreatePipelineLayout: {
            u64 dh = 0;
            std::vector<VkDescriptorSetLayout> set_layouts;
            if (in_size >= sizeof(CreatePipelineLayoutReq)) {
                CreatePipelineLayoutReq req{};
                std::memcpy(&req, in, sizeof(req));
                if (req.set_layout_count > kMaxPipelineDescriptorSetLayouts) return -1;
                dh = req.device;
                set_layouts.reserve(req.set_layout_count);
                for (u32 i = 0; i < req.set_layout_count; ++i) {
                    auto ls = descriptor_set_layouts.get(req.set_layouts[i]);
                    if (!ls || ls->owner_device != dh) return -1;
                    set_layouts.push_back(ls->layout);
                }
            } else {
                dh = read_handle(in, in_size);
            }
            auto dev = devices.get(dh);
            if (!dev) return -1;
            VkPipelineLayoutCreateInfo lci{};
            lci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
            lci.setLayoutCount = static_cast<u32>(set_layouts.size());
            lci.pSetLayouts = set_layouts.empty() ? nullptr : set_layouts.data();
            VkPipelineLayout lo = VK_NULL_HANDLE;
            if (vkCreatePipelineLayout(dev->device, &lci, nullptr, &lo) != VK_SUCCESS || lo == VK_NULL_HANDLE) return -1;
            auto st = std::make_shared<PipelineLayoutState>();
            st->owner_device = dh;
            st->device = dev->device;
            st->layout = lo;
            const u64 h = pipeline_layouts.insert(std::move(st));
            if (!h) { vkDestroyPipelineLayout(dev->device, lo, nullptr); return -1; }
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(h));
            return 0;
        }
        case Op::DestroyPipelineLayout: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = pipeline_layouts.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            pipeline_layouts.erase(req.handle);
            vkDestroyPipelineLayout(st->device, st->layout, nullptr);
            return 0;
        }
        case Op::CreateGraphicsPipeline: {
            if (in_size < sizeof(CreateGraphicsPipelineReq)) return -1;
            CreateGraphicsPipelineReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto rps = render_passes.get(req.render_pass);
            auto los = pipeline_layouts.get(req.layout);
            auto vsh = shaders.get(req.vert_shader);
            auto fsh = shaders.get(req.frag_shader);
            if (!rps || !los || !vsh || !fsh) return -1;
            if (rps->owner_device != req.device || los->owner_device != req.device ||
                vsh->owner_device != req.device || fsh->owner_device != req.device) return -1;
            VkPipelineShaderStageCreateInfo stages[2]{};
            stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
            stages[0].module = vsh->module;
            stages[0].pName = "main";
            stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
            stages[1].module = fsh->module;
            stages[1].pName = "main";
            VkPipelineVertexInputStateCreateInfo vis{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
            VkPipelineInputAssemblyStateCreateInfo ias{};
            ias.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
            ias.topology = static_cast<VkPrimitiveTopology>(req.topology);
            VkViewport vp{req.viewport[0], req.viewport[1], req.viewport[2], req.viewport[3], req.viewport[4], req.viewport[5]};
            VkRect2D sc{{req.scissor_x, req.scissor_y}, {req.scissor_width, req.scissor_height}};
            VkPipelineViewportStateCreateInfo vps{};
            vps.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
            vps.viewportCount = 1;
            vps.pViewports = &vp;
            vps.scissorCount = 1;
            vps.pScissors = &sc;
            VkPipelineRasterizationStateCreateInfo rs{};
            rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
            rs.polygonMode = VK_POLYGON_MODE_FILL;
            rs.cullMode = req.cull_mode;
            rs.frontFace = static_cast<VkFrontFace>(req.front_face);
            rs.lineWidth = req.line_width;
            VkPipelineMultisampleStateCreateInfo ms{};
            ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
            ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
            VkPipelineColorBlendAttachmentState cba{};
            cba.colorWriteMask = req.color_write_mask;
            VkPipelineColorBlendStateCreateInfo cb{};
            cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
            cb.attachmentCount = 1;
            cb.pAttachments = &cba;
            VkGraphicsPipelineCreateInfo pci{};
            pci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
            pci.stageCount = 2;
            pci.pStages = stages;
            pci.pVertexInputState = &vis;
            pci.pInputAssemblyState = &ias;
            pci.pViewportState = &vps;
            pci.pRasterizationState = &rs;
            pci.pMultisampleState = &ms;
            pci.pColorBlendState = &cb;
            pci.layout = los->layout;
            pci.renderPass = rps->rp;
            VkPipeline pl = VK_NULL_HANDLE;
            if (vkCreateGraphicsPipelines(rps->device, VK_NULL_HANDLE, 1, &pci, nullptr, &pl) != VK_SUCCESS || pl == VK_NULL_HANDLE)
                return -1;
            auto st = std::make_shared<PipelineState>();
            st->owner_device = req.device;
            st->device = rps->device;
            st->pipeline = pl;
            const u64 h = pipelines.insert(std::move(st));
            if (!h) { vkDestroyPipeline(rps->device, pl, nullptr); return -1; }
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(h));
            return 0;
        }
        case Op::DestroyPipeline: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = pipelines.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            pipelines.erase(req.handle);
            vkDestroyPipeline(st->device, st->pipeline, nullptr);
            return 0;
        }
        case Op::AllocateCommandBuffers: {
            if (in_size < sizeof(AllocateCmdBufReq)) return -1;
            AllocateCmdBufReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto ps = command_pools.get(req.command_pool);
            if (!ps || ps->owner_device != req.device) return -1;
            VkCommandBufferAllocateInfo ai{};
            ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            ai.commandPool = ps->pool;
            ai.level = static_cast<VkCommandBufferLevel>(req.level);
            ai.commandBufferCount = 1;
            VkCommandBuffer cmd = VK_NULL_HANDLE;
            if (vkAllocateCommandBuffers(ps->device, &ai, &cmd) != VK_SUCCESS || cmd == VK_NULL_HANDLE) return -1;
            auto st = std::make_shared<CommandBufferState>();
            st->owner_device = req.device;
            st->device = ps->device;
            st->pool = ps->pool;
            st->cmd = cmd;
            const u64 h = command_buffers.insert(std::move(st));
            if (!h) { vkFreeCommandBuffers(ps->device, ps->pool, 1, &cmd); return -1; }
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(h));
            return 0;
        }
        case Op::FreeCommandBuffers: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = command_buffers.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            command_buffers.erase(req.handle);
            vkFreeCommandBuffers(st->device, st->pool, 1, &st->cmd);
            return 0;
        }
        case Op::BeginCommandBuffer: {
            if (in_size < sizeof(BeginCmdBufReq)) return -1;
            BeginCmdBufReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = command_buffers.get(req.cmd);
            if (!st || st->owner_device != req.device) return -1;
            VkCommandBufferBeginInfo bi{};
            bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            bi.flags = req.flags;
            VkCommandBufferInheritanceInfo none{VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO};
            bi.pInheritanceInfo = &none;  // a secondary one has to have it; what a program gives does not come here
            return vkBeginCommandBuffer(st->cmd, &bi) == VK_SUCCESS ? 0 : -1;
        }
        case Op::EndCommandBuffer: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = command_buffers.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            return vkEndCommandBuffer(st->cmd) == VK_SUCCESS ? 0 : -1;
        }
        case Op::CmdBeginRenderPass: {
            if (in_size < sizeof(CmdBeginRenderPassReq)) return -1;
            CmdBeginRenderPassReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            auto rps = render_passes.get(req.render_pass);
            auto fbs = framebuffers.get(req.framebuffer);
            if (!cs || !rps || !fbs) return -1;
            if (cs->owner_device != req.device || rps->owner_device != req.device || fbs->owner_device != req.device) return -1;
            VkClearValue clear{};
            std::memcpy(clear.color.float32, req.clear_rgba, sizeof(req.clear_rgba));
            VkRenderPassBeginInfo bi{};
            bi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
            bi.renderPass = rps->rp;
            bi.framebuffer = fbs->fb;
            bi.renderArea = {{req.x, req.y}, {req.width, req.height}};
            bi.clearValueCount = 1;
            bi.pClearValues = &clear;
            vkCmdBeginRenderPass(cs->cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
            return 0;
        }
        case Op::CmdEndRenderPass: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.handle);
            if (!cs || cs->owner_device != req.device) return -1;
            vkCmdEndRenderPass(cs->cmd);
            return 0;
        }
        case Op::CmdBindPipeline: {
            if (in_size < sizeof(CmdBindPipelineReq)) return -1;
            CmdBindPipelineReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            auto pl = pipelines.get(req.pipeline);
            if (!cs || !pl || cs->owner_device != req.device || pl->owner_device != req.device) return -1;
            vkCmdBindPipeline(cs->cmd, static_cast<VkPipelineBindPoint>(req.bind_point), pl->pipeline);
            return 0;
        }
        case Op::CmdDraw: {
            if (in_size < sizeof(CmdDrawReq)) return -1;
            CmdDrawReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            if (!cs || cs->owner_device != req.device) return -1;
            vkCmdDraw(cs->cmd, req.vertex_count, req.instance_count, req.first_vertex, req.first_instance);
            return 0;
        }
        case Op::CmdDrawIndexed: {
            if (in_size < sizeof(CmdDrawIndexedReq)) return -1;
            CmdDrawIndexedReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            if (!cs || cs->owner_device != req.device) return -1;
            vkCmdDrawIndexed(cs->cmd, req.index_count, req.instance_count, req.first_index, req.vertex_offset,
                             req.first_instance);
            return 0;
        }
        case Op::QueueSubmit: {
            if (in_size < sizeof(SubmitCmdReq)) return -1;
            SubmitCmdReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto dev = devices.get(req.device);
            auto cs = command_buffers.get(req.cmd);
            if (!dev || !cs || cs->owner_device != req.device) return -1;
            VkFence fence = VK_NULL_HANDLE;
            if (req.fence) {
                auto fs = fences.get(req.fence);
                if (!fs || fs->owner_device != req.device) return -1;
                fence = fs->fence;
            }
            VkSemaphore wait_sem = VK_NULL_HANDLE, sig_sem = VK_NULL_HANDLE;
            VkPipelineStageFlags wait_stage = req.wait_stage;
            if (req.wait_semaphore) {
                auto ws = semaphores.get(req.wait_semaphore);
                if (!ws || ws->owner_device != req.device) return -1;
                wait_sem = ws->semaphore;
            }
            if (req.signal_semaphore) {
                auto ss = semaphores.get(req.signal_semaphore);
                if (!ss || ss->owner_device != req.device) return -1;
                sig_sem = ss->semaphore;
            }
            VkSubmitInfo si{};
            si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
            si.waitSemaphoreCount = wait_sem ? 1 : 0;
            si.pWaitSemaphores = wait_sem ? &wait_sem : nullptr;
            si.pWaitDstStageMask = wait_sem ? &wait_stage : nullptr;
            si.commandBufferCount = 1;
            si.pCommandBuffers = &cs->cmd;
            si.signalSemaphoreCount = sig_sem ? 1 : 0;
            si.pSignalSemaphores = sig_sem ? &sig_sem : nullptr;
            return vkQueueSubmit(dev->queue, 1, &si, fence) == VK_SUCCESS ? 0 : -1;
        }
        case Op::CmdCopyImageToBuffer: {
            if (in_size < sizeof(CmdCopyImageToBufferReq)) return -1;
            CmdCopyImageToBufferReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            auto im = images.get(req.src_image);
            auto buf = buffers.get(req.dst_buffer);
            if (!cs || !im || !buf) return -1;
            if (cs->owner_device != req.device || im->owner_device != req.device || buf->owner_device != req.device) return -1;
            if (!req.width || !req.height || !req.depth) return -1;
            VkBufferImageCopy region{};
            region.bufferOffset = req.buffer_offset;
            region.bufferRowLength = req.row_length;
            region.bufferImageHeight = req.image_height;
            region.imageSubresource = {req.aspect_mask, req.mip_level, req.base_layer, req.layer_count};
            region.imageOffset = {req.x, req.y, req.z};
            region.imageExtent = {req.width, req.height, req.depth};
            vkCmdCopyImageToBuffer(cs->cmd, im->image, static_cast<VkImageLayout>(req.src_layout), buf->buffer, 1, &region);
            return 0;
        }
        case Op::ReadMemory: {
            if (in_size < sizeof(MemoryIoReq)) return -1;
            MemoryIoReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto mst = memories.get(req.memory);
            if (!mst || mst->owner_device != req.device) return -1;
            if (!req.size || req.size > kMaxQueryBytes || req.offset > mst->size || req.size > mst->size - req.offset)
                return -1;
            if (!mst->mapped_ptr) {
                if (vkMapMemory(mst->device, mst->memory, 0, VK_WHOLE_SIZE, 0, &mst->mapped_ptr) != VK_SUCCESS ||
                    !mst->mapped_ptr)
                    return -1;
            }
            if (!mst->coherent) {
                const u64 atom = mst->non_coherent_atom ? mst->non_coherent_atom : 1ull;
                const u64 aligned_off = (req.offset / atom) * atom;
                const u64 end = req.offset + req.size;
                const u64 aligned_end = ((end + atom - 1ull) / atom) * atom;
                VkMappedMemoryRange mr{};
                mr.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
                mr.memory = mst->memory;
                mr.offset = aligned_off;
                mr.size = aligned_end >= mst->size ? VK_WHOLE_SIZE : (aligned_end - aligned_off);
                vkInvalidateMappedMemoryRanges(mst->device, 1, &mr);
            }
            out.resize(req.size);
            std::memcpy(out.data(), static_cast<const u8*>(mst->mapped_ptr) + req.offset, req.size);
            return 0;
        }
        case Op::WriteMemory: {
            if (in_size < sizeof(MemoryIoReq)) return -1;
            MemoryIoReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto mst = memories.get(req.memory);
            if (!mst || mst->owner_device != req.device) return -1;
            if (!req.size || req.size > kMaxQueryBytes || req.offset > mst->size || req.size > mst->size - req.offset)
                return -1;
            if (sizeof(req) + req.size > in_size) return -1;
            if (!mst->mapped_ptr) {
                if (vkMapMemory(mst->device, mst->memory, 0, VK_WHOLE_SIZE, 0, &mst->mapped_ptr) != VK_SUCCESS ||
                    !mst->mapped_ptr)
                    return -1;
            }
            std::memcpy(static_cast<u8*>(mst->mapped_ptr) + req.offset, in + sizeof(req), req.size);
            if (!mst->coherent) {
                const u64 atom = mst->non_coherent_atom ? mst->non_coherent_atom : 1ull;
                const u64 aligned_off = (req.offset / atom) * atom;
                const u64 end = req.offset + req.size;
                const u64 aligned_end = ((end + atom - 1ull) / atom) * atom;
                VkMappedMemoryRange mr{};
                mr.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
                mr.memory = mst->memory;
                mr.offset = aligned_off;
                mr.size = aligned_end >= mst->size ? VK_WHOLE_SIZE : (aligned_end - aligned_off);
                vkFlushMappedMemoryRanges(mst->device, 1, &mr);
            }
            return 0;
        }
        case Op::CmdBindVertexBuffers: {
            if (in_size < sizeof(CmdBindVertexBufferReq)) return -1;
            CmdBindVertexBufferReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            auto buf = buffers.get(req.buffer);
            if (!cs || !buf || cs->owner_device != req.device || buf->owner_device != req.device) return -1;
            const VkDeviceSize off = req.offset;
            vkCmdBindVertexBuffers(cs->cmd, req.binding, 1, &buf->buffer, &off);
            return 0;
        }
        case Op::CmdBindIndexBuffer: {
            if (in_size < sizeof(CmdBindIndexBufferReq)) return -1;
            CmdBindIndexBufferReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            auto buf = buffers.get(req.buffer);
            if (!cs || !buf || cs->owner_device != req.device || buf->owner_device != req.device) return -1;
            vkCmdBindIndexBuffer(cs->cmd, buf->buffer, req.offset, static_cast<VkIndexType>(req.index_type));
            return 0;
        }
        case Op::CmdCopyBuffer: {
            if (in_size < sizeof(CmdCopyBufferReq)) return -1;
            CmdCopyBufferReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            auto src = buffers.get(req.src_buffer);
            auto dst = buffers.get(req.dst_buffer);
            if (!cs || !src || !dst || cs->owner_device != req.device || src->owner_device != req.device ||
                dst->owner_device != req.device || !req.size) return -1;
            if (req.src_offset > src->size || req.size > src->size - req.src_offset) return -1;
            if (req.dst_offset > dst->size || req.size > dst->size - req.dst_offset) return -1;
            VkBufferCopy copy{req.src_offset, req.dst_offset, req.size};
            vkCmdCopyBuffer(cs->cmd, src->buffer, dst->buffer, 1, &copy);
            return 0;
        }
        case Op::CmdSetViewport: {
            if (in_size < sizeof(CmdSetViewportReq)) return -1;
            CmdSetViewportReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            if (!cs || cs->owner_device != req.device) return -1;
            VkViewport vp{req.x, req.y, req.width, req.height, req.min_depth, req.max_depth};
            vkCmdSetViewport(cs->cmd, 0, 1, &vp);
            return 0;
        }
        case Op::CmdSetScissor: {
            if (in_size < sizeof(CmdSetScissorReq)) return -1;
            CmdSetScissorReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            if (!cs || cs->owner_device != req.device) return -1;
            VkRect2D sc{{req.x, req.y}, {req.width, req.height}};
            vkCmdSetScissor(cs->cmd, 0, 1, &sc);
            return 0;
        }
        case Op::CreateWin32Surface: {
            if (in_size < sizeof(CreateWin32SurfaceReq)) return -1;
            CreateWin32SurfaceReq req{};
            std::memcpy(&req, in, sizeof(req));
            if (!req.instance || !req.hwnd) return -1;
            auto st = std::make_shared<SurfaceState>();
            st->owner_instance = req.instance;
            st->hwnd = req.hwnd;
            const u64 h = surfaces.insert(std::move(st));
            if (!h) return -1;
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(h));
            return 0;
        }
        case Op::DestroySurface: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = surfaces.get(req.handle);
            if (!st || st->owner_instance != req.device) return -1;
            surfaces.erase(req.handle);
            return 0;
        }
        case Op::CreateSwapchain: {
            if (in_size < sizeof(CreateSwapchainReq)) return -1;
            CreateSwapchainReq req{};
            std::memcpy(&req, in, sizeof(req));
            if (!req.width || !req.height || !req.image_count || req.image_count > kMaxSwapchainImages) return -1;
            auto dev = devices.get(req.device);
            auto surf = surfaces.get(req.surface);
            if (!dev || !surf) return -1;

            auto sw = std::make_shared<SwapchainState>();
            sw->owner_device = req.device;
            sw->surface = req.surface;
            sw->device = dev->device;
            sw->width = req.width;
            sw->height = req.height;
            sw->format = req.format;

            auto cleanup_partial = [&] {
                for (u64 ih : sw->image_handles) {
                    if (auto is = images.get(ih)) {
                        images.erase(ih);
                        vkDestroyImage(is->device, is->image, nullptr);
                    }
                }
                for (u64 mh : sw->memory_handles) {
                    if (auto ms = memories.get(mh)) {
                        memories.erase(mh);
                        vkFreeMemory(ms->device, ms->memory, nullptr);
                    }
                }
            };

            for (u32 i = 0; i < req.image_count; ++i) {
                VkImageCreateInfo ici{};
                ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
                ici.imageType = VK_IMAGE_TYPE_2D;
                ici.format = static_cast<VkFormat>(req.format);
                ici.extent = {req.width, req.height, 1};
                ici.mipLevels = 1;
                ici.arrayLayers = 1;
                ici.samples = VK_SAMPLE_COUNT_1_BIT;
                ici.tiling = VK_IMAGE_TILING_OPTIMAL;
                ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                            VK_IMAGE_USAGE_TRANSFER_DST_BIT;
                ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
                ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                VkImage img = VK_NULL_HANDLE;
                if (vkCreateImage(dev->device, &ici, nullptr, &img) != VK_SUCCESS || img == VK_NULL_HANDLE) {
                    cleanup_partial();
                    return -1;
                }
                VkMemoryRequirements mr{};
                vkGetImageMemoryRequirements(dev->device, img, &mr);
                u32 mem_type = ~0u;
                for (u32 t = 0; t < dev->memory.memoryTypeCount; ++t) {
                    if ((mr.memoryTypeBits & (1u << t)) &&
                        (dev->memory.memoryTypes[t].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
                        mem_type = t;
                        break;
                    }
                }
                if (mem_type == ~0u) {
                    for (u32 t = 0; t < dev->memory.memoryTypeCount; ++t) {
                        if (mr.memoryTypeBits & (1u << t)) { mem_type = t; break; }
                    }
                }
                if (mem_type == ~0u) {
                    vkDestroyImage(dev->device, img, nullptr);
                    cleanup_partial();
                    return -1;
                }
                VkMemoryAllocateInfo mai{};
                mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
                mai.allocationSize = mr.size;
                mai.memoryTypeIndex = mem_type;
                VkDeviceMemory mem = VK_NULL_HANDLE;
                if (vkAllocateMemory(dev->device, &mai, nullptr, &mem) != VK_SUCCESS || mem == VK_NULL_HANDLE) {
                    vkDestroyImage(dev->device, img, nullptr);
                    cleanup_partial();
                    return -1;
                }
                if (vkBindImageMemory(dev->device, img, mem, 0) != VK_SUCCESS) {
                    vkDestroyImage(dev->device, img, nullptr);
                    vkFreeMemory(dev->device, mem, nullptr);
                    cleanup_partial();
                    return -1;
                }
                auto ms = std::make_shared<MemoryState>();
                ms->owner_device = req.device;
                ms->device = dev->device;
                ms->memory = mem;
                ms->size = mr.size;
                const u64 mh = memories.insert(std::move(ms));
                if (!mh) {
                    vkDestroyImage(dev->device, img, nullptr);
                    vkFreeMemory(dev->device, mem, nullptr);
                    cleanup_partial();
                    return -1;
                }
                sw->memory_handles.push_back(mh);
                auto is = std::make_shared<ImageState>();
                is->owner_device = req.device;
                is->device = dev->device;
                is->image = img;
                const u64 ih = images.insert(std::move(is));
                if (!ih) {
                    vkDestroyImage(dev->device, img, nullptr);
                    cleanup_partial();
                    return -1;
                }
                sw->image_handles.push_back(ih);
            }
            const u64 h = swapchains.insert(sw);
            if (!h) {
                cleanup_partial();
                return -1;
            }
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(h));
            return 0;
        }
        case Op::DestroySwapchain: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto sw = swapchains.get(req.handle);
            if (!sw || sw->owner_device != req.device) return -1;
            swapchains.erase(req.handle);
            if (sw->device != VK_NULL_HANDLE) vkDeviceWaitIdle(sw->device);
            release_swapchain_resources(*sw);
            for (u64 ih : sw->image_handles) {
                if (auto is = images.get(ih)) {
                    images.erase(ih);
                    vkDestroyImage(is->device, is->image, nullptr);
                }
            }
            for (u64 mh : sw->memory_handles) {
                if (auto ms = memories.get(mh)) {
                    memories.erase(mh);
                    vkFreeMemory(ms->device, ms->memory, nullptr);
                }
            }
            return 0;
        }
        case Op::GetSwapchainImages: {
            if (in_size < sizeof(GetSwapchainImagesReq)) return -1;
            GetSwapchainImagesReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto sw = swapchains.get(req.swapchain);
            if (!sw || sw->owner_device != req.device) return -1;
            const size_t bytes = sw->image_handles.size() * sizeof(u64);
            out.resize(bytes);
            if (bytes) std::memcpy(out.data(), sw->image_handles.data(), bytes);
            return 0;
        }
        case Op::AcquireNextImage: {
            if (in_size < sizeof(AcquireNextImageReq)) return -1;
            AcquireNextImageReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto dev = devices.get(req.device);
            auto sw = swapchains.get(req.swapchain);
            if (!dev || !sw || sw->owner_device != req.device || sw->image_handles.empty()) return -1;
            if (req.semaphore || req.fence) {
                VkSemaphore sem = VK_NULL_HANDLE;
                VkFence fen = VK_NULL_HANDLE;
                if (req.semaphore) {
                    auto ss = semaphores.get(req.semaphore);
                    if (!ss || ss->owner_device != req.device) return -1;
                    sem = ss->semaphore;
                }
                if (req.fence) {
                    auto fs = fences.get(req.fence);
                    if (!fs || fs->owner_device != req.device) return -1;
                    fen = fs->fence;
                }
                VkSubmitInfo si{};
                si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                si.signalSemaphoreCount = sem ? 1u : 0u;
                si.pSignalSemaphores = sem ? &sem : nullptr;
                if (vkQueueSubmit(dev->queue, 1, &si, fen) != VK_SUCCESS) return -1;
            }
            const u32 idx = sw->next_index % static_cast<u32>(sw->image_handles.size());
            sw->next_index = idx + 1;
            out.resize(sizeof(u32));
            std::memcpy(out.data(), &idx, sizeof(idx));
            return 0;
        }
        case Op::QueuePresent: {
            if (in_size < sizeof(QueuePresentReq)) return -1;
            QueuePresentReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto dev = devices.get(req.device);
            auto sw = swapchains.get(req.swapchain);
            if (!dev || !sw || sw->owner_device != req.device || req.image_index >= sw->image_handles.size()) {
                std::fprintf(stderr, "[vk] QueuePresent bad handle dev=%d sw=%d idx=%u\n", !!dev, !!sw, req.image_index);
                return -1;
            }
            if (sw->staging_buf != VK_NULL_HANDLE && sw->present_ptr != nullptr && sw->present_cmd != VK_NULL_HANDLE &&
                sw->present_fence != VK_NULL_HANDLE) {
                const bool poll_only = (req.reserved == 1u);
                if (!poll_only) {
                    if (sw->present_pending) {
                        const VkResult prev = vkWaitForFences(sw->device, 1, &sw->present_fence, VK_TRUE, 5'000'000ull);
                        if (prev == VK_TIMEOUT) {
                            i32 status = static_cast<i32>(VK_TIMEOUT);
                            out.resize(sizeof(status));
                            std::memcpy(out.data(), &status, sizeof(status));
                            return 0;
                        }
                        if (prev != VK_SUCCESS) return -1;
                        sw->present_pending = false;
                    }
                    VkSemaphore wait_sem = VK_NULL_HANDLE;
                    if (req.wait_semaphore) {
                        auto ss = semaphores.get(req.wait_semaphore);
                        if (!ss || ss->owner_device != req.device) {
                            std::fprintf(stderr, "[vk] QueuePresent bad wait_sem=%llu\n", (unsigned long long)req.wait_semaphore);
                            return -1;
                        }
                        wait_sem = ss->semaphore;
                    }
                    auto im = images.get(sw->image_handles[req.image_index]);
                    if (!im) return -1;
                    vkResetFences(sw->device, 1, &sw->present_fence);
                    vkResetCommandBuffer(sw->present_cmd, 0);
                    VkCommandBufferBeginInfo bi{};
                    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
                    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
                    if (vkBeginCommandBuffer(sw->present_cmd, &bi) != VK_SUCCESS) return -1;

                    VkMemoryBarrier mb{};
                    mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
                    mb.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
                    mb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
                    vkCmdPipelineBarrier(sw->present_cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                                         1, &mb, 0, nullptr, 0, nullptr);

                    VkBufferImageCopy region{};
                    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                    region.imageExtent = {sw->width, sw->height, 1};
                    vkCmdCopyImageToBuffer(sw->present_cmd, im->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sw->staging_buf, 1, &region);

                    VkMemoryBarrier rb{};
                    rb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
                    rb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                    rb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
                    vkCmdPipelineBarrier(sw->present_cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0,
                                         1, &rb, 0, nullptr, 0, nullptr);

                    if (vkEndCommandBuffer(sw->present_cmd) != VK_SUCCESS) return -1;
                    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
                    VkSubmitInfo si{};
                    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                    si.waitSemaphoreCount = wait_sem ? 1u : 0u;
                    si.pWaitSemaphores = wait_sem ? &wait_sem : nullptr;
                    si.pWaitDstStageMask = wait_sem ? &wait_stage : nullptr;
                    si.commandBufferCount = 1;
                    si.pCommandBuffers = &sw->present_cmd;
                    VkResult sr = vkQueueSubmit(dev->queue, 1, &si, sw->present_fence);
                    if (sr != VK_SUCCESS) {
                        std::fprintf(stderr, "[vk] QueuePresent vkQueueSubmit failed r=%d\n", static_cast<int>(sr));
                        return -1;
                    }
                    sw->present_pending = true;
                }
                if (sw->present_pending) {
                    VkResult wr = vkWaitForFences(sw->device, 1, &sw->present_fence, VK_TRUE, 5'000'000ull);
                    if (wr == VK_TIMEOUT) {
                        i32 status = static_cast<i32>(VK_TIMEOUT);
                        out.resize(sizeof(status));
                        std::memcpy(out.data(), &status, sizeof(status));
                        return 0;
                    }
                    if (wr != VK_SUCCESS) {
                        std::fprintf(stderr, "[vk] QueuePresent vkWaitForFences failed r=%d\n", static_cast<int>(wr));
                        sw->present_pending = false;
                        return -1;
                    }
                    sw->present_pending = false;
                    if (!sw->staging_coherent) {
                        VkMappedMemoryRange mr{};
                        mr.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
                        mr.memory = sw->staging_mem;
                        mr.offset = 0;
                        mr.size = VK_WHOLE_SIZE;
                        vkInvalidateMappedMemoryRanges(sw->device, 1, &mr);
                    }
                    std::memcpy(sw->present_ptr, sw->staging_ptr, static_cast<size_t>(sw->width) * sw->height * 4);
                }
                i32 status = static_cast<i32>(VK_SUCCESS);
                out.resize(sizeof(status));
                std::memcpy(out.data(), &status, sizeof(status));
                return 0;
            }
            VkSemaphore wait_sem = VK_NULL_HANDLE;
            if (req.wait_semaphore) {
                auto ss = semaphores.get(req.wait_semaphore);
                if (!ss || ss->owner_device != req.device) return -1;
                wait_sem = ss->semaphore;
            }
            if (wait_sem != VK_NULL_HANDLE) {
                VkPipelineStageFlags stage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
                VkSubmitInfo si{};
                si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                si.waitSemaphoreCount = 1;
                si.pWaitSemaphores = &wait_sem;
                si.pWaitDstStageMask = &stage;
                if (vkQueueSubmit(dev->queue, 1, &si, VK_NULL_HANDLE) != VK_SUCCESS) return -1;
            }
            i32 status = static_cast<i32>(VK_SUCCESS);
            out.resize(sizeof(status));
            std::memcpy(out.data(), &status, sizeof(status));
            return 0;
        }
        case Op::CreateSwapchainEx: {
            if (in_size < sizeof(CreateSwapchainReq)) return -1;
            CreateSwapchainReq req{};
            std::memcpy(&req, in, sizeof(req));
            if (!req.width || !req.height || !req.image_count || req.image_count > kMaxSwapchainImages) return -1;
            auto dev = devices.get(req.device);
            if (!dev) return -1;

            const u64 frame_bytes = static_cast<u64>(req.width) * req.height * 4ull;
            const u64 map_bytes = (frame_bytes + 4095ull) & ~4095ull;
            if (!map_bytes || map_bytes > (256ull << 20)) return -1;

            auto sw = std::make_shared<SwapchainState>();
            sw->owner_device = req.device;
            sw->surface = req.surface;
            sw->device = dev->device;
            sw->width = req.width;
            sw->height = req.height;
            sw->format = req.format;

            auto cleanup_partial = [&] {
                release_swapchain_resources(*sw);
                for (u64 ih : sw->image_handles) {
                    if (auto is = images.get(ih)) {
                        images.erase(ih);
                        vkDestroyImage(is->device, is->image, nullptr);
                    }
                }
                for (u64 mh : sw->memory_handles) {
                    if (auto ms = memories.get(mh)) {
                        memories.erase(mh);
                        vkFreeMemory(ms->device, ms->memory, nullptr);
                    }
                }
            };

            for (u32 i = 0; i < req.image_count; ++i) {
                VkImageCreateInfo ici{};
                ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
                ici.imageType = VK_IMAGE_TYPE_2D;
                ici.format = static_cast<VkFormat>(req.format);
                ici.extent = {req.width, req.height, 1};
                ici.mipLevels = 1;
                ici.arrayLayers = 1;
                ici.samples = VK_SAMPLE_COUNT_1_BIT;
                ici.tiling = VK_IMAGE_TILING_OPTIMAL;
                ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                            VK_IMAGE_USAGE_TRANSFER_DST_BIT;
                ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
                ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                VkImage img = VK_NULL_HANDLE;
                if (vkCreateImage(dev->device, &ici, nullptr, &img) != VK_SUCCESS || img == VK_NULL_HANDLE) {
                    cleanup_partial();
                    return -1;
                }
                VkMemoryRequirements mr{};
                vkGetImageMemoryRequirements(dev->device, img, &mr);
                u32 mem_type = ~0u;
                for (u32 t = 0; t < dev->memory.memoryTypeCount; ++t) {
                    if ((mr.memoryTypeBits & (1u << t)) &&
                        (dev->memory.memoryTypes[t].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
                        mem_type = t;
                        break;
                    }
                }
                if (mem_type == ~0u) {
                    for (u32 t = 0; t < dev->memory.memoryTypeCount; ++t) {
                        if (mr.memoryTypeBits & (1u << t)) { mem_type = t; break; }
                    }
                }
                if (mem_type == ~0u) {
                    vkDestroyImage(dev->device, img, nullptr);
                    cleanup_partial();
                    return -1;
                }
                VkMemoryAllocateInfo mai{};
                mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
                mai.allocationSize = mr.size;
                mai.memoryTypeIndex = mem_type;
                VkDeviceMemory mem = VK_NULL_HANDLE;
                if (vkAllocateMemory(dev->device, &mai, nullptr, &mem) != VK_SUCCESS || mem == VK_NULL_HANDLE) {
                    vkDestroyImage(dev->device, img, nullptr);
                    cleanup_partial();
                    return -1;
                }
                if (vkBindImageMemory(dev->device, img, mem, 0) != VK_SUCCESS) {
                    vkDestroyImage(dev->device, img, nullptr);
                    vkFreeMemory(dev->device, mem, nullptr);
                    cleanup_partial();
                    return -1;
                }
                auto ms = std::make_shared<MemoryState>();
                ms->owner_device = req.device;
                ms->device = dev->device;
                ms->memory = mem;
                ms->size = mr.size;
                const u64 mh = memories.insert(std::move(ms));
                if (!mh) {
                    vkDestroyImage(dev->device, img, nullptr);
                    vkFreeMemory(dev->device, mem, nullptr);
                    cleanup_partial();
                    return -1;
                }
                sw->memory_handles.push_back(mh);
                auto is = std::make_shared<ImageState>();
                is->owner_device = req.device;
                is->device = dev->device;
                is->image = img;
                const u64 ih = images.insert(std::move(is));
                if (!ih) {
                    vkDestroyImage(dev->device, img, nullptr);
                    cleanup_partial();
                    return -1;
                }
                sw->image_handles.push_back(ih);
            }

            // Create staging buffer + readback command buffer + shared memfd for window presentation.
            VkBufferCreateInfo bci{};
            bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
            bci.size = frame_bytes;
            bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
            bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            if (vkCreateBuffer(dev->device, &bci, nullptr, &sw->staging_buf) != VK_SUCCESS) {
                cleanup_partial();
                return -1;
            }
            VkMemoryRequirements smr{};
            vkGetBufferMemoryRequirements(dev->device, sw->staging_buf, &smr);
            u32 smt = ~0u;
            for (u32 t = 0; t < dev->memory.memoryTypeCount; ++t) {
                const VkMemoryPropertyFlags f = dev->memory.memoryTypes[t].propertyFlags;
                if ((smr.memoryTypeBits & (1u << t)) &&
                    (f & (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) ==
                        (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
                    smt = t;
                    sw->staging_coherent = true;
                    break;
                }
            }
            if (smt == ~0u) {
                for (u32 t = 0; t < dev->memory.memoryTypeCount; ++t) {
                    if ((smr.memoryTypeBits & (1u << t)) &&
                        (dev->memory.memoryTypes[t].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)) {
                        smt = t;
                        sw->staging_coherent = false;
                        break;
                    }
                }
            }
            if (smt == ~0u) { cleanup_partial(); return -1; }
            VkMemoryAllocateInfo smai{};
            smai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
            smai.allocationSize = smr.size;
            smai.memoryTypeIndex = smt;
            if (vkAllocateMemory(dev->device, &smai, nullptr, &sw->staging_mem) != VK_SUCCESS ||
                vkBindBufferMemory(dev->device, sw->staging_buf, sw->staging_mem, 0) != VK_SUCCESS ||
                vkMapMemory(dev->device, sw->staging_mem, 0, frame_bytes, 0, &sw->staging_ptr) != VK_SUCCESS) {
                cleanup_partial();
                return -1;
            }
            VkCommandPoolCreateInfo cpci{};
            cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
            cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
            cpci.queueFamilyIndex = dev->queue_family;
            if (vkCreateCommandPool(dev->device, &cpci, nullptr, &sw->present_pool) != VK_SUCCESS) {
                cleanup_partial();
                return -1;
            }
            VkCommandBufferAllocateInfo cbai{};
            cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            cbai.commandPool = sw->present_pool;
            cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            cbai.commandBufferCount = 1;
            if (vkAllocateCommandBuffers(dev->device, &cbai, &sw->present_cmd) != VK_SUCCESS) {
                cleanup_partial();
                return -1;
            }
            VkFenceCreateInfo fci{};
            fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
            if (vkCreateFence(dev->device, &fci, nullptr, &sw->present_fence) != VK_SUCCESS) {
                cleanup_partial();
                return -1;
            }
            sw->present_fd = static_cast<int>(syscall(SYS_memfd_create, "pntvk-present", MFD_CLOEXEC));
            if (sw->present_fd < 0 || ftruncate(sw->present_fd, static_cast<off_t>(map_bytes)) != 0) {
                cleanup_partial();
                return -1;
            }
            void* pmap = mmap(nullptr, static_cast<size_t>(map_bytes), PROT_READ | PROT_WRITE, MAP_SHARED, sw->present_fd, 0);
            if (pmap == MAP_FAILED) {
                cleanup_partial();
                return -1;
            }
            sw->present_ptr = pmap;
            sw->present_mem_size = static_cast<u32>(map_bytes);
            sw->present_mem_id = next_mem_id++;
            if (!sw->present_mem_id) sw->present_mem_id = next_mem_id++;

            const u64 h = swapchains.insert(sw);
            if (!h) {
                cleanup_partial();
                return -1;
            }
            present_maps[sw->present_mem_id] = sw;
            CreateSwapchainExReply rep{h, sw->present_mem_id, sw->present_mem_size};
            out.resize(sizeof(rep));
            std::memcpy(out.data(), &rep, sizeof(rep));
            return 0;
        }
        case Op::CreateSampler: {
            if (in_size < sizeof(CreateSamplerReq)) return -1;
            CreateSamplerReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto dev = devices.get(req.device);
            if (!dev) return -1;
            VkSamplerCreateInfo sci{};
            sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
            sci.magFilter = static_cast<VkFilter>(req.mag_filter);
            sci.minFilter = static_cast<VkFilter>(req.min_filter);
            sci.mipmapMode = static_cast<VkSamplerMipmapMode>(req.mipmap_mode);
            sci.addressModeU = static_cast<VkSamplerAddressMode>(req.address_mode_u);
            sci.addressModeV = static_cast<VkSamplerAddressMode>(req.address_mode_v);
            sci.addressModeW = static_cast<VkSamplerAddressMode>(req.address_mode_w);
            sci.mipLodBias = req.mip_lod_bias;
            sci.anisotropyEnable = req.anisotropy_enable ? VK_TRUE : VK_FALSE;
            sci.maxAnisotropy = req.max_anisotropy;
            sci.compareEnable = req.compare_enable ? VK_TRUE : VK_FALSE;
            sci.compareOp = static_cast<VkCompareOp>(req.compare_op);
            sci.minLod = req.min_lod;
            sci.maxLod = req.max_lod;
            sci.borderColor = static_cast<VkBorderColor>(req.border_color);
            sci.unnormalizedCoordinates = req.unnormalized_coordinates ? VK_TRUE : VK_FALSE;
            VkSampler smp = VK_NULL_HANDLE;
            if (vkCreateSampler(dev->device, &sci, nullptr, &smp) != VK_SUCCESS || smp == VK_NULL_HANDLE) return -1;
            auto st = std::make_shared<SamplerState>();
            st->owner_device = req.device;
            st->device = dev->device;
            st->sampler = smp;
            const u64 h = samplers.insert(std::move(st));
            if (!h) { vkDestroySampler(dev->device, smp, nullptr); return -1; }
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(h));
            return 0;
        }
        case Op::DestroySampler: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = samplers.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            samplers.erase(req.handle);
            vkDestroySampler(st->device, st->sampler, nullptr);
            return 0;
        }
        case Op::CreateDescriptorSetLayout: {
            if (in_size < sizeof(CreateDescriptorSetLayoutReq)) return -1;
            CreateDescriptorSetLayoutReq req{};
            std::memcpy(&req, in, sizeof(req));
            if (req.binding_count > kMaxDescriptorSetBindings) return -1;
            auto dev = devices.get(req.device);
            if (!dev) return -1;
            std::vector<VkDescriptorSetLayoutBinding> bindings(req.binding_count);
            for (u32 i = 0; i < req.binding_count; ++i) {
                bindings[i].binding = req.bindings[i].binding;
                bindings[i].descriptorType = static_cast<VkDescriptorType>(req.bindings[i].descriptor_type);
                bindings[i].descriptorCount = req.bindings[i].descriptor_count;
                bindings[i].stageFlags = static_cast<VkShaderStageFlags>(req.bindings[i].stage_flags);
                bindings[i].pImmutableSamplers = nullptr;
            }
            VkDescriptorSetLayoutCreateInfo dci{};
            dci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
            dci.flags = req.flags;
            dci.bindingCount = req.binding_count;
            dci.pBindings = bindings.empty() ? nullptr : bindings.data();
            VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
            if (vkCreateDescriptorSetLayout(dev->device, &dci, nullptr, &dsl) != VK_SUCCESS || dsl == VK_NULL_HANDLE) return -1;
            auto st = std::make_shared<DescriptorSetLayoutState>();
            st->owner_device = req.device;
            st->device = dev->device;
            st->layout = dsl;
            const u64 h = descriptor_set_layouts.insert(std::move(st));
            if (!h) { vkDestroyDescriptorSetLayout(dev->device, dsl, nullptr); return -1; }
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(h));
            return 0;
        }
        case Op::DestroyDescriptorSetLayout: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = descriptor_set_layouts.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            descriptor_set_layouts.erase(req.handle);
            vkDestroyDescriptorSetLayout(st->device, st->layout, nullptr);
            return 0;
        }
        case Op::CreateDescriptorPool: {
            if (in_size < sizeof(CreateDescriptorPoolReq)) return -1;
            CreateDescriptorPoolReq req{};
            std::memcpy(&req, in, sizeof(req));
            if (req.pool_size_count > kMaxDescriptorPoolSizes) return -1;
            auto dev = devices.get(req.device);
            if (!dev) return -1;
            std::vector<VkDescriptorPoolSize> sizes(req.pool_size_count);
            for (u32 i = 0; i < req.pool_size_count; ++i) {
                sizes[i].type = static_cast<VkDescriptorType>(req.pool_sizes[i].type);
                sizes[i].descriptorCount = req.pool_sizes[i].descriptor_count;
            }
            VkDescriptorPoolCreateInfo pci{};
            pci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
            pci.flags = req.flags;
            pci.maxSets = req.max_sets;
            pci.poolSizeCount = req.pool_size_count;
            pci.pPoolSizes = sizes.empty() ? nullptr : sizes.data();
            VkDescriptorPool pool = VK_NULL_HANDLE;
            if (vkCreateDescriptorPool(dev->device, &pci, nullptr, &pool) != VK_SUCCESS || pool == VK_NULL_HANDLE) return -1;
            auto st = std::make_shared<DescriptorPoolState>();
            st->owner_device = req.device;
            st->device = dev->device;
            st->pool = pool;
            const u64 h = descriptor_pools.insert(std::move(st));
            if (!h) { vkDestroyDescriptorPool(dev->device, pool, nullptr); return -1; }
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(h));
            return 0;
        }
        case Op::DestroyDescriptorPool: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = descriptor_pools.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            (void)descriptor_sets.take_if([&](const auto& o) {
                return o.owner_device == req.device && o.owner_pool == req.handle;
            });
            descriptor_pools.erase(req.handle);
            vkDestroyDescriptorPool(st->device, st->pool, nullptr);
            return 0;
        }
        case Op::ResetDescriptorPool: {
            if (in_size < sizeof(ResetDescriptorPoolReq)) return -1;
            ResetDescriptorPoolReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = descriptor_pools.get(req.pool);
            if (!st || st->owner_device != req.device) return -1;
            const VkResult res = vkResetDescriptorPool(st->device, st->pool, req.flags);
            if (res != VK_SUCCESS) return -1;
            (void)descriptor_sets.take_if([&](const auto& o) {
                return o.owner_device == req.device && o.owner_pool == req.pool;
            });
            return 0;
        }
        case Op::AllocateDescriptorSet: {
            if (in_size < sizeof(AllocateDescriptorSetReq)) return -1;
            AllocateDescriptorSetReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto ps = descriptor_pools.get(req.pool);
            auto ls = descriptor_set_layouts.get(req.set_layout);
            if (!ps || !ls || ps->owner_device != req.device || ls->owner_device != req.device) return -1;
            VkDescriptorSetAllocateInfo ai{};
            ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
            ai.descriptorPool = ps->pool;
            ai.descriptorSetCount = 1;
            ai.pSetLayouts = &ls->layout;
            VkDescriptorSet ds = VK_NULL_HANDLE;
            const VkResult res = vkAllocateDescriptorSets(ps->device, &ai, &ds);
            AllocateDescriptorSetReply rep{};
            rep.vk_result = static_cast<i32>(res);
            if (res == VK_SUCCESS && ds != VK_NULL_HANDLE) {
                auto st = std::make_shared<DescriptorSetState>();
                st->owner_device = req.device;
                st->owner_pool = req.pool;
                st->device = ps->device;
                st->pool = ps->pool;
                st->set = ds;
                const u64 h = descriptor_sets.insert(std::move(st));
                if (!h) {
                    (void)vkFreeDescriptorSets(ps->device, ps->pool, 1, &ds);
                    rep.vk_result = static_cast<i32>(VK_ERROR_OUT_OF_HOST_MEMORY);
                } else {
                    rep.handle = h;
                }
            }
            out.resize(sizeof(rep));
            std::memcpy(out.data(), &rep, sizeof(rep));
            return 0;
        }
        case Op::FreeDescriptorSet: {
            if (in_size < sizeof(FreeDescriptorSetReq)) return -1;
            FreeDescriptorSetReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = descriptor_sets.get(req.set);
            if (!st || st->owner_device != req.device || st->owner_pool != req.pool) return -1;
            descriptor_sets.erase(req.set);
            return vkFreeDescriptorSets(st->device, st->pool, 1, &st->set) == VK_SUCCESS ? 0 : -1;
        }
        case Op::UpdateDescriptorSet: {
            if (in_size < sizeof(UpdateDescriptorSetReq)) return -1;
            UpdateDescriptorSetReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto ds = descriptor_sets.get(req.dst_set);
            if (!ds || ds->owner_device != req.device) return -1;
            VkWriteDescriptorSet w{};
            w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w.dstSet = ds->set;
            w.dstBinding = req.dst_binding;
            w.dstArrayElement = req.dst_array_element;
            w.descriptorCount = 1;
            w.descriptorType = static_cast<VkDescriptorType>(req.descriptor_type);
            VkDescriptorBufferInfo bi{};
            VkDescriptorImageInfo ii{};
            VkBufferView tbv = VK_NULL_HANDLE;
            if (req.is_image == 0) {
                if (req.range == 0) return -1;
                auto buf = buffers.get(req.buffer);
                if (!buf || buf->owner_device != req.device) return -1;
                bi.buffer = buf->buffer;
                bi.offset = req.offset;
                bi.range = req.range;
                w.pBufferInfo = &bi;
            } else if (req.is_image == 1) {
                if (!req.sampler && !req.image_view) return -1;
                VkSampler smp = VK_NULL_HANDLE;
                VkImageView iv = VK_NULL_HANDLE;
                if (req.sampler) {
                    auto ss = samplers.get(req.sampler);
                    if (!ss || ss->owner_device != req.device) return -1;
                    smp = ss->sampler;
                }
                if (req.image_view) {
                    auto vs = image_views.get(req.image_view);
                    if (!vs || vs->owner_device != req.device) return -1;
                    iv = vs->view;
                }
                ii.sampler = smp;
                ii.imageView = iv;
                ii.imageLayout = sanitize_layout(req.image_layout);
                w.pImageInfo = &ii;
            } else if (req.is_image == 2) {
                auto bv = buffer_views.get(req.buffer);
                if (!bv || bv->owner_device != req.device) return -1;
                tbv = bv->view;
                w.pTexelBufferView = &tbv;
            } else {
                return -1;
            }
            vkUpdateDescriptorSets(ds->device, 1, &w, 0, nullptr);
            return 0;
        }
        case Op::CmdBindDescriptorSets: {
            if (in_size < sizeof(CmdBindDescriptorSetsReq)) return -1;
            CmdBindDescriptorSetsReq req{};
            std::memcpy(&req, in, sizeof(req));
            if (req.set_count > kMaxBoundDescriptorSets || req.dynamic_offset_count > kMaxDynamicOffsets) return -1;
            auto cs = command_buffers.get(req.cmd);
            auto lo = pipeline_layouts.get(req.pipeline_layout);
            if (!cs || !lo || cs->owner_device != req.device || lo->owner_device != req.device) return -1;
            std::vector<VkDescriptorSet> sets;
            sets.reserve(req.set_count);
            for (u32 i = 0; i < req.set_count; ++i) {
                auto ds = descriptor_sets.get(req.sets[i]);
                if (!ds || ds->owner_device != req.device) return -1;
                sets.push_back(ds->set);
            }
            vkCmdBindDescriptorSets(cs->cmd, static_cast<VkPipelineBindPoint>(req.pipeline_bind_point),
                                    lo->layout, req.first_set, req.set_count,
                                    sets.empty() ? nullptr : sets.data(),
                                    req.dynamic_offset_count,
                                    req.dynamic_offset_count ? req.dynamic_offsets : nullptr);
            return 0;
        }
        case Op::CmdCopyBufferToImage: {
            if (in_size < sizeof(CmdCopyBufferToImageReq)) return -1;
            CmdCopyBufferToImageReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            auto buf = buffers.get(req.src_buffer);
            auto img = images.get(req.dst_image);
            if (!cs || !buf || !img || cs->owner_device != req.device ||
                buf->owner_device != req.device || img->owner_device != req.device ||
                req.extent_w == 0 || req.extent_h == 0 || req.extent_d == 0 || req.layer_count == 0) return -1;
            VkBufferImageCopy region{};
            region.bufferOffset = req.buffer_offset;
            region.bufferRowLength = req.buffer_row_length;
            region.bufferImageHeight = req.buffer_image_height;
            region.imageSubresource.aspectMask = static_cast<VkImageAspectFlags>(req.aspect_mask);
            region.imageSubresource.mipLevel = req.mip_level;
            region.imageSubresource.baseArrayLayer = req.base_array_layer;
            region.imageSubresource.layerCount = req.layer_count;
            region.imageOffset = {req.offset_x, req.offset_y, req.offset_z};
            region.imageExtent = {req.extent_w, req.extent_h, req.extent_d};
            {
                char k[96];
                std::snprintf(k, sizeof(k), "cbi_f%u_r%u_h%u_m%u_a%u_l%u",
                              img->format, req.buffer_row_length != 0 ? 1u : 0u,
                              req.buffer_image_height != 0 ? 1u : 0u, req.mip_level != 0 ? 1u : 0u,
                              req.aspect_mask, req.dst_image_layout);
                host_diag_once(k, "CmdCopyBufferToImage imgFmt=%u img=%ux%u rowLen=%u imgH=%u off=(%d,%d,%d) ext=(%u,%u,%u) mip=%u bufOff=%llu layout=%u",
                               img->format, img->width, img->height, req.buffer_row_length, req.buffer_image_height,
                               req.offset_x, req.offset_y, req.offset_z, req.extent_w, req.extent_h, req.extent_d,
                               req.mip_level, (unsigned long long)req.buffer_offset, req.dst_image_layout);
            }
            vkCmdCopyBufferToImage(cs->cmd, buf->buffer, img->image,
                                   static_cast<VkImageLayout>(req.dst_image_layout), 1, &region);
            return 0;
        }
        case Op::CmdImageMemoryBarrier: {
            if (in_size < sizeof(CmdImageMemoryBarrierReq)) return -1;
            CmdImageMemoryBarrierReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            auto img = images.get(req.image);
            if (!cs || !img || cs->owner_device != req.device || img->owner_device != req.device ||
                req.level_count == 0 || req.layer_count == 0) return -1;
            VkImageMemoryBarrier barrier{};
            barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            barrier.srcAccessMask = static_cast<VkAccessFlags>(req.src_access_mask);
            barrier.dstAccessMask = static_cast<VkAccessFlags>(req.dst_access_mask);
            barrier.oldLayout = sanitize_layout(req.old_layout);
            barrier.newLayout = sanitize_layout(req.new_layout);
            barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.image = img->image;
            barrier.subresourceRange.aspectMask = static_cast<VkImageAspectFlags>(req.aspect_mask);
            barrier.subresourceRange.baseMipLevel = req.base_mip_level;
            barrier.subresourceRange.levelCount = req.level_count;
            barrier.subresourceRange.baseArrayLayer = req.base_array_layer;
            barrier.subresourceRange.layerCount = req.layer_count;
            vkCmdPipelineBarrier(cs->cmd, static_cast<VkPipelineStageFlags>(req.src_stage_mask),
                                 static_cast<VkPipelineStageFlags>(req.dst_stage_mask), 0,
                                 0, nullptr, 0, nullptr, 1, &barrier);
            return 0;
        }
        case Op::CreateRenderPassEx: {
            if (in_size < sizeof(CreateRenderPassExReq)) return -1;
            CreateRenderPassExReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto dev = devices.get(req.device);
            if (!dev || req.attachment_count > kMaxAttachments || req.color_ref_count > kMaxAttachments ||
                req.dependency_count > kMaxSubpassDeps) return -1;
            std::vector<VkAttachmentDescription> atts(req.attachment_count);
            for (u32 i = 0; i < req.attachment_count; ++i) {
                const auto& a = req.attachments[i];
                atts[i].flags = a.flags;
                atts[i].format = static_cast<VkFormat>(a.format);
                atts[i].samples = static_cast<VkSampleCountFlagBits>(a.samples ? a.samples : 1);
                atts[i].loadOp = static_cast<VkAttachmentLoadOp>(a.load_op);
                atts[i].storeOp = static_cast<VkAttachmentStoreOp>(a.store_op);
                atts[i].stencilLoadOp = static_cast<VkAttachmentLoadOp>(a.stencil_load_op);
                atts[i].stencilStoreOp = static_cast<VkAttachmentStoreOp>(a.stencil_store_op);
                atts[i].initialLayout = sanitize_layout(a.initial_layout);
                atts[i].finalLayout = sanitize_layout(a.final_layout);
            }
            std::vector<VkAttachmentReference> crefs(req.color_ref_count);
            for (u32 i = 0; i < req.color_ref_count; ++i) {
                crefs[i] = {req.color_refs[i].attachment, sanitize_layout(req.color_refs[i].layout)};
            }
            VkAttachmentReference dref{req.depth_ref.attachment, sanitize_layout(req.depth_ref.layout)};
            VkSubpassDescription sub{};
            sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
            sub.colorAttachmentCount = req.color_ref_count;
            sub.pColorAttachments = crefs.empty() ? nullptr : crefs.data();
            sub.pDepthStencilAttachment = req.has_depth_ref ? &dref : nullptr;
            std::vector<VkSubpassDependency> deps(req.dependency_count);
            for (u32 i = 0; i < req.dependency_count; ++i) {
                const auto& d = req.dependencies[i];
                deps[i] = {d.src_subpass, d.dst_subpass, d.src_stage, d.dst_stage, d.src_access, d.dst_access, d.dep_flags};
            }
            VkRenderPassCreateInfo rci{};
            rci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
            rci.attachmentCount = req.attachment_count;
            rci.pAttachments = atts.empty() ? nullptr : atts.data();
            rci.subpassCount = 1;
            rci.pSubpasses = &sub;
            rci.dependencyCount = req.dependency_count;
            rci.pDependencies = deps.empty() ? nullptr : deps.data();
            VkRenderPass rp = VK_NULL_HANDLE;
            if (vkCreateRenderPass(dev->device, &rci, nullptr, &rp) != VK_SUCCESS || rp == VK_NULL_HANDLE) return -1;
            auto st = std::make_shared<RenderPassState>();
            st->owner_device = req.device;
            st->device = dev->device;
            st->rp = rp;
            const u64 h = render_passes.insert(std::move(st));
            if (!h) { vkDestroyRenderPass(dev->device, rp, nullptr); return -1; }
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(h));
            return 0;
        }
        case Op::CreateFramebufferEx: {
            if (in_size < sizeof(CreateFramebufferExReq)) return -1;
            CreateFramebufferExReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto rps = render_passes.get(req.render_pass);
            if (!rps || rps->owner_device != req.device || !req.width || !req.height || !req.layers ||
                req.attachment_count > kMaxAttachments) return -1;
            std::vector<VkImageView> views(req.attachment_count);
            for (u32 i = 0; i < req.attachment_count; ++i) {
                auto ivs = image_views.get(req.attachments[i]);
                if (!ivs || ivs->owner_device != req.device) return -1;
                views[i] = ivs->view;
            }
            VkFramebufferCreateInfo fci{};
            fci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
            fci.renderPass = rps->rp;
            fci.attachmentCount = req.attachment_count;
            fci.pAttachments = views.empty() ? nullptr : views.data();
            fci.width = req.width;
            fci.height = req.height;
            fci.layers = req.layers;
            VkFramebuffer fb = VK_NULL_HANDLE;
            if (vkCreateFramebuffer(rps->device, &fci, nullptr, &fb) != VK_SUCCESS || fb == VK_NULL_HANDLE) return -1;
            auto st = std::make_shared<FramebufferState>();
            st->owner_device = req.device;
            st->device = rps->device;
            st->fb = fb;
            const u64 h = framebuffers.insert(std::move(st));
            if (!h) { vkDestroyFramebuffer(rps->device, fb, nullptr); return -1; }
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(h));
            return 0;
        }
        case Op::CreatePipelineLayoutEx: {
            if (in_size < sizeof(CreatePipelineLayoutExReq)) return -1;
            CreatePipelineLayoutExReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto dev = devices.get(req.device);
            if (!dev || req.set_layout_count > kMaxPipelineDescriptorSetLayouts ||
                req.push_constant_count > kMaxPushConstantRanges) return -1;
            std::vector<VkDescriptorSetLayout> dsls(req.set_layout_count);
            for (u32 i = 0; i < req.set_layout_count; ++i) {
                auto ls = descriptor_set_layouts.get(req.set_layouts[i]);
                if (!ls || ls->owner_device != req.device) return -1;
                dsls[i] = ls->layout;
            }
            std::vector<VkPushConstantRange> pcrs(req.push_constant_count);
            for (u32 i = 0; i < req.push_constant_count; ++i) {
                pcrs[i] = {req.push_constants[i].stage_flags, req.push_constants[i].offset, req.push_constants[i].size};
            }
            VkPipelineLayoutCreateInfo lci{};
            lci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
            lci.setLayoutCount = req.set_layout_count;
            lci.pSetLayouts = dsls.empty() ? nullptr : dsls.data();
            lci.pushConstantRangeCount = req.push_constant_count;
            lci.pPushConstantRanges = pcrs.empty() ? nullptr : pcrs.data();
            VkPipelineLayout lo = VK_NULL_HANDLE;
            if (vkCreatePipelineLayout(dev->device, &lci, nullptr, &lo) != VK_SUCCESS || lo == VK_NULL_HANDLE) return -1;
            auto st = std::make_shared<PipelineLayoutState>();
            st->owner_device = req.device;
            st->device = dev->device;
            st->layout = lo;
            const u64 h = pipeline_layouts.insert(std::move(st));
            if (!h) { vkDestroyPipelineLayout(dev->device, lo, nullptr); return -1; }
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(h));
            return 0;
        }
        case Op::CreateGraphicsPipelineEx: {
            if (in_size < sizeof(CreateGraphicsPipelineExReq)) return -1;
            CreateGraphicsPipelineExReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto dev = devices.get(req.device);
            auto los = pipeline_layouts.get(req.layout);
            auto vsh = shaders.get(req.vert_shader);
            auto fsh = req.frag_shader ? shaders.get(req.frag_shader) : nullptr;
            auto gsh = req.geom_shader ? shaders.get(req.geom_shader) : nullptr;
            std::shared_ptr<RenderPassState> rps = req.render_pass ? render_passes.get(req.render_pass) : nullptr;
            if (!dev || !los || !vsh) return -1;
            if (los->owner_device != req.device || vsh->owner_device != req.device) return -1;
            if (req.frag_shader && (!fsh || fsh->owner_device != req.device)) return -1;
            if (req.geom_shader && (!gsh || gsh->owner_device != req.device)) return -1;
            if (req.use_dynamic_rendering) {
                if (!dev->dynamic_rendering_enabled || req.dr_color_attachment_count > kMaxAttachments) return -1;
            } else {
                if (!rps || rps->owner_device != req.device) return -1;
            }
            if (req.binding_count > kMaxVertexBindings || req.attrib_count > kMaxVertexAttribs ||
                req.blend_attachment_count > kMaxAttachments || req.dynamic_state_count > kMaxDynamicStates) return -1;
            char ventry[65]{}, fentry[65]{}, gentry[65]{};
            std::memcpy(ventry, req.vert_entry, 64);
            std::memcpy(fentry, req.frag_entry, 64);
            std::memcpy(gentry, req.geom_entry, 64);
            if (!ventry[0]) std::strcpy(ventry, "main");
            if (!fentry[0]) std::strcpy(fentry, "main");
            if (!gentry[0]) std::strcpy(gentry, "main");

            VkPipelineShaderStageCreateInfo stages[3]{};
            u32 stage_count = 0;
            stages[stage_count].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stages[stage_count].stage = VK_SHADER_STAGE_VERTEX_BIT;
            stages[stage_count].module = vsh->module;
            stages[stage_count].pName = ventry;
            ++stage_count;
            if (gsh) {
                stages[stage_count].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
                stages[stage_count].stage = VK_SHADER_STAGE_GEOMETRY_BIT;
                stages[stage_count].module = gsh->module;
                stages[stage_count].pName = gentry;
                ++stage_count;
            }
            if (fsh) {
                stages[stage_count].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
                stages[stage_count].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
                stages[stage_count].module = fsh->module;
                stages[stage_count].pName = fentry;
                ++stage_count;
            }

            std::vector<VkVertexInputBindingDescription> vbs(req.binding_count);
            for (u32 i = 0; i < req.binding_count; ++i) {
                vbs[i] = {req.bindings[i].binding, req.bindings[i].stride, static_cast<VkVertexInputRate>(req.bindings[i].input_rate)};
            }
            std::vector<VkVertexInputAttributeDescription> vas(req.attrib_count);
            for (u32 i = 0; i < req.attrib_count; ++i) {
                vas[i] = {req.attribs[i].location, req.attribs[i].binding, static_cast<VkFormat>(req.attribs[i].format), req.attribs[i].offset};
            }
            VkPipelineVertexInputStateCreateInfo vis{};
            vis.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
            vis.vertexBindingDescriptionCount = req.binding_count;
            vis.pVertexBindingDescriptions = vbs.empty() ? nullptr : vbs.data();
            vis.vertexAttributeDescriptionCount = req.attrib_count;
            vis.pVertexAttributeDescriptions = vas.empty() ? nullptr : vas.data();

            VkPipelineInputAssemblyStateCreateInfo ias{};
            ias.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
            ias.topology = static_cast<VkPrimitiveTopology>(req.topology);
            ias.primitiveRestartEnable = req.primitive_restart ? VK_TRUE : VK_FALSE;

            VkViewport vp{req.viewport[0], req.viewport[1], req.viewport[2], req.viewport[3], req.viewport[4], req.viewport[5]};
            VkRect2D sc{{req.scissor_x, req.scissor_y}, {req.scissor_w, req.scissor_h}};
            VkPipelineViewportStateCreateInfo vps{};
            vps.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
            // Only the first of each comes here: more than one get the same.
            const std::vector<VkViewport> all_vp(std::clamp(req.viewport_count, 1u, 16u), vp);
            const std::vector<VkRect2D> all_sc(std::clamp(req.scissor_count, 1u, 16u), sc);
            vps.viewportCount = u32(all_vp.size());
            vps.pViewports = all_vp.data();
            vps.scissorCount = u32(all_sc.size());
            vps.pScissors = all_sc.data();

            VkPipelineRasterizationStateCreateInfo rs{};
            rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
            rs.depthClampEnable = req.depth_clamp ? VK_TRUE : VK_FALSE;
            rs.rasterizerDiscardEnable = req.rasterizer_discard ? VK_TRUE : VK_FALSE;
            rs.polygonMode = static_cast<VkPolygonMode>(req.polygon_mode);
            rs.cullMode = req.cull_mode;
            rs.frontFace = static_cast<VkFrontFace>(req.front_face);
            rs.depthBiasEnable = req.depth_bias_enable ? VK_TRUE : VK_FALSE;
            rs.depthBiasConstantFactor = req.depth_bias_const;
            rs.depthBiasClamp = req.depth_bias_clamp;
            rs.depthBiasSlopeFactor = req.depth_bias_slope;
            rs.lineWidth = req.line_width > 0.0f ? req.line_width : 1.0f;

            VkPipelineMultisampleStateCreateInfo ms{};
            ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
            ms.rasterizationSamples = static_cast<VkSampleCountFlagBits>(req.samples ? req.samples : 1);
            ms.sampleShadingEnable = req.sample_shading ? VK_TRUE : VK_FALSE;
            ms.minSampleShading = req.min_sample_shading;
            ms.alphaToCoverageEnable = req.alpha_to_coverage ? VK_TRUE : VK_FALSE;
            ms.alphaToOneEnable = req.alpha_to_one ? VK_TRUE : VK_FALSE;

            VkPipelineDepthStencilStateCreateInfo ds{};
            ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
            ds.depthTestEnable = req.depth_test ? VK_TRUE : VK_FALSE;
            ds.depthWriteEnable = req.depth_write ? VK_TRUE : VK_FALSE;
            ds.depthCompareOp = static_cast<VkCompareOp>(req.depth_compare_op);
            ds.depthBoundsTestEnable = req.depth_bounds_test ? VK_TRUE : VK_FALSE;
            ds.stencilTestEnable = req.stencil_test ? VK_TRUE : VK_FALSE;
            auto fill_stencil = [](const StencilOpPayload& s) -> VkStencilOpState {
                return {static_cast<VkStencilOp>(s.fail_op), static_cast<VkStencilOp>(s.pass_op),
                        static_cast<VkStencilOp>(s.depth_fail_op), static_cast<VkCompareOp>(s.compare_op),
                        s.compare_mask, s.write_mask, s.reference};
            };
            ds.front = fill_stencil(req.front_stencil);
            ds.back = fill_stencil(req.back_stencil);
            ds.minDepthBounds = req.min_depth_bounds;
            ds.maxDepthBounds = req.max_depth_bounds;

            std::vector<VkPipelineColorBlendAttachmentState> cbas(req.blend_attachment_count);
            for (u32 i = 0; i < req.blend_attachment_count; ++i) {
                const auto& b = req.blend_attachments[i];
                cbas[i].blendEnable = b.blend_enable ? VK_TRUE : VK_FALSE;
                cbas[i].srcColorBlendFactor = static_cast<VkBlendFactor>(b.src_color);
                cbas[i].dstColorBlendFactor = static_cast<VkBlendFactor>(b.dst_color);
                cbas[i].colorBlendOp = static_cast<VkBlendOp>(b.color_op);
                cbas[i].srcAlphaBlendFactor = static_cast<VkBlendFactor>(b.src_alpha);
                cbas[i].dstAlphaBlendFactor = static_cast<VkBlendFactor>(b.dst_alpha);
                cbas[i].alphaBlendOp = static_cast<VkBlendOp>(b.alpha_op);
                cbas[i].colorWriteMask = b.color_write_mask;
            }
            VkPipelineColorBlendStateCreateInfo cb{};
            cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
            cb.logicOpEnable = req.logic_op_enable ? VK_TRUE : VK_FALSE;
            cb.logicOp = static_cast<VkLogicOp>(req.logic_op);
            cb.attachmentCount = req.blend_attachment_count;
            cb.pAttachments = cbas.empty() ? nullptr : cbas.data();
            std::memcpy(cb.blendConstants, req.blend_constants, sizeof(cb.blendConstants));

            std::vector<VkDynamicState> dstates(req.dynamic_state_count);
            for (u32 i = 0; i < req.dynamic_state_count; ++i) {
                dstates[i] = static_cast<VkDynamicState>(req.dynamic_states[i]);
            }
            VkPipelineDynamicStateCreateInfo dyn{};
            dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
            dyn.dynamicStateCount = req.dynamic_state_count;
            dyn.pDynamicStates = dstates.empty() ? nullptr : dstates.data();

            VkFormat dr_formats[kMaxAttachments]{};
            VkPipelineRenderingCreateInfo prci{};
            if (req.use_dynamic_rendering) {
                prci.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
                prci.viewMask = req.dr_view_mask;
                prci.colorAttachmentCount = req.dr_color_attachment_count;
                for (u32 i = 0; i < req.dr_color_attachment_count; ++i) {
                    dr_formats[i] = static_cast<VkFormat>(req.dr_color_formats[i]);
                }
                prci.pColorAttachmentFormats = req.dr_color_attachment_count ? dr_formats : nullptr;
                prci.depthAttachmentFormat = static_cast<VkFormat>(req.dr_depth_format);
                prci.stencilAttachmentFormat = static_cast<VkFormat>(req.dr_stencil_format);
            }

            VkGraphicsPipelineCreateInfo pci{};
            pci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
            pci.pNext = req.use_dynamic_rendering ? &prci : nullptr;
            pci.stageCount = stage_count;
            pci.pStages = stages;
            pci.pVertexInputState = &vis;
            pci.pInputAssemblyState = &ias;
            pci.pViewportState = &vps;
            pci.pRasterizationState = &rs;
            pci.pMultisampleState = &ms;
            pci.pDepthStencilState = req.has_depth_stencil ? &ds : nullptr;
            pci.pColorBlendState = &cb;
            pci.pDynamicState = req.dynamic_state_count ? &dyn : nullptr;
            pci.layout = los->layout;
            pci.renderPass = req.use_dynamic_rendering ? VK_NULL_HANDLE : rps->rp;
            pci.subpass = req.use_dynamic_rendering ? 0u : req.subpass;

            VkPipeline pl = VK_NULL_HANDLE;
            if (vkCreateGraphicsPipelines(dev->device, VK_NULL_HANDLE, 1, &pci, nullptr, &pl) != VK_SUCCESS || pl == VK_NULL_HANDLE)
                return -1;
            auto st = std::make_shared<PipelineState>();
            st->owner_device = req.device;
            st->device = dev->device;
            st->pipeline = pl;
            const u64 h = pipelines.insert(std::move(st));
            if (!h) { vkDestroyPipeline(dev->device, pl, nullptr); return -1; }
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(h));
            return 0;
        }
        case Op::CmdBeginRenderPassEx: {
            if (in_size < sizeof(CmdBeginRenderPassExReq)) return -1;
            CmdBeginRenderPassExReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            auto rps = render_passes.get(req.render_pass);
            auto fbs = framebuffers.get(req.framebuffer);
            if (!cs || !rps || !fbs || req.clear_count > kMaxAttachments) return -1;
            if (cs->owner_device != req.device || rps->owner_device != req.device || fbs->owner_device != req.device) return -1;
            VkClearValue clears[kMaxAttachments]{};
            for (u32 i = 0; i < req.clear_count; ++i) {
                std::memcpy(&clears[i], req.clears[i], sizeof(VkClearValue));
            }
            VkRenderPassBeginInfo bi{};
            bi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
            bi.renderPass = rps->rp;
            bi.framebuffer = fbs->fb;
            bi.renderArea = {{req.x, req.y}, {req.width, req.height}};
            bi.clearValueCount = req.clear_count;
            bi.pClearValues = req.clear_count ? clears : nullptr;
            vkCmdBeginRenderPass(cs->cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
            return 0;
        }
        case Op::QueueSubmitEx: {
            if (in_size < sizeof(SubmitCmdExReq)) return -1;
            SubmitCmdExReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto dev = devices.get(req.device);
            if (!dev || req.cmd_count > kMaxSubmitCmds || req.wait_count > kMaxSubmitSems || req.signal_count > kMaxSubmitSems)
                return -1;
            VkFence fence = VK_NULL_HANDLE;
            if (req.fence) {
                auto fs = fences.get(req.fence);
                if (!fs || fs->owner_device != req.device) return -1;
                fence = fs->fence;
            }
            std::vector<VkCommandBuffer> cmds;
            cmds.reserve(req.cmd_count);
            for (u32 i = 0; i < req.cmd_count; ++i) {
                auto cs = command_buffers.get(req.cmds[i]);
                if (!cs || cs->owner_device != req.device) return -1;
                cmds.push_back(cs->cmd);
            }
            std::vector<VkSemaphore> waits;
            std::vector<VkPipelineStageFlags> stages;
            waits.reserve(req.wait_count);
            stages.reserve(req.wait_count);
            for (u32 i = 0; i < req.wait_count; ++i) {
                auto ws = semaphores.get(req.wait_semaphores[i]);
                if (!ws || ws->owner_device != req.device) return -1;
                waits.push_back(ws->semaphore);
                stages.push_back(req.wait_stages[i]);
            }
            std::vector<VkSemaphore> sigs;
            sigs.reserve(req.signal_count);
            for (u32 i = 0; i < req.signal_count; ++i) {
                auto ss = semaphores.get(req.signal_semaphores[i]);
                if (!ss || ss->owner_device != req.device) return -1;
                sigs.push_back(ss->semaphore);
            }
            VkTimelineSemaphoreSubmitInfo tssi{};
            if (req.has_timeline) {
                if (!dev->timeline_semaphore_enabled || req.wait_value_count > kMaxSubmitSems ||
                    req.signal_value_count > kMaxSubmitSems)
                    return -1;
                tssi.sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO;
                tssi.waitSemaphoreValueCount = req.wait_value_count;
                tssi.pWaitSemaphoreValues = req.wait_value_count ? req.wait_values : nullptr;
                tssi.signalSemaphoreValueCount = req.signal_value_count;
                tssi.pSignalSemaphoreValues = req.signal_value_count ? req.signal_values : nullptr;
            }
            VkSubmitInfo si{};
            si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
            si.pNext = req.has_timeline ? &tssi : nullptr;
            si.waitSemaphoreCount = static_cast<u32>(waits.size());
            si.pWaitSemaphores = waits.empty() ? nullptr : waits.data();
            si.pWaitDstStageMask = stages.empty() ? nullptr : stages.data();
            si.commandBufferCount = static_cast<u32>(cmds.size());
            si.pCommandBuffers = cmds.empty() ? nullptr : cmds.data();
            si.signalSemaphoreCount = static_cast<u32>(sigs.size());
            si.pSignalSemaphores = sigs.empty() ? nullptr : sigs.data();
            return vkQueueSubmit(dev->queue, 1, &si, fence) == VK_SUCCESS ? 0 : -1;
        }
        case Op::CmdBeginRendering: {
            if (in_size < sizeof(CmdBeginRenderingReq)) return -1;
            CmdBeginRenderingReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto dev = devices.get(req.device);
            auto cs = command_buffers.get(req.cmd);
            if (!dev || !cs || cs->owner_device != req.device || !dev->dynamic_rendering_enabled ||
                !dev->p_cmd_begin_rendering || req.color_attachment_count > kMaxAttachments)
                return -1;
            auto fill_att = [&](const RenderingAttachmentPayload& src, VkRenderingAttachmentInfo& dst) -> bool {
                dst = {};
                dst.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                if (src.image_view) {
                    auto iv = image_views.get(src.image_view);
                    if (!iv || iv->owner_device != req.device) return false;
                    dst.imageView = iv->view;
                }
                dst.imageLayout = sanitize_layout(src.image_layout);
                dst.resolveMode = static_cast<VkResolveModeFlagBits>(src.resolve_mode);
                if (src.resolve_image_view) {
                    auto riv = image_views.get(src.resolve_image_view);
                    if (!riv || riv->owner_device != req.device) return false;
                    dst.resolveImageView = riv->view;
                }
                dst.resolveImageLayout = sanitize_layout(src.resolve_image_layout);
                dst.loadOp = static_cast<VkAttachmentLoadOp>(src.load_op);
                dst.storeOp = static_cast<VkAttachmentStoreOp>(src.store_op);
                std::memcpy(&dst.clearValue, src.clear_value, sizeof(VkClearValue));
                return true;
            };
            VkRenderingAttachmentInfo colors[kMaxAttachments]{};
            for (u32 i = 0; i < req.color_attachment_count; ++i) {
                if (!fill_att(req.color_attachments[i], colors[i])) return -1;
            }
            VkRenderingAttachmentInfo depth_att{}, stencil_att{};
            if (req.has_depth_attachment && !fill_att(req.depth_attachment, depth_att)) return -1;
            if (req.has_stencil_attachment && !fill_att(req.stencil_attachment, stencil_att)) return -1;
            VkRenderingInfo ri{};
            ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
            ri.flags = req.flags;
            ri.renderArea = {{req.x, req.y}, {req.width, req.height}};
            ri.layerCount = req.layer_count ? req.layer_count : 1u;
            ri.viewMask = req.view_mask;
            ri.colorAttachmentCount = req.color_attachment_count;
            ri.pColorAttachments = req.color_attachment_count ? colors : nullptr;
            ri.pDepthAttachment = req.has_depth_attachment ? &depth_att : nullptr;
            ri.pStencilAttachment = req.has_stencil_attachment ? &stencil_att : nullptr;
            dev->p_cmd_begin_rendering(cs->cmd, &ri);
            return 0;
        }
        case Op::CmdEndRendering: {
            if (in_size < sizeof(CmdEndRenderingReq)) return -1;
            CmdEndRenderingReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto dev = devices.get(req.device);
            auto cs = command_buffers.get(req.cmd);
            if (!dev || !cs || cs->owner_device != req.device || !dev->dynamic_rendering_enabled ||
                !dev->p_cmd_end_rendering)
                return -1;
            dev->p_cmd_end_rendering(cs->cmd);
            return 0;
        }
        case Op::CreateSemaphoreEx: {
            if (in_size < sizeof(CreateSemaphoreExReq)) return -1;
            CreateSemaphoreExReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto dev = devices.get(req.device);
            if (!dev) return -1;
            const bool timeline = (req.semaphore_type == static_cast<u32>(VK_SEMAPHORE_TYPE_TIMELINE));
            if (timeline && !dev->timeline_semaphore_enabled) return -1;
            VkSemaphoreTypeCreateInfo stci{};
            stci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
            stci.semaphoreType = timeline ? VK_SEMAPHORE_TYPE_TIMELINE : VK_SEMAPHORE_TYPE_BINARY;
            stci.initialValue = req.initial_value;
            VkSemaphoreCreateInfo sci{};
            sci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
            sci.pNext = timeline ? &stci : nullptr;
            VkSemaphore sem = VK_NULL_HANDLE;
            if (vkCreateSemaphore(dev->device, &sci, nullptr, &sem) != VK_SUCCESS || sem == VK_NULL_HANDLE) return -1;
            auto st = std::make_shared<SemaphoreState>();
            st->owner_device = req.device;
            st->device = dev->device;
            st->semaphore = sem;
            st->is_timeline = timeline;
            const u64 h = semaphores.insert(std::move(st));
            if (!h) {
                vkDestroySemaphore(dev->device, sem, nullptr);
                return -1;
            }
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(u64));
            return 0;
        }
        case Op::SignalSemaphore: {
            if (in_size < sizeof(SignalSemaphoreReq)) return -1;
            SignalSemaphoreReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto dev = devices.get(req.device);
            auto sem = semaphores.get(req.semaphore);
            if (!dev || !sem || sem->owner_device != req.device || !sem->is_timeline ||
                !dev->timeline_semaphore_enabled || !dev->p_signal_semaphore)
                return -1;
            VkSemaphoreSignalInfo ssi{};
            ssi.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO;
            ssi.semaphore = sem->semaphore;
            ssi.value = req.value;
            const i32 res = static_cast<i32>(dev->p_signal_semaphore(dev->device, &ssi));
            out.resize(sizeof(i32));
            std::memcpy(out.data(), &res, sizeof(res));
            return 0;
        }
        case Op::WaitSemaphores: {
            if (in_size < sizeof(WaitSemaphoresReq)) return -1;
            WaitSemaphoresReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto dev = devices.get(req.device);
            if (!dev || !req.count || req.count > kMaxSubmitSems || !dev->timeline_semaphore_enabled ||
                !dev->p_wait_semaphores)
                return -1;
            VkSemaphore sems[kMaxSubmitSems]{};
            for (u32 i = 0; i < req.count; ++i) {
                auto ss = semaphores.get(req.semaphores[i]);
                if (!ss || ss->owner_device != req.device || !ss->is_timeline) return -1;
                sems[i] = ss->semaphore;
            }
            VkSemaphoreWaitInfo swi{};
            swi.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO;
            swi.flags = req.flags;
            swi.semaphoreCount = req.count;
            swi.pSemaphores = sems;
            swi.pValues = req.values;
            const i32 res = static_cast<i32>(dev->p_wait_semaphores(dev->device, &swi, req.timeout_ns));
            out.resize(sizeof(i32));
            std::memcpy(out.data(), &res, sizeof(res));
            return 0;
        }
        case Op::GetSemaphoreCounterValue: {
            if (in_size < sizeof(GetSemaphoreCounterReq)) return -1;
            GetSemaphoreCounterReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto dev = devices.get(req.device);
            auto sem = semaphores.get(req.semaphore);
            if (!dev || !sem || sem->owner_device != req.device || !sem->is_timeline ||
                !dev->timeline_semaphore_enabled || !dev->p_get_semaphore_counter)
                return -1;
            GetSemaphoreCounterReply rep{};
            rep.vk_result = static_cast<i32>(dev->p_get_semaphore_counter(dev->device, sem->semaphore, &rep.value));
            out.resize(sizeof(rep));
            std::memcpy(out.data(), &rep, sizeof(rep));
            return 0;
        }
        case Op::GetBufferDeviceAddress: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto dev = devices.get(req.device);
            auto bst = buffers.get(req.handle);
            if (!dev || !bst || bst->owner_device != req.device || !dev->buffer_device_address_enabled ||
                !dev->p_get_buffer_device_address)
                return -1;
            if (!(bst->usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT)) return -1;
            if (!(bst->bound_memory_flags & VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT)) return -1;
            VkBufferDeviceAddressInfo bdai{};
            bdai.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
            bdai.buffer = bst->buffer;
            const u64 addr = static_cast<u64>(dev->p_get_buffer_device_address(dev->device, &bdai));
            if (!addr) return -1;
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &addr, sizeof(addr));
            return 0;
        }
        case Op::CreateRenderPass2: {
            if (in_size < sizeof(CreateRenderPass2Req)) return -1;
            CreateRenderPass2Req req{};
            std::memcpy(&req, in, sizeof(req));
            auto dev = devices.get(req.device);
            if (!dev || !dev->p_create_render_pass2 || req.attachment_count > kMaxAttachments ||
                req.color_ref_count > kMaxAttachments || req.dependency_count > kMaxSubpassDeps)
                return -1;
            std::vector<VkAttachmentDescription2> atts(req.attachment_count);
            for (u32 i = 0; i < req.attachment_count; ++i) {
                const auto& a = req.attachments[i];
                atts[i].sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2;
                atts[i].flags = a.flags;
                atts[i].format = static_cast<VkFormat>(a.format);
                atts[i].samples = static_cast<VkSampleCountFlagBits>(a.samples ? a.samples : 1);
                atts[i].loadOp = static_cast<VkAttachmentLoadOp>(a.load_op);
                atts[i].storeOp = static_cast<VkAttachmentStoreOp>(a.store_op);
                atts[i].stencilLoadOp = static_cast<VkAttachmentLoadOp>(a.stencil_load_op);
                atts[i].stencilStoreOp = static_cast<VkAttachmentStoreOp>(a.stencil_store_op);
                atts[i].initialLayout = sanitize_layout(a.initial_layout);
                atts[i].finalLayout = sanitize_layout(a.final_layout);
            }
            std::vector<VkAttachmentReference2> crefs(req.color_ref_count);
            for (u32 i = 0; i < req.color_ref_count; ++i) {
                crefs[i].sType = VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2;
                crefs[i].attachment = req.color_refs[i].attachment;
                crefs[i].layout = sanitize_layout(req.color_refs[i].layout);
            }
            std::vector<VkAttachmentReference2> rrefs;
            if (req.has_resolve_refs && req.color_ref_count) {
                rrefs.resize(req.color_ref_count);
                for (u32 i = 0; i < req.color_ref_count; ++i) {
                    rrefs[i].sType = VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2;
                    rrefs[i].attachment = req.resolve_refs[i].attachment;
                    rrefs[i].layout = sanitize_layout(req.resolve_refs[i].layout);
                }
            }
            VkAttachmentReference2 dref{VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, nullptr, req.depth_ref.attachment,
                                        sanitize_layout(req.depth_ref.layout), req.depth_aspect};
            VkAttachmentReference2 ds_res_ref{VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, nullptr,
                                              req.ds_resolve_attachment, sanitize_layout(req.ds_resolve_layout),
                                              req.ds_resolve_aspect};
            VkSubpassDescriptionDepthStencilResolve ds_res{
                VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_DEPTH_STENCIL_RESOLVE,
                nullptr,
                static_cast<VkResolveModeFlagBits>(req.depth_resolve_mode),
                static_cast<VkResolveModeFlagBits>(req.stencil_resolve_mode),
                req.ds_resolve_attachment != VK_ATTACHMENT_UNUSED ? &ds_res_ref : nullptr,
            };
            VkSubpassDescription2 sub{};
            sub.sType = VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2;
            sub.pNext = req.has_ds_resolve ? &ds_res : nullptr;
            sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
            sub.viewMask = req.view_mask;
            sub.colorAttachmentCount = req.color_ref_count;
            sub.pColorAttachments = crefs.empty() ? nullptr : crefs.data();
            sub.pResolveAttachments = rrefs.empty() ? nullptr : rrefs.data();
            sub.pDepthStencilAttachment = req.has_depth_ref ? &dref : nullptr;
            std::vector<VkSubpassDependency2> deps(req.dependency_count);
            for (u32 i = 0; i < req.dependency_count; ++i) {
                const auto& d = req.dependencies[i];
                deps[i].sType = VK_STRUCTURE_TYPE_SUBPASS_DEPENDENCY_2;
                deps[i].srcSubpass = d.src_subpass;
                deps[i].dstSubpass = d.dst_subpass;
                deps[i].srcStageMask = d.src_stage;
                deps[i].dstStageMask = d.dst_stage;
                deps[i].srcAccessMask = d.src_access;
                deps[i].dstAccessMask = d.dst_access;
                deps[i].dependencyFlags = d.dep_flags;
                deps[i].viewOffset = req.dep_view_offsets[i];
            }
            VkRenderPassCreateInfo2 rci{};
            rci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2;
            rci.attachmentCount = req.attachment_count;
            rci.pAttachments = atts.empty() ? nullptr : atts.data();
            rci.subpassCount = 1;
            rci.pSubpasses = &sub;
            rci.dependencyCount = req.dependency_count;
            rci.pDependencies = deps.empty() ? nullptr : deps.data();
            VkRenderPass rp = VK_NULL_HANDLE;
            if (dev->p_create_render_pass2(dev->device, &rci, nullptr, &rp) != VK_SUCCESS || rp == VK_NULL_HANDLE)
                return -1;
            auto st = std::make_shared<RenderPassState>();
            st->owner_device = req.device;
            st->device = dev->device;
            st->rp = rp;
            const u64 h = render_passes.insert(std::move(st));
            if (!h) { vkDestroyRenderPass(dev->device, rp, nullptr); return -1; }
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(h));
            return 0;
        }
        case Op::CmdClearAttachments: {
            if (in_size < sizeof(CmdClearAttachmentsReq)) return -1;
            CmdClearAttachmentsReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            if (!cs || cs->owner_device != req.device || !req.attachment_count || !req.rect_count ||
                req.attachment_count > kMaxAttachments || req.rect_count > kMaxAttachments)
                return -1;
            VkClearAttachment atts[kMaxAttachments]{};
            for (u32 i = 0; i < req.attachment_count; ++i) {
                atts[i].aspectMask = req.attachments[i].aspect_mask;
                atts[i].colorAttachment = req.attachments[i].color_attachment;
                std::memcpy(&atts[i].clearValue, req.attachments[i].clear_value, sizeof(VkClearValue));
            }
            VkClearRect rects[kMaxAttachments]{};
            for (u32 i = 0; i < req.rect_count; ++i) {
                rects[i].rect = {{req.rects[i].x, req.rects[i].y}, {req.rects[i].width, req.rects[i].height}};
                rects[i].baseArrayLayer = req.rects[i].base_array_layer;
                rects[i].layerCount = req.rects[i].layer_count;
            }
            vkCmdClearAttachments(cs->cmd, req.attachment_count, atts, req.rect_count, rects);
            return 0;
        }
        case Op::CmdClearDepthStencilImage: {
            if (in_size < sizeof(CmdClearDepthStencilImageReq)) return -1;
            CmdClearDepthStencilImageReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            auto img = images.get(req.image);
            if (!cs || !img || cs->owner_device != req.device || img->owner_device != req.device) return -1;
            VkClearDepthStencilValue v{req.depth, req.stencil};
            VkImageSubresourceRange r{req.aspect_mask, req.base_mip, req.level_count, req.base_layer, req.layer_count};
            vkCmdClearDepthStencilImage(cs->cmd, img->image, sanitize_layout(req.layout), &v, 1, &r);
            return 0;
        }
        case Op::CmdResolveImage: {
            if (in_size < sizeof(CmdResolveImageReq)) return -1;
            CmdResolveImageReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            auto src = images.get(req.src_image);
            auto dst = images.get(req.dst_image);
            if (!cs || !src || !dst || cs->owner_device != req.device ||
                src->owner_device != req.device || dst->owner_device != req.device)
                return -1;
            VkImageResolve reg{};
            reg.srcSubresource = {req.src_aspect, req.src_mip, req.src_base_layer, req.src_layer_count};
            reg.srcOffset = {req.src_x, req.src_y, req.src_z};
            reg.dstSubresource = {req.dst_aspect, req.dst_mip, req.dst_base_layer, req.dst_layer_count};
            reg.dstOffset = {req.dst_x, req.dst_y, req.dst_z};
            reg.extent = {req.width, req.height, req.depth};
            vkCmdResolveImage(cs->cmd, src->image, sanitize_layout(req.src_layout),
                              dst->image, sanitize_layout(req.dst_layout), 1, &reg);
            return 0;
        }
        case Op::CmdFillBuffer: {
            if (in_size < sizeof(CmdFillBufferReq)) return -1;
            CmdFillBufferReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            auto buf = buffers.get(req.buffer);
            if (!cs || !buf || cs->owner_device != req.device || buf->owner_device != req.device) return -1;
            vkCmdFillBuffer(cs->cmd, buf->buffer, req.offset, req.size, req.data);
            return 0;
        }
        case Op::CmdUpdateBuffer: {
            if (in_size < sizeof(CmdUpdateBufferReq)) return -1;
            CmdUpdateBufferReq req{};
            std::memcpy(&req, in, sizeof(req));
            if (sizeof(req) + req.size > in_size || req.size == 0) return -1;
            auto cs = command_buffers.get(req.cmd);
            auto buf = buffers.get(req.buffer);
            if (!cs || !buf || cs->owner_device != req.device || buf->owner_device != req.device) return -1;
            vkCmdUpdateBuffer(cs->cmd, buf->buffer, req.offset, req.size, in + sizeof(req));
            return 0;
        }
        case Op::CreateComputePipeline: {
            if (in_size < sizeof(CreateComputePipelineReq)) return -1;
            CreateComputePipelineReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto dev = devices.get(req.device);
            auto los = pipeline_layouts.get(req.layout);
            auto sh = shaders.get(req.shader);
            if (!dev || !los || !sh || los->owner_device != req.device || sh->owner_device != req.device) return -1;
            char entry[65]{};
            std::memcpy(entry, req.entry, 64);
            if (!entry[0]) std::strcpy(entry, "main");
            VkComputePipelineCreateInfo ci{};
            ci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
            ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
            ci.stage.module = sh->module;
            ci.stage.pName = entry;
            ci.layout = los->layout;
            VkPipeline pl = VK_NULL_HANDLE;
            if (vkCreateComputePipelines(dev->device, VK_NULL_HANDLE, 1, &ci, nullptr, &pl) != VK_SUCCESS || pl == VK_NULL_HANDLE)
                return -1;
            auto st = std::make_shared<PipelineState>();
            st->owner_device = req.device;
            st->device = dev->device;
            st->pipeline = pl;
            const u64 h = pipelines.insert(std::move(st));
            if (!h) { vkDestroyPipeline(dev->device, pl, nullptr); return -1; }
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(h));
            return 0;
        }
        case Op::CmdDispatch: {
            if (in_size < sizeof(CmdDispatchReq)) return -1;
            CmdDispatchReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            if (!cs || cs->owner_device != req.device) return -1;
            vkCmdDispatch(cs->cmd, req.gx, req.gy, req.gz);
            return 0;
        }
        case Op::CmdDispatchIndirect: {
            if (in_size < sizeof(CmdIndirectReq)) return -1;
            CmdIndirectReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            auto buf = buffers.get(req.buffer);
            if (!cs || !buf || cs->owner_device != req.device || buf->owner_device != req.device) return -1;
            vkCmdDispatchIndirect(cs->cmd, buf->buffer, req.offset);
            return 0;
        }
        case Op::CmdDrawIndirect: {
            if (in_size < sizeof(CmdIndirectReq)) return -1;
            CmdIndirectReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            auto buf = buffers.get(req.buffer);
            if (!cs || !buf || cs->owner_device != req.device || buf->owner_device != req.device) return -1;
            vkCmdDrawIndirect(cs->cmd, buf->buffer, req.offset, req.draw_count, req.stride);
            return 0;
        }
        case Op::CmdDrawIndexedIndirect: {
            if (in_size < sizeof(CmdIndirectReq)) return -1;
            CmdIndirectReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            auto buf = buffers.get(req.buffer);
            if (!cs || !buf || cs->owner_device != req.device || buf->owner_device != req.device) return -1;
            vkCmdDrawIndexedIndirect(cs->cmd, buf->buffer, req.offset, req.draw_count, req.stride);
            return 0;
        }
        case Op::CreateBufferView: {
            if (in_size < sizeof(CreateBufferViewReq)) return -1;
            CreateBufferViewReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto dev = devices.get(req.device);
            auto buf = buffers.get(req.buffer);
            if (!dev || !buf || buf->owner_device != req.device) return -1;
            VkBufferViewCreateInfo ci{};
            ci.sType = VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO;
            ci.buffer = buf->buffer;
            ci.format = static_cast<VkFormat>(req.format);
            ci.offset = req.offset;
            ci.range = req.range;
            VkBufferView bv = VK_NULL_HANDLE;
            if (vkCreateBufferView(dev->device, &ci, nullptr, &bv) != VK_SUCCESS || bv == VK_NULL_HANDLE) return -1;
            auto st = std::make_shared<BufferViewState>();
            st->owner_device = req.device;
            st->device = dev->device;
            st->view = bv;
            const u64 h = buffer_views.insert(std::move(st));
            if (!h) { vkDestroyBufferView(dev->device, bv, nullptr); return -1; }
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(h));
            return 0;
        }
        case Op::DestroyBufferView: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = buffer_views.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            buffer_views.erase(req.handle);
            if (st->view != VK_NULL_HANDLE) vkDestroyBufferView(st->device, st->view, nullptr);
            return 0;
        }
        case Op::CreateQueryPool: {
            if (in_size < sizeof(CreateQueryPoolReq)) return -1;
            CreateQueryPoolReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto dev = devices.get(req.device);
            if (!dev || !req.query_count) return -1;
            VkQueryPoolCreateInfo ci{};
            ci.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
            ci.queryType = static_cast<VkQueryType>(req.query_type);
            ci.queryCount = req.query_count;
            ci.pipelineStatistics = req.pipeline_statistics;
            VkQueryPool qp = VK_NULL_HANDLE;
            if (vkCreateQueryPool(dev->device, &ci, nullptr, &qp) != VK_SUCCESS || qp == VK_NULL_HANDLE) return -1;
            auto st = std::make_shared<QueryPoolState>();
            st->owner_device = req.device;
            st->device = dev->device;
            st->pool = qp;
            const u64 h = query_pools.insert(std::move(st));
            if (!h) { vkDestroyQueryPool(dev->device, qp, nullptr); return -1; }
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(h));
            return 0;
        }
        case Op::DestroyQueryPool: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = query_pools.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            query_pools.erase(req.handle);
            if (st->pool != VK_NULL_HANDLE) vkDestroyQueryPool(st->device, st->pool, nullptr);
            return 0;
        }
        case Op::GetQueryPoolResults: {
            if (in_size < sizeof(GetQueryPoolResultsReq)) return -1;
            GetQueryPoolResultsReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto qp = query_pools.get(req.pool);
            if (!qp || qp->owner_device != req.device || req.data_size + sizeof(i32) > kMaxQueryBytes) return -1;
            const u64 one = (req.flags & VK_QUERY_RESULT_64_BIT) ? 8 : 4;
            if (!req.query_count || req.stride > kMaxQueryBytes || (req.query_count - 1ull) * req.stride + one > req.data_size) return -1;
            out.resize(sizeof(i32) + req.data_size);
            const i32 res = static_cast<i32>(vkGetQueryPoolResults(
                qp->device, qp->pool, req.first_query, req.query_count, req.data_size,
                out.data() + sizeof(i32), req.stride, req.flags));
            std::memcpy(out.data(), &res, sizeof(res));
            return 0;
        }
        case Op::CmdResetQueryPool: {
            if (in_size < sizeof(CmdQueryReq)) return -1;
            CmdQueryReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            auto qp = query_pools.get(req.pool);
            if (!cs || !qp || cs->owner_device != req.device || qp->owner_device != req.device) return -1;
            vkCmdResetQueryPool(cs->cmd, qp->pool, req.first_or_query, req.count_or_flags);
            return 0;
        }
        case Op::CmdBeginQuery: {
            if (in_size < sizeof(CmdQueryReq)) return -1;
            CmdQueryReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            auto qp = query_pools.get(req.pool);
            if (!cs || !qp || cs->owner_device != req.device || qp->owner_device != req.device) return -1;
            vkCmdBeginQuery(cs->cmd, qp->pool, req.first_or_query, req.count_or_flags);
            return 0;
        }
        case Op::CmdEndQuery: {
            if (in_size < sizeof(CmdQueryReq)) return -1;
            CmdQueryReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            auto qp = query_pools.get(req.pool);
            if (!cs || !qp || cs->owner_device != req.device || qp->owner_device != req.device) return -1;
            vkCmdEndQuery(cs->cmd, qp->pool, req.first_or_query);
            return 0;
        }
        case Op::CmdWriteTimestamp: {
            if (in_size < sizeof(CmdQueryReq)) return -1;
            CmdQueryReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            auto qp = query_pools.get(req.pool);
            if (!cs || !qp || cs->owner_device != req.device || qp->owner_device != req.device) return -1;
            vkCmdWriteTimestamp(cs->cmd, static_cast<VkPipelineStageFlagBits>(req.count_or_flags), qp->pool, req.first_or_query);
            return 0;
        }
        case Op::CmdSetDynamicState: {
            if (in_size < sizeof(CmdSetDynamicStateReq)) return -1;
            CmdSetDynamicStateReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            if (!cs || cs->owner_device != req.device) return -1;
            switch (req.kind) {
            case 0: vkCmdSetLineWidth(cs->cmd, req.f[0]); break;
            case 1: vkCmdSetDepthBias(cs->cmd, req.f[0], req.f[1], req.f[2]); break;
            case 2: vkCmdSetBlendConstants(cs->cmd, req.f); break;
            case 3: vkCmdSetDepthBounds(cs->cmd, req.f[0], req.f[1]); break;
            case 4: vkCmdSetStencilCompareMask(cs->cmd, req.face, req.value); break;
            case 5: vkCmdSetStencilWriteMask(cs->cmd, req.face, req.value); break;
            case 6: vkCmdSetStencilReference(cs->cmd, req.face, req.value); break;
            default: return -1;
            }
            return 0;
        }
        case Op::ExportMemoryMap: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto dev = devices.get(req.device);
            auto mst = memories.get(req.handle);
            if (!dev || !mst || mst->owner_device != req.device) return -1;
            ExportMemoryMapReply rep{};
            if (mst->exportable && dev->p_get_memory_fd && dev->export_handle_type) {
                if (mst->export_fd < 0) {
                    VkMemoryGetFdInfoKHR gfi{VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR, nullptr, mst->memory,
                                             dev->export_handle_type};
                    int fd = -1;
                    if (dev->p_get_memory_fd(dev->device, &gfi, &fd) == VK_SUCCESS && fd >= 0) {
                        mst->export_fd = fd;
                    } else {
                        mst->exportable = false;
                    }
                }
                if (mst->export_fd >= 0) {
                    if (!mst->export_map_id) {
                        mst->export_map_id = next_mem_id++;
                        if (!mst->export_map_id) mst->export_map_id = next_mem_id++;
                        exported_maps[mst->export_map_id] = mst;
                    }
                    rep.map_id = mst->export_map_id;
                    rep.coherent = mst->coherent ? 1u : 0u;
                    rep.map_size = mst->mapped_size;
                }
            }
            out.resize(sizeof(rep));
            std::memcpy(out.data(), &rep, sizeof(rep));
            return 0;
        }
        case Op::SyncMappedMemory: {
            if (in_size < sizeof(SyncMappedMemoryReq)) return -1;
            SyncMappedMemoryReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto mst = memories.get(req.memory);
            if (!mst || mst->owner_device != req.device) return -1;
            if (!mst->coherent) {
                bool synced_dmabuf = false;
                if (mst->export_fd >= 0) {
                    dma_buf_sync s{};
                    s.flags = req.is_invalidate ? (DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ)
                                                : (DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
                    if (ioctl(mst->export_fd, DMA_BUF_IOCTL_SYNC, &s) == 0) synced_dmabuf = true;
                }
                if (!synced_dmabuf) {
                    if (!mst->mapped_ptr) {
                        (void)vkMapMemory(mst->device, mst->memory, 0, VK_WHOLE_SIZE, 0, &mst->mapped_ptr);
                    }
                    if (mst->mapped_ptr) {
                        const u64 atom = mst->non_coherent_atom ? mst->non_coherent_atom : 1ull;
                        const u64 off = (req.offset / atom) * atom;
                        VkMappedMemoryRange mr{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, mst->memory, off, VK_WHOLE_SIZE};
                        if (req.size != ~u64(0) && req.offset + req.size < mst->size) {
                            const u64 end = ((req.offset + req.size + atom - 1ull) / atom) * atom;
                            if (end < mst->size) mr.size = end - off;
                        }
                        if (req.is_invalidate) vkInvalidateMappedMemoryRanges(mst->device, 1, &mr);
                        else vkFlushMappedMemoryRanges(mst->device, 1, &mr);
                    }
                }
            }
            return 0;
        }
        case Op::CmdPushConstants: {
            if (in_size < sizeof(CmdPushConstantsReq)) return -1;
            CmdPushConstantsReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            auto lo = pipeline_layouts.get(req.layout);
            if (!cs || !lo || cs->owner_device != req.device || lo->owner_device != req.device ||
                req.size == 0 || req.size > kMaxPushConstantBytes) return -1;
            vkCmdPushConstants(cs->cmd, lo->layout, req.stage_flags, req.offset, req.size, req.data);
            return 0;
        }
        case Op::CmdPipelineBarrierEx: {
            if (in_size < sizeof(CmdPipelineBarrierExReq)) return -1;
            CmdPipelineBarrierExReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            if (!cs || cs->owner_device != req.device) return -1;
            VkMemoryBarrier mb{};
            mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
            mb.srcAccessMask = req.mem_src_access;
            mb.dstAccessMask = req.mem_dst_access;
            VkBufferMemoryBarrier bb{};
            if (req.has_buf_barrier) {
                auto buf = buffers.get(req.buffer);
                if (!buf || buf->owner_device != req.device) return -1;
                bb.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
                bb.srcAccessMask = req.buf_src_access;
                bb.dstAccessMask = req.buf_dst_access;
                bb.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                bb.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                bb.buffer = buf->buffer;
                bb.offset = req.offset;
                bb.size = req.size;
            }
            vkCmdPipelineBarrier(cs->cmd, req.src_stage, req.dst_stage, req.dep_flags,
                                 req.has_mem_barrier ? 1u : 0u, req.has_mem_barrier ? &mb : nullptr,
                                 req.has_buf_barrier ? 1u : 0u, req.has_buf_barrier ? &bb : nullptr,
                                 0, nullptr);
            return 0;
        }
        case Op::CmdClearColorImage: {
            if (in_size < sizeof(CmdClearColorImageReq)) return -1;
            CmdClearColorImageReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            auto img = images.get(req.image);
            if (!cs || !img || cs->owner_device != req.device || img->owner_device != req.device) return -1;
            VkClearColorValue cc{};
            std::memcpy(cc.float32, req.color, sizeof(cc.float32));
            VkImageSubresourceRange range{req.aspect_mask, req.base_mip, req.level_count, req.base_layer, req.layer_count};
            vkCmdClearColorImage(cs->cmd, img->image, sanitize_layout(req.layout), &cc, 1, &range);
            return 0;
        }
        case Op::CmdBlitImage: {
            if (in_size < sizeof(CmdBlitImageReq)) return -1;
            CmdBlitImageReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            auto src = images.get(req.src_image);
            auto dst = images.get(req.dst_image);
            if (!cs || !src || !dst || cs->owner_device != req.device ||
                src->owner_device != req.device || dst->owner_device != req.device) return -1;
            VkImageBlit blit{};
            blit.srcSubresource = {req.src_aspect, req.src_mip, req.src_base_layer, req.src_layer_count};
            blit.srcOffsets[0] = {req.src_off[0][0], req.src_off[0][1], req.src_off[0][2]};
            blit.srcOffsets[1] = {req.src_off[1][0], req.src_off[1][1], req.src_off[1][2]};
            blit.dstSubresource = {req.dst_aspect, req.dst_mip, req.dst_base_layer, req.dst_layer_count};
            blit.dstOffsets[0] = {req.dst_off[0][0], req.dst_off[0][1], req.dst_off[0][2]};
            blit.dstOffsets[1] = {req.dst_off[1][0], req.dst_off[1][1], req.dst_off[1][2]};
            vkCmdBlitImage(cs->cmd, src->image, sanitize_layout(req.src_layout),
                           dst->image, sanitize_layout(req.dst_layout), 1, &blit, static_cast<VkFilter>(req.filter));
            return 0;
        }
        case Op::CmdCopyImage: {
            if (in_size < sizeof(CmdCopyImageReq)) return -1;
            CmdCopyImageReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            auto src = images.get(req.src_image);
            auto dst = images.get(req.dst_image);
            if (!cs || !src || !dst || cs->owner_device != req.device ||
                src->owner_device != req.device || dst->owner_device != req.device) return -1;
            VkImageCopy cp{};
            cp.srcSubresource = {req.src_aspect, req.src_mip, req.src_base_layer, req.src_layer_count};
            cp.srcOffset = {req.src_x, req.src_y, req.src_z};
            cp.dstSubresource = {req.dst_aspect, req.dst_mip, req.dst_base_layer, req.dst_layer_count};
            cp.dstOffset = {req.dst_x, req.dst_y, req.dst_z};
            cp.extent = {req.width, req.height, req.depth};
            vkCmdCopyImage(cs->cmd, src->image, sanitize_layout(req.src_layout),
                           dst->image, sanitize_layout(req.dst_layout), 1, &cp);
            return 0;
        }
        case Op::ResetCommandBuffer: {
            if (in_size < sizeof(ResetCmdBufReq)) return -1;
            ResetCmdBufReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto cs = command_buffers.get(req.cmd);
            if (!cs || cs->owner_device != req.device) return -1;
            return vkResetCommandBuffer(cs->cmd, req.flags) == VK_SUCCESS ? 0 : -1;
        }
        default:
            return -1;
        }
    }

    bool on_map_memory(u32 flags, u64 size, u32& out_id, int& out_fd) override {
        if (flags != 0) {
            if (auto it = present_maps.find(flags); it != present_maps.end() && it->second &&
                it->second->present_fd >= 0 && size == it->second->present_mem_size) {
                int fd = dup(it->second->present_fd);
                if (fd < 0) return false;
                out_id = flags;
                out_fd = fd;
                return true;
            }
            if (auto it = exported_maps.find(flags); it != exported_maps.end() && it->second &&
                it->second->export_fd >= 0 && size == it->second->mapped_size) {
                int fd = dup(it->second->export_fd);
                if (fd < 0) return false;
                out_id = flags;
                out_fd = fd;
                return true;
            }
            return false;
        }
        if (!size || size > kMaxMemoryMapBytes || (size & 0xFFFull) != 0) return false;
        int fd = static_cast<int>(syscall(SYS_memfd_create, "pntvk-mem", MFD_CLOEXEC));
        if (fd < 0) return false;
        if (ftruncate(fd, static_cast<off_t>(size)) != 0) {
            ::close(fd);
            return false;
        }
        out_id = next_mem_id++;
        if (!out_id) out_id = next_mem_id++;
        out_fd = fd;
        return true;
    }

    bool on_command(const Command& hdr, const u8* payload, u32 size) override {
        if (hdr.op == Op::Ping && size >= sizeof(SerialCmd)) {
            SerialCmd cmd{};
            std::memcpy(&cmd, payload, sizeof(cmd));
            if (header) {
                __atomic_store_n(&header->completed, cmd.serial, __ATOMIC_RELEASE);
                if (__atomic_load_n(&header->waiting, __ATOMIC_ACQUIRE) != 0) wake_all(&header->completed);
            }
            return true;
        }
        return true;
    }
};

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "--probe") == 0) {
        VulkanDaemon daemon;
        return daemon.init(true) ? 0 : 1;
    }
    if (argc > 1 && std::strcmp(argv[1], "--triangle") == 0) {
        VulkanDaemon daemon;
        if (!daemon.init(false) || daemon.physical_handles.empty()) return 1;
        auto first = daemon.physicals.get(daemon.physical_handles[0]);
        return first && run_triangle_test(first->device) ? 0 : 1;
    }

    const size_t map_size = static_cast<size_t>(kHeaderBytes) + kRingSize;
    void* map = mmap(nullptr, map_size, PROT_READ | PROT_WRITE, MAP_SHARED, kRingFd, 0);
    if (map == MAP_FAILED) return 1;

    auto* header = reinterpret_cast<Header*>(map);
    VulkanDaemon daemon;
    daemon.header = header;
    header->version = kProtocolVersion;
    if (!daemon.init(false)) {
        __atomic_store_n(&header->lost, 1u, __ATOMIC_RELEASE);
        wake_all(&header->ready);
        munmap(map, map_size);
        return 1;
    }
    header->api_version = daemon.api_version;
    header->max_physical_devices = static_cast<u32>(daemon.physical_handles.size());
    __atomic_store_n(&header->ready, 1u, __ATOMIC_RELEASE);
    wake_all(&header->ready);

    RingView ring{reinterpret_cast<u8*>(map) + kHeaderBytes, kRingSize, &header->head, &header->tail};
    for (;;) {
        const int cr = serve_control_once(kSocketFd, daemon);
        if (cr < 0) break;
        const DispatchStatus rs = serve_ring_once(*header, ring, daemon, 64);
        if (rs == DispatchStatus::Malformed || rs == DispatchStatus::HandlerError) break;
        if (cr == 0 && rs == DispatchStatus::Empty) {
            pollfd p{kSocketFd, POLLIN, 0};
            (void)poll(&p, 1, 2);
            if (p.revents & (POLLHUP | POLLERR | POLLNVAL)) break;
        }
    }

    __atomic_store_n(&header->lost, 1u, __ATOMIC_RELEASE);
    wake_all(&header->completed);
    munmap(map, map_size);
    return 0;
}
