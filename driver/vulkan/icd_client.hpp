// Portable client-side bridge used by the Windows Vulkan ICD (pntvk.dll) to talk to the
// kernel's PNVK escape handler (kernel/src/win32k/vulkan.cpp) and the shared command ring.
#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include "../common/vk_protocol.hpp"
#include "ring.hpp"

namespace pntvk {

// Callback invoking the kernel transport (D3DKMTEscape on Windows, or a mock in host tests).
// Returns 0 on success, non-zero NTSTATUS / error code on failure.
using EscapeFn = std::function<i32(Escape&)>;

class IcdClient {
public:
    explicit IcdClient(EscapeFn escape);

    bool connect();
    void disconnect();
    bool connected() const { return header_ != nullptr && !is_lost(); }
    bool is_lost() const { return header_ && __atomic_load_n(&header_->lost, __ATOMIC_ACQUIRE) != 0; }

    u32 protocol_version() const { return header_ ? header_->version : 0; }
    u32 api_version() const { return header_ ? header_->api_version : 0; }

    // Synchronous control-socket query forwarded by the kernel to the pntvk daemon.
    bool query(Op op, const void* in, u32 in_size, void* out, u32 out_size, u32* bytes_written = nullptr);

    // Typed Phase 1 discovery helpers matching driver/vulkan/main.cpp.
    bool get_instance_version(u32& out_version);
    bool enumerate_instance_extensions(std::vector<ExtensionPropertyPayload>& out_exts);
    bool enumerate_physical_devices(std::vector<u64>& out_handles);
    bool get_physical_device_properties(u64 device, PhysicalDevicePropsPayload& out_props);
    bool get_physical_device_queue_families(u64 device, std::vector<QueueFamilyPropsPayload>& out_queues);
    bool get_physical_device_memory_properties(u64 device, MemoryPropertiesPayload& out_memory);
    bool get_physical_device_features(u64 device, PhysicalDeviceFeaturesPayload& out_features);
    bool run_triangle_test(u64 physical_device, TriangleTestPayload& out_result);

    // Real Vulkan resource lifecycle helpers forwarded to the pntvk daemon.
    bool create_shader_module(u64 device, const void* code, u32 code_size, u64& out_handle);
    bool destroy_shader_module(u64 device, u64 handle);
    bool create_buffer(u64 device, u64 size, u32 usage, u32 sharing_mode, u64& out_handle);
    bool destroy_buffer(u64 device, u64 handle);
    bool get_buffer_memory_requirements(u64 device, u64 buffer, MemoryRequirementsPayload& out_req);
    bool allocate_memory(u64 device, u64 size, u32 memory_type_index, u32 flags, u64& out_handle);
    bool free_memory(u64 device, u64 handle);
    bool bind_buffer_memory(u64 device, u64 buffer, u64 memory, u64 offset);
    bool create_image(const CreateImageReq& req, u64& out_handle);
    bool destroy_image(u64 device, u64 handle);
    bool get_image_memory_requirements(u64 device, u64 image, MemoryRequirementsPayload& out_req);
    bool bind_image_memory(u64 device, u64 image, u64 memory, u64 offset);
    bool create_image_view(const CreateImageViewReq& req, u64& out_handle);
    bool destroy_image_view(u64 device, u64 handle);
    bool create_fence(u64 device, u32 flags, u64& out_handle);
    bool destroy_fence(u64 device, u64 handle);
    bool get_fence_status(u64 device, u64 fence, i32& out_vk_result);
    bool wait_for_fence(u64 device, u64 fence, u64 timeout_ns, i32& out_vk_result);
    bool reset_fence(u64 device, u64 fence);
    bool create_semaphore(u64 device, u64& out_handle);
    bool destroy_semaphore(u64 device, u64 handle);
    bool create_command_pool(u64 device, u32 queue_family_index, u32 flags, u64& out_handle);
    bool destroy_command_pool(u64 device, u64 handle);
    bool reset_command_pool(u64 device, u64 pool, u32 flags);
    bool device_wait_idle(u64 device);
    bool queue_wait_idle(u64 device);

    // Offscreen render pass, framebuffer, pipeline, command buffer recording, and submit.
    bool create_render_pass(const CreateRenderPassReq& req, u64& out_handle);
    bool destroy_render_pass(u64 device, u64 handle);
    bool create_framebuffer(const CreateFramebufferReq& req, u64& out_handle);
    bool destroy_framebuffer(u64 device, u64 handle);
    bool create_pipeline_layout(u64 device, u64& out_handle);
    bool create_pipeline_layout(const CreatePipelineLayoutReq& req, u64& out_handle);
    bool destroy_pipeline_layout(u64 device, u64 handle);
    bool create_sampler(const CreateSamplerReq& req, u64& out_handle);
    bool destroy_sampler(u64 device, u64 handle);
    bool create_descriptor_set_layout(const CreateDescriptorSetLayoutReq& req, u64& out_handle);
    bool destroy_descriptor_set_layout(u64 device, u64 handle);
    bool create_descriptor_pool(const CreateDescriptorPoolReq& req, u64& out_handle);
    bool destroy_descriptor_pool(u64 device, u64 handle);
    bool reset_descriptor_pool(u64 device, u64 pool, u32 flags);
    bool allocate_descriptor_set(u64 device, u64 pool, u64 set_layout, u64& out_handle, i32* out_vk_result = nullptr);
    bool free_descriptor_set(u64 device, u64 pool, u64 set);
    bool update_descriptor_set(const UpdateDescriptorSetReq& req);
    bool cmd_bind_descriptor_sets(const CmdBindDescriptorSetsReq& req);
    bool cmd_copy_buffer_to_image(const CmdCopyBufferToImageReq& req);
    bool cmd_image_memory_barrier(const CmdImageMemoryBarrierReq& req);
    bool create_graphics_pipeline(const CreateGraphicsPipelineReq& req, u64& out_handle);
    bool destroy_pipeline(u64 device, u64 handle);
    bool allocate_command_buffer(u64 device, u64 pool, u32 level, u64& out_handle);
    bool free_command_buffer(u64 device, u64 handle);
    bool begin_command_buffer(u64 device, u64 cmd, u32 flags);
    bool end_command_buffer(u64 device, u64 cmd);
    bool cmd_begin_render_pass(const CmdBeginRenderPassReq& req);
    bool cmd_end_render_pass(u64 device, u64 cmd);
    bool cmd_bind_pipeline(u64 device, u64 cmd, u64 pipeline, u32 bind_point);
    bool cmd_draw(const CmdDrawReq& req);
    bool cmd_draw_indexed(const CmdDrawIndexedReq& req);
    bool queue_submit(const SubmitCmdReq& req);
    bool cmd_copy_image_to_buffer(const CmdCopyImageToBufferReq& req);
    bool read_memory(u64 device, u64 memory, u64 offset, void* out_data, u64 size);
    bool write_memory(u64 device, u64 memory, u64 offset, const void* in_data, u64 size);
    bool cmd_bind_vertex_buffer(const CmdBindVertexBufferReq& req);
    bool cmd_bind_index_buffer(const CmdBindIndexBufferReq& req);
    bool cmd_copy_buffer(const CmdCopyBufferReq& req);
    bool cmd_set_viewport(const CmdSetViewportReq& req);
    bool cmd_set_scissor(const CmdSetScissorReq& req);

    // Win32 surface and swapchain lifecycle (offscreen-backed until window blit hook is wired).
    bool create_win32_surface(u64 instance, u64 hwnd, u64& out_surface);
    bool destroy_surface(u64 instance, u64 surface);
    bool create_swapchain(const CreateSwapchainReq& req, u64& out_swapchain);
    bool create_swapchain_ex(const CreateSwapchainReq& req, CreateSwapchainExReply& out_reply);
    bool destroy_swapchain(u64 device, u64 swapchain);
    bool get_swapchain_images(u64 device, u64 swapchain, std::vector<u64>& out_images);
    bool acquire_next_image(const AcquireNextImageReq& req, u32& out_index);
    bool queue_present(const QueuePresentReq& req, i32* out_vk_result = nullptr);
    bool present_window(const PresentWindow& pw);

    // Extended Vulkan 1.0/1.1 query and graphics helpers.
    bool enumerate_device_extensions(u64 physical_device, std::vector<ExtensionPropertyPayload>& out_exts);
    bool get_physical_device_format_properties(u64 physical_device, u32 format, FormatPropertiesPayload& out_props);
    bool get_physical_device_image_format_properties(const GetImageFormatPropertiesReq& req, ImageFormatPropertiesPayload& out_props);
    bool create_device_ex(const CreateDeviceExReq& req, u64& out_handle);
    bool create_render_pass_ex(const CreateRenderPassExReq& req, u64& out_handle);
    bool create_framebuffer_ex(const CreateFramebufferExReq& req, u64& out_handle);
    bool create_pipeline_layout_ex(const CreatePipelineLayoutExReq& req, u64& out_handle);
    bool create_graphics_pipeline_ex(const CreateGraphicsPipelineExReq& req, u64& out_handle);
    bool cmd_begin_render_pass_ex(const CmdBeginRenderPassExReq& req);
    bool queue_submit_ex(const SubmitCmdExReq& req);
    bool cmd_push_constants(const CmdPushConstantsReq& req);
    bool cmd_pipeline_barrier_ex(const CmdPipelineBarrierExReq& req);
    bool cmd_clear_color_image(const CmdClearColorImageReq& req);
    bool cmd_blit_image(const CmdBlitImageReq& req);
    bool cmd_copy_image(const CmdCopyImageReq& req);
    bool reset_command_buffer(u64 device, u64 cmd, u32 flags);

    // Dynamic rendering, timeline semaphores, buffer device address, and extended feature queries.
    bool get_physical_device_extended_features(u64 physical_device, ExtendedFeaturesPayload& out_feats);
    bool cmd_begin_rendering(const CmdBeginRenderingReq& req);
    bool cmd_end_rendering(u64 device, u64 cmd);
    bool create_semaphore_ex(const CreateSemaphoreExReq& req, u64& out_handle);
    bool signal_semaphore(const SignalSemaphoreReq& req, i32& out_vk_result);
    bool wait_semaphores(const WaitSemaphoresReq& req, i32& out_vk_result);
    bool get_semaphore_counter_value(u64 device, u64 semaphore, GetSemaphoreCounterReply& out_reply);
    bool get_buffer_device_address(u64 device, u64 buffer, u64& out_address);
    bool create_render_pass2(const CreateRenderPass2Req& req, u64& out_handle);
    bool cmd_clear_attachments(const CmdClearAttachmentsReq& req);
    bool cmd_clear_depth_stencil_image(const CmdClearDepthStencilImageReq& req);
    bool cmd_resolve_image(const CmdResolveImageReq& req);
    bool cmd_fill_buffer(const CmdFillBufferReq& req);
    bool cmd_update_buffer(u64 device, u64 cmd, u64 buffer, u64 offset, const void* data, u32 size);
    bool create_compute_pipeline(const CreateComputePipelineReq& req, u64& out_handle);
    bool cmd_dispatch(const CmdDispatchReq& req);
    bool cmd_dispatch_indirect(const CmdIndirectReq& req);
    bool cmd_draw_indirect(const CmdIndirectReq& req);
    bool cmd_draw_indexed_indirect(const CmdIndirectReq& req);
    bool create_buffer_view(const CreateBufferViewReq& req, u64& out_handle);
    bool destroy_buffer_view(u64 device, u64 handle);
    bool create_query_pool(const CreateQueryPoolReq& req, u64& out_handle);
    bool destroy_query_pool(u64 device, u64 handle);
    bool get_query_pool_results(const GetQueryPoolResultsReq& req, void* out_data, u32 out_size, i32& out_vk_result);
    bool cmd_reset_query_pool(const CmdQueryReq& req);
    bool cmd_begin_query(const CmdQueryReq& req);
    bool cmd_end_query(const CmdQueryReq& req);
    bool cmd_write_timestamp(const CmdQueryReq& req);
    bool cmd_set_dynamic_state(const CmdSetDynamicStateReq& req);
    bool export_memory_map(u64 device, u64 memory, ExportMemoryMapReply& out_reply);
    bool sync_mapped_memory(const SyncMappedMemoryReq& req);

    // Maps a page-aligned host-allocated memory FD (e.g. dma_buf / memfd) into guest memory.
    bool map_memory(u32 flags, u64 size, u32& out_id, u64& out_guest_addr);

    // Writes a command to the shared SPSC ring and wakes the daemon if it is sleeping.
    bool submit(const Command& cmd, const void* bytes);

    // Waits until the daemon completes submission serial `serial` or `timeout_ms` elapses.
    bool wait(u32 serial, u32 timeout_ms);

    const RingView& ring() const { return ring_; }

private:
    EscapeFn escape_;
    Header* header_ = nullptr;
    RingView ring_{};
};

}  // namespace pntvk
