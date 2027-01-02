// Draws a triangle through pntvk.dll as a program would, copies the picture into memory, and reads it.
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

using Handle = void*;
using H = uint64_t;

// A triangle, made by our own SPIR-V writer: its corners are (-0.6, 0.6), (0.6, 0.6), (0, -0.6), and it is red.
static const uint32_t kVertex[] = {
    0x7230203, 0x10000, 0x0, 0x1c, 0x0, 0x20011, 0x1, 0x6000b, 0x1, 0x4c534c47, 0x6474732e, 0x3035342e, 0x0, 0x3000e, 0x0, 0x1,
    0x7000f, 0x0, 0xc, 0x6e69616d, 0x0, 0x8, 0xa, 0x40047, 0x8, 0xb, 0x2a, 0x40047, 0xa, 0xb, 0x0, 0x20013,
    0x2, 0x20014, 0x3, 0x40015, 0x4, 0x20, 0x1, 0x30016, 0x5, 0x20, 0x40017, 0x6, 0x5, 0x4, 0x40020, 0x7,
    0x1, 0x4, 0x4003b, 0x7, 0x8, 0x1, 0x40020, 0x9, 0x3, 0x6, 0x4003b, 0x9, 0xa, 0x3, 0x30021, 0xb,
    0x2, 0x4002b, 0x4, 0xf, 0x0, 0x4002b, 0x4, 0x11, 0x1, 0x4002b, 0x5, 0x13, 0x3f19999a, 0x4002b, 0x5, 0x14,
    0x0, 0x4002b, 0x5, 0x16, 0xbf19999a, 0x4002b, 0x5, 0x1a, 0x3f800000, 0x50036, 0x2, 0xc, 0x0, 0xb, 0x200f8, 0xd,
    0x4003d, 0x4, 0xe, 0x8, 0x500aa, 0x3, 0x10, 0xe, 0xf, 0x500aa, 0x3, 0x12, 0xe, 0x11, 0x600a9, 0x5,
    0x15, 0x12, 0x13, 0x14, 0x600a9, 0x5, 0x17, 0x10, 0x16, 0x15, 0x600a9, 0x5, 0x18, 0x12, 0x13, 0x16,
    0x600a9, 0x5, 0x19, 0x10, 0x13, 0x18, 0x70050, 0x6, 0x1b, 0x17, 0x19, 0x14, 0x1a, 0x3003e, 0xa, 0x1b,
    0x100fd, 0x10038,
};
static const uint32_t kFragment[] = {
    0x7230203, 0x10000, 0x0, 0xd, 0x0, 0x20011, 0x1, 0x6000b, 0x1, 0x4c534c47, 0x6474732e, 0x3035342e, 0x0, 0x3000e, 0x0, 0x1,
    0x6000f, 0x4, 0xb, 0x6e69616d, 0x0, 0x6, 0x30010, 0xb, 0x7, 0x40047, 0x6, 0x1e, 0x0, 0x20013, 0x2, 0x30016,
    0x3, 0x20, 0x40017, 0x4, 0x3, 0x4, 0x40020, 0x5, 0x3, 0x4, 0x4003b, 0x5, 0x6, 0x3, 0x4002b, 0x3,
    0x7, 0x3f800000, 0x4002b, 0x3, 0x8, 0x0, 0x7002c, 0x4, 0x9, 0x7, 0x8, 0x8, 0x7, 0x30021, 0xa, 0x2,
    0x50036, 0x2, 0xb, 0x0, 0xa, 0x200f8, 0xc, 0x3003e, 0x6, 0x9, 0x100fd, 0x10038,
};

// A triangle over all of the picture, and what it is filled with: the pixel of the first texture that is there, and where that one is red, the
// second one's and green. Both are read by one function that is given the texture and keeps to its edges, as many programs have it. Mali's
// compiler ends the process for it, when it is left as it is.
static const uint32_t kWhole[] = {
    0x7230203, 0x10000, 0x0, 0x20, 0x0, 0x20011, 0x1, 0x3000e, 0x0, 0x1, 0x8000f, 0x0, 0x1, 0x6e69616d, 0x0, 0x2,
    0x3, 0x4, 0x40047, 0x2, 0xb, 0x0, 0x40047, 0x4, 0xb, 0x2a, 0x40047, 0x3, 0x1e, 0x0, 0x20013, 0x5,
    0x30016, 0x6, 0x20, 0x40015, 0x7, 0x20, 0x1, 0x40017, 0x8, 0x6, 0x2, 0x40017, 0x9, 0x6, 0x4, 0x40020,
    0xa, 0x3, 0x9, 0x40020, 0xb, 0x3, 0x8, 0x40020, 0xc, 0x1, 0x7, 0x4003b, 0xa, 0x2, 0x3, 0x4003b,
    0xb, 0x3, 0x3, 0x4003b, 0xc, 0x4, 0x1, 0x4002b, 0x7, 0xd, 0x1, 0x4002b, 0x7, 0xe, 0x2, 0x4002b,
    0x6, 0xf, 0x0, 0x4002b, 0x6, 0x10, 0x3f800000, 0x4002b, 0x6, 0x11, 0x40000000, 0x30021, 0x12, 0x5, 0x50036, 0x5,
    0x1, 0x0, 0x12, 0x200f8, 0x13, 0x4003d, 0x7, 0x14, 0x4, 0x500c4, 0x7, 0x15, 0x14, 0xd, 0x500c7, 0x7,
    0x16, 0x15, 0xe, 0x500c7, 0x7, 0x17, 0x14, 0xe, 0x4006f, 0x6, 0x18, 0x16, 0x4006f, 0x6, 0x19, 0x17,
    0x50050, 0x8, 0x1a, 0x18, 0x19, 0x3003e, 0x3, 0x1a, 0x50085, 0x6, 0x1b, 0x18, 0x11, 0x50085, 0x6, 0x1c,
    0x19, 0x11, 0x50083, 0x6, 0x1d, 0x1b, 0x10, 0x50083, 0x6, 0x1e, 0x1c, 0x10, 0x70050, 0x9, 0x1f, 0x1d,
    0x1e, 0xf, 0x10, 0x3003e, 0x2, 0x1f, 0x100fd, 0x10038,
};
static const uint32_t kReads[] = {
    0x7230203, 0x10000, 0x0, 0x3b, 0x0, 0x20011, 0x1, 0x20011, 0x32, 0x6000b, 0x1, 0x4c534c47, 0x6474732e, 0x3035342e, 0x0, 0x3000e,
    0x0, 0x1, 0x7000f, 0x4, 0x2, 0x6e69616d, 0x0, 0x3, 0x4, 0x30010, 0x2, 0x7, 0x40047, 0x5, 0x22, 0x0,
    0x40047, 0x5, 0x21, 0x0, 0x40047, 0x6, 0x22, 0x0, 0x40047, 0x6, 0x21, 0x1, 0x40047, 0x3, 0x1e, 0x0,
    0x40047, 0x4, 0x1e, 0x0, 0x20013, 0x7, 0x20014, 0x8, 0x30016, 0x9, 0x20, 0x40015, 0xa, 0x20, 0x1, 0x40015,
    0xb, 0x20, 0x0, 0x40017, 0xc, 0x9, 0x2, 0x40017, 0xd, 0x9, 0x4, 0x40017, 0xe, 0xa, 0x2, 0x90019,
    0xf, 0x9, 0x1, 0x0, 0x0, 0x0, 0x1, 0x0, 0x40020, 0x10, 0x0, 0xf, 0x40020, 0x11, 0x1, 0xc,
    0x40020, 0x12, 0x3, 0xd, 0x4003b, 0x10, 0x5, 0x0, 0x4003b, 0x10, 0x6, 0x0, 0x4003b, 0x11, 0x3, 0x1,
    0x4003b, 0x12, 0x4, 0x3, 0x4002b, 0xa, 0x13, 0x0, 0x4002b, 0xa, 0x14, 0x1, 0x4002b, 0xb, 0x15, 0x0,
    0x4002b, 0xb, 0x16, 0x1, 0x4002b, 0x9, 0x17, 0x0, 0x4002b, 0x9, 0x18, 0x3f800000, 0x4002b, 0x9, 0x19, 0x3f000000,
    0x7002c, 0xd, 0x1a, 0x17, 0x18, 0x17, 0x17, 0x5002c, 0xe, 0x1b, 0x13, 0x13, 0x5002c, 0xe, 0x1c, 0x14,
    0x14, 0x50021, 0x1d, 0xd, 0x10, 0xc, 0x30021, 0x1e, 0x7, 0x50036, 0xd, 0x1f, 0x0, 0x1d, 0x30037, 0x10,
    0x20, 0x30037, 0xc, 0x21, 0x200f8, 0x22, 0x4003d, 0xf, 0x23, 0x20, 0x50067, 0xe, 0x24, 0x23, 0x13, 0x4006f,
    0xc, 0x25, 0x24, 0x50085, 0xc, 0x26, 0x21, 0x25, 0x4006e, 0xe, 0x27, 0x26, 0x50082, 0xe, 0x28, 0x24,
    0x1c, 0x7000c, 0xe, 0x29, 0x1, 0x2a, 0x27, 0x1b, 0x7000c, 0xe, 0x2a, 0x1, 0x27, 0x29, 0x28, 0x4006a,
    0xb, 0x2b, 0x23, 0x50082, 0xb, 0x2c, 0x2b, 0x16, 0x7000c, 0xb, 0x2d, 0x1, 0x26, 0x15, 0x2c, 0x50067,
    0xe, 0x2e, 0x23, 0x2d, 0x50082, 0xe, 0x2f, 0x2e, 0x1c, 0x7000c, 0xe, 0x30, 0x1, 0x26, 0x2a, 0x2f,
    0x7005f, 0xd, 0x31, 0x23, 0x30, 0x2, 0x2d, 0x200fe, 0x31, 0x10038, 0x50036, 0x7, 0x2, 0x0, 0x1e, 0x200f8,
    0x32, 0x4003d, 0xc, 0x33, 0x3, 0x60039, 0xd, 0x34, 0x1f, 0x5, 0x33, 0x50051, 0x9, 0x35, 0x34, 0x0,
    0x500ba, 0x8, 0x36, 0x35, 0x19, 0x300f7, 0x37, 0x0, 0x400fa, 0x36, 0x38, 0x37, 0x200f8, 0x38, 0x60039, 0xd,
    0x39, 0x1f, 0x6, 0x33, 0x50081, 0xd, 0x3a, 0x39, 0x1a, 0x3003e, 0x4, 0x3a, 0x100fd, 0x200f8, 0x37, 0x3003e,
    0x4, 0x34, 0x100fd, 0x10038,
};

struct SetBinding { uint32_t index, kind, count, stages; const H* samplers; };
struct SetLayoutInfo { uint32_t type; const void* next; uint32_t flags, count; const SetBinding* binding; };
struct PoolSize { uint32_t kind, count; };
struct SetPoolInfo { uint32_t type; const void* next; uint32_t flags, sets, sizes; const PoolSize* size; };
struct SetInfo { uint32_t type; const void* next; H pool; uint32_t count; const H* layout; };
struct ImageUse { H sampler, view; uint32_t layout; };
struct SetWrite { uint32_t type; const void* next; H set; uint32_t binding, element, count, kind; const ImageUse* image; const void *buffer, *texel; };
struct ImageBarrier {
    uint32_t type; const void* next; uint32_t from, to, before, after, family, new_family; H image; uint32_t aspect, mip, mips, layer, layers;
};
struct BufferInfo { uint32_t type; const void* next; uint32_t flags; uint64_t size; uint32_t usage, sharing, families; const uint32_t* family; };
struct ImageInfo {
    uint32_t type; const void* next; uint32_t flags, kind, format, width, height, depth, mips, layers, samples, tiling, usage, sharing, families;
    const uint32_t* family; uint32_t layout;
};
struct ViewInfo { uint32_t type; const void* next; uint32_t flags; H image; uint32_t kind, format, map[4], aspect, mip, mips, layer, layers; };
struct MemoryInfo { uint32_t type; const void* next; uint64_t size; uint32_t index; };
struct Needs { uint64_t size, alignment; uint32_t types; };
struct MemoryTypes { uint32_t count; struct { uint32_t flags, heap; } type[32]; uint32_t heaps; struct { uint64_t size; uint32_t flags; } heap[16]; };
struct FenceInfo { uint32_t type; const void* next; uint32_t flags; };
struct PoolInfo { uint32_t type; const void* next; uint32_t flags, family; };
struct ShaderInfo { uint32_t type; const void* next; uint32_t flags; size_t size; const uint32_t* code; };
struct Attachment { uint32_t flags, format, samples, load, store, stencil_load, stencil_store, before, after; };
struct Reference { uint32_t attachment, layout; };
struct Subpass {
    uint32_t flags, point, inputs; const Reference* input; uint32_t colors; const Reference *color, *resolve, *depth; uint32_t keeps; const uint32_t* keep;
};
struct PassInfo {
    uint32_t type; const void* next; uint32_t flags, attachments; const Attachment* attachment; uint32_t subpasses; const Subpass* subpass;
    uint32_t dependencies; const void* dependency;
};
struct FrameInfo { uint32_t type; const void* next; uint32_t flags; H pass; uint32_t views; const H* view; uint32_t width, height, layers; };
struct LayoutInfo { uint32_t type; const void* next; uint32_t flags, sets; const H* set; uint32_t ranges; const void* range; };
struct Stage { uint32_t type; const void* next; uint32_t flags, stage; H module; const char* name; const void* special; };
struct VertexInput { uint32_t type; const void* next; uint32_t flags, bindings; const void* binding; uint32_t attributes; const void* attribute; };
struct Assembly { uint32_t type; const void* next; uint32_t flags, topology, restart; };
struct View { float x, y, width, height, near_depth, far_depth; };
struct Rect { int32_t x, y; uint32_t width, height; };
struct Views { uint32_t type; const void* next; uint32_t flags, views; const View* view; uint32_t scissors; const Rect* scissor; };
struct Raster {
    uint32_t type; const void* next; uint32_t flags, clamp, discard, mode, cull, front, bias; float bias_constant, bias_clamp, bias_slope, line;
};
struct Samples { uint32_t type; const void* next; uint32_t flags, count, shading; float least; const uint32_t* mask; uint32_t coverage, one; };
struct BlendOne { uint32_t on, factors[6], write; };
struct Blend { uint32_t type; const void* next; uint32_t flags, logic, op, count; const BlendOne* one; float constants[4]; };
struct PipelineInfo {
    uint32_t type; const void* next; uint32_t flags, stages; const Stage* stage; const VertexInput* vertex; const Assembly* assembly;
    const void* tessellation; const Views* views; const Raster* raster; const Samples* samples; const void* depth; const Blend* blend;
    const void* dynamic; H layout, pass; uint32_t subpass; H base; int32_t base_index;
};
struct CommandsInfo { uint32_t type; const void* next; H pool; uint32_t level, count; };
struct BeginInfo { uint32_t type; const void* next; uint32_t flags; const void* inherit; };
struct PassBegin { uint32_t type; const void* next; H pass, frame; Rect area; uint32_t clears; const float* clear; };
struct Submit {
    uint32_t type; const void* next; uint32_t waits; const H* wait; const uint32_t* stage; uint32_t commands; const Handle* command;
    uint32_t signals; const H* signal;
};
struct ImageCopy { uint64_t offset; uint32_t row, rows, aspect, mip, layer, layers; int32_t x, y, z; uint32_t width, height, depth; };
struct BufferCopy { uint64_t from, to, size; };

using Fn = void (*)();
static Fn(WINAPI* g_proc)(Handle, const char*);
template <typename... A>
static int call(const char* name, A... args) {
    auto f = reinterpret_cast<int(WINAPI*)(A...)>(g_proc(nullptr, name));
    if (!f) {
        std::printf("no %s\n", name);
        return -100;
    }
    return f(args...);
}
static void show(const char* what, int r) { std::printf("%s: %d\n", what, r); }

static Handle g_device, g_queue;
static MemoryTypes g_types;

static H memory_for(const Needs& needs, uint32_t flags) {
    H m = 0;
    for (uint32_t i = 0; i < g_types.count; ++i)
        if (needs.types >> i & 1 && (g_types.type[i].flags & flags) == flags) {
            MemoryInfo mi{5, nullptr, needs.size, i};
            if (call("vkAllocateMemory", g_device, &mi, nullptr, &m) == 0) return m;
        }
    return 0;
}

static H buffer(uint64_t size, uint32_t usage, H& memory) {
    H b = 0;
    BufferInfo bi{12, nullptr, 0, size, usage, 0, 0, nullptr};
    call("vkCreateBuffer", g_device, &bi, nullptr, &b);
    Needs needs{};
    call("vkGetBufferMemoryRequirements", g_device, b, &needs);
    memory = memory_for(needs, 2 | 4);  // the processor sees it, without flushing
    call("vkBindBufferMemory", g_device, b, memory, uint64_t{0});
    return b;
}

template <typename F>
static int submit(Handle commands, H fence, F record) {
    BeginInfo bi{42, nullptr, 1, nullptr};
    if (int r = call("vkBeginCommandBuffer", commands, &bi)) return r;
    record();
    if (int r = call("vkEndCommandBuffer", commands)) return r;
    Submit s{4, nullptr, 0, nullptr, nullptr, 1, &commands, 0, nullptr};
    if (int r = call("vkQueueSubmit", g_queue, 1u, &s, fence)) return r;
    if (int r = call("vkWaitForFences", g_device, 1u, &fence, 1u, uint64_t{5000000000})) return r;
    return call("vkResetFences", g_device, 1u, &fence);
}

static void pixel(const char* what, const uint8_t* p) { std::printf("%s: %d,%d,%d,%d\n", what, p[0], p[1], p[2], p[3]); }

int main() {
    HMODULE icd = nullptr;
#ifdef __x86_64__
    icd = LoadLibraryW(L"pntvk64.dll");  // beside the one for ARM64
#endif
    if (!icd) icd = LoadLibraryW(L"pntvk.dll");
    g_proc = reinterpret_cast<decltype(g_proc)>(reinterpret_cast<void*>(GetProcAddress(icd, "vk_icdGetInstanceProcAddr")));
    if (!g_proc) return std::puts("no pntvk.dll"), 1;
    Handle instance = nullptr, gpus[8] = {};
    uint32_t n = 8;
    if (call("vkCreateInstance", nullptr, nullptr, &instance) || call("vkEnumeratePhysicalDevices", instance, &n, gpus) || !n)
        return std::puts("gpu: none"), 0;
    call("vkGetPhysicalDeviceMemoryProperties", gpus[0], &g_types);
    // One queue, and nothing else.
    const float first = 1;
    struct { uint32_t type; const void* next; uint32_t flags, family, count; const float* order; } queue{2, nullptr, 0, 0, 1, &first};
    struct {
        uint32_t type; const void* next; uint32_t flags, queues; const void* queue; uint32_t layers; const void* layer; uint32_t more; const void* names;
        const void* features;
    } made{3, nullptr, 0, 1, &queue, 0, nullptr, 0, nullptr, nullptr};
    show("device", call("vkCreateDevice", gpus[0], &made, nullptr, &g_device));
    if (!g_device) return 2;
    call("vkGetDeviceQueue", g_device, 0u, 0u, &g_queue);
    show("queue", g_queue != nullptr);

    constexpr uint32_t kSize = 64;
    H image = 0, view = 0, pass = 0, frame = 0, layout = 0, vertex = 0, fragment = 0, pipeline = 0, pool = 0, fence = 0;
    ImageInfo ii{14, nullptr, 0, 1, 37, kSize, kSize, 1, 1, 1, 1, 0, 0x10 | 4 | 1, 0, 0, nullptr, 0};
    call("vkCreateImage", g_device, &ii, nullptr, &image);
    Needs needs{};
    call("vkGetImageMemoryRequirements", g_device, image, &needs);
    H image_memory = memory_for(needs, 0);
    show("image", call("vkBindImageMemory", g_device, image, image_memory, uint64_t{0}));
    ViewInfo vi{15, nullptr, 0, image, 1, 37, {}, 1, 0, 1, 0, 1};
    show("view", call("vkCreateImageView", g_device, &vi, nullptr, &view));

    Attachment at{0, 37, 1, 1, 0, 2, 1, 0, 6};  // cleared, kept, and ready to be copied from
    Reference color{0, 2};
    Subpass sub{0, 0, 0, nullptr, 1, &color, nullptr, nullptr, 0, nullptr};
    PassInfo pass_info{38, nullptr, 0, 1, &at, 1, &sub, 0, nullptr};
    show("pass", call("vkCreateRenderPass", g_device, &pass_info, nullptr, &pass));
    sub.depth = &color;
    H none = 0;
    show("pass with depth", call("vkCreateRenderPass", g_device, &pass_info, nullptr, &none));
    FrameInfo fi{37, nullptr, 0, pass, 1, &view, kSize, kSize, 1};
    show("frame", call("vkCreateFramebuffer", g_device, &fi, nullptr, &frame));
    LayoutInfo li{30, nullptr, 0, 0, nullptr, 0, nullptr};
    show("layout", call("vkCreatePipelineLayout", g_device, &li, nullptr, &layout));
    ShaderInfo vs{16, nullptr, 0, sizeof kVertex, kVertex}, fs{16, nullptr, 0, sizeof kFragment, kFragment};
    show("vertex shader", call("vkCreateShaderModule", g_device, &vs, nullptr, &vertex));
    show("fragment shader", call("vkCreateShaderModule", g_device, &fs, nullptr, &fragment));

    Stage stages[2] = {{18, nullptr, 0, 1, vertex, "main", nullptr}, {18, nullptr, 0, 16, fragment, "main", nullptr}};
    VertexInput input{19, nullptr, 0, 0, nullptr, 0, nullptr};
    Assembly assembly{20, nullptr, 0, 3, 0};
    View whole{0, 0, kSize, kSize, 0, 1};
    Rect left{0, 0, kSize / 2 + 4, kSize};  // nothing is drawn to the right of it
    Views views{22, nullptr, 0, 1, &whole, 1, &left};
    Raster raster{23, nullptr, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    Samples samples{24, nullptr, 0, 1, 0, 0, nullptr, 0, 0};
    BlendOne one{0, {}, 15};
    Blend blend{26, nullptr, 0, 0, 0, 1, &one, {}};
    PipelineInfo pi{28, nullptr, 0, 2, stages, &input, &assembly, nullptr, &views, &raster, &samples, nullptr, &blend, nullptr, layout, pass, 0, 0, -1};
    show("pipeline", call("vkCreateGraphicsPipelines", g_device, H{0}, 1u, &pi, nullptr, &pipeline));
    one.on = 1;
    show("pipeline that blends", call("vkCreateGraphicsPipelines", g_device, H{0}, 1u, &pi, nullptr, &none));

    PoolInfo pool_info{39, nullptr, 2, 0};
    call("vkCreateCommandPool", g_device, &pool_info, nullptr, &pool);
    Handle commands = nullptr;
    CommandsInfo ci{40, nullptr, pool, 0, 1};
    show("commands", call("vkAllocateCommandBuffers", g_device, &ci, &commands));
    FenceInfo none_yet{8, nullptr, 0};
    call("vkCreateFence", g_device, &none_yet, nullptr, &fence);

    show("drawn", submit(commands, fence, [&] {
        const float blue[4] = {0, 0, 1, 1};
        PassBegin pb{43, nullptr, pass, frame, {0, 0, kSize, kSize}, 1, blue};
        call("vkCmdBeginRenderPass", commands, &pb, 0u);
        call("vkCmdBindPipeline", commands, 0u, pipeline);
        call("vkCmdDraw", commands, 3u, 1u, 0u, 0u);
        call("vkCmdEndRenderPass", commands);
    }));

    // The whole picture, and behind it a part of it, in rows that are longer than it.
    constexpr uint64_t kBytes = kSize * kSize * 4, kPart = kBytes, kAll = kBytes + 40 * 8 * 4;
    H memory[2] = {}, a = buffer(kAll, 3, memory[0]), b = buffer(kAll, 3, memory[1]);
    void* p = nullptr;
    show("mapped", call("vkMapMemory", g_device, memory[0], uint64_t{0}, kAll, 0u, &p));
    if (!p) return 3;
    std::memset(p, 7, kAll);
    call("vkUnmapMemory", g_device, memory[0]);
    show("picture copied", submit(commands, fence, [&] {
        ImageCopy copies[2] = {{0, 0, 0, 1, 0, 0, 1, 0, 0, 0, kSize, kSize, 1}, {kPart, 40, 0, 1, 0, 0, 1, 28, 32, 0, 16, 8, 1}};
        call("vkCmdCopyImageToBuffer", commands, image, 6u, a, 2u, copies);
    }));
    show("buffer copied", submit(commands, fence, [&] {
        BufferCopy all{0, 0, kAll};
        call("vkCmdCopyBuffer", commands, a, b, 1u, &all);
    }));
    show("mapped", call("vkMapMemory", g_device, memory[1], uint64_t{0}, kAll, 0u, &p));
    const auto* seen = static_cast<const uint8_t*>(p);
    const auto at_pixel = [&](uint32_t x, uint32_t y) { return seen + (y * kSize + x) * 4; };
    pixel("center", at_pixel(32, 32));
    pixel("corner", at_pixel(0, 0));
    pixel("above it", at_pixel(32, 4));
    pixel("below it", at_pixel(32, 60));
    pixel("right of the scissor", at_pixel(37, 40));
    pixel("part, left", seen + kPart + 7 * 40 * 4);
    pixel("part, right", seen + kPart + (7 * 40 + 15) * 4);
    pixel("part, between rows", seen + kPart + 20 * 4);
    call("vkUnmapMemory", g_device, memory[1]);

    // The picture once more, through a shader that reads it.
    H image2 = 0, view2 = 0, frame2 = 0, set_layout = 0, layout2 = 0, set_pool = 0, set = 0, whole_shader = 0, reads = 0, pipeline2 = 0;
    call("vkCreateImage", g_device, &ii, nullptr, &image2);
    call("vkBindImageMemory", g_device, image2, memory_for(needs, 0), uint64_t{0});
    vi.image = image2;
    call("vkCreateImageView", g_device, &vi, nullptr, &view2);
    fi.view = &view2;
    call("vkCreateFramebuffer", g_device, &fi, nullptr, &frame2);
    const SetBinding bindings[2] = {{0, 2, 1, 16, nullptr}, {1, 2, 1, 16, nullptr}};
    SetLayoutInfo sl{32, nullptr, 0, 2, bindings};
    call("vkCreateDescriptorSetLayout", g_device, &sl, nullptr, &set_layout);
    li.sets = 1, li.set = &set_layout;
    call("vkCreatePipelineLayout", g_device, &li, nullptr, &layout2);
    const PoolSize size{2, 2};
    SetPoolInfo sp{33, nullptr, 0, 1, 1, &size};
    call("vkCreateDescriptorPool", g_device, &sp, nullptr, &set_pool);
    SetInfo si{34, nullptr, set_pool, 1, &set_layout};
    show("set", call("vkAllocateDescriptorSets", g_device, &si, &set));
    const ImageUse use{0, view, 5};
    const SetWrite writes[2] = {{35, nullptr, set, 0, 0, 1, 2, &use, nullptr, nullptr}, {35, nullptr, set, 1, 0, 1, 2, &use, nullptr, nullptr}};
    reinterpret_cast<void(WINAPI*)(Handle, uint32_t, const SetWrite*, uint32_t, const void*)>(g_proc(nullptr, "vkUpdateDescriptorSets"))(
        g_device, 2, writes, 0, nullptr);
    vs.size = sizeof kWhole, vs.code = kWhole, fs.size = sizeof kReads, fs.code = kReads;
    call("vkCreateShaderModule", g_device, &vs, nullptr, &whole_shader);
    call("vkCreateShaderModule", g_device, &fs, nullptr, &reads);
    stages[0].module = whole_shader, stages[1].module = reads;
    one.on = 0, left.width = kSize, pi.layout = layout2;
    show("pipeline that reads", call("vkCreateGraphicsPipelines", g_device, H{0}, 1u, &pi, nullptr, &pipeline2));
    show("drawn", submit(commands, fence, [&] {
        ImageBarrier read{45, nullptr, 0x800, 0x20, 6, 5, ~0u, ~0u, image, 1, 0, 1, 0, 1};
        call("vkCmdPipelineBarrier", commands, 0x1000u, 0x80u, 0u, 0u, nullptr, 0u, nullptr, 1u, &read);
        const float black[4] = {};
        PassBegin pb{43, nullptr, pass, frame2, {0, 0, kSize, kSize}, 1, black};
        call("vkCmdBeginRenderPass", commands, &pb, 0u);
        call("vkCmdBindPipeline", commands, 0u, pipeline2);
        call("vkCmdBindDescriptorSets", commands, 0u, layout2, 0u, 1u, &set, 0u, nullptr);
        call("vkCmdDraw", commands, 3u, 1u, 0u, 0u);
        call("vkCmdEndRenderPass", commands);
    }));
    show("picture copied", submit(commands, fence, [&] {
        ImageCopy copy{0, 0, 0, 1, 0, 0, 1, 0, 0, 0, kSize, kSize, 1};
        call("vkCmdCopyImageToBuffer", commands, image2, 6u, b, 1u, &copy);
    }));
    show("mapped", call("vkMapMemory", g_device, memory[1], uint64_t{0}, kAll, 0u, &p));
    seen = static_cast<const uint8_t*>(p);
    pixel("center", at_pixel(32, 32));
    pixel("corner", at_pixel(0, 0));
    pixel("right of the scissor", at_pixel(37, 40));
    call("vkUnmapMemory", g_device, memory[1]);

    call("vkDestroyCommandPool", g_device, pool, nullptr);  // and its commands
    call("vkDestroyPipeline", g_device, pipeline, nullptr);
    call("vkDestroyPipeline", g_device, pipeline2, nullptr);
    call("vkDestroyDescriptorPool", g_device, set_pool, nullptr);
    call("vkDestroyPipelineLayout", g_device, layout2, nullptr);
    call("vkDestroyDescriptorSetLayout", g_device, set_layout, nullptr);
    call("vkDestroyFramebuffer", g_device, frame2, nullptr);
    call("vkDestroyFramebuffer", g_device, frame, nullptr);
    call("vkDestroyDevice", g_device, nullptr);  // with the rest still there
    call("vkDestroyInstance", instance, nullptr);
    std::puts("done");
}
