// Windows Vulkan ICD (pntvk.dll / pntvk64.dll) for PocketNT.
// Exports the standard Vulkan loader ICD entry points and forwards Phase 1 discovery calls over
// D3DKMTEscape ("PNVK") -> kernel/src/win32k/vulkan.cpp -> Android pntvk daemon.
//
// Clean-room self-contained ABI definitions: no external Vulkan SDK headers required.
#include <windows.h>

#ifndef VKAPI_CALL
#define VKAPI_CALL WINAPI
#endif

#include <algorithm>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "../common/protocol.hpp"
#include "../common/vk_protocol.hpp"
#include "icd_client.hpp"

namespace {

bool vk_diag_enabled() {
    static const bool v = []() {
        char buf[8]{};
        DWORD n = GetEnvironmentVariableA("POCKETNT_VK_DIAG", buf, sizeof(buf));
        return n > 0 && buf[0] && buf[0] != '0';
    }();
    return v;
}

void vk_diag_once(const std::string& key, const char* fmt, ...) {
    if (!vk_diag_enabled()) return;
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
    std::fprintf(stderr, "[icd-diag] %s\n", msg);
    std::fflush(stderr);
}

// Minimal standard Vulkan C ABI constants & types (Phase 1 discovery surface).
using VkResult = int32_t;
using VkFlags = uint32_t;
using VkBool32 = uint32_t;
using VkDeviceSize = uint64_t;
using VkInstance = void*;
using VkPhysicalDevice = void*;
using PFN_vkVoidFunction = void (*)();

constexpr VkResult VK_SUCCESS = 0;
constexpr VkResult VK_TIMEOUT = 2;
constexpr VkResult VK_INCOMPLETE = 5;
constexpr VkResult VK_ERROR_OUT_OF_HOST_MEMORY = -1;
constexpr VkResult VK_ERROR_INITIALIZATION_FAILED = -3;
constexpr VkResult VK_ERROR_DEVICE_LOST = -4;
constexpr VkResult VK_ERROR_MEMORY_MAP_FAILED = -5;
constexpr VkResult VK_ERROR_EXTENSION_NOT_PRESENT = -7;
constexpr VkResult VK_ERROR_FEATURE_NOT_PRESENT = -8;
constexpr VkResult VK_ERROR_OUT_OF_DATE_KHR = -1000001004;

constexpr uint32_t kIcdMagic = 0x01CDC0DEu;
constexpr uint32_t kSupportedIcdVersion = 5;

struct KmtEscape {  // D3DKMT_ESCAPE
    UINT adapter, device, type, flags;
    void* data;
    UINT size, context;
};

using D3DKMTEscapeFn = LONG(WINAPI*)(const KmtEscape*);

struct DispatchableObject {
    uintptr_t loader_magic = kIcdMagic;
    uint64_t remote_handle = 0;
    uint64_t owner_device = 0;  // owning logical device handle (for command buffers)
    DispatchableObject* queue = nullptr;  // of a device, once it is asked for
    std::vector<DispatchableObject*> physicals;  // of an instance
};

struct VkExtensionProperties {
    char extensionName[256];
    uint32_t specVersion;
};

struct VkExtent3D {
    uint32_t width, height, depth;
};

struct VkQueueFamilyProperties {
    VkFlags queueFlags;
    uint32_t queueCount;
    uint32_t timestampValidBits;
    VkExtent3D minImageTransferGranularity;
};

struct VkMemoryType {
    VkFlags propertyFlags;
    uint32_t heapIndex;
};

struct VkMemoryHeap {
    VkDeviceSize size;
    VkFlags flags;
};

struct VkPhysicalDeviceMemoryProperties {
    uint32_t memoryTypeCount;
    VkMemoryType memoryTypes[32];
    uint32_t memoryHeapCount;
    VkMemoryHeap memoryHeaps[16];
};
static_assert(sizeof(VkPhysicalDeviceMemoryProperties) == 520);

struct VkPhysicalDeviceFeatures {
    VkBool32 fields[55];
};
static_assert(sizeof(VkPhysicalDeviceFeatures) == 220);

// Exact Khronos Vulkan 1.0 VkPhysicalDeviceLimits ABI layout (504 bytes).
struct VkPhysicalDeviceLimits {
    uint32_t maxImageDimension1D;                 // +0
    uint32_t maxImageDimension2D;                 // +4
    uint32_t maxImageDimension3D;                 // +8
    uint32_t maxImageDimensionCube;               // +12
    uint32_t maxImageArrayLayers;                 // +16
    uint32_t maxTexelBufferElements;              // +20
    uint32_t maxUniformBufferRange;               // +24
    uint32_t maxStorageBufferRange;               // +28
    uint32_t maxPushConstantsSize;                // +32
    uint32_t maxMemoryAllocationCount;            // +36
    uint32_t maxSamplerAllocationCount;           // +40
    uint32_t pad_pre_granularity;                 // +44 (align 8)
    VkDeviceSize bufferImageGranularity;          // +48
    VkDeviceSize sparseAddressSpaceSize;          // +56
    uint32_t maxBoundDescriptorSets;              // +64
    uint32_t pad_mid[63];                         // +68 .. +319
    VkDeviceSize minUniformBufferOffsetAlignment; // +320
    VkDeviceSize minStorageBufferOffsetAlignment; // +328
    uint32_t pad_tail[42];                        // +336 .. +503
};
static_assert(sizeof(VkPhysicalDeviceLimits) == 504);
static_assert(offsetof(VkPhysicalDeviceLimits, maxImageDimension2D) == 4);
static_assert(offsetof(VkPhysicalDeviceLimits, maxPushConstantsSize) == 32);
static_assert(offsetof(VkPhysicalDeviceLimits, maxBoundDescriptorSets) == 64);
static_assert(offsetof(VkPhysicalDeviceLimits, minUniformBufferOffsetAlignment) == 320);
static_assert(offsetof(VkPhysicalDeviceLimits, minStorageBufferOffsetAlignment) == 328);

struct VkPhysicalDeviceProperties {
    uint32_t apiVersion;
    uint32_t driverVersion;
    uint32_t vendorID;
    uint32_t deviceID;
    uint32_t deviceType;
    char deviceName[256];
    uint8_t pipelineCacheUUID[16];
    VkPhysicalDeviceLimits limits;
    uint8_t sparseProperties[20];
};
static_assert(sizeof(VkPhysicalDeviceProperties) == 824);
static_assert(offsetof(VkPhysicalDeviceProperties, deviceName) == 20);
static_assert(offsetof(VkPhysicalDeviceProperties, limits) == 296);

D3DKMTEscapeFn g_escape_fn = nullptr;
SRWLOCK g_lock = SRWLOCK_INIT;
pntvk::IcdClient* g_client = nullptr;
std::mutex g_wsi_mu;
std::unordered_map<uint64_t, HWND> g_surfaces;
struct GuestSwapchain {
    HWND hwnd = nullptr;
    uint64_t pixels_addr = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t format = 0;
};
std::unordered_map<uint64_t, GuestSwapchain> g_swapchains;
std::mutex g_mem_mu;
std::unordered_map<uint64_t, VkDeviceSize> g_mem_sizes;
uint64_t g_next_cache_id = 1;

struct VkIcdSurfaceWin32Abi {
    uint32_t platform;  // VK_ICD_WSI_PLATFORM_WIN32 == 2
    HINSTANCE hinstance;
    HWND hwnd;
};

HWND hwnd_of_surface(uint64_t surface) {
    if (!surface) return nullptr;
    {
        std::lock_guard lk(g_wsi_mu);
        auto it = g_surfaces.find(surface);
        if (it != g_surfaces.end()) return it->second;
    }
    if (surface >= 0x10000ull && (surface & (alignof(void*) - 1)) == 0) {
        const auto* s = reinterpret_cast<const VkIcdSurfaceWin32Abi*>(static_cast<uintptr_t>(surface));
        if (s->platform == 2u) return s->hwnd;
    }
    return nullptr;
}

pntvk::i32 invoke_escape(pntvk::Escape& e) {
    if (!g_escape_fn) return -1;
    KmtEscape k{gpu::kGpuAdapter, 0, 0, 0, &e, sizeof(e), 0};
    return static_cast<pntvk::i32>(g_escape_fn(&k));
}

pntvk::IcdClient* get_client() {
    AcquireSRWLockExclusive(&g_lock);
    if (!g_client) {
        if (!g_escape_fn) {
            HMODULE gdi = GetModuleHandleW(L"gdi32.dll");
            if (!gdi) gdi = LoadLibraryW(L"gdi32.dll");
            if (gdi) g_escape_fn = reinterpret_cast<D3DKMTEscapeFn>(reinterpret_cast<void*>(GetProcAddress(gdi, "D3DKMTEscape")));
        }
        if (g_escape_fn) {
            auto* c = new pntvk::IcdClient(invoke_escape);
            if (c->connect()) g_client = c;
            else delete c;
        }
    }
    pntvk::IcdClient* out = g_client;
    ReleaseSRWLockExclusive(&g_lock);
    return out;
}

uint64_t handle_of(VkPhysicalDevice pd) {
    return pd ? reinterpret_cast<DispatchableObject*>(pd)->remote_handle : 0;
}

VkResult VKAPI_CALL pnt_vkEnumerateInstanceVersion(uint32_t* pApiVersion) {
    if (!pApiVersion) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) {
        *pApiVersion = (1u << 22);  // Vulkan 1.0 fallback when daemon is unavailable
        return VK_SUCCESS;
    }
    pntvk::u32 ver = 0;
    if (!c->get_instance_version(ver)) return VK_ERROR_DEVICE_LOST;
    *pApiVersion = ver;
    return VK_SUCCESS;
}

VkResult VKAPI_CALL pnt_vkEnumerateInstanceExtensionProperties(const char* pLayerName, uint32_t* pCount,
                                                               VkExtensionProperties* pProps) {
    if (pLayerName) return VK_ERROR_EXTENSION_NOT_PRESENT;
    if (!pCount) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) {
        *pCount = 0;
        return VK_SUCCESS;
    }
    std::vector<pntvk::ExtensionPropertyPayload> exts;
    if (!c->enumerate_instance_extensions(exts)) return VK_ERROR_DEVICE_LOST;
    if (!pProps) {
        *pCount = static_cast<uint32_t>(exts.size());
        return VK_SUCCESS;
    }
    const uint32_t copy = std::min<uint32_t>(*pCount, static_cast<uint32_t>(exts.size()));
    for (uint32_t i = 0; i < copy; ++i) {
        std::memset(&pProps[i], 0, sizeof(VkExtensionProperties));
        std::strncpy(pProps[i].extensionName, exts[i].name, sizeof(pProps[i].extensionName) - 1);
        pProps[i].specVersion = exts[i].spec_version;
    }
    *pCount = copy;
    return copy < exts.size() ? VK_INCOMPLETE : VK_SUCCESS;
}

struct VkInstanceCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    const void* pApplicationInfo;
    uint32_t enabledLayerCount;
    const char* const* ppEnabledLayerNames;
    uint32_t enabledExtensionCount;
    const char* const* ppEnabledExtensionNames;
};

VkResult VKAPI_CALL pnt_vkCreateInstance(const VkInstanceCreateInfoAbi* pCreateInfo, const void*, VkInstance* pInstance) {
    if (!pInstance) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_INITIALIZATION_FAILED;
    if (pCreateInfo && pCreateInfo->enabledExtensionCount && pCreateInfo->ppEnabledExtensionNames) {
        std::vector<pntvk::ExtensionPropertyPayload> avail;
        if (!c->enumerate_instance_extensions(avail)) return VK_ERROR_INITIALIZATION_FAILED;
        for (uint32_t i = 0; i < pCreateInfo->enabledExtensionCount; ++i) {
            const char* req_ext = pCreateInfo->ppEnabledExtensionNames[i];
            if (!req_ext || !req_ext[0]) continue;
            // The Khronos Windows loader may forward loader-handled extensions to ICDs.
            if (std::strcmp(req_ext, "VK_EXT_debug_report") == 0 ||
                std::strcmp(req_ext, "VK_EXT_debug_utils") == 0 ||
                std::strcmp(req_ext, "VK_KHR_portability_enumeration") == 0) {
                continue;
            }
            bool ok = false;
            for (const auto& e : avail) {
                if (std::strcmp(e.name, req_ext) == 0) { ok = true; break; }
            }
            if (!ok) return VK_ERROR_EXTENSION_NOT_PRESENT;
        }
    }
    auto* inst = new DispatchableObject{};
    inst->remote_handle = 1;
    *pInstance = inst;
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkDestroyInstance(VkInstance instance, const void*) {
    if (!instance) return;
    auto* inst = reinterpret_cast<DispatchableObject*>(instance);
    for (DispatchableObject* pd : inst->physicals) delete pd;
    delete inst;
}

VkResult VKAPI_CALL pnt_vkEnumeratePhysicalDevices(VkInstance instance, uint32_t* pCount, VkPhysicalDevice* pDevices) {
    if (!pCount) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    std::vector<pntvk::u64> handles;
    if (!c->enumerate_physical_devices(handles)) return VK_ERROR_DEVICE_LOST;

    auto* inst = reinterpret_cast<DispatchableObject*>(instance);
    AcquireSRWLockExclusive(&g_lock);
    static std::vector<DispatchableObject*> s_fallback_physicals;
    auto& phys = inst ? inst->physicals : s_fallback_physicals;
    if (phys.size() < handles.size()) phys.resize(handles.size(), nullptr);
    for (size_t i = 0; i < handles.size(); ++i) {
        if (!phys[i]) phys[i] = new DispatchableObject{};
        phys[i]->remote_handle = handles[i];
    }
    const uint32_t total = static_cast<uint32_t>(handles.size());
    if (!pDevices) {
        *pCount = total;
        ReleaseSRWLockExclusive(&g_lock);
        return VK_SUCCESS;
    }
    const uint32_t copy = std::min<uint32_t>(*pCount, total);
    for (uint32_t i = 0; i < copy; ++i) pDevices[i] = phys[i];
    *pCount = copy;
    ReleaseSRWLockExclusive(&g_lock);
    return copy < total ? VK_INCOMPLETE : VK_SUCCESS;
}

void VKAPI_CALL pnt_vkGetPhysicalDeviceProperties(VkPhysicalDevice pd, VkPhysicalDeviceProperties* pProps) {
    if (!pProps) return;
    std::memset(pProps, 0, sizeof(*pProps));
    pntvk::IcdClient* c = get_client();
    if (!c) return;
    pntvk::PhysicalDevicePropsPayload p{};
    if (!c->get_physical_device_properties(handle_of(pd), p)) return;
    pProps->apiVersion = p.api_version;
    pProps->driverVersion = p.driver_version;
    pProps->vendorID = p.vendor_id;
    pProps->deviceID = p.device_id;
    pProps->deviceType = p.device_type;
    std::strncpy(pProps->deviceName, p.device_name, sizeof(pProps->deviceName) - 1);
    std::memcpy(pProps->pipelineCacheUUID, p.pipeline_cache_uuid, sizeof(pProps->pipelineCacheUUID));
    static_assert(sizeof(pProps->limits) == sizeof(p.limits));
    std::memcpy(&pProps->limits, p.limits, sizeof(pProps->limits));
}

void VKAPI_CALL pnt_vkGetPhysicalDeviceFeatures(VkPhysicalDevice pd, VkPhysicalDeviceFeatures* pFeatures) {
    if (!pFeatures) return;
    std::memset(pFeatures, 0, sizeof(*pFeatures));
    pntvk::IcdClient* c = get_client();
    if (!c) return;
    pntvk::PhysicalDeviceFeaturesPayload p{};
    if (!c->get_physical_device_features(handle_of(pd), p)) return;
    for (uint32_t i = 0; i < 55; ++i) pFeatures->fields[i] = (p.bitmask_lo & (1ull << i)) ? 1u : 0u;
}

void VKAPI_CALL pnt_vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice pd, VkPhysicalDeviceMemoryProperties* pMem) {
    if (!pMem) return;
    std::memset(pMem, 0, sizeof(*pMem));
    pntvk::IcdClient* c = get_client();
    if (!c) return;
    pntvk::MemoryPropertiesPayload p{};
    if (!c->get_physical_device_memory_properties(handle_of(pd), p)) return;
    pMem->memoryTypeCount = std::min<uint32_t>(p.memory_type_count, 32u);
    pMem->memoryHeapCount = std::min<uint32_t>(p.memory_heap_count, 16u);
    for (uint32_t i = 0; i < pMem->memoryTypeCount; ++i) {
        pMem->memoryTypes[i].propertyFlags = p.memory_types[i].property_flags;
        pMem->memoryTypes[i].heapIndex = p.memory_types[i].heap_index;
    }
    for (uint32_t i = 0; i < pMem->memoryHeapCount; ++i) {
        pMem->memoryHeaps[i].size = p.memory_heaps[i].size;
        pMem->memoryHeaps[i].flags = p.memory_heaps[i].flags;
    }
}

void VKAPI_CALL pnt_vkGetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice pd, uint32_t* pCount,
                                                             VkQueueFamilyProperties* pProps) {
    if (!pCount) return;
    pntvk::IcdClient* c = get_client();
    if (!c) {
        *pCount = 0;
        return;
    }
    std::vector<pntvk::QueueFamilyPropsPayload> qf;
    if (!c->get_physical_device_queue_families(handle_of(pd), qf)) {
        *pCount = 0;
        return;
    }
    if (!pProps) {
        *pCount = static_cast<uint32_t>(qf.size());
        return;
    }
    const uint32_t copy = std::min<uint32_t>(*pCount, static_cast<uint32_t>(qf.size()));
    for (uint32_t i = 0; i < copy; ++i) {
        pProps[i].queueFlags = qf[i].queue_flags;
        pProps[i].queueCount = qf[i].queue_count;
        pProps[i].timestampValidBits = qf[i].timestamp_valid_bits;
        pProps[i].minImageTransferGranularity = {
            qf[i].min_image_transfer_granularity[0],
            qf[i].min_image_transfer_granularity[1],
            qf[i].min_image_transfer_granularity[2],
        };
    }
    *pCount = copy;
}

struct VkBaseOutStructureAbi {
    uint32_t sType;
    VkBaseOutStructureAbi* pNext;
};
struct VkBaseInStructureAbi {
    uint32_t sType;
    const VkBaseInStructureAbi* pNext;
};
struct VkPhysicalDeviceDynamicRenderingFeaturesAbi {
    uint32_t sType;
    void* pNext;
    VkBool32 dynamicRendering;
};
struct VkPhysicalDeviceTimelineSemaphoreFeaturesAbi {
    uint32_t sType;
    void* pNext;
    VkBool32 timelineSemaphore;
};
struct VkPhysicalDeviceBufferDeviceAddressFeaturesAbi {
    uint32_t sType;
    void* pNext;
    VkBool32 bufferDeviceAddress;
    VkBool32 bufferDeviceAddressCaptureReplay;
    VkBool32 bufferDeviceAddressMultiDevice;
};
struct VkPhysicalDeviceSeparateDepthStencilLayoutsFeaturesAbi {
    uint32_t sType;
    void* pNext;
    VkBool32 separateDepthStencilLayouts;
};
struct VkPhysicalDeviceScalarBlockLayoutFeaturesAbi {
    uint32_t sType;
    void* pNext;
    VkBool32 scalarBlockLayout;
};
struct VkPhysicalDeviceDepthStencilResolvePropertiesAbi {
    uint32_t sType;
    void* pNext;
    VkFlags supportedDepthResolveModes;
    VkFlags supportedStencilResolveModes;
    VkBool32 independentResolveNone;
    VkBool32 independentResolve;
};
struct VkAttachmentDescription2Abi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    uint32_t format;
    uint32_t samples;
    uint32_t loadOp;
    uint32_t storeOp;
    uint32_t stencilLoadOp;
    uint32_t stencilStoreOp;
    uint32_t initialLayout;
    uint32_t finalLayout;
};
struct VkAttachmentReference2Abi {
    uint32_t sType;
    const void* pNext;
    uint32_t attachment;
    uint32_t layout;
    VkFlags aspectMask;
};
struct VkSubpassDescriptionDepthStencilResolveAbi {
    uint32_t sType;
    const void* pNext;
    uint32_t depthResolveMode;
    uint32_t stencilResolveMode;
    const VkAttachmentReference2Abi* pDepthStencilResolveAttachment;
};
struct VkSubpassDescription2Abi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    uint32_t pipelineBindPoint;
    uint32_t viewMask;
    uint32_t inputAttachmentCount;
    const VkAttachmentReference2Abi* pInputAttachments;
    uint32_t colorAttachmentCount;
    const VkAttachmentReference2Abi* pColorAttachments;
    const VkAttachmentReference2Abi* pResolveAttachments;
    const VkAttachmentReference2Abi* pDepthStencilAttachment;
    uint32_t preserveAttachmentCount;
    const uint32_t* pPreserveAttachments;
};
struct VkSubpassDependency2Abi {
    uint32_t sType;
    const void* pNext;
    uint32_t srcSubpass;
    uint32_t dstSubpass;
    VkFlags srcStageMask;
    VkFlags dstStageMask;
    VkFlags srcAccessMask;
    VkFlags dstAccessMask;
    VkFlags dependencyFlags;
    int32_t viewOffset;
};
struct VkRenderPassCreateInfo2Abi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    uint32_t attachmentCount;
    const VkAttachmentDescription2Abi* pAttachments;
    uint32_t subpassCount;
    const VkSubpassDescription2Abi* pSubpasses;
    uint32_t dependencyCount;
    const VkSubpassDependency2Abi* pDependencies;
    uint32_t correlatedViewMaskCount;
    const uint32_t* pCorrelatedViewMasks;
};
struct VkSubpassBeginInfoAbi {
    uint32_t sType;
    const void* pNext;
    uint32_t contents;
};
struct VkPhysicalDeviceVulkan12FeaturesAbi {
    uint32_t sType;
    void* pNext;
    VkBool32 fields[47];  // [35]=separateDepthStencilLayouts, [37]=timelineSemaphore, [38..40]=bufferDeviceAddress*
};
struct VkPhysicalDeviceVulkan13FeaturesAbi {
    uint32_t sType;
    void* pNext;
    VkBool32 fields[15];  // [12]=dynamicRendering
};
struct VkPhysicalDeviceTimelineSemaphorePropertiesAbi {
    uint32_t sType;
    void* pNext;
    uint64_t maxTimelineSemaphoreValueDifference;
};
struct VkPhysicalDeviceDriverPropertiesAbi {
    uint32_t sType;
    void* pNext;
    uint32_t driverID;
    char driverName[256];
    char driverInfo[256];
    uint8_t conformanceVersion[4];
};
struct VkMemoryAllocateFlagsInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    uint32_t deviceMask;
};
struct VkBufferDeviceAddressInfoAbi {
    uint32_t sType;
    const void* pNext;
    uint64_t buffer;
};
struct VkSemaphoreCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
};
struct VkSemaphoreTypeCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    uint32_t semaphoreType;
    uint64_t initialValue;
};
struct VkTimelineSemaphoreSubmitInfoAbi {
    uint32_t sType;
    const void* pNext;
    uint32_t waitSemaphoreValueCount;
    const uint64_t* pWaitSemaphoreValues;
    uint32_t signalSemaphoreValueCount;
    const uint64_t* pSignalSemaphoreValues;
};
struct VkSemaphoreWaitInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    uint32_t semaphoreCount;
    const uint64_t* pSemaphores;
    const uint64_t* pValues;
};
struct VkSemaphoreSignalInfoAbi {
    uint32_t sType;
    const void* pNext;
    uint64_t semaphore;
    uint64_t value;
};
struct VkPipelineRenderingCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    uint32_t viewMask;
    uint32_t colorAttachmentCount;
    const uint32_t* pColorAttachmentFormats;
    uint32_t depthAttachmentFormat;
    uint32_t stencilAttachmentFormat;
};

struct VkDeviceQueueCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    uint32_t queueFamilyIndex;
    uint32_t queueCount;
    const float* pQueuePriorities;
};

struct VkDeviceCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    uint32_t queueCreateInfoCount;
    const VkDeviceQueueCreateInfoAbi* pQueueCreateInfos;
    uint32_t enabledLayerCount;
    const char* const* ppEnabledLayerNames;
    uint32_t enabledExtensionCount;
    const char* const* ppEnabledExtensionNames;
    const VkPhysicalDeviceFeatures* pEnabledFeatures;
};

VkResult VKAPI_CALL pnt_vkCreateDevice(VkPhysicalDevice pd, const VkDeviceCreateInfoAbi* pCreateInfo, const void*, VkInstance* pDevice) {
    if (!pDevice) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    pntvk::u64 pd_handle = handle_of(pd);
    pntvk::u64 dev_handle = 0;
    if (pCreateInfo) {
        pntvk::CreateDeviceExReq req{};
        req.physical_device = pd_handle;
        req.queue_family_index = (pCreateInfo->queueCreateInfoCount && pCreateInfo->pQueueCreateInfos)
                                     ? pCreateInfo->pQueueCreateInfos[0].queueFamilyIndex
                                     : 0u;
        if (pCreateInfo->pEnabledFeatures) {
            req.has_features = 1;
            for (uint32_t i = 0; i < 55; ++i) {
                if (pCreateInfo->pEnabledFeatures->fields[i]) req.features_lo |= (1ull << i);
            }
        }
        for (const auto* node = reinterpret_cast<const VkBaseInStructureAbi*>(pCreateInfo->pNext); node; node = node->pNext) {
            switch (node->sType) {
            case 1000059000u: {  // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2
                struct F2In { uint32_t sType; const void* pNext; VkPhysicalDeviceFeatures features; };
                const auto* f2 = reinterpret_cast<const F2In*>(node);
                req.has_features = 1;
                for (uint32_t i = 0; i < 55; ++i) {
                    if (f2->features.fields[i]) req.features_lo |= (1ull << i);
                }
                break;
            }
            case 1000044003u: {  // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES
                const auto* dr = reinterpret_cast<const VkPhysicalDeviceDynamicRenderingFeaturesAbi*>(node);
                if (dr->dynamicRendering) req.ext_features_mask |= pntvk::kExtFeatDynamicRendering;
                break;
            }
            case 1000207000u: {  // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES
                const auto* ts = reinterpret_cast<const VkPhysicalDeviceTimelineSemaphoreFeaturesAbi*>(node);
                if (ts->timelineSemaphore) req.ext_features_mask |= pntvk::kExtFeatTimelineSemaphore;
                break;
            }
            case 1000257000u: {  // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES
                const auto* bda = reinterpret_cast<const VkPhysicalDeviceBufferDeviceAddressFeaturesAbi*>(node);
                if (bda->bufferDeviceAddress) req.ext_features_mask |= pntvk::kExtFeatBufferDeviceAddress;
                if (bda->bufferDeviceAddressCaptureReplay) req.ext_features_mask |= pntvk::kExtFeatBufferDeviceAddressCaptureReplay;
                if (bda->bufferDeviceAddressMultiDevice) req.ext_features_mask |= pntvk::kExtFeatBufferDeviceAddressMultiDevice;
                break;
            }
            case 1000241000u: {  // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SEPARATE_DEPTH_STENCIL_LAYOUTS_FEATURES
                const auto* sd = reinterpret_cast<const VkPhysicalDeviceSeparateDepthStencilLayoutsFeaturesAbi*>(node);
                if (sd->separateDepthStencilLayouts) req.ext_features_mask |= pntvk::kExtFeatSeparateDepthStencilLayouts;
                break;
            }
            case 1000221000u: {  // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SCALAR_BLOCK_LAYOUT_FEATURES
                const auto* sbl = reinterpret_cast<const VkPhysicalDeviceScalarBlockLayoutFeaturesAbi*>(node);
                if (sbl->scalarBlockLayout) req.ext_features_mask |= pntvk::kExtFeatScalarBlockLayout;
                break;
            }
            case 51u: {  // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES
                const auto* v12 = reinterpret_cast<const VkPhysicalDeviceVulkan12FeaturesAbi*>(node);
                if (v12->fields[31]) req.ext_features_mask |= pntvk::kExtFeatScalarBlockLayout;
                if (v12->fields[35]) req.ext_features_mask |= pntvk::kExtFeatSeparateDepthStencilLayouts;
                if (v12->fields[37]) req.ext_features_mask |= pntvk::kExtFeatTimelineSemaphore;
                if (v12->fields[38]) req.ext_features_mask |= pntvk::kExtFeatBufferDeviceAddress;
                if (v12->fields[39]) req.ext_features_mask |= pntvk::kExtFeatBufferDeviceAddressCaptureReplay;
                if (v12->fields[40]) req.ext_features_mask |= pntvk::kExtFeatBufferDeviceAddressMultiDevice;
                break;
            }
            case 53u: {  // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES
                const auto* v13 = reinterpret_cast<const VkPhysicalDeviceVulkan13FeaturesAbi*>(node);
                if (v13->fields[12]) req.ext_features_mask |= pntvk::kExtFeatDynamicRendering;
                break;
            }
            default:
                break;
            }
        }
        if (pCreateInfo->enabledExtensionCount && pCreateInfo->ppEnabledExtensionNames) {
            std::vector<pntvk::ExtensionPropertyPayload> avail_exts;
            if (!c->enumerate_device_extensions(pd_handle, avail_exts)) return VK_ERROR_DEVICE_LOST;
            for (uint32_t i = 0; i < pCreateInfo->enabledExtensionCount; ++i) {
                const char* req_ext = pCreateInfo->ppEnabledExtensionNames[i];
                if (!req_ext || !req_ext[0]) continue;
                bool found = false;
                for (const auto& e : avail_exts) {
                    if (std::strcmp(e.name, req_ext) == 0) { found = true; break; }
                }
                if (!found) return VK_ERROR_EXTENSION_NOT_PRESENT;
            }
            if (pCreateInfo->enabledExtensionCount > pntvk::kMaxDeviceExts) return VK_ERROR_EXTENSION_NOT_PRESENT;
            const uint32_t n = pCreateInfo->enabledExtensionCount;
            req.ext_count = n;
            for (uint32_t i = 0; i < n; ++i) {
                if (pCreateInfo->ppEnabledExtensionNames[i]) {
                    std::strncpy(req.exts[i], pCreateInfo->ppEnabledExtensionNames[i], sizeof(req.exts[i]) - 1);
                }
            }
        }
        if (req.has_features) {
            pntvk::PhysicalDeviceFeaturesPayload avail_feats{};
            if (!c->get_physical_device_features(pd_handle, avail_feats)) return VK_ERROR_DEVICE_LOST;
            if ((req.features_lo & ~avail_feats.bitmask_lo) != 0) return VK_ERROR_FEATURE_NOT_PRESENT;
        }
        if (req.ext_features_mask) {
            pntvk::ExtendedFeaturesPayload ef{};
            if (!c->get_physical_device_extended_features(pd_handle, ef)) return VK_ERROR_DEVICE_LOST;
            if (((req.ext_features_mask & pntvk::kExtFeatDynamicRendering) && !ef.dynamic_rendering) ||
                ((req.ext_features_mask & pntvk::kExtFeatTimelineSemaphore) && !ef.timeline_semaphore) ||
                ((req.ext_features_mask & pntvk::kExtFeatBufferDeviceAddress) && !ef.buffer_device_address) ||
                ((req.ext_features_mask & pntvk::kExtFeatBufferDeviceAddressCaptureReplay) && !ef.buffer_device_address_capture_replay) ||
                ((req.ext_features_mask & pntvk::kExtFeatBufferDeviceAddressMultiDevice) && !ef.buffer_device_address_multi_device) ||
                ((req.ext_features_mask & pntvk::kExtFeatSeparateDepthStencilLayouts) && !ef.separate_depth_stencil_layouts) ||
                ((req.ext_features_mask & pntvk::kExtFeatScalarBlockLayout) && !ef.scalar_block_layout)) {
                return VK_ERROR_FEATURE_NOT_PRESENT;
            }
        }
        if (!c->create_device_ex(req, dev_handle) || !dev_handle) return VK_ERROR_INITIALIZATION_FAILED;
    } else {
        pntvk::u32 written = 0;
        if (!c->query(pntvk::Op::CreateDevice, &pd_handle, sizeof(pd_handle), &dev_handle, sizeof(dev_handle), &written) ||
            written != sizeof(dev_handle) || !dev_handle) {
            return VK_ERROR_INITIALIZATION_FAILED;
        }
    }
    auto* dev = new DispatchableObject{};
    dev->remote_handle = dev_handle;
    *pDevice = dev;
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkDestroyDevice(VkInstance device, const void*) {
    if (!device) return;
    auto* obj = reinterpret_cast<DispatchableObject*>(device);
    if (pntvk::IcdClient* c = get_client()) {
        pntvk::u64 dh = obj->remote_handle;
        (void)c->query(pntvk::Op::DestroyDevice, &dh, sizeof(dh), nullptr, 0, nullptr);
    }
    delete obj->queue;
    delete obj;
}

struct VkShaderModuleCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    size_t codeSize;
    const uint32_t* pCode;
};

struct VkBufferCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    VkDeviceSize size;
    VkFlags usage;
    uint32_t sharingMode;
    uint32_t queueFamilyIndexCount;
    const uint32_t* pQueueFamilyIndices;
};

struct VkMemoryAllocateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkDeviceSize allocationSize;
    uint32_t memoryTypeIndex;
};

struct VkMemoryRequirementsAbi {
    VkDeviceSize size;
    VkDeviceSize alignment;
    uint32_t memoryTypeBits;
};

VkResult VKAPI_CALL pnt_vkCreateShaderModule(VkInstance device, const VkShaderModuleCreateInfoAbi* pCreateInfo,
                                             const void*, uint64_t* pShaderModule) {
    if (!device || !pCreateInfo || !pShaderModule || !pCreateInfo->pCode) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::u64 handle = 0;
    if (!c->create_shader_module(dev->remote_handle, pCreateInfo->pCode, static_cast<pntvk::u32>(pCreateInfo->codeSize), handle)) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    *pShaderModule = handle;
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkDestroyShaderModule(VkInstance device, uint64_t shaderModule, const void*) {
    if (!device || !shaderModule) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* dev = reinterpret_cast<DispatchableObject*>(device);
        (void)c->destroy_shader_module(dev->remote_handle, shaderModule);
    }
}

VkResult VKAPI_CALL pnt_vkCreateBuffer(VkInstance device, const VkBufferCreateInfoAbi* pCreateInfo,
                                       const void*, uint64_t* pBuffer) {
    if (!device || !pCreateInfo || !pBuffer) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::u64 handle = 0;
    if (!c->create_buffer(dev->remote_handle, pCreateInfo->size, pCreateInfo->usage, pCreateInfo->sharingMode, handle)) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    *pBuffer = handle;
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkDestroyBuffer(VkInstance device, uint64_t buffer, const void*) {
    if (!device || !buffer) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* dev = reinterpret_cast<DispatchableObject*>(device);
        (void)c->destroy_buffer(dev->remote_handle, buffer);
    }
}

void VKAPI_CALL pnt_vkGetBufferMemoryRequirements(VkInstance device, uint64_t buffer,
                                                  VkMemoryRequirementsAbi* pMemoryRequirements) {
    if (!device || !buffer || !pMemoryRequirements) return;
    std::memset(pMemoryRequirements, 0, sizeof(*pMemoryRequirements));
    pntvk::IcdClient* c = get_client();
    if (!c) return;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::MemoryRequirementsPayload req{};
    if (c->get_buffer_memory_requirements(dev->remote_handle, buffer, req)) {
        pMemoryRequirements->size = req.size;
        pMemoryRequirements->alignment = req.alignment;
        pMemoryRequirements->memoryTypeBits = req.memory_type_bits;
    }
}

VkResult VKAPI_CALL pnt_vkAllocateMemory(VkInstance device, const VkMemoryAllocateInfoAbi* pAllocateInfo,
                                         const void*, uint64_t* pMemory) {
    if (!device || !pAllocateInfo || !pMemory) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    uint32_t alloc_flags = 0;
    for (const auto* node = reinterpret_cast<const VkBaseInStructureAbi*>(pAllocateInfo->pNext); node; node = node->pNext) {
        if (node->sType == 1000060000u) {  // VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO
            alloc_flags = reinterpret_cast<const VkMemoryAllocateFlagsInfoAbi*>(node)->flags;
        }
    }
    pntvk::u64 handle = 0;
    if (!c->allocate_memory(dev->remote_handle, pAllocateInfo->allocationSize, pAllocateInfo->memoryTypeIndex, alloc_flags, handle)) {
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    {
        std::lock_guard lk(g_mem_mu);
        g_mem_sizes[handle] = pAllocateInfo->allocationSize;
    }
    *pMemory = handle;
    return VK_SUCCESS;
}

struct MappedRegion {
    uint64_t device = 0;
    uint64_t offset = 0;
    bool is_direct = false;
    bool coherent = true;
    uint64_t direct_base = 0;
    uint64_t direct_size = 0;
    std::vector<uint8_t> shadow;
    std::vector<uint8_t> synced;
};

struct DirtySpan {
    uint64_t device = 0;
    uint64_t memory = 0;
    uint64_t offset = 0;
    std::vector<uint8_t> data;
};

void collect_dirty_spans_range(uint64_t mem_h, MappedRegion& mr, size_t range_begin, size_t range_end,
                               std::vector<DirtySpan>& out) {
    const size_t total = mr.shadow.size();
    if (!total || mr.synced.size() != total) return;
    const size_t lo = std::min(range_begin, total);
    const size_t hi = std::min(range_end, total);
    if (lo >= hi) return;
    const uint8_t* s = mr.shadow.data();
    uint8_t* y = mr.synced.data();
    constexpr size_t kStep = 64;
    size_t pos = lo;
    while (pos < hi) {
        const size_t n = std::min<size_t>(kStep, hi - pos);
        if (std::memcmp(s + pos, y + pos, n) == 0) {
            pos += n;
            continue;
        }
        const size_t start = pos;
        pos += n;
        while (pos < hi) {
            const size_t m = std::min<size_t>(kStep, hi - pos);
            if (std::memcmp(s + pos, y + pos, m) == 0) break;
            pos += m;
        }
        const size_t len = pos - start;
        std::memcpy(y + start, s + start, len);
        DirtySpan sp{};
        sp.device = mr.device;
        sp.memory = mem_h;
        sp.offset = mr.offset + start;
        sp.data.assign(s + start, s + start + len);
        out.push_back(std::move(sp));
    }
}

void collect_dirty_spans(uint64_t mem_h, MappedRegion& mr, std::vector<DirtySpan>& out) {
    collect_dirty_spans_range(mem_h, mr, 0, mr.shadow.size(), out);
}

std::mutex g_maps_mu;
std::unordered_map<uint64_t, MappedRegion> g_maps;

void VKAPI_CALL pnt_vkFreeMemory(VkInstance device, uint64_t memory, const void*) {
    if (!device || !memory) return;
    uint64_t direct_base = 0;
    {
        std::lock_guard lk(g_maps_mu);
        auto it = g_maps.find(memory);
        if (it != g_maps.end()) {
            if (it->second.is_direct) direct_base = it->second.direct_base;
            g_maps.erase(it);
        }
    }
    if (direct_base) UnmapViewOfFile(reinterpret_cast<void*>(static_cast<uintptr_t>(direct_base)));
    {
        std::lock_guard lk(g_mem_mu);
        g_mem_sizes.erase(memory);
    }
    if (pntvk::IcdClient* c = get_client()) {
        auto* dev = reinterpret_cast<DispatchableObject*>(device);
        (void)c->free_memory(dev->remote_handle, memory);
    }
}

VkResult VKAPI_CALL pnt_vkBindBufferMemory(VkInstance device, uint64_t buffer, uint64_t memory, VkDeviceSize offset) {
    if (!device || !buffer || !memory) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    return c->bind_buffer_memory(dev->remote_handle, buffer, memory, offset) ? VK_SUCCESS : VK_ERROR_INITIALIZATION_FAILED;
}

struct VkExtent3DAbi { uint32_t width, height, depth; };
struct VkImageCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    uint32_t imageType;
    uint32_t format;
    VkExtent3DAbi extent;
    uint32_t mipLevels;
    uint32_t arrayLayers;
    uint32_t samples;
    uint32_t tiling;
    VkFlags usage;
    uint32_t sharingMode;
    uint32_t queueFamilyIndexCount;
    const uint32_t* pQueueFamilyIndices;
    uint32_t initialLayout;
};

struct VkComponentMappingAbi { uint32_t r, g, b, a; };
struct VkImageSubresourceRangeAbi {
    VkFlags aspectMask;
    uint32_t baseMipLevel;
    uint32_t levelCount;
    uint32_t baseArrayLayer;
    uint32_t layerCount;
};
struct VkImageViewCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    uint64_t image;
    uint32_t viewType;
    uint32_t format;
    VkComponentMappingAbi components;
    VkImageSubresourceRangeAbi subresourceRange;
};

struct VkFenceCreateInfoAbi { uint32_t sType; const void* pNext; VkFlags flags; };
struct VkCommandPoolCreateInfoAbi { uint32_t sType; const void* pNext; VkFlags flags; uint32_t queueFamilyIndex; };

VkResult VKAPI_CALL pnt_vkCreateImage(VkInstance device, const VkImageCreateInfoAbi* ci, const void*, uint64_t* pImage) {
    if (!device || !ci || !pImage) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::CreateImageReq req{dev->remote_handle, ci->imageType, ci->format, ci->extent.width, ci->extent.height,
                             ci->extent.depth, ci->mipLevels, ci->arrayLayers, ci->samples, ci->tiling, ci->usage,
                             ci->sharingMode, ci->initialLayout, ci->flags, 0};
    pntvk::u64 handle = 0;
    if (ci->pNext) {
        const auto* n = reinterpret_cast<const VkBaseInStructureAbi*>(ci->pNext);
        vk_diag_once("img_pnext_" + std::to_string(n->sType), "vkCreateImage pNext sType=%u fmt=%u flags=0x%x", n->sType, ci->format, ci->flags);
    }
    if (!c->create_image(req, handle)) {
        vk_diag_once("img_fail_" + std::to_string(ci->format), "vkCreateImage FAILED fmt=%u %ux%ux%u usage=0x%x flags=0x%x",
                     ci->format, ci->extent.width, ci->extent.height, ci->extent.depth, ci->usage, ci->flags);
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    *pImage = handle;
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkDestroyImage(VkInstance device, uint64_t image, const void*) {
    if (!device || !image) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* dev = reinterpret_cast<DispatchableObject*>(device);
        (void)c->destroy_image(dev->remote_handle, image);
    }
}

void VKAPI_CALL pnt_vkGetImageMemoryRequirements(VkInstance device, uint64_t image, VkMemoryRequirementsAbi* mr) {
    if (!device || !image || !mr) return;
    std::memset(mr, 0, sizeof(*mr));
    pntvk::IcdClient* c = get_client();
    if (!c) return;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::MemoryRequirementsPayload req{};
    if (c->get_image_memory_requirements(dev->remote_handle, image, req)) {
        mr->size = req.size;
        mr->alignment = req.alignment;
        mr->memoryTypeBits = req.memory_type_bits;
    }
}

VkResult VKAPI_CALL pnt_vkBindImageMemory(VkInstance device, uint64_t image, uint64_t memory, VkDeviceSize offset) {
    if (!device || !image || !memory) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    return c->bind_image_memory(dev->remote_handle, image, memory, offset) ? VK_SUCCESS : VK_ERROR_INITIALIZATION_FAILED;
}

VkResult VKAPI_CALL pnt_vkCreateImageView(VkInstance device, const VkImageViewCreateInfoAbi* ci, const void*, uint64_t* pView) {
    if (!device || !ci || !pView) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::CreateImageViewReq req{dev->remote_handle, ci->image, ci->viewType, ci->format,
                                 ci->subresourceRange.aspectMask, ci->subresourceRange.baseMipLevel,
                                 ci->subresourceRange.levelCount, ci->subresourceRange.baseArrayLayer,
                                 ci->subresourceRange.layerCount,
                                 {static_cast<pntvk::u8>(ci->components.r), static_cast<pntvk::u8>(ci->components.g),
                                  static_cast<pntvk::u8>(ci->components.b), static_cast<pntvk::u8>(ci->components.a)}};
    if (ci->components.r || ci->components.g || ci->components.b || ci->components.a) {
        char k[64];
        std::snprintf(k, sizeof(k), "iv_swz_%u_%u_%u_%u_%u", ci->format, ci->components.r, ci->components.g, ci->components.b, ci->components.a);
        vk_diag_once(k, "vkCreateImageView swizzle=(%u,%u,%u,%u) fmt=%u viewType=%u aspect=0x%x flags=0x%x",
                     ci->components.r, ci->components.g, ci->components.b, ci->components.a,
                     ci->format, ci->viewType, ci->subresourceRange.aspectMask, ci->flags);
    }
    if (ci->pNext) {
        const auto* n = reinterpret_cast<const VkBaseInStructureAbi*>(ci->pNext);
        vk_diag_once("iv_pnext_" + std::to_string(n->sType), "vkCreateImageView pNext sType=%u fmt=%u", n->sType, ci->format);
    }
    pntvk::u64 handle = 0;
    if (!c->create_image_view(req, handle)) {
        vk_diag_once("iv_fail_" + std::to_string(ci->format), "vkCreateImageView FAILED fmt=%u viewType=%u", ci->format, ci->viewType);
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    *pView = handle;
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkDestroyImageView(VkInstance device, uint64_t view, const void*) {
    if (!device || !view) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* dev = reinterpret_cast<DispatchableObject*>(device);
        (void)c->destroy_image_view(dev->remote_handle, view);
    }
}

VkResult VKAPI_CALL pnt_vkCreateFence(VkInstance device, const VkFenceCreateInfoAbi* ci, const void*, uint64_t* pFence) {
    if (!device || !ci || !pFence) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::u64 handle = 0;
    if (!c->create_fence(dev->remote_handle, ci->flags, handle)) return VK_ERROR_INITIALIZATION_FAILED;
    *pFence = handle;
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkDestroyFence(VkInstance device, uint64_t fence, const void*) {
    if (!device || !fence) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* dev = reinterpret_cast<DispatchableObject*>(device);
        (void)c->destroy_fence(dev->remote_handle, fence);
    }
}

VkResult VKAPI_CALL pnt_vkGetFenceStatus(VkInstance device, uint64_t fence) {
    if (!device || !fence) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::i32 res = VK_ERROR_DEVICE_LOST;
    return c->get_fence_status(dev->remote_handle, fence, res) ? res : VK_ERROR_DEVICE_LOST;
}

// The daemon answers one question at a time, for all threads, and is given up after 10 seconds. So it never waits long: another
// thread can submit what a fence is waiting for.
VkResult VKAPI_CALL pnt_vkWaitForFences(VkInstance device, uint32_t fenceCount, const uint64_t* pFences,
                                        VkBool32 waitAll, uint64_t timeout) {
    if (!device || !fenceCount || !pFences) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    constexpr uint64_t kSlice = 5'000'000;
    const ULONGLONG start = GetTickCount64();
    for (;;) {
        const uint64_t gone = (GetTickCount64() - start) * 1'000'000;
        uint64_t slice = gone < timeout ? std::min(timeout - gone, kSlice) : 0;
        const bool last = !slice;
        uint32_t signaled = 0;
        for (uint32_t i = 0; i < fenceCount; ++i) {
            pntvk::i32 res = VK_ERROR_DEVICE_LOST;
            if (!c->wait_for_fence(dev->remote_handle, pFences[i], slice, res)) return VK_ERROR_DEVICE_LOST;
            if (res == VK_SUCCESS) {
                if (!waitAll) return VK_SUCCESS;
                ++signaled;
            } else if (res == VK_TIMEOUT) {
                slice = 0;  // one wait each round
            } else {
                return res;
            }
        }
        if (signaled == fenceCount) return VK_SUCCESS;
        if (last) return VK_TIMEOUT;
    }
}

VkResult VKAPI_CALL pnt_vkResetFences(VkInstance device, uint32_t fenceCount, const uint64_t* pFences) {
    if (!device || !fenceCount || !pFences) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    for (uint32_t i = 0; i < fenceCount; ++i) {
        if (!c->reset_fence(dev->remote_handle, pFences[i])) return VK_ERROR_INITIALIZATION_FAILED;
    }
    return VK_SUCCESS;
}

VkResult VKAPI_CALL pnt_vkCreateSemaphore(VkInstance device, const VkSemaphoreCreateInfoAbi* pCreateInfo, const void*, uint64_t* pSemaphore) {
    if (!device || !pSemaphore) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    uint32_t sem_type = 0;
    uint64_t init_val = 0;
    if (pCreateInfo) {
        for (const auto* node = reinterpret_cast<const VkBaseInStructureAbi*>(pCreateInfo->pNext); node; node = node->pNext) {
            if (node->sType == 1000207002u) {  // VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO
                const auto* st = reinterpret_cast<const VkSemaphoreTypeCreateInfoAbi*>(node);
                sem_type = st->semaphoreType;
                init_val = st->initialValue;
                break;
            }
        }
    }
    pntvk::u64 handle = 0;
    if (sem_type != 0) {
        pntvk::CreateSemaphoreExReq req{dev->remote_handle, sem_type, 0, init_val};
        if (!c->create_semaphore_ex(req, handle)) return VK_ERROR_INITIALIZATION_FAILED;
    } else {
        if (!c->create_semaphore(dev->remote_handle, handle)) return VK_ERROR_INITIALIZATION_FAILED;
    }
    *pSemaphore = handle;
    return VK_SUCCESS;
}

VkResult VKAPI_CALL pnt_vkSignalSemaphore(VkInstance device, const VkSemaphoreSignalInfoAbi* pSignalInfo) {
    if (!device || !pSignalInfo || !pSignalInfo->semaphore) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::SignalSemaphoreReq req{dev->remote_handle, pSignalInfo->semaphore, pSignalInfo->value};
    pntvk::i32 res = VK_ERROR_DEVICE_LOST;
    return c->signal_semaphore(req, res) ? res : VK_ERROR_DEVICE_LOST;
}

VkResult VKAPI_CALL pnt_vkWaitSemaphores(VkInstance device, const VkSemaphoreWaitInfoAbi* pWaitInfo, uint64_t timeout) {
    if (!device || !pWaitInfo || !pWaitInfo->semaphoreCount || !pWaitInfo->pSemaphores || !pWaitInfo->pValues)
        return VK_ERROR_INITIALIZATION_FAILED;
    if (pWaitInfo->semaphoreCount > pntvk::kMaxSubmitSems) return VK_ERROR_FEATURE_NOT_PRESENT;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::WaitSemaphoresReq req{};
    req.device = dev->remote_handle;
    req.flags = pWaitInfo->flags;
    req.count = pWaitInfo->semaphoreCount;
    for (uint32_t i = 0; i < req.count; ++i) {
        req.semaphores[i] = pWaitInfo->pSemaphores[i];
        req.values[i] = pWaitInfo->pValues[i];
    }
    constexpr uint64_t kSlice = 5'000'000;
    const ULONGLONG start = GetTickCount64();
    for (;;) {
        const uint64_t gone = (GetTickCount64() - start) * 1'000'000;
        const uint64_t slice = gone < timeout ? std::min(timeout - gone, kSlice) : 0;
        const bool last = (slice == 0) || (gone >= timeout);
        req.timeout_ns = slice;
        pntvk::i32 res = VK_ERROR_DEVICE_LOST;
        if (!c->wait_semaphores(req, res)) return VK_ERROR_DEVICE_LOST;
        if (res != VK_TIMEOUT || last) return res;
    }
}

VkResult VKAPI_CALL pnt_vkGetSemaphoreCounterValue(VkInstance device, uint64_t semaphore, uint64_t* pValue) {
    if (!device || !semaphore || !pValue) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::GetSemaphoreCounterReply rep{};
    if (!c->get_semaphore_counter_value(dev->remote_handle, semaphore, rep)) return VK_ERROR_DEVICE_LOST;
    if (rep.vk_result == VK_SUCCESS) *pValue = rep.value;
    return rep.vk_result;
}

uint64_t VKAPI_CALL pnt_vkGetBufferDeviceAddress(VkInstance device, const VkBufferDeviceAddressInfoAbi* pInfo) {
    if (!device || !pInfo || !pInfo->buffer) return 0;
    pntvk::IcdClient* c = get_client();
    if (!c) return 0;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::u64 addr = 0;
    return c->get_buffer_device_address(dev->remote_handle, pInfo->buffer, addr) ? addr : 0;
}

void VKAPI_CALL pnt_vkDestroySemaphore(VkInstance device, uint64_t semaphore, const void*) {
    if (!device || !semaphore) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* dev = reinterpret_cast<DispatchableObject*>(device);
        (void)c->destroy_semaphore(dev->remote_handle, semaphore);
    }
}

VkResult VKAPI_CALL pnt_vkCreateCommandPool(VkInstance device, const VkCommandPoolCreateInfoAbi* ci, const void*, uint64_t* pPool) {
    if (!device || !ci || !pPool) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::u64 handle = 0;
    if (!c->create_command_pool(dev->remote_handle, ci->queueFamilyIndex, ci->flags, handle)) return VK_ERROR_INITIALIZATION_FAILED;
    *pPool = handle;
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkDestroyCommandPool(VkInstance device, uint64_t pool, const void*) {
    if (!device || !pool) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* dev = reinterpret_cast<DispatchableObject*>(device);
        (void)c->destroy_command_pool(dev->remote_handle, pool);
    }
}

VkResult VKAPI_CALL pnt_vkResetCommandPool(VkInstance device, uint64_t pool, VkFlags flags) {
    if (!device || !pool) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    return c->reset_command_pool(dev->remote_handle, pool, flags) ? VK_SUCCESS : VK_ERROR_INITIALIZATION_FAILED;
}

VkResult VKAPI_CALL pnt_vkDeviceWaitIdle(VkInstance device) {
    if (!device) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    return c->device_wait_idle(dev->remote_handle) ? VK_SUCCESS : VK_ERROR_DEVICE_LOST;
}

// A device has one queue here, which goes by the device's handle.
void VKAPI_CALL pnt_vkGetDeviceQueue(VkInstance device, uint32_t, uint32_t, VkInstance* pQueue) {
    if (!pQueue) return;
    *pQueue = nullptr;
    if (!device) return;
    static std::mutex mu;
    std::lock_guard lk(mu);
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    if (!dev->queue) {
        dev->queue = new DispatchableObject{};
        dev->queue->remote_handle = dev->remote_handle;
    }
    *pQueue = dev->queue;
}

VkResult VKAPI_CALL pnt_vkQueueWaitIdle(VkInstance device) {
    if (!device) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    return c->queue_wait_idle(dev->remote_handle) ? VK_SUCCESS : VK_ERROR_DEVICE_LOST;
}

struct VkAttachmentDescriptionAbi {
    VkFlags flags;
    uint32_t format;
    uint32_t samples;
    uint32_t loadOp;
    uint32_t storeOp;
    uint32_t stencilLoadOp;
    uint32_t stencilStoreOp;
    uint32_t initialLayout;
    uint32_t finalLayout;
};
struct VkAttachmentReferenceAbi { uint32_t attachment, layout; };
struct VkSubpassDescriptionAbi {
    VkFlags flags;
    uint32_t pipelineBindPoint;
    uint32_t inputAttachmentCount;
    const VkAttachmentReferenceAbi* pInputAttachments;
    uint32_t colorAttachmentCount;
    const VkAttachmentReferenceAbi* pColorAttachments;
    const VkAttachmentReferenceAbi* pResolveAttachments;
    const VkAttachmentReferenceAbi* pDepthStencilAttachment;
    uint32_t preserveAttachmentCount;
    const uint32_t* pPreserveAttachments;
};
struct VkSubpassDependencyAbi {
    uint32_t srcSubpass, dstSubpass;
    VkFlags srcStageMask, dstStageMask, srcAccessMask, dstAccessMask, dependencyFlags;
};
struct VkRenderPassCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    uint32_t attachmentCount;
    const VkAttachmentDescriptionAbi* pAttachments;
    uint32_t subpassCount;
    const VkSubpassDescriptionAbi* pSubpasses;
    uint32_t dependencyCount;
    const VkSubpassDependencyAbi* pDependencies;
};
struct VkPushConstantRangeAbi {
    VkFlags stageFlags;
    uint32_t offset;
    uint32_t size;
};
struct VkPipelineLayoutCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    uint32_t setLayoutCount;
    const uint64_t* pSetLayouts;
    uint32_t pushConstantRangeCount;
    const VkPushConstantRangeAbi* pPushConstantRanges;
};
struct VkVertexInputBindingDescriptionAbi {
    uint32_t binding;
    uint32_t stride;
    uint32_t inputRate;
};
struct VkVertexInputAttributeDescriptionAbi {
    uint32_t location;
    uint32_t binding;
    uint32_t format;
    uint32_t offset;
};
struct VkPipelineShaderStageCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    uint32_t stage;
    uint64_t module;
    const char* pName;
    const void* pSpecializationInfo;
};
struct VkPipelineVertexInputStateCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    uint32_t vertexBindingDescriptionCount;
    const VkVertexInputBindingDescriptionAbi* pVertexBindingDescriptions;
    uint32_t vertexAttributeDescriptionCount;
    const VkVertexInputAttributeDescriptionAbi* pVertexAttributeDescriptions;
};
struct VkPipelineInputAssemblyStateCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    uint32_t topology;
    VkBool32 primitiveRestartEnable;
};
struct VkViewportAbi { float x, y, width, height, minDepth, maxDepth; };
struct VkOffset2DAbi { int32_t x, y; };
struct VkExtent2DAbi { uint32_t width, height; };
struct VkRect2DAbi { VkOffset2DAbi offset; VkExtent2DAbi extent; };
struct VkPipelineViewportStateCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    uint32_t viewportCount;
    const VkViewportAbi* pViewports;
    uint32_t scissorCount;
    const VkRect2DAbi* pScissors;
};
struct VkPipelineRasterizationStateCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    VkBool32 depthClampEnable;
    VkBool32 rasterizerDiscardEnable;
    uint32_t polygonMode;
    VkFlags cullMode;
    uint32_t frontFace;
    VkBool32 depthBiasEnable;
    float depthBiasConstantFactor;
    float depthBiasClamp;
    float depthBiasSlopeFactor;
    float lineWidth;
};
struct VkPipelineMultisampleStateCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    uint32_t rasterizationSamples;
    VkBool32 sampleShadingEnable;
    float minSampleShading;
    const uint32_t* pSampleMask;
    VkBool32 alphaToCoverageEnable, alphaToOneEnable;
};
struct VkStencilOpStateAbi {
    uint32_t failOp, passOp, depthFailOp, compareOp, compareMask, writeMask, reference;
};
struct VkPipelineDepthStencilStateCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    VkBool32 depthTestEnable;
    VkBool32 depthWriteEnable;
    uint32_t depthCompareOp;
    VkBool32 depthBoundsTestEnable;
    VkBool32 stencilTestEnable;
    VkStencilOpStateAbi front;
    VkStencilOpStateAbi back;
    float minDepthBounds;
    float maxDepthBounds;
};
struct VkPipelineDynamicStateCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    uint32_t dynamicStateCount;
    const uint32_t* pDynamicStates;
};
struct VkPipelineColorBlendAttachmentStateAbi { VkBool32 blendEnable; uint32_t factors[6]; VkFlags colorWriteMask; };
struct VkPipelineColorBlendStateCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    VkBool32 logicOpEnable;
    uint32_t logicOp;
    uint32_t attachmentCount;
    const VkPipelineColorBlendAttachmentStateAbi* pAttachments;
    float blendConstants[4];
};
struct VkGraphicsPipelineCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    uint32_t stageCount;
    const VkPipelineShaderStageCreateInfoAbi* pStages;
    const VkPipelineVertexInputStateCreateInfoAbi* pVertexInputState;
    const VkPipelineInputAssemblyStateCreateInfoAbi* pInputAssemblyState;
    const void* pTessellationState;
    const VkPipelineViewportStateCreateInfoAbi* pViewportState;
    const VkPipelineRasterizationStateCreateInfoAbi* pRasterizationState;
    const VkPipelineMultisampleStateCreateInfoAbi* pMultisampleState;
    const VkPipelineDepthStencilStateCreateInfoAbi* pDepthStencilState;
    const VkPipelineColorBlendStateCreateInfoAbi* pColorBlendState;
    const VkPipelineDynamicStateCreateInfoAbi* pDynamicState;
    uint64_t layout;
    uint64_t renderPass;
    uint32_t subpass;
    uint64_t basePipelineHandle;
    int32_t basePipelineIndex;
};
struct VkCommandBufferAllocateInfoAbi { uint32_t sType; const void* pNext; uint64_t commandPool; uint32_t level; uint32_t commandBufferCount; };
struct VkCommandBufferBeginInfoAbi { uint32_t sType; const void* pNext; VkFlags flags; const void* pInheritanceInfo; };
struct VkClearValueAbi { float color[4]; };
struct VkRenderPassBeginInfoAbi {
    uint32_t sType;
    const void* pNext;
    uint64_t renderPass;
    uint64_t framebuffer;
    VkRect2DAbi renderArea;
    uint32_t clearValueCount;
    const VkClearValueAbi* pClearValues;
};
struct VkFramebufferCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    uint64_t renderPass;
    uint32_t attachmentCount;
    const uint64_t* pAttachments;
    uint32_t width;
    uint32_t height;
    uint32_t layers;
};
struct VkSubmitInfoAbi {
    uint32_t sType;
    const void* pNext;
    uint32_t waitSemaphoreCount;
    const uint64_t* pWaitSemaphores;
    const VkFlags* pWaitDstStageMask;
    uint32_t commandBufferCount;
    VkInstance const* pCommandBuffers;
    uint32_t signalSemaphoreCount;
    const uint64_t* pSignalSemaphores;
};

VkResult VKAPI_CALL pnt_vkCreateRenderPass(VkInstance device, const VkRenderPassCreateInfoAbi* ci, const void*, uint64_t* pRp) {
    if (!device || !ci || !pRp || !ci->pSubpasses || ci->subpassCount != 1) {
        vk_diag_once("rp_fail_sub", "vkCreateRenderPass REJECTED subpassCount=%u", ci ? ci->subpassCount : 0u);
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    if (ci->attachmentCount > pntvk::kMaxAttachments || ci->dependencyCount > pntvk::kMaxSubpassDeps) {
        vk_diag_once("rp_fail_lim", "vkCreateRenderPass REJECTED att=%u dep=%u", ci->attachmentCount, ci->dependencyCount);
        return VK_ERROR_FEATURE_NOT_PRESENT;
    }
    const VkSubpassDescriptionAbi& sub = ci->pSubpasses[0];
    if (sub.colorAttachmentCount > pntvk::kMaxAttachments) return VK_ERROR_FEATURE_NOT_PRESENT;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::CreateRenderPassExReq req{};
    req.device = dev->remote_handle;
    req.attachment_count = ci->attachmentCount;
    req.color_ref_count = sub.colorAttachmentCount;
    req.has_depth_ref = sub.pDepthStencilAttachment ? 1u : 0u;
    req.dependency_count = ci->dependencyCount;
    for (uint32_t i = 0; i < ci->attachmentCount; ++i) {
        const auto& a = ci->pAttachments[i];
        req.attachments[i] = {a.flags, a.format, a.samples, a.loadOp, a.storeOp, a.stencilLoadOp, a.stencilStoreOp,
                              a.initialLayout, a.finalLayout};
    }
    for (uint32_t i = 0; i < sub.colorAttachmentCount; ++i) {
        req.color_refs[i] = {sub.pColorAttachments[i].attachment, sub.pColorAttachments[i].layout};
    }
    if (sub.pDepthStencilAttachment) {
        req.depth_ref = {sub.pDepthStencilAttachment->attachment, sub.pDepthStencilAttachment->layout};
    }
    for (uint32_t i = 0; i < ci->dependencyCount; ++i) {
        const auto& d = ci->pDependencies[i];
        req.dependencies[i] = {d.srcSubpass, d.dstSubpass, d.srcStageMask, d.dstStageMask,
                               d.srcAccessMask, d.dstAccessMask, d.dependencyFlags};
    }
    pntvk::u64 h = 0;
    if (!c->create_render_pass_ex(req, h)) return VK_ERROR_INITIALIZATION_FAILED;
    *pRp = h;
    return VK_SUCCESS;
}

VkResult VKAPI_CALL pnt_vkCreateRenderPass2(VkInstance device, const VkRenderPassCreateInfo2Abi* ci, const void*, uint64_t* pRp) {
    if (!device || !ci || !pRp || !ci->pSubpasses || ci->subpassCount != 1) {
        vk_diag_once("rp2_fail_sub", "vkCreateRenderPass2 REJECTED subpassCount=%u", ci ? ci->subpassCount : 0u);
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    if (ci->attachmentCount > pntvk::kMaxAttachments || ci->dependencyCount > pntvk::kMaxSubpassDeps) {
        vk_diag_once("rp2_fail_lim", "vkCreateRenderPass2 REJECTED att=%u dep=%u", ci->attachmentCount, ci->dependencyCount);
        return VK_ERROR_FEATURE_NOT_PRESENT;
    }
    const auto& sub = ci->pSubpasses[0];
    if (sub.colorAttachmentCount > pntvk::kMaxAttachments) return VK_ERROR_FEATURE_NOT_PRESENT;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::CreateRenderPass2Req req{};
    req.device = dev->remote_handle;
    req.attachment_count = ci->attachmentCount;
    req.color_ref_count = sub.colorAttachmentCount;
    req.has_depth_ref = sub.pDepthStencilAttachment ? 1u : 0u;
    req.has_resolve_refs = (sub.pResolveAttachments && sub.colorAttachmentCount) ? 1u : 0u;
    req.dependency_count = ci->dependencyCount;
    req.view_mask = sub.viewMask;
    req.ds_resolve_attachment = ~0u;
    for (uint32_t i = 0; i < ci->attachmentCount; ++i) {
        const auto& a = ci->pAttachments[i];
        req.attachments[i] = {a.flags, a.format, a.samples, a.loadOp, a.storeOp, a.stencilLoadOp, a.stencilStoreOp,
                              a.initialLayout, a.finalLayout};
    }
    for (uint32_t i = 0; i < sub.colorAttachmentCount; ++i) {
        req.color_refs[i] = {sub.pColorAttachments[i].attachment, sub.pColorAttachments[i].layout};
        if (sub.pResolveAttachments) {
            req.resolve_refs[i] = {sub.pResolveAttachments[i].attachment, sub.pResolveAttachments[i].layout};
        }
    }
    if (sub.pDepthStencilAttachment) {
        req.depth_ref = {sub.pDepthStencilAttachment->attachment, sub.pDepthStencilAttachment->layout};
        req.depth_aspect = sub.pDepthStencilAttachment->aspectMask;
    }
    for (const auto* node = reinterpret_cast<const VkBaseInStructureAbi*>(sub.pNext); node; node = node->pNext) {
        if (node->sType == 1000199001u) {  // VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_DEPTH_STENCIL_RESOLVE
            const auto* ds = reinterpret_cast<const VkSubpassDescriptionDepthStencilResolveAbi*>(node);
            req.has_ds_resolve = 1;
            req.depth_resolve_mode = ds->depthResolveMode;
            req.stencil_resolve_mode = ds->stencilResolveMode;
            if (ds->pDepthStencilResolveAttachment) {
                req.ds_resolve_attachment = ds->pDepthStencilResolveAttachment->attachment;
                req.ds_resolve_layout = ds->pDepthStencilResolveAttachment->layout;
                req.ds_resolve_aspect = ds->pDepthStencilResolveAttachment->aspectMask;
            }
            break;
        }
    }
    for (uint32_t i = 0; i < ci->dependencyCount; ++i) {
        const auto& d = ci->pDependencies[i];
        req.dependencies[i] = {d.srcSubpass, d.dstSubpass, d.srcStageMask, d.dstStageMask,
                               d.srcAccessMask, d.dstAccessMask, d.dependencyFlags};
        req.dep_view_offsets[i] = d.viewOffset;
    }
    pntvk::u64 h = 0;
    if (!c->create_render_pass2(req, h)) return VK_ERROR_INITIALIZATION_FAILED;
    *pRp = h;
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkDestroyRenderPass(VkInstance device, uint64_t rp, const void*) {
    if (!device || !rp) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* dev = reinterpret_cast<DispatchableObject*>(device);
        (void)c->destroy_render_pass(dev->remote_handle, rp);
    }
}

VkResult VKAPI_CALL pnt_vkCreateFramebuffer(VkInstance device, const VkFramebufferCreateInfoAbi* ci, const void*, uint64_t* pFb) {
    if (!device || !ci || !pFb) return VK_ERROR_INITIALIZATION_FAILED;
    if (ci->attachmentCount > pntvk::kMaxAttachments || (ci->attachmentCount && !ci->pAttachments))
        return VK_ERROR_FEATURE_NOT_PRESENT;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::CreateFramebufferExReq req{};
    req.device = dev->remote_handle;
    req.render_pass = ci->renderPass;
    req.width = ci->width;
    req.height = ci->height;
    req.layers = ci->layers ? ci->layers : 1u;
    req.attachment_count = ci->attachmentCount;
    for (uint32_t i = 0; i < ci->attachmentCount; ++i) req.attachments[i] = ci->pAttachments[i];
    pntvk::u64 h = 0;
    if (!c->create_framebuffer_ex(req, h)) return VK_ERROR_INITIALIZATION_FAILED;
    *pFb = h;
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkDestroyFramebuffer(VkInstance device, uint64_t fb, const void*) {
    if (!device || !fb) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* dev = reinterpret_cast<DispatchableObject*>(device);
        (void)c->destroy_framebuffer(dev->remote_handle, fb);
    }
}

VkResult VKAPI_CALL pnt_vkCreatePipelineLayout(VkInstance device, const VkPipelineLayoutCreateInfoAbi* ci, const void*, uint64_t* pLayout) {
    if (!device || !ci || !pLayout) return VK_ERROR_INITIALIZATION_FAILED;
    if (ci->setLayoutCount > pntvk::kMaxPipelineDescriptorSetLayouts ||
        ci->pushConstantRangeCount > pntvk::kMaxPushConstantRanges) {
        vk_diag_once("pl_fail_lim", "vkCreatePipelineLayout REJECTED setLayouts=%u pcRanges=%u",
                     ci->setLayoutCount, ci->pushConstantRangeCount);
        return VK_ERROR_FEATURE_NOT_PRESENT;
    }
    if ((ci->setLayoutCount && !ci->pSetLayouts) || (ci->pushConstantRangeCount && !ci->pPushConstantRanges))
        return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::CreatePipelineLayoutExReq req{};
    req.device = dev->remote_handle;
    req.set_layout_count = ci->setLayoutCount;
    req.push_constant_count = ci->pushConstantRangeCount;
    for (uint32_t i = 0; i < ci->setLayoutCount; ++i) req.set_layouts[i] = ci->pSetLayouts[i];
    for (uint32_t i = 0; i < ci->pushConstantRangeCount; ++i) {
        req.push_constants[i] = {ci->pPushConstantRanges[i].stageFlags, ci->pPushConstantRanges[i].offset,
                                 ci->pPushConstantRanges[i].size};
    }
    pntvk::u64 h = 0;
    if (!c->create_pipeline_layout_ex(req, h)) return VK_ERROR_INITIALIZATION_FAILED;
    *pLayout = h;
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkDestroyPipelineLayout(VkInstance device, uint64_t layout, const void*) {
    if (!device || !layout) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* dev = reinterpret_cast<DispatchableObject*>(device);
        (void)c->destroy_pipeline_layout(dev->remote_handle, layout);
    }
}

VkResult VKAPI_CALL pnt_vkCreateGraphicsPipelines(VkInstance device, uint64_t, uint32_t createInfoCount,
                                                  const VkGraphicsPipelineCreateInfoAbi* pCreateInfos,
                                                  const void*, uint64_t* pPipelines) {
    if (!device || !createInfoCount || !pCreateInfos || !pPipelines) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    for (uint32_t idx = 0; idx < createInfoCount; ++idx) {
        const auto& ci = pCreateInfos[idx];
        if (!ci.pStages || ci.stageCount < 1 || !ci.pInputAssemblyState || !ci.pRasterizationState)
            return VK_ERROR_FEATURE_NOT_PRESENT;
        pntvk::CreateGraphicsPipelineExReq req{};
        req.device = dev->remote_handle;
        req.render_pass = ci.renderPass;
        req.layout = ci.layout;
        req.subpass = ci.subpass;
        for (const auto* node = reinterpret_cast<const VkBaseInStructureAbi*>(ci.pNext); node; node = node->pNext) {
            if (node->sType == 1000044002u) {  // VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO
                const auto* pr = reinterpret_cast<const VkPipelineRenderingCreateInfoAbi*>(node);
                if (pr->colorAttachmentCount > pntvk::kMaxAttachments) return VK_ERROR_FEATURE_NOT_PRESENT;
                req.use_dynamic_rendering = 1;
                req.dr_view_mask = pr->viewMask;
                req.dr_color_attachment_count = pr->colorAttachmentCount;
                for (uint32_t i = 0; i < pr->colorAttachmentCount; ++i) {
                    req.dr_color_formats[i] = pr->pColorAttachmentFormats ? pr->pColorAttachmentFormats[i] : 0u;
                }
                req.dr_depth_format = pr->depthAttachmentFormat;
                req.dr_stencil_format = pr->stencilAttachmentFormat;
                break;
            }
        }
        if (!req.render_pass && !req.use_dynamic_rendering) req.use_dynamic_rendering = 1;
        struct VkSpecializationMapEntryAbi { uint32_t constantID, offset; size_t size; };
        struct VkSpecializationInfoAbi { uint32_t mapEntryCount; const VkSpecializationMapEntryAbi* pMapEntries; size_t dataSize; const void* pData; };
        if (ci.pTessellationState) {
            vk_diag_once("gp_tess", "vkCreateGraphicsPipelines pTessellationState != nullptr");
        }
        for (const auto* node = reinterpret_cast<const VkBaseInStructureAbi*>(ci.pNext); node; node = node->pNext) {
            if (node->sType != 1000044002u) {
                vk_diag_once("gp_pnext_" + std::to_string(node->sType), "vkCreateGraphicsPipelines pNext sType=%u", node->sType);
            }
        }
        for (uint32_t i = 0; i < ci.stageCount; ++i) {
            if (ci.pStages[i].pSpecializationInfo) {
                const auto* sp = reinterpret_cast<const VkSpecializationInfoAbi*>(ci.pStages[i].pSpecializationInfo);
                char k[64];
                std::snprintf(k, sizeof(k), "gp_spec_st%u_n%u_sz%zu", ci.pStages[i].stage, sp->mapEntryCount, sp->dataSize);
                uint32_t v0 = 0, id0 = 0;
                if (sp->mapEntryCount && sp->pMapEntries && sp->pData && sp->dataSize >= 4) {
                    id0 = sp->pMapEntries[0].constantID;
                    if (sp->pMapEntries[0].offset + 4 <= sp->dataSize)
                        std::memcpy(&v0, static_cast<const uint8_t*>(sp->pData) + sp->pMapEntries[0].offset, 4);
                }
                vk_diag_once(k, "vkCreateGraphicsPipelines pSpecializationInfo stage=0x%x entries=%u dataSize=%zu first=(id=%u val=0x%x)",
                             ci.pStages[i].stage, sp->mapEntryCount, sp->dataSize, id0, v0);
            }
            if (ci.pStages[i].stage == 0x01u) {
                req.vert_shader = ci.pStages[i].module;
                if (ci.pStages[i].pName) std::strncpy(req.vert_entry, ci.pStages[i].pName, sizeof(req.vert_entry) - 1);
            } else if (ci.pStages[i].stage == 0x08u) {
                req.geom_shader = ci.pStages[i].module;
                if (ci.pStages[i].pName) std::strncpy(req.geom_entry, ci.pStages[i].pName, sizeof(req.geom_entry) - 1);
            } else if (ci.pStages[i].stage == 0x10u) {
                req.frag_shader = ci.pStages[i].module;
                if (ci.pStages[i].pName) std::strncpy(req.frag_entry, ci.pStages[i].pName, sizeof(req.frag_entry) - 1);
            } else {
                vk_diag_once("gp_stage_" + std::to_string(ci.pStages[i].stage), "vkCreateGraphicsPipelines UNHANDLED stage=0x%x", ci.pStages[i].stage);
            }
        }
        if (!req.vert_shader) return VK_ERROR_FEATURE_NOT_PRESENT;
        if (ci.pVertexInputState) {
            if (ci.pVertexInputState->vertexBindingDescriptionCount > pntvk::kMaxVertexBindings ||
                ci.pVertexInputState->vertexAttributeDescriptionCount > pntvk::kMaxVertexAttribs) {
                vk_diag_once("gp_vi_limit", "vkCreateGraphicsPipelines vertex input limit exceeded b=%u a=%u",
                             ci.pVertexInputState->vertexBindingDescriptionCount, ci.pVertexInputState->vertexAttributeDescriptionCount);
                return VK_ERROR_FEATURE_NOT_PRESENT;
            }
            req.binding_count = ci.pVertexInputState->vertexBindingDescriptionCount;
            req.attrib_count = ci.pVertexInputState->vertexAttributeDescriptionCount;
            for (uint32_t i = 0; i < req.binding_count; ++i) {
                const auto& b = ci.pVertexInputState->pVertexBindingDescriptions[i];
                if (b.inputRate != 0) {
                    vk_diag_once("gp_vi_inst_" + std::to_string(b.binding), "vkCreateGraphicsPipelines INSTANCE vertex binding=%u stride=%u rate=%u",
                                 b.binding, b.stride, b.inputRate);
                }
                req.bindings[i] = {b.binding, b.stride, b.inputRate};
            }
            for (uint32_t i = 0; i < req.attrib_count; ++i) {
                const auto& a = ci.pVertexInputState->pVertexAttributeDescriptions[i];
                req.attribs[i] = {a.location, a.binding, a.format, a.offset};
            }
        }
        req.topology = ci.pInputAssemblyState->topology;
        req.primitive_restart = ci.pInputAssemblyState->primitiveRestartEnable ? 1u : 0u;
        if (ci.pViewportState) {
            if (ci.pViewportState->viewportCount > 1 || ci.pViewportState->scissorCount > 1) {
                vk_diag_once("gp_vp_multi_" + std::to_string(ci.pViewportState->viewportCount) + "_" + std::to_string(ci.pViewportState->scissorCount),
                             "vkCreateGraphicsPipelines multi viewportCount=%u scissorCount=%u pVp=%d pSc=%d",
                             ci.pViewportState->viewportCount, ci.pViewportState->scissorCount,
                             ci.pViewportState->pViewports != nullptr, ci.pViewportState->pScissors != nullptr);
            }
            req.viewport_count = ci.pViewportState->viewportCount ? ci.pViewportState->viewportCount : 1u;
            req.scissor_count = ci.pViewportState->scissorCount ? ci.pViewportState->scissorCount : 1u;
            if (ci.pViewportState->pViewports && ci.pViewportState->viewportCount) {
                const auto& vp = ci.pViewportState->pViewports[0];
                req.viewport[0] = vp.x; req.viewport[1] = vp.y; req.viewport[2] = vp.width;
                req.viewport[3] = vp.height; req.viewport[4] = vp.minDepth; req.viewport[5] = vp.maxDepth;
            }
            if (ci.pViewportState->pScissors && ci.pViewportState->scissorCount) {
                const auto& sc = ci.pViewportState->pScissors[0];
                req.scissor_x = sc.offset.x; req.scissor_y = sc.offset.y;
                req.scissor_w = sc.extent.width; req.scissor_h = sc.extent.height;
            }
        } else {
            req.viewport_count = 1;
            req.scissor_count = 1;
        }
        const auto& r = *ci.pRasterizationState;
        if (r.pNext) {
            const auto* n = reinterpret_cast<const VkBaseInStructureAbi*>(r.pNext);
            vk_diag_once("gp_rs_pnext_" + std::to_string(n->sType), "vkCreateGraphicsPipelines Rasterization pNext sType=%u", n->sType);
        }
        req.depth_clamp = r.depthClampEnable ? 1u : 0u;
        req.rasterizer_discard = r.rasterizerDiscardEnable ? 1u : 0u;
        req.polygon_mode = r.polygonMode;
        req.cull_mode = r.cullMode;
        req.front_face = r.frontFace;
        req.depth_bias_enable = r.depthBiasEnable ? 1u : 0u;
        req.depth_bias_const = r.depthBiasConstantFactor;
        req.depth_bias_clamp = r.depthBiasClamp;
        req.depth_bias_slope = r.depthBiasSlopeFactor;
        req.line_width = r.lineWidth > 0.0f ? r.lineWidth : 1.0f;
        if (ci.pMultisampleState) {
            const auto& m = *ci.pMultisampleState;
            req.samples = m.rasterizationSamples ? m.rasterizationSamples : 1u;
            req.sample_shading = m.sampleShadingEnable ? 1u : 0u;
            req.min_sample_shading = m.minSampleShading;
            req.alpha_to_coverage = m.alphaToCoverageEnable ? 1u : 0u;
            req.alpha_to_one = m.alphaToOneEnable ? 1u : 0u;
        } else {
            req.samples = 1;
        }
        if (ci.pDepthStencilState) {
            const auto& d = *ci.pDepthStencilState;
            req.has_depth_stencil = 1;
            req.depth_test = d.depthTestEnable ? 1u : 0u;
            req.depth_write = d.depthWriteEnable ? 1u : 0u;
            req.depth_compare_op = d.depthCompareOp;
            req.depth_bounds_test = d.depthBoundsTestEnable ? 1u : 0u;
            req.stencil_test = d.stencilTestEnable ? 1u : 0u;
            req.front_stencil = {d.front.failOp, d.front.passOp, d.front.depthFailOp, d.front.compareOp,
                                 d.front.compareMask, d.front.writeMask, d.front.reference};
            req.back_stencil = {d.back.failOp, d.back.passOp, d.back.depthFailOp, d.back.compareOp,
                                d.back.compareMask, d.back.writeMask, d.back.reference};
            req.min_depth_bounds = d.minDepthBounds;
            req.max_depth_bounds = d.maxDepthBounds;
        }
        if (ci.pColorBlendState) {
            const auto& b = *ci.pColorBlendState;
            if (b.attachmentCount > pntvk::kMaxAttachments) return VK_ERROR_FEATURE_NOT_PRESENT;
            req.logic_op_enable = b.logicOpEnable ? 1u : 0u;
            req.logic_op = b.logicOp;
            req.blend_attachment_count = b.attachmentCount;
            if (b.logicOpEnable) {
                vk_diag_once("gp_logicop_" + std::to_string(b.logicOp), "vkCreateGraphicsPipelines logicOpEnable=1 logicOp=%u", b.logicOp);
            }
            if (b.blendConstants[0] != 0.f || b.blendConstants[1] != 0.f || b.blendConstants[2] != 0.f || b.blendConstants[3] != 0.f) {
                vk_diag_once("gp_blendconst", "vkCreateGraphicsPipelines blendConstants=(%.3f,%.3f,%.3f,%.3f)",
                             b.blendConstants[0], b.blendConstants[1], b.blendConstants[2], b.blendConstants[3]);
            }
            for (uint32_t i = 0; i < b.attachmentCount; ++i) {
                const auto& a = b.pAttachments[i];
                char k[96];
                std::snprintf(k, sizeof(k), "gp_cb_%u_%u_%u_%u_%u_%u_%u_%x",
                              a.blendEnable ? 1u : 0u, a.factors[0], a.factors[1], a.factors[2],
                              a.factors[3], a.factors[4], a.factors[5], a.colorWriteMask);
                vk_diag_once(k, "vkCreateGraphicsPipelines ColorBlend[%u] en=%u srcC=%u dstC=%u opC=%u srcA=%u dstA=%u opA=%u mask=0x%x",
                             i, a.blendEnable ? 1u : 0u, a.factors[0], a.factors[1], a.factors[2],
                             a.factors[3], a.factors[4], a.factors[5], a.colorWriteMask);
                req.blend_attachments[i] = {a.blendEnable ? 1u : 0u, a.factors[0], a.factors[1], a.factors[2],
                                            a.factors[3], a.factors[4], a.factors[5], a.colorWriteMask};
            }
            std::memcpy(req.blend_constants, b.blendConstants, sizeof(req.blend_constants));
        }
        if (ci.pDynamicState && ci.pDynamicState->dynamicStateCount) {
            if (ci.pDynamicState->dynamicStateCount > pntvk::kMaxDynamicStates) {
                vk_diag_once("gp_dyn_limit", "vkCreateGraphicsPipelines dynamicStateCount=%u > max", ci.pDynamicState->dynamicStateCount);
                return VK_ERROR_FEATURE_NOT_PRESENT;
            }
            req.dynamic_state_count = ci.pDynamicState->dynamicStateCount;
            for (uint32_t i = 0; i < req.dynamic_state_count; ++i) {
                const uint32_t ds = ci.pDynamicState->pDynamicStates[i];
                vk_diag_once("gp_dyn_" + std::to_string(ds), "vkCreateGraphicsPipelines dynamicState=%u", ds);
                req.dynamic_states[i] = ds;
            }
        }
        pntvk::u64 h = 0;
        if (!c->create_graphics_pipeline_ex(req, h)) {
            vk_diag_once("gp_fail", "vkCreateGraphicsPipelines FAILED dynRend=%u rp=%llu stages=%u vpCnt=%u scCnt=%u dynCnt=%u",
                         req.use_dynamic_rendering, (unsigned long long)req.render_pass, ci.stageCount,
                         req.viewport_count, req.scissor_count, req.dynamic_state_count);
            for (uint32_t j = 0; j < idx; ++j) {
                (void)c->destroy_pipeline(dev->remote_handle, pPipelines[j]);
                pPipelines[j] = 0;
            }
            return VK_ERROR_INITIALIZATION_FAILED;
        }
        pPipelines[idx] = h;
    }
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkDestroyPipeline(VkInstance device, uint64_t pipeline, const void*) {
    if (!device || !pipeline) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* dev = reinterpret_cast<DispatchableObject*>(device);
        (void)c->destroy_pipeline(dev->remote_handle, pipeline);
    }
}

VkResult VKAPI_CALL pnt_vkAllocateCommandBuffers(VkInstance device, const VkCommandBufferAllocateInfoAbi* ai, VkInstance* pCmds) {
    if (!device || !ai || !pCmds || !ai->commandBufferCount) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    for (uint32_t i = 0; i < ai->commandBufferCount; ++i) {
        pntvk::u64 h = 0;
        if (!c->allocate_command_buffer(dev->remote_handle, ai->commandPool, ai->level, h)) {
            for (uint32_t j = 0; j < i; ++j) {
                auto* obj = reinterpret_cast<DispatchableObject*>(pCmds[j]);
                (void)c->free_command_buffer(dev->remote_handle, obj->remote_handle);
                delete obj;
                pCmds[j] = nullptr;
            }
            return VK_ERROR_OUT_OF_HOST_MEMORY;
        }
        auto* obj = new DispatchableObject{};
        obj->remote_handle = h;
        obj->owner_device = dev->remote_handle;
        pCmds[i] = obj;
    }
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkFreeCommandBuffers(VkInstance device, uint64_t, uint32_t count, const VkInstance* pCmds) {
    if (!device || !count || !pCmds) return;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::IcdClient* c = get_client();
    for (uint32_t i = 0; i < count; ++i) {
        auto* obj = reinterpret_cast<DispatchableObject*>(pCmds[i]);
        if (!obj) continue;
        if (c) (void)c->free_command_buffer(dev->remote_handle, obj->remote_handle);
        delete obj;
    }
}

VkResult VKAPI_CALL pnt_vkBeginCommandBuffer(VkInstance cmd, const VkCommandBufferBeginInfoAbi* bi) {
    if (!cmd || !bi) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
    return c->begin_command_buffer(obj->owner_device, obj->remote_handle, bi->flags) ? VK_SUCCESS : VK_ERROR_INITIALIZATION_FAILED;
}

VkResult VKAPI_CALL pnt_vkEndCommandBuffer(VkInstance cmd) {
    if (!cmd) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
    return c->end_command_buffer(obj->owner_device, obj->remote_handle) ? VK_SUCCESS : VK_ERROR_INITIALIZATION_FAILED;
}

void VKAPI_CALL pnt_vkCmdBeginRenderPass(VkInstance cmd, const VkRenderPassBeginInfoAbi* bi, uint32_t) {
    if (!cmd || !bi) return;
    pntvk::IcdClient* c = get_client();
    if (!c) return;
    auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
    pntvk::CmdBeginRenderPassExReq req{};
    req.device = obj->owner_device;
    req.cmd = obj->remote_handle;
    req.render_pass = bi->renderPass;
    req.framebuffer = bi->framebuffer;
    req.x = bi->renderArea.offset.x;
    req.y = bi->renderArea.offset.y;
    req.width = bi->renderArea.extent.width;
    req.height = bi->renderArea.extent.height;
    req.clear_count = (bi->pClearValues && bi->clearValueCount)
                          ? std::min<uint32_t>(bi->clearValueCount, pntvk::kMaxAttachments)
                          : 0u;
    for (uint32_t i = 0; i < req.clear_count; ++i) {
        std::memcpy(req.clears[i], bi->pClearValues[i].color, sizeof(req.clears[i]));
    }
    (void)c->cmd_begin_render_pass_ex(req);
}

void VKAPI_CALL pnt_vkCmdEndRenderPass(VkInstance cmd) {
    if (!cmd) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
        (void)c->cmd_end_render_pass(obj->owner_device, obj->remote_handle);
    }
}

struct VkRenderingAttachmentInfoAbi {
    uint32_t sType;
    const void* pNext;
    uint64_t imageView;
    uint32_t imageLayout;
    uint32_t resolveMode;
    uint64_t resolveImageView;
    uint32_t resolveImageLayout;
    uint32_t loadOp;
    uint32_t storeOp;
    uint32_t clearValue[4];
};
struct VkRenderingInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    VkRect2DAbi renderArea;
    uint32_t layerCount;
    uint32_t viewMask;
    uint32_t colorAttachmentCount;
    const VkRenderingAttachmentInfoAbi* pColorAttachments;
    const VkRenderingAttachmentInfoAbi* pDepthAttachment;
    const VkRenderingAttachmentInfoAbi* pStencilAttachment;
};

void VKAPI_CALL pnt_vkCmdBeginRendering(VkInstance cmd, const VkRenderingInfoAbi* pRenderingInfo) {
    if (!cmd || !pRenderingInfo || pRenderingInfo->colorAttachmentCount > pntvk::kMaxAttachments) return;
    pntvk::IcdClient* c = get_client();
    if (!c) return;
    auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
    pntvk::CmdBeginRenderingReq req{};
    req.device = obj->owner_device;
    req.cmd = obj->remote_handle;
    req.flags = pRenderingInfo->flags;
    req.x = pRenderingInfo->renderArea.offset.x;
    req.y = pRenderingInfo->renderArea.offset.y;
    req.width = pRenderingInfo->renderArea.extent.width;
    req.height = pRenderingInfo->renderArea.extent.height;
    req.layer_count = pRenderingInfo->layerCount ? pRenderingInfo->layerCount : 1u;
    req.view_mask = pRenderingInfo->viewMask;
    req.color_attachment_count = pRenderingInfo->colorAttachmentCount;
    auto copy_att = [](const VkRenderingAttachmentInfoAbi& src, pntvk::RenderingAttachmentPayload& dst) {
        dst.image_view = src.imageView;
        dst.image_layout = src.imageLayout;
        dst.resolve_mode = src.resolveMode;
        dst.resolve_image_view = src.resolveImageView;
        dst.resolve_image_layout = src.resolveImageLayout;
        dst.load_op = src.loadOp;
        dst.store_op = src.storeOp;
        std::memcpy(dst.clear_value, src.clearValue, sizeof(dst.clear_value));
    };
    for (uint32_t i = 0; i < req.color_attachment_count && pRenderingInfo->pColorAttachments; ++i) {
        copy_att(pRenderingInfo->pColorAttachments[i], req.color_attachments[i]);
    }
    if (pRenderingInfo->pDepthAttachment) {
        req.has_depth_attachment = 1;
        copy_att(*pRenderingInfo->pDepthAttachment, req.depth_attachment);
    }
    if (pRenderingInfo->pStencilAttachment) {
        req.has_stencil_attachment = 1;
        copy_att(*pRenderingInfo->pStencilAttachment, req.stencil_attachment);
    }
    (void)c->cmd_begin_rendering(req);
}

void VKAPI_CALL pnt_vkCmdEndRendering(VkInstance cmd) {
    if (!cmd) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
        (void)c->cmd_end_rendering(obj->owner_device, obj->remote_handle);
    }
}

void VKAPI_CALL pnt_vkCmdBindPipeline(VkInstance cmd, uint32_t bindPoint, uint64_t pipeline) {
    if (!cmd || !pipeline) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
        (void)c->cmd_bind_pipeline(obj->owner_device, obj->remote_handle, pipeline, bindPoint);
    }
}

void VKAPI_CALL pnt_vkCmdDraw(VkInstance cmd, uint32_t vtxCount, uint32_t instCount, uint32_t firstVtx, uint32_t firstInst) {
    if (!cmd) return;
    if (instCount > 1) vk_diag_once("draw_inst", "vkCmdDraw instCount=%u vtx=%u firstVtx=%u firstInst=%u", instCount, vtxCount, firstVtx, firstInst);
    if (firstInst > 0) vk_diag_once("draw_firstinst", "vkCmdDraw firstInst=%u instCount=%u vtx=%u", firstInst, instCount, vtxCount);
    if (firstVtx > 0) vk_diag_once("draw_firstvtx", "vkCmdDraw firstVtx=%u vtx=%u", firstVtx, vtxCount);
    if (pntvk::IcdClient* c = get_client()) {
        auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
        pntvk::CmdDrawReq req{obj->owner_device, obj->remote_handle, vtxCount, instCount, firstVtx, firstInst};
        (void)c->cmd_draw(req);
    }
}

void VKAPI_CALL pnt_vkCmdDrawIndexed(VkInstance cmd, uint32_t idxCount, uint32_t instCount, uint32_t firstIdx,
                                     int32_t vtxOff, uint32_t firstInst) {
    if (!cmd) return;
    if (instCount > 1) vk_diag_once("drawi_inst", "vkCmdDrawIndexed instCount=%u idx=%u vtxOff=%d firstInst=%u", instCount, idxCount, vtxOff, firstInst);
    if (firstInst > 0) vk_diag_once("drawi_firstinst", "vkCmdDrawIndexed firstInst=%u instCount=%u idx=%u", firstInst, instCount, idxCount);
    if (vtxOff != 0) vk_diag_once("drawi_vtxoff", "vkCmdDrawIndexed vtxOff=%d idx=%u firstIdx=%u", vtxOff, idxCount, firstIdx);
    if (firstIdx > 0) vk_diag_once("drawi_firstidx", "vkCmdDrawIndexed firstIdx=%u idx=%u", firstIdx, idxCount);
    if (pntvk::IcdClient* c = get_client()) {
        auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
        pntvk::CmdDrawIndexedReq req{obj->owner_device, obj->remote_handle, idxCount, instCount, firstIdx, vtxOff, firstInst, 0};
        (void)c->cmd_draw_indexed(req);
    }
}

struct VkImageSubresourceLayersAbi { uint32_t aspectMask, mipLevel, baseArrayLayer, layerCount; };
struct VkOffset3DAbi { int32_t x, y, z; };
struct VkBufferImageCopyAbi {
    VkDeviceSize bufferOffset;
    uint32_t bufferRowLength;
    uint32_t bufferImageHeight;
    VkImageSubresourceLayersAbi imageSubresource;
    VkOffset3DAbi imageOffset;
    VkExtent3DAbi imageExtent;
};

struct VkBufferCopyAbi { VkDeviceSize srcOffset, dstOffset, size; };

void VKAPI_CALL pnt_vkCmdBindVertexBuffers(VkInstance cmd, uint32_t firstBinding, uint32_t bindingCount,
                                           const uint64_t* pBuffers, const VkDeviceSize* pOffsets) {
    if (!cmd || !bindingCount || !pBuffers || !pOffsets) return;
    if (firstBinding > 0 || bindingCount > 1)
        vk_diag_once("vb_multi", "vkCmdBindVertexBuffers first=%u count=%u off0=%llu", firstBinding, bindingCount, (unsigned long long)pOffsets[0]);
    for (uint32_t i = 0; i < bindingCount; ++i) {
        if (pOffsets[i] != 0) {
            vk_diag_once("vb_off", "vkCmdBindVertexBuffers non-zero offset=%llu binding=%u", (unsigned long long)pOffsets[i], firstBinding + i);
            break;
        }
    }
    if (pntvk::IcdClient* c = get_client()) {
        auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
        for (uint32_t i = 0; i < bindingCount; ++i) {
            pntvk::CmdBindVertexBufferReq req{obj->owner_device, obj->remote_handle, pBuffers[i], pOffsets[i], firstBinding + i, 0};
            (void)c->cmd_bind_vertex_buffer(req);
        }
    }
}

void VKAPI_CALL pnt_vkCmdBindIndexBuffer(VkInstance cmd, uint64_t buffer, VkDeviceSize offset, uint32_t indexType) {
    if (!cmd || !buffer) return;
    if (offset != 0) vk_diag_once("ib_off", "vkCmdBindIndexBuffer non-zero offset=%llu type=%u", (unsigned long long)offset, indexType);
    if (pntvk::IcdClient* c = get_client()) {
        auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
        pntvk::CmdBindIndexBufferReq req{obj->owner_device, obj->remote_handle, buffer, offset, indexType, 0};
        (void)c->cmd_bind_index_buffer(req);
    }
}

void VKAPI_CALL pnt_vkCmdCopyBuffer(VkInstance cmd, uint64_t srcBuffer, uint64_t dstBuffer,
                                    uint32_t regionCount, const VkBufferCopyAbi* pRegions) {
    if (!cmd || !srcBuffer || !dstBuffer || !regionCount || !pRegions) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
        for (uint32_t i = 0; i < regionCount; ++i) {
            pntvk::CmdCopyBufferReq req{obj->owner_device, obj->remote_handle, srcBuffer, dstBuffer,
                                        pRegions[i].srcOffset, pRegions[i].dstOffset, pRegions[i].size};
            (void)c->cmd_copy_buffer(req);
        }
    }
}

void VKAPI_CALL pnt_vkCmdSetViewport(VkInstance cmd, uint32_t firstViewport, uint32_t viewportCount, const VkViewportAbi* pViewports) {
    if (pViewports && viewportCount) {
        vk_diag_once("vp_first", "vkCmdSetViewport first=%u count=%u v0=(%.1f,%.1f,%.1fx%.1f d=[%.2f,%.2f])",
                     firstViewport, viewportCount, pViewports[0].x, pViewports[0].y, pViewports[0].width, pViewports[0].height,
                     pViewports[0].minDepth, pViewports[0].maxDepth);
        if (pViewports[0].height < 0.0f) {
            vk_diag_once("vp_neg_h", "vkCmdSetViewport NEGATIVE height=%.1f y=%.1f", pViewports[0].height, pViewports[0].y);
        }
    }
    if (firstViewport != 0 || viewportCount != 1) {
        vk_diag_once("vp_dropped_" + std::to_string(firstViewport) + "_" + std::to_string(viewportCount),
                     "vkCmdSetViewport DROPPED first=%u count=%u", firstViewport, viewportCount);
        return;
    }
    if (!cmd || !pViewports) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
        const auto& v = pViewports[0];
        pntvk::CmdSetViewportReq req{obj->owner_device, obj->remote_handle, v.x, v.y, v.width, v.height, v.minDepth, v.maxDepth};
        (void)c->cmd_set_viewport(req);
    }
}

void VKAPI_CALL pnt_vkCmdSetScissor(VkInstance cmd, uint32_t firstScissor, uint32_t scissorCount, const VkRect2DAbi* pScissors) {
    if (pScissors && scissorCount) {
        vk_diag_once("sc_first", "vkCmdSetScissor first=%u count=%u s0=(%d,%d %ux%u)",
                     firstScissor, scissorCount, pScissors[0].offset.x, pScissors[0].offset.y,
                     pScissors[0].extent.width, pScissors[0].extent.height);
    }
    if (firstScissor != 0 || scissorCount != 1) {
        vk_diag_once("sc_dropped_" + std::to_string(firstScissor) + "_" + std::to_string(scissorCount),
                     "vkCmdSetScissor DROPPED first=%u count=%u", firstScissor, scissorCount);
        return;
    }
    if (!cmd || !pScissors) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
        const auto& s = pScissors[0];
        pntvk::CmdSetScissorReq req{obj->owner_device, obj->remote_handle, s.offset.x, s.offset.y, s.extent.width, s.extent.height};
        (void)c->cmd_set_scissor(req);
    }
}

void VKAPI_CALL pnt_vkCmdCopyImageToBuffer(VkInstance cmd, uint64_t srcImage, uint32_t srcImageLayout,
                                           uint64_t dstBuffer, uint32_t regionCount, const VkBufferImageCopyAbi* pRegions) {
    if (!cmd || !srcImage || !dstBuffer || !pRegions) return;
    pntvk::IcdClient* c = get_client();
    if (!c) return;
    auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
    for (uint32_t i = 0; i < regionCount; ++i) {
        const auto& r = pRegions[i];
        pntvk::CmdCopyImageToBufferReq req{obj->owner_device, obj->remote_handle, srcImage, dstBuffer, r.bufferOffset, r.bufferRowLength,
                                           r.bufferImageHeight, srcImageLayout, r.imageSubresource.aspectMask, r.imageSubresource.mipLevel,
                                           r.imageSubresource.baseArrayLayer, r.imageSubresource.layerCount, r.imageOffset.x, r.imageOffset.y,
                                           r.imageOffset.z, r.imageExtent.width, r.imageExtent.height, r.imageExtent.depth, 0};
        (void)c->cmd_copy_image_to_buffer(req);
    }
}

struct VkMappedMemoryRangeAbi {
    uint32_t sType;
    const void* pNext;
    uint64_t memory;
    VkDeviceSize offset;
    VkDeviceSize size;
};

VkResult VKAPI_CALL pnt_vkMapMemory(VkInstance device, uint64_t memory, VkDeviceSize offset, VkDeviceSize size,
                                    VkFlags, void** ppData) {
    if (!device || !memory || !ppData || !size) return VK_ERROR_MEMORY_MAP_FAILED;
    if (size == ~VkDeviceSize(0)) {
        std::lock_guard lk(g_mem_mu);
        auto it = g_mem_sizes.find(memory);
        if (it == g_mem_sizes.end() || offset >= it->second) return VK_ERROR_MEMORY_MAP_FAILED;
        size = it->second - offset;
    }
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    {
        std::lock_guard lk(g_maps_mu);
        if (g_maps.find(memory) != g_maps.end()) return VK_ERROR_MEMORY_MAP_FAILED;
    }
    auto* dev = reinterpret_cast<DispatchableObject*>(device);

    // Prefer true zero-copy dma-buf mapping into guest VA when supported by the host Vulkan driver.
    pntvk::ExportMemoryMapReply erep{};
    if (c->export_memory_map(dev->remote_handle, memory, erep) && erep.map_id && erep.map_size >= offset + size) {
        pntvk::u32 mapped_id = 0;
        pntvk::u64 guest_addr = 0;
        if (c->map_memory(erep.map_id, erep.map_size, mapped_id, guest_addr) && guest_addr) {
            MappedRegion mr{};
            mr.device = dev->remote_handle;
            mr.offset = offset;
            mr.is_direct = true;
            mr.coherent = erep.coherent != 0;
            mr.direct_base = guest_addr;
            mr.direct_size = erep.map_size;
            std::lock_guard lk(g_maps_mu);
            auto [it, fresh] = g_maps.try_emplace(memory, std::move(mr));
            if (!fresh) {
                UnmapViewOfFile(reinterpret_cast<void*>(static_cast<uintptr_t>(guest_addr)));
                return VK_ERROR_MEMORY_MAP_FAILED;
            }
            vk_diag_once("map_direct", "vkMapMemory zero-copy dma-buf ACTIVE (size=%llu coherent=%u)",
                         (unsigned long long)erep.map_size, erep.coherent);
            *ppData = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(guest_addr)) + offset;
            return VK_SUCCESS;
        }
    }

    MappedRegion mr{};
    mr.device = dev->remote_handle;
    mr.offset = offset;
    mr.shadow.resize(static_cast<size_t>(size));
    if (!c->read_memory(dev->remote_handle, memory, offset, mr.shadow.data(), size)) return VK_ERROR_DEVICE_LOST;
    mr.synced = mr.shadow;
    std::lock_guard lk(g_maps_mu);
    auto [it, fresh] = g_maps.try_emplace(memory, std::move(mr));
    if (!fresh) return VK_ERROR_MEMORY_MAP_FAILED;
    *ppData = it->second.shadow.data();
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkUnmapMemory(VkInstance device, uint64_t memory) {
    if (!device || !memory) return;
    uint64_t direct_base = 0;
    std::vector<DirtySpan> dirty;
    {
        std::lock_guard lk(g_maps_mu);
        auto it = g_maps.find(memory);
        if (it == g_maps.end()) return;
        if (it->second.is_direct) {
            direct_base = it->second.direct_base;
        } else {
            collect_dirty_spans(memory, it->second, dirty);
        }
        g_maps.erase(it);
    }
    if (direct_base) {
        UnmapViewOfFile(reinterpret_cast<void*>(static_cast<uintptr_t>(direct_base)));
        return;
    }
    if (pntvk::IcdClient* c = get_client()) {
        for (const auto& sp : dirty) {
            (void)c->write_memory(sp.device, sp.memory, sp.offset, sp.data.data(), sp.data.size());
        }
    }
}

VkResult VKAPI_CALL pnt_vkFlushMappedMemoryRanges(VkInstance device, uint32_t count, const VkMappedMemoryRangeAbi* pRanges) {
    if (!device || (count && !pRanges)) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    std::vector<DirtySpan> dirty;
    std::vector<pntvk::SyncMappedMemoryReq> direct_syncs;
    for (uint32_t i = 0; i < count; ++i) {
        const auto& r = pRanges[i];
        vk_diag_once("flush_ranges", "vkFlushMappedMemoryRanges called off=%llu sz=%llu",
                     (unsigned long long)r.offset, (unsigned long long)r.size);
        std::lock_guard lk(g_maps_mu);
        auto it = g_maps.find(r.memory);
        if (it == g_maps.end()) continue;
        auto& mr = it->second;
        if (mr.is_direct) {
            if (!mr.coherent) {
                direct_syncs.push_back({mr.device, r.memory, r.offset, r.size, 0u, 0u});
            }
            continue;
        }
        const uint64_t begin = r.offset > mr.offset ? (r.offset - mr.offset) : 0;
        if (begin >= mr.shadow.size()) continue;
        const uint64_t max_len = mr.shadow.size() - begin;
        const uint64_t len = (r.size == ~VkDeviceSize(0)) ? max_len : std::min<uint64_t>(r.size, max_len);
        if (!len) continue;
        collect_dirty_spans_range(r.memory, mr, static_cast<size_t>(begin), static_cast<size_t>(begin + len), dirty);
    }
    for (const auto& sreq : direct_syncs) {
        if (!c->sync_mapped_memory(sreq)) return VK_ERROR_DEVICE_LOST;
    }
    for (const auto& sp : dirty) {
        if (!c->write_memory(sp.device, sp.memory, sp.offset, sp.data.data(), sp.data.size()))
            return VK_ERROR_DEVICE_LOST;
    }
    return VK_SUCCESS;
}

VkResult VKAPI_CALL pnt_vkInvalidateMappedMemoryRanges(VkInstance device, uint32_t count, const VkMappedMemoryRangeAbi* pRanges) {
    if (!device || (count && !pRanges)) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    for (uint32_t i = 0; i < count; ++i) {
        const auto& r = pRanges[i];
        uint64_t dev_h = 0, read_off = 0, len = 0, begin = 0;
        bool is_direct = false;
        bool coherent = true;
        {
            std::lock_guard lk(g_maps_mu);
            auto it = g_maps.find(r.memory);
            if (it == g_maps.end()) continue;
            const auto& mr = it->second;
            dev_h = mr.device;
            is_direct = mr.is_direct;
            coherent = mr.coherent;
            if (!is_direct) {
                begin = r.offset > mr.offset ? (r.offset - mr.offset) : 0;
                if (begin >= mr.shadow.size()) continue;
                const uint64_t max_len = mr.shadow.size() - begin;
                len = (r.size == ~VkDeviceSize(0)) ? max_len : std::min<uint64_t>(r.size, max_len);
                read_off = mr.offset + begin;
            }
        }
        if (is_direct) {
            if (!coherent) {
                pntvk::SyncMappedMemoryReq sreq{dev_h, r.memory, r.offset, r.size, 1u, 0u};
                if (!c->sync_mapped_memory(sreq)) return VK_ERROR_DEVICE_LOST;
            }
            continue;
        }
        if (!len) continue;
        std::vector<uint8_t> tmp(static_cast<size_t>(len));
        if (!c->read_memory(dev_h, r.memory, read_off, tmp.data(), len)) return VK_ERROR_DEVICE_LOST;
        std::lock_guard lk(g_maps_mu);
        auto it = g_maps.find(r.memory);
        if (it != g_maps.end() && !it->second.is_direct && begin + len <= it->second.shadow.size()) {
            std::memcpy(it->second.shadow.data() + begin, tmp.data(), static_cast<size_t>(len));
            if (begin + len <= it->second.synced.size()) {
                std::memcpy(it->second.synced.data() + begin, tmp.data(), static_cast<size_t>(len));
            }
        }
    }
    return VK_SUCCESS;
}

VkResult VKAPI_CALL pnt_vkQueueSubmit(VkInstance queue, uint32_t submitCount, const VkSubmitInfoAbi* pSubmits, uint64_t fence) {
    if (!queue) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* qobj = reinterpret_cast<DispatchableObject*>(queue);
    // Flush only dirty spans of mapped host memory so persistent mapped UBOs/VBs reach the GPU
    // without clobbering GPU-written sub-allocations in shared VMA blocks.
    {
        std::vector<DirtySpan> dirty;
        {
            std::lock_guard lk(g_maps_mu);
            for (auto& [mem_h, mr] : g_maps) {
                if (mr.device == qobj->remote_handle && !mr.is_direct && !mr.shadow.empty()) {
                    collect_dirty_spans(mem_h, mr, dirty);
                }
            }
        }
        for (const auto& sp : dirty) {
            (void)c->write_memory(sp.device, sp.memory, sp.offset, sp.data.data(), sp.data.size());
        }
    }
    if (submitCount == 0) {
        pntvk::SubmitCmdExReq req{};
        req.device = qobj->remote_handle;
        req.fence = fence;
        return c->queue_submit_ex(req) ? VK_SUCCESS : VK_ERROR_DEVICE_LOST;
    }
    if (!pSubmits) return VK_ERROR_INITIALIZATION_FAILED;
    for (uint32_t i = 0; i < submitCount; ++i) {
        const VkSubmitInfoAbi& s = pSubmits[i];
        if (s.commandBufferCount > pntvk::kMaxSubmitCmds || s.waitSemaphoreCount > pntvk::kMaxSubmitSems ||
            s.signalSemaphoreCount > pntvk::kMaxSubmitSems) {
            vk_diag_once("submit_lim", "vkQueueSubmit REJECTED cmds=%u waits=%u sigs=%u",
                         s.commandBufferCount, s.waitSemaphoreCount, s.signalSemaphoreCount);
            return VK_ERROR_FEATURE_NOT_PRESENT;
        }
        pntvk::SubmitCmdExReq req{};
        req.device = qobj->remote_handle;
        req.fence = (i + 1 == submitCount) ? fence : 0u;
        req.cmd_count = s.commandBufferCount;
        req.wait_count = s.waitSemaphoreCount;
        req.signal_count = s.signalSemaphoreCount;
        for (uint32_t k = 0; k < s.commandBufferCount; ++k) {
            auto* cobj = reinterpret_cast<DispatchableObject*>(s.pCommandBuffers[k]);
            if (!cobj) return VK_ERROR_INITIALIZATION_FAILED;
            req.cmds[k] = cobj->remote_handle;
        }
        for (uint32_t k = 0; k < s.waitSemaphoreCount; ++k) {
            req.wait_semaphores[k] = s.pWaitSemaphores[k];
            req.wait_stages[k] = s.pWaitDstStageMask ? s.pWaitDstStageMask[k] : 0x00010000u;
        }
        for (uint32_t k = 0; k < s.signalSemaphoreCount; ++k) {
            req.signal_semaphores[k] = s.pSignalSemaphores[k];
        }
        for (const auto* node = reinterpret_cast<const VkBaseInStructureAbi*>(s.pNext); node; node = node->pNext) {
            if (node->sType == 1000207003u) {  // VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO
                const auto* ts = reinterpret_cast<const VkTimelineSemaphoreSubmitInfoAbi*>(node);
                if (ts->waitSemaphoreValueCount > pntvk::kMaxSubmitSems ||
                    ts->signalSemaphoreValueCount > pntvk::kMaxSubmitSems)
                    return VK_ERROR_FEATURE_NOT_PRESENT;
                req.has_timeline = 1;
                req.wait_value_count = ts->waitSemaphoreValueCount;
                req.signal_value_count = ts->signalSemaphoreValueCount;
                for (uint32_t k = 0; k < req.wait_value_count && ts->pWaitSemaphoreValues; ++k) {
                    req.wait_values[k] = ts->pWaitSemaphoreValues[k];
                }
                for (uint32_t k = 0; k < req.signal_value_count && ts->pSignalSemaphoreValues; ++k) {
                    req.signal_values[k] = ts->pSignalSemaphoreValues[k];
                }
                break;
            }
        }
        if (!c->queue_submit_ex(req)) return VK_ERROR_DEVICE_LOST;
    }
    return VK_SUCCESS;
}

struct VkWin32SurfaceCreateInfoKHRAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    void* hinstance;
    void* hwnd;
};

struct VkSwapchainCreateInfoKHRAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    uint64_t surface;
    uint32_t minImageCount;
    uint32_t imageFormat;
    uint32_t imageColorSpace;
    VkExtent2DAbi imageExtent;
    uint32_t imageArrayLayers;
    VkFlags imageUsage;
    uint32_t imageSharingMode;
    uint32_t queueFamilyIndexCount;
    const uint32_t* pQueueFamilyIndices;
    uint32_t preTransform;
    uint32_t compositeAlpha;
    uint32_t presentMode;
    uint32_t clipped;
    uint64_t oldSwapchain;
};

struct VkPresentInfoKHRAbi {
    uint32_t sType;
    const void* pNext;
    uint32_t waitSemaphoreCount;
    const uint64_t* pWaitSemaphores;
    uint32_t swapchainCount;
    const uint64_t* pSwapchains;
    const uint32_t* pImageIndices;
    VkResult* pResults;
};

struct VkSurfaceCapabilitiesKHRAbi {
    uint32_t minImageCount;
    uint32_t maxImageCount;
    VkExtent2DAbi currentExtent;
    VkExtent2DAbi minImageExtent;
    VkExtent2DAbi maxImageExtent;
    uint32_t maxImageArrayLayers;
    VkFlags supportedTransforms;
    uint32_t currentTransform;
    VkFlags supportedCompositeAlpha;
    VkFlags supportedUsageFlags;
};
static_assert(sizeof(VkSurfaceCapabilitiesKHRAbi) == 52);

struct VkSurfaceFormatKHRAbi {
    uint32_t format;
    uint32_t colorSpace;
};
static_assert(sizeof(VkSurfaceFormatKHRAbi) == 8);

VkResult VKAPI_CALL pnt_vkGetPhysicalDeviceSurfaceSupportKHR(VkPhysicalDevice pd, uint32_t, uint64_t surface, uint32_t* pSupported) {
    if (!pd || !surface || !pSupported) return VK_ERROR_INITIALIZATION_FAILED;
    *pSupported = 1;  // VK_TRUE
    return VK_SUCCESS;
}

VkResult VKAPI_CALL pnt_vkGetPhysicalDeviceSurfaceCapabilitiesKHR(VkPhysicalDevice pd, uint64_t surface,
                                                                 VkSurfaceCapabilitiesKHRAbi* pCaps) {
    if (!pd || !surface || !pCaps) return VK_ERROR_INITIALIZATION_FAILED;
    pCaps->minImageCount = 2;
    pCaps->maxImageCount = pntvk::kMaxSwapchainImages;
    pCaps->currentExtent = {0xFFFFFFFFu, 0xFFFFFFFFu};
    if (HWND hwnd = hwnd_of_surface(surface)) {
        RECT rc{};
        if (GetClientRect(hwnd, &rc) && rc.right > rc.left && rc.bottom > rc.top) {
            pCaps->currentExtent = {static_cast<uint32_t>(rc.right - rc.left), static_cast<uint32_t>(rc.bottom - rc.top)};
        }
    }
    pCaps->minImageExtent = {1, 1};
    pCaps->maxImageExtent = {16384, 16384};
    pCaps->maxImageArrayLayers = 1;
    pCaps->supportedTransforms = 1;      // VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR
    pCaps->currentTransform = 1;         // VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR
    pCaps->supportedCompositeAlpha = 1;  // VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
    pCaps->supportedUsageFlags = 0x17;   // TRANSFER_SRC | TRANSFER_DST | SAMPLED | COLOR_ATTACHMENT
    return VK_SUCCESS;
}

VkResult VKAPI_CALL pnt_vkGetPhysicalDeviceSurfaceFormatsKHR(VkPhysicalDevice pd, uint64_t surface,
                                                             uint32_t* pCount, VkSurfaceFormatKHRAbi* pFormats) {
    if (!pd || !surface || !pCount) return VK_ERROR_INITIALIZATION_FAILED;
    static constexpr VkSurfaceFormatKHRAbi kFormats[] = {
        {44, 0},  // VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR
        {50, 0},  // VK_FORMAT_B8G8R8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR
        {37, 0},  // VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR
        {43, 0},  // VK_FORMAT_R8G8B8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR
    };
    constexpr uint32_t kTotal = sizeof(kFormats) / sizeof(kFormats[0]);
    if (!pFormats) {
        *pCount = kTotal;
        return VK_SUCCESS;
    }
    const uint32_t copy = std::min<uint32_t>(*pCount, kTotal);
    for (uint32_t i = 0; i < copy; ++i) pFormats[i] = kFormats[i];
    *pCount = copy;
    return copy < kTotal ? VK_INCOMPLETE : VK_SUCCESS;
}

VkResult VKAPI_CALL pnt_vkGetPhysicalDeviceSurfacePresentModesKHR(VkPhysicalDevice pd, uint64_t surface,
                                                                  uint32_t* pCount, uint32_t* pModes) {
    if (!pd || !surface || !pCount) return VK_ERROR_INITIALIZATION_FAILED;
    static constexpr uint32_t kModes[] = {
        2,  // VK_PRESENT_MODE_FIFO_KHR
        0,  // VK_PRESENT_MODE_IMMEDIATE_KHR
    };
    constexpr uint32_t kTotal = sizeof(kModes) / sizeof(kModes[0]);
    if (!pModes) {
        *pCount = kTotal;
        return VK_SUCCESS;
    }
    const uint32_t copy = std::min<uint32_t>(*pCount, kTotal);
    for (uint32_t i = 0; i < copy; ++i) pModes[i] = kModes[i];
    *pCount = copy;
    return copy < kTotal ? VK_INCOMPLETE : VK_SUCCESS;
}

VkBool32 VKAPI_CALL pnt_vkGetPhysicalDeviceWin32PresentationSupportKHR(VkPhysicalDevice pd, uint32_t) {
    return pd ? 1u : 0u;
}

VkResult VKAPI_CALL pnt_vkCreateWin32SurfaceKHR(VkInstance instance, const VkWin32SurfaceCreateInfoKHRAbi* ci,
                                                const void*, uint64_t* pSurface) {
    if (!instance || !ci || !pSurface || !ci->hwnd) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* inst = reinterpret_cast<DispatchableObject*>(instance);
    pntvk::u64 h = 0;
    if (!c->create_win32_surface(inst->remote_handle, reinterpret_cast<uintptr_t>(ci->hwnd), h))
        return VK_ERROR_INITIALIZATION_FAILED;
    {
        std::lock_guard lk(g_wsi_mu);
        g_surfaces[h] = reinterpret_cast<HWND>(ci->hwnd);
    }
    *pSurface = h;
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkDestroySurfaceKHR(VkInstance instance, uint64_t surface, const void*) {
    if (!instance || !surface) return;
    {
        std::lock_guard lk(g_wsi_mu);
        g_surfaces.erase(surface);
    }
    if (pntvk::IcdClient* c = get_client()) {
        auto* inst = reinterpret_cast<DispatchableObject*>(instance);
        (void)c->destroy_surface(inst->remote_handle, surface);
    }
}

VkResult VKAPI_CALL pnt_vkCreateSwapchainKHR(VkInstance device, const VkSwapchainCreateInfoKHRAbi* ci,
                                             const void*, uint64_t* pSwapchain) {
    if (!device || !ci || !pSwapchain || !ci->surface || !ci->imageExtent.width || !ci->imageExtent.height)
        return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    const uint32_t count = std::clamp<uint32_t>(ci->minImageCount ? ci->minImageCount : 2u, 1u, pntvk::kMaxSwapchainImages);
    pntvk::CreateSwapchainReq req{
        dev->remote_handle, ci->surface, ci->imageExtent.width, ci->imageExtent.height,
        ci->imageFormat, count, ci->presentMode, 0};
    pntvk::CreateSwapchainExReply rep{};
    if (!c->create_swapchain_ex(req, rep)) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::u32 mapped_id = 0;
    pntvk::u64 guest_addr = 0;
    if (rep.present_mem_id && rep.present_mem_size) {
        (void)c->map_memory(rep.present_mem_id, rep.present_mem_size, mapped_id, guest_addr);
    }
    HWND hwnd = hwnd_of_surface(ci->surface);
    RECT rc{};
    if (hwnd) GetClientRect(hwnd, &rc);
    if (vk_diag_enabled()) {
        std::fprintf(stderr, "[icd-diag] vkCreateSwapchainKHR ext=%ux%u fmt=%u imgs=%u usage=0x%x old=%llu hwnd=%p client=%ldx%ld\n",
                     ci->imageExtent.width, ci->imageExtent.height, ci->imageFormat, count, ci->imageUsage,
                     (unsigned long long)ci->oldSwapchain, static_cast<void*>(hwnd),
                     rc.right - rc.left, rc.bottom - rc.top);
        std::fflush(stderr);
    }
    {
        std::lock_guard lk(g_wsi_mu);
        g_swapchains[rep.swapchain] = GuestSwapchain{
            hwnd, guest_addr, ci->imageExtent.width, ci->imageExtent.height, ci->imageFormat};
    }
    *pSwapchain = rep.swapchain;
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkDestroySwapchainKHR(VkInstance device, uint64_t swapchain, const void*) {
    if (!device || !swapchain) return;
    GuestSwapchain gs{};
    {
        std::lock_guard lk(g_wsi_mu);
        auto it = g_swapchains.find(swapchain);
        if (it != g_swapchains.end()) {
            gs = it->second;
            g_swapchains.erase(it);
        }
    }
    if (pntvk::IcdClient* c = get_client()) {
        auto* dev = reinterpret_cast<DispatchableObject*>(device);
        (void)c->destroy_swapchain(dev->remote_handle, swapchain);
    }
    if (gs.pixels_addr) {
        UnmapViewOfFile(reinterpret_cast<void*>(static_cast<uintptr_t>(gs.pixels_addr)));
    }
}

VkResult VKAPI_CALL pnt_vkGetSwapchainImagesKHR(VkInstance device, uint64_t swapchain, uint32_t* pCount, uint64_t* pImages) {
    if (!device || !swapchain || !pCount) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    std::vector<pntvk::u64> imgs;
    if (!c->get_swapchain_images(dev->remote_handle, swapchain, imgs)) return VK_ERROR_DEVICE_LOST;
    if (!pImages) {
        *pCount = static_cast<uint32_t>(imgs.size());
        return VK_SUCCESS;
    }
    const uint32_t copy = std::min<uint32_t>(*pCount, static_cast<uint32_t>(imgs.size()));
    for (uint32_t i = 0; i < copy; ++i) pImages[i] = imgs[i];
    *pCount = copy;
    return copy < imgs.size() ? VK_INCOMPLETE : VK_SUCCESS;
}

VkResult VKAPI_CALL pnt_vkAcquireNextImageKHR(VkInstance device, uint64_t swapchain, uint64_t timeout,
                                              uint64_t semaphore, uint64_t fence, uint32_t* pImageIndex) {
    if (!device || !swapchain || !pImageIndex) return VK_ERROR_INITIALIZATION_FAILED;
    {
        std::lock_guard lk(g_wsi_mu);
        auto it = g_swapchains.find(swapchain);
        if (it != g_swapchains.end() && it->second.hwnd) {
            RECT rc{};
            if (GetClientRect(it->second.hwnd, &rc)) {
                const uint32_t cw = rc.right > rc.left ? static_cast<uint32_t>(rc.right - rc.left) : 0;
                const uint32_t ch = rc.bottom > rc.top ? static_cast<uint32_t>(rc.bottom - rc.top) : 0;
                if (cw && ch && (cw != it->second.width || ch != it->second.height)) {
                    vk_diag_once("acquire_ood", "vkAcquireNextImageKHR OUT_OF_DATE sw=%ux%u client=%ux%u",
                                 it->second.width, it->second.height, cw, ch);
                    return VK_ERROR_OUT_OF_DATE_KHR;
                }
            }
        }
    }
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::AcquireNextImageReq req{dev->remote_handle, swapchain, timeout, semaphore, fence};
    pntvk::u32 idx = 0;
    if (!c->acquire_next_image(req, idx)) return VK_ERROR_DEVICE_LOST;
    *pImageIndex = idx;
    return VK_SUCCESS;
}

VkResult VKAPI_CALL pnt_vkQueuePresentKHR(VkInstance queue, const VkPresentInfoKHRAbi* pi) {
    if (!queue || !pi || !pi->swapchainCount || !pi->pSwapchains || !pi->pImageIndices)
        return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* qobj = reinterpret_cast<DispatchableObject*>(queue);
    const uint64_t wait_sem = (pi->waitSemaphoreCount && pi->pWaitSemaphores) ? pi->pWaitSemaphores[0] : 0;
    for (uint32_t i = 0; i < pi->swapchainCount; ++i) {
        pntvk::QueuePresentReq req{qobj->remote_handle, pi->pSwapchains[i], pi->pImageIndices[i], 0, i == 0 ? wait_sem : 0};
        pntvk::i32 status = VK_ERROR_DEVICE_LOST;
        const ULONGLONG start = GetTickCount64();
        for (;;) {
            if (!c->queue_present(req, &status)) {
                status = VK_ERROR_DEVICE_LOST;
                break;
            }
            if (status != VK_TIMEOUT) break;
            if (GetTickCount64() - start >= 5000) {
                status = VK_ERROR_DEVICE_LOST;
                break;
            }
            req.reserved = 1u;  // poll fence without re-submitting
            Sleep(1);
        }
        VkResult r = status;
        if (r == VK_SUCCESS) {
            GuestSwapchain gs{};
            {
                std::lock_guard lk(g_wsi_mu);
                auto it = g_swapchains.find(pi->pSwapchains[i]);
                if (it != g_swapchains.end()) gs = it->second;
            }
            if (gs.hwnd && gs.pixels_addr && gs.width && gs.height) {
                bool resized = false;
                RECT rc{};
                if (GetClientRect(gs.hwnd, &rc)) {
                    const uint32_t cw = rc.right > rc.left ? static_cast<uint32_t>(rc.right - rc.left) : 0;
                    const uint32_t ch = rc.bottom > rc.top ? static_cast<uint32_t>(rc.bottom - rc.top) : 0;
                    if (cw && ch && (cw != gs.width || ch != gs.height)) {
                        vk_diag_once("present_size_mismatch", "vkQueuePresentKHR OUT_OF_DATE sw=%ux%u client=%ux%u",
                                     gs.width, gs.height, cw, ch);
                        resized = true;
                    }
                }
                pntvk::PresentWindow pw{
                    static_cast<pntvk::u64>(reinterpret_cast<uintptr_t>(gs.hwnd)),
                    gs.pixels_addr, gs.width, gs.height, gs.width * 4u, gs.format};
                const bool pok = c->present_window(pw);
                vk_diag_once(pok ? "present_ok" : "present_fail", "vkQueuePresentKHR present_window=%d sw=%ux%u fmt=%u",
                             pok ? 1 : 0, gs.width, gs.height, gs.format);
                if (resized) r = VK_ERROR_OUT_OF_DATE_KHR;
            }
        }
        if (pi->pResults) pi->pResults[i] = r;
        if (r != VK_SUCCESS) return r;
    }
    return VK_SUCCESS;
}

struct VkSamplerCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    uint32_t magFilter;
    uint32_t minFilter;
    uint32_t mipmapMode;
    uint32_t addressModeU;
    uint32_t addressModeV;
    uint32_t addressModeW;
    float mipLodBias;
    uint32_t anisotropyEnable;
    float maxAnisotropy;
    uint32_t compareEnable;
    uint32_t compareOp;
    float minLod;
    float maxLod;
    uint32_t borderColor;
    uint32_t unnormalizedCoordinates;
};

struct VkDescriptorSetLayoutBindingAbi {
    uint32_t binding;
    uint32_t descriptorType;
    uint32_t descriptorCount;
    VkFlags stageFlags;
    const uint64_t* pImmutableSamplers;
};

struct VkDescriptorSetLayoutCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    uint32_t bindingCount;
    const VkDescriptorSetLayoutBindingAbi* pBindings;
};

struct VkDescriptorPoolSizeAbi {
    uint32_t type;
    uint32_t descriptorCount;
};

struct VkDescriptorPoolCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    uint32_t maxSets;
    uint32_t poolSizeCount;
    const VkDescriptorPoolSizeAbi* pPoolSizes;
};

struct VkDescriptorSetAllocateInfoAbi {
    uint32_t sType;
    const void* pNext;
    uint64_t descriptorPool;
    uint32_t descriptorSetCount;
    const uint64_t* pSetLayouts;
};

struct VkDescriptorImageInfoAbi {
    uint64_t sampler;
    uint64_t imageView;
    uint32_t imageLayout;
};

struct VkDescriptorBufferInfoAbi {
    uint64_t buffer;
    VkDeviceSize offset;
    VkDeviceSize range;
};

struct VkWriteDescriptorSetAbi {
    uint32_t sType;
    const void* pNext;
    uint64_t dstSet;
    uint32_t dstBinding;
    uint32_t dstArrayElement;
    uint32_t descriptorCount;
    uint32_t descriptorType;
    const VkDescriptorImageInfoAbi* pImageInfo;
    const VkDescriptorBufferInfoAbi* pBufferInfo;
    const uint64_t* pTexelBufferView;
};

struct VkImageMemoryBarrierAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags srcAccessMask;
    VkFlags dstAccessMask;
    uint32_t oldLayout;
    uint32_t newLayout;
    uint32_t srcQueueFamilyIndex;
    uint32_t dstQueueFamilyIndex;
    uint64_t image;
    VkImageSubresourceRangeAbi subresourceRange;
};

VkResult VKAPI_CALL pnt_vkCreateSampler(VkInstance device, const VkSamplerCreateInfoAbi* ci, const void*, uint64_t* pSampler) {
    if (!device || !ci || !pSampler) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::CreateSamplerReq req{
        dev->remote_handle, ci->magFilter, ci->minFilter, ci->mipmapMode,
        ci->addressModeU, ci->addressModeV, ci->addressModeW, ci->mipLodBias,
        ci->anisotropyEnable, ci->maxAnisotropy, ci->compareEnable, ci->compareOp,
        ci->minLod, ci->maxLod, ci->borderColor, ci->unnormalizedCoordinates, 0};
    pntvk::u64 h = 0;
    if (!c->create_sampler(req, h)) return VK_ERROR_INITIALIZATION_FAILED;
    *pSampler = h;
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkDestroySampler(VkInstance device, uint64_t sampler, const void*) {
    if (!device || !sampler) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* dev = reinterpret_cast<DispatchableObject*>(device);
        (void)c->destroy_sampler(dev->remote_handle, sampler);
    }
}

VkResult VKAPI_CALL pnt_vkCreateDescriptorSetLayout(VkInstance device, const VkDescriptorSetLayoutCreateInfoAbi* ci,
                                                    const void*, uint64_t* pLayout) {
    if (!device || !ci || !pLayout) return VK_ERROR_INITIALIZATION_FAILED;
    if (ci->bindingCount > pntvk::kMaxDescriptorSetBindings || (ci->bindingCount && !ci->pBindings))
        return VK_ERROR_FEATURE_NOT_PRESENT;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::CreateDescriptorSetLayoutReq req{};
    req.device = dev->remote_handle;
    req.flags = ci->flags;
    req.binding_count = ci->bindingCount;
    for (uint32_t i = 0; i < ci->bindingCount; ++i) {
        if (ci->pBindings[i].pImmutableSamplers) {
            vk_diag_once("dsl_immut_" + std::to_string(ci->pBindings[i].binding),
                         "vkCreateDescriptorSetLayout REJECTED pImmutableSamplers!=nullptr binding=%u type=%u cnt=%u",
                         ci->pBindings[i].binding, ci->pBindings[i].descriptorType, ci->pBindings[i].descriptorCount);
            return VK_ERROR_FEATURE_NOT_PRESENT;
        }
        req.bindings[i] = {ci->pBindings[i].binding, ci->pBindings[i].descriptorType,
                           ci->pBindings[i].descriptorCount, ci->pBindings[i].stageFlags};
    }
    pntvk::u64 h = 0;
    if (!c->create_descriptor_set_layout(req, h)) return VK_ERROR_INITIALIZATION_FAILED;
    *pLayout = h;
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkDestroyDescriptorSetLayout(VkInstance device, uint64_t layout, const void*) {
    if (!device || !layout) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* dev = reinterpret_cast<DispatchableObject*>(device);
        (void)c->destroy_descriptor_set_layout(dev->remote_handle, layout);
    }
}

VkResult VKAPI_CALL pnt_vkCreateDescriptorPool(VkInstance device, const VkDescriptorPoolCreateInfoAbi* ci,
                                               const void*, uint64_t* pPool) {
    if (!device || !ci || !pPool) return VK_ERROR_INITIALIZATION_FAILED;
    if (ci->poolSizeCount > pntvk::kMaxDescriptorPoolSizes || (ci->poolSizeCount && !ci->pPoolSizes))
        return VK_ERROR_FEATURE_NOT_PRESENT;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::CreateDescriptorPoolReq req{};
    req.device = dev->remote_handle;
    req.flags = ci->flags;
    req.max_sets = ci->maxSets;
    req.pool_size_count = ci->poolSizeCount;
    for (uint32_t i = 0; i < ci->poolSizeCount; ++i)
        req.pool_sizes[i] = {ci->pPoolSizes[i].type, ci->pPoolSizes[i].descriptorCount};
    pntvk::u64 h = 0;
    if (!c->create_descriptor_pool(req, h)) return VK_ERROR_INITIALIZATION_FAILED;
    *pPool = h;
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkDestroyDescriptorPool(VkInstance device, uint64_t pool, const void*) {
    if (!device || !pool) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* dev = reinterpret_cast<DispatchableObject*>(device);
        (void)c->destroy_descriptor_pool(dev->remote_handle, pool);
    }
}

VkResult VKAPI_CALL pnt_vkResetDescriptorPool(VkInstance device, uint64_t pool, VkFlags flags) {
    if (!device || !pool) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    return c->reset_descriptor_pool(dev->remote_handle, pool, flags) ? VK_SUCCESS : VK_ERROR_INITIALIZATION_FAILED;
}

VkResult VKAPI_CALL pnt_vkAllocateDescriptorSets(VkInstance device, const VkDescriptorSetAllocateInfoAbi* ai,
                                                 uint64_t* pDescriptorSets) {
    if (!device || !ai || !pDescriptorSets || !ai->descriptorPool) return VK_ERROR_INITIALIZATION_FAILED;
    if (ai->descriptorSetCount && !ai->pSetLayouts) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    for (uint32_t i = 0; i < ai->descriptorSetCount; ++i) {
        pntvk::u64 h = 0;
        pntvk::i32 res = VK_ERROR_INITIALIZATION_FAILED;
        if (!c->allocate_descriptor_set(dev->remote_handle, ai->descriptorPool, ai->pSetLayouts[i], h, &res)) {
            for (uint32_t j = 0; j < i; ++j)
                (void)c->free_descriptor_set(dev->remote_handle, ai->descriptorPool, pDescriptorSets[j]);
            return res != VK_SUCCESS ? res : VK_ERROR_INITIALIZATION_FAILED;
        }
        pDescriptorSets[i] = h;
    }
    return VK_SUCCESS;
}

VkResult VKAPI_CALL pnt_vkFreeDescriptorSets(VkInstance device, uint64_t pool, uint32_t count, const uint64_t* pSets) {
    if (!device || !pool || (count && !pSets)) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    for (uint32_t i = 0; i < count; ++i) {
        if (pSets[i]) (void)c->free_descriptor_set(dev->remote_handle, pool, pSets[i]);
    }
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkUpdateDescriptorSets(VkInstance device, uint32_t writeCount, const VkWriteDescriptorSetAbi* pWrites,
                                           uint32_t copyCount, const void*) {
    if (copyCount > 0) vk_diag_once("uds_copy", "vkUpdateDescriptorSets IGNORED copyCount=%u", copyCount);
    if (!device || !writeCount || !pWrites) return;
    pntvk::IcdClient* c = get_client();
    if (!c) return;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    for (uint32_t i = 0; i < writeCount; ++i) {
        const auto& w = pWrites[i];
        if (!w.dstSet || !w.descriptorCount) continue;
        // Per Vulkan spec, descriptorType selects which pointer (pImageInfo, pBufferInfo, pTexelBufferView) is valid.
        const bool is_texel = (w.descriptorType == 4u || w.descriptorType == 5u);
        const bool is_buffer = (w.descriptorType >= 6u && w.descriptorType <= 9u);
        const bool is_img = (w.descriptorType <= 3u || w.descriptorType == 10u);
        for (uint32_t k = 0; k < w.descriptorCount; ++k) {
            pntvk::UpdateDescriptorSetReq req{};
            req.device = dev->remote_handle;
            req.dst_set = w.dstSet;
            req.dst_binding = w.dstBinding;
            req.dst_array_element = w.dstArrayElement + k;
            req.descriptor_type = w.descriptorType;
            if (is_texel && w.pTexelBufferView) {
                req.is_image = 2;
                req.buffer = w.pTexelBufferView[k];
            } else if (is_buffer && w.pBufferInfo) {
                req.is_image = 0;
                req.buffer = w.pBufferInfo[k].buffer;
                req.offset = w.pBufferInfo[k].offset;
                req.range = w.pBufferInfo[k].range;
                if (req.offset != 0) vk_diag_once("uds_bufoff", "vkUpdateDescriptorSets non-zero buf offset=%llu range=%llu type=%u",
                                                  (unsigned long long)req.offset, (unsigned long long)req.range, w.descriptorType);
            } else if (is_img && w.pImageInfo) {
                req.is_image = 1;
                req.sampler = w.pImageInfo[k].sampler;
                req.image_view = w.pImageInfo[k].imageView;
                req.image_layout = w.pImageInfo[k].imageLayout;
            } else {
                vk_diag_once("uds_drop_" + std::to_string(w.descriptorType),
                             "vkUpdateDescriptorSets DROPPED write type=%u b=%u cnt=%u", w.descriptorType, w.dstBinding, w.descriptorCount);
                continue;
            }
            (void)c->update_descriptor_set(req);
        }
    }
}

void VKAPI_CALL pnt_vkCmdBindDescriptorSets(VkInstance cmd, uint32_t pipelineBindPoint, uint64_t layout,
                                            uint32_t firstSet, uint32_t descriptorSetCount, const uint64_t* pDescriptorSets,
                                            uint32_t dynamicOffsetCount, const uint32_t* pDynamicOffsets) {
    if (dynamicOffsetCount > 0 && pDynamicOffsets) {
        vk_diag_once("bds_dyn", "vkCmdBindDescriptorSets dynamicOffsetCount=%u off0=%u firstSet=%u setCnt=%u",
                     dynamicOffsetCount, pDynamicOffsets[0], firstSet, descriptorSetCount);
    }
    if (!cmd || !layout || descriptorSetCount > pntvk::kMaxBoundDescriptorSets ||
        dynamicOffsetCount > pntvk::kMaxDynamicOffsets ||
        (descriptorSetCount && !pDescriptorSets) || (dynamicOffsetCount && !pDynamicOffsets)) {
        vk_diag_once("bds_drop", "vkCmdBindDescriptorSets DROPPED setCnt=%u dynCnt=%u", descriptorSetCount, dynamicOffsetCount);
        return;
    }
    pntvk::IcdClient* c = get_client();
    if (!c) return;
    auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
    pntvk::CmdBindDescriptorSetsReq req{};
    req.device = obj->owner_device;
    req.cmd = obj->remote_handle;
    req.pipeline_layout = layout;
    req.pipeline_bind_point = pipelineBindPoint;
    req.first_set = firstSet;
    req.set_count = descriptorSetCount;
    req.dynamic_offset_count = dynamicOffsetCount;
    for (uint32_t i = 0; i < descriptorSetCount; ++i) req.sets[i] = pDescriptorSets[i];
    for (uint32_t i = 0; i < dynamicOffsetCount; ++i) req.dynamic_offsets[i] = pDynamicOffsets[i];
    (void)c->cmd_bind_descriptor_sets(req);
}

void VKAPI_CALL pnt_vkCmdCopyBufferToImage(VkInstance cmd, uint64_t srcBuffer, uint64_t dstImage,
                                           uint32_t dstImageLayout, uint32_t regionCount, const VkBufferImageCopyAbi* pRegions) {
    if (!cmd || !srcBuffer || !dstImage || !regionCount || !pRegions) return;
    pntvk::IcdClient* c = get_client();
    if (!c) return;
    auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
    for (uint32_t i = 0; i < regionCount; ++i) {
        const auto& r = pRegions[i];
        pntvk::CmdCopyBufferToImageReq req{
            obj->owner_device, obj->remote_handle, srcBuffer, dstImage, dstImageLayout,
            r.imageSubresource.aspectMask, r.bufferOffset, r.bufferRowLength, r.bufferImageHeight,
            r.imageSubresource.mipLevel, r.imageSubresource.baseArrayLayer, r.imageSubresource.layerCount,
            r.imageOffset.x, r.imageOffset.y, r.imageOffset.z,
            r.imageExtent.width, r.imageExtent.height, r.imageExtent.depth, 0};
        (void)c->cmd_copy_buffer_to_image(req);
    }
}

struct VkMemoryBarrierAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags srcAccessMask;
    VkFlags dstAccessMask;
};

struct VkBufferMemoryBarrierAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags srcAccessMask;
    VkFlags dstAccessMask;
    uint32_t srcQueueFamilyIndex;
    uint32_t dstQueueFamilyIndex;
    uint64_t buffer;
    VkDeviceSize offset;
    VkDeviceSize size;
};

void VKAPI_CALL pnt_vkCmdPipelineBarrier(VkInstance cmd, VkFlags srcStageMask, VkFlags dstStageMask, VkFlags depFlags,
                                         uint32_t memoryBarrierCount, const VkMemoryBarrierAbi* pMemoryBarriers,
                                         uint32_t bufferMemoryBarrierCount, const VkBufferMemoryBarrierAbi* pBufferMemoryBarriers,
                                         uint32_t imageMemoryBarrierCount, const VkImageMemoryBarrierAbi* pImageMemoryBarriers) {
    if (!cmd) return;
    pntvk::IcdClient* c = get_client();
    if (!c) return;
    auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
    if (memoryBarrierCount && pMemoryBarriers) {
        for (uint32_t i = 0; i < memoryBarrierCount; ++i) {
            pntvk::CmdPipelineBarrierExReq req{};
            req.device = obj->owner_device;
            req.cmd = obj->remote_handle;
            req.src_stage = srcStageMask;
            req.dst_stage = dstStageMask;
            req.dep_flags = depFlags;
            req.has_mem_barrier = 1;
            req.mem_src_access = pMemoryBarriers[i].srcAccessMask;
            req.mem_dst_access = pMemoryBarriers[i].dstAccessMask;
            (void)c->cmd_pipeline_barrier_ex(req);
        }
    }
    if (bufferMemoryBarrierCount && pBufferMemoryBarriers) {
        for (uint32_t i = 0; i < bufferMemoryBarrierCount; ++i) {
            const auto& b = pBufferMemoryBarriers[i];
            pntvk::CmdPipelineBarrierExReq req{};
            req.device = obj->owner_device;
            req.cmd = obj->remote_handle;
            req.src_stage = srcStageMask;
            req.dst_stage = dstStageMask;
            req.dep_flags = depFlags;
            req.has_buf_barrier = 1;
            req.buf_src_access = b.srcAccessMask;
            req.buf_dst_access = b.dstAccessMask;
            req.buffer = b.buffer;
            req.offset = b.offset;
            req.size = b.size;
            (void)c->cmd_pipeline_barrier_ex(req);
        }
    }
    if (imageMemoryBarrierCount && pImageMemoryBarriers) {
        for (uint32_t i = 0; i < imageMemoryBarrierCount; ++i) {
            const auto& b = pImageMemoryBarriers[i];
            pntvk::CmdImageMemoryBarrierReq req{
                obj->owner_device, obj->remote_handle, b.image, srcStageMask, dstStageMask,
                b.srcAccessMask, b.dstAccessMask, b.oldLayout, b.newLayout,
                b.subresourceRange.aspectMask, b.subresourceRange.baseMipLevel, b.subresourceRange.levelCount,
                b.subresourceRange.baseArrayLayer, b.subresourceRange.layerCount, 0};
            (void)c->cmd_image_memory_barrier(req);
        }
    }
    if (!memoryBarrierCount && !bufferMemoryBarrierCount && !imageMemoryBarrierCount) {
        pntvk::CmdPipelineBarrierExReq req{};
        req.device = obj->owner_device;
        req.cmd = obj->remote_handle;
        req.src_stage = srcStageMask;
        req.dst_stage = dstStageMask;
        req.dep_flags = depFlags;
        (void)c->cmd_pipeline_barrier_ex(req);
    }
}

void VKAPI_CALL pnt_vkCmdPushConstants(VkInstance cmd, uint64_t layout, VkFlags stageFlags, uint32_t offset,
                                       uint32_t size, const void* pValues) {
    if (!cmd || !layout || !size || size > pntvk::kMaxPushConstantBytes || !pValues) {
        if (size > pntvk::kMaxPushConstantBytes)
            vk_diag_once("pc_limit", "vkCmdPushConstants DROPPED size=%u > max=%u", size, pntvk::kMaxPushConstantBytes);
        return;
    }
    pntvk::IcdClient* c = get_client();
    if (!c) return;
    auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
    pntvk::CmdPushConstantsReq req{};
    req.device = obj->owner_device;
    req.cmd = obj->remote_handle;
    req.layout = layout;
    req.stage_flags = stageFlags;
    req.offset = offset;
    req.size = size;
    std::memcpy(req.data, pValues, size);
    (void)c->cmd_push_constants(req);
}

void VKAPI_CALL pnt_vkCmdClearColorImage(VkInstance cmd, uint64_t image, uint32_t imageLayout, const float* pColor,
                                         uint32_t rangeCount, const VkImageSubresourceRangeAbi* pRanges) {
    if (!cmd || !image || !pColor || !rangeCount || !pRanges) return;
    pntvk::IcdClient* c = get_client();
    if (!c) return;
    auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
    for (uint32_t i = 0; i < rangeCount; ++i) {
        pntvk::CmdClearColorImageReq req{};
        req.device = obj->owner_device;
        req.cmd = obj->remote_handle;
        req.image = image;
        req.layout = imageLayout;
        req.aspect_mask = pRanges[i].aspectMask;
        req.base_mip = pRanges[i].baseMipLevel;
        req.level_count = pRanges[i].levelCount;
        req.base_layer = pRanges[i].baseArrayLayer;
        req.layer_count = pRanges[i].layerCount;
        std::memcpy(req.color, pColor, sizeof(req.color));
        (void)c->cmd_clear_color_image(req);
    }
}

struct VkImageBlitAbi {
    VkImageSubresourceLayersAbi srcSubresource;
    VkOffset3DAbi srcOffsets[2];
    VkImageSubresourceLayersAbi dstSubresource;
    VkOffset3DAbi dstOffsets[2];
};

void VKAPI_CALL pnt_vkCmdBlitImage(VkInstance cmd, uint64_t srcImage, uint32_t srcImageLayout,
                                   uint64_t dstImage, uint32_t dstImageLayout, uint32_t regionCount,
                                   const VkImageBlitAbi* pRegions, uint32_t filter) {
    if (!cmd || !srcImage || !dstImage || !regionCount || !pRegions) return;
    pntvk::IcdClient* c = get_client();
    if (!c) return;
    auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
    for (uint32_t i = 0; i < regionCount; ++i) {
        const auto& r = pRegions[i];
        pntvk::CmdBlitImageReq req{};
        req.device = obj->owner_device;
        req.cmd = obj->remote_handle;
        req.src_image = srcImage;
        req.dst_image = dstImage;
        req.src_layout = srcImageLayout;
        req.dst_layout = dstImageLayout;
        req.filter = filter;
        req.src_aspect = r.srcSubresource.aspectMask;
        req.src_mip = r.srcSubresource.mipLevel;
        req.src_base_layer = r.srcSubresource.baseArrayLayer;
        req.src_layer_count = r.srcSubresource.layerCount;
        req.dst_aspect = r.dstSubresource.aspectMask;
        req.dst_mip = r.dstSubresource.mipLevel;
        req.dst_base_layer = r.dstSubresource.baseArrayLayer;
        req.dst_layer_count = r.dstSubresource.layerCount;
        for (int k = 0; k < 2; ++k) {
            req.src_off[k][0] = r.srcOffsets[k].x;
            req.src_off[k][1] = r.srcOffsets[k].y;
            req.src_off[k][2] = r.srcOffsets[k].z;
            req.dst_off[k][0] = r.dstOffsets[k].x;
            req.dst_off[k][1] = r.dstOffsets[k].y;
            req.dst_off[k][2] = r.dstOffsets[k].z;
        }
        (void)c->cmd_blit_image(req);
    }
}

struct VkImageCopyAbi {
    VkImageSubresourceLayersAbi srcSubresource;
    VkOffset3DAbi srcOffset;
    VkImageSubresourceLayersAbi dstSubresource;
    VkOffset3DAbi dstOffset;
    VkExtent3DAbi extent;
};

void VKAPI_CALL pnt_vkCmdCopyImage(VkInstance cmd, uint64_t srcImage, uint32_t srcImageLayout,
                                   uint64_t dstImage, uint32_t dstImageLayout, uint32_t regionCount,
                                   const VkImageCopyAbi* pRegions) {
    if (!cmd || !srcImage || !dstImage || !regionCount || !pRegions) return;
    pntvk::IcdClient* c = get_client();
    if (!c) return;
    auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
    for (uint32_t i = 0; i < regionCount; ++i) {
        const auto& r = pRegions[i];
        pntvk::CmdCopyImageReq req{};
        req.device = obj->owner_device;
        req.cmd = obj->remote_handle;
        req.src_image = srcImage;
        req.dst_image = dstImage;
        req.src_layout = srcImageLayout;
        req.dst_layout = dstImageLayout;
        req.src_aspect = r.srcSubresource.aspectMask;
        req.src_mip = r.srcSubresource.mipLevel;
        req.src_base_layer = r.srcSubresource.baseArrayLayer;
        req.src_layer_count = r.srcSubresource.layerCount;
        req.src_x = r.srcOffset.x; req.src_y = r.srcOffset.y; req.src_z = r.srcOffset.z;
        req.dst_aspect = r.dstSubresource.aspectMask;
        req.dst_mip = r.dstSubresource.mipLevel;
        req.dst_base_layer = r.dstSubresource.baseArrayLayer;
        req.dst_layer_count = r.dstSubresource.layerCount;
        req.dst_x = r.dstOffset.x; req.dst_y = r.dstOffset.y; req.dst_z = r.dstOffset.z;
        req.width = r.extent.width; req.height = r.extent.height; req.depth = r.extent.depth;
        (void)c->cmd_copy_image(req);
    }
}

VkResult VKAPI_CALL pnt_vkResetCommandBuffer(VkInstance cmd, VkFlags flags) {
    if (!cmd) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
    return c->reset_command_buffer(obj->owner_device, obj->remote_handle, flags) ? VK_SUCCESS : VK_ERROR_DEVICE_LOST;
}

VkResult VKAPI_CALL pnt_vkCreatePipelineCache(VkInstance device, const void*, const void*, uint64_t* pCache) {
    if (!device || !pCache) return VK_ERROR_INITIALIZATION_FAILED;
    std::lock_guard lk(g_wsi_mu);
    *pCache = g_next_cache_id++;
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkDestroyPipelineCache(VkInstance, uint64_t, const void*) {}

VkResult VKAPI_CALL pnt_vkGetPipelineCacheData(VkInstance, uint64_t, size_t* pDataSize, void*) {
    if (pDataSize) *pDataSize = 0;
    return VK_SUCCESS;
}

VkResult VKAPI_CALL pnt_vkMergePipelineCaches(VkInstance, uint64_t, uint32_t, const uint64_t*) {
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkGetRenderAreaGranularity(VkInstance, uint64_t, VkExtent2DAbi* pGranularity) {
    if (pGranularity) *pGranularity = {1, 1};
}

void VKAPI_CALL pnt_vkCmdNextSubpass(VkInstance, uint32_t c) {
    vk_diag_once("stub_next_subpass", "STUBBED vkCmdNextSubpass contents=%u", c);
}
void VKAPI_CALL pnt_vkCmdBeginRenderPass2(VkInstance cmd, const VkRenderPassBeginInfoAbi* bi, const VkSubpassBeginInfoAbi* sbi) {
    pnt_vkCmdBeginRenderPass(cmd, bi, sbi ? sbi->contents : 0u);
}
void VKAPI_CALL pnt_vkCmdNextSubpass2(VkInstance cmd, const VkSubpassBeginInfoAbi* sbi, const void*) {
    pnt_vkCmdNextSubpass(cmd, sbi ? sbi->contents : 0u);
}
void VKAPI_CALL pnt_vkCmdEndRenderPass2(VkInstance cmd, const void*) {
    pnt_vkCmdEndRenderPass(cmd);
}
void VKAPI_CALL pnt_vkCmdSetLineWidth(VkInstance cmd, float w) {
    if (!cmd) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
        pntvk::CmdSetDynamicStateReq req{obj->owner_device, obj->remote_handle, 0u, 0u, 0u, 0u, {w, 0.f, 0.f, 0.f}};
        (void)c->cmd_set_dynamic_state(req);
    }
}
void VKAPI_CALL pnt_vkCmdSetDepthBias(VkInstance cmd, float cf, float cl, float sf) {
    if (!cmd) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
        pntvk::CmdSetDynamicStateReq req{obj->owner_device, obj->remote_handle, 1u, 0u, 0u, 0u, {cf, cl, sf, 0.f}};
        (void)c->cmd_set_dynamic_state(req);
    }
}
void VKAPI_CALL pnt_vkCmdSetBlendConstants(VkInstance cmd, const float bc[4]) {
    if (!cmd || !bc) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
        pntvk::CmdSetDynamicStateReq req{obj->owner_device, obj->remote_handle, 2u, 0u, 0u, 0u, {bc[0], bc[1], bc[2], bc[3]}};
        (void)c->cmd_set_dynamic_state(req);
    }
}
void VKAPI_CALL pnt_vkCmdSetStencilCompareMask(VkInstance cmd, VkFlags f, uint32_t m) {
    if (!cmd) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
        pntvk::CmdSetDynamicStateReq req{obj->owner_device, obj->remote_handle, 4u, f, m, 0u, {}};
        (void)c->cmd_set_dynamic_state(req);
    }
}
void VKAPI_CALL pnt_vkCmdSetStencilWriteMask(VkInstance cmd, VkFlags f, uint32_t m) {
    if (!cmd) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
        pntvk::CmdSetDynamicStateReq req{obj->owner_device, obj->remote_handle, 5u, f, m, 0u, {}};
        (void)c->cmd_set_dynamic_state(req);
    }
}
void VKAPI_CALL pnt_vkCmdSetStencilReference(VkInstance cmd, VkFlags f, uint32_t r) {
    if (!cmd) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
        pntvk::CmdSetDynamicStateReq req{obj->owner_device, obj->remote_handle, 6u, f, r, 0u, {}};
        (void)c->cmd_set_dynamic_state(req);
    }
}
void VKAPI_CALL pnt_vkCmdSetDepthBounds(VkInstance cmd, float lo, float hi) {
    if (!cmd) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
        pntvk::CmdSetDynamicStateReq req{obj->owner_device, obj->remote_handle, 3u, 0u, 0u, 0u, {lo, hi, 0.f, 0.f}};
        (void)c->cmd_set_dynamic_state(req);
    }
}

struct VkClearAttachmentAbi {
    VkFlags aspectMask;
    uint32_t colorAttachment;
    uint32_t clearValue[4];
};
struct VkClearRectAbi {
    VkRect2DAbi rect;
    uint32_t baseArrayLayer;
    uint32_t layerCount;
};
struct VkClearDepthStencilValueAbi {
    float depth;
    uint32_t stencil;
};
struct VkImageResolveAbi {
    VkImageSubresourceLayersAbi srcSubresource;
    VkOffset3DAbi srcOffset;
    VkImageSubresourceLayersAbi dstSubresource;
    VkOffset3DAbi dstOffset;
    VkExtent3DAbi extent;
};
struct VkComputePipelineCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    VkPipelineShaderStageCreateInfoAbi stage;
    uint64_t layout;
    uint64_t basePipelineHandle;
    int32_t basePipelineIndex;
};
struct VkBufferViewCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    uint64_t buffer;
    uint32_t format;
    VkDeviceSize offset;
    VkDeviceSize range;
};
struct VkQueryPoolCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    uint32_t queryType;
    uint32_t queryCount;
    VkFlags pipelineStatistics;
};

void VKAPI_CALL pnt_vkCmdClearAttachments(VkInstance cmd, uint32_t attachmentCount, const VkClearAttachmentAbi* pAttachments,
                                          uint32_t rectCount, const VkClearRectAbi* pRects) {
    if (!cmd || !attachmentCount || !pAttachments || !rectCount || !pRects) return;
    if (attachmentCount > pntvk::kMaxAttachments || rectCount > pntvk::kMaxAttachments) {
        vk_diag_once("clear_att_lim", "vkCmdClearAttachments DROPPED att=%u rect=%u", attachmentCount, rectCount);
        return;
    }
    pntvk::IcdClient* c = get_client();
    if (!c) return;
    auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
    pntvk::CmdClearAttachmentsReq req{};
    req.device = obj->owner_device;
    req.cmd = obj->remote_handle;
    req.attachment_count = attachmentCount;
    req.rect_count = rectCount;
    for (uint32_t i = 0; i < attachmentCount; ++i) {
        req.attachments[i].aspect_mask = pAttachments[i].aspectMask;
        req.attachments[i].color_attachment = pAttachments[i].colorAttachment;
        std::memcpy(req.attachments[i].clear_value, pAttachments[i].clearValue, sizeof(req.attachments[i].clear_value));
    }
    for (uint32_t i = 0; i < rectCount; ++i) {
        req.rects[i] = {pRects[i].rect.offset.x, pRects[i].rect.offset.y,
                        pRects[i].rect.extent.width, pRects[i].rect.extent.height,
                        pRects[i].baseArrayLayer, pRects[i].layerCount};
    }
    (void)c->cmd_clear_attachments(req);
}

void VKAPI_CALL pnt_vkCmdClearDepthStencilImage(VkInstance cmd, uint64_t image, uint32_t layout,
                                                const VkClearDepthStencilValueAbi* pDepthStencil,
                                                uint32_t rangeCount, const VkImageSubresourceRangeAbi* pRanges) {
    if (!cmd || !image || !pDepthStencil || !rangeCount || !pRanges) return;
    pntvk::IcdClient* c = get_client();
    if (!c) return;
    auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
    for (uint32_t i = 0; i < rangeCount; ++i) {
        pntvk::CmdClearDepthStencilImageReq req{
            obj->owner_device, obj->remote_handle, image, layout,
            pDepthStencil->depth, pDepthStencil->stencil,
            pRanges[i].aspectMask, pRanges[i].baseMipLevel, pRanges[i].levelCount,
            pRanges[i].baseArrayLayer, pRanges[i].layerCount};
        (void)c->cmd_clear_depth_stencil_image(req);
    }
}

void VKAPI_CALL pnt_vkCmdResolveImage(VkInstance cmd, uint64_t srcImage, uint32_t srcLayout,
                                      uint64_t dstImage, uint32_t dstLayout,
                                      uint32_t regionCount, const VkImageResolveAbi* pRegions) {
    if (!cmd || !srcImage || !dstImage || !regionCount || !pRegions) return;
    pntvk::IcdClient* c = get_client();
    if (!c) return;
    auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
    for (uint32_t i = 0; i < regionCount; ++i) {
        const auto& r = pRegions[i];
        pntvk::CmdResolveImageReq req{};
        req.device = obj->owner_device;
        req.cmd = obj->remote_handle;
        req.src_image = srcImage;
        req.dst_image = dstImage;
        req.src_layout = srcLayout;
        req.dst_layout = dstLayout;
        req.src_aspect = r.srcSubresource.aspectMask;
        req.src_mip = r.srcSubresource.mipLevel;
        req.src_base_layer = r.srcSubresource.baseArrayLayer;
        req.src_layer_count = r.srcSubresource.layerCount;
        req.src_x = r.srcOffset.x; req.src_y = r.srcOffset.y; req.src_z = r.srcOffset.z;
        req.dst_aspect = r.dstSubresource.aspectMask;
        req.dst_mip = r.dstSubresource.mipLevel;
        req.dst_base_layer = r.dstSubresource.baseArrayLayer;
        req.dst_layer_count = r.dstSubresource.layerCount;
        req.dst_x = r.dstOffset.x; req.dst_y = r.dstOffset.y; req.dst_z = r.dstOffset.z;
        req.width = r.extent.width; req.height = r.extent.height; req.depth = r.extent.depth;
        (void)c->cmd_resolve_image(req);
    }
}

void VKAPI_CALL pnt_vkCmdFillBuffer(VkInstance cmd, uint64_t dstBuffer, VkDeviceSize dstOffset, VkDeviceSize size, uint32_t data) {
    if (!cmd || !dstBuffer) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
        pntvk::CmdFillBufferReq req{obj->owner_device, obj->remote_handle, dstBuffer, dstOffset, size, data, 0};
        (void)c->cmd_fill_buffer(req);
    }
}

void VKAPI_CALL pnt_vkCmdUpdateBuffer(VkInstance cmd, uint64_t dstBuffer, VkDeviceSize dstOffset, VkDeviceSize dataSize, const void* pData) {
    if (!cmd || !dstBuffer || !dataSize || !pData) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
        const auto* bytes = static_cast<const uint8_t*>(pData);
        constexpr uint64_t kChunk = 32768;
        for (uint64_t off = 0; off < dataSize; off += kChunk) {
            const uint32_t n = static_cast<uint32_t>(std::min<uint64_t>(kChunk, dataSize - off));
            (void)c->cmd_update_buffer(obj->owner_device, obj->remote_handle, dstBuffer, dstOffset + off, bytes + off, n);
        }
    }
}

VkResult VKAPI_CALL pnt_vkCreateComputePipelines(VkInstance device, uint64_t, uint32_t createInfoCount,
                                                 const VkComputePipelineCreateInfoAbi* pCreateInfos,
                                                 const void*, uint64_t* pPipelines) {
    if (!device || !createInfoCount || !pCreateInfos || !pPipelines) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    for (uint32_t i = 0; i < createInfoCount; ++i) {
        if (pCreateInfos[i].stage.pSpecializationInfo) {
            struct SpAbi { uint32_t n; const void* e; size_t sz; const void* d; };
            const auto* sp = reinterpret_cast<const SpAbi*>(pCreateInfos[i].stage.pSpecializationInfo);
            vk_diag_once("cp_spec_" + std::to_string(sp->n) + "_" + std::to_string(sp->sz),
                         "vkCreateComputePipelines pSpecializationInfo entries=%u dataSize=%zu", sp->n, sp->sz);
        }
        pntvk::CreateComputePipelineReq req{};
        req.device = dev->remote_handle;
        req.layout = pCreateInfos[i].layout;
        req.shader = pCreateInfos[i].stage.module;
        if (pCreateInfos[i].stage.pName) std::strncpy(req.entry, pCreateInfos[i].stage.pName, sizeof(req.entry) - 1);
        pntvk::u64 h = 0;
        if (!c->create_compute_pipeline(req, h)) {
            for (uint32_t j = 0; j < i; ++j) {
                (void)c->destroy_pipeline(dev->remote_handle, pPipelines[j]);
                pPipelines[j] = 0;
            }
            return VK_ERROR_INITIALIZATION_FAILED;
        }
        pPipelines[i] = h;
    }
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkCmdDispatch(VkInstance cmd, uint32_t gx, uint32_t gy, uint32_t gz) {
    if (!cmd) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
        pntvk::CmdDispatchReq req{obj->owner_device, obj->remote_handle, gx, gy, gz, 0};
        (void)c->cmd_dispatch(req);
    }
}

void VKAPI_CALL pnt_vkCmdDispatchIndirect(VkInstance cmd, uint64_t buffer, VkDeviceSize offset) {
    if (!cmd || !buffer) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
        pntvk::CmdIndirectReq req{obj->owner_device, obj->remote_handle, buffer, offset, 0, 0};
        (void)c->cmd_dispatch_indirect(req);
    }
}

void VKAPI_CALL pnt_vkCmdDrawIndirect(VkInstance cmd, uint64_t buffer, VkDeviceSize offset, uint32_t drawCount, uint32_t stride) {
    if (!cmd || !buffer) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
        pntvk::CmdIndirectReq req{obj->owner_device, obj->remote_handle, buffer, offset, drawCount, stride};
        (void)c->cmd_draw_indirect(req);
    }
}

void VKAPI_CALL pnt_vkCmdDrawIndexedIndirect(VkInstance cmd, uint64_t buffer, VkDeviceSize offset, uint32_t drawCount, uint32_t stride) {
    if (!cmd || !buffer) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
        pntvk::CmdIndirectReq req{obj->owner_device, obj->remote_handle, buffer, offset, drawCount, stride};
        (void)c->cmd_draw_indexed_indirect(req);
    }
}

VkResult VKAPI_CALL pnt_vkCreateBufferView(VkInstance device, const VkBufferViewCreateInfoAbi* ci, const void*, uint64_t* pView) {
    if (!device || !ci || !pView) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::CreateBufferViewReq req{dev->remote_handle, ci->buffer, ci->format, 0, ci->offset, ci->range};
    pntvk::u64 h = 0;
    if (!c->create_buffer_view(req, h)) return VK_ERROR_INITIALIZATION_FAILED;
    *pView = h;
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkDestroyBufferView(VkInstance device, uint64_t view, const void*) {
    if (!device || !view) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* dev = reinterpret_cast<DispatchableObject*>(device);
        (void)c->destroy_buffer_view(dev->remote_handle, view);
    }
}

VkResult VKAPI_CALL pnt_vkCreateQueryPool(VkInstance device, const VkQueryPoolCreateInfoAbi* ci, const void*, uint64_t* pPool) {
    if (!device || !ci || !pPool) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::CreateQueryPoolReq req{dev->remote_handle, ci->queryType, ci->queryCount, ci->pipelineStatistics, 0};
    pntvk::u64 h = 0;
    if (!c->create_query_pool(req, h)) return VK_ERROR_INITIALIZATION_FAILED;
    *pPool = h;
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkDestroyQueryPool(VkInstance device, uint64_t pool, const void*) {
    if (!device || !pool) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* dev = reinterpret_cast<DispatchableObject*>(device);
        (void)c->destroy_query_pool(dev->remote_handle, pool);
    }
}

VkResult VKAPI_CALL pnt_vkGetQueryPoolResults(VkInstance device, uint64_t pool, uint32_t firstQuery, uint32_t queryCount,
                                              size_t dataSize, void* pData, VkDeviceSize stride, VkFlags flags) {
    if (!device || !pool || !pData) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::GetQueryPoolResultsReq req{dev->remote_handle, pool, firstQuery, queryCount, stride, flags, static_cast<pntvk::u32>(dataSize)};
    pntvk::i32 res = VK_ERROR_DEVICE_LOST;
    return c->get_query_pool_results(req, pData, static_cast<pntvk::u32>(dataSize), res) ? res : VK_ERROR_DEVICE_LOST;
}

void VKAPI_CALL pnt_vkCmdResetQueryPool(VkInstance cmd, uint64_t pool, uint32_t firstQuery, uint32_t queryCount) {
    if (!cmd || !pool) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
        pntvk::CmdQueryReq req{obj->owner_device, obj->remote_handle, pool, firstQuery, queryCount};
        (void)c->cmd_reset_query_pool(req);
    }
}

void VKAPI_CALL pnt_vkCmdBeginQuery(VkInstance cmd, uint64_t pool, uint32_t query, VkFlags flags) {
    if (!cmd || !pool) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
        pntvk::CmdQueryReq req{obj->owner_device, obj->remote_handle, pool, query, flags};
        (void)c->cmd_begin_query(req);
    }
}

void VKAPI_CALL pnt_vkCmdEndQuery(VkInstance cmd, uint64_t pool, uint32_t query) {
    if (!cmd || !pool) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
        pntvk::CmdQueryReq req{obj->owner_device, obj->remote_handle, pool, query, 0};
        (void)c->cmd_end_query(req);
    }
}

void VKAPI_CALL pnt_vkCmdWriteTimestamp(VkInstance cmd, VkFlags pipelineStage, uint64_t pool, uint32_t query) {
    if (!cmd || !pool) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* obj = reinterpret_cast<DispatchableObject*>(cmd);
        pntvk::CmdQueryReq req{obj->owner_device, obj->remote_handle, pool, query, pipelineStage};
        (void)c->cmd_write_timestamp(req);
    }
}
void VKAPI_CALL pnt_vkGetDeviceMemoryCommitment(VkInstance, uint64_t, VkDeviceSize* pBytes) {
    if (pBytes) *pBytes = 0;
}

VkResult VKAPI_CALL pnt_vkRunTriangleTest(VkPhysicalDevice physicalDevice, pntvk::TriangleTestPayload* pOut) {
    if (!physicalDevice || !pOut) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* obj = reinterpret_cast<DispatchableObject*>(physicalDevice);
    if (!c->run_triangle_test(obj->remote_handle, *pOut)) return VK_ERROR_DEVICE_LOST;
    return pOut->ok ? VK_SUCCESS : (pOut->vk_result ? pOut->vk_result : VK_ERROR_INITIALIZATION_FAILED);
}

PFN_vkVoidFunction lookup_proc(const char* name);

PFN_vkVoidFunction VKAPI_CALL pnt_vkGetDeviceProcAddr(VkInstance, const char* pName) {
    return lookup_proc(pName);
}

void VKAPI_CALL pnt_vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice pd, uint32_t format, void* pFormatProperties) {
    if (!pFormatProperties) return;
    std::memset(pFormatProperties, 0, 12);
    pntvk::IcdClient* c = get_client();
    if (!c || !pd) return;
    pntvk::FormatPropertiesPayload fp{};
    if (c->get_physical_device_format_properties(handle_of(pd), format, fp)) {
        auto* out = reinterpret_cast<uint32_t*>(pFormatProperties);
        out[0] = fp.linear_tiling;
        out[1] = fp.optimal_tiling;
        out[2] = fp.buffer;
    }
}

struct VkImageFormatPropertiesAbi {
    VkExtent3DAbi maxExtent;
    uint32_t maxMipLevels;
    uint32_t maxArrayLayers;
    uint32_t sampleCounts;
    VkDeviceSize maxResourceSize;
};
static_assert(sizeof(VkImageFormatPropertiesAbi) == 32);

VkResult VKAPI_CALL pnt_vkGetPhysicalDeviceImageFormatProperties(VkPhysicalDevice pd, uint32_t format, uint32_t type,
                                                                 uint32_t tiling, VkFlags usage, VkFlags flags,
                                                                 VkImageFormatPropertiesAbi* pImageFormatProperties) {
    if (!pImageFormatProperties) return VK_ERROR_INITIALIZATION_FAILED;
    std::memset(pImageFormatProperties, 0, sizeof(*pImageFormatProperties));
    pntvk::IcdClient* c = get_client();
    if (!c || !pd) return VK_ERROR_DEVICE_LOST;
    pntvk::GetImageFormatPropertiesReq req{handle_of(pd), format, type, tiling, usage, flags, 0};
    pntvk::ImageFormatPropertiesPayload out{};
    if (!c->get_physical_device_image_format_properties(req, out)) return VK_ERROR_DEVICE_LOST;
    pImageFormatProperties->maxExtent = {out.max_width, out.max_height, out.max_depth};
    pImageFormatProperties->maxMipLevels = out.max_mip_levels;
    pImageFormatProperties->maxArrayLayers = out.max_array_layers;
    pImageFormatProperties->sampleCounts = out.sample_counts;
    pImageFormatProperties->maxResourceSize = out.max_resource_size;
    return out.vk_result;
}

void VKAPI_CALL pnt_vkGetPhysicalDeviceSparseImageFormatProperties(VkPhysicalDevice, uint32_t, uint32_t, uint32_t,
                                                                   VkFlags, uint32_t, uint32_t* pPropertyCount, void*) {
    if (pPropertyCount) *pPropertyCount = 0;
}

VkResult VKAPI_CALL pnt_vkEnumerateDeviceExtensionProperties(VkPhysicalDevice pd, const char* pLayerName, uint32_t* pCount,
                                                             VkExtensionProperties* pProps) {
    if (pLayerName) return VK_ERROR_EXTENSION_NOT_PRESENT;
    if (!pCount) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c || !pd) {
        *pCount = 0;
        return VK_SUCCESS;
    }
    std::vector<pntvk::ExtensionPropertyPayload> exts;
    if (!c->enumerate_device_extensions(handle_of(pd), exts)) return VK_ERROR_DEVICE_LOST;
    if (!pProps) {
        *pCount = static_cast<uint32_t>(exts.size());
        return VK_SUCCESS;
    }
    const uint32_t copy = std::min<uint32_t>(*pCount, static_cast<uint32_t>(exts.size()));
    for (uint32_t i = 0; i < copy; ++i) {
        std::memset(&pProps[i], 0, sizeof(VkExtensionProperties));
        std::strncpy(pProps[i].extensionName, exts[i].name, sizeof(pProps[i].extensionName) - 1);
        pProps[i].specVersion = exts[i].spec_version;
    }
    *pCount = copy;
    return copy < exts.size() ? VK_INCOMPLETE : VK_SUCCESS;
}

VkResult VKAPI_CALL pnt_vkEnumerateDeviceLayerProperties(VkPhysicalDevice, uint32_t* pCount, void*) {
    if (pCount) *pCount = 0;
    return VK_SUCCESS;
}

// Vulkan 1.1 / KHR *2 wrappers so vulkaninfo and modern Vulkan 1.1 apps work cleanly.
struct VkPhysicalDeviceProperties2Abi { uint32_t sType; void* pNext; VkPhysicalDeviceProperties properties; };
struct VkPhysicalDeviceFeatures2Abi { uint32_t sType; void* pNext; VkPhysicalDeviceFeatures features; };
struct VkPhysicalDeviceMemoryProperties2Abi { uint32_t sType; void* pNext; VkPhysicalDeviceMemoryProperties memoryProperties; };
struct VkQueueFamilyProperties2Abi { uint32_t sType; void* pNext; VkQueueFamilyProperties queueFamilyProperties; };
struct VkFormatProperties2Abi { uint32_t sType; void* pNext; uint32_t linear, optimal, buffer; };
struct VkPhysicalDeviceImageFormatInfo2Abi { uint32_t sType; const void* pNext; uint32_t format, type, tiling; VkFlags usage, flags; };
struct VkImageFormatProperties2Abi { uint32_t sType; void* pNext; VkImageFormatPropertiesAbi imageFormatProperties; };
struct VkPhysicalDeviceGroupPropertiesAbi { uint32_t sType; void* pNext; uint32_t physicalDeviceCount; VkPhysicalDevice physicalDevices[32]; VkBool32 subsetAllocation; };
struct VkDeviceQueueInfo2Abi { uint32_t sType; const void* pNext; VkFlags flags; uint32_t queueFamilyIndex; uint32_t queueIndex; };
struct VkBufferMemoryRequirementsInfo2Abi { uint32_t sType; const void* pNext; uint64_t buffer; };
struct VkImageMemoryRequirementsInfo2Abi { uint32_t sType; const void* pNext; uint64_t image; };
struct VkMemoryRequirements2Abi { uint32_t sType; void* pNext; VkMemoryRequirementsAbi memoryRequirements; };
struct VkBindBufferMemoryInfoAbi { uint32_t sType; const void* pNext; uint64_t buffer; uint64_t memory; VkDeviceSize memoryOffset; };
struct VkBindImageMemoryInfoAbi { uint32_t sType; const void* pNext; uint64_t image; uint64_t memory; VkDeviceSize memoryOffset; };

void VKAPI_CALL pnt_vkGetPhysicalDeviceProperties2(VkPhysicalDevice pd, VkPhysicalDeviceProperties2Abi* pProps) {
    if (!pProps) return;
    pnt_vkGetPhysicalDeviceProperties(pd, &pProps->properties);
    if (!pProps->pNext) return;
    pntvk::IcdClient* c = get_client();
    pntvk::ExtendedFeaturesPayload ext{};
    if (!c || !c->get_physical_device_extended_features(handle_of(pd), ext)) return;
    for (auto* node = reinterpret_cast<VkBaseOutStructureAbi*>(pProps->pNext); node; node = node->pNext) {
        if (node->sType == 1000207001u) {  // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_PROPERTIES
            auto* tsp = reinterpret_cast<VkPhysicalDeviceTimelineSemaphorePropertiesAbi*>(node);
            tsp->maxTimelineSemaphoreValueDifference = ext.max_timeline_semaphore_value_difference;
        } else if (node->sType == 1000196000u) {  // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES
            auto* dp = reinterpret_cast<VkPhysicalDeviceDriverPropertiesAbi*>(node);
            dp->driverID = ext.driver_id;
            std::memcpy(dp->driverName, ext.driver_name, sizeof(dp->driverName));
            std::memcpy(dp->driverInfo, ext.driver_info, sizeof(dp->driverInfo));
            std::memcpy(dp->conformanceVersion, ext.conformance, sizeof(dp->conformanceVersion));
        } else if (node->sType == 1000199000u) {  // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_STENCIL_RESOLVE_PROPERTIES
            auto* dsr = reinterpret_cast<VkPhysicalDeviceDepthStencilResolvePropertiesAbi*>(node);
            dsr->supportedDepthResolveModes = ext.supported_depth_resolve_modes;
            dsr->supportedStencilResolveModes = ext.supported_stencil_resolve_modes;
            dsr->independentResolveNone = ext.independent_resolve_none;
            dsr->independentResolve = ext.independent_resolve;
        }
    }
}
void VKAPI_CALL pnt_vkGetPhysicalDeviceFeatures2(VkPhysicalDevice pd, VkPhysicalDeviceFeatures2Abi* pFeats) {
    if (!pFeats) return;
    pnt_vkGetPhysicalDeviceFeatures(pd, &pFeats->features);
    if (!pFeats->pNext) return;
    pntvk::IcdClient* c = get_client();
    pntvk::ExtendedFeaturesPayload ext{};
    if (!c || !c->get_physical_device_extended_features(handle_of(pd), ext)) return;
    for (auto* node = reinterpret_cast<VkBaseOutStructureAbi*>(pFeats->pNext); node; node = node->pNext) {
        switch (node->sType) {
        case 1000044003u: {  // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES
            auto* dr = reinterpret_cast<VkPhysicalDeviceDynamicRenderingFeaturesAbi*>(node);
            dr->dynamicRendering = ext.dynamic_rendering;
            break;
        }
        case 1000207000u: {  // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES
            auto* ts = reinterpret_cast<VkPhysicalDeviceTimelineSemaphoreFeaturesAbi*>(node);
            ts->timelineSemaphore = ext.timeline_semaphore;
            break;
        }
        case 1000257000u: {  // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES
            auto* bda = reinterpret_cast<VkPhysicalDeviceBufferDeviceAddressFeaturesAbi*>(node);
            bda->bufferDeviceAddress = ext.buffer_device_address;
            bda->bufferDeviceAddressCaptureReplay = ext.buffer_device_address_capture_replay;
            bda->bufferDeviceAddressMultiDevice = ext.buffer_device_address_multi_device;
            break;
        }
        case 1000241000u: {  // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SEPARATE_DEPTH_STENCIL_LAYOUTS_FEATURES
            auto* sd = reinterpret_cast<VkPhysicalDeviceSeparateDepthStencilLayoutsFeaturesAbi*>(node);
            sd->separateDepthStencilLayouts = ext.separate_depth_stencil_layouts;
            break;
        }
        case 1000221000u: {  // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SCALAR_BLOCK_LAYOUT_FEATURES
            auto* sbl = reinterpret_cast<VkPhysicalDeviceScalarBlockLayoutFeaturesAbi*>(node);
            sbl->scalarBlockLayout = ext.scalar_block_layout;
            break;
        }
        case 51u: {  // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES
            auto* v12 = reinterpret_cast<VkPhysicalDeviceVulkan12FeaturesAbi*>(node);
            std::memset(v12->fields, 0, sizeof(v12->fields));
            v12->fields[31] = ext.scalar_block_layout;
            v12->fields[35] = ext.separate_depth_stencil_layouts;
            v12->fields[37] = ext.timeline_semaphore;
            v12->fields[38] = ext.buffer_device_address;
            v12->fields[39] = ext.buffer_device_address_capture_replay;
            v12->fields[40] = ext.buffer_device_address_multi_device;
            break;
        }
        case 53u: {  // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES
            auto* v13 = reinterpret_cast<VkPhysicalDeviceVulkan13FeaturesAbi*>(node);
            std::memset(v13->fields, 0, sizeof(v13->fields));
            v13->fields[12] = ext.dynamic_rendering;
            break;
        }
        default:
            break;
        }
    }
}
void VKAPI_CALL pnt_vkGetPhysicalDeviceMemoryProperties2(VkPhysicalDevice pd, VkPhysicalDeviceMemoryProperties2Abi* pMem) {
    if (!pMem) return;
    pnt_vkGetPhysicalDeviceMemoryProperties(pd, &pMem->memoryProperties);
}
void VKAPI_CALL pnt_vkGetPhysicalDeviceQueueFamilyProperties2(VkPhysicalDevice pd, uint32_t* pCount, VkQueueFamilyProperties2Abi* pProps) {
    if (!pCount) return;
    if (!pProps) {
        pnt_vkGetPhysicalDeviceQueueFamilyProperties(pd, pCount, nullptr);
        return;
    }
    uint32_t n = *pCount;
    std::vector<VkQueueFamilyProperties> tmp(n);
    pnt_vkGetPhysicalDeviceQueueFamilyProperties(pd, &n, tmp.data());
    for (uint32_t i = 0; i < n; ++i) pProps[i].queueFamilyProperties = tmp[i];
    *pCount = n;
}
void VKAPI_CALL pnt_vkGetPhysicalDeviceFormatProperties2(VkPhysicalDevice pd, uint32_t format, VkFormatProperties2Abi* pProps) {
    if (!pProps) return;
    pnt_vkGetPhysicalDeviceFormatProperties(pd, format, &pProps->linear);
}
VkResult VKAPI_CALL pnt_vkGetPhysicalDeviceImageFormatProperties2(VkPhysicalDevice pd, const VkPhysicalDeviceImageFormatInfo2Abi* info,
                                                                  VkImageFormatProperties2Abi* out) {
    if (!info || !out) return VK_ERROR_INITIALIZATION_FAILED;
    return pnt_vkGetPhysicalDeviceImageFormatProperties(pd, info->format, info->type, info->tiling, info->usage, info->flags,
                                                        &out->imageFormatProperties);
}
void VKAPI_CALL pnt_vkGetPhysicalDeviceSparseImageFormatProperties2(VkPhysicalDevice, const void*, uint32_t* pCount, void*) {
    if (pCount) *pCount = 0;
}
VkResult VKAPI_CALL pnt_vkEnumeratePhysicalDeviceGroups(VkInstance instance, uint32_t* pCount, VkPhysicalDeviceGroupPropertiesAbi* pGroups) {
    if (!pCount) return VK_ERROR_INITIALIZATION_FAILED;
    uint32_t dev_count = 0;
    VkResult r = pnt_vkEnumeratePhysicalDevices(instance, &dev_count, nullptr);
    if (r != VK_SUCCESS) return r;
    if (!pGroups) {
        *pCount = dev_count;
        return VK_SUCCESS;
    }
    std::vector<VkPhysicalDevice> devs(dev_count);
    r = pnt_vkEnumeratePhysicalDevices(instance, &dev_count, devs.data());
    if (r != VK_SUCCESS && r != VK_INCOMPLETE) return r;
    const uint32_t copy = std::min<uint32_t>(*pCount, dev_count);
    for (uint32_t i = 0; i < copy; ++i) {
        pGroups[i].physicalDeviceCount = 1;
        pGroups[i].physicalDevices[0] = devs[i];
        pGroups[i].subsetAllocation = 0;
    }
    *pCount = copy;
    return copy < dev_count ? VK_INCOMPLETE : VK_SUCCESS;
}
void VKAPI_CALL pnt_vkGetDeviceQueue2(VkInstance device, const VkDeviceQueueInfo2Abi* info, VkInstance* pQueue) {
    if (!info) return;
    pnt_vkGetDeviceQueue(device, info->queueFamilyIndex, info->queueIndex, pQueue);
}
static void fill_dedicated_requirements(void* pNext) {
    struct VkMemoryDedicatedRequirementsAbi {
        uint32_t sType;
        void* pNext;
        VkBool32 prefersDedicatedAllocation;
        VkBool32 requiresDedicatedAllocation;
    };
    for (auto* node = reinterpret_cast<VkBaseOutStructureAbi*>(pNext); node; node = node->pNext) {
        if (node->sType == 1000127000u) {  // VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS
            auto* dr = reinterpret_cast<VkMemoryDedicatedRequirementsAbi*>(node);
            dr->prefersDedicatedAllocation = 0;
            dr->requiresDedicatedAllocation = 0;
        }
    }
}
void VKAPI_CALL pnt_vkGetBufferMemoryRequirements2(VkInstance device, const VkBufferMemoryRequirementsInfo2Abi* info,
                                                   VkMemoryRequirements2Abi* out) {
    if (!info || !out) return;
    pnt_vkGetBufferMemoryRequirements(device, info->buffer, &out->memoryRequirements);
    fill_dedicated_requirements(out->pNext);
}
void VKAPI_CALL pnt_vkGetImageMemoryRequirements2(VkInstance device, const VkImageMemoryRequirementsInfo2Abi* info,
                                                  VkMemoryRequirements2Abi* out) {
    if (!info || !out) return;
    pnt_vkGetImageMemoryRequirements(device, info->image, &out->memoryRequirements);
    fill_dedicated_requirements(out->pNext);
}
void VKAPI_CALL pnt_vkGetImageSparseMemoryRequirements(VkInstance, uint64_t, uint32_t* pCount, void*) {
    if (pCount) *pCount = 0;
}
void VKAPI_CALL pnt_vkGetImageSparseMemoryRequirements2(VkInstance, const void*, uint32_t* pCount, void*) {
    if (pCount) *pCount = 0;
}
uint64_t VKAPI_CALL pnt_vkGetBufferOpaqueCaptureAddress(VkInstance, const void*) {
    return 0;
}
uint64_t VKAPI_CALL pnt_vkGetDeviceMemoryOpaqueCaptureAddress(VkInstance, const void*) {
    return 0;
}
void VKAPI_CALL pnt_vkGetPhysicalDeviceExternalBufferProperties(VkPhysicalDevice, const void*, void* pOut) {
    struct VkExternalBufferPropertiesAbi {
        uint32_t sType;
        void* pNext;
        uint32_t externalMemoryFeatures;
        uint32_t exportFromImportedHandleTypes;
        uint32_t compatibleHandleTypes;
    };
    if (!pOut) return;
    auto* p = reinterpret_cast<VkExternalBufferPropertiesAbi*>(pOut);
    p->externalMemoryFeatures = 0;
    p->exportFromImportedHandleTypes = 0;
    p->compatibleHandleTypes = 0;
}
void VKAPI_CALL pnt_vkGetPhysicalDeviceExternalSemaphoreProperties(VkPhysicalDevice, const void*, void* pOut) {
    struct VkExternalSemaphorePropertiesAbi {
        uint32_t sType;
        void* pNext;
        uint32_t exportFromImportedHandleTypes;
        uint32_t compatibleHandleTypes;
        uint32_t externalSemaphoreFeatures;
    };
    if (!pOut) return;
    auto* p = reinterpret_cast<VkExternalSemaphorePropertiesAbi*>(pOut);
    p->exportFromImportedHandleTypes = 0;
    p->compatibleHandleTypes = 0;
    p->externalSemaphoreFeatures = 0;
}
void VKAPI_CALL pnt_vkGetPhysicalDeviceExternalFenceProperties(VkPhysicalDevice, const void*, void* pOut) {
    struct VkExternalFencePropertiesAbi {
        uint32_t sType;
        void* pNext;
        uint32_t exportFromImportedHandleTypes;
        uint32_t compatibleHandleTypes;
        uint32_t externalFenceFeatures;
    };
    if (!pOut) return;
    auto* p = reinterpret_cast<VkExternalFencePropertiesAbi*>(pOut);
    p->exportFromImportedHandleTypes = 0;
    p->compatibleHandleTypes = 0;
    p->externalFenceFeatures = 0;
}
VkResult VKAPI_CALL pnt_vkBindBufferMemory2(VkInstance device, uint32_t count, const VkBindBufferMemoryInfoAbi* infos) {
    if (!device || (count && !infos)) return VK_ERROR_INITIALIZATION_FAILED;
    for (uint32_t i = 0; i < count; ++i) {
        VkResult r = pnt_vkBindBufferMemory(device, infos[i].buffer, infos[i].memory, infos[i].memoryOffset);
        if (r != VK_SUCCESS) return r;
    }
    return VK_SUCCESS;
}
VkResult VKAPI_CALL pnt_vkBindImageMemory2(VkInstance device, uint32_t count, const VkBindImageMemoryInfoAbi* infos) {
    if (!device || (count && !infos)) return VK_ERROR_INITIALIZATION_FAILED;
    for (uint32_t i = 0; i < count; ++i) {
        VkResult r = pnt_vkBindImageMemory(device, infos[i].image, infos[i].memory, infos[i].memoryOffset);
        if (r != VK_SUCCESS) return r;
    }
    return VK_SUCCESS;
}

PFN_vkVoidFunction lookup_proc(const char* name);

PFN_vkVoidFunction VKAPI_CALL pnt_vkGetInstanceProcAddr(VkInstance, const char* pName) {
    return lookup_proc(pName);
}

void VKAPI_CALL pnt_vkTrimCommandPool(VkInstance, uint64_t, VkFlags) {}

PFN_vkVoidFunction lookup_proc(const char* name) {
    if (!name) return nullptr;
    if (std::strcmp(name, "vkGetInstanceProcAddr") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetInstanceProcAddr);
    if (std::strcmp(name, "vkEnumerateInstanceVersion") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkEnumerateInstanceVersion);
    if (std::strcmp(name, "vkEnumerateInstanceExtensionProperties") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkEnumerateInstanceExtensionProperties);
    if (std::strcmp(name, "vkCreateInstance") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreateInstance);
    if (std::strcmp(name, "vkDestroyInstance") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDestroyInstance);
    if (std::strcmp(name, "vkCreateDevice") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreateDevice);
    if (std::strcmp(name, "vkDestroyDevice") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDestroyDevice);
    if (std::strcmp(name, "vkGetDeviceProcAddr") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetDeviceProcAddr);
    if (std::strcmp(name, "vkEnumeratePhysicalDevices") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkEnumeratePhysicalDevices);
    if (std::strcmp(name, "vkGetPhysicalDeviceProperties") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetPhysicalDeviceProperties);
    if (std::strcmp(name, "vkGetPhysicalDeviceFeatures") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetPhysicalDeviceFeatures);
    if (std::strcmp(name, "vkGetPhysicalDeviceMemoryProperties") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetPhysicalDeviceMemoryProperties);
    if (std::strcmp(name, "vkGetPhysicalDeviceQueueFamilyProperties") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetPhysicalDeviceQueueFamilyProperties);
    if (std::strcmp(name, "vkGetPhysicalDeviceFormatProperties") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetPhysicalDeviceFormatProperties);
    if (std::strcmp(name, "vkGetPhysicalDeviceImageFormatProperties") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetPhysicalDeviceImageFormatProperties);
    if (std::strcmp(name, "vkGetPhysicalDeviceSparseImageFormatProperties") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetPhysicalDeviceSparseImageFormatProperties);
    if (std::strcmp(name, "vkEnumerateDeviceExtensionProperties") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkEnumerateDeviceExtensionProperties);
    if (std::strcmp(name, "vkEnumerateDeviceLayerProperties") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkEnumerateDeviceLayerProperties);
    if (std::strcmp(name, "vkCreateShaderModule") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreateShaderModule);
    if (std::strcmp(name, "vkDestroyShaderModule") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDestroyShaderModule);
    if (std::strcmp(name, "vkCreateBuffer") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreateBuffer);
    if (std::strcmp(name, "vkDestroyBuffer") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDestroyBuffer);
    if (std::strcmp(name, "vkGetBufferMemoryRequirements") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetBufferMemoryRequirements);
    if (std::strcmp(name, "vkAllocateMemory") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkAllocateMemory);
    if (std::strcmp(name, "vkFreeMemory") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkFreeMemory);
    if (std::strcmp(name, "vkBindBufferMemory") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkBindBufferMemory);
    if (std::strcmp(name, "vkCreateImage") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreateImage);
    if (std::strcmp(name, "vkDestroyImage") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDestroyImage);
    if (std::strcmp(name, "vkGetImageMemoryRequirements") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetImageMemoryRequirements);
    if (std::strcmp(name, "vkBindImageMemory") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkBindImageMemory);
    if (std::strcmp(name, "vkCreateImageView") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreateImageView);
    if (std::strcmp(name, "vkDestroyImageView") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDestroyImageView);
    if (std::strcmp(name, "vkCreateFence") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreateFence);
    if (std::strcmp(name, "vkDestroyFence") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDestroyFence);
    if (std::strcmp(name, "vkGetFenceStatus") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetFenceStatus);
    if (std::strcmp(name, "vkWaitForFences") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkWaitForFences);
    if (std::strcmp(name, "vkResetFences") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkResetFences);
    if (std::strcmp(name, "vkCreateSemaphore") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreateSemaphore);
    if (std::strcmp(name, "vkDestroySemaphore") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDestroySemaphore);
    if (std::strcmp(name, "vkCreateCommandPool") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreateCommandPool);
    if (std::strcmp(name, "vkDestroyCommandPool") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDestroyCommandPool);
    if (std::strcmp(name, "vkResetCommandPool") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkResetCommandPool);
    if (std::strcmp(name, "vkDeviceWaitIdle") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDeviceWaitIdle);
    if (std::strcmp(name, "vkGetDeviceQueue") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetDeviceQueue);
    if (std::strcmp(name, "vkQueueWaitIdle") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkQueueWaitIdle);
    if (std::strcmp(name, "vkCreateRenderPass") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreateRenderPass);
    if (std::strcmp(name, "vkDestroyRenderPass") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDestroyRenderPass);
    if (std::strcmp(name, "vkCreateFramebuffer") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreateFramebuffer);
    if (std::strcmp(name, "vkDestroyFramebuffer") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDestroyFramebuffer);
    if (std::strcmp(name, "vkCreatePipelineLayout") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreatePipelineLayout);
    if (std::strcmp(name, "vkDestroyPipelineLayout") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDestroyPipelineLayout);
    if (std::strcmp(name, "vkCreateGraphicsPipelines") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreateGraphicsPipelines);
    if (std::strcmp(name, "vkDestroyPipeline") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDestroyPipeline);
    if (std::strcmp(name, "vkAllocateCommandBuffers") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkAllocateCommandBuffers);
    if (std::strcmp(name, "vkFreeCommandBuffers") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkFreeCommandBuffers);
    if (std::strcmp(name, "vkBeginCommandBuffer") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkBeginCommandBuffer);
    if (std::strcmp(name, "vkEndCommandBuffer") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkEndCommandBuffer);
    if (std::strcmp(name, "vkCmdBeginRenderPass") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdBeginRenderPass);
    if (std::strcmp(name, "vkCmdEndRenderPass") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdEndRenderPass);
    if (std::strcmp(name, "vkCmdBindPipeline") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdBindPipeline);
    if (std::strcmp(name, "vkCmdDraw") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdDraw);
    if (std::strcmp(name, "vkCmdDrawIndexed") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdDrawIndexed);
    if (std::strcmp(name, "vkQueueSubmit") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkQueueSubmit);
    if (std::strcmp(name, "vkCmdCopyImageToBuffer") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdCopyImageToBuffer);
    if (std::strcmp(name, "vkMapMemory") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkMapMemory);
    if (std::strcmp(name, "vkUnmapMemory") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkUnmapMemory);
    if (std::strcmp(name, "vkCmdBindVertexBuffers") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdBindVertexBuffers);
    if (std::strcmp(name, "vkCmdBindIndexBuffer") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdBindIndexBuffer);
    if (std::strcmp(name, "vkCmdCopyBuffer") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdCopyBuffer);
    if (std::strcmp(name, "vkCmdSetViewport") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdSetViewport);
    if (std::strcmp(name, "vkCmdSetScissor") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdSetScissor);
    if (std::strcmp(name, "vkGetPhysicalDeviceSurfaceSupportKHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetPhysicalDeviceSurfaceSupportKHR);
    if (std::strcmp(name, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetPhysicalDeviceSurfaceCapabilitiesKHR);
    if (std::strcmp(name, "vkGetPhysicalDeviceSurfaceFormatsKHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetPhysicalDeviceSurfaceFormatsKHR);
    if (std::strcmp(name, "vkGetPhysicalDeviceSurfacePresentModesKHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetPhysicalDeviceSurfacePresentModesKHR);
    if (std::strcmp(name, "vkCreateWin32SurfaceKHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreateWin32SurfaceKHR);
    if (std::strcmp(name, "vkDestroySurfaceKHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDestroySurfaceKHR);
    if (std::strcmp(name, "vkCreateSwapchainKHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreateSwapchainKHR);
    if (std::strcmp(name, "vkDestroySwapchainKHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDestroySwapchainKHR);
    if (std::strcmp(name, "vkGetSwapchainImagesKHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetSwapchainImagesKHR);
    if (std::strcmp(name, "vkAcquireNextImageKHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkAcquireNextImageKHR);
    if (std::strcmp(name, "vkQueuePresentKHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkQueuePresentKHR);
    if (std::strcmp(name, "vkCreateSampler") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreateSampler);
    if (std::strcmp(name, "vkDestroySampler") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDestroySampler);
    if (std::strcmp(name, "vkCreateDescriptorSetLayout") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreateDescriptorSetLayout);
    if (std::strcmp(name, "vkDestroyDescriptorSetLayout") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDestroyDescriptorSetLayout);
    if (std::strcmp(name, "vkCreateDescriptorPool") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreateDescriptorPool);
    if (std::strcmp(name, "vkDestroyDescriptorPool") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDestroyDescriptorPool);
    if (std::strcmp(name, "vkResetDescriptorPool") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkResetDescriptorPool);
    if (std::strcmp(name, "vkAllocateDescriptorSets") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkAllocateDescriptorSets);
    if (std::strcmp(name, "vkFreeDescriptorSets") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkFreeDescriptorSets);
    if (std::strcmp(name, "vkUpdateDescriptorSets") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkUpdateDescriptorSets);
    if (std::strcmp(name, "vkCmdBindDescriptorSets") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdBindDescriptorSets);
    if (std::strcmp(name, "vkCmdCopyBufferToImage") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdCopyBufferToImage);
    if (std::strcmp(name, "vkCmdPipelineBarrier") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdPipelineBarrier);
    if (std::strcmp(name, "vkFlushMappedMemoryRanges") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkFlushMappedMemoryRanges);
    if (std::strcmp(name, "vkInvalidateMappedMemoryRanges") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkInvalidateMappedMemoryRanges);
    if (std::strcmp(name, "vkGetDeviceMemoryCommitment") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetDeviceMemoryCommitment);
    if (std::strcmp(name, "vkGetPhysicalDeviceWin32PresentationSupportKHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetPhysicalDeviceWin32PresentationSupportKHR);
    if (std::strcmp(name, "vkCmdPushConstants") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdPushConstants);
    if (std::strcmp(name, "vkCmdClearColorImage") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdClearColorImage);
    if (std::strcmp(name, "vkCmdBlitImage") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdBlitImage);
    if (std::strcmp(name, "vkCmdCopyImage") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdCopyImage);
    if (std::strcmp(name, "vkResetCommandBuffer") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkResetCommandBuffer);
    if (std::strcmp(name, "vkCreatePipelineCache") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreatePipelineCache);
    if (std::strcmp(name, "vkDestroyPipelineCache") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDestroyPipelineCache);
    if (std::strcmp(name, "vkGetPipelineCacheData") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetPipelineCacheData);
    if (std::strcmp(name, "vkMergePipelineCaches") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkMergePipelineCaches);
    if (std::strcmp(name, "vkGetRenderAreaGranularity") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetRenderAreaGranularity);
    if (std::strcmp(name, "vkCmdNextSubpass") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdNextSubpass);
    if (std::strcmp(name, "vkCmdSetLineWidth") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdSetLineWidth);
    if (std::strcmp(name, "vkCmdSetDepthBias") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdSetDepthBias);
    if (std::strcmp(name, "vkCmdSetBlendConstants") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdSetBlendConstants);
    if (std::strcmp(name, "vkCmdSetStencilCompareMask") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdSetStencilCompareMask);
    if (std::strcmp(name, "vkCmdSetStencilWriteMask") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdSetStencilWriteMask);
    if (std::strcmp(name, "vkCmdSetStencilReference") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdSetStencilReference);
    if (std::strcmp(name, "vkGetPhysicalDeviceProperties2") == 0 ||
        std::strcmp(name, "vkGetPhysicalDeviceProperties2KHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetPhysicalDeviceProperties2);
    if (std::strcmp(name, "vkGetPhysicalDeviceFeatures2") == 0 ||
        std::strcmp(name, "vkGetPhysicalDeviceFeatures2KHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetPhysicalDeviceFeatures2);
    if (std::strcmp(name, "vkGetPhysicalDeviceMemoryProperties2") == 0 ||
        std::strcmp(name, "vkGetPhysicalDeviceMemoryProperties2KHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetPhysicalDeviceMemoryProperties2);
    if (std::strcmp(name, "vkGetPhysicalDeviceQueueFamilyProperties2") == 0 ||
        std::strcmp(name, "vkGetPhysicalDeviceQueueFamilyProperties2KHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetPhysicalDeviceQueueFamilyProperties2);
    if (std::strcmp(name, "vkGetPhysicalDeviceFormatProperties2") == 0 ||
        std::strcmp(name, "vkGetPhysicalDeviceFormatProperties2KHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetPhysicalDeviceFormatProperties2);
    if (std::strcmp(name, "vkGetPhysicalDeviceImageFormatProperties2") == 0 ||
        std::strcmp(name, "vkGetPhysicalDeviceImageFormatProperties2KHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetPhysicalDeviceImageFormatProperties2);
    if (std::strcmp(name, "vkGetPhysicalDeviceSparseImageFormatProperties2") == 0 ||
        std::strcmp(name, "vkGetPhysicalDeviceSparseImageFormatProperties2KHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetPhysicalDeviceSparseImageFormatProperties2);
    if (std::strcmp(name, "vkEnumeratePhysicalDeviceGroups") == 0 ||
        std::strcmp(name, "vkEnumeratePhysicalDeviceGroupsKHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkEnumeratePhysicalDeviceGroups);
    if (std::strcmp(name, "vkGetDeviceQueue2") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetDeviceQueue2);
    if (std::strcmp(name, "vkGetBufferMemoryRequirements2") == 0 ||
        std::strcmp(name, "vkGetBufferMemoryRequirements2KHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetBufferMemoryRequirements2);
    if (std::strcmp(name, "vkGetImageMemoryRequirements2") == 0 ||
        std::strcmp(name, "vkGetImageMemoryRequirements2KHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetImageMemoryRequirements2);
    if (std::strcmp(name, "vkGetImageSparseMemoryRequirements") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetImageSparseMemoryRequirements);
    if (std::strcmp(name, "vkGetImageSparseMemoryRequirements2") == 0 ||
        std::strcmp(name, "vkGetImageSparseMemoryRequirements2KHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetImageSparseMemoryRequirements2);
    if (std::strcmp(name, "vkGetPhysicalDeviceExternalBufferProperties") == 0 ||
        std::strcmp(name, "vkGetPhysicalDeviceExternalBufferPropertiesKHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetPhysicalDeviceExternalBufferProperties);
    if (std::strcmp(name, "vkGetPhysicalDeviceExternalSemaphoreProperties") == 0 ||
        std::strcmp(name, "vkGetPhysicalDeviceExternalSemaphorePropertiesKHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetPhysicalDeviceExternalSemaphoreProperties);
    if (std::strcmp(name, "vkGetPhysicalDeviceExternalFenceProperties") == 0 ||
        std::strcmp(name, "vkGetPhysicalDeviceExternalFencePropertiesKHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetPhysicalDeviceExternalFenceProperties);
    if (std::strcmp(name, "vkBindBufferMemory2") == 0 ||
        std::strcmp(name, "vkBindBufferMemory2KHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkBindBufferMemory2);
    if (std::strcmp(name, "vkBindImageMemory2") == 0 ||
        std::strcmp(name, "vkBindImageMemory2KHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkBindImageMemory2);
    if (std::strcmp(name, "vkCmdBeginRendering") == 0 ||
        std::strcmp(name, "vkCmdBeginRenderingKHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdBeginRendering);
    if (std::strcmp(name, "vkCmdEndRendering") == 0 ||
        std::strcmp(name, "vkCmdEndRenderingKHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdEndRendering);
    if (std::strcmp(name, "vkSignalSemaphore") == 0 ||
        std::strcmp(name, "vkSignalSemaphoreKHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkSignalSemaphore);
    if (std::strcmp(name, "vkWaitSemaphores") == 0 ||
        std::strcmp(name, "vkWaitSemaphoresKHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkWaitSemaphores);
    if (std::strcmp(name, "vkGetSemaphoreCounterValue") == 0 ||
        std::strcmp(name, "vkGetSemaphoreCounterValueKHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetSemaphoreCounterValue);
    if (std::strcmp(name, "vkGetBufferDeviceAddress") == 0 ||
        std::strcmp(name, "vkGetBufferDeviceAddressKHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetBufferDeviceAddress);
    if (std::strcmp(name, "vkGetBufferOpaqueCaptureAddress") == 0 ||
        std::strcmp(name, "vkGetBufferOpaqueCaptureAddressKHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetBufferOpaqueCaptureAddress);
    if (std::strcmp(name, "vkGetDeviceMemoryOpaqueCaptureAddress") == 0 ||
        std::strcmp(name, "vkGetDeviceMemoryOpaqueCaptureAddressKHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetDeviceMemoryOpaqueCaptureAddress);
    if (std::strcmp(name, "vkCreateRenderPass2") == 0 ||
        std::strcmp(name, "vkCreateRenderPass2KHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreateRenderPass2);
    if (std::strcmp(name, "vkCmdBeginRenderPass2") == 0 ||
        std::strcmp(name, "vkCmdBeginRenderPass2KHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdBeginRenderPass2);
    if (std::strcmp(name, "vkCmdNextSubpass2") == 0 ||
        std::strcmp(name, "vkCmdNextSubpass2KHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdNextSubpass2);
    if (std::strcmp(name, "vkCmdEndRenderPass2") == 0 ||
        std::strcmp(name, "vkCmdEndRenderPass2KHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdEndRenderPass2);
    if (std::strcmp(name, "vkCmdClearAttachments") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdClearAttachments);
    if (std::strcmp(name, "vkCmdClearDepthStencilImage") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdClearDepthStencilImage);
    if (std::strcmp(name, "vkCmdResolveImage") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdResolveImage);
    if (std::strcmp(name, "vkCmdFillBuffer") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdFillBuffer);
    if (std::strcmp(name, "vkCmdUpdateBuffer") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdUpdateBuffer);
    if (std::strcmp(name, "vkCreateComputePipelines") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreateComputePipelines);
    if (std::strcmp(name, "vkCmdDispatch") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdDispatch);
    if (std::strcmp(name, "vkCmdDispatchIndirect") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdDispatchIndirect);
    if (std::strcmp(name, "vkCmdDrawIndirect") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdDrawIndirect);
    if (std::strcmp(name, "vkCmdDrawIndexedIndirect") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdDrawIndexedIndirect);
    if (std::strcmp(name, "vkCreateBufferView") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreateBufferView);
    if (std::strcmp(name, "vkDestroyBufferView") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDestroyBufferView);
    if (std::strcmp(name, "vkCreateQueryPool") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreateQueryPool);
    if (std::strcmp(name, "vkDestroyQueryPool") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDestroyQueryPool);
    if (std::strcmp(name, "vkGetQueryPoolResults") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetQueryPoolResults);
    if (std::strcmp(name, "vkCmdResetQueryPool") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdResetQueryPool);
    if (std::strcmp(name, "vkCmdBeginQuery") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdBeginQuery);
    if (std::strcmp(name, "vkCmdEndQuery") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdEndQuery);
    if (std::strcmp(name, "vkCmdWriteTimestamp") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdWriteTimestamp);
    if (std::strcmp(name, "vkCmdSetDepthBounds") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCmdSetDepthBounds);
    if (std::strcmp(name, "vkTrimCommandPool") == 0 ||
        std::strcmp(name, "vkTrimCommandPoolKHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkTrimCommandPool);
    if (std::strcmp(name, "vk_pntRunTriangleTest") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkRunTriangleTest);
    if (vk_diag_enabled() || GetEnvironmentVariableA("POCKETNT_VK_TRACE", nullptr, 0) > 0) {
        vk_diag_once(std::string("missing_proc_") + name, "missing proc: %s", name);
    }
    return nullptr;
}

}  // namespace

extern "C" {

VkResult VKAPI_CALL vk_icdNegotiateLoaderICDInterfaceVersion(uint32_t* pSupportedVersion) {
    if (!pSupportedVersion) return VK_ERROR_OUT_OF_HOST_MEMORY;
    if (*pSupportedVersion > kSupportedIcdVersion) *pSupportedVersion = kSupportedIcdVersion;
    return VK_SUCCESS;
}

PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(VkInstance, const char* pName) {
    return lookup_proc(pName);
}

PFN_vkVoidFunction VKAPI_CALL vk_icdGetPhysicalDeviceProcAddr(VkInstance, const char* pName) {
    return lookup_proc(pName);
}

}  // extern "C"
