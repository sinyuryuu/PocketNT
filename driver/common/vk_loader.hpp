// Dynamic Vulkan driver loader shared by pntgpu and pntvk.
//
// Allows plugging in a custom Vulkan driver (such as Mesa Turnip / Freedreno or
// an extracted AdrenoTools driver package) without linking against Android's
// libvulkan.so directly. Falls back cleanly to system libvulkan.so when no
// custom driver is configured or if loading fails.
#pragma once

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif

#include <vulkan/vulkan.h>
#ifdef __ANDROID__
#include <vulkan/vulkan_android.h>
#endif

namespace pnt_vk_loader {

// What a driver is loaded for. Test: to see whether it is any good, whatever happened before. Ask: to say what Windows will get.
// Draw: for a program of Windows, which is counted until the driver has drawn something.
enum class Use { Test, Ask, Draw };

// Opens the driver that POCKETNT_VULKAN_DRIVER names, or else the phone's libvulkan.so, and loads what comes before an instance.
bool init(bool verbose = false, Use use = Use::Test);
void settle(bool drew);  // it has drawn something, or ends in order without

// Switches from a custom driver back to system libvulkan.so (e.g., if a custom
// driver loaded via dlopen but rejected this GPU at vkCreateInstance or
// vkEnumeratePhysicalDevices). Returns false if already on system driver or if
// POCKETNT_VULKAN_STRICT=1 is set.
bool fallback_to_system(const char* reason = nullptr);

// Loads instance-level Vulkan entry points after vkCreateInstance succeeds.
bool load_instance(VkInstance instance);

// Loads device-level Vulkan entry points after vkCreateDevice succeeds.
bool load_device(VkDevice device);

// Metadata about the currently loaded driver.
const char* driver_path();
const char* driver_source();  // "env", "system", or "none"
const char* driver_abi();     // "icd", "loader", "hal", or "none"
bool is_custom();
const char* last_error();

// X-macro lists of all core Vulkan functions used by pntgpu and pntvk.
// Extension and Vulkan 1.2/1.3 optional functions in pntgpu (later_vk, p_fd,
// p_android, p_*_xfb) are resolved via vkGetDeviceProcAddr as before.
#define PNT_VK_GLOBAL_FUNCS(X) \
    X(vkEnumerateInstanceVersion) \
    X(vkEnumerateInstanceExtensionProperties) \
    X(vkCreateInstance)

#define PNT_VK_INSTANCE_FUNCS(X) \
    X(vkDestroyInstance) \
    X(vkEnumeratePhysicalDevices) \
    X(vkGetPhysicalDeviceProperties) \
    X(vkGetPhysicalDeviceProperties2) \
    X(vkGetPhysicalDeviceFeatures) \
    X(vkGetPhysicalDeviceFeatures2) \
    X(vkGetPhysicalDeviceMemoryProperties) \
    X(vkGetPhysicalDeviceMemoryProperties2) \
    X(vkGetPhysicalDeviceQueueFamilyProperties) \
    X(vkGetPhysicalDeviceFormatProperties) \
    X(vkGetPhysicalDeviceImageFormatProperties) \
    X(vkGetPhysicalDeviceExternalBufferProperties) \
    X(vkEnumerateDeviceExtensionProperties) \
    X(vkCreateDevice) \
    X(vkGetDeviceProcAddr)

#define PNT_VK_DEVICE_FUNCS(X) \
    X(vkDestroyDevice) \
    X(vkDeviceWaitIdle) \
    X(vkGetDeviceQueue) \
    X(vkQueueSubmit) \
    X(vkQueueWaitIdle) \
    X(vkAllocateMemory) \
    X(vkFreeMemory) \
    X(vkMapMemory) \
    X(vkUnmapMemory) \
    X(vkFlushMappedMemoryRanges) \
    X(vkInvalidateMappedMemoryRanges) \
    X(vkBindBufferMemory) \
    X(vkBindImageMemory) \
    X(vkGetBufferMemoryRequirements) \
    X(vkGetImageMemoryRequirements) \
    X(vkCreateFence) \
    X(vkDestroyFence) \
    X(vkResetFences) \
    X(vkGetFenceStatus) \
    X(vkWaitForFences) \
    X(vkCreateSemaphore) \
    X(vkDestroySemaphore) \
    X(vkCreateQueryPool) \
    X(vkDestroyQueryPool) \
    X(vkGetQueryPoolResults) \
    X(vkCreateBuffer) \
    X(vkDestroyBuffer) \
    X(vkCreateBufferView) \
    X(vkDestroyBufferView) \
    X(vkCreateImage) \
    X(vkDestroyImage) \
    X(vkCreateImageView) \
    X(vkDestroyImageView) \
    X(vkCreateShaderModule) \
    X(vkDestroyShaderModule) \
    X(vkCreatePipelineCache) \
    X(vkDestroyPipelineCache) \
    X(vkGetPipelineCacheData) \
    X(vkCreateGraphicsPipelines) \
    X(vkCreateComputePipelines) \
    X(vkDestroyPipeline) \
    X(vkCreatePipelineLayout) \
    X(vkDestroyPipelineLayout) \
    X(vkCreateSampler) \
    X(vkDestroySampler) \
    X(vkCreateDescriptorSetLayout) \
    X(vkDestroyDescriptorSetLayout) \
    X(vkCreateDescriptorPool) \
    X(vkDestroyDescriptorPool) \
    X(vkResetDescriptorPool) \
    X(vkAllocateDescriptorSets) \
    X(vkFreeDescriptorSets) \
    X(vkUpdateDescriptorSets) \
    X(vkCreateFramebuffer) \
    X(vkDestroyFramebuffer) \
    X(vkCreateRenderPass) \
    X(vkDestroyRenderPass) \
    X(vkCreateCommandPool) \
    X(vkDestroyCommandPool) \
    X(vkResetCommandPool) \
    X(vkAllocateCommandBuffers) \
    X(vkFreeCommandBuffers) \
    X(vkBeginCommandBuffer) \
    X(vkEndCommandBuffer) \
    X(vkResetCommandBuffer) \
    X(vkCmdBindPipeline) \
    X(vkCmdSetViewport) \
    X(vkCmdSetScissor) \
    X(vkCmdSetDepthBias) \
    X(vkCmdSetBlendConstants) \
    X(vkCmdSetStencilCompareMask) \
    X(vkCmdSetStencilWriteMask) \
    X(vkCmdSetStencilReference) \
    X(vkCmdBindDescriptorSets) \
    X(vkCmdBindIndexBuffer) \
    X(vkCmdBindVertexBuffers) \
    X(vkCmdDraw) \
    X(vkCmdDrawIndexed) \
    X(vkCmdDrawIndirect) \
    X(vkCmdDrawIndexedIndirect) \
    X(vkCmdDispatch) \
    X(vkCmdDispatchIndirect) \
    X(vkCmdCopyBuffer) \
    X(vkCmdCopyImage) \
    X(vkCmdBlitImage) \
    X(vkCmdCopyBufferToImage) \
    X(vkCmdCopyImageToBuffer) \
    X(vkCmdUpdateBuffer) \
    X(vkCmdFillBuffer) \
    X(vkCmdClearColorImage) \
    X(vkCmdClearDepthStencilImage) \
    X(vkCmdClearAttachments) \
    X(vkCmdResolveImage) \
    X(vkCmdPipelineBarrier) \
    X(vkCmdBeginQuery) \
    X(vkCmdEndQuery) \
    X(vkCmdResetQueryPool) \
    X(vkCmdWriteTimestamp) \
    X(vkCmdSetLineWidth) \
    X(vkCmdSetDepthBounds) \
    X(vkCmdPushConstants) \
    X(vkCmdBeginRenderPass) \
    X(vkCmdEndRenderPass)

namespace fn {
extern PFN_vkGetInstanceProcAddr p_vkGetInstanceProcAddr;
#define PNT_VK_DECL(name) extern PFN_##name p_##name;
PNT_VK_GLOBAL_FUNCS(PNT_VK_DECL)
PNT_VK_INSTANCE_FUNCS(PNT_VK_DECL)
PNT_VK_DEVICE_FUNCS(PNT_VK_DECL)
#undef PNT_VK_DECL
}  // namespace fn

}  // namespace pnt_vk_loader

// Redirect standard Vulkan API calls to the dynamically loaded function pointers
// while keeping symbol names inside pnt_vk_loader::fn so they never collide with
// exported symbols inside dlopen()'d Turnip / Android Vulkan libraries.
#ifndef PNT_VK_LOADER_IMPLEMENTATION
#define vkGetInstanceProcAddr (::pnt_vk_loader::fn::p_vkGetInstanceProcAddr)
#define vkEnumerateInstanceVersion (::pnt_vk_loader::fn::p_vkEnumerateInstanceVersion)
#define vkEnumerateInstanceExtensionProperties (::pnt_vk_loader::fn::p_vkEnumerateInstanceExtensionProperties)
#define vkCreateInstance (::pnt_vk_loader::fn::p_vkCreateInstance)
#define vkDestroyInstance (::pnt_vk_loader::fn::p_vkDestroyInstance)
#define vkEnumeratePhysicalDevices (::pnt_vk_loader::fn::p_vkEnumeratePhysicalDevices)
#define vkGetPhysicalDeviceProperties (::pnt_vk_loader::fn::p_vkGetPhysicalDeviceProperties)
#define vkGetPhysicalDeviceProperties2 (::pnt_vk_loader::fn::p_vkGetPhysicalDeviceProperties2)
#define vkGetPhysicalDeviceFeatures (::pnt_vk_loader::fn::p_vkGetPhysicalDeviceFeatures)
#define vkGetPhysicalDeviceFeatures2 (::pnt_vk_loader::fn::p_vkGetPhysicalDeviceFeatures2)
#define vkGetPhysicalDeviceMemoryProperties (::pnt_vk_loader::fn::p_vkGetPhysicalDeviceMemoryProperties)
#define vkGetPhysicalDeviceMemoryProperties2 (::pnt_vk_loader::fn::p_vkGetPhysicalDeviceMemoryProperties2)
#define vkGetPhysicalDeviceQueueFamilyProperties (::pnt_vk_loader::fn::p_vkGetPhysicalDeviceQueueFamilyProperties)
#define vkGetPhysicalDeviceFormatProperties (::pnt_vk_loader::fn::p_vkGetPhysicalDeviceFormatProperties)
#define vkGetPhysicalDeviceImageFormatProperties (::pnt_vk_loader::fn::p_vkGetPhysicalDeviceImageFormatProperties)
#define vkGetPhysicalDeviceExternalBufferProperties (::pnt_vk_loader::fn::p_vkGetPhysicalDeviceExternalBufferProperties)
#define vkEnumerateDeviceExtensionProperties (::pnt_vk_loader::fn::p_vkEnumerateDeviceExtensionProperties)
#define vkCreateDevice (::pnt_vk_loader::fn::p_vkCreateDevice)
#define vkGetDeviceProcAddr (::pnt_vk_loader::fn::p_vkGetDeviceProcAddr)
#define vkDestroyDevice (::pnt_vk_loader::fn::p_vkDestroyDevice)
#define vkDeviceWaitIdle (::pnt_vk_loader::fn::p_vkDeviceWaitIdle)
#define vkGetDeviceQueue (::pnt_vk_loader::fn::p_vkGetDeviceQueue)
#define vkQueueSubmit (::pnt_vk_loader::fn::p_vkQueueSubmit)
#define vkQueueWaitIdle (::pnt_vk_loader::fn::p_vkQueueWaitIdle)
#define vkAllocateMemory (::pnt_vk_loader::fn::p_vkAllocateMemory)
#define vkFreeMemory (::pnt_vk_loader::fn::p_vkFreeMemory)
#define vkMapMemory (::pnt_vk_loader::fn::p_vkMapMemory)
#define vkUnmapMemory (::pnt_vk_loader::fn::p_vkUnmapMemory)
#define vkFlushMappedMemoryRanges (::pnt_vk_loader::fn::p_vkFlushMappedMemoryRanges)
#define vkInvalidateMappedMemoryRanges (::pnt_vk_loader::fn::p_vkInvalidateMappedMemoryRanges)
#define vkBindBufferMemory (::pnt_vk_loader::fn::p_vkBindBufferMemory)
#define vkBindImageMemory (::pnt_vk_loader::fn::p_vkBindImageMemory)
#define vkGetBufferMemoryRequirements (::pnt_vk_loader::fn::p_vkGetBufferMemoryRequirements)
#define vkGetImageMemoryRequirements (::pnt_vk_loader::fn::p_vkGetImageMemoryRequirements)
#define vkCreateFence (::pnt_vk_loader::fn::p_vkCreateFence)
#define vkDestroyFence (::pnt_vk_loader::fn::p_vkDestroyFence)
#define vkResetFences (::pnt_vk_loader::fn::p_vkResetFences)
#define vkGetFenceStatus (::pnt_vk_loader::fn::p_vkGetFenceStatus)
#define vkWaitForFences (::pnt_vk_loader::fn::p_vkWaitForFences)
#define vkCreateSemaphore (::pnt_vk_loader::fn::p_vkCreateSemaphore)
#define vkDestroySemaphore (::pnt_vk_loader::fn::p_vkDestroySemaphore)
#define vkCreateQueryPool (::pnt_vk_loader::fn::p_vkCreateQueryPool)
#define vkDestroyQueryPool (::pnt_vk_loader::fn::p_vkDestroyQueryPool)
#define vkGetQueryPoolResults (::pnt_vk_loader::fn::p_vkGetQueryPoolResults)
#define vkCreateBuffer (::pnt_vk_loader::fn::p_vkCreateBuffer)
#define vkDestroyBuffer (::pnt_vk_loader::fn::p_vkDestroyBuffer)
#define vkCreateBufferView (::pnt_vk_loader::fn::p_vkCreateBufferView)
#define vkDestroyBufferView (::pnt_vk_loader::fn::p_vkDestroyBufferView)
#define vkCreateImage (::pnt_vk_loader::fn::p_vkCreateImage)
#define vkDestroyImage (::pnt_vk_loader::fn::p_vkDestroyImage)
#define vkCreateImageView (::pnt_vk_loader::fn::p_vkCreateImageView)
#define vkDestroyImageView (::pnt_vk_loader::fn::p_vkDestroyImageView)
#define vkCreateShaderModule (::pnt_vk_loader::fn::p_vkCreateShaderModule)
#define vkDestroyShaderModule (::pnt_vk_loader::fn::p_vkDestroyShaderModule)
#define vkCreatePipelineCache (::pnt_vk_loader::fn::p_vkCreatePipelineCache)
#define vkDestroyPipelineCache (::pnt_vk_loader::fn::p_vkDestroyPipelineCache)
#define vkGetPipelineCacheData (::pnt_vk_loader::fn::p_vkGetPipelineCacheData)
#define vkCreateGraphicsPipelines (::pnt_vk_loader::fn::p_vkCreateGraphicsPipelines)
#define vkCreateComputePipelines (::pnt_vk_loader::fn::p_vkCreateComputePipelines)
#define vkDestroyPipeline (::pnt_vk_loader::fn::p_vkDestroyPipeline)
#define vkCreatePipelineLayout (::pnt_vk_loader::fn::p_vkCreatePipelineLayout)
#define vkDestroyPipelineLayout (::pnt_vk_loader::fn::p_vkDestroyPipelineLayout)
#define vkCreateSampler (::pnt_vk_loader::fn::p_vkCreateSampler)
#define vkDestroySampler (::pnt_vk_loader::fn::p_vkDestroySampler)
#define vkCreateDescriptorSetLayout (::pnt_vk_loader::fn::p_vkCreateDescriptorSetLayout)
#define vkDestroyDescriptorSetLayout (::pnt_vk_loader::fn::p_vkDestroyDescriptorSetLayout)
#define vkCreateDescriptorPool (::pnt_vk_loader::fn::p_vkCreateDescriptorPool)
#define vkDestroyDescriptorPool (::pnt_vk_loader::fn::p_vkDestroyDescriptorPool)
#define vkResetDescriptorPool (::pnt_vk_loader::fn::p_vkResetDescriptorPool)
#define vkAllocateDescriptorSets (::pnt_vk_loader::fn::p_vkAllocateDescriptorSets)
#define vkFreeDescriptorSets (::pnt_vk_loader::fn::p_vkFreeDescriptorSets)
#define vkUpdateDescriptorSets (::pnt_vk_loader::fn::p_vkUpdateDescriptorSets)
#define vkCreateFramebuffer (::pnt_vk_loader::fn::p_vkCreateFramebuffer)
#define vkDestroyFramebuffer (::pnt_vk_loader::fn::p_vkDestroyFramebuffer)
#define vkCreateRenderPass (::pnt_vk_loader::fn::p_vkCreateRenderPass)
#define vkDestroyRenderPass (::pnt_vk_loader::fn::p_vkDestroyRenderPass)
#define vkCreateCommandPool (::pnt_vk_loader::fn::p_vkCreateCommandPool)
#define vkDestroyCommandPool (::pnt_vk_loader::fn::p_vkDestroyCommandPool)
#define vkResetCommandPool (::pnt_vk_loader::fn::p_vkResetCommandPool)
#define vkAllocateCommandBuffers (::pnt_vk_loader::fn::p_vkAllocateCommandBuffers)
#define vkFreeCommandBuffers (::pnt_vk_loader::fn::p_vkFreeCommandBuffers)
#define vkBeginCommandBuffer (::pnt_vk_loader::fn::p_vkBeginCommandBuffer)
#define vkEndCommandBuffer (::pnt_vk_loader::fn::p_vkEndCommandBuffer)
#define vkResetCommandBuffer (::pnt_vk_loader::fn::p_vkResetCommandBuffer)
#define vkCmdBindPipeline (::pnt_vk_loader::fn::p_vkCmdBindPipeline)
#define vkCmdSetViewport (::pnt_vk_loader::fn::p_vkCmdSetViewport)
#define vkCmdSetScissor (::pnt_vk_loader::fn::p_vkCmdSetScissor)
#define vkCmdSetDepthBias (::pnt_vk_loader::fn::p_vkCmdSetDepthBias)
#define vkCmdSetBlendConstants (::pnt_vk_loader::fn::p_vkCmdSetBlendConstants)
#define vkCmdSetStencilCompareMask (::pnt_vk_loader::fn::p_vkCmdSetStencilCompareMask)
#define vkCmdSetStencilWriteMask (::pnt_vk_loader::fn::p_vkCmdSetStencilWriteMask)
#define vkCmdSetStencilReference (::pnt_vk_loader::fn::p_vkCmdSetStencilReference)
#define vkCmdBindDescriptorSets (::pnt_vk_loader::fn::p_vkCmdBindDescriptorSets)
#define vkCmdBindIndexBuffer (::pnt_vk_loader::fn::p_vkCmdBindIndexBuffer)
#define vkCmdBindVertexBuffers (::pnt_vk_loader::fn::p_vkCmdBindVertexBuffers)
#define vkCmdDraw (::pnt_vk_loader::fn::p_vkCmdDraw)
#define vkCmdDrawIndexed (::pnt_vk_loader::fn::p_vkCmdDrawIndexed)
#define vkCmdDrawIndirect (::pnt_vk_loader::fn::p_vkCmdDrawIndirect)
#define vkCmdDrawIndexedIndirect (::pnt_vk_loader::fn::p_vkCmdDrawIndexedIndirect)
#define vkCmdDispatch (::pnt_vk_loader::fn::p_vkCmdDispatch)
#define vkCmdDispatchIndirect (::pnt_vk_loader::fn::p_vkCmdDispatchIndirect)
#define vkCmdCopyBuffer (::pnt_vk_loader::fn::p_vkCmdCopyBuffer)
#define vkCmdCopyImage (::pnt_vk_loader::fn::p_vkCmdCopyImage)
#define vkCmdBlitImage (::pnt_vk_loader::fn::p_vkCmdBlitImage)
#define vkCmdCopyBufferToImage (::pnt_vk_loader::fn::p_vkCmdCopyBufferToImage)
#define vkCmdCopyImageToBuffer (::pnt_vk_loader::fn::p_vkCmdCopyImageToBuffer)
#define vkCmdUpdateBuffer (::pnt_vk_loader::fn::p_vkCmdUpdateBuffer)
#define vkCmdFillBuffer (::pnt_vk_loader::fn::p_vkCmdFillBuffer)
#define vkCmdClearColorImage (::pnt_vk_loader::fn::p_vkCmdClearColorImage)
#define vkCmdClearDepthStencilImage (::pnt_vk_loader::fn::p_vkCmdClearDepthStencilImage)
#define vkCmdClearAttachments (::pnt_vk_loader::fn::p_vkCmdClearAttachments)
#define vkCmdResolveImage (::pnt_vk_loader::fn::p_vkCmdResolveImage)
#define vkCmdPipelineBarrier (::pnt_vk_loader::fn::p_vkCmdPipelineBarrier)
#define vkCmdBeginQuery (::pnt_vk_loader::fn::p_vkCmdBeginQuery)
#define vkCmdEndQuery (::pnt_vk_loader::fn::p_vkCmdEndQuery)
#define vkCmdResetQueryPool (::pnt_vk_loader::fn::p_vkCmdResetQueryPool)
#define vkCmdWriteTimestamp (::pnt_vk_loader::fn::p_vkCmdWriteTimestamp)
#define vkCmdSetLineWidth (::pnt_vk_loader::fn::p_vkCmdSetLineWidth)
#define vkCmdSetDepthBounds (::pnt_vk_loader::fn::p_vkCmdSetDepthBounds)
#define vkCmdPushConstants (::pnt_vk_loader::fn::p_vkCmdPushConstants)
#define vkCmdBeginRenderPass (::pnt_vk_loader::fn::p_vkCmdBeginRenderPass)
#define vkCmdEndRenderPass (::pnt_vk_loader::fn::p_vkCmdEndRenderPass)
#endif
