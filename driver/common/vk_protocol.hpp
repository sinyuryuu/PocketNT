// How a future Windows Vulkan ICD (vulkan-1.dll / pntvk.dll) talks to the Android Vulkan daemon
// (pntvk / pntgpu) over a shared memfd ring and SOCK_SEQPACKET socket, matching driver/common/protocol.hpp.
//
// Phase 1 covers loader/ICD discovery, physical device queries, instance/device lifecycle, memory
// and resource creation, and swapchain presentation framing. Every command header is 8-byte aligned.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace pntvk {

using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;
using i32 = int32_t;

constexpr u32 kProtocolVersion = 1;
constexpr u32 kHeaderBytes = 4096;
constexpr int kSocketFd = 3, kRingFd = 4;  // what the Vulkan process gets from the kernel; 0 to 2 are the usual ones
constexpr u32 kRingSize = 16u << 20;  // power of two; follows the header page
constexpr u32 kMaxCommandBytes = 4u << 20;
constexpr u32 kMaxQueryBytes = 64u << 10;
constexpr u64 kMaxMemoryMapBytes = 4ull << 30;
constexpr u32 kEscapeMagic = 0x4B564E50;  // "PNVK"

static_assert((kRingSize & (kRingSize - 1)) == 0, "kRingSize must be a power of two");
static_assert(kHeaderBytes >= 64, "kHeaderBytes must cover Header");

// Shared-memory control page at offset 0 of the memfd mapping.
struct Header {
    volatile u32 head;       // bytes written by guest ICD (monotonically wrapping u32)
    volatile u32 tail;       // bytes consumed by host daemon
    volatile u32 completed;  // last completed submission serial
    volatile u32 sleeping;   // host is waiting on futex(&sleeping)
    volatile u32 waiting;    // guest waiters active on futex(&completed)
    volatile u32 lost;       // 1 if host daemon failed or disconnected
    volatile u32 ready;      // 1 once host daemon initialized the Vulkan device
    u32 version;             // kProtocolVersion
    u32 api_version;         // VK_MAKE_API_VERSION reported by host device
    u32 max_physical_devices;
    u64 timestamp_frequency;
};

// D3DKMTEscape / kernel transport request for Vulkan daemon lifecycle.
struct Escape {
    static constexpr u32 kMagic = kEscapeMagic;
    enum : u32 {
        Connect = 1,
        MapMemoryFd = 2,
        Wake = 3,
        Wait = 4,
        QueryInfo = 5,
        Disconnect = 6,
        Query = 7,
        Present = 8,
    };
    u32 magic = kMagic;
    u32 op = 0;
    u32 a = 0;
    u32 b = 0;
    u64 p = 0;
};
static_assert(sizeof(Escape) == 24);

// Guest descriptor pointed to by Escape::p when Escape::op == Escape::Present.
struct PresentWindow {
    u64 hwnd;
    u64 pixels;
    u32 width;
    u32 height;
    u32 pitch;
    u32 format;
};
static_assert(sizeof(PresentWindow) == 32);

// Guest buffer descriptor pointed to by Escape::p when Escape::op == Escape::Query.
struct QueryBuffer {
    u64 in_ptr;
    u64 out_ptr;
    u32 in_size;
    u32 out_size;
    u32 bytes_written;
    u32 op;
};
static_assert(sizeof(QueryBuffer) == 32);

// Control-socket message header sent over SOCK_SEQPACKET between kernel and pntvk daemon.
enum class ControlKind : u32 {
    MapMemoryFd = 1,
    Query = 2,
};

struct ControlHeader {
    ControlKind kind;
    u32 op;
    u32 size;      // payload bytes following this header
    u32 flags;
    u64 arg;       // MapMemoryFd: requested byte size; Query: reserved / handle
};
static_assert(sizeof(ControlHeader) == 24);

// Reply header returned by pntvk daemon for ControlKind::Query.
struct ControlReply {
    i32 status;    // 0 = OK, negative = error
    u32 size;      // payload bytes following this header
};
static_assert(sizeof(ControlReply) == 8);

// Wire opcodes for the command ring.
enum class Op : u32 {
    Pad = 0,
    Ping = 1,
    GetInstanceVersion = 2,
    EnumerateInstanceExtensions = 3,
    EnumeratePhysicalDevices = 4,
    GetPhysicalDeviceProperties = 5,
    GetPhysicalDeviceQueueFamilies = 6,
    GetPhysicalDeviceMemoryProperties = 7,
    GetPhysicalDeviceFeatures = 8,
    CreateInstance = 9,
    DestroyInstance = 10,
    CreateDevice = 11,
    DestroyDevice = 12,
    AllocateMemory = 13,
    FreeMemory = 14,
    CreateBuffer = 15,
    DestroyBuffer = 16,
    CreateImage = 17,
    DestroyImage = 18,
    Present = 19,
    // Phase 2: SPIR-V shaders, command recording, synchronization, and Win32 swapchain presentation.
    CreateShaderModule = 20,
    DestroyShaderModule = 21,
    CreateCommandPool = 22,
    DestroyCommandPool = 23,
    AllocateCommandBuffers = 24,
    BeginCommandBuffer = 25,
    EndCommandBuffer = 26,
    QueueSubmit = 27,
    CreateWin32Surface = 28,
    DestroySurface = 29,
    CreateSwapchain = 30,
    DestroySwapchain = 31,
    AcquireNextImage = 32,
    QueuePresent = 33,
    CreateSemaphore = 34,
    DestroySemaphore = 35,
    CreateFence = 36,
    DestroyFence = 37,
    WaitForFences = 38,
    ResetFences = 39,
    RunTriangleTest = 40,
    GetBufferMemoryRequirements = 41,
    BindBufferMemory = 42,
    GetImageMemoryRequirements = 43,
    BindImageMemory = 44,
    CreateImageView = 45,
    DestroyImageView = 46,
    GetFenceStatus = 47,
    ResetCommandPool = 48,
    DeviceWaitIdle = 49,
    QueueWaitIdle = 50,
    CreateRenderPass = 51,
    DestroyRenderPass = 52,
    CreateFramebuffer = 53,
    DestroyFramebuffer = 54,
    CreatePipelineLayout = 55,
    DestroyPipelineLayout = 56,
    CreateGraphicsPipeline = 57,
    DestroyPipeline = 58,
    FreeCommandBuffers = 59,
    CmdBeginRenderPass = 60,
    CmdEndRenderPass = 61,
    CmdBindPipeline = 62,
    CmdDraw = 63,
    CmdDrawIndexed = 64,
    CmdCopyImageToBuffer = 65,
    ReadMemory = 66,
    WriteMemory = 67,
    CmdBindVertexBuffers = 68,
    CmdBindIndexBuffer = 69,
    CmdCopyBuffer = 70,
    CmdSetViewport = 71,
    CmdSetScissor = 72,
    // 73..85 are reserved for descriptor sets, samplers, and barriers (#663).
    GetSwapchainImages = 86,
    CreateSampler = 73,
    DestroySampler = 74,
    CreateDescriptorSetLayout = 75,
    DestroyDescriptorSetLayout = 76,
    CreateDescriptorPool = 77,
    DestroyDescriptorPool = 78,
    ResetDescriptorPool = 79,
    AllocateDescriptorSet = 80,
    FreeDescriptorSet = 81,
    UpdateDescriptorSet = 82,
    CmdBindDescriptorSets = 83,
    CmdCopyBufferToImage = 84,
    CmdImageMemoryBarrier = 85,
    EnumerateDeviceExtensions = 87,
    GetPhysicalDeviceFormatProperties = 88,
    GetPhysicalDeviceImageFormatProperties = 89,
    CmdPushConstants = 90,
    CmdPipelineBarrierEx = 91,
    CmdClearColorImage = 92,
    CmdBlitImage = 93,
    CmdCopyImage = 94,
    ResetCommandBuffer = 95,
    CreateRenderPassEx = 96,
    CreateFramebufferEx = 97,
    CreateGraphicsPipelineEx = 98,
    CreatePipelineLayoutEx = 99,
    CreateDeviceEx = 100,
    QueueSubmitEx = 101,
    CmdBeginRenderPassEx = 102,
    CreateSwapchainEx = 103,
    // Vulkan 1.2 / 1.3 & KHR features: dynamic rendering, timeline semaphores, BDA, separate D/S layouts.
    GetPhysicalDeviceExtendedFeatures = 104,
    CmdBeginRendering = 105,
    CmdEndRendering = 106,
    CreateSemaphoreEx = 107,
    SignalSemaphore = 108,
    WaitSemaphores = 109,
    GetSemaphoreCounterValue = 110,
    GetBufferDeviceAddress = 111,
    CreateRenderPass2 = 112,
    // Additional core Vulkan 1.0/1.1 commands (compute, indirect, clear, resolve, buffer views, queries).
    CmdClearAttachments = 113,
    CmdClearDepthStencilImage = 114,
    CmdResolveImage = 115,
    CmdFillBuffer = 116,
    CmdUpdateBuffer = 117,
    CreateComputePipeline = 118,
    CmdDispatch = 119,
    CmdDispatchIndirect = 120,
    CmdDrawIndirect = 121,
    CmdDrawIndexedIndirect = 122,
    CreateBufferView = 123,
    DestroyBufferView = 124,
    CreateQueryPool = 125,
    DestroyQueryPool = 126,
    GetQueryPoolResults = 127,
    CmdResetQueryPool = 128,
    CmdBeginQuery = 129,
    CmdEndQuery = 130,
    CmdWriteTimestamp = 131,
    CmdSetDynamicState = 132,
    ExportMemoryMap = 133,
    SyncMappedMemory = 134,
};

// Common header for every ring command; `size` includes this header and must be a multiple of 8.
struct Command {
    Op op;
    u32 size;
};
static_assert(sizeof(Command) == 8);

struct SerialCmd : Command {
    u32 serial;
    u32 reserved;
};
static_assert(sizeof(SerialCmd) == 16);

struct HandleCmd : Command {
    u64 handle;
};
static_assert(sizeof(HandleCmd) == 16);

struct AllocateMemoryCmd : Command {
    u64 device;
    u64 size;
    u32 memory_type_index;
    u32 flags;
    u64 guest_handle;
};
static_assert(sizeof(AllocateMemoryCmd) == 40);

struct CreateBufferCmd : Command {
    u64 device;
    u64 size;
    u32 usage;
    u32 sharing_mode;
    u64 guest_handle;
};
static_assert(sizeof(CreateBufferCmd) == 40);

struct CreateImageCmd : Command {
    u64 device;
    u32 image_type;
    u32 format;
    u32 width;
    u32 height;
    u32 depth;
    u32 mip_levels;
    u32 array_layers;
    u32 samples;
    u32 tiling;
    u32 usage;
    u64 guest_handle;
};
static_assert(sizeof(CreateImageCmd) == 64);

struct PresentCmd : Command {
    u64 device;
    u64 image;
    u32 width;
    u32 height;
    u32 pitch;
    u32 format;
    u64 dst_offset;
};
static_assert(sizeof(PresentCmd) == 48);

// Phase 2 command structs (all 8-byte aligned).
struct CreateShaderModuleCmd : Command {
    u64 device;
    u64 guest_handle;
    u32 code_size;  // byte size of SPIR-V payload immediately following this struct
    u32 reserved;
};
static_assert(sizeof(CreateShaderModuleCmd) == 32);

struct CreateCommandPoolCmd : Command {
    u64 device;
    u64 guest_handle;
    u32 queue_family_index;
    u32 flags;
};
static_assert(sizeof(CreateCommandPoolCmd) == 32);

struct QueueSubmitCmd : Command {
    u64 device;
    u64 queue;
    u64 command_buffer;
    u64 fence;
    u32 serial;
    u32 flags;
};
static_assert(sizeof(QueueSubmitCmd) == 48);

struct CreateWin32SurfaceCmd : Command {
    u64 instance;
    u64 hwnd;
    u64 guest_handle;
};
static_assert(sizeof(CreateWin32SurfaceCmd) == 32);

struct CreateSwapchainCmd : Command {
    u64 device;
    u64 surface;
    u64 guest_handle;
    u32 width;
    u32 height;
    u32 format;
    u32 image_count;
    u32 present_mode;
    u32 reserved;
};
static_assert(sizeof(CreateSwapchainCmd) == 56);

struct QueuePresentCmd : Command {
    u64 device;
    u64 swapchain;
    u32 image_index;
    u32 serial;
};
static_assert(sizeof(QueuePresentCmd) == 32);

// Reply payload for Op::RunTriangleTest (end-to-end guest -> pntvk.dll -> kernel -> daemon GPU test).
struct TriangleTestPayload {
    u8 center_rgba[4];
    u8 corner_rgba[4];
    u32 ok;        // 1 if center is red and corner is black
    i32 vk_result; // last VkResult (0 = VK_SUCCESS)
};
static_assert(sizeof(TriangleTestPayload) == 16);

// Synchronous query request/reply payloads for Vulkan resource lifecycle calls.
struct CreateShaderModuleReq {
    u64 device;
    u32 code_size;  // byte size of SPIR-V payload immediately following this struct
    u32 reserved;
};
static_assert(sizeof(CreateShaderModuleReq) == 16);

struct CreateBufferReq {
    u64 device;
    u64 size;
    u32 usage;
    u32 sharing_mode;
};
static_assert(sizeof(CreateBufferReq) == 24);

struct AllocateMemoryReq {
    u64 device;
    u64 size;
    u32 memory_type_index;
    u32 flags;
};
static_assert(sizeof(AllocateMemoryReq) == 24);

struct BindBufferMemoryReq {
    u64 device;
    u64 buffer;
    u64 memory;
    u64 offset;
};
static_assert(sizeof(BindBufferMemoryReq) == 32);

struct DestroyResourceReq {
    u64 device;
    u64 handle;
};
static_assert(sizeof(DestroyResourceReq) == 16);

struct MemoryRequirementsPayload {
    u64 size;
    u64 alignment;
    u32 memory_type_bits;
    u32 reserved;
};
static_assert(sizeof(MemoryRequirementsPayload) == 24);

struct CreateImageReq {
    u64 device;
    u32 image_type;
    u32 format;
    u32 width;
    u32 height;
    u32 depth;
    u32 mip_levels;
    u32 array_layers;
    u32 samples;
    u32 tiling;
    u32 usage;
    u32 sharing_mode;
    u32 initial_layout;
    u32 flags;
    u32 reserved;
};
static_assert(sizeof(CreateImageReq) == 64);

struct BindImageMemoryReq {
    u64 device;
    u64 image;
    u64 memory;
    u64 offset;
};
static_assert(sizeof(BindImageMemoryReq) == 32);

struct CreateImageViewReq {
    u64 device;
    u64 image;
    u32 view_type;
    u32 format;
    u32 aspect_mask;
    u32 base_mip_level;
    u32 level_count;
    u32 base_array_layer;
    u32 layer_count;
    u8 swizzle[4];  // VkComponentSwizzle r, g, b, a (0 = IDENTITY)
};
static_assert(sizeof(CreateImageViewReq) == 48);

struct CreateFenceReq {
    u64 device;
    u32 flags;  // bit 0 = VK_FENCE_CREATE_SIGNALED_BIT
    u32 reserved;
};
static_assert(sizeof(CreateFenceReq) == 16);

struct WaitFenceReq {
    u64 device;
    u64 fence;
    u64 timeout_ns;
};
static_assert(sizeof(WaitFenceReq) == 24);

struct ResetCommandPoolReq {
    u64 device;
    u64 pool;
    u32 flags;
    u32 reserved;
};
static_assert(sizeof(ResetCommandPoolReq) == 24);

struct CreateCommandPoolReq {
    u64 device;
    u32 queue_family_index;
    u32 flags;
};
static_assert(sizeof(CreateCommandPoolReq) == 16);

struct CreateRenderPassReq {
    u64 device;
    u32 color_format;
    u32 load_op;
    u32 store_op;
    u32 initial_layout;
    u32 final_layout;
    u32 attachment_layout;  // while it is drawn on
};
static_assert(sizeof(CreateRenderPassReq) == 32);

struct CreateFramebufferReq {
    u64 device;
    u64 render_pass;
    u64 color_view;
    u32 width;
    u32 height;
    u32 layers;
    u32 reserved;
};
static_assert(sizeof(CreateFramebufferReq) == 40);

struct CreateGraphicsPipelineReq {
    u64 device;
    u64 render_pass;
    u64 layout;
    u64 vert_shader;
    u64 frag_shader;
    float viewport[6];  // x, y, width, height, depths
    i32 scissor_x, scissor_y;
    u32 scissor_width, scissor_height;
    u32 topology;
    u32 cull_mode;
    u32 front_face;
    float line_width;
    u32 color_write_mask;
    u32 reserved;
};
static_assert(sizeof(CreateGraphicsPipelineReq) == 104);

struct AllocateCmdBufReq {
    u64 device;
    u64 command_pool;
    u32 level;
    u32 reserved;
};
static_assert(sizeof(AllocateCmdBufReq) == 24);

struct BeginCmdBufReq {
    u64 device;
    u64 cmd;
    u32 flags;
    u32 reserved;
};
static_assert(sizeof(BeginCmdBufReq) == 24);

struct CmdBeginRenderPassReq {
    u64 device;
    u64 cmd;
    u64 render_pass;
    u64 framebuffer;
    i32 x;
    i32 y;
    u32 width;
    u32 height;
    float clear_rgba[4];
};
static_assert(sizeof(CmdBeginRenderPassReq) == 64);

struct CmdBindPipelineReq {
    u64 device;
    u64 cmd;
    u64 pipeline;
    u32 bind_point;
    u32 reserved;
};
static_assert(sizeof(CmdBindPipelineReq) == 32);

struct CmdDrawReq {
    u64 device;
    u64 cmd;
    u32 vertex_count;
    u32 instance_count;
    u32 first_vertex;
    u32 first_instance;
};
static_assert(sizeof(CmdDrawReq) == 32);

struct CmdDrawIndexedReq {
    u64 device;
    u64 cmd;
    u32 index_count;
    u32 instance_count;
    u32 first_index;
    i32 vertex_offset;
    u32 first_instance;
    u32 reserved;
};
static_assert(sizeof(CmdDrawIndexedReq) == 40);

struct SubmitCmdReq {
    u64 device;
    u64 cmd;
    u64 fence;
    u64 wait_semaphore;
    u64 signal_semaphore;
    u32 wait_stage;
    u32 reserved;
};
static_assert(sizeof(SubmitCmdReq) == 48);

struct CmdCopyImageToBufferReq {
    u64 device;
    u64 cmd;
    u64 src_image;
    u64 dst_buffer;
    u64 buffer_offset;
    u32 row_length;
    u32 image_height;
    u32 src_layout;
    u32 aspect_mask;
    u32 mip_level;
    u32 base_layer;
    u32 layer_count;
    i32 x, y, z;
    u32 width;
    u32 height;
    u32 depth;
    u32 reserved;
};
static_assert(sizeof(CmdCopyImageToBufferReq) == 96);

struct MemoryIoReq {
    u64 device;
    u64 memory;
    u64 offset;
    u32 size;
    u32 reserved;
};
static_assert(sizeof(MemoryIoReq) == 32);

struct CmdBindVertexBufferReq {
    u64 device;
    u64 cmd;
    u64 buffer;
    u64 offset;
    u32 binding;
    u32 reserved;
};
static_assert(sizeof(CmdBindVertexBufferReq) == 40);

struct CmdBindIndexBufferReq {
    u64 device;
    u64 cmd;
    u64 buffer;
    u64 offset;
    u32 index_type;
    u32 reserved;
};
static_assert(sizeof(CmdBindIndexBufferReq) == 40);

struct CmdCopyBufferReq {
    u64 device;
    u64 cmd;
    u64 src_buffer;
    u64 dst_buffer;
    u64 src_offset;
    u64 dst_offset;
    u64 size;
};
static_assert(sizeof(CmdCopyBufferReq) == 56);

struct CmdSetViewportReq {
    u64 device;
    u64 cmd;
    float x;
    float y;
    float width;
    float height;
    float min_depth;
    float max_depth;
};
static_assert(sizeof(CmdSetViewportReq) == 40);

struct CmdSetScissorReq {
    u64 device;
    u64 cmd;
    i32 x;
    i32 y;
    u32 width;
    u32 height;
};
static_assert(sizeof(CmdSetScissorReq) == 32);

constexpr u32 kMaxSwapchainImages = 8;

struct CreateWin32SurfaceReq {
    u64 instance;
    u64 hwnd;
};
static_assert(sizeof(CreateWin32SurfaceReq) == 16);

struct CreateSwapchainReq {
    u64 device;
    u64 surface;
    u32 width;
    u32 height;
    u32 format;
    u32 image_count;
    u32 present_mode;
    u32 reserved;
};
static_assert(sizeof(CreateSwapchainReq) == 40);

struct GetSwapchainImagesReq {
    u64 device;
    u64 swapchain;
};
static_assert(sizeof(GetSwapchainImagesReq) == 16);

struct AcquireNextImageReq {
    u64 device;
    u64 swapchain;
    u64 timeout_ns;
    u64 semaphore;
    u64 fence;
};
static_assert(sizeof(AcquireNextImageReq) == 40);

struct QueuePresentReq {
    u64 device;
    u64 swapchain;
    u32 image_index;
    u32 reserved;
    u64 wait_semaphore;
};
static_assert(sizeof(QueuePresentReq) == 32);

constexpr u32 kMaxPipelineDescriptorSetLayouts = 8;
constexpr u32 kMaxDescriptorSetBindings = 128;
constexpr u32 kMaxDescriptorPoolSizes = 16;
constexpr u32 kMaxBoundDescriptorSets = 8;
constexpr u32 kMaxDynamicOffsets = 32;

struct CreatePipelineLayoutReq {
    u64 device;
    u32 set_layout_count;
    u32 reserved;
    u64 set_layouts[kMaxPipelineDescriptorSetLayouts];
};
static_assert(sizeof(CreatePipelineLayoutReq) == 80);

struct CreateSamplerReq {
    u64 device;
    u32 mag_filter;
    u32 min_filter;
    u32 mipmap_mode;
    u32 address_mode_u;
    u32 address_mode_v;
    u32 address_mode_w;
    float mip_lod_bias;
    u32 anisotropy_enable;
    float max_anisotropy;
    u32 compare_enable;
    u32 compare_op;
    float min_lod;
    float max_lod;
    u32 border_color;
    u32 unnormalized_coordinates;
    u32 reserved;
};
static_assert(sizeof(CreateSamplerReq) == 72);

struct DescriptorSetLayoutBindingPayload {
    u32 binding;
    u32 descriptor_type;
    u32 descriptor_count;
    u32 stage_flags;
};
static_assert(sizeof(DescriptorSetLayoutBindingPayload) == 16);

struct CreateDescriptorSetLayoutReq {
    u64 device;
    u32 flags;
    u32 binding_count;
    DescriptorSetLayoutBindingPayload bindings[kMaxDescriptorSetBindings];
};
static_assert(sizeof(CreateDescriptorSetLayoutReq) == 16 + 16 * kMaxDescriptorSetBindings);

struct DescriptorPoolSizePayload {
    u32 type;
    u32 descriptor_count;
};
static_assert(sizeof(DescriptorPoolSizePayload) == 8);

struct CreateDescriptorPoolReq {
    u64 device;
    u32 flags;
    u32 max_sets;
    u32 pool_size_count;
    u32 reserved;
    DescriptorPoolSizePayload pool_sizes[kMaxDescriptorPoolSizes];
};
static_assert(sizeof(CreateDescriptorPoolReq) == 24 + 8 * kMaxDescriptorPoolSizes);

struct ResetDescriptorPoolReq {
    u64 device;
    u64 pool;
    u32 flags;
    u32 reserved;
};
static_assert(sizeof(ResetDescriptorPoolReq) == 24);

struct AllocateDescriptorSetReq {
    u64 device;
    u64 pool;
    u64 set_layout;
};
static_assert(sizeof(AllocateDescriptorSetReq) == 24);

struct AllocateDescriptorSetReply {
    u64 handle;
    i32 vk_result;
    u32 reserved;
};
static_assert(sizeof(AllocateDescriptorSetReply) == 16);

struct FreeDescriptorSetReq {
    u64 device;
    u64 pool;
    u64 set;
};
static_assert(sizeof(FreeDescriptorSetReq) == 24);

struct UpdateDescriptorSetReq {
    u64 device;
    u64 dst_set;
    u32 dst_binding;
    u32 dst_array_element;
    u32 descriptor_type;
    u32 is_image;  // 0 = buffer, 1 = image/sampler, 2 = texel buffer view (in buffer field)
    // Buffer info (when is_image == 0) or buffer view handle (when is_image == 2)
    u64 buffer;
    u64 offset;
    u64 range;
    // Image info (when is_image != 0)
    u64 sampler;
    u64 image_view;
    u32 image_layout;
    u32 reserved;
};
static_assert(sizeof(UpdateDescriptorSetReq) == 80);

struct CmdBindDescriptorSetsReq {
    u64 device;
    u64 cmd;
    u64 pipeline_layout;
    u32 pipeline_bind_point;
    u32 first_set;
    u32 set_count;
    u32 dynamic_offset_count;
    u64 sets[kMaxBoundDescriptorSets];
    u32 dynamic_offsets[kMaxDynamicOffsets];
};
static_assert(sizeof(CmdBindDescriptorSetsReq) == 104 + 4 * kMaxDynamicOffsets);

struct CmdCopyBufferToImageReq {
    u64 device;
    u64 cmd;
    u64 src_buffer;
    u64 dst_image;
    u32 dst_image_layout;
    u32 aspect_mask;
    u64 buffer_offset;
    u32 buffer_row_length;
    u32 buffer_image_height;
    u32 mip_level;
    u32 base_array_layer;
    u32 layer_count;
    i32 offset_x;
    i32 offset_y;
    i32 offset_z;
    u32 extent_w;
    u32 extent_h;
    u32 extent_d;
    u32 reserved;
};
static_assert(sizeof(CmdCopyBufferToImageReq) == 96);

struct CmdImageMemoryBarrierReq {
    u64 device;
    u64 cmd;
    u64 image;
    u32 src_stage_mask;
    u32 dst_stage_mask;
    u32 src_access_mask;
    u32 dst_access_mask;
    u32 old_layout;
    u32 new_layout;
    u32 aspect_mask;
    u32 base_mip_level;
    u32 level_count;
    u32 base_array_layer;
    u32 layer_count;
    u32 reserved;
};
static_assert(sizeof(CmdImageMemoryBarrierReq) == 72);

struct SyncObjCmd : Command {
    u64 device;
    u64 guest_handle;
    u32 flags;
    u32 reserved;
};
static_assert(sizeof(SyncObjCmd) == 32);

// Minimum valid byte size for each opcode; returns 0 for unknown opcodes.
inline constexpr u32 min_command_size(Op op) {
    switch (op) {
    case Op::Pad: return sizeof(Command);
    case Op::Ping:
    case Op::GetInstanceVersion:
    case Op::EnumerateInstanceExtensions:
    case Op::EnumeratePhysicalDevices: return sizeof(SerialCmd);
    case Op::GetPhysicalDeviceProperties:
    case Op::GetPhysicalDeviceQueueFamilies:
    case Op::GetPhysicalDeviceMemoryProperties:
    case Op::GetPhysicalDeviceFeatures:
    case Op::CreateInstance:
    case Op::DestroyInstance:
    case Op::CreateDevice:
    case Op::DestroyDevice:
    case Op::FreeMemory:
    case Op::DestroyBuffer:
    case Op::DestroyImage:
    case Op::DestroyShaderModule:
    case Op::DestroyCommandPool:
    case Op::AllocateCommandBuffers:
    case Op::BeginCommandBuffer:
    case Op::EndCommandBuffer:
    case Op::DestroySurface:
    case Op::DestroySwapchain:
    case Op::AcquireNextImage:
    case Op::DestroySemaphore:
    case Op::DestroyFence:
    case Op::WaitForFences:
    case Op::ResetFences:
    case Op::RunTriangleTest:
    case Op::GetBufferMemoryRequirements:
    case Op::BindBufferMemory:
    case Op::GetImageMemoryRequirements:
    case Op::BindImageMemory:
    case Op::CreateImageView:
    case Op::DestroyImageView:
    case Op::GetFenceStatus:
    case Op::ResetCommandPool:
    case Op::DeviceWaitIdle:
    case Op::QueueWaitIdle:
    case Op::CreateRenderPass:
    case Op::DestroyRenderPass:
    case Op::CreateFramebuffer:
    case Op::DestroyFramebuffer:
    case Op::CreatePipelineLayout:
    case Op::DestroyPipelineLayout:
    case Op::CreateGraphicsPipeline:
    case Op::DestroyPipeline:
    case Op::FreeCommandBuffers:
    case Op::CmdBeginRenderPass:
    case Op::CmdEndRenderPass:
    case Op::CmdBindPipeline:
    case Op::CmdDraw:
    case Op::CmdDrawIndexed:
    case Op::CmdCopyImageToBuffer:
    case Op::ReadMemory:
    case Op::WriteMemory:
    case Op::CmdBindVertexBuffers:
    case Op::CmdBindIndexBuffer:
    case Op::CmdCopyBuffer:
    case Op::CmdSetViewport:
    case Op::CmdSetScissor:
    case Op::GetSwapchainImages:
    case Op::CreateSampler:
    case Op::DestroySampler:
    case Op::CreateDescriptorSetLayout:
    case Op::DestroyDescriptorSetLayout:
    case Op::CreateDescriptorPool:
    case Op::DestroyDescriptorPool:
    case Op::ResetDescriptorPool:
    case Op::AllocateDescriptorSet:
    case Op::FreeDescriptorSet:
    case Op::UpdateDescriptorSet:
    case Op::CmdBindDescriptorSets:
    case Op::CmdCopyBufferToImage:
    case Op::CmdImageMemoryBarrier:
    case Op::EnumerateDeviceExtensions:
    case Op::GetPhysicalDeviceFormatProperties:
    case Op::GetPhysicalDeviceImageFormatProperties:
    case Op::CmdPushConstants:
    case Op::CmdPipelineBarrierEx:
    case Op::CmdClearColorImage:
    case Op::CmdBlitImage:
    case Op::CmdCopyImage:
    case Op::ResetCommandBuffer:
    case Op::CreateRenderPassEx:
    case Op::CreateFramebufferEx:
    case Op::CreateGraphicsPipelineEx:
    case Op::CreatePipelineLayoutEx:
    case Op::CreateDeviceEx:
    case Op::QueueSubmitEx:
    case Op::CmdBeginRenderPassEx:
    case Op::CreateSwapchainEx:
    case Op::GetPhysicalDeviceExtendedFeatures:
    case Op::CmdBeginRendering:
    case Op::CmdEndRendering:
    case Op::CreateSemaphoreEx:
    case Op::SignalSemaphore:
    case Op::WaitSemaphores:
    case Op::GetSemaphoreCounterValue:
    case Op::GetBufferDeviceAddress:
    case Op::CreateRenderPass2:
    case Op::CmdClearAttachments:
    case Op::CmdClearDepthStencilImage:
    case Op::CmdResolveImage:
    case Op::CmdFillBuffer:
    case Op::CmdUpdateBuffer:
    case Op::CreateComputePipeline:
    case Op::CmdDispatch:
    case Op::CmdDispatchIndirect:
    case Op::CmdDrawIndirect:
    case Op::CmdDrawIndexedIndirect:
    case Op::CreateBufferView:
    case Op::DestroyBufferView:
    case Op::CreateQueryPool:
    case Op::DestroyQueryPool:
    case Op::GetQueryPoolResults:
    case Op::CmdResetQueryPool:
    case Op::CmdBeginQuery:
    case Op::CmdEndQuery:
    case Op::CmdWriteTimestamp:
    case Op::CmdSetDynamicState:
    case Op::ExportMemoryMap:
    case Op::SyncMappedMemory: return sizeof(HandleCmd);
    case Op::AllocateMemory: return sizeof(AllocateMemoryCmd);
    case Op::CreateBuffer: return sizeof(CreateBufferCmd);
    case Op::CreateImage: return sizeof(CreateImageCmd);
    case Op::Present: return sizeof(PresentCmd);
    case Op::CreateShaderModule: return sizeof(CreateShaderModuleCmd);
    case Op::CreateCommandPool: return sizeof(CreateCommandPoolCmd);
    case Op::QueueSubmit: return sizeof(QueueSubmitCmd);
    case Op::CreateWin32Surface: return sizeof(CreateWin32SurfaceCmd);
    case Op::CreateSwapchain: return sizeof(CreateSwapchainCmd);
    case Op::QueuePresent: return sizeof(QueuePresentCmd);
    case Op::CreateSemaphore:
    case Op::CreateFence: return sizeof(SyncObjCmd);
    }
    return 0;
}

inline constexpr bool is_valid_command_header(const Command& cmd) {
    if ((cmd.size & 7u) != 0) return false;
    if (cmd.size < sizeof(Command) || cmd.size > kMaxCommandBytes) return false;
    const u32 min_sz = min_command_size(cmd.op);
    return min_sz != 0 && cmd.size >= min_sz;
}

// Phase 1 query response payloads returned over the daemon's reply socket (no Vulkan headers needed).
constexpr u32 kMaxNameBytes = 256;
constexpr u32 kMaxMemoryTypes = 32;
constexpr u32 kMaxMemoryHeaps = 16;

struct ExtensionPropertyPayload {
    char name[kMaxNameBytes];
    u32 spec_version;
    u32 reserved;
};
static_assert(sizeof(ExtensionPropertyPayload) == 264);

struct PhysicalDevicePropsPayload {
    u32 api_version;
    u32 driver_version;
    u32 vendor_id;
    u32 device_id;
    u32 device_type;
    u32 max_image_dimension_2d;
    u32 max_bound_descriptor_sets;
    u32 max_push_constants_size;
    u64 min_uniform_buffer_offset_alignment;
    u64 min_storage_buffer_offset_alignment;
    char device_name[kMaxNameBytes];
    u8 pipeline_cache_uuid[16];
    u8 limits[504];  // exact Khronos VkPhysicalDeviceLimits ABI layout (Vulkan 1.0-1.4)
};
static_assert(sizeof(PhysicalDevicePropsPayload) == 824);

struct QueueFamilyPropsPayload {
    u32 queue_flags;
    u32 queue_count;
    u32 timestamp_valid_bits;
    u32 min_image_transfer_granularity[3];
};
static_assert(sizeof(QueueFamilyPropsPayload) == 24);

struct MemoryTypePayload {
    u32 property_flags;
    u32 heap_index;
};
static_assert(sizeof(MemoryTypePayload) == 8);

struct MemoryHeapPayload {
    u64 size;
    u32 flags;
    u32 reserved;
};
static_assert(sizeof(MemoryHeapPayload) == 16);

struct MemoryPropertiesPayload {
    u32 memory_type_count;
    u32 memory_heap_count;
    MemoryTypePayload memory_types[kMaxMemoryTypes];
    MemoryHeapPayload memory_heaps[kMaxMemoryHeaps];
};
static_assert(sizeof(MemoryPropertiesPayload) == 520);

struct PhysicalDeviceFeaturesPayload {
    u64 bitmask_lo;  // packed core Vulkan 1.0 VkPhysicalDeviceFeatures flags
    u64 bitmask_hi;
};
static_assert(sizeof(PhysicalDeviceFeaturesPayload) == 16);

// Extended synchronous query payloads for basic real-world Vulkan 1.0/1.1 apps & windowed swapchains.
constexpr u32 kMaxAttachments = 8;
constexpr u32 kMaxSubpassDeps = 8;
constexpr u32 kMaxPushConstantRanges = 8;
constexpr u32 kMaxVertexBindings = 16;
constexpr u32 kMaxVertexAttribs = 32;
constexpr u32 kMaxDynamicStates = 16;
constexpr u32 kMaxSubmitCmds = 16;
constexpr u32 kMaxSubmitSems = 8;
constexpr u32 kMaxPushConstantBytes = 256;
constexpr u32 kMaxDeviceExts = 32;

// Bitmask for CreateDeviceExReq::ext_features_mask (only enabled when host truly supports them).
constexpr u32 kExtFeatDynamicRendering = 1u << 0;
constexpr u32 kExtFeatTimelineSemaphore = 1u << 1;
constexpr u32 kExtFeatBufferDeviceAddress = 1u << 2;
constexpr u32 kExtFeatBufferDeviceAddressCaptureReplay = 1u << 3;
constexpr u32 kExtFeatBufferDeviceAddressMultiDevice = 1u << 4;
constexpr u32 kExtFeatSeparateDepthStencilLayouts = 1u << 5;
constexpr u32 kExtFeatScalarBlockLayout = 1u << 6;

struct GetFormatPropertiesReq {
    u64 physical_device;
    u32 format;
    u32 reserved;
};
static_assert(sizeof(GetFormatPropertiesReq) == 16);

struct FormatPropertiesPayload {
    u32 linear_tiling;
    u32 optimal_tiling;
    u32 buffer;
    u32 reserved;
};
static_assert(sizeof(FormatPropertiesPayload) == 16);

struct GetImageFormatPropertiesReq {
    u64 physical_device;
    u32 format;
    u32 type;
    u32 tiling;
    u32 usage;
    u32 flags;
    u32 reserved;
};
static_assert(sizeof(GetImageFormatPropertiesReq) == 32);

struct ImageFormatPropertiesPayload {
    u32 max_width;
    u32 max_height;
    u32 max_depth;
    u32 max_mip_levels;
    u32 max_array_layers;
    u32 sample_counts;
    u64 max_resource_size;
    i32 vk_result;
    u32 reserved;
};
static_assert(sizeof(ImageFormatPropertiesPayload) == 40);

struct CreateDeviceExReq {
    u64 physical_device;
    u64 features_lo;
    u32 queue_family_index;
    u32 has_features;
    u32 ext_count;
    u32 ext_features_mask;
    char exts[kMaxDeviceExts][64];
};
static_assert(sizeof(CreateDeviceExReq) == 32 + kMaxDeviceExts * 64);

struct AttachmentDescPayload {
    u32 flags;
    u32 format;
    u32 samples;
    u32 load_op;
    u32 store_op;
    u32 stencil_load_op;
    u32 stencil_store_op;
    u32 initial_layout;
    u32 final_layout;
};
static_assert(sizeof(AttachmentDescPayload) == 36);

struct AttachmentRefPayload {
    u32 attachment;
    u32 layout;
};
static_assert(sizeof(AttachmentRefPayload) == 8);

struct SubpassDepPayload {
    u32 src_subpass;
    u32 dst_subpass;
    u32 src_stage;
    u32 dst_stage;
    u32 src_access;
    u32 dst_access;
    u32 dep_flags;
};
static_assert(sizeof(SubpassDepPayload) == 28);

struct CreateRenderPassExReq {
    u64 device;
    u32 attachment_count;
    u32 color_ref_count;
    u32 has_depth_ref;
    u32 dependency_count;
    AttachmentDescPayload attachments[kMaxAttachments];
    AttachmentRefPayload color_refs[kMaxAttachments];
    AttachmentRefPayload depth_ref;
    SubpassDepPayload dependencies[kMaxSubpassDeps];
};

struct CreateFramebufferExReq {
    u64 device;
    u64 render_pass;
    u32 width;
    u32 height;
    u32 layers;
    u32 attachment_count;
    u64 attachments[kMaxAttachments];
};
static_assert(sizeof(CreateFramebufferExReq) == 32 + 8 * kMaxAttachments);

struct PushConstantRangePayload {
    u32 stage_flags;
    u32 offset;
    u32 size;
};
static_assert(sizeof(PushConstantRangePayload) == 12);

struct CreatePipelineLayoutExReq {
    u64 device;
    u32 set_layout_count;
    u32 push_constant_count;
    u64 set_layouts[kMaxPipelineDescriptorSetLayouts];
    PushConstantRangePayload push_constants[kMaxPushConstantRanges];
};

struct VertexBindingPayload {
    u32 binding;
    u32 stride;
    u32 input_rate;
};
static_assert(sizeof(VertexBindingPayload) == 12);

struct VertexAttribPayload {
    u32 location;
    u32 binding;
    u32 format;
    u32 offset;
};
static_assert(sizeof(VertexAttribPayload) == 16);

struct BlendAttachmentPayload {
    u32 blend_enable;
    u32 src_color;
    u32 dst_color;
    u32 color_op;
    u32 src_alpha;
    u32 dst_alpha;
    u32 alpha_op;
    u32 color_write_mask;
};
static_assert(sizeof(BlendAttachmentPayload) == 32);

struct StencilOpPayload {
    u32 fail_op;
    u32 pass_op;
    u32 depth_fail_op;
    u32 compare_op;
    u32 compare_mask;
    u32 write_mask;
    u32 reference;
};
static_assert(sizeof(StencilOpPayload) == 28);

struct CreateGraphicsPipelineExReq {
    u64 device;
    u64 render_pass;
    u64 layout;
    u64 vert_shader;
    u64 frag_shader;
    u64 geom_shader;
    char vert_entry[64];
    char frag_entry[64];
    char geom_entry[64];
    u32 binding_count;
    u32 attrib_count;
    VertexBindingPayload bindings[kMaxVertexBindings];
    VertexAttribPayload attribs[kMaxVertexAttribs];
    u32 topology;
    u32 primitive_restart;
    u32 viewport_count;
    u32 scissor_count;
    float viewport[6];
    i32 scissor_x;
    i32 scissor_y;
    u32 scissor_w;
    u32 scissor_h;
    u32 depth_clamp;
    u32 rasterizer_discard;
    u32 polygon_mode;
    u32 cull_mode;
    u32 front_face;
    u32 depth_bias_enable;
    float depth_bias_const;
    float depth_bias_clamp;
    float depth_bias_slope;
    float line_width;
    u32 samples;
    u32 sample_shading;
    float min_sample_shading;
    u32 alpha_to_coverage;
    u32 alpha_to_one;
    u32 has_depth_stencil;
    u32 depth_test;
    u32 depth_write;
    u32 depth_compare_op;
    u32 depth_bounds_test;
    u32 stencil_test;
    StencilOpPayload front_stencil;
    StencilOpPayload back_stencil;
    float min_depth_bounds;
    float max_depth_bounds;
    u32 logic_op_enable;
    u32 logic_op;
    u32 blend_attachment_count;
    BlendAttachmentPayload blend_attachments[kMaxAttachments];
    float blend_constants[4];
    u32 dynamic_state_count;
    u32 dynamic_states[kMaxDynamicStates];
    u32 subpass;
    u32 use_dynamic_rendering;
    u32 dr_view_mask;
    u32 dr_color_attachment_count;
    u32 dr_color_formats[kMaxAttachments];
    u32 dr_depth_format;
    u32 dr_stencil_format;
};

struct CmdBeginRenderPassExReq {
    u64 device;
    u64 cmd;
    u64 render_pass;
    u64 framebuffer;
    i32 x;
    i32 y;
    u32 width;
    u32 height;
    u32 clear_count;
    u32 reserved;
    float clears[kMaxAttachments][4];
};

struct SubmitCmdExReq {
    u64 device;
    u64 fence;
    u32 cmd_count;
    u32 wait_count;
    u32 signal_count;
    u32 has_timeline;
    u64 cmds[kMaxSubmitCmds];
    u64 wait_semaphores[kMaxSubmitSems];
    u32 wait_stages[kMaxSubmitSems];
    u64 signal_semaphores[kMaxSubmitSems];
    u32 wait_value_count;
    u32 signal_value_count;
    u64 wait_values[kMaxSubmitSems];
    u64 signal_values[kMaxSubmitSems];
};

struct CmdPushConstantsReq {
    u64 device;
    u64 cmd;
    u64 layout;
    u32 stage_flags;
    u32 offset;
    u32 size;
    u32 reserved;
    u8 data[kMaxPushConstantBytes];
};

struct CmdPipelineBarrierExReq {
    u64 device;
    u64 cmd;
    u32 src_stage;
    u32 dst_stage;
    u32 dep_flags;
    u32 has_mem_barrier;
    u32 mem_src_access;
    u32 mem_dst_access;
    u32 has_buf_barrier;
    u32 buf_src_access;
    u32 buf_dst_access;
    u32 reserved;
    u64 buffer;
    u64 offset;
    u64 size;
};

struct CmdClearColorImageReq {
    u64 device;
    u64 cmd;
    u64 image;
    u32 layout;
    u32 aspect_mask;
    u32 base_mip;
    u32 level_count;
    u32 base_layer;
    u32 layer_count;
    u32 reserved;
    float color[4];
};

struct CmdBlitImageReq {
    u64 device;
    u64 cmd;
    u64 src_image;
    u64 dst_image;
    u32 src_layout;
    u32 dst_layout;
    u32 filter;
    u32 src_aspect;
    u32 src_mip;
    u32 src_base_layer;
    u32 src_layer_count;
    u32 dst_aspect;
    u32 dst_mip;
    u32 dst_base_layer;
    u32 dst_layer_count;
    u32 reserved;
    i32 src_off[2][3];
    i32 dst_off[2][3];
};

struct CmdCopyImageReq {
    u64 device;
    u64 cmd;
    u64 src_image;
    u64 dst_image;
    u32 src_layout;
    u32 dst_layout;
    u32 src_aspect;
    u32 src_mip;
    u32 src_base_layer;
    u32 src_layer_count;
    i32 src_x;
    i32 src_y;
    i32 src_z;
    u32 dst_aspect;
    u32 dst_mip;
    u32 dst_base_layer;
    u32 dst_layer_count;
    i32 dst_x;
    i32 dst_y;
    i32 dst_z;
    u32 width;
    u32 height;
    u32 depth;
    u32 reserved;
};

struct ResetCmdBufReq {
    u64 device;
    u64 cmd;
    u32 flags;
    u32 reserved;
};
static_assert(sizeof(ResetCmdBufReq) == 24);

struct CreateSwapchainExReply {
    u64 swapchain;
    u32 present_mem_id;
    u32 present_mem_size;
};
static_assert(sizeof(CreateSwapchainExReply) == 16);

// Real queried extended features & properties for VK_KHR_dynamic_rendering,
// VK_KHR_timeline_semaphore, VK_KHR_buffer_device_address, VK_KHR_separate_depth_stencil_layouts.
struct ExtendedFeaturesPayload {
    u32 dynamic_rendering;
    u32 timeline_semaphore;
    u32 buffer_device_address;
    u32 buffer_device_address_capture_replay;
    u32 buffer_device_address_multi_device;
    u32 separate_depth_stencil_layouts;
    u32 scalar_block_layout;
    u32 host_api_version;
    u32 driver_id;
    u32 supported_depth_resolve_modes;
    u32 supported_stencil_resolve_modes;
    u32 independent_resolve_none;
    u32 independent_resolve;
    u32 reserved0;
    u64 max_timeline_semaphore_value_difference;
    char driver_name[256];
    char driver_info[256];
    u8 conformance[4];
    u32 reserved1;
};
static_assert(sizeof(ExtendedFeaturesPayload) == 584);

struct CreateRenderPass2Req {
    u64 device;
    u32 attachment_count;
    u32 color_ref_count;
    u32 has_depth_ref;
    u32 has_resolve_refs;
    u32 dependency_count;
    u32 view_mask;
    u32 has_ds_resolve;
    u32 depth_resolve_mode;
    u32 stencil_resolve_mode;
    u32 ds_resolve_attachment;
    u32 ds_resolve_layout;
    u32 ds_resolve_aspect;
    AttachmentDescPayload attachments[kMaxAttachments];
    AttachmentRefPayload color_refs[kMaxAttachments];
    AttachmentRefPayload resolve_refs[kMaxAttachments];
    AttachmentRefPayload depth_ref;
    u32 depth_aspect;
    u32 reserved;
    SubpassDepPayload dependencies[kMaxSubpassDeps];
    i32 dep_view_offsets[kMaxSubpassDeps];
};

struct ClearAttachmentPayload {
    u32 aspect_mask;
    u32 color_attachment;
    u32 clear_value[4];
};
static_assert(sizeof(ClearAttachmentPayload) == 24);

struct ClearRectPayload {
    i32 x;
    i32 y;
    u32 width;
    u32 height;
    u32 base_array_layer;
    u32 layer_count;
};
static_assert(sizeof(ClearRectPayload) == 24);

struct CmdClearAttachmentsReq {
    u64 device;
    u64 cmd;
    u32 attachment_count;
    u32 rect_count;
    ClearAttachmentPayload attachments[kMaxAttachments];
    ClearRectPayload rects[kMaxAttachments];
};

struct CmdClearDepthStencilImageReq {
    u64 device;
    u64 cmd;
    u64 image;
    u32 layout;
    float depth;
    u32 stencil;
    u32 aspect_mask;
    u32 base_mip;
    u32 level_count;
    u32 base_layer;
    u32 layer_count;
};

struct CmdResolveImageReq {
    u64 device;
    u64 cmd;
    u64 src_image;
    u64 dst_image;
    u32 src_layout;
    u32 dst_layout;
    u32 src_aspect;
    u32 src_mip;
    u32 src_base_layer;
    u32 src_layer_count;
    i32 src_x;
    i32 src_y;
    i32 src_z;
    u32 dst_aspect;
    u32 dst_mip;
    u32 dst_base_layer;
    u32 dst_layer_count;
    i32 dst_x;
    i32 dst_y;
    i32 dst_z;
    u32 width;
    u32 height;
    u32 depth;
    u32 reserved;
};

struct CmdFillBufferReq {
    u64 device;
    u64 cmd;
    u64 buffer;
    u64 offset;
    u64 size;
    u32 data;
    u32 reserved;
};

struct CmdUpdateBufferReq {
    u64 device;
    u64 cmd;
    u64 buffer;
    u64 offset;
    u32 size;  // payload bytes immediately follow this header
    u32 reserved;
};

struct CreateComputePipelineReq {
    u64 device;
    u64 layout;
    u64 shader;
    char entry[64];
};

struct CmdDispatchReq {
    u64 device;
    u64 cmd;
    u32 gx;
    u32 gy;
    u32 gz;
    u32 reserved;
};

struct CmdIndirectReq {
    u64 device;
    u64 cmd;
    u64 buffer;
    u64 offset;
    u32 draw_count;
    u32 stride;
};

struct CreateBufferViewReq {
    u64 device;
    u64 buffer;
    u32 format;
    u32 reserved;
    u64 offset;
    u64 range;
};

struct CreateQueryPoolReq {
    u64 device;
    u32 query_type;
    u32 query_count;
    u32 pipeline_statistics;
    u32 reserved;
};

struct GetQueryPoolResultsReq {
    u64 device;
    u64 pool;
    u32 first_query;
    u32 query_count;
    u64 stride;
    u32 flags;
    u32 data_size;
};

struct CmdQueryReq {
    u64 device;
    u64 cmd;
    u64 pool;
    u32 first_or_query;
    u32 count_or_flags;
};

struct CmdSetDynamicStateReq {
    u64 device;
    u64 cmd;
    u32 kind;    // 0=LineWidth, 1=DepthBias, 2=BlendConstants, 3=DepthBounds, 4=StencilCmp, 5=StencilWr, 6=StencilRef
    u32 face;    // VkStencilFaceFlags for kinds 4..6
    u32 value;   // mask or reference for kinds 4..6
    u32 reserved;
    float f[4];
};
static_assert(sizeof(CmdSetDynamicStateReq) == 48);

struct RenderingAttachmentPayload {
    u64 image_view;
    u32 image_layout;
    u32 resolve_mode;
    u64 resolve_image_view;
    u32 resolve_image_layout;
    u32 load_op;
    u32 store_op;
    u32 reserved;
    u32 clear_value[4];
};
static_assert(sizeof(RenderingAttachmentPayload) == 56);

struct CmdBeginRenderingReq {
    u64 device;
    u64 cmd;
    u32 flags;
    i32 x;
    i32 y;
    u32 width;
    u32 height;
    u32 layer_count;
    u32 view_mask;
    u32 color_attachment_count;
    u32 has_depth_attachment;
    u32 has_stencil_attachment;
    RenderingAttachmentPayload color_attachments[kMaxAttachments];
    RenderingAttachmentPayload depth_attachment;
    RenderingAttachmentPayload stencil_attachment;
};

struct CmdEndRenderingReq {
    u64 device;
    u64 cmd;
};
static_assert(sizeof(CmdEndRenderingReq) == 16);

struct CreateSemaphoreExReq {
    u64 device;
    u32 semaphore_type;  // 0 = VK_SEMAPHORE_TYPE_BINARY, 1 = VK_SEMAPHORE_TYPE_TIMELINE
    u32 reserved;
    u64 initial_value;
};
static_assert(sizeof(CreateSemaphoreExReq) == 24);

struct SignalSemaphoreReq {
    u64 device;
    u64 semaphore;
    u64 value;
};
static_assert(sizeof(SignalSemaphoreReq) == 24);

struct WaitSemaphoresReq {
    u64 device;
    u32 flags;  // bit 0 = VK_SEMAPHORE_WAIT_ANY_BIT
    u32 count;
    u64 timeout_ns;
    u64 semaphores[kMaxSubmitSems];
    u64 values[kMaxSubmitSems];
};
static_assert(sizeof(WaitSemaphoresReq) == 24 + 16 * kMaxSubmitSems);

struct GetSemaphoreCounterReq {
    u64 device;
    u64 semaphore;
};
static_assert(sizeof(GetSemaphoreCounterReq) == 16);

struct GetSemaphoreCounterReply {
    u64 value;
    i32 vk_result;
    u32 reserved;
};
static_assert(sizeof(GetSemaphoreCounterReply) == 16);

struct ExportMemoryMapReply {
    u32 map_id;
    u32 coherent;
    u64 map_size;
};
static_assert(sizeof(ExportMemoryMapReply) == 16);

struct SyncMappedMemoryReq {
    u64 device;
    u64 memory;
    u64 offset;
    u64 size;
    u32 is_invalidate;
    u32 reserved;
};
static_assert(sizeof(SyncMappedMemoryReq) == 40);

}  // namespace pntvk
