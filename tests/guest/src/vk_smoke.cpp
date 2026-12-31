// Smoke test for PocketNT's Windows Vulkan ICD (pntvk.dll / pntvk64.dll).
// Loads the ICD, negotiates the loader interface, and exercises Phase 1 discovery queries.
#include <windows.h>

#ifndef VKAPI_CALL
#define VKAPI_CALL WINAPI
#endif

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

using VkResult = int32_t;
using VkInstance = void*;
using VkPhysicalDevice = void*;
using PFN_vkVoidFunction = void (*)();
using PFN_Negotiate = VkResult(VKAPI_CALL*)(uint32_t*);
using PFN_GetInstanceProcAddr = PFN_vkVoidFunction(VKAPI_CALL*)(VkInstance, const char*);
using PFN_EnumVersion = VkResult(VKAPI_CALL*)(uint32_t*);
using PFN_CreateInstance = VkResult(VKAPI_CALL*)(const void*, const void*, VkInstance*);
using PFN_DestroyInstance = void(VKAPI_CALL*)(VkInstance, const void*);
using PFN_EnumDevices = VkResult(VKAPI_CALL*)(VkInstance, uint32_t*, VkPhysicalDevice*);
using PFN_GetProps = void(VKAPI_CALL*)(VkPhysicalDevice, void*);
using PFN_GetQueues = void(VKAPI_CALL*)(VkPhysicalDevice, uint32_t*, void*);

int main() {
    HMODULE icd = nullptr;
#ifdef __x86_64__
    icd = LoadLibraryW(L"pntvk64.dll");  // beside the one for ARM64
#endif
    if (!icd) icd = LoadLibraryW(L"pntvk.dll");
    if (!icd) {
        std::printf("pntvk.dll not found (error %lu)\n", GetLastError());
        return 1;
    }

    auto negotiate = reinterpret_cast<PFN_Negotiate>(reinterpret_cast<void*>(GetProcAddress(icd, "vk_icdNegotiateLoaderICDInterfaceVersion")));
    auto gipa = reinterpret_cast<PFN_GetInstanceProcAddr>(reinterpret_cast<void*>(GetProcAddress(icd, "vk_icdGetInstanceProcAddr")));
    if (!negotiate || !gipa) {
        std::puts("missing ICD entry points");
        return 2;
    }

    uint32_t icd_ver = 5;
    VkResult r = negotiate(&icd_ver);
    std::printf("icd negotiate: %d, version %u\n", r, icd_ver);
    if (r != 0) return 3;

    auto enum_ver = reinterpret_cast<PFN_EnumVersion>(reinterpret_cast<void*>(gipa(nullptr, "vkEnumerateInstanceVersion")));
    auto create_inst = reinterpret_cast<PFN_CreateInstance>(reinterpret_cast<void*>(gipa(nullptr, "vkCreateInstance")));
    auto destroy_inst = reinterpret_cast<PFN_DestroyInstance>(reinterpret_cast<void*>(gipa(nullptr, "vkDestroyInstance")));
    auto enum_devs = reinterpret_cast<PFN_EnumDevices>(reinterpret_cast<void*>(gipa(nullptr, "vkEnumeratePhysicalDevices")));
    auto get_props = reinterpret_cast<PFN_GetProps>(reinterpret_cast<void*>(gipa(nullptr, "vkGetPhysicalDeviceProperties")));
    auto get_queues = reinterpret_cast<PFN_GetQueues>(reinterpret_cast<void*>(gipa(nullptr, "vkGetPhysicalDeviceQueueFamilyProperties")));
    auto create_dev = gipa(nullptr, "vkCreateDevice");
    auto destroy_dev = gipa(nullptr, "vkDestroyDevice");
    auto gdpa = gipa(nullptr, "vkGetDeviceProcAddr");

    if (!enum_ver || !create_inst || !destroy_inst || !enum_devs || !get_props || !get_queues || !create_dev || !destroy_dev || !gdpa) {
        std::puts("missing Vulkan proc addresses");
        return 4;
    }

    uint32_t api_ver = 0;
    enum_ver(&api_ver);
    std::printf("vulkan 1: %s\n", api_ver >> 22 == 1 ? "yes" : "no");

    VkInstance inst = nullptr;
    if (create_inst(nullptr, nullptr, &inst) != 0 || !inst) {
        std::puts("gpu: none");
        return 0;  // clean skip on headless machines without a Vulkan device
    }

    uint32_t dev_count = 0;
    if (enum_devs(inst, &dev_count, nullptr) == 0 && dev_count > 0) {
        std::vector<VkPhysicalDevice> devs(dev_count);
        enum_devs(inst, &dev_count, devs.data());
        uint8_t props[1024] = {};
        get_props(devs[0], props);
        const char* name = reinterpret_cast<const char*>(props + 20);
        uint32_t qcount = 0;
        get_queues(devs[0], &qcount, nullptr);
        // Two limits every driver has: they are where a program looks for them only if the layout is Vulkan's.
        uint32_t sets = *reinterpret_cast<uint32_t*>(props + 296 + 64);
        uint64_t align = *reinterpret_cast<uint64_t*>(props + 296 + 320);
        std::printf("gpu: %s, limits %s, queues %s\n", *name ? "named" : "no name",
                    sets >= 4 && align && align <= 256 && !(align & (align - 1)) ? "right" : "wrong", qcount ? "yes" : "none");
    }

    destroy_inst(inst, nullptr);
    return 0;
}
