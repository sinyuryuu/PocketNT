#include "icd_client.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_set>
#include <utility>

namespace pntvk {

namespace {
bool client_diag_enabled() {
    static const int v = []() {
        const char* e = std::getenv("POCKETNT_VK_DIAG");
        return (e && e[0] && e[0] != '0') ? 1 : 0;
    }();
    return v != 0;
}
void client_diag_query_fail(Op op, u32 in_size, u32 out_size, u32 written) {
    if (!client_diag_enabled()) return;
    static std::mutex mu;
    static std::unordered_set<u64> seen;
    const u64 key = (static_cast<u64>(static_cast<u32>(op)) << 32) | in_size;
    std::lock_guard lk(mu);
    if (!seen.insert(key).second) return;
    std::fprintf(stderr, "[icd-client-diag] query FAILED op=%u in=%u out=%u written=%u\n",
                 static_cast<u32>(op), in_size, out_size, written);
    std::fflush(stderr);
}
}  // namespace

IcdClient::IcdClient(EscapeFn escape) : escape_(std::move(escape)) {}

bool IcdClient::connect() {
    if (!escape_) return false;
    Escape e{};
    e.magic = Escape::kMagic;
    e.op = Escape::Connect;
    if (escape_(e) != 0 || !e.p) return false;
    header_ = reinterpret_cast<Header*>(static_cast<uintptr_t>(e.p));
    ring_.data = reinterpret_cast<u8*>(header_) + kHeaderBytes;
    ring_.capacity = kRingSize;
    ring_.head = &header_->head;
    ring_.tail = &header_->tail;
    return true;
}

void IcdClient::disconnect() {
    if (escape_) {
        Escape e{};
        e.magic = Escape::kMagic;
        e.op = Escape::Disconnect;
        (void)escape_(e);
    }
    header_ = nullptr;
    ring_ = {};
}

bool IcdClient::query(Op op, const void* in, u32 in_size, void* out, u32 out_size, u32* bytes_written) {
    if (!connected() || !escape_) return false;
    if (in_size > kMaxQueryBytes || out_size > kMaxQueryBytes) return false;
    QueryBuffer qb{};
    qb.in_ptr = in ? static_cast<u64>(reinterpret_cast<uintptr_t>(in)) : 0;
    qb.out_ptr = out ? static_cast<u64>(reinterpret_cast<uintptr_t>(out)) : 0;
    qb.in_size = in_size;
    qb.out_size = out_size;
    qb.bytes_written = 0;
    qb.op = static_cast<u32>(op);

    Escape e{};
    e.magic = Escape::kMagic;
    e.op = Escape::Query;
    e.p = static_cast<u64>(reinterpret_cast<uintptr_t>(&qb));
    if (escape_(e) != 0) {
        client_diag_query_fail(op, in_size, out_size, qb.bytes_written);
        return false;
    }
    if (bytes_written) *bytes_written = qb.bytes_written;
    return true;
}

bool IcdClient::get_instance_version(u32& out_version) {
    u32 written = 0;
    return query(Op::GetInstanceVersion, nullptr, 0, &out_version, sizeof(out_version), &written) && written == sizeof(out_version);
}

bool IcdClient::enumerate_instance_extensions(std::vector<ExtensionPropertyPayload>& out_exts) {
    out_exts.clear();
    const u32 max_items = kMaxQueryBytes / sizeof(ExtensionPropertyPayload);
    std::vector<ExtensionPropertyPayload> buf(max_items);
    u32 written = 0;
    if (!query(Op::EnumerateInstanceExtensions, nullptr, 0, buf.data(), static_cast<u32>(buf.size() * sizeof(ExtensionPropertyPayload)), &written))
        return false;
    const size_t count = written / sizeof(ExtensionPropertyPayload);
    buf.resize(count);
    out_exts = std::move(buf);
    return true;
}

bool IcdClient::enumerate_physical_devices(std::vector<u64>& out_handles) {
    out_handles.clear();
    std::vector<u64> buf(16);
    u32 written = 0;
    if (!query(Op::EnumeratePhysicalDevices, nullptr, 0, buf.data(), static_cast<u32>(buf.size() * sizeof(u64)), &written))
        return false;
    buf.resize(written / sizeof(u64));
    out_handles = std::move(buf);
    return true;
}

bool IcdClient::get_physical_device_properties(u64 device, PhysicalDevicePropsPayload& out_props) {
    u32 written = 0;
    return query(Op::GetPhysicalDeviceProperties, &device, sizeof(device), &out_props, sizeof(out_props), &written) && written == sizeof(out_props);
}

bool IcdClient::get_physical_device_queue_families(u64 device, std::vector<QueueFamilyPropsPayload>& out_queues) {
    out_queues.clear();
    std::vector<QueueFamilyPropsPayload> buf(32);
    u32 written = 0;
    if (!query(Op::GetPhysicalDeviceQueueFamilies, &device, sizeof(device), buf.data(), static_cast<u32>(buf.size() * sizeof(QueueFamilyPropsPayload)), &written))
        return false;
    buf.resize(written / sizeof(QueueFamilyPropsPayload));
    out_queues = std::move(buf);
    return true;
}

bool IcdClient::get_physical_device_memory_properties(u64 device, MemoryPropertiesPayload& out_memory) {
    u32 written = 0;
    return query(Op::GetPhysicalDeviceMemoryProperties, &device, sizeof(device), &out_memory, sizeof(out_memory), &written) && written == sizeof(out_memory);
}

bool IcdClient::get_physical_device_features(u64 device, PhysicalDeviceFeaturesPayload& out_features) {
    u32 written = 0;
    return query(Op::GetPhysicalDeviceFeatures, &device, sizeof(device), &out_features, sizeof(out_features), &written) && written == sizeof(out_features);
}

bool IcdClient::run_triangle_test(u64 physical_device, TriangleTestPayload& out_result) {
    out_result = TriangleTestPayload{};
    u32 written = 0;
    return query(Op::RunTriangleTest, &physical_device, sizeof(physical_device), &out_result, sizeof(out_result), &written) &&
           written == sizeof(out_result);
}

bool IcdClient::create_shader_module(u64 device, const void* code, u32 code_size, u64& out_handle) {
    out_handle = 0;
    if (!device || !code || code_size < 20 || (code_size & 3u) != 0) return false;
    if (sizeof(CreateShaderModuleReq) + code_size > kMaxQueryBytes) return false;
    std::vector<u8> buf(sizeof(CreateShaderModuleReq) + code_size);
    CreateShaderModuleReq req{device, code_size, 0};
    std::memcpy(buf.data(), &req, sizeof(req));
    std::memcpy(buf.data() + sizeof(req), code, code_size);
    u32 written = 0;
    return query(Op::CreateShaderModule, buf.data(), static_cast<u32>(buf.size()), &out_handle, sizeof(out_handle), &written) &&
           written == sizeof(out_handle) && out_handle != 0;
}

bool IcdClient::destroy_shader_module(u64 device, u64 handle) {
    if (!device || !handle) return false;
    DestroyResourceReq req{device, handle};
    return query(Op::DestroyShaderModule, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::create_buffer(u64 device, u64 size, u32 usage, u32 sharing_mode, u64& out_handle) {
    out_handle = 0;
    if (!device || !size) return false;
    CreateBufferReq req{device, size, usage, sharing_mode};
    u32 written = 0;
    return query(Op::CreateBuffer, &req, sizeof(req), &out_handle, sizeof(out_handle), &written) &&
           written == sizeof(out_handle) && out_handle != 0;
}

bool IcdClient::destroy_buffer(u64 device, u64 handle) {
    if (!device || !handle) return false;
    DestroyResourceReq req{device, handle};
    return query(Op::DestroyBuffer, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::get_buffer_memory_requirements(u64 device, u64 buffer, MemoryRequirementsPayload& out_req) {
    out_req = MemoryRequirementsPayload{};
    if (!device || !buffer) return false;
    DestroyResourceReq req{device, buffer};
    u32 written = 0;
    return query(Op::GetBufferMemoryRequirements, &req, sizeof(req), &out_req, sizeof(out_req), &written) &&
           written == sizeof(out_req);
}

bool IcdClient::allocate_memory(u64 device, u64 size, u32 memory_type_index, u32 flags, u64& out_handle) {
    out_handle = 0;
    if (!device || !size || size > kMaxMemoryMapBytes) return false;
    AllocateMemoryReq req{device, size, memory_type_index, flags};
    u32 written = 0;
    return query(Op::AllocateMemory, &req, sizeof(req), &out_handle, sizeof(out_handle), &written) &&
           written == sizeof(out_handle) && out_handle != 0;
}

bool IcdClient::free_memory(u64 device, u64 handle) {
    if (!device || !handle) return false;
    DestroyResourceReq req{device, handle};
    return query(Op::FreeMemory, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::bind_buffer_memory(u64 device, u64 buffer, u64 memory, u64 offset) {
    if (!device || !buffer || !memory) return false;
    BindBufferMemoryReq req{device, buffer, memory, offset};
    return query(Op::BindBufferMemory, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::create_image(const CreateImageReq& req, u64& out_handle) {
    out_handle = 0;
    if (!req.device || !req.width || !req.height || !req.depth || !req.mip_levels || !req.array_layers) return false;
    u32 written = 0;
    return query(Op::CreateImage, &req, sizeof(req), &out_handle, sizeof(out_handle), &written) &&
           written == sizeof(out_handle) && out_handle != 0;
}

bool IcdClient::destroy_image(u64 device, u64 handle) {
    if (!device || !handle) return false;
    DestroyResourceReq req{device, handle};
    return query(Op::DestroyImage, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::get_image_memory_requirements(u64 device, u64 image, MemoryRequirementsPayload& out_req) {
    out_req = MemoryRequirementsPayload{};
    if (!device || !image) return false;
    DestroyResourceReq req{device, image};
    u32 written = 0;
    return query(Op::GetImageMemoryRequirements, &req, sizeof(req), &out_req, sizeof(out_req), &written) &&
           written == sizeof(out_req);
}

bool IcdClient::bind_image_memory(u64 device, u64 image, u64 memory, u64 offset) {
    if (!device || !image || !memory) return false;
    BindImageMemoryReq req{device, image, memory, offset};
    return query(Op::BindImageMemory, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::create_image_view(const CreateImageViewReq& req, u64& out_handle) {
    out_handle = 0;
    if (!req.device || !req.image) return false;
    u32 written = 0;
    return query(Op::CreateImageView, &req, sizeof(req), &out_handle, sizeof(out_handle), &written) &&
           written == sizeof(out_handle) && out_handle != 0;
}

bool IcdClient::destroy_image_view(u64 device, u64 handle) {
    if (!device || !handle) return false;
    DestroyResourceReq req{device, handle};
    return query(Op::DestroyImageView, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::create_fence(u64 device, u32 flags, u64& out_handle) {
    out_handle = 0;
    if (!device) return false;
    CreateFenceReq req{device, flags, 0};
    u32 written = 0;
    return query(Op::CreateFence, &req, sizeof(req), &out_handle, sizeof(out_handle), &written) &&
           written == sizeof(out_handle) && out_handle != 0;
}

bool IcdClient::destroy_fence(u64 device, u64 handle) {
    if (!device || !handle) return false;
    DestroyResourceReq req{device, handle};
    return query(Op::DestroyFence, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::get_fence_status(u64 device, u64 fence, i32& out_vk_result) {
    out_vk_result = -4;  // VK_ERROR_DEVICE_LOST
    if (!device || !fence) return false;
    DestroyResourceReq req{device, fence};
    u32 written = 0;
    return query(Op::GetFenceStatus, &req, sizeof(req), &out_vk_result, sizeof(out_vk_result), &written) &&
           written == sizeof(out_vk_result);
}

bool IcdClient::wait_for_fence(u64 device, u64 fence, u64 timeout_ns, i32& out_vk_result) {
    out_vk_result = -4;
    if (!device || !fence) return false;
    WaitFenceReq req{device, fence, timeout_ns};
    u32 written = 0;
    return query(Op::WaitForFences, &req, sizeof(req), &out_vk_result, sizeof(out_vk_result), &written) &&
           written == sizeof(out_vk_result);
}

bool IcdClient::reset_fence(u64 device, u64 fence) {
    if (!device || !fence) return false;
    DestroyResourceReq req{device, fence};
    return query(Op::ResetFences, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::create_semaphore(u64 device, u64& out_handle) {
    out_handle = 0;
    if (!device) return false;
    u32 written = 0;
    return query(Op::CreateSemaphore, &device, sizeof(device), &out_handle, sizeof(out_handle), &written) &&
           written == sizeof(out_handle) && out_handle != 0;
}

bool IcdClient::destroy_semaphore(u64 device, u64 handle) {
    if (!device || !handle) return false;
    DestroyResourceReq req{device, handle};
    return query(Op::DestroySemaphore, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::create_command_pool(u64 device, u32 queue_family_index, u32 flags, u64& out_handle) {
    out_handle = 0;
    if (!device) return false;
    CreateCommandPoolReq req{device, queue_family_index, flags};
    u32 written = 0;
    return query(Op::CreateCommandPool, &req, sizeof(req), &out_handle, sizeof(out_handle), &written) &&
           written == sizeof(out_handle) && out_handle != 0;
}

bool IcdClient::destroy_command_pool(u64 device, u64 handle) {
    if (!device || !handle) return false;
    DestroyResourceReq req{device, handle};
    return query(Op::DestroyCommandPool, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::reset_command_pool(u64 device, u64 pool, u32 flags) {
    if (!device || !pool) return false;
    ResetCommandPoolReq req{device, pool, flags, 0};
    return query(Op::ResetCommandPool, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::device_wait_idle(u64 device) {
    if (!device) return false;
    return query(Op::DeviceWaitIdle, &device, sizeof(device), nullptr, 0, nullptr);
}

bool IcdClient::queue_wait_idle(u64 device) {
    if (!device) return false;
    return query(Op::QueueWaitIdle, &device, sizeof(device), nullptr, 0, nullptr);
}

bool IcdClient::create_render_pass(const CreateRenderPassReq& req, u64& out_handle) {
    out_handle = 0;
    if (!req.device) return false;
    u32 written = 0;
    return query(Op::CreateRenderPass, &req, sizeof(req), &out_handle, sizeof(out_handle), &written) &&
           written == sizeof(out_handle) && out_handle != 0;
}

bool IcdClient::destroy_render_pass(u64 device, u64 handle) {
    if (!device || !handle) return false;
    DestroyResourceReq req{device, handle};
    return query(Op::DestroyRenderPass, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::create_framebuffer(const CreateFramebufferReq& req, u64& out_handle) {
    out_handle = 0;
    if (!req.device || !req.render_pass || !req.color_view || !req.width || !req.height || !req.layers) return false;
    u32 written = 0;
    return query(Op::CreateFramebuffer, &req, sizeof(req), &out_handle, sizeof(out_handle), &written) &&
           written == sizeof(out_handle) && out_handle != 0;
}

bool IcdClient::destroy_framebuffer(u64 device, u64 handle) {
    if (!device || !handle) return false;
    DestroyResourceReq req{device, handle};
    return query(Op::DestroyFramebuffer, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::create_pipeline_layout(u64 device, u64& out_handle) {
    out_handle = 0;
    if (!device) return false;
    u32 written = 0;
    return query(Op::CreatePipelineLayout, &device, sizeof(device), &out_handle, sizeof(out_handle), &written) &&
           written == sizeof(out_handle) && out_handle != 0;
}

bool IcdClient::destroy_pipeline_layout(u64 device, u64 handle) {
    if (!device || !handle) return false;
    DestroyResourceReq req{device, handle};
    return query(Op::DestroyPipelineLayout, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::create_graphics_pipeline(const CreateGraphicsPipelineReq& req, u64& out_handle) {
    out_handle = 0;
    if (!req.device || !req.render_pass || !req.layout || !req.vert_shader || !req.frag_shader) return false;
    u32 written = 0;
    return query(Op::CreateGraphicsPipeline, &req, sizeof(req), &out_handle, sizeof(out_handle), &written) &&
           written == sizeof(out_handle) && out_handle != 0;
}

bool IcdClient::destroy_pipeline(u64 device, u64 handle) {
    if (!device || !handle) return false;
    DestroyResourceReq req{device, handle};
    return query(Op::DestroyPipeline, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::allocate_command_buffer(u64 device, u64 pool, u32 level, u64& out_handle) {
    out_handle = 0;
    if (!device || !pool) return false;
    AllocateCmdBufReq req{device, pool, level, 0};
    u32 written = 0;
    return query(Op::AllocateCommandBuffers, &req, sizeof(req), &out_handle, sizeof(out_handle), &written) &&
           written == sizeof(out_handle) && out_handle != 0;
}

bool IcdClient::free_command_buffer(u64 device, u64 handle) {
    if (!device || !handle) return false;
    DestroyResourceReq req{device, handle};
    return query(Op::FreeCommandBuffers, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::begin_command_buffer(u64 device, u64 cmd, u32 flags) {
    if (!device || !cmd) return false;
    BeginCmdBufReq req{device, cmd, flags, 0};
    return query(Op::BeginCommandBuffer, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::end_command_buffer(u64 device, u64 cmd) {
    if (!device || !cmd) return false;
    DestroyResourceReq req{device, cmd};
    return query(Op::EndCommandBuffer, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::cmd_begin_render_pass(const CmdBeginRenderPassReq& req) {
    if (!req.device || !req.cmd || !req.render_pass || !req.framebuffer) return false;
    return query(Op::CmdBeginRenderPass, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::cmd_end_render_pass(u64 device, u64 cmd) {
    if (!device || !cmd) return false;
    DestroyResourceReq req{device, cmd};
    return query(Op::CmdEndRenderPass, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::cmd_bind_pipeline(u64 device, u64 cmd, u64 pipeline, u32 bind_point) {
    if (!device || !cmd || !pipeline) return false;
    CmdBindPipelineReq req{device, cmd, pipeline, bind_point, 0};
    return query(Op::CmdBindPipeline, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::cmd_draw(const CmdDrawReq& req) {
    if (!req.device || !req.cmd) return false;
    return query(Op::CmdDraw, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::cmd_draw_indexed(const CmdDrawIndexedReq& req) {
    if (!req.device || !req.cmd) return false;
    return query(Op::CmdDrawIndexed, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::queue_submit(const SubmitCmdReq& req) {
    if (!req.device || !req.cmd) return false;
    return query(Op::QueueSubmit, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::cmd_copy_image_to_buffer(const CmdCopyImageToBufferReq& req) {
    if (!req.device || !req.cmd || !req.src_image || !req.dst_buffer || !req.width || !req.height || !req.depth)
        return false;
    return query(Op::CmdCopyImageToBuffer, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::read_memory(u64 device, u64 memory, u64 offset, void* out_data, u64 size) {
    if (!device || !memory || !out_data || !size) return false;
    constexpr u64 kChunk = kMaxQueryBytes;
    auto* dst = static_cast<u8*>(out_data);
    u64 done = 0;
    while (done < size) {
        const u32 n = static_cast<u32>(std::min<u64>(kChunk, size - done));
        MemoryIoReq req{device, memory, offset + done, n, 0};
        u32 written = 0;
        if (!query(Op::ReadMemory, &req, sizeof(req), dst + done, n, &written) || written != n) return false;
        done += n;
    }
    return true;
}

bool IcdClient::write_memory(u64 device, u64 memory, u64 offset, const void* in_data, u64 size) {
    if (!device || !memory || !in_data || !size) return false;
    constexpr u64 kChunk = kMaxQueryBytes - sizeof(MemoryIoReq);
    const auto* src = static_cast<const u8*>(in_data);
    u64 done = 0;
    std::vector<u8> buf;
    while (done < size) {
        const u32 n = static_cast<u32>(std::min<u64>(kChunk, size - done));
        buf.resize(sizeof(MemoryIoReq) + n);
        MemoryIoReq req{device, memory, offset + done, n, 0};
        std::memcpy(buf.data(), &req, sizeof(req));
        std::memcpy(buf.data() + sizeof(req), src + done, n);
        if (!query(Op::WriteMemory, buf.data(), static_cast<u32>(buf.size()), nullptr, 0, nullptr)) return false;
        done += n;
    }
    return true;
}

bool IcdClient::cmd_bind_vertex_buffer(const CmdBindVertexBufferReq& req) {
    if (!req.device || !req.cmd || !req.buffer) return false;
    return query(Op::CmdBindVertexBuffers, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::cmd_bind_index_buffer(const CmdBindIndexBufferReq& req) {
    if (!req.device || !req.cmd || !req.buffer) return false;
    return query(Op::CmdBindIndexBuffer, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::cmd_copy_buffer(const CmdCopyBufferReq& req) {
    if (!req.device || !req.cmd || !req.src_buffer || !req.dst_buffer || !req.size) return false;
    return query(Op::CmdCopyBuffer, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::cmd_set_viewport(const CmdSetViewportReq& req) {
    if (!req.device || !req.cmd) return false;
    return query(Op::CmdSetViewport, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::cmd_set_scissor(const CmdSetScissorReq& req) {
    if (!req.device || !req.cmd) return false;
    return query(Op::CmdSetScissor, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::create_win32_surface(u64 instance, u64 hwnd, u64& out_surface) {
    out_surface = 0;
    if (!instance || !hwnd) return false;
    CreateWin32SurfaceReq req{instance, hwnd};
    u32 got = 0;
    return query(Op::CreateWin32Surface, &req, sizeof(req), &out_surface, sizeof(out_surface), &got) &&
           got == sizeof(out_surface) && out_surface != 0;
}

bool IcdClient::destroy_surface(u64 instance, u64 surface) {
    if (!instance || !surface) return false;
    DestroyResourceReq req{instance, surface};
    return query(Op::DestroySurface, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::create_swapchain(const CreateSwapchainReq& req, u64& out_swapchain) {
    out_swapchain = 0;
    if (!req.device || !req.surface || !req.width || !req.height || !req.image_count ||
        req.image_count > kMaxSwapchainImages)
        return false;
    u32 got = 0;
    return query(Op::CreateSwapchain, &req, sizeof(req), &out_swapchain, sizeof(out_swapchain), &got) &&
           got == sizeof(out_swapchain) && out_swapchain != 0;
}

bool IcdClient::create_swapchain_ex(const CreateSwapchainReq& req, CreateSwapchainExReply& out_reply) {
    out_reply = {};
    if (!req.device || !req.width || !req.height || !req.image_count || req.image_count > kMaxSwapchainImages)
        return false;
    u32 got = 0;
    return query(Op::CreateSwapchainEx, &req, sizeof(req), &out_reply, sizeof(out_reply), &got) &&
           got == sizeof(out_reply) && out_reply.swapchain != 0;
}

bool IcdClient::present_window(const PresentWindow& pw) {
    if (!connected() || !escape_ || !pw.hwnd || !pw.pixels || !pw.width || !pw.height) return false;
    Escape e{};
    e.magic = Escape::kMagic;
    e.op = Escape::Present;
    e.p = static_cast<u64>(reinterpret_cast<uintptr_t>(&pw));
    return escape_(e) == 0;
}

bool IcdClient::enumerate_device_extensions(u64 physical_device, std::vector<ExtensionPropertyPayload>& out_exts) {
    out_exts.clear();
    if (!physical_device) return false;
    const u32 max_items = kMaxQueryBytes / sizeof(ExtensionPropertyPayload);
    std::vector<ExtensionPropertyPayload> buf(max_items);
    u32 written = 0;
    if (!query(Op::EnumerateDeviceExtensions, &physical_device, sizeof(physical_device), buf.data(),
               static_cast<u32>(buf.size() * sizeof(ExtensionPropertyPayload)), &written))
        return false;
    buf.resize(written / sizeof(ExtensionPropertyPayload));
    out_exts = std::move(buf);
    return true;
}

bool IcdClient::get_physical_device_format_properties(u64 physical_device, u32 format, FormatPropertiesPayload& out_props) {
    out_props = {};
    if (!physical_device) return false;
    GetFormatPropertiesReq req{physical_device, format, 0};
    u32 got = 0;
    return query(Op::GetPhysicalDeviceFormatProperties, &req, sizeof(req), &out_props, sizeof(out_props), &got) &&
           got == sizeof(out_props);
}

bool IcdClient::get_physical_device_image_format_properties(const GetImageFormatPropertiesReq& req,
                                                            ImageFormatPropertiesPayload& out_props) {
    out_props = {};
    if (!req.physical_device) return false;
    u32 got = 0;
    return query(Op::GetPhysicalDeviceImageFormatProperties, &req, sizeof(req), &out_props, sizeof(out_props), &got) &&
           got == sizeof(out_props);
}

bool IcdClient::create_device_ex(const CreateDeviceExReq& req, u64& out_handle) {
    out_handle = 0;
    if (!req.physical_device) return false;
    u32 got = 0;
    return query(Op::CreateDeviceEx, &req, sizeof(req), &out_handle, sizeof(out_handle), &got) &&
           got == sizeof(out_handle) && out_handle != 0;
}

bool IcdClient::create_render_pass_ex(const CreateRenderPassExReq& req, u64& out_handle) {
    out_handle = 0;
    if (!req.device) return false;
    u32 got = 0;
    return query(Op::CreateRenderPassEx, &req, sizeof(req), &out_handle, sizeof(out_handle), &got) &&
           got == sizeof(out_handle) && out_handle != 0;
}

bool IcdClient::create_framebuffer_ex(const CreateFramebufferExReq& req, u64& out_handle) {
    out_handle = 0;
    if (!req.device || !req.render_pass || !req.width || !req.height || !req.layers) return false;
    u32 got = 0;
    return query(Op::CreateFramebufferEx, &req, sizeof(req), &out_handle, sizeof(out_handle), &got) &&
           got == sizeof(out_handle) && out_handle != 0;
}

bool IcdClient::create_pipeline_layout_ex(const CreatePipelineLayoutExReq& req, u64& out_handle) {
    out_handle = 0;
    if (!req.device) return false;
    u32 got = 0;
    return query(Op::CreatePipelineLayoutEx, &req, sizeof(req), &out_handle, sizeof(out_handle), &got) &&
           got == sizeof(out_handle) && out_handle != 0;
}

bool IcdClient::create_graphics_pipeline_ex(const CreateGraphicsPipelineExReq& req, u64& out_handle) {
    out_handle = 0;
    if (!req.device || (!req.render_pass && !req.use_dynamic_rendering) || !req.layout || !req.vert_shader) return false;
    u32 got = 0;
    return query(Op::CreateGraphicsPipelineEx, &req, sizeof(req), &out_handle, sizeof(out_handle), &got) &&
           got == sizeof(out_handle) && out_handle != 0;
}

bool IcdClient::cmd_begin_render_pass_ex(const CmdBeginRenderPassExReq& req) {
    if (!req.device || !req.cmd || !req.render_pass || !req.framebuffer) return false;
    return query(Op::CmdBeginRenderPassEx, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::queue_submit_ex(const SubmitCmdExReq& req) {
    if (!req.device) return false;
    return query(Op::QueueSubmitEx, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::cmd_push_constants(const CmdPushConstantsReq& req) {
    if (!req.device || !req.cmd || !req.layout || !req.size || req.size > kMaxPushConstantBytes) return false;
    return query(Op::CmdPushConstants, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::cmd_pipeline_barrier_ex(const CmdPipelineBarrierExReq& req) {
    if (!req.device || !req.cmd) return false;
    return query(Op::CmdPipelineBarrierEx, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::cmd_clear_color_image(const CmdClearColorImageReq& req) {
    if (!req.device || !req.cmd || !req.image) return false;
    return query(Op::CmdClearColorImage, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::cmd_blit_image(const CmdBlitImageReq& req) {
    if (!req.device || !req.cmd || !req.src_image || !req.dst_image) return false;
    return query(Op::CmdBlitImage, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::cmd_copy_image(const CmdCopyImageReq& req) {
    if (!req.device || !req.cmd || !req.src_image || !req.dst_image) return false;
    return query(Op::CmdCopyImage, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::reset_command_buffer(u64 device, u64 cmd, u32 flags) {
    if (!device || !cmd) return false;
    ResetCmdBufReq req{device, cmd, flags, 0};
    return query(Op::ResetCommandBuffer, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::get_physical_device_extended_features(u64 physical_device, ExtendedFeaturesPayload& out_feats) {
    out_feats = {};
    if (!physical_device) return false;
    u32 got = 0;
    return query(Op::GetPhysicalDeviceExtendedFeatures, &physical_device, sizeof(physical_device), &out_feats,
                 sizeof(out_feats), &got) &&
           got == sizeof(out_feats);
}

bool IcdClient::cmd_begin_rendering(const CmdBeginRenderingReq& req) {
    if (!req.device || !req.cmd || req.color_attachment_count > kMaxAttachments) return false;
    return query(Op::CmdBeginRendering, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::cmd_end_rendering(u64 device, u64 cmd) {
    if (!device || !cmd) return false;
    CmdEndRenderingReq req{device, cmd};
    return query(Op::CmdEndRendering, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::create_semaphore_ex(const CreateSemaphoreExReq& req, u64& out_handle) {
    out_handle = 0;
    if (!req.device) return false;
    u32 got = 0;
    return query(Op::CreateSemaphoreEx, &req, sizeof(req), &out_handle, sizeof(out_handle), &got) &&
           got == sizeof(out_handle) && out_handle != 0;
}

bool IcdClient::signal_semaphore(const SignalSemaphoreReq& req, i32& out_vk_result) {
    out_vk_result = -4;
    if (!req.device || !req.semaphore) return false;
    u32 got = 0;
    return query(Op::SignalSemaphore, &req, sizeof(req), &out_vk_result, sizeof(out_vk_result), &got) &&
           got == sizeof(out_vk_result);
}

bool IcdClient::wait_semaphores(const WaitSemaphoresReq& req, i32& out_vk_result) {
    out_vk_result = -4;
    if (!req.device || !req.count || req.count > kMaxSubmitSems) return false;
    u32 got = 0;
    return query(Op::WaitSemaphores, &req, sizeof(req), &out_vk_result, sizeof(out_vk_result), &got) &&
           got == sizeof(out_vk_result);
}

bool IcdClient::get_semaphore_counter_value(u64 device, u64 semaphore, GetSemaphoreCounterReply& out_reply) {
    out_reply = {};
    if (!device || !semaphore) return false;
    GetSemaphoreCounterReq req{device, semaphore};
    u32 got = 0;
    return query(Op::GetSemaphoreCounterValue, &req, sizeof(req), &out_reply, sizeof(out_reply), &got) &&
           got == sizeof(out_reply);
}

bool IcdClient::get_buffer_device_address(u64 device, u64 buffer, u64& out_address) {
    out_address = 0;
    if (!device || !buffer) return false;
    DestroyResourceReq req{device, buffer};
    u32 got = 0;
    return query(Op::GetBufferDeviceAddress, &req, sizeof(req), &out_address, sizeof(out_address), &got) &&
           got == sizeof(out_address) && out_address != 0;
}

bool IcdClient::create_render_pass2(const CreateRenderPass2Req& req, u64& out_handle) {
    out_handle = 0;
    if (!req.device || req.attachment_count > kMaxAttachments || req.color_ref_count > kMaxAttachments ||
        req.dependency_count > kMaxSubpassDeps)
        return false;
    u32 got = 0;
    return query(Op::CreateRenderPass2, &req, sizeof(req), &out_handle, sizeof(out_handle), &got) &&
           got == sizeof(out_handle) && out_handle != 0;
}

bool IcdClient::cmd_clear_attachments(const CmdClearAttachmentsReq& req) {
    if (!req.device || !req.cmd || !req.attachment_count || !req.rect_count) return false;
    return query(Op::CmdClearAttachments, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::cmd_clear_depth_stencil_image(const CmdClearDepthStencilImageReq& req) {
    if (!req.device || !req.cmd || !req.image) return false;
    return query(Op::CmdClearDepthStencilImage, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::cmd_resolve_image(const CmdResolveImageReq& req) {
    if (!req.device || !req.cmd || !req.src_image || !req.dst_image) return false;
    return query(Op::CmdResolveImage, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::cmd_fill_buffer(const CmdFillBufferReq& req) {
    if (!req.device || !req.cmd || !req.buffer) return false;
    return query(Op::CmdFillBuffer, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::cmd_update_buffer(u64 device, u64 cmd, u64 buffer, u64 offset, const void* data, u32 size) {
    if (!device || !cmd || !buffer || !data || !size || size + sizeof(CmdUpdateBufferReq) > kMaxQueryBytes) return false;
    std::vector<u8> buf(sizeof(CmdUpdateBufferReq) + size);
    CmdUpdateBufferReq hdr{device, cmd, buffer, offset, size, 0};
    std::memcpy(buf.data(), &hdr, sizeof(hdr));
    std::memcpy(buf.data() + sizeof(hdr), data, size);
    return query(Op::CmdUpdateBuffer, buf.data(), static_cast<u32>(buf.size()), nullptr, 0, nullptr);
}

bool IcdClient::create_compute_pipeline(const CreateComputePipelineReq& req, u64& out_handle) {
    out_handle = 0;
    if (!req.device || !req.layout || !req.shader) return false;
    u32 got = 0;
    return query(Op::CreateComputePipeline, &req, sizeof(req), &out_handle, sizeof(out_handle), &got) &&
           got == sizeof(out_handle) && out_handle != 0;
}

bool IcdClient::cmd_dispatch(const CmdDispatchReq& req) {
    if (!req.device || !req.cmd) return false;
    return query(Op::CmdDispatch, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::cmd_dispatch_indirect(const CmdIndirectReq& req) {
    if (!req.device || !req.cmd || !req.buffer) return false;
    return query(Op::CmdDispatchIndirect, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::cmd_draw_indirect(const CmdIndirectReq& req) {
    if (!req.device || !req.cmd || !req.buffer) return false;
    return query(Op::CmdDrawIndirect, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::cmd_draw_indexed_indirect(const CmdIndirectReq& req) {
    if (!req.device || !req.cmd || !req.buffer) return false;
    return query(Op::CmdDrawIndexedIndirect, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::create_buffer_view(const CreateBufferViewReq& req, u64& out_handle) {
    out_handle = 0;
    if (!req.device || !req.buffer) return false;
    u32 got = 0;
    return query(Op::CreateBufferView, &req, sizeof(req), &out_handle, sizeof(out_handle), &got) &&
           got == sizeof(out_handle) && out_handle != 0;
}

bool IcdClient::destroy_buffer_view(u64 device, u64 handle) {
    if (!device || !handle) return false;
    DestroyResourceReq req{device, handle};
    return query(Op::DestroyBufferView, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::create_query_pool(const CreateQueryPoolReq& req, u64& out_handle) {
    out_handle = 0;
    if (!req.device || !req.query_count) return false;
    u32 got = 0;
    return query(Op::CreateQueryPool, &req, sizeof(req), &out_handle, sizeof(out_handle), &got) &&
           got == sizeof(out_handle) && out_handle != 0;
}

bool IcdClient::destroy_query_pool(u64 device, u64 handle) {
    if (!device || !handle) return false;
    DestroyResourceReq req{device, handle};
    return query(Op::DestroyQueryPool, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::get_query_pool_results(const GetQueryPoolResultsReq& req, void* out_data, u32 out_size, i32& out_vk_result) {
    out_vk_result = -4;
    if (!req.device || !req.pool || !out_data || out_size + sizeof(i32) > kMaxQueryBytes) return false;
    std::vector<u8> rep(sizeof(i32) + out_size);
    u32 got = 0;
    if (!query(Op::GetQueryPoolResults, &req, sizeof(req), rep.data(), static_cast<u32>(rep.size()), &got) ||
        got < sizeof(i32))
        return false;
    std::memcpy(&out_vk_result, rep.data(), sizeof(i32));
    const u32 data_got = std::min<u32>(out_size, got - static_cast<u32>(sizeof(i32)));
    if (data_got) std::memcpy(out_data, rep.data() + sizeof(i32), data_got);
    return true;
}

bool IcdClient::cmd_reset_query_pool(const CmdQueryReq& req) {
    if (!req.device || !req.cmd || !req.pool) return false;
    return query(Op::CmdResetQueryPool, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::cmd_begin_query(const CmdQueryReq& req) {
    if (!req.device || !req.cmd || !req.pool) return false;
    return query(Op::CmdBeginQuery, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::cmd_end_query(const CmdQueryReq& req) {
    if (!req.device || !req.cmd || !req.pool) return false;
    return query(Op::CmdEndQuery, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::cmd_write_timestamp(const CmdQueryReq& req) {
    if (!req.device || !req.cmd || !req.pool) return false;
    return query(Op::CmdWriteTimestamp, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::cmd_set_dynamic_state(const CmdSetDynamicStateReq& req) {
    if (!req.device || !req.cmd) return false;
    return query(Op::CmdSetDynamicState, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::destroy_swapchain(u64 device, u64 swapchain) {
    if (!device || !swapchain) return false;
    DestroyResourceReq req{device, swapchain};
    return query(Op::DestroySwapchain, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::get_swapchain_images(u64 device, u64 swapchain, std::vector<u64>& out_images) {
    out_images.clear();
    if (!device || !swapchain) return false;
    GetSwapchainImagesReq req{device, swapchain};
    u64 buf[kMaxSwapchainImages]{};
    u32 got = 0;
    if (!query(Op::GetSwapchainImages, &req, sizeof(req), buf, sizeof(buf), &got)) return false;
    if ((got % sizeof(u64)) != 0) return false;
    const size_t n = got / sizeof(u64);
    out_images.assign(buf, buf + n);
    return true;
}

bool IcdClient::acquire_next_image(const AcquireNextImageReq& req, u32& out_index) {
    out_index = 0;
    if (!req.device || !req.swapchain) return false;
    u32 got = 0;
    return query(Op::AcquireNextImage, &req, sizeof(req), &out_index, sizeof(out_index), &got) &&
           got == sizeof(out_index);
}

bool IcdClient::queue_present(const QueuePresentReq& req, i32* out_vk_result) {
    if (out_vk_result) *out_vk_result = -4;
    if (!req.device || !req.swapchain) return false;
    i32 status = 0;
    u32 got = 0;
    if (!query(Op::QueuePresent, &req, sizeof(req), &status, sizeof(status), &got)) return false;
    if (out_vk_result) *out_vk_result = (got == sizeof(status)) ? status : 0;
    return true;
}

bool IcdClient::create_pipeline_layout(const CreatePipelineLayoutReq& req, u64& out_handle) {
    out_handle = 0;
    if (!req.device || req.set_layout_count > kMaxPipelineDescriptorSetLayouts) return false;
    u32 got = 0;
    return query(Op::CreatePipelineLayout, &req, sizeof(req), &out_handle, sizeof(out_handle), &got) &&
           got == sizeof(out_handle) && out_handle != 0;
}

bool IcdClient::create_sampler(const CreateSamplerReq& req, u64& out_handle) {
    out_handle = 0;
    if (!req.device) return false;
    u32 got = 0;
    return query(Op::CreateSampler, &req, sizeof(req), &out_handle, sizeof(out_handle), &got) &&
           got == sizeof(out_handle) && out_handle != 0;
}

bool IcdClient::destroy_sampler(u64 device, u64 handle) {
    if (!device || !handle) return false;
    DestroyResourceReq req{device, handle};
    return query(Op::DestroySampler, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::create_descriptor_set_layout(const CreateDescriptorSetLayoutReq& req, u64& out_handle) {
    out_handle = 0;
    if (!req.device || req.binding_count > kMaxDescriptorSetBindings) return false;
    u32 got = 0;
    return query(Op::CreateDescriptorSetLayout, &req, sizeof(req), &out_handle, sizeof(out_handle), &got) &&
           got == sizeof(out_handle) && out_handle != 0;
}

bool IcdClient::destroy_descriptor_set_layout(u64 device, u64 handle) {
    if (!device || !handle) return false;
    DestroyResourceReq req{device, handle};
    return query(Op::DestroyDescriptorSetLayout, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::create_descriptor_pool(const CreateDescriptorPoolReq& req, u64& out_handle) {
    out_handle = 0;
    if (!req.device || req.pool_size_count > kMaxDescriptorPoolSizes) return false;
    u32 got = 0;
    return query(Op::CreateDescriptorPool, &req, sizeof(req), &out_handle, sizeof(out_handle), &got) &&
           got == sizeof(out_handle) && out_handle != 0;
}

bool IcdClient::destroy_descriptor_pool(u64 device, u64 handle) {
    if (!device || !handle) return false;
    DestroyResourceReq req{device, handle};
    return query(Op::DestroyDescriptorPool, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::reset_descriptor_pool(u64 device, u64 pool, u32 flags) {
    if (!device || !pool) return false;
    ResetDescriptorPoolReq req{device, pool, flags, 0};
    return query(Op::ResetDescriptorPool, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::allocate_descriptor_set(u64 device, u64 pool, u64 set_layout, u64& out_handle, i32* out_vk_result) {
    out_handle = 0;
    if (out_vk_result) *out_vk_result = -3;
    if (!device || !pool || !set_layout) return false;
    AllocateDescriptorSetReq req{device, pool, set_layout};
    AllocateDescriptorSetReply rep{};
    u32 got = 0;
    if (!query(Op::AllocateDescriptorSet, &req, sizeof(req), &rep, sizeof(rep), &got) || got != sizeof(rep)) {
        if (out_vk_result) *out_vk_result = -4;
        return false;
    }
    if (out_vk_result) *out_vk_result = rep.vk_result;
    out_handle = rep.handle;
    return rep.vk_result == 0 && rep.handle != 0;
}

bool IcdClient::free_descriptor_set(u64 device, u64 pool, u64 set) {
    if (!device || !pool || !set) return false;
    FreeDescriptorSetReq req{device, pool, set};
    return query(Op::FreeDescriptorSet, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::update_descriptor_set(const UpdateDescriptorSetReq& req) {
    if (!req.device || !req.dst_set) return false;
    return query(Op::UpdateDescriptorSet, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::cmd_bind_descriptor_sets(const CmdBindDescriptorSetsReq& req) {
    if (!req.device || !req.cmd || !req.pipeline_layout || req.set_count > kMaxBoundDescriptorSets) return false;
    return query(Op::CmdBindDescriptorSets, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::cmd_copy_buffer_to_image(const CmdCopyBufferToImageReq& req) {
    if (!req.device || !req.cmd || !req.src_buffer || !req.dst_image) return false;
    return query(Op::CmdCopyBufferToImage, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::cmd_image_memory_barrier(const CmdImageMemoryBarrierReq& req) {
    if (!req.device || !req.cmd || !req.image) return false;
    return query(Op::CmdImageMemoryBarrier, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::export_memory_map(u64 device, u64 memory, ExportMemoryMapReply& out_reply) {
    out_reply = {};
    if (!device || !memory) return false;
    DestroyResourceReq req{device, memory};
    u32 got = 0;
    return query(Op::ExportMemoryMap, &req, sizeof(req), &out_reply, sizeof(out_reply), &got) &&
           got == sizeof(out_reply);
}

bool IcdClient::sync_mapped_memory(const SyncMappedMemoryReq& req) {
    if (!req.device || !req.memory) return false;
    return query(Op::SyncMappedMemory, &req, sizeof(req), nullptr, 0, nullptr);
}

bool IcdClient::map_memory(u32 flags, u64 size, u32& out_id, u64& out_guest_addr) {
    out_id = 0;
    out_guest_addr = 0;
    if (!connected() || !escape_ || !size || size > kMaxMemoryMapBytes) return false;
    Escape e{};
    e.magic = Escape::kMagic;
    e.op = Escape::MapMemoryFd;
    e.a = 0;
    e.b = flags;
    e.p = size;
    if (escape_(e) != 0 || !e.b || !e.p) return false;
    out_id = e.b;
    out_guest_addr = e.p;
    return true;
}

bool IcdClient::submit(const Command& cmd, const void* bytes) {
    if (!connected() || !ring_.try_write(cmd, bytes)) return false;
    if (__atomic_load_n(&header_->sleeping, __ATOMIC_ACQUIRE) != 0) {
        Escape e{};
        e.magic = Escape::kMagic;
        e.op = Escape::Wake;
        (void)escape_(e);
    }
    return true;
}

bool IcdClient::wait(u32 serial, u32 timeout_ms) {
    if (!connected() || !escape_) return false;
    const u32 seen = __atomic_load_n(&header_->completed, __ATOMIC_ACQUIRE);
    if (static_cast<i32>(seen - serial) >= 0) return true;
    Escape e{};
    e.magic = Escape::kMagic;
    e.op = Escape::Wait;
    e.a = serial;
    e.b = timeout_ms;
    return escape_(e) == 0;
}

}  // namespace pntvk
