// Pictures' formats, and pixels from one layout to another. What Direct3D keeps is described with OpenGL's own words
// for pixels in memory, so there is one conversion for the way in and the way out.
#include "gl.hpp"

#include <math.h>
#include <string.h>

namespace gl {

namespace {

#define X(name) DXGI_FORMAT_##name
#define SAME(internal, base, f, format, type) {internal, base, X(f), X(f), X(f), format, type, 0}
const TextureFormat all[] = {
    SAME(GL_RGBA8, GL_RGBA, R8G8B8A8_UNORM, GL_RGBA, GL_UNSIGNED_BYTE),
    SAME(GL_RGB8, GL_RGB, R8G8B8A8_UNORM, GL_RGBA, GL_UNSIGNED_BYTE),
    SAME(GL_R8, GL_RED, R8_UNORM, GL_RED, GL_UNSIGNED_BYTE),
    SAME(GL_RG8, GL_RG, R8G8_UNORM, GL_RG, GL_UNSIGNED_BYTE),
    {GL_SRGB8_ALPHA8, GL_RGBA, X(R8G8B8A8_TYPELESS), X(R8G8B8A8_UNORM_SRGB), X(R8G8B8A8_UNORM), GL_RGBA, GL_UNSIGNED_BYTE, 0},
    {GL_SRGB8, GL_RGB, X(R8G8B8A8_TYPELESS), X(R8G8B8A8_UNORM_SRGB), X(R8G8B8A8_UNORM), GL_RGBA, GL_UNSIGNED_BYTE, 0},
    SAME(GL_R8_SNORM, GL_RED, R8_SNORM, GL_RED, GL_BYTE),
    SAME(GL_RG8_SNORM, GL_RG, R8G8_SNORM, GL_RG, GL_BYTE),
    SAME(GL_RGB8_SNORM, GL_RGB, R8G8B8A8_SNORM, GL_RGBA, GL_BYTE),
    SAME(GL_RGBA8_SNORM, GL_RGBA, R8G8B8A8_SNORM, GL_RGBA, GL_BYTE),
    SAME(GL_R16, GL_RED, R16_UNORM, GL_RED, GL_UNSIGNED_SHORT),
    SAME(GL_RG16, GL_RG, R16G16_UNORM, GL_RG, GL_UNSIGNED_SHORT),
    SAME(GL_RGB16, GL_RGB, R16G16B16A16_UNORM, GL_RGBA, GL_UNSIGNED_SHORT),
    SAME(GL_RGBA16, GL_RGBA, R16G16B16A16_UNORM, GL_RGBA, GL_UNSIGNED_SHORT),
    SAME(GL_R16_SNORM, GL_RED, R16_SNORM, GL_RED, GL_SHORT),
    SAME(GL_RG16_SNORM, GL_RG, R16G16_SNORM, GL_RG, GL_SHORT),
    SAME(GL_RGB16_SNORM, GL_RGB, R16G16B16A16_SNORM, GL_RGBA, GL_SHORT),
    SAME(GL_RGBA16_SNORM, GL_RGBA, R16G16B16A16_SNORM, GL_RGBA, GL_SHORT),
    SAME(GL_R16F, GL_RED, R16_FLOAT, GL_RED, GL_HALF_FLOAT),
    SAME(GL_RG16F, GL_RG, R16G16_FLOAT, GL_RG, GL_HALF_FLOAT),
    SAME(GL_RGB16F, GL_RGB, R16G16B16A16_FLOAT, GL_RGBA, GL_HALF_FLOAT),
    SAME(GL_RGBA16F, GL_RGBA, R16G16B16A16_FLOAT, GL_RGBA, GL_HALF_FLOAT),
    SAME(GL_R32F, GL_RED, R32_FLOAT, GL_RED, GL_FLOAT),
    SAME(GL_RG32F, GL_RG, R32G32_FLOAT, GL_RG, GL_FLOAT),
    SAME(GL_RGB32F, GL_RGB, R32G32B32A32_FLOAT, GL_RGBA, GL_FLOAT),
    SAME(GL_RGBA32F, GL_RGBA, R32G32B32A32_FLOAT, GL_RGBA, GL_FLOAT),
    SAME(GL_R11F_G11F_B10F, GL_RGB, R11G11B10_FLOAT, GL_RGB, GL_UNSIGNED_INT_10F_11F_11F_REV),
    {GL_RGB9_E5, GL_RGB, X(R9G9B9E5_SHAREDEXP), X(R9G9B9E5_SHAREDEXP), X(UNKNOWN), GL_RGB, GL_UNSIGNED_INT_5_9_9_9_REV, 0},
    SAME(GL_RGB10_A2, GL_RGBA, R10G10B10A2_UNORM, GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV),
    SAME(GL_RGB10_A2UI, GL_RGBA_INTEGER, R10G10B10A2_UINT, GL_RGBA_INTEGER, GL_UNSIGNED_INT_2_10_10_10_REV),
#define WHOLE(bits, suffix, kind, type)                                                          \
    SAME(GL_R##bits##suffix, GL_RED_INTEGER, R##bits##_##kind, GL_RED_INTEGER, type),            \
    SAME(GL_RG##bits##suffix, GL_RG_INTEGER, R##bits##G##bits##_##kind, GL_RG_INTEGER, type),    \
    SAME(GL_RGB##bits##suffix, GL_RGB_INTEGER, R##bits##G##bits##B##bits##A##bits##_##kind, GL_RGBA_INTEGER, type), \
    SAME(GL_RGBA##bits##suffix, GL_RGBA_INTEGER, R##bits##G##bits##B##bits##A##bits##_##kind, GL_RGBA_INTEGER, type)
    WHOLE(8, UI, UINT, GL_UNSIGNED_BYTE), WHOLE(8, I, SINT, GL_BYTE), WHOLE(16, UI, UINT, GL_UNSIGNED_SHORT), WHOLE(16, I, SINT, GL_SHORT),
    WHOLE(32, UI, UINT, GL_UNSIGNED_INT), WHOLE(32, I, SINT, GL_INT),
    // Old ones, spread over four parts as shaders are to see them.
    SAME(GL_LUMINANCE8, GL_LUMINANCE, R8G8B8A8_UNORM, GL_RGBA, GL_UNSIGNED_BYTE),
    SAME(GL_LUMINANCE8_ALPHA8, GL_LUMINANCE_ALPHA, R8G8B8A8_UNORM, GL_RGBA, GL_UNSIGNED_BYTE),
    SAME(GL_ALPHA8, GL_ALPHA, R8G8B8A8_UNORM, GL_RGBA, GL_UNSIGNED_BYTE),
    SAME(GL_INTENSITY8, GL_INTENSITY, R8G8B8A8_UNORM, GL_RGBA, GL_UNSIGNED_BYTE),
    {GL_DEPTH_COMPONENT16, GL_DEPTH_COMPONENT, X(R16_TYPELESS), X(R16_UNORM), X(D16_UNORM), GL_DEPTH_COMPONENT, GL_UNSIGNED_SHORT, 0},
    {GL_DEPTH_COMPONENT24, GL_DEPTH_COMPONENT, X(R24G8_TYPELESS), X(R24_UNORM_X8_TYPELESS), X(D24_UNORM_S8_UINT), GL_DEPTH_STENCIL, DEPTH_LOW, 0},
    {GL_DEPTH_COMPONENT32F, GL_DEPTH_COMPONENT, X(R32_TYPELESS), X(R32_FLOAT), X(D32_FLOAT), GL_DEPTH_COMPONENT, GL_FLOAT, 0},
    {GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL, X(R24G8_TYPELESS), X(R24_UNORM_X8_TYPELESS), X(D24_UNORM_S8_UINT), GL_DEPTH_STENCIL, DEPTH_LOW, 0},
    {GL_DEPTH32F_STENCIL8, GL_DEPTH_STENCIL, X(R32G8X24_TYPELESS), X(R32_FLOAT_X8X24_TYPELESS), X(D32_FLOAT_S8X24_UINT), GL_DEPTH_STENCIL, GL_FLOAT_32_UNSIGNED_INT_24_8_REV, 0},
#define BLOCKS(internal, base, f, bytes) {internal, base, X(f), X(f), X(UNKNOWN), 0, 0, bytes}
    BLOCKS(GL_COMPRESSED_RGB_S3TC_DXT1_EXT, GL_RGB, BC1_UNORM, 8), BLOCKS(GL_COMPRESSED_RGBA_S3TC_DXT1_EXT, GL_RGBA, BC1_UNORM, 8),
    BLOCKS(GL_COMPRESSED_RGBA_S3TC_DXT3_EXT, GL_RGBA, BC2_UNORM, 16), BLOCKS(GL_COMPRESSED_RGBA_S3TC_DXT5_EXT, GL_RGBA, BC3_UNORM, 16),
    BLOCKS(GL_COMPRESSED_SRGB_S3TC_DXT1_EXT, GL_RGB, BC1_UNORM_SRGB, 8), BLOCKS(GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT1_EXT, GL_RGBA, BC1_UNORM_SRGB, 8),
    BLOCKS(GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT3_EXT, GL_RGBA, BC2_UNORM_SRGB, 16), BLOCKS(GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT, GL_RGBA, BC3_UNORM_SRGB, 16),
    BLOCKS(GL_COMPRESSED_RED_RGTC1, GL_RED, BC4_UNORM, 8), BLOCKS(GL_COMPRESSED_SIGNED_RED_RGTC1, GL_RED, BC4_SNORM, 8),
    BLOCKS(GL_COMPRESSED_RG_RGTC2, GL_RG, BC5_UNORM, 16), BLOCKS(GL_COMPRESSED_SIGNED_RG_RGTC2, GL_RG, BC5_SNORM, 16),
    BLOCKS(GL_COMPRESSED_RGBA_BPTC_UNORM, GL_RGBA, BC7_UNORM, 16), BLOCKS(GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM, GL_RGBA, BC7_UNORM_SRGB, 16),
    BLOCKS(GL_COMPRESSED_RGB_BPTC_SIGNED_FLOAT, GL_RGB, BC6H_SF16, 16), BLOCKS(GL_COMPRESSED_RGB_BPTC_UNSIGNED_FLOAT, GL_RGB, BC6H_UF16, 16),
#undef BLOCKS
#undef WHOLE
};
#undef SAME
#undef X

struct Packed { GLenum type; int bytes, bits[4]; bool low_first; };
const Packed packed[] = {
    {GL_UNSIGNED_BYTE_3_3_2, 1, {3, 3, 2, 0}, false},      {GL_UNSIGNED_BYTE_2_3_3_REV, 1, {3, 3, 2, 0}, true},
    {GL_UNSIGNED_SHORT_5_6_5, 2, {5, 6, 5, 0}, false},     {GL_UNSIGNED_SHORT_5_6_5_REV, 2, {5, 6, 5, 0}, true},
    {GL_UNSIGNED_SHORT_4_4_4_4, 2, {4, 4, 4, 4}, false},   {GL_UNSIGNED_SHORT_4_4_4_4_REV, 2, {4, 4, 4, 4}, true},
    {GL_UNSIGNED_SHORT_5_5_5_1, 2, {5, 5, 5, 1}, false},   {GL_UNSIGNED_SHORT_1_5_5_5_REV, 2, {5, 5, 5, 1}, true},
    {GL_UNSIGNED_INT_8_8_8_8, 4, {8, 8, 8, 8}, false},     {GL_UNSIGNED_INT_8_8_8_8_REV, 4, {8, 8, 8, 8}, true},
    {GL_UNSIGNED_INT_10_10_10_2, 4, {10, 10, 10, 2}, false}, {GL_UNSIGNED_INT_2_10_10_10_REV, 4, {10, 10, 10, 2}, true}};
const Packed* packing(GLenum type) {
    for (auto& p : packed) if (p.type == type) return &p;
    return nullptr;
}

struct Parts { int n; bool whole; signed char at[4]; };  // where red, green, blue, alpha (or depth, stencil) lie; -1: not there
bool parts_of(GLenum format, Parts& p) {
    switch (format) {
    case GL_RED: case GL_DEPTH_COMPONENT: case GL_LUMINANCE: case GL_INTENSITY: p = {1, false, {0, -1, -1, -1}}; return true;
    case GL_GREEN: p = {1, false, {-1, 0, -1, -1}}; return true;
    case GL_BLUE: p = {1, false, {-1, -1, 0, -1}}; return true;
    case GL_ALPHA: p = {1, false, {-1, -1, -1, 0}}; return true;
    case GL_LUMINANCE_ALPHA: p = {2, false, {0, -1, -1, 1}}; return true;
    case GL_RG: case GL_DEPTH_STENCIL: p = {2, false, {0, 1, -1, -1}}; return true;
    case GL_RGB: p = {3, false, {0, 1, 2, -1}}; return true;
    case GL_BGR: p = {3, false, {2, 1, 0, -1}}; return true;
    case GL_RGBA: p = {4, false, {0, 1, 2, 3}}; return true;
    case GL_BGRA: p = {4, false, {2, 1, 0, 3}}; return true;
    case GL_RED_INTEGER: case GL_STENCIL_INDEX: p = {1, true, {0, -1, -1, -1}}; return true;
    case GL_RG_INTEGER: p = {2, true, {0, 1, -1, -1}}; return true;
    case GL_RGB_INTEGER: p = {3, true, {0, 1, 2, -1}}; return true;
    case GL_BGR_INTEGER: p = {3, true, {2, 1, 0, -1}}; return true;
    case GL_RGBA_INTEGER: p = {4, true, {0, 1, 2, 3}}; return true;
    case GL_BGRA_INTEGER: p = {4, true, {2, 1, 0, 3}}; return true;
    }
    return false;
}

template <typename T> T get(const u_char* p) { T v; memcpy(&v, p, sizeof v); return v; }
template <typename T> void put(u_char* p, T v) { memcpy(p, &v, sizeof v); }

// A float of few bits without a sign: 5 for the exponent.
float small(u_int v, int bits) {
    const int e = v >> bits & 31, m = v & ((1 << bits) - 1);
    return e == 31 ? m ? NAN : INFINITY : e ? ldexpf(float(m + (1 << bits)), e - 15 - bits) : ldexpf(float(m), -14 - bits);
}
u_int to_small(float v, int bits) {
    if (!(v > 0)) return v != v ? 31u << bits | 1 : 0;
    int e;
    const float m = frexpf(v, &e);  // m in [0.5, 1)
    if (isinf(v) || e > 16) return isinf(v) ? 31u << bits : (31u << bits) - 1;
    if (e < -13) return u_int(ldexpf(v, 14 + bits) + 0.5f);
    const u_int r = u_int(e + 14) << bits, k = u_int(ldexpf(m, bits + 1) + 0.5f) - (1u << bits);
    return r + k;  // rounding up may carry into the exponent, which is right
}

struct Value { float f[4]; int i[4]; };

void load(const Parts& p, GLenum type, const u_char* from, Value& v) {
    float f[4] = {0, 0, 0, 1};
    int i[4] = {0, 0, 0, 1};
    if (const Packed* k = packing(type)) {
        const u_int all = k->bytes == 1 ? *from : k->bytes == 2 ? get<u_short>(from) : get<u_int>(from);
        for (int c = 0, at = k->low_first ? 0 : k->bytes * 8; c < 4 && k->bits[c]; ++c) {
            if (!k->low_first) at -= k->bits[c];
            const u_int most = (1u << k->bits[c]) - 1, x = all >> at & most;
            f[c] = float(x) / float(most), i[c] = int(x);
            if (k->low_first) at += k->bits[c];
        }
    } else switch (type) {
        case GL_UNSIGNED_INT_10F_11F_11F_REV: {
            const u_int x = get<u_int>(from);
            f[0] = small(x & 2047, 6), f[1] = small(x >> 11 & 2047, 6), f[2] = small(x >> 22, 5);
            break;
        }
        case GL_UNSIGNED_INT_5_9_9_9_REV: {
            const u_int x = get<u_int>(from);
            for (int c = 0; c < 3; ++c) f[c] = ldexpf(float(x >> 9 * c & 511), int(x >> 27) - 24);
            break;
        }
        case GL_UNSIGNED_INT_24_8: f[0] = float((get<u_int>(from) >> 8) / 16777215.), i[1] = *from; break;
        case DEPTH_LOW: f[0] = float((get<u_int>(from) & 0xFFFFFF) / 16777215.), i[1] = from[3]; break;
        case GL_FLOAT_32_UNSIGNED_INT_24_8_REV: f[0] = get<float>(from), i[1] = from[4]; break;
        default:
            for (int c = 0; c < p.n; ++c) switch (type) {
                case GL_UNSIGNED_BYTE: i[c] = from[c], f[c] = float(i[c]) / 255; break;
                case GL_BYTE: i[c] = static_cast<signed char>(from[c]), f[c] = std::max(float(i[c]) / 127, -1.f); break;
                case GL_UNSIGNED_SHORT: i[c] = get<u_short>(from + c * 2), f[c] = float(i[c]) / 65535; break;
                case GL_SHORT: i[c] = get<short>(from + c * 2), f[c] = std::max(float(i[c]) / 32767, -1.f); break;
                case GL_UNSIGNED_INT: i[c] = get<int>(from + c * 4), f[c] = float(u_int(i[c]) / 4294967295.); break;
                case GL_INT: i[c] = get<int>(from + c * 4), f[c] = float(std::max(i[c] / 2147483647., -1.)); break;
                case GL_HALF_FLOAT: f[c] = half(get<u_short>(from + c * 2)); break;
                default: f[c] = get<float>(from + c * 4);
                }
        }
    for (int c = 0; c < 4; ++c) {
        const int at = p.at[c];
        v.f[c] = at >= 0 ? f[at] : c == 3, v.i[c] = at >= 0 ? i[at] : c == 3;
    }
}

int nearest(float v, float most) { return int(lrintf((v != v ? 0 : v) * most)); }

void store(const Parts& p, GLenum type, u_char* to, const Value& v) {
    float f[4] = {};
    int i[4] = {};
    for (int c = 0; c < 4; ++c) if (p.at[c] >= 0) f[p.at[c]] = v.f[c], i[p.at[c]] = v.i[c];
    if (const Packed* k = packing(type)) {
        u_int all = 0;
        for (int c = 0, at = k->low_first ? 0 : k->bytes * 8; c < 4 && k->bits[c]; ++c) {
            if (!k->low_first) at -= k->bits[c];
            const u_int most = (1u << k->bits[c]) - 1;
            all |= (p.whole ? std::min(u_int(i[c]), most) : u_int(nearest(std::clamp(f[c], 0.f, 1.f), float(most)))) << at;
            if (k->low_first) at += k->bits[c];
        }
        return k->bytes == 1 ? put(to, u_char(all)) : k->bytes == 2 ? put(to, u_short(all)) : put(to, all);
    }
    switch (type) {
    case GL_UNSIGNED_INT_10F_11F_11F_REV: return put(to, to_small(f[0], 6) | to_small(f[1], 6) << 11 | to_small(f[2], 5) << 22);
    case GL_UNSIGNED_INT_5_9_9_9_REV: {
        const float most = std::clamp(std::max({f[0], f[1], f[2]}), 0.f, 65408.f);
        int e = 0;
        frexpf(most, &e);
        e = most > 0 ? std::max(e, -15) : -15;
        if (most > 0 && ldexpf(most, 9 - e) + 0.5f >= 512) ++e;
        u_int all = u_int(e + 15) << 27;
        for (int c = 0; c < 3; ++c) all |= std::min(511u, u_int(ldexpf(std::clamp(f[c], 0.f, 65408.f), 9 - e) + 0.5f)) << 9 * c;
        return put(to, all);
    }
    case GL_UNSIGNED_INT_24_8: return put(to, u_int(lrint(std::clamp(double(f[0]), 0., 1.) * 16777215)) << 8 | u_int(i[1] & 255));
    case DEPTH_LOW: return put(to, u_int(lrint(std::clamp(double(f[0]), 0., 1.) * 16777215)) | u_int(i[1] & 255) << 24);
    case GL_FLOAT_32_UNSIGNED_INT_24_8_REV: return put(to, f[0]), put(to + 4, u_int(i[1] & 255));
    }
    for (int c = 0; c < p.n; ++c) {
        const float x = f[c], one = std::clamp(x, 0.f, 1.f), both = std::clamp(x, -1.f, 1.f);
        switch (type) {
        case GL_UNSIGNED_BYTE: to[c] = u_char(p.whole ? std::clamp(i[c], 0, 255) : nearest(one, 255)); break;
        case GL_BYTE: to[c] = u_char(p.whole ? std::clamp(i[c], -128, 127) : nearest(both, 127)); break;
        case GL_UNSIGNED_SHORT: put(to + c * 2, u_short(p.whole ? std::clamp(i[c], 0, 65535) : nearest(one, 65535))); break;
        case GL_SHORT: put(to + c * 2, short(p.whole ? std::clamp(i[c], -32768, 32767) : nearest(both, 32767))); break;
        case GL_UNSIGNED_INT: put(to + c * 4, p.whole ? u_int(i[c]) : u_int(std::min(double(one) * 4294967295., 4294967295.))); break;
        case GL_INT: put(to + c * 4, p.whole ? i[c] : int(double(both) * 2147483647.)); break;
        case GL_HALF_FLOAT: {
            const u_int m = to_small(fabsf(x), 10);
            put(to + c * 2, u_short(m | (signbit(x) ? 0x8000 : 0)));
            break;
        }
        default: put(to + c * 4, p.whole ? float(i[c]) : x);
        }
    }
}

}  // namespace

float half(u_short h) { return h & 0x8000 ? -small(h & 0x7FFF, 10) : small(h, 10); }

const TextureFormat* texture_format(GLenum internal, GLenum type) {
    switch (internal) {
    case 4: case GL_RGBA: case GL_RGBA2: case GL_RGBA4: case GL_RGB5_A1: case GL_BGRA: case GL_COMPRESSED_RGBA: internal = GL_RGBA8; break;
    case 3: case GL_RGB: case GL_R3_G3_B2: case GL_RGB4: case GL_RGB5: case GL_RGB565: case GL_BGR: case GL_COMPRESSED_RGB: internal = GL_RGB8; break;
    case GL_RED: case GL_COMPRESSED_RED: internal = type == GL_FLOAT ? GL_R32F : GL_R8; break;
    case GL_RG: case GL_COMPRESSED_RG: internal = type == GL_FLOAT ? GL_RG32F : GL_RG8; break;
    case GL_RGB10: internal = GL_RGB10_A2; break;
    case GL_RGB12: internal = GL_RGB16; break;
    case GL_RGBA12: internal = GL_RGBA16; break;
    case GL_SRGB: case GL_COMPRESSED_SRGB: internal = GL_SRGB8; break;
    case GL_SRGB_ALPHA: case GL_COMPRESSED_SRGB_ALPHA: internal = GL_SRGB8_ALPHA8; break;
    case 1: case GL_LUMINANCE: case GL_LUMINANCE4: case GL_LUMINANCE12: case GL_LUMINANCE16: case GL_COMPRESSED_LUMINANCE: internal = GL_LUMINANCE8; break;
    case 2: case GL_LUMINANCE_ALPHA: case GL_LUMINANCE4_ALPHA4: case GL_LUMINANCE6_ALPHA2: case GL_LUMINANCE12_ALPHA4: case GL_LUMINANCE12_ALPHA12: case GL_LUMINANCE16_ALPHA16:
    case GL_COMPRESSED_LUMINANCE_ALPHA: internal = GL_LUMINANCE8_ALPHA8; break;
    case GL_ALPHA: case GL_ALPHA4: case GL_ALPHA12: case GL_ALPHA16: case GL_COMPRESSED_ALPHA: internal = GL_ALPHA8; break;
    case GL_INTENSITY: case GL_INTENSITY4: case GL_INTENSITY12: case GL_INTENSITY16: case GL_COMPRESSED_INTENSITY: internal = GL_INTENSITY8; break;
    case GL_DEPTH_COMPONENT: internal = type == GL_FLOAT ? GL_DEPTH_COMPONENT32F : GL_DEPTH_COMPONENT24; break;
    case GL_DEPTH_COMPONENT32: internal = GL_DEPTH_COMPONENT32F; break;
    case GL_DEPTH_STENCIL: case GL_STENCIL_INDEX: case GL_STENCIL_INDEX8: internal = GL_DEPTH24_STENCIL8; break;
    }
    for (auto& f : all) if (f.internal == internal) return &f;
    return nullptr;
}

int pixel_bytes(GLenum format, GLenum type) {
    Parts p;
    if (!parts_of(format, p)) return 0;
    if (const Packed* k = packing(type)) return p.n == (k->bits[3] ? 4 : 3) ? k->bytes : 0;
    switch (type) {
    case GL_BYTE: case GL_UNSIGNED_BYTE: return p.n;
    case GL_SHORT: case GL_UNSIGNED_SHORT: case GL_HALF_FLOAT: return p.n * 2;
    case GL_INT: case GL_UNSIGNED_INT: case GL_FLOAT: return p.n * 4;
    case GL_UNSIGNED_INT_10F_11F_11F_REV: case GL_UNSIGNED_INT_5_9_9_9_REV: return p.n == 3 ? 4 : 0;
    case GL_UNSIGNED_INT_24_8: case DEPTH_LOW: return format == GL_DEPTH_STENCIL ? 4 : 0;
    case GL_FLOAT_32_UNSIGNED_INT_24_8_REV: return format == GL_DEPTH_STENCIL ? 8 : 0;
    }
    return 0;
}

void convert(Pixels a, const u_char* from, Pixels b, u_char* to, int n, GLenum base) {
    // Turned round, 8_8_8_8_REV is what bytes in their order are here.
    if (a.type == GL_UNSIGNED_INT_8_8_8_8_REV) a.type = GL_UNSIGNED_BYTE;
    if (b.type == GL_UNSIGNED_INT_8_8_8_8_REV) b.type = GL_UNSIGNED_BYTE;
    const int step = pixel_bytes(a.format, a.type), next = pixel_bytes(b.format, b.type);
    const bool as_it_is = base == GL_RGBA || base == b.format || base == GL_DEPTH_COMPONENT;
    if (a.format == b.format && a.type == b.type && as_it_is) return void(memcpy(to, from, size_t(n) * step));
    if (a.type == GL_UNSIGNED_BYTE && b.type == GL_UNSIGNED_BYTE && (base == GL_RGBA || base == GL_RGB)) {
        const bool turned = a.format == GL_BGRA || a.format == GL_BGR;
        if (b.format == GL_RGBA && (turned || a.format == GL_RGBA || a.format == GL_RGB)) {
            const int r = turned ? 2 : 0, alpha = step == 4 && base == GL_RGBA ? 0 : 255;
            for (int i = 0; i < n; ++i, from += step, to += 4) to[0] = from[r], to[1] = from[1], to[2] = from[2 - r], to[3] = u_char(alpha | (step == 4 ? from[3] : 0));
            return;
        }
    }
    Parts p, q;
    if (!parts_of(a.format, p) || !parts_of(b.format, q)) return;
    Value v;
    for (int i = 0; i < n; ++i, from += step, to += next) {
        load(p, a.type, from, v);
        if (a.format == GL_STENCIL_INDEX) v.i[1] = v.i[0];
        if (b.format == GL_STENCIL_INDEX) v.i[0] = v.i[1];
        if (a.format == GL_LUMINANCE || a.format == GL_LUMINANCE_ALPHA) v.f[1] = v.f[2] = v.f[0];
        switch (base) {
        case GL_RGB: case GL_RGB_INTEGER: v.f[3] = 1, v.i[3] = 1; break;
        case GL_LUMINANCE: v.f[1] = v.f[2] = v.f[0], v.f[3] = 1; break;
        case GL_LUMINANCE_ALPHA: v.f[1] = v.f[2] = v.f[0]; break;
        case GL_ALPHA: v.f[0] = v.f[1] = v.f[2] = 0; break;
        case GL_INTENSITY: v.f[1] = v.f[2] = v.f[3] = v.f[0]; break;
        }
        store(q, b.type, to, v);
    }
}

}  // namespace gl
