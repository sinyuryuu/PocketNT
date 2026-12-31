# Vulkan for Windows programs

Tracked under [issue #132](https://github.com/everettjf/PocketNT/issues/132) (*Games and emulators* for PocketNT 0.3).

## Architecture

PocketNT runs Windows Vulkan programs on the host Vulkan driver by keeping the guest Windows ICD and the host daemon separate, using the same `memfd` ring + `SOCK_SEQPACKET` transport pattern as `driver/gpu/` and `driver/umd/`:

```text
Direct3D:  program -> d3d11.dll    -> pntd3d.dll ──memfd ring + arenas───► pntgpu -> Host Vulkan
Vulkan:    program -> vulkan-1.dll -> pntvk.dll  ──memfd ring + dma_buf──► pntvk  -> Host Vulkan
```

A Windows process cannot link against the host's `libvulkan.so` directly, so `pntvk.dll` (and `pntvk64.dll`, registered via `C:\Windows\System32\pntvk.json` and `D3DKMTQueryAdapterInfo` `VulkanDriverName`) implements the Khronos Vulkan ICD interface and forwards calls through the kernel `PNVK` `D3DKMTEscape` bridge to `pntvk`.

## Components

- `driver/common/vk_protocol.hpp`: shared wire format (`Header`, `Escape`, `Op`, query/command payloads, and validation helpers).
- `driver/vulkan/icd_dll.cpp`, `icd_client.{hpp,cpp}`, `pntvk.def`, `pntvk.json`: Windows Vulkan ICD (`pntvk.dll`, `pntvk64.dll`, `pntvk32.dll`).
- `driver/vulkan/main.cpp`, `daemon_loop.{hpp,cpp}`, `server_dispatch.{hpp,cpp}`, `ring.hpp`, `handle_table.hpp`, `triangle.{hpp,cpp}`: host **`pntvk`** daemon (`libpntvk.so` on Android). Supports `pntvk --probe` and `pntvk --triangle`.
- `kernel/src/win32k/vulkan.{hpp,cpp}`, `dxgk.cpp`, `registry.cpp`, `fs.cpp`: `PNVK` kernel escape bridge (`MapMemoryFd`, `Query`, `Present`, `Wake`/`Wait`), `Khronos\Vulkan\Drivers` registration, `VulkanDriverName` `REG_MULTI_SZ` query, and `.dll`-only x64 redirection in `System32`.
- `tests/guest/vk_{smoke,triangle,objects,draw}.cmd` & `tests/guest/src/vk_*.cpp`: guest tests covering discovery, offscreen rendering, object lifecycles, and swapchain presentation.

## Supported capabilities

- Vulkan 1.1 core discovery, pipelines (graphics + compute), descriptor sets, samplers, image views (with swizzles), dynamic states, push constants, render passes (`RenderPass` & `RenderPass2`), transfer/blit/clear/resolve commands, queries, and `VK_KHR_win32_surface` / `VK_KHR_swapchain` windowed presentation (including `VK_ERROR_OUT_OF_DATE_KHR` on resize).
- Real pass-through (advertised only when the underlying host driver supports both extension and feature, with strict `vkCreateInstance` / `vkCreateDevice` extension and feature validation):
  - `VK_KHR_dynamic_rendering` (`vkCmdBeginRendering` / `vkCmdEndRendering`)
  - `VK_KHR_timeline_semaphore` (`vkSignalSemaphore`, `vkWaitSemaphores`, `vkGetSemaphoreCounterValue`)
  - `VK_KHR_buffer_device_address` (`vkGetBufferDeviceAddress`)
  - `VK_KHR_separate_depth_stencil_layouts`
  - `VK_EXT_scalar_block_layout`, `VK_KHR_depth_stencil_resolve`, `VK_KHR_create_renderpass2`
- Zero-copy `vkMapMemory` over exported `dma-buf` (`VK_KHR_external_memory_fd` + `VK_EXT_external_memory_dma_buf`) mapped directly into guest address space via `Escape::MapMemoryFd`, with automatic dirty-span shadow fallback on drivers that do not support `dma-buf` export. If an allocation falls back to non-exportable memory (for example on a non-UMA `DEVICE_LOCAL`-only heap), `BindBufferMemory` recreates the unbound `VkBuffer` without `VkExternalMemoryBufferCreateInfo` so binding remains spec-compliant (`VUID-vkBindBufferMemory-memory-02726`).

## Limits

- Games that require a kernel anti-cheat driver cannot run on PocketNT.
- 32-bit x86 (`pntvk32.dll`) is built by `scripts/build_driver.sh`, but WOW64 ICD registration (`SysWOW64\pntvk.json` / `WOW6432Node` / `VulkanDriverNameWow`) is intentionally disabled until `pntvk32.dll` is brought to parity with ARM64 and x64, so 32-bit apps fall back cleanly to Direct3D/OpenGL.
