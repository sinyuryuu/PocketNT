// Direct3D 9's shaders (models 1.1 to 3.0) as the bytecode of Direct3D 11, which the Vulkan process translates further
// (gpu/dxbc.hpp). What Direct3D 9 has as states but Direct3D 11 as a part of its shaders comes in with the key.
#pragma once
#include <cstdint>
#include <map>
#include <vector>

namespace sm9 {

using u8 = uint8_t;
using u32 = uint32_t;

enum Usage : u8 { Position, BlendWeight, BlendIndices, Normal, PointSize, TexCoord, Tangent, Binormal, TessFactor, PositionT, Color, Fog, Depth, Sample };

// The register that takes a value from the vertices to the pixels. 0 is the position; what programs seldom use gets its register
// when it first occurs.
enum : u32 { kColor = 1, kTexCoord = 3, kFog = 19, kSize = 20, kOther = 21, kClip = 29, kNoLink = 32 };
u32 link(u32 usage, u32 index);

// The constant buffers of both stages: 0 has c0 and on, 1 what follows here, in registers.
enum : u32 {
    kInts = 0, kBools = 16, kOwn = 20,
    kPlanes = kOwn, kWindow = kOwn + 6, kPoint = kOwn + 7,              // vertices: clip planes; what takes window coordinates to clip space; point sizes
    kFogColor = kOwn, kFogValues = kOwn + 1, kBump = kOwn + 2,          // pixels: start, end, density, alpha to compare with; two for each stage
    kOwnEnd = kBump + 16,
};

struct Input { u8 usage, index, reg; };
struct Shader {
    std::vector<u32> code;
    bool pixel = false;
    u32 version = 0;                       // 0x101 to 0x300
    std::vector<Input> inputs;             // of a vertex shader
    u32 reads = 0, writes = 0;             // registers between the stages, one bit each
    u32 samplers = 0;
    std::map<u32, std::vector<float>> constants;   // defined in the shader
    std::map<u32, std::vector<int>> ints;
    std::map<u32, bool> bools;
    u32 floats = 0;                        // how many of c0 and on it reads
    bool relative = false;                 // it reads them by a number of its own: then the defined ones have to be in the buffer
    u32 targets = 0;
};
// False: not a shader we know.
bool scan(const u32* code, u32 words, Shader& s);

enum InputKind : u8 { AsIs, Bgra, Unsigned, Signed };
struct VertexKey {
    u32 want = 0;                          // registers the pixel shader reads
    u32 planes = 0;
    u8 kinds[16] = {};                     // InputKind, by register
    bool operator<(const VertexKey& o) const {
        if (want != o.want) return want < o.want;
        if (planes != o.planes) return planes < o.planes;
        return __builtin_memcmp(kinds, o.kinds, sizeof kinds) < 0;
    }
};
enum FogKind : u8 { NoFog, VertexFog, Exp, Exp2, Linear };
struct PixelKey {
    u8 fog = NoFog, compare = 0;           // compare: 0, or how the alpha is tested, as Direct3D numbers it
    bool fog_w = false, flat = false, sprites = false;
    u8 projected = 0;                      // textures of models up to 1.3 whose coordinates are divided
    u32 dims = 0;                          // for models 1.x, two bits a texture: 0 2D, 1 cube, 2 volume
    bool operator<(const PixelKey& o) const { return __builtin_memcmp(this, &o, sizeof o) < 0; }
};
std::vector<u32> vertex(const Shader& s, const VertexKey& k);
std::vector<u32> pixel(const Shader& s, const PixelKey& k);
// For vertices that are in window coordinates already. Which of the registers between the stages come in, by their number there.
struct Passed { u8 reg, to, kind; };
std::vector<u32> transformed(const std::vector<Passed>& in, u32 want);
// Points as squares: a geometry shader. `sized`: the vertex shader says how large they are.
std::vector<u32> points(u32 want, bool sprites, bool sized, u32 planes);
// To copy a part of a picture: the corners, and a pixel of the texture.
std::vector<u32> copy_vertex();
std::vector<u32> copy_pixel();

}  // namespace sm9
