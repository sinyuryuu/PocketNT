#include "bptc.hpp"

#include <bit>
#include <cstring>
#include <utility>

#if defined(__aarch64__) && defined(__ARM_NEON) && (!defined(__BYTE_ORDER__) || __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
#define PNT_ARM64_NEON 1
#include <arm_neon.h>
#endif

namespace bptc {
namespace {

// Which half each texel belongs to, texel 0 in the lowest bit.
constexpr uint16_t kTwo[64] = {
    0xCCCC, 0x8888, 0xEEEE, 0xECC8, 0xC880, 0xFEEC, 0xFEC8, 0xEC80, 0xC800, 0xFFEC, 0xFE80, 0xE800, 0xFFE8, 0xFF00, 0xFFF0, 0xF000,
    0xF710, 0x008E, 0x7100, 0x08CE, 0x008C, 0x7310, 0x3100, 0x8CCE, 0x088C, 0x3110, 0x6666, 0x366C, 0x17E8, 0x0FF0, 0x718E, 0x399C,
    0xAAAA, 0xF0F0, 0x5A5A, 0x33CC, 0x3C3C, 0x55AA, 0x9696, 0xA55A, 0x73CE, 0x13C8, 0x324C, 0x3BDC, 0x6996, 0xC33C, 0x9966, 0x0660,
    0x0272, 0x04E4, 0x4E40, 0x2720, 0xC936, 0x936C, 0x39C6, 0x639C, 0x9336, 0x9CC6, 0x817E, 0xE718, 0xCCF0, 0x0FCC, 0x7744, 0xEE22};
// The same for three parts, two bits each.
constexpr uint32_t kThree[64] = {
    0xAA685050, 0x6A5A5040, 0x5A5A4200, 0x5450A0A8, 0xA5A50000, 0xA0A05050, 0x5555A0A0, 0x5A5A5050, 0xAA550000, 0xAA555500, 0xAAAA5500,
    0x90909090, 0x94949494, 0xA4A4A4A4, 0xA9A59450, 0x2A0A4250, 0xA5945040, 0x0A425054, 0xA5A5A500, 0x55A0A0A0, 0xA8A85454, 0x6A6A4040,
    0xA4A45000, 0x1A1A0500, 0x0050A4A4, 0xAAA59090, 0x14696914, 0x69691400, 0xA08585A0, 0xAA821414, 0x50A4A450, 0x6A5A0200, 0xA9A58000,
    0x5090A0A8, 0xA8A09050, 0x24242424, 0x00AA5500, 0x24924924, 0x24499224, 0x50A50A50, 0x500AA550, 0xAAAA4444, 0x66660000, 0xA5A0A5A0,
    0x50A050A0, 0x69286928, 0x44AAAA44, 0x66666600, 0xAA444444, 0x54A854A8, 0x95809580, 0x96969600, 0xA85454A8, 0x80959580, 0xAA141414,
    0x96960000, 0xAAAA1414, 0xA05050A0, 0xA0A5A5A0, 0x96000000, 0x40804080, 0xA9A8A9A8, 0xAAAAAA44, 0x2A4A5254};
// The texels whose index has a bit less: of the second of two parts, of the second and third of three.
constexpr uint8_t kAnchor2[64] = {15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 2,  8,  2, 2, 8,
                                  8,  15, 2,  8,  2,  2,  8,  8,  2,  2,  15, 15, 6,  8,  2,  8,  15, 15, 2, 8, 2, 2,
                                  2,  15, 15, 6,  6,  2,  6,  8,  15, 15, 2,  2,  15, 15, 15, 15, 15, 2,  2, 15};
constexpr uint8_t kAnchor3a[64] = {3, 3, 15, 15, 8, 3, 15, 15, 8,  8, 6, 6,  6,  5,  3, 3,  3, 3,  8, 15, 3, 3,
                                   6, 10, 5, 8,  8, 6, 8,  5,  15, 15, 8, 15, 3, 5,  6, 10, 8, 15, 15, 3, 15, 5,
                                   15, 15, 15, 15, 3, 15, 5, 5, 5,  8, 5, 10, 5, 10, 8, 13, 15, 12, 3, 3};
constexpr uint8_t kAnchor3b[64] = {15, 8, 8, 3,  15, 15, 3,  8, 15, 15, 15, 15, 15, 15, 15, 8,  15, 8, 15, 3, 15, 8,
                                   15, 8, 3, 15, 6,  10, 15, 15, 10, 8, 15, 3,  15, 10, 10, 8,  9,  10, 6, 15, 8, 15,
                                   3,  6, 6, 8,  15, 3,  15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 3,  15, 15, 8};
constexpr uint8_t kWeight2[16] = {0, 21, 43, 64};
constexpr uint8_t kWeight3[16] = {0, 9, 18, 27, 37, 46, 55, 64};
constexpr uint8_t kWeight4[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};

struct AnchorPair {
    uint8_t lo[64], hi[64];
};
consteval AnchorPair make_sorted_anchors3() {
    AnchorPair r{};
    for (int i = 0; i < 64; ++i) {
        uint8_t a = kAnchor3a[i], b = kAnchor3b[i];
        r.lo[i] = a < b ? a : b;
        r.hi[i] = a < b ? b : a;
    }
    return r;
}
constexpr AnchorPair kAnchor3Sorted = make_sorted_anchors3();

inline uint64_t read_le64(const uint8_t* p) {
    if constexpr (std::endian::native == std::endian::little) {
        uint64_t v;
        std::memcpy(&v, p, 8);
        return v;
    } else {
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i) v |= uint64_t(p[i]) << (8 * i);
        return v;
    }
}

inline uint64_t bitrev64(uint64_t x) {
#if defined(__clang__)
    return __builtin_bitreverse64(x);
#else
    x = ((x >> 1) & 0x5555555555555555ULL) | ((x & 0x5555555555555555ULL) << 1);
    x = ((x >> 2) & 0x3333333333333333ULL) | ((x & 0x3333333333333333ULL) << 2);
    x = ((x >> 4) & 0x0F0F0F0F0F0F0F0FULL) | ((x & 0x0F0F0F0F0F0F0F0FULL) << 4);
#if defined(__GNUC__)
    return __builtin_bswap64(x);
#else
    x = ((x >> 8) & 0x00FF00FF00FF00FFULL) | ((x & 0x00FF00FF00FF00FFULL) << 8);
    x = ((x >> 16) & 0x0000FFFF0000FFFFULL) | ((x & 0x0000FFFF0000FFFFULL) << 16);
    return (x >> 32) | (x << 32);
#endif
#endif
}

template <int At, int Len>
inline uint64_t bit_at(uint64_t lo, uint64_t hi) {
    if constexpr (Len <= 0) {
        return 0;
    } else if constexpr (At + Len <= 64) {
        constexpr uint64_t kMask = Len == 64 ? ~0ULL : ((1ULL << Len) - 1ULL);
        return (lo >> At) & kMask;
    } else if constexpr (At >= 64) {
        constexpr uint64_t kMask = Len == 64 ? ~0ULL : ((1ULL << Len) - 1ULL);
        return (hi >> (At - 64)) & kMask;
    } else {
        return ((lo >> At) | (hi << (64 - At))) & ((1ULL << Len) - 1ULL);
    }
}

// Inserts a 0-bit at bit position `pos`, shifting higher bits up by 1.
inline uint64_t insert_zero_bit(uint64_t v, int pos) {
    const uint64_t lo_mask = (1ULL << pos) - 1ULL;
    return (v & lo_mask) | ((v & ~lo_mask) << 1);
}

// Reads 16 texel indices from compile-time bit offset `At` with anchor MSB=0 bits inserted into uniform width.
template <int At, int IdxBits, int Parts>
inline uint64_t read_indices_fixed(uint64_t lo, uint64_t hi, int shape) {
    if constexpr (IdxBits <= 0) {
        (void)lo;
        (void)hi;
        (void)shape;
        return 0;
    } else {
        constexpr int kRawBits = 16 * IdxBits - Parts;
        constexpr uint64_t kMask0 = (1ULL << (IdxBits - 1)) - 1ULL;
        uint64_t v = bit_at<At, kRawBits>(lo, hi);
        v = (v & kMask0) | ((v & ~kMask0) << 1);  // texel 0 is always anchor
        if constexpr (Parts == 2) {
            v = insert_zero_bit(v, (kAnchor2[shape] + 1) * IdxBits - 1);
        } else if constexpr (Parts == 3) {
            v = insert_zero_bit(v, (kAnchor3Sorted.lo[shape] + 1) * IdxBits - 1);
            v = insert_zero_bit(v, (kAnchor3Sorted.hi[shape] + 1) * IdxBits - 1);
        }
        return v;
    }
}

#if !defined(PNT_ARM64_NEON)
inline uint64_t read_le48(const uint8_t* p) {
    uint64_t v = 0;
    for (int i = 0; i < 6; ++i) v |= uint64_t(p[i]) << (8 * i);
    return v;
}
inline const uint8_t* weights(int bits) { return bits == 2 ? kWeight2 : bits == 3 ? kWeight3 : kWeight4; }
inline int part_of(int parts, int shape, int texel) {
    return parts == 2 ? (kTwo[shape] >> texel & 1) : parts == 3 ? (kThree[shape] >> (2 * texel) & 3) : 0;
}
#endif

struct Mode7 {
    uint8_t parts, shape, rotation, selector, color, alpha, own_p, shared_p, index, index2;
};
constexpr Mode7 kModes7[8] = {{3, 4, 0, 0, 4, 0, 1, 0, 3, 0}, {2, 6, 0, 0, 6, 0, 0, 1, 3, 0}, {3, 6, 0, 0, 5, 0, 0, 0, 2, 0}, {2, 6, 0, 0, 7, 0, 1, 0, 2, 0},
                              {1, 0, 2, 1, 5, 6, 0, 0, 2, 3}, {1, 0, 2, 0, 7, 8, 0, 0, 2, 2}, {1, 0, 0, 0, 7, 7, 1, 0, 4, 0}, {2, 6, 0, 0, 5, 5, 1, 0, 2, 0}};

#if defined(PNT_ARM64_NEON)
inline uint32_t read_le32(const uint8_t* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

inline uint8x16_t unpack_2bit_16_vec(uint8x16_t raw_s0) {
    static constexpr uint8_t kByteIdx[16] = {0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3};
    static constexpr int8_t kShifts[16] = {0, -2, -4, -6, 0, -2, -4, -6, 0, -2, -4, -6, 0, -2, -4, -6};
    const uint8x16_t rep = vqtbl1q_u8(raw_s0, vld1q_u8(kByteIdx));
    return vandq_u8(vshlq_u8(rep, vld1q_s8(kShifts)), vdupq_n_u8(3));
}

inline uint8x16_t unpack_2bit_16(uint32_t packed) {
    return unpack_2bit_16_vec(vreinterpretq_u8_u32(vdupq_n_u32(packed)));
}

template <int ByteOffset = 0>
inline uint8x16_t unpack_3bit_16_vec(uint8x16_t raw) {
    static constexpr uint8_t kLoIdx[16] = {
        ByteOffset + 0, ByteOffset + 1, ByteOffset + 0, ByteOffset + 1,
        ByteOffset + 0, ByteOffset + 1, ByteOffset + 1, ByteOffset + 2,
        ByteOffset + 1, ByteOffset + 2, ByteOffset + 1, ByteOffset + 2,
        ByteOffset + 2, ByteOffset + 3, ByteOffset + 2, ByteOffset + 3};
    static constexpr uint8_t kHiIdx[16] = {
        ByteOffset + 3, ByteOffset + 4, ByteOffset + 3, ByteOffset + 4,
        ByteOffset + 3, ByteOffset + 4, ByteOffset + 4, ByteOffset + 5,
        ByteOffset + 4, ByteOffset + 5, ByteOffset + 4, ByteOffset + 5,
        ByteOffset + 5, (ByteOffset + 6 < 16 ? ByteOffset + 6 : 0xFF),
        ByteOffset + 5, (ByteOffset + 6 < 16 ? ByteOffset + 6 : 0xFF)};
    static constexpr int16_t kShift[8] = {0, -3, -6, -1, -4, -7, -2, -5};
    const uint16x8_t lo = vreinterpretq_u16_u8(vqtbl1q_u8(raw, vld1q_u8(kLoIdx)));
    const uint16x8_t hi = vreinterpretq_u16_u8(vqtbl1q_u8(raw, vld1q_u8(kHiIdx)));
    const int16x8_t sh = vld1q_s16(kShift);
    const uint8x16_t out = vuzp1q_u8(vreinterpretq_u8_u16(vshlq_u16(lo, sh)),
                                     vreinterpretq_u8_u16(vshlq_u16(hi, sh)));
    return vandq_u8(out, vdupq_n_u8(7));
}

inline uint8x16_t unpack_3bit_16(uint64_t packed) {
    return unpack_3bit_16_vec<0>(vreinterpretq_u8_u64(vdupq_n_u64(packed)));
}

inline uint8x16_t unpack_4bit_16_vec(uint8x8_t raw) {
    const uint8x8_t lo = vand_u8(raw, vdup_n_u8(0x0F));
    const uint8x8_t hi = vshr_n_u8(raw, 4);
    const uint8x8x2_t z = vzip_u8(lo, hi);
    return vcombine_u8(z.val[0], z.val[1]);
}

inline uint8x16_t unpack_4bit_16(uint64_t packed) {
    return unpack_4bit_16_vec(vreinterpret_u8_u64(vcreate_u64(packed)));
}

template <int IdxBits>
inline uint8x16_t lookup_weights_fixed(uint64_t uniform_idx) {
    if constexpr (IdxBits == 2) return vqtbl1q_u8(vld1q_u8(kWeight2), unpack_2bit_16(uint32_t(uniform_idx)));
    else if constexpr (IdxBits == 3) return vqtbl1q_u8(vld1q_u8(kWeight3), unpack_3bit_16(uniform_idx));
    else return vqtbl1q_u8(vld1q_u8(kWeight4), unpack_4bit_16(uniform_idx));
}

inline uint8x16_t expand_part2_mask(uint16_t mask) {
    static constexpr uint8_t kBitPos[16] = {1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128};
    const uint8x16_t bytes = vcombine_u8(vdup_n_u8(uint8_t(mask & 0xFF)), vdup_n_u8(uint8_t(mask >> 8)));
    return vtstq_u8(bytes, vld1q_u8(kBitPos));
}

inline uint8x16_t interp_u8x16(uint8x16_t e0, uint8x16_t e1, uint8x16_t w, uint8x16_t iw) {
    // vrshrn_n_u16(x, 6) computes (x + 32) >> 6 with exact rounding, matching the Khronos formula.
    const uint16x8_t lo = vmlal_u8(vmull_u8(vget_low_u8(iw), vget_low_u8(e0)), vget_low_u8(w), vget_low_u8(e1));
    const uint16x8_t hi = vmlal_u8(vmull_u8(vget_high_u8(iw), vget_high_u8(e0)), vget_high_u8(w), vget_high_u8(e1));
    return vcombine_u8(vrshrn_n_u16(lo, 6), vrshrn_n_u16(hi, 6));
}

// Compile-time descriptor extracting 8 arbitrary <=8-bit fields from a 128-bit block via TBL + USHL + AND.
struct Unpack8Table {
    alignas(16) uint8_t tbl[16];
    alignas(16) int16_t rsh[8];
    alignas(16) uint16_t mask[8];
    alignas(16) int16_t lsh[8];
    alignas(16) int16_t rep[8];
};

consteval void set_field(Unpack8Table& t, int lane, int bit_pos, int width) {
    if (width <= 0) {
        t.tbl[lane * 2] = 0xFF;
        t.tbl[lane * 2 + 1] = 0xFF;
        t.rsh[lane] = 0;
        t.mask[lane] = 0;
        t.lsh[lane] = 0;
        t.rep[lane] = 0;
        return;
    }
    const int byte_pos = bit_pos >> 3;
    t.tbl[lane * 2] = uint8_t(byte_pos);
    t.tbl[lane * 2 + 1] = byte_pos + 1 < 16 ? uint8_t(byte_pos + 1) : 0xFF;
    t.rsh[lane] = int16_t(-(bit_pos & 7));
    t.mask[lane] = uint16_t((1u << width) - 1u);
    t.lsh[lane] = int16_t(8 - width);
    t.rep[lane] = int16_t(-width);
}

template <int Mode>
struct Bc7Tables {
    Unpack8Table ep0_lo, ep0_hi, ep1_lo, ep1_hi;
};

template <int Mode>
consteval Bc7Tables<Mode> make_bc7_tables() {
    constexpr Mode7 m = kModes7[Mode];
    constexpr int kEpStart = (Mode + 1) + m.shape + m.rotation + m.selector;
    constexpr int kEnds = m.parts * 2;
    Bc7Tables<Mode> r{};
    for (int i = 0; i < 8; ++i) {
        set_field(r.ep0_lo, i, 0, 0);
        set_field(r.ep0_hi, i, 0, 0);
        set_field(r.ep1_lo, i, 0, 0);
        set_field(r.ep1_hi, i, 0, 0);
    }
    auto bit_of = [&](int c, int ep) {
        if (c < 3) return kEpStart + (c * kEnds + ep) * m.color;
        return kEpStart + 3 * kEnds * m.color + ep * m.alpha;
    };
    if constexpr (m.parts == 1) {
        // [R0, R1, G0, G1, B0, B1, A0, A1] in ep0_lo.
        for (int c = 0; c < 4; ++c) {
            const int w = c < 3 ? m.color : m.alpha;
            set_field(r.ep0_lo, c * 2, bit_of(c, 0), w);
            set_field(r.ep0_lo, c * 2 + 1, bit_of(c, 1), w);
        }
    } else if constexpr (m.parts == 2) {
        // ep0_lo: [R0, R2, G0, G2, B0, B2, A0, A2]; ep1_lo: [R1, R3, G1, G3, B1, B3, A1, A3].
        for (int c = 0; c < (m.alpha ? 4 : 3); ++c) {
            const int w = c < 3 ? m.color : m.alpha;
            set_field(r.ep0_lo, c * 2, bit_of(c, 0), w);
            set_field(r.ep0_lo, c * 2 + 1, bit_of(c, 2), w);
            set_field(r.ep1_lo, c * 2, bit_of(c, 1), w);
            set_field(r.ep1_lo, c * 2 + 1, bit_of(c, 3), w);
        }
    } else {
        // ep0: [R0,R2,R4,0, G0,G2,G4,0 | B0,B2,B4,0, 0,0,0,0]; ep1: odd endpoints.
        for (int s = 0; s < 3; ++s) {
            set_field(r.ep0_lo, s, bit_of(0, s * 2), m.color);
            set_field(r.ep0_lo, 4 + s, bit_of(1, s * 2), m.color);
            set_field(r.ep0_hi, s, bit_of(2, s * 2), m.color);
            set_field(r.ep1_lo, s, bit_of(0, s * 2 + 1), m.color);
            set_field(r.ep1_lo, 4 + s, bit_of(1, s * 2 + 1), m.color);
            set_field(r.ep1_hi, s, bit_of(2, s * 2 + 1), m.color);
        }
    }
    return r;
}

template <int Mode>
constexpr Bc7Tables<Mode> kBc7Tab = make_bc7_tables<Mode>();

inline uint16x8_t extract_u16x8(uint8x16_t raw, const Unpack8Table& t, uint16_t uniform_mask = 0) {
    const uint16x8_t g = vreinterpretq_u16_u8(vqtbl1q_u8(raw, vld1q_u8(t.tbl)));
    const uint16x8_t s = vshlq_u16(g, vld1q_s16(t.rsh));
    return vandq_u16(s, uniform_mask ? vdupq_n_u16(uniform_mask) : vld1q_u16(t.mask));
}

inline uint8x16_t decode_bc4_vec(const uint8_t block[8], bool is_signed) {
    int v0 = block[0], v1 = block[1];
    if (is_signed) {
        v0 = v0 == 0x80 ? -127 : int8_t(v0);
        v1 = v1 == 0x80 ? -127 : int8_t(v1);
    }
    // Build all 8 palette entries branchlessly in one int16x8 vector without divisions or stack spills.
    // For |s| <= 1785, ((|s| + bias) * magic) >> 15 == (|s| + bias) / n exactly (n=7: 4682, n=5: 6554).
    static constexpr int16_t kW0_7[8] = {7, 0, 6, 5, 4, 3, 2, 1};
    static constexpr int16_t kW1_7[8] = {0, 7, 1, 2, 3, 4, 5, 6};
    static constexpr int16_t kW0_5[8] = {5, 0, 4, 3, 2, 1, 0, 0};
    static constexpr int16_t kW1_5[8] = {0, 5, 1, 2, 3, 4, 0, 0};
    static constexpr uint8_t kTailMask[8] = {0, 0, 0, 0, 0, 0, 0xFF, 0xFF};
    const uint8x8_t raw8 = vld1_u8(block);
    const bool seven = v0 > v1;
    const uint16x8_t mask7 = vdupq_n_u16(seven ? 0xFFFF : 0);
    const int16x8_t w0 = vbslq_s16(mask7, vld1q_s16(kW0_7), vld1q_s16(kW0_5));
    const int16x8_t w1 = vbslq_s16(mask7, vld1q_s16(kW1_7), vld1q_s16(kW1_5));
    const int16x8_t s = vmlaq_n_s16(vmulq_n_s16(w0, int16_t(v0)), w1, int16_t(v1));
    const int16x8_t bias = vdupq_n_s16(seven ? 3 : 2);
    const int16x8_t magic = vdupq_n_s16(seven ? 4682 : 6554);
    int16x8_t q;
    if (is_signed) {
        q = vqdmulhq_s16(vaddq_s16(vabsq_s16(s), bias), magic);
        q = vbslq_s16(vcltzq_s16(s), vnegq_s16(q), q);
    } else {
        q = vqdmulhq_s16(vaddq_s16(s, bias), magic);
    }
    const uint8x8_t tail_vals = is_signed ? vcreate_u8(0x7F81000000000000ULL) : vcreate_u8(0xFF00000000000000ULL);
    const uint8x8_t use_tail = vand_u8(vld1_u8(kTailMask), vdup_n_u8(seven ? 0 : 0xFF));
    const uint8x8_t pal8 = vbsl_u8(use_tail, tail_vals, vmovn_u16(vreinterpretq_u16_s16(q)));
    return vqtbl1q_u8(vcombine_u8(pal8, vdup_n_u8(0)), unpack_3bit_16_vec<2>(vcombine_u8(raw8, vdup_n_u8(0))));
}
#endif

template <int Mode>
inline void decode_bc7_mode(const uint8_t block[16], uint8_t out[16][4]) {
    constexpr Mode7 m = kModes7[Mode];
    constexpr int kShapeAt = Mode + 1;
    constexpr int kRotAt = kShapeAt + m.shape;
    constexpr int kSelAt = kRotAt + m.rotation;
    constexpr int kEpAt = kSelAt + m.selector;
    constexpr int kEnds = m.parts * 2;
    constexpr int kPAt = kEpAt + kEnds * (3 * m.color + m.alpha);
    constexpr int kPLen = m.own_p ? kEnds : (m.shared_p ? m.parts : 0);
    constexpr int kIdx1At = kPAt + kPLen;
    constexpr int kIdx2At = kIdx1At + (16 * m.index - m.parts);
    constexpr int kCb = m.color + (m.own_p || m.shared_p ? 1 : 0);

    const uint64_t lo = read_le64(block), hi = read_le64(block + 8);
    const int shape = int(bit_at<kShapeAt, m.shape>(lo, hi));
    const int rotation = int(bit_at<kRotAt, m.rotation>(lo, hi));
    const int selector = int(bit_at<kSelAt, m.selector>(lo, hi));
    const uint64_t idx1 = read_indices_fixed<kIdx1At, m.index, m.parts>(lo, hi, shape);
    const uint64_t idx2 = m.index2 ? read_indices_fixed<kIdx2At, m.index2, 1>(lo, hi, 0) : 0;

#if defined(PNT_ARM64_NEON)
    const uint8x16_t raw = vld1q_u8(block);
    const uint8x16_t v64 = vdupq_n_u8(64);
    uint8x16_t vcw = lookup_weights_fixed<m.index>(idx1);
    uint8x16_t vaw = m.index2 ? lookup_weights_fixed<m.index2>(idx2) : vcw;
    if constexpr (m.selector != 0) {
        if (selector) std::swap(vcw, vaw);
    }
    const uint8x16_t vicw = vsubq_u8(v64, vcw);

    uint8x16_t c0, c1, c2, c3;
    if constexpr (m.parts == 1) {
        const uint8x16_t viaw = m.index2 ? vsubq_u8(v64, vaw) : vicw;
        uint8x8_t ep;
        if constexpr (m.color == m.alpha) {
            constexpr uint16_t kMask = (1u << m.color) - 1u;
            ep = vmovn_u16(extract_u16x8(raw, kBc7Tab<Mode>.ep0_lo, kMask));
            if constexpr (kPLen != 0) {
                const uint32_t p = uint32_t(bit_at<kPAt, kPLen>(lo, hi));
                const uint8x8_t pv = vreinterpret_u8_u16(vdup_n_u16(uint16_t((p & 1u) | (((p >> 1) & 1u) << 8))));
                ep = vorr_u8(vshl_n_u8(ep, 1), pv);
            }
            if constexpr (kCb < 8) {
                ep = vshl_n_u8(ep, 8 - kCb);
                ep = vsri_n_u8(ep, ep, kCb);
            }
        } else {
            const uint16x8_t u = extract_u16x8(raw, kBc7Tab<Mode>.ep0_lo);
            const uint16x8_t h = vshlq_u16(u, vld1q_s16(kBc7Tab<Mode>.ep0_lo.lsh));
            ep = vmovn_u16(vorrq_u16(h, vshlq_u16(h, vld1q_s16(kBc7Tab<Mode>.ep0_lo.rep))));
        }
        c0 = interp_u8x16(vdupq_lane_u8(ep, 0), vdupq_lane_u8(ep, 1), vcw, vicw);
        c1 = interp_u8x16(vdupq_lane_u8(ep, 2), vdupq_lane_u8(ep, 3), vcw, vicw);
        c2 = interp_u8x16(vdupq_lane_u8(ep, 4), vdupq_lane_u8(ep, 5), vcw, vicw);
        c3 = interp_u8x16(vdupq_lane_u8(ep, 6), vdupq_lane_u8(ep, 7), vaw, viaw);
        if constexpr (m.rotation != 0) {
            if (rotation == 1) std::swap(c3, c0);
            else if (rotation == 2) std::swap(c3, c1);
            else if (rotation == 3) std::swap(c3, c2);
        }
    } else if constexpr (m.parts == 2) {
        constexpr uint16_t kMask = (1u << m.color) - 1u;
        uint8x8_t ep0 = vmovn_u16(extract_u16x8(raw, kBc7Tab<Mode>.ep0_lo, kMask));
        uint8x8_t ep1 = vmovn_u16(extract_u16x8(raw, kBc7Tab<Mode>.ep1_lo, kMask));
        if constexpr (m.shared_p != 0) {
            const uint32_t p = uint32_t(bit_at<kPAt, 2>(lo, hi));
            const uint8x8_t pv = vreinterpret_u8_u16(vdup_n_u16(uint16_t((p & 1u) | (((p >> 1) & 1u) << 8))));
            ep0 = vorr_u8(vshl_n_u8(ep0, 1), pv);
            ep1 = vorr_u8(vshl_n_u8(ep1, 1), pv);
        } else if constexpr (m.own_p != 0) {
            const uint32_t p = uint32_t(bit_at<kPAt, 4>(lo, hi));
            const uint8x8_t pv0 = vreinterpret_u8_u16(vdup_n_u16(uint16_t((p & 1u) | (((p >> 2) & 1u) << 8))));
            const uint8x8_t pv1 = vreinterpret_u8_u16(vdup_n_u16(uint16_t(((p >> 1) & 1u) | (((p >> 3) & 1u) << 8))));
            ep0 = vorr_u8(vshl_n_u8(ep0, 1), pv0);
            ep1 = vorr_u8(vshl_n_u8(ep1, 1), pv1);
        }
        if constexpr (kCb < 8) {
            ep0 = vshl_n_u8(ep0, 8 - kCb);
            ep0 = vsri_n_u8(ep0, ep0, kCb);
            ep1 = vshl_n_u8(ep1, 8 - kCb);
            ep1 = vsri_n_u8(ep1, ep1, kCb);
        }
        const uint8x16_t pmask = expand_part2_mask(kTwo[shape]);
        c0 = interp_u8x16(vbslq_u8(pmask, vdupq_lane_u8(ep0, 1), vdupq_lane_u8(ep0, 0)),
                          vbslq_u8(pmask, vdupq_lane_u8(ep1, 1), vdupq_lane_u8(ep1, 0)), vcw, vicw);
        c1 = interp_u8x16(vbslq_u8(pmask, vdupq_lane_u8(ep0, 3), vdupq_lane_u8(ep0, 2)),
                          vbslq_u8(pmask, vdupq_lane_u8(ep1, 3), vdupq_lane_u8(ep1, 2)), vcw, vicw);
        c2 = interp_u8x16(vbslq_u8(pmask, vdupq_lane_u8(ep0, 5), vdupq_lane_u8(ep0, 4)),
                          vbslq_u8(pmask, vdupq_lane_u8(ep1, 5), vdupq_lane_u8(ep1, 4)), vcw, vicw);
        if constexpr (m.alpha != 0) {
            c3 = interp_u8x16(vbslq_u8(pmask, vdupq_lane_u8(ep0, 7), vdupq_lane_u8(ep0, 6)),
                              vbslq_u8(pmask, vdupq_lane_u8(ep1, 7), vdupq_lane_u8(ep1, 6)), vcw, vicw);
        } else {
            c3 = vdupq_n_u8(255);
        }
    } else {
        constexpr uint16_t kMask = (1u << m.color) - 1u;
        uint8x16_t ep0 = vcombine_u8(vmovn_u16(extract_u16x8(raw, kBc7Tab<Mode>.ep0_lo, kMask)),
                                     vmovn_u16(extract_u16x8(raw, kBc7Tab<Mode>.ep0_hi, kMask)));
        uint8x16_t ep1 = vcombine_u8(vmovn_u16(extract_u16x8(raw, kBc7Tab<Mode>.ep1_lo, kMask)),
                                     vmovn_u16(extract_u16x8(raw, kBc7Tab<Mode>.ep1_hi, kMask)));
        if constexpr (m.own_p != 0) {
            const uint32_t p = uint32_t(bit_at<kPAt, 6>(lo, hi));
            const uint32_t p024 = (p & 1u) | (((p >> 2) & 1u) << 8) | (((p >> 4) & 1u) << 16);
            const uint32_t p135 = ((p >> 1) & 1u) | (((p >> 3) & 1u) << 8) | (((p >> 5) & 1u) << 16);
            ep0 = vorrq_u8(vshlq_n_u8(ep0, 1), vreinterpretq_u8_u32(vdupq_n_u32(p024)));
            ep1 = vorrq_u8(vshlq_n_u8(ep1, 1), vreinterpretq_u8_u32(vdupq_n_u32(p135)));
        }
        ep0 = vshlq_n_u8(ep0, 8 - kCb);
        ep0 = vsriq_n_u8(ep0, ep0, kCb);
        ep1 = vshlq_n_u8(ep1, 8 - kCb);
        ep1 = vsriq_n_u8(ep1, ep1, kCb);
        const uint8x16_t pr = unpack_2bit_16(kThree[shape]);
        const uint8x16_t pg = vorrq_u8(pr, vdupq_n_u8(4));
        const uint8x16_t pb = vorrq_u8(pr, vdupq_n_u8(8));
        c0 = interp_u8x16(vqtbl1q_u8(ep0, pr), vqtbl1q_u8(ep1, pr), vcw, vicw);
        c1 = interp_u8x16(vqtbl1q_u8(ep0, pg), vqtbl1q_u8(ep1, pg), vcw, vicw);
        c2 = interp_u8x16(vqtbl1q_u8(ep0, pb), vqtbl1q_u8(ep1, pb), vcw, vicw);
        c3 = vdupq_n_u8(255);
    }
    const uint8x16x4_t rgba = {{c0, c1, c2, c3}};
    vst4q_u8(&out[0][0], rgba);
#else
    constexpr int kAb = m.alpha ? (m.alpha + (m.own_p || m.shared_p ? 1 : 0)) : 0;
    struct ScalarCur {
        uint64_t lo, hi;
        uint32_t get(int n) {
            if (n == 0) return 0;
            const uint32_t v = uint32_t(lo) & ((1u << n) - 1u);
            lo = (lo >> n) | (hi << (64 - n));
            hi >>= n;
            return v;
        }
    } cur{lo, hi};
    cur.get(kEpAt);
    uint8_t e[6][4]{};
    for (int c = 0; c < 3; ++c)
        for (int i = 0; i < kEnds; ++i) e[i][c] = uint8_t(cur.get(m.color));
    for (int i = 0; i < kEnds; ++i) e[i][3] = m.alpha ? uint8_t(cur.get(m.alpha)) : 255;
    if constexpr (kPLen != 0) {
        const uint32_t pbits = cur.get(kPLen);
        for (int i = 0; i < kEnds; ++i) {
            const uint8_t pb = uint8_t((pbits >> (m.own_p ? i : (i >> 1))) & 1u);
            for (int c = 0; c < (m.alpha ? 4 : 3); ++c) e[i][c] = uint8_t((e[i][c] << 1) | pb);
        }
    }
    for (int i = 0; i < kEnds; ++i) {
        for (int c = 0; c < 3; ++c) {
            const uint32_t v = uint32_t(e[i][c]) << (8 - kCb);
            e[i][c] = uint8_t(v | (v >> kCb));
        }
        if constexpr (kAb != 0) {
            const uint32_t v = uint32_t(e[i][3]) << (8 - kAb);
            e[i][3] = uint8_t(v | (v >> kAb));
        }
    }
    const uint8_t* wtab1 = weights(m.index);
    const uint8_t* wtab2 = m.index2 ? weights(m.index2) : wtab1;
    constexpr uint64_t kMask1 = (1ULL << m.index) - 1ULL;
    constexpr uint64_t kMask2 = m.index2 ? ((1ULL << m.index2) - 1ULL) : 0;
    for (int t = 0; t < 16; ++t) {
        const int s = part_of(m.parts, shape, t) * 2;
        int wc = wtab1[(idx1 >> (t * m.index)) & kMask1];
        int wa = m.index2 ? wtab2[(idx2 >> (t * m.index2)) & kMask2] : wc;
        if (selector) std::swap(wc, wa);
        for (int c = 0; c < 4; ++c) {
            const int w = c == 3 ? wa : wc;
            out[t][c] = uint8_t(((64 - w) * e[s][c] + w * e[s + 1][c] + 32) >> 6);
        }
        if (rotation) std::swap(out[t][3], out[t][rotation - 1]);
    }
#endif
}

}  // namespace

void decode_bc7(const uint8_t block[16], uint8_t out[16][4]) {
    if (block[0] == 0) {
        std::memset(out, 0, 64);
        return;
    }
    switch (std::countr_zero(block[0])) {
    case 0: decode_bc7_mode<0>(block, out); break;
    case 1: decode_bc7_mode<1>(block, out); break;
    case 2: decode_bc7_mode<2>(block, out); break;
    case 3: decode_bc7_mode<3>(block, out); break;
    case 4: decode_bc7_mode<4>(block, out); break;
    case 5: decode_bc7_mode<5>(block, out); break;
    case 6: decode_bc7_mode<6>(block, out); break;
    default: decode_bc7_mode<7>(block, out); break;
    }
}

namespace {

// Where the bits of the endpoints are: a value's name (endpoint 0-3: w x y z; channel r g b),
// then the bits from..to in the order they come.
struct Run {
    uint8_t endpoint, channel, from, to;
};
struct Mode6 {
    uint8_t bits, parts;      // of the first endpoint
    uint8_t delta[3];         // of the others, and whether they are differences
    bool differences;
    Run runs[24];
};
enum { R, G, B };
enum { W, X, Y, Z };
#define END {9, 0, 0, 0}
constexpr Mode6 kModes6[14] = {
    /* 00 */ {10, 2, {5, 5, 5}, true, {{Y, G, 4, 4}, {Y, B, 4, 4}, {Z, B, 4, 4}, {W, R, 0, 9}, {W, G, 0, 9}, {W, B, 0, 9}, {X, R, 0, 4}, {Z, G, 4, 4}, {Y, G, 0, 3}, {X, G, 0, 4}, {Z, B, 0, 0}, {Z, G, 0, 3}, {X, B, 0, 4}, {Z, B, 1, 1}, {Y, B, 0, 3}, {Y, R, 0, 4}, {Z, B, 2, 2}, {Z, R, 0, 4}, {Z, B, 3, 3}, END}},
    /* 01 */ {7, 2, {6, 6, 6}, true, {{Y, G, 5, 5}, {Z, G, 4, 5}, {W, R, 0, 6}, {Z, B, 0, 1}, {Y, B, 4, 4}, {W, G, 0, 6}, {Y, B, 5, 5}, {Z, B, 2, 2}, {Y, G, 4, 4}, {W, B, 0, 6}, {Z, B, 3, 3}, {Z, B, 5, 5}, {Z, B, 4, 4}, {X, R, 0, 5}, {Y, G, 0, 3}, {X, G, 0, 5}, {Z, G, 0, 3}, {X, B, 0, 5}, {Y, B, 0, 3}, {Y, R, 0, 5}, {Z, R, 0, 5}, END}},
    /* 02 */ {11, 2, {5, 4, 4}, true, {{W, R, 0, 9}, {W, G, 0, 9}, {W, B, 0, 9}, {X, R, 0, 4}, {W, R, 10, 10}, {Y, G, 0, 3}, {X, G, 0, 3}, {W, G, 10, 10}, {Z, B, 0, 0}, {Z, G, 0, 3}, {X, B, 0, 3}, {W, B, 10, 10}, {Z, B, 1, 1}, {Y, B, 0, 3}, {Y, R, 0, 4}, {Z, B, 2, 2}, {Z, R, 0, 4}, {Z, B, 3, 3}, END}},
    /* 06 */ {11, 2, {4, 5, 4}, true, {{W, R, 0, 9}, {W, G, 0, 9}, {W, B, 0, 9}, {X, R, 0, 3}, {W, R, 10, 10}, {Z, G, 4, 4}, {Y, G, 0, 3}, {X, G, 0, 4}, {W, G, 10, 10}, {Z, G, 0, 3}, {X, B, 0, 3}, {W, B, 10, 10}, {Z, B, 1, 1}, {Y, B, 0, 3}, {Y, R, 0, 3}, {Z, B, 0, 0}, {Z, B, 2, 2}, {Z, R, 0, 3}, {Y, G, 4, 4}, {Z, B, 3, 3}, END}},
    /* 0A */ {11, 2, {4, 4, 5}, true, {{W, R, 0, 9}, {W, G, 0, 9}, {W, B, 0, 9}, {X, R, 0, 3}, {W, R, 10, 10}, {Y, B, 4, 4}, {Y, G, 0, 3}, {X, G, 0, 3}, {W, G, 10, 10}, {Z, B, 0, 0}, {Z, G, 0, 3}, {X, B, 0, 4}, {W, B, 10, 10}, {Y, B, 0, 3}, {Y, R, 0, 3}, {Z, B, 1, 1}, {Z, B, 2, 2}, {Z, R, 0, 3}, {Z, B, 4, 4}, {Z, B, 3, 3}, END}},
    /* 0E */ {9, 2, {5, 5, 5}, true, {{W, R, 0, 8}, {Y, B, 4, 4}, {W, G, 0, 8}, {Y, G, 4, 4}, {W, B, 0, 8}, {Z, B, 4, 4}, {X, R, 0, 4}, {Z, G, 4, 4}, {Y, G, 0, 3}, {X, G, 0, 4}, {Z, B, 0, 0}, {Z, G, 0, 3}, {X, B, 0, 4}, {Z, B, 1, 1}, {Y, B, 0, 3}, {Y, R, 0, 4}, {Z, B, 2, 2}, {Z, R, 0, 4}, {Z, B, 3, 3}, END}},
    /* 12 */ {8, 2, {6, 5, 5}, true, {{W, R, 0, 7}, {Z, G, 4, 4}, {Y, B, 4, 4}, {W, G, 0, 7}, {Z, B, 2, 2}, {Y, G, 4, 4}, {W, B, 0, 7}, {Z, B, 3, 3}, {Z, B, 4, 4}, {X, R, 0, 5}, {Y, G, 0, 3}, {X, G, 0, 4}, {Z, B, 0, 0}, {Z, G, 0, 3}, {X, B, 0, 4}, {Z, B, 1, 1}, {Y, B, 0, 3}, {Y, R, 0, 5}, {Z, R, 0, 5}, END}},
    /* 16 */ {8, 2, {5, 6, 5}, true, {{W, R, 0, 7}, {Z, B, 0, 0}, {Y, B, 4, 4}, {W, G, 0, 7}, {Y, G, 5, 5}, {Y, G, 4, 4}, {W, B, 0, 7}, {Z, G, 5, 5}, {Z, B, 4, 4}, {X, R, 0, 4}, {Z, G, 4, 4}, {Y, G, 0, 3}, {X, G, 0, 5}, {Z, G, 0, 3}, {X, B, 0, 4}, {Z, B, 1, 1}, {Y, B, 0, 3}, {Y, R, 0, 4}, {Z, B, 2, 2}, {Z, R, 0, 4}, {Z, B, 3, 3}, END}},
    /* 1A */ {8, 2, {5, 5, 6}, true, {{W, R, 0, 7}, {Z, B, 1, 1}, {Y, B, 4, 4}, {W, G, 0, 7}, {Y, B, 5, 5}, {Y, G, 4, 4}, {W, B, 0, 7}, {Z, B, 5, 5}, {Z, B, 4, 4}, {X, R, 0, 4}, {Z, G, 4, 4}, {Y, G, 0, 3}, {X, G, 0, 4}, {Z, B, 0, 0}, {Z, G, 0, 3}, {X, B, 0, 5}, {Y, B, 0, 3}, {Y, R, 0, 4}, {Z, B, 2, 2}, {Z, R, 0, 4}, {Z, B, 3, 3}, END}},
    /* 1E */ {6, 2, {6, 6, 6}, false, {{W, R, 0, 5}, {Z, G, 4, 4}, {Z, B, 0, 1}, {Y, B, 4, 4}, {W, G, 0, 5}, {Y, G, 5, 5}, {Y, B, 5, 5}, {Z, B, 2, 2}, {Y, G, 4, 4}, {W, B, 0, 5}, {Z, G, 5, 5}, {Z, B, 3, 3}, {Z, B, 5, 5}, {Z, B, 4, 4}, {X, R, 0, 5}, {Y, G, 0, 3}, {X, G, 0, 5}, {Z, G, 0, 3}, {X, B, 0, 5}, {Y, B, 0, 3}, {Y, R, 0, 5}, {Z, R, 0, 5}, END}},
    /* 03 */ {10, 1, {10, 10, 10}, false, {{W, R, 0, 9}, {W, G, 0, 9}, {W, B, 0, 9}, {X, R, 0, 9}, {X, G, 0, 9}, {X, B, 0, 9}, END}},
    /* 07 */ {11, 1, {9, 9, 9}, true, {{W, R, 0, 9}, {W, G, 0, 9}, {W, B, 0, 9}, {X, R, 0, 8}, {W, R, 10, 10}, {X, G, 0, 8}, {W, G, 10, 10}, {X, B, 0, 8}, {W, B, 10, 10}, END}},
    /* 0B */ {12, 1, {8, 8, 8}, true, {{W, R, 0, 9}, {W, G, 0, 9}, {W, B, 0, 9}, {X, R, 0, 7}, {W, R, 11, 10}, {X, G, 0, 7}, {W, G, 11, 10}, {X, B, 0, 7}, {W, B, 11, 10}, END}},
    /* 0F */ {16, 1, {4, 4, 4}, true, {{W, R, 0, 9}, {W, G, 0, 9}, {W, B, 0, 9}, {X, R, 0, 3}, {W, R, 15, 10}, {X, G, 0, 3}, {W, G, 15, 10}, {X, B, 0, 3}, {W, B, 15, 10}, END}},
};
#undef END

// Compiles Mode6's bit runs at compile time into direct register bitfield extractions packing [W, X, Y, Z] into uint64_t per RGB channel.
struct Frag6 {
    uint8_t hi_word, w_at, len, dst_bit, rev;
};
struct CompiledMode6 {
    Frag6 frags[3][12];
    uint8_t count[3];
    bool has_rev;
    int end_bit;
};
consteval CompiledMode6 compile_mode6(int idx) {
    CompiledMode6 out{};
    int at = idx < 2 ? 2 : 5;
    auto push = [&](int ch, int b_at, int len, int dst_bit, bool rev) {
        if (b_at < 64 && b_at + len > 64) {
            const int l1 = 64 - b_at, l2 = len - l1;
            if (!rev) {
                out.frags[ch][out.count[ch]++] = {0, uint8_t(b_at), uint8_t(l1), uint8_t(dst_bit), 0};
                out.frags[ch][out.count[ch]++] = {1, 0, uint8_t(l2), uint8_t(dst_bit + l1), 0};
            } else {
                out.has_rev = true;
                out.frags[ch][out.count[ch]++] = {0, uint8_t(b_at), uint8_t(l1), uint8_t(dst_bit + l2), 1};
                out.frags[ch][out.count[ch]++] = {1, 0, uint8_t(l2), uint8_t(dst_bit), 1};
            }
        } else {
            if (rev) out.has_rev = true;
            const uint8_t hw = b_at >= 64 ? 1 : 0;
            out.frags[ch][out.count[ch]++] = {hw, uint8_t(b_at - hw * 64), uint8_t(len), uint8_t(dst_bit), uint8_t(rev ? 1 : 0)};
        }
    };
    for (const Run& r : kModes6[idx].runs) {
        if (r.endpoint == 9) break;
        if (r.to >= r.from) {
            const int len = r.to - r.from + 1;
            push(r.channel, at, len, r.endpoint * 16 + r.from, false);
            at += len;
        } else {
            const int len = r.from - r.to + 1;
            push(r.channel, at, len, r.endpoint * 16 + r.to, true);
            at += len;
        }
    }
    out.end_bit = at;
    return out;
}

template <int Idx>
constexpr CompiledMode6 kCompiled6 = compile_mode6(Idx);

template <Frag6 F>
inline uint64_t eval_frag6(uint64_t lo, uint64_t hi, uint64_t rlo, uint64_t rhi) {
    constexpr uint64_t kMask = (1ULL << F.len) - 1ULL;
    const uint64_t src = F.rev ? (F.hi_word ? rhi : rlo) : (F.hi_word ? hi : lo);
    constexpr int kShift = F.rev ? (64 - F.w_at - F.len) : F.w_at;
    return ((src >> kShift) & kMask) << F.dst_bit;
}

template <int Idx, int Ch, size_t... Is>
inline uint64_t eval_channel6(uint64_t lo, uint64_t hi, uint64_t rlo, uint64_t rhi, std::index_sequence<Is...>) {
    return (0ULL | ... | eval_frag6<kCompiled6<Idx>.frags[Ch][Is]>(lo, hi, rlo, rhi));
}

template <int Idx>
inline void unpack_bc6h_endpoints(uint64_t lo, uint64_t hi, uint64_t& pr, uint64_t& pg, uint64_t& pb) {
    constexpr auto& kC = kCompiled6<Idx>;
    const uint64_t rlo = kC.has_rev ? bitrev64(lo) : 0;
    const uint64_t rhi = kC.has_rev ? bitrev64(hi) : 0;
    pr = eval_channel6<Idx, 0>(lo, hi, rlo, rhi, std::make_index_sequence<kC.count[0]>{});
    pg = eval_channel6<Idx, 1>(lo, hi, rlo, rhi, std::make_index_sequence<kC.count[1]>{});
    pb = eval_channel6<Idx, 2>(lo, hi, rlo, rhi, std::make_index_sequence<kC.count[2]>{});
}

#if !defined(PNT_ARM64_NEON)
inline int extend(int v, int bits) { return int(uint32_t(v) << (32 - bits)) >> (32 - bits); }

inline int unquantize(int v, int bits, bool is_signed) {
    if (!is_signed) {
        if (bits >= 15 || v == 0) return v;
        if (v == (1 << bits) - 1) return 0xFFFF;
        return ((v << 16) + 0x8000) >> bits;
    }
    if (bits >= 16) return v;
    const bool minus = v < 0;
    if (minus) v = -v;
    const int u = v == 0 ? 0 : v >= (1 << (bits - 1)) - 1 ? 0x7FFF : ((v << 15) + 0x4000) >> (bits - 1);
    return minus ? -u : u;
}
#else
template <bool IsSigned>
inline int32x4_t unquantize_bc6h_vec(uint64_t packed16, int bits, int delta, bool differences, int mask) {
    int32x4_t ec = vreinterpretq_s32_u32(vmovl_u16(vreinterpret_u16_u64(vcreate_u64(packed16))));
    const int dsh = (IsSigned || differences) ? (32 - delta) : 0;
    const int bsh0 = IsSigned ? (32 - bits) : 0;
    const int32x4_t sh = {bsh0, dsh, dsh, dsh};
    ec = vshlq_s32(vshlq_s32(ec, sh), vnegq_s32(sh));
    if (differences) {
        const int32x4_t base = vsetq_lane_s32(0, vdupq_laneq_s32(ec, 0), 0);
        ec = vandq_s32(vaddq_s32(ec, base), vdupq_n_s32(mask));
        if constexpr (IsSigned) {
            const int32x4_t bsh = vdupq_n_s32(32 - bits);
            ec = vshlq_s32(vshlq_s32(ec, bsh), vnegq_s32(bsh));
        }
    }
    if (bits >= 16) return ec;
    if constexpr (!IsSigned) {
        const uint32x4_t u = vreinterpretq_u32_s32(ec);
        const uint32x4_t max_v = vdupq_n_u32((1u << bits) - 1u);
        uint32x4_t q = vshlq_u32(vaddq_u32(vshlq_n_u32(u, 16), vdupq_n_u32(0x8000)), vdupq_n_s32(-bits));
        q = vbicq_u32(q, vceqq_u32(u, vdupq_n_u32(0)));
        q = vbslq_u32(vceqq_u32(u, max_v), vdupq_n_u32(0xFFFF), q);
        return vreinterpretq_s32_u32(q);
    } else {
        const uint32x4_t neg = vcltzq_s32(ec);
        const uint32x4_t av = vreinterpretq_u32_s32(vabsq_s32(ec));
        const uint32x4_t max_v = vdupq_n_u32((1u << (bits - 1)) - 1u);
        uint32x4_t q = vshlq_u32(vaddq_u32(vshlq_n_u32(av, 15), vdupq_n_u32(0x4000)), vdupq_n_s32(-(bits - 1)));
        q = vbicq_u32(q, vceqq_u32(av, vdupq_n_u32(0)));
        q = vbslq_u32(vcgeq_u32(av, max_v), vdupq_n_u32(0x7FFF), q);
        const int32x4_t sq = vreinterpretq_s32_u32(q);
        return vbslq_s32(neg, vnegq_s32(sq), sq);
    }
}

template <bool IsSigned, bool TwoParts>
inline void interp_bc6h_channel(int32x4_t ec, uint16x8_t m_lo, uint16x8_t m_hi,
                                uint16x8_t w_lo, uint16x8_t w_hi, uint16x8_t iw_lo, uint16x8_t iw_hi,
                                uint16x8_t& out0, uint16x8_t& out1) {
    if constexpr (!IsSigned) {
        const uint16x4_t ep = vmovn_u32(vreinterpretq_u32_s32(ec));
        const uint16x8_t e0 = vdupq_lane_u16(ep, 0), e1 = vdupq_lane_u16(ep, 1);
        uint16x8_t c0_lo = e0, c1_lo = e1, c0_hi = e0, c1_hi = e1;
        if constexpr (TwoParts) {
            const uint16x8_t e2 = vdupq_lane_u16(ep, 2), e3 = vdupq_lane_u16(ep, 3);
            c0_lo = vbslq_u16(m_lo, e2, e0);
            c1_lo = vbslq_u16(m_lo, e3, e1);
            c0_hi = vbslq_u16(m_hi, e2, e0);
            c1_hi = vbslq_u16(m_hi, e3, e1);
        } else {
            (void)m_lo;
            (void)m_hi;
        }
        const uint32x4_t q0 = vrshrq_n_u32(vmlal_u16(vmull_u16(vget_low_u16(iw_lo), vget_low_u16(c0_lo)), vget_low_u16(w_lo), vget_low_u16(c1_lo)), 6);
        const uint32x4_t q1 = vrshrq_n_u32(vmlal_high_u16(vmull_high_u16(iw_lo, c0_lo), w_lo, c1_lo), 6);
        const uint32x4_t q2 = vrshrq_n_u32(vmlal_u16(vmull_u16(vget_low_u16(iw_hi), vget_low_u16(c0_hi)), vget_low_u16(w_hi), vget_low_u16(c1_hi)), 6);
        const uint32x4_t q3 = vrshrq_n_u32(vmlal_high_u16(vmull_high_u16(iw_hi, c0_hi), w_hi, c1_hi), 6);
        out0 = vshrn_high_n_u32(vshrn_n_u32(vmulq_n_u32(q0, 31), 6), vmulq_n_u32(q1, 31), 6);
        out1 = vshrn_high_n_u32(vshrn_n_u32(vmulq_n_u32(q2, 31), 6), vmulq_n_u32(q3, 31), 6);
    } else {
        const int16x4_t ep = vmovn_s32(ec);
        const int16x8_t e0 = vdupq_lane_s16(ep, 0), e1 = vdupq_lane_s16(ep, 1);
        int16x8_t c0_lo = e0, c1_lo = e1, c0_hi = e0, c1_hi = e1;
        if constexpr (TwoParts) {
            const int16x8_t e2 = vdupq_lane_s16(ep, 2), e3 = vdupq_lane_s16(ep, 3);
            c0_lo = vbslq_s16(m_lo, e2, e0);
            c1_lo = vbslq_s16(m_lo, e3, e1);
            c0_hi = vbslq_s16(m_hi, e2, e0);
            c1_hi = vbslq_s16(m_hi, e3, e1);
        } else {
            (void)m_lo;
            (void)m_hi;
        }
        const int16x8_t sw_lo = vreinterpretq_s16_u16(w_lo), siw_lo = vreinterpretq_s16_u16(iw_lo);
        const int16x8_t sw_hi = vreinterpretq_s16_u16(w_hi), siw_hi = vreinterpretq_s16_u16(iw_hi);
        const int32x4_t s0 = vmlal_s16(vmull_s16(vget_low_s16(siw_lo), vget_low_s16(c0_lo)), vget_low_s16(sw_lo), vget_low_s16(c1_lo));
        const int32x4_t s1 = vmlal_high_s16(vmull_high_s16(siw_lo, c0_lo), sw_lo, c1_lo);
        const int32x4_t s2 = vmlal_s16(vmull_s16(vget_low_s16(siw_hi), vget_low_s16(c0_hi)), vget_low_s16(sw_hi), vget_low_s16(c1_hi));
        const int32x4_t s3 = vmlal_high_s16(vmull_high_s16(siw_hi, c0_hi), sw_hi, c1_hi);
        const int16x8_t q_lo = vrshrn_high_n_s32(vrshrn_n_s32(s0, 6), s1, 6);
        const int16x8_t q_hi = vrshrn_high_n_s32(vrshrn_n_s32(s2, 6), s3, 6);
        const uint16x8_t v31 = vdupq_n_u16(31), v0 = vdupq_n_u16(0), v8000 = vdupq_n_u16(0x8000);
        const uint16x8_t a_lo = vreinterpretq_u16_s16(vabsq_s16(q_lo));
        const uint16x8_t a_hi = vreinterpretq_u16_s16(vabsq_s16(q_hi));
        const uint16x8_t m0 = vsubq_u16(a_lo, vshrq_n_u16(vaddq_u16(a_lo, v31), 5));
        const uint16x8_t m1 = vsubq_u16(a_hi, vshrq_n_u16(vaddq_u16(a_hi, v31), 5));
        out0 = vorrq_u16(m0, vandq_u16(vandq_u16(vcltzq_s16(q_lo), vcgtq_u16(m0, v0)), v8000));
        out1 = vorrq_u16(m1, vandq_u16(vandq_u16(vcltzq_s16(q_hi), vcgtq_u16(m1, v0)), v8000));
    }
}
#endif

template <bool IsSigned>
inline void decode_bc6h_tail(int idx, uint64_t lo, uint64_t hi, uint64_t pr, uint64_t pg, uint64_t pb, uint16_t out[16][4]) {
    const Mode6& m = kModes6[idx];
    const int mask = m.bits == 16 ? 0xFFFF : (1 << m.bits) - 1;
    const int shape = m.parts == 2 ? int((hi >> 13) & 31) : 0;

#if defined(PNT_ARM64_NEON)
    const int32x4_t er = unquantize_bc6h_vec<IsSigned>(pr, m.bits, m.delta[0], m.differences, mask);
    const int32x4_t eg = unquantize_bc6h_vec<IsSigned>(pg, m.bits, m.delta[1], m.differences, mask);
    const int32x4_t eb = unquantize_bc6h_vec<IsSigned>(pb, m.bits, m.delta[2], m.differences, mask);

    uint8x16_t vw;
    if (m.parts == 2) {
        const uint64_t uidx = read_indices_fixed<82, 3, 2>(lo, hi, shape);
        vw = lookup_weights_fixed<3>(uidx);
    } else {
        const uint64_t uidx = read_indices_fixed<65, 4, 1>(lo, hi, 0);
        vw = lookup_weights_fixed<4>(uidx);
    }
    const uint8x16_t viw = vsubq_u8(vdupq_n_u8(64), vw);
    const uint16x8_t w_lo = vmovl_u8(vget_low_u8(vw)), w_hi = vmovl_high_u8(vw);
    const uint16x8_t iw_lo = vmovl_u8(vget_low_u8(viw)), iw_hi = vmovl_high_u8(viw);

    uint16x8_t r0, r1, g0, g1, b0, b1;
    if (m.parts == 1) {
        const uint16x8_t z = vdupq_n_u16(0);
        interp_bc6h_channel<IsSigned, false>(er, z, z, w_lo, w_hi, iw_lo, iw_hi, r0, r1);
        interp_bc6h_channel<IsSigned, false>(eg, z, z, w_lo, w_hi, iw_lo, iw_hi, g0, g1);
        interp_bc6h_channel<IsSigned, false>(eb, z, z, w_lo, w_hi, iw_lo, iw_hi, b0, b1);
    } else {
        const uint8x16_t pmask = expand_part2_mask(kTwo[shape]);
        const uint16x8_t m_lo = vreinterpretq_u16_s16(vmovl_s8(vreinterpret_s8_u8(vget_low_u8(pmask))));
        const uint16x8_t m_hi = vreinterpretq_u16_s16(vmovl_high_s8(vreinterpretq_s8_u8(pmask)));
        interp_bc6h_channel<IsSigned, true>(er, m_lo, m_hi, w_lo, w_hi, iw_lo, iw_hi, r0, r1);
        interp_bc6h_channel<IsSigned, true>(eg, m_lo, m_hi, w_lo, w_hi, iw_lo, iw_hi, g0, g1);
        interp_bc6h_channel<IsSigned, true>(eb, m_lo, m_hi, w_lo, w_hi, iw_lo, iw_hi, b0, b1);
    }
    const uint16x8_t a = vdupq_n_u16(0x3C00);
    const uint16x8x4_t row0 = {{r0, g0, b0, a}};
    const uint16x8x4_t row1 = {{r1, g1, b1, a}};
    vst4q_u16(&out[0][0], row0);
    vst4q_u16(&out[8][0], row1);
#else
    const uint64_t packed[3] = {pr, pg, pb};
    int e[4][3]{};
    const int endpoints = m.parts * 2;
    for (int c = 0; c < 3; ++c) {
        for (int i = 0; i < endpoints; ++i) e[i][c] = int((packed[c] >> (i * 16)) & 0xFFFFu);
        if constexpr (IsSigned) e[0][c] = extend(e[0][c], m.bits);
        for (int i = 1; i < endpoints; ++i) {
            if (IsSigned || m.differences) e[i][c] = extend(e[i][c], m.delta[c]);
            if (m.differences) {
                e[i][c] = (e[0][c] + e[i][c]) & mask;
                if constexpr (IsSigned) e[i][c] = extend(e[i][c], m.bits);
            }
        }
        for (int i = 0; i < endpoints; ++i) e[i][c] = unquantize(e[i][c], m.bits, IsSigned);
    }
    const int bits = m.parts == 2 ? 3 : 4;
    const uint64_t uidx = m.parts == 2 ? read_indices_fixed<82, 3, 2>(lo, hi, shape) : read_indices_fixed<65, 4, 1>(lo, hi, 0);
    const uint8_t* wtab = weights(bits);
    const uint64_t imask = (1ULL << bits) - 1ULL;
    for (int t = 0; t < 16; ++t) {
        const int w = wtab[(uidx >> (t * bits)) & imask], s = part_of(m.parts, shape, t) * 2;
        for (int c = 0; c < 3; ++c) {
            int v = ((64 - w) * e[s][c] + w * e[s + 1][c] + 32) >> 6;
            if constexpr (!IsSigned) {
                out[t][c] = uint16_t((v * 31) >> 6);
            } else {
                v = v < 0 ? -((-v * 31) >> 5) : (v * 31) >> 5;
                out[t][c] = v < 0 ? uint16_t(0x8000 | -v) : uint16_t(v);
            }
        }
        out[t][3] = 0x3C00;
    }
#endif
}

}  // namespace

void decode_bc6h(const uint8_t block[16], bool is_signed, uint16_t out[16][4]) {
    static constexpr int8_t kLut[32] = {
        0,  1,  2, 10,  0,  1,  3, 11,  0,  1,  4, 12,  0,  1,  5, 13,
        0,  1,  6, -1,  0,  1,  7, -1,  0,  1,  8, -1,  0,  1,  9, -1};
    const int idx = kLut[block[0] & 31];
    if (idx < 0) {
        for (int t = 0; t < 16; ++t) out[t][0] = out[t][1] = out[t][2] = 0, out[t][3] = 0x3C00;
        return;
    }
    const uint64_t lo = read_le64(block), hi = read_le64(block + 8);
    uint64_t pr = 0, pg = 0, pb = 0;
    switch (idx) {
    case 0: unpack_bc6h_endpoints<0>(lo, hi, pr, pg, pb); break;
    case 1: unpack_bc6h_endpoints<1>(lo, hi, pr, pg, pb); break;
    case 2: unpack_bc6h_endpoints<2>(lo, hi, pr, pg, pb); break;
    case 3: unpack_bc6h_endpoints<3>(lo, hi, pr, pg, pb); break;
    case 4: unpack_bc6h_endpoints<4>(lo, hi, pr, pg, pb); break;
    case 5: unpack_bc6h_endpoints<5>(lo, hi, pr, pg, pb); break;
    case 6: unpack_bc6h_endpoints<6>(lo, hi, pr, pg, pb); break;
    case 7: unpack_bc6h_endpoints<7>(lo, hi, pr, pg, pb); break;
    case 8: unpack_bc6h_endpoints<8>(lo, hi, pr, pg, pb); break;
    case 9: unpack_bc6h_endpoints<9>(lo, hi, pr, pg, pb); break;
    case 10: unpack_bc6h_endpoints<10>(lo, hi, pr, pg, pb); break;
    case 11: unpack_bc6h_endpoints<11>(lo, hi, pr, pg, pb); break;
    case 12: unpack_bc6h_endpoints<12>(lo, hi, pr, pg, pb); break;
    default: unpack_bc6h_endpoints<13>(lo, hi, pr, pg, pb); break;
    }
    if (is_signed) decode_bc6h_tail<true>(idx, lo, hi, pr, pg, pb, out);
    else decode_bc6h_tail<false>(idx, lo, hi, pr, pg, pb, out);
}

void decode_bc123(const uint8_t* block, int which, uint8_t out[16][4]) {
    const uint8_t* colors = which == 1 ? block : block + 8;
#if defined(PNT_ARM64_NEON)
    const uint32_t c01 = read_le32(colors);
    const bool four = which != 1 || uint16_t(c01) > uint16_t(c01 >> 16);
    const uint8x8_t raw8 = vld1_u8(colors);
    const uint8x16_t raw16 = vcombine_u8(raw8, raw8);

    // Unpack RGB565 endpoints e0 and e1 directly in SIMD without GPR<->SIMD ping-pong.
    static constexpr uint8_t kRepEp[16] = {0, 1, 0, 1, 0, 1, 0, 1, 2, 3, 2, 3, 2, 3, 2, 3};
    static constexpr int16_t kEpSh1[8] = {-8, -3, 3, 0, -8, -3, 3, 0};
    static constexpr uint16_t kEpMask[8] = {0xF8, 0xFC, 0xF8, 0, 0xF8, 0xFC, 0xF8, 0};
    static constexpr int16_t kEpSh2[8] = {-5, -6, -5, 0, -5, -6, -5, 0};
    static constexpr uint16_t kEpAlpha[8] = {0, 0, 0, 255, 0, 0, 0, 255};
    const uint16x8_t ep_raw = vreinterpretq_u16_u8(vqtbl1q_u8(raw16, vld1q_u8(kRepEp)));
    const uint16x8_t ep_hi = vandq_u16(vshlq_u16(ep_raw, vld1q_s16(kEpSh1)), vld1q_u16(kEpMask));
    const int16x8_t p01 = vreinterpretq_s16_u16(vorrq_u16(vorrq_u16(ep_hi, vshlq_u16(ep_hi, vld1q_s16(kEpSh2))), vld1q_u16(kEpAlpha)));
    const int16x4_t p0 = vget_low_s16(p01), p1 = vget_high_s16(p01);

    // Exact (2*a + b + 1) / 3 via sqdmulh(..., 10923) for all a, b in [0, 255], branchless on 4-color mode.
    const int16x4_t sum = vadd_s16(p0, p1);
    const int16x4_t s1 = vadd_s16(sum, vdup_n_s16(1)), vdiv3 = vdup_n_s16(10923);
    const uint16x4_t fmask = vdup_n_u16(four ? 0xFFFF : 0);
    const int16x4_t p2 = vbsl_s16(fmask, vqdmulh_s16(vadd_s16(p0, s1), vdiv3), vshr_n_s16(sum, 1));
    const int16x4_t p3 = vbsl_s16(fmask, vqdmulh_s16(vadd_s16(p1, s1), vdiv3), vdup_n_s16(0));
    const uint8x16_t pal = vcombine_u8(vmovn_u16(vreinterpretq_u16_s16(p01)),
                                       vmovn_u16(vreinterpretq_u16_s16(vcombine_s16(p2, p3))));
    static constexpr uint8_t kTrans[16] = {0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15};
    const uint8x16_t pal_t = vqtbl1q_u8(pal, vld1q_u8(kTrans));

    const uint8x16_t idx = unpack_2bit_16_vec(vreinterpretq_u8_u32(vdupq_lane_u32(vreinterpret_u32_u8(raw8), 1)));
    uint8x16_t a;
    if (which == 1) {
        a = vqtbl1q_u8(pal_t, vorrq_u8(idx, vdupq_n_u8(12)));
    } else if (which == 2) {
        const uint8x16_t nibs = unpack_4bit_16_vec(vld1_u8(block));
        a = vmulq_u8(nibs, vdupq_n_u8(17));
    } else {
        a = decode_bc4_vec(block, false);
    }
    const uint8x16x4_t rgba = {{vqtbl1q_u8(pal_t, idx),
                                vqtbl1q_u8(pal_t, vorrq_u8(idx, vdupq_n_u8(4))),
                                vqtbl1q_u8(pal_t, vorrq_u8(idx, vdupq_n_u8(8))),
                                a}};
    vst4q_u8(&out[0][0], rgba);
#else
    const int e[2] = {colors[0] | (colors[1] << 8), colors[2] | (colors[3] << 8)};
    uint8_t p[4][4];
    for (int i = 0; i < 2; ++i) {
        const int r = e[i] >> 11, g = (e[i] >> 5) & 63, b = e[i] & 31;
        p[i][0] = uint8_t((r << 3) | (r >> 2));
        p[i][1] = uint8_t((g << 2) | (g >> 4));
        p[i][2] = uint8_t((b << 3) | (b >> 2));
        p[i][3] = 255;
    }
    const bool four = which != 1 || e[0] > e[1];
    for (int c = 0; c < 3; ++c) {
        const int a = p[0][c], b = p[1][c];
        p[2][c] = uint8_t(four ? (2 * a + b + 1) / 3 : (a + b) / 2);
        p[3][c] = uint8_t(four ? (a + 2 * b + 1) / 3 : 0);
    }
    p[2][3] = 255;
    p[3][3] = four ? 255 : 0;
    for (int t = 0; t < 16; ++t) std::memcpy(out[t], p[(colors[4 + t / 4] >> ((t % 4) * 2)) & 3], 4);
    if (which == 2)
        for (int t = 0; t < 16; ++t) out[t][3] = uint8_t(((block[t / 2] >> ((t % 2) * 4)) & 15) * 17);
    if (which == 3) decode_bc4(block, false, &out[0][3], 4);
#endif
}

#if defined(PNT_ARM64_NEON)
namespace {
template <int Lane>
inline void store_lane_u8(uint8_t* p, uint8x16_t v) {
    vst1q_lane_u8(p, v, Lane);
}
template <int Step, size_t... Is>
inline void store_bc4_strided_fixed(uint8_t* out, uint8x16_t vals, std::index_sequence<Is...>) {
    (store_lane_u8<int(Is)>(out + Is * Step, vals), ...);
}
template <size_t... Is>
inline void store_bc4_strided_var(uint8_t* out, int step, uint8x16_t vals, std::index_sequence<Is...>) {
    (store_lane_u8<int(Is)>(out + int(Is) * step, vals), ...);
}
}  // namespace
#endif

void decode_bc4(const uint8_t block[8], bool is_signed, uint8_t* out, int step) {
#if defined(PNT_ARM64_NEON)
    const uint8x16_t vals = decode_bc4_vec(block, is_signed);
    if (step == 1) {
        vst1q_u8(out, vals);
        return;
    }
    if (step == 2) {
        store_bc4_strided_fixed<2>(out, vals, std::make_index_sequence<16>{});
        return;
    }
    store_bc4_strided_var(out, step, vals, std::make_index_sequence<16>{});
#else
    int v[8] = {block[0], block[1]};
    if (is_signed)
        for (int i = 0; i < 2; ++i) v[i] = v[i] == 0x80 ? -127 : int8_t(v[i]);
    const int n = v[0] > v[1] ? 7 : 5;
    for (int i = 1; i < n; ++i) {
        const int s = (n - i) * v[0] + i * v[1];
        v[i + 1] = (s + (s < 0 ? -n : n) / 2) / n;
    }
    if (n == 5) v[6] = is_signed ? -127 : 0, v[7] = is_signed ? 127 : 255;
    const uint64_t bits = read_le48(block + 2);
    for (int t = 0; t < 16; ++t) out[t * step] = uint8_t(v[(bits >> (3 * t)) & 7]);
#endif
}

}  // namespace bptc
