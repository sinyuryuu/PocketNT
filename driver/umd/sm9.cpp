#include "sm9.hpp"

#include <math.h>
#include <string.h>

#include <algorithm>
#include <functional>
#include <mutex>

namespace sm9 {

u32 link(u32 usage, u32 index) {
    if (usage == Position || usage == PositionT) return index ? kNoLink : 0;
    if (usage == Color && index < 2) return kColor + index;
    if (usage == TexCoord && index < 16) return kTexCoord + index;
    if (usage == Fog && !index) return kFog;
    if (usage == PointSize && !index) return kSize;
    static std::mutex mu;
    static std::vector<u32> seen;
    std::lock_guard l(mu);
    const u32 what = usage << 8 | index;
    for (size_t i = 0; i < seen.size(); ++i)
        if (seen[i] == what) return kOther + u32(i);
    if (seen.size() == kClip - kOther) return kNoLink;
    seen.push_back(what);
    return kOther + u32(seen.size()) - 1;
}

namespace {

// Direct3D 11's bytecode, as gpu/dxbc.cpp numbers it.
enum Code : u32 {
    ADD = 0, AND = 1, BREAK = 2, BREAKC = 3, DERIV_RTX = 11, DERIV_RTY = 12, DISCARD = 13, DIV = 14, DP2 = 15, DP3 = 16, DP4 = 17, ELSE = 18,
    EMIT = 19, ENDIF = 21, ENDLOOP = 22, EQ = 24, EXP = 25, FRC = 26, FTOI = 27, GE = 29, IADD = 30, IF = 31, IGE = 33, ITOF = 43, LOG = 47,
    LOOP = 48, LT = 49, MAD = 50, MIN = 51, MAX = 52, MOV = 54, MOVC = 55, MUL = 56, NE = 57, NOT = 59, OR = 60, RET = 62, ROUND_NE = 64,
    ROUND_NI = 65, RSQ = 68, SAMPLE = 69, SAMPLE_L = 72, SAMPLE_D = 73, SAMPLE_B = 74, SINCOS = 77, UTOF = 86, DCL_RESOURCE = 88, DCL_CONSTANT_BUFFER,
    DCL_SAMPLER, DCL_GS_OUTPUT_TOPOLOGY = 92, DCL_GS_INPUT, DCL_MAX_VERTICES, DCL_INPUT, DCL_INPUT_SGV, DCL_INPUT_SIV, DCL_INPUT_PS,
    DCL_INPUT_PS_SGV, DCL_INPUT_PS_SIV, DCL_OUTPUT, DCL_OUTPUT_SGV, DCL_OUTPUT_SIV, DCL_TEMPS, DCL_INDEXABLE_TEMP, DCL_GLOBAL_FLAGS, RCP = 129,
};
enum Type : u32 { TEMP = 0, INPUT = 1, OUTPUT = 2, INDEXABLE = 3, IMMEDIATE = 4, SAMPLER = 6, RESOURCE = 7, CONSTANTS = 8, OUTPUT_DEPTH = 12 };
enum Name : u32 { N_POSITION = 1, N_CLIP = 2, N_VERTEX_ID = 6, N_FRONT_FACE = 9 };
enum Interpolation : u32 { Constant = 1, Smooth = 2, Straight = 4 };

struct Relative { bool on = false; u32 temp = 0, comp = 0; };
struct Src {
    u32 type = TEMP, dims = 1, at[2] = {};
    Relative rel;                          // added to the last of `at`
    u8 swizzle[4] = {0, 1, 2, 3};
    bool neg = false, abs = false;
    float imm[4] = {};

    Src of(int a, int b, int c, int d) const {
        Src s = *this;
        const int k[4] = {a, b, c, d};
        for (int i = 0; i < 4; ++i) s.swizzle[i] = swizzle[k[i]];
        return s;
    }
    Src all(int a) const { return of(a, a, a, a); }
    Src operator-() const {
        Src s = *this;
        s.neg = !neg;
        return s;
    }
    Src size() const {
        Src s = *this;
        s.neg = false, s.abs = true;
        return s;
    }
};
struct Dst { u32 temp = 0, mask = 0xF; bool sat = false; };

Src temp(u32 n) { Src s; s.at[0] = n; return s; }
Src number(float a, float b, float c, float d) { Src s; s.type = IMMEDIATE, s.dims = 0; s.imm[0] = a, s.imm[1] = b, s.imm[2] = c, s.imm[3] = d; return s; }
Src number(float a) { return number(a, a, a, a); }
Src whole(int a) { float f; memcpy(&f, &a, 4); return number(f); }
Src constant(u32 buffer, u32 n) { Src s; s.type = CONSTANTS, s.dims = 2, s.at[0] = buffer, s.at[1] = n; return s; }
Src input(u32 n) { Src s; s.type = INPUT, s.at[0] = n; return s; }

constexpr float kMost = 3.402823466e38f;

class Asm {
public:
    std::vector<u32> head, body;
    u32 temps = 0;
    u32 fresh() { return temps++; }

    void dst(std::vector<u32>& o, u32 type, u32 n, u32 mask) { o.push_back(2 | mask << 4 | type << 12 | 1 << 20), o.push_back(n); }
    void src(std::vector<u32>& o, const Src& s) {
        u32 t = 2 | 1 << 2 | s.type << 12 | s.dims << 20;
        for (int i = 0; i < 4; ++i) t |= u32(s.swizzle[i]) << (4 + 2 * i);
        if (s.type == IMMEDIATE) {
            o.push_back(2 | IMMEDIATE << 12);
            for (int i = 0; i < 4; ++i) {
                float f = s.imm[s.swizzle[i]];
                if (s.abs) f = fabsf(f);
                if (s.neg) f = -f;
                u32 x;
                memcpy(&x, &f, 4);
                o.push_back(x);
            }
            return;
        }
        if (s.rel.on) t |= 3u << (22 + 3 * (s.dims - 1));
        const bool more = s.neg || s.abs;
        o.push_back(t | (more ? 1u << 31 : 0));
        if (more) o.push_back(1 | (u32(s.neg) | u32(s.abs) << 1) << 6);
        for (u32 i = 0; i < s.dims; ++i) {
            o.push_back(s.at[i]);
            if (s.rel.on && i == s.dims - 1) o.push_back(2 | 2 << 2 | s.rel.comp << 4 | TEMP << 12 | 1 << 20), o.push_back(s.rel.temp);
        }
    }
    void close(std::vector<u32>& o, size_t from) { o[from] |= u32(o.size() - from) << 24; }
    template <typename... S>
    void op(u32 code, Dst d, const S&... s) {
        const size_t at = body.size();
        body.push_back(code | u32(d.sat) << 13);
        dst(body, TEMP, d.temp, d.mask);
        (src(body, s), ...);
        close(body, at);
    }
    void sincos(u32 sine, u32 cosine, const Src& s) {
        const size_t at = body.size();
        body.push_back(SINCOS);
        dst(body, TEMP, sine, 0xF), dst(body, TEMP, cosine, 0xF), src(body, s);
        close(body, at);
    }
    void put(u32 type, u32 n, u32 mask, const Src& s) {
        const size_t at = body.size();
        body.push_back(MOV);
        dst(body, type, n, mask), src(body, s);
        close(body, at);
    }
    void put_depth(const Src& s) {
        const size_t at = body.size();
        body.push_back(MOV);
        body.push_back(1 | OUTPUT_DEPTH << 12);
        src(body, s.all(0));
        close(body, at);
    }
    void plain(u32 code) { body.push_back(code | 1 << 24); }
    void when(u32 code, bool nonzero, const Src& s) {  // IF, BREAKC, DISCARD
        const size_t at = body.size();
        body.push_back(code | u32(nonzero) << 18);
        Src one = s;
        u32 t = 2 | 2 << 2 | u32(one.swizzle[0]) << 4 | one.type << 12 | one.dims << 20;
        body.push_back(t);
        for (u32 i = 0; i < one.dims; ++i) body.push_back(one.at[i]);
        close(body, at);
    }
    void sample(u32 code, Dst d, const Src& at, u32 n, const Src* a = nullptr, const Src* b = nullptr) {
        const size_t from = body.size();
        body.push_back(code | u32(d.sat) << 13);
        dst(body, TEMP, d.temp, d.mask);
        src(body, at);
        Src t;
        t.type = RESOURCE, t.at[0] = n;
        src(body, t);
        body.push_back(SAMPLER << 12 | 1 << 20), body.push_back(n);
        if (a) src(body, *a);
        if (b) src(body, *b);
        close(body, from);
    }

    void declare(u32 code, u32 type, u32 n, u32 mask, int name = 0) {
        const size_t at = head.size();
        head.push_back(code);
        dst(head, type, n, mask);
        if (name) head.push_back(u32(name));
        close(head, at);
    }
    void declare_buffer(u32 slot, u32 n, bool relative) {
        const size_t at = head.size();
        head.push_back(DCL_CONSTANT_BUFFER | u32(relative) << 11);
        head.push_back(2 | 1 << 2 | 0xE4 << 4 | CONSTANTS << 12 | 2 << 20), head.push_back(slot), head.push_back(n);
        close(head, at);
    }
    void declare_texture(u32 n, u32 dim) {
        size_t at = head.size();
        head.push_back(DCL_RESOURCE | dim << 11);
        head.push_back(RESOURCE << 12 | 1 << 20), head.push_back(n), head.push_back(0x5555);
        close(head, at);
        at = head.size();
        head.push_back(DCL_SAMPLER);
        head.push_back(SAMPLER << 12 | 1 << 20), head.push_back(n);
        close(head, at);
    }
    void declare_indexable(u32 n, u32 count) { head.push_back(DCL_INDEXABLE_TEMP | 4 << 24), head.push_back(n), head.push_back(count), head.push_back(4); }
    void declare_number(u32 code, u32 n) { head.push_back(code | 2 << 24), head.push_back(n); }

    std::vector<u32> whole_shader(u32 stage) {
        std::vector<u32> all{stage << 16 | 0x50, 0};
        if (temps) declare_number(DCL_TEMPS, temps);
        all.insert(all.end(), head.begin(), head.end());
        all.insert(all.end(), body.begin(), body.end());
        all.push_back(RET | 1 << 24);
        all[1] = u32(all.size());
        return all;
    }
};

// ---- Direct3D 9's bytecode ----

enum Op9 : u32 {
    oNOP, oMOV, oADD, oSUB, oMAD, oMUL, oRCP, oRSQ, oDP3, oDP4, oMIN, oMAX, oSLT, oSGE, oEXP, oLOG, oLIT, oDST, oLRP, oFRC, oM4x4, oM4x3, oM3x4,
    oM3x3, oM3x2, oCALL, oCALLNZ, oLOOP, oRET, oENDLOOP, oLABEL, oDCL, oPOW, oCRS, oSGN, oABS, oNRM, oSINCOS, oREP, oENDREP, oIF, oIFC, oELSE,
    oENDIF, oBREAK, oBREAKC, oMOVA, oDEFB, oDEFI, oTEXCOORD = 64, oTEXKILL, oTEX, oTEXBEM, oTEXBEML, oTEXREG2AR, oTEXREG2GB, oTEXM3x2PAD,
    oTEXM3x2TEX, oTEXM3x3PAD, oTEXM3x3TEX, oTEXM3x3SPEC = 76, oTEXM3x3VSPEC, oEXPP, oLOGP, oCND, oDEF, oTEXREG2RGB, oTEXDP3TEX, oTEXM3x2DEPTH,
    oTEXDP3, oTEXM3x3, oTEXDEPTH, oCMP, oBEM, oDP2ADD, oDSX, oDSY, oTEXLDD, oSETP, oTEXLDL, oBREAKP, oPHASE = 0xFFFD, oCOMMENT, oEND,
};
enum Reg9 : u32 {
    rTEMP, rINPUT, rCONST, rADDR, rRASTOUT, rATTROUT, rOUTPUT, rINT, rCOLOROUT, rDEPTHOUT, rSAMPLER, rCONST2, rCONST3, rCONST4, rBOOL, rLOOP,
    rHALF, rMISC, rLABEL, rPREDICATE, rTEXTURE = rADDR,
};
u32 type9(u32 t) { return (t >> 28 & 7) | (t >> 8 & 0x18); }
u32 num9(u32 t) {
    const u32 n = t & 0x7FF, k = type9(t);
    return k == rCONST2 ? n + 2048 : k == rCONST3 ? n + 4096 : k == rCONST4 ? n + 6144 : n;
}
bool constant9(u32 t) { const u32 k = type9(t); return k == rCONST || (k >= rCONST2 && k <= rCONST4); }

struct Instruction {
    u32 op, token;
    const u32* p;    // its parameters
    u32 n;
    u32 at, next;    // where it is, and the one after it
};
// From one instruction to the next. False at the end.
bool fetch(const Shader& s, u32 at, Instruction& i) {
    const auto& c = s.code;
    if (at >= c.size()) return false;
    i.token = c[at], i.op = i.token & 0xFFFF, i.at = at;
    if (i.op == oEND) return false;
    if (i.op == oCOMMENT) i.n = i.token >> 16 & 0x7FFF;
    else if (s.version >= 0x200) i.n = i.token >> 24 & 0xF;
    else if (i.op == oDEF) i.n = 5;
    else for (i.n = 0; at + 1 + i.n < c.size() && c[at + 1 + i.n] >> 31;) ++i.n;
    i.p = c.data() + at + 1;
    i.next = at + 1 + i.n;
    return i.next <= c.size();
}

}  // namespace

bool scan(const u32* code, u32 words, Shader& s) {
    if (words < 2 || (code[0] >> 16 != 0xFFFE && code[0] >> 16 != 0xFFFF)) return false;
    s.code.assign(code, code + words);
    s.pixel = code[0] >> 16 == 0xFFFF;
    s.version = code[0] & 0xFFFF;
    if (s.version < 0x101 || s.version > 0x3FF) return false;
    if (s.pixel && s.version < 0x200) s.targets = 1;
    Instruction i;
    auto use = [&](u32 t, bool writes, u32 rows = 1) {
        const u32 n = num9(t), k = type9(t);
        if (constant9(t)) {
            for (u32 r = n; r < n + rows; ++r)
                if (!s.constants.count(r)) s.floats = std::max(s.floats, r + 1);
            if (t >> 13 & 1) s.relative = true;
        } else if (k == rCOLOROUT) s.targets |= 1u << n;
        else if (!s.pixel && writes) {
            if (k == rRASTOUT) s.writes |= n == 0 ? 1u : n == 1 ? 1u << kFog : 1u << kSize;
            if (k == rATTROUT) s.writes |= 1u << (kColor + n);
            if (k == rOUTPUT && s.version < 0x300) s.writes |= 1u << (kTexCoord + n);
        } else if (s.pixel && s.version < 0x300) {
            if (k == rINPUT) s.reads |= 1u << (kColor + n);
            if (k == rTEXTURE && n < 8) s.reads |= 1u << (kTexCoord + n);
        }
    };
    for (u32 at = 1; fetch(s, at, i); at = i.next) {
        if (i.op == oCOMMENT || i.op == oNOP || i.op == oPHASE) continue;
        if (i.op == oDCL && i.n >= 2) {
            const u32 k = type9(i.p[1]), n = num9(i.p[1]), usage = i.p[0] & 0x1F, index = i.p[0] >> 16 & 0xF;
            if (k == rSAMPLER) s.samplers |= 1u << n;
            else if (k == rINPUT && !s.pixel) s.inputs.push_back({u8(usage), u8(index), u8(n)});
            else if (s.version >= 0x300 && k != rMISC)
                if (const u32 l = link(usage, index); l != kNoLink) (s.pixel ? s.reads : s.writes) |= 1u << l;
            if (s.pixel && s.version < 0x300) use(i.p[1], false);
            continue;
        }
        if (i.op == oDEF && i.n >= 5) {
            float f[4];
            memcpy(f, i.p + 1, 16);
            s.constants[num9(i.p[0])] = {f[0], f[1], f[2], f[3]};
            continue;
        }
        if (i.op == oDEFI && i.n >= 5) { s.ints[num9(i.p[0])] = {int(i.p[1]), int(i.p[2]), int(i.p[3]), int(i.p[4])}; continue; }
        if (i.op == oDEFB && i.n >= 2) { s.bools[num9(i.p[0])] = i.p[1] != 0; continue; }
        const u32 rows = i.op == oM4x4 || i.op == oM3x4 ? 4 : i.op == oM4x3 || i.op == oM3x3 ? 3 : i.op == oM3x2 ? 2 : 1;
        for (u32 k = 0; k < i.n; ++k) {
            const u32 t = i.p[k];
            if (!(t >> 31)) continue;
            use(t, k == 0, k == 2 ? rows : 1);
            if (type9(t) == rSAMPLER) s.samplers |= 1u << num9(t);
            if (s.version >= 0x200 && (t >> 13 & 1)) ++k;  // the register that is added
        }
        if (s.pixel && s.version < 0x200 && i.op >= oTEX && i.op != oEXPP && i.op != oLOGP && i.op != oCND && i.op != oCMP && i.op != oBEM && i.op != oTEXDP3 && i.op != oTEXM3x3 &&
            i.op != oTEXDEPTH && i.op != oTEXM3x2PAD && i.op != oTEXM3x3PAD && i.op != oTEXM3x2DEPTH && i.n)
            s.samplers |= 1u << num9(i.p[0]);
    }
    return true;
}

namespace {

class Translator {
public:
    Translator(const Shader& s, const VertexKey* v, const PixelKey* p) : s_(s), vk_(v), pk_(p) {}

    std::vector<u32> run() {
        const bool pixel = s_.pixel;
        u32 most = 0;
        Instruction i;
        for (u32 at = 1; fetch(s_, at, i); at = i.next) {
            if (i.op == oLABEL) labels_[num9(i.p[0])] = i.next;
            if (i.op == oCOMMENT || i.op == oDCL || i.op == oDEF || i.op == oDEFI || i.op == oDEFB) continue;
            for (u32 k = 0; k < i.n; ++k) {
                const u32 t = i.p[k];
                if (!(t >> 31)) continue;
                if (type9(t) == rTEMP) most = std::max(most, num9(t) + 1);
                if ((type9(t) == rINPUT || type9(t) == rOUTPUT) && (t >> 13 & 1)) (k || pixel ? in_by_number_ : out_by_number_) = true;
                if (s_.version >= 0x200 && (t >> 13 & 1)) ++k;
            }
        }
        a_.temps = most;
        pixel ? begin_pixel() : begin_vertex();
        for (u32 at = 1; fetch(s_, at, i); at = i.next) {
            if (i.op == oRET && s_.version >= 0x200) break;  // what follows are the functions
            if (i.op == oLABEL) break;
            step(i);
        }
        pixel ? end_pixel() : end_vertex();
        a_.declare_buffer(0, 256, s_.relative);
        a_.declare_buffer(1, kOwnEnd, false);
        return a_.whole_shader(pixel ? 0 : 1);
    }

private:
    const Shader& s_;
    const VertexKey* vk_;
    const PixelKey* pk_;
    Asm a_;
    std::map<u32, u32> labels_;
    bool in_by_number_ = false, out_by_number_ = false;
    std::map<u32, u32> out_;       // by register between the stages: the temp it is made in
    std::map<u32, u32> in_;        // by v#: the temp or the input it comes from
    std::map<u32, u32> tex_;       // t0 to t3 of models up to 1.3, once read
    u32 address_ = ~0u, loop_ = ~0u, predicate_ = ~0u, place_ = ~0u, face_ = ~0u, depth_ = ~0u;
    u32 color_[4] = {~0u, ~0u, ~0u, ~0u};
    std::vector<u32> pads_;        // rows that texm3x*pad has worked out
    std::vector<u32> counters_;    // of the loops we are in
    int depth_of_calls_ = 0;
    struct Part { u32 reg, mask, link; };

    u32 lazy(u32& n) { return n == ~0u ? n = a_.fresh() : n; }
    u32 made(u32 link) {
        auto [i, fresh] = out_.try_emplace(link);
        if (fresh) i->second = a_.fresh();
        return i->second;
    }

    // ---- what comes in and goes out ----

    void begin_vertex() {
        if (s_.version >= 0x300) {
            Instruction i;
            for (u32 at = 1; fetch(s_, at, i); at = i.next)
                if (i.op == oDCL && type9(i.p[1]) == rOUTPUT) {
                    const u32 l = link(i.p[0] & 0x1F, i.p[0] >> 16 & 0xF);
                    // Several values can be in one register: each is then told apart by its mask.
                    parts_.push_back({num9(i.p[1]), i.p[1] >> 16 & 0xF, l});
                }
            for (auto& p : parts_)
                if (!out_reg_.count(p.reg)) {
                    out_reg_[p.reg] = a_.fresh();
                    a_.op(MOV, {out_reg_[p.reg]}, number(0));
                }
        } else {
            for (u32 l = 0; l < 32; ++l)
                if (s_.writes >> l & 1) a_.op(MOV, {made(l)}, number(l == kFog ? 1.f : 0.f));
        }
        for (auto& x : s_.inputs) {
            a_.declare(DCL_INPUT, INPUT, x.reg, 0xF);
            const u8 kind = x.reg < 16 ? vk_->kinds[x.reg] : u8(AsIs);
            if (kind == AsIs) continue;
            const u32 t = a_.fresh();
            if (kind == Bgra) a_.op(MOV, {t}, input(x.reg).of(2, 1, 0, 3));
            else a_.op(kind == Unsigned ? UTOF : ITOF, {t}, input(x.reg));
            in_[x.reg] = t;
        }
    }
    std::vector<Part> parts_;
    std::map<u32, u32> out_reg_;

    void end_vertex() {
        std::map<u32, Src> last;
        if (s_.version >= 0x300) {
            for (auto& p : parts_) {
                if (p.link == kNoLink) continue;
                // A value's first component is where its mask begins only in what is written, not in what is read: both use the same.
                last[p.link] = temp(out_reg_[p.reg]);
            }
        } else {
            for (auto& [l, t] : out_) last[l] = temp(t);
        }
        const Src where = last.count(0) ? last[0] : number(0, 0, 0, 1);
        a_.declare(DCL_OUTPUT_SIV, OUTPUT, 0, 0xF, N_POSITION);
        a_.put(OUTPUT, 0, 0xF, where);
        for (u32 l = 1; l < kClip; ++l) {
            if (!(vk_->want >> l & 1)) continue;
            a_.declare(DCL_OUTPUT, OUTPUT, l, 0xF);
            if (!last.count(l)) {
                a_.put(OUTPUT, l, 0xF, number(l == kFog ? 1.f : 0.f));
                continue;
            }
            if (s_.version < 0x300 && (l == kColor || l == kColor + 1)) {  // these are between 0 and 1
                const u32 t = a_.fresh();
                a_.op(MOV, {t, 0xF, true}, last[l]);
                a_.put(OUTPUT, l, 0xF, temp(t));
            } else {
                a_.put(OUTPUT, l, 0xF, last[l]);
            }
        }
        planes(a_, vk_->planes, where);
    }

public:
    static void planes(Asm& a, u32 on, const Src& where) {
        for (u32 half = 0; half < 2; ++half) {
            const u32 mask = on >> (half * 4) & (half ? 3 : 15);
            if (!mask) continue;
            const u32 t = a.fresh();
            for (u32 i = 0; i < 4; ++i)
                if (mask >> i & 1) a.op(DP4, {t, 1u << i}, where, constant(1, kPlanes + half * 4 + i));
            a.declare(DCL_OUTPUT_SIV, OUTPUT, kClip + half, mask, N_CLIP);
            a.put(OUTPUT, kClip + half, mask, temp(t));
        }
    }

private:
    void begin_pixel() {
        Instruction i;
        std::map<u32, std::vector<Part>> of;  // v# to the registers between the stages: two values may share one
        if (s_.version >= 0x300) {
            for (u32 at = 1; fetch(s_, at, i); at = i.next)
                if (i.op == oDCL && type9(i.p[1]) == rINPUT) {
                    const u32 l = link(i.p[0] & 0x1F, i.p[0] >> 16 & 0xF);
                    of[num9(i.p[1])].push_back({0, i.p[1] >> 16 & 0xF, l});
                }
        }
        u32 reads = s_.reads;
        if (pk_->fog == VertexFog && s_.version < 0x300) reads |= 1u << kFog;
        for (u32 l = 1; l < kClip; ++l)
            if (reads >> l & 1) a_.declare(DCL_INPUT_PS | (pk_->flat && (l == kColor || l == kColor + 1) ? Constant : Smooth) << 11, INPUT, l, 0xF);
        for (auto& [v, all] : of) {
            const u32 l = all[0].link;
            pixel_in_[v] = l == kNoLink ? number(0) : input(l);
            if (all.size() == 1) continue;
            const u32 t = a_.fresh();
            for (auto& x : all) a_.op(MOV, {t, x.mask}, x.link == kNoLink ? number(0) : input(x.link));
            pixel_in_[v] = temp(t);
        }
        if (in_by_number_) {
            a_.declare_indexable(0, 32);
            for (auto& [v, from] : pixel_in_) {
                const size_t at = a_.body.size();
                a_.body.push_back(MOV);
                a_.body.push_back(2 | 0xF << 4 | INDEXABLE << 12 | 2 << 20), a_.body.push_back(0), a_.body.push_back(v);
                a_.src(a_.body, from);
                a_.close(a_.body, at);
            }
        }
        for (u32 k = 0; k < 4; ++k)
            if (s_.targets >> k & 1 && s_.version >= 0x200) a_.op(MOV, {lazy(color_[k])}, number(0));
        u32 dims = pk_->dims;
        if (s_.version >= 0x200)
            for (u32 at = 1; fetch(s_, at, i); at = i.next)
                if (i.op == oDCL && type9(i.p[1]) == rSAMPLER) {
                    const u32 n = num9(i.p[1]), kind = i.p[0] >> 27 & 0xF;  // 2 2D, 3 cube, 4 volume
                    dims = (dims & ~(3u << n * 2)) | (kind == 3 ? 1u : kind == 4 ? 2u : 0u) << n * 2;
                }
        dims_ = dims;
        textures();
    }
    std::map<u32, Src> pixel_in_;  // by v# of a pixel shader 3.0
    u32 dims_ = 0;
    void textures() {
        for (u32 n = 0; n < 16; ++n)
            if (s_.samplers >> n & 1) a_.declare_texture(n, (dims_ >> n * 2 & 3) == 1 ? 6 : (dims_ >> n * 2 & 3) == 2 ? 5 : 3);
    }

    void end_pixel() {
        if (s_.version < 0x200) color_[0] = 0, a_.temps = std::max(a_.temps, 1u);
        if (color_[0] != ~0u) {
            const Src c = temp(color_[0]);
            if (pk_->compare > 0 && pk_->compare < 8) {
                const u32 t = a_.fresh();
                const Src with = constant(1, kFogValues).all(3), alpha = c.all(3);
                switch (pk_->compare) {  // what is dropped
                case 1: a_.op(MOV, {t, 1}, whole(-1)); break;
                case 2: a_.op(GE, {t, 1}, alpha, with); break;
                case 3: a_.op(NE, {t, 1}, alpha, with); break;
                case 4: a_.op(LT, {t, 1}, with, alpha); break;
                case 5: a_.op(GE, {t, 1}, with, alpha); break;
                case 6: a_.op(EQ, {t, 1}, alpha, with); break;
                case 7: a_.op(LT, {t, 1}, alpha, with); break;
                }
                a_.when(DISCARD, true, temp(t));
            }
            if (pk_->fog && s_.version < 0x300) {
                const u32 f = a_.fresh();
                const Src v = constant(1, kFogValues);
                if (pk_->fog == VertexFog) {
                    a_.op(MOV, {f, 1, true}, input(kFog).all(0));
                } else {
                    const Src far = position().all(pk_->fog_w ? 3 : 2);
                    if (pk_->fog == Linear) {
                        a_.op(ADD, {f, 1}, v.all(1), -far);
                        a_.op(ADD, {f, 2}, v.all(1), -v.all(0));
                        a_.op(DIV, {f, 1, true}, temp(f).all(0), temp(f).all(1));
                    } else {
                        a_.op(MUL, {f, 1}, far, v.all(2));
                        if (pk_->fog == Exp2) a_.op(MUL, {f, 1}, temp(f).all(0), temp(f).all(0));
                        a_.op(MUL, {f, 1}, temp(f).all(0), number(-1.44269504f));
                        a_.op(EXP, {f, 1, true}, temp(f).all(0));
                    }
                }
                const Src fog = constant(1, kFogColor);
                a_.op(MOV, {color_[0], 0xF, true}, c);
                a_.op(ADD, {f, 14}, c.of(0, 0, 1, 2), -fog.of(0, 0, 1, 2));
                a_.op(MAD, {color_[0], 7}, temp(f).of(1, 2, 3, 3), temp(f).all(0), fog);
            }
        }
        for (u32 k = 0; k < 4; ++k)
            if (color_[k] != ~0u) a_.declare(DCL_OUTPUT, OUTPUT, k, 0xF), a_.put(OUTPUT, k, 0xF, temp(color_[k]));
        if (depth_ != ~0u) {
            a_.head.push_back(DCL_OUTPUT | 2 << 24), a_.head.push_back(1 | OUTPUT_DEPTH << 12);
            a_.put_depth(temp(depth_));
        }
    }
    Src position() {
        if (!placed_) a_.declare(DCL_INPUT_PS_SIV | Straight << 11, INPUT, 0, 0xF, N_POSITION), placed_ = true;
        return input(0);
    }
    bool placed_ = false;

    // ---- operands ----

    // A constant defined in the shader is a number; the others are in the buffers.
    Src from_constants(u32 n) {
        if (!s_.relative)
            if (auto i = s_.constants.find(n); i != s_.constants.end()) return number(i->second[0], i->second[1], i->second[2], i->second[3]);
        return constant(0, n);
    }
    Src bare(u32 t, const u32* rel) {
        const u32 n = num9(t), k = type9(t);
        if (constant9(t)) {
            if (!(t >> 13 & 1)) return from_constants(n);
            Src s = constant(0, n);
            s.rel = relative(rel);
            return s;
        }
        switch (k) {
        case rTEMP: return temp(n);
        case rINPUT:
            if (!s_.pixel) {
                if (auto i = in_.find(n); i != in_.end()) return temp(i->second);
                return input(n);
            }
            if (s_.version < 0x300) return input(kColor + n);
            if (in_by_number_) {
                Src s;
                s.type = INDEXABLE, s.dims = 2, s.at[0] = 0, s.at[1] = n;
                if (t >> 13 & 1) s.rel = relative(rel);
                return s;
            }
            if (auto i = pixel_in_.find(n); i != pixel_in_.end()) return i->second;
            return number(0);
        case rTEXTURE:
            if (!s_.pixel) return temp(lazy(address_));
            if (s_.version < 0x104)
                if (auto i = tex_.find(n); i != tex_.end()) return temp(i->second);
            return input(kTexCoord + n);
        case rPREDICATE: return temp(lazy(predicate_));
        case rLOOP: return temp(lazy(loop_));
        case rINT:
            if (auto i = s_.ints.find(n); i != s_.ints.end()) {
                float f[4];
                memcpy(f, i->second.data(), 16);
                return number(f[0], f[1], f[2], f[3]);
            }
            return constant(1, kInts + n);
        case rBOOL:
            if (auto i = s_.bools.find(n); i != s_.bools.end()) return whole(i->second);
            return constant(1, kBools + n / 4).all(int(n % 4));
        case rMISC:
            if (n == 0) {
                if (place_ == ~0u) {
                    a_.op(MOV, {lazy(place_)}, number(0));
                    a_.op(ADD, {place_, 3}, position(), number(-0.5f));
                }
                return temp(place_);
            }
            if (face_ == ~0u) {
                a_.declare(DCL_INPUT_PS_SGV | Constant << 11, INPUT, 31, 1, N_FRONT_FACE);
                Src s = input(31).all(0);
                a_.op(MOVC, {lazy(face_)}, s, number(1), number(-1));
            }
            return temp(face_);
        case rRASTOUT: case rATTROUT: case rOUTPUT: case rCOLOROUT: return temp(target(t).temp);
        }
        return number(0);
    }
    Relative relative(const u32* rel) {
        if (!rel) return {true, lazy(address_), 0};  // model 1.1: always a0.x
        const u32 k = type9(*rel);
        return {true, k == rLOOP ? lazy(loop_) : lazy(address_), k == rLOOP ? 0 : *rel >> 16 & 3};
    }
    Src source(u32 t, const u32* rel) {
        Src s = bare(t, rel);
        Src r = s.of(int(t >> 16 & 3), int(t >> 18 & 3), int(t >> 20 & 3), int(t >> 22 & 3));
        const u32 mod = t >> 24 & 0xF;
        auto worked = [&](auto make) {
            const u32 n = a_.fresh();
            make(n);
            return temp(n);
        };
        switch (mod) {
        case 1: return -r;
        case 2: case 3: r = worked([&](u32 n) { a_.op(ADD, {n}, r, number(-0.5f)); }); return mod == 3 ? -r : r;
        case 4: case 5: r = worked([&](u32 n) { a_.op(MAD, {n}, r, number(2), number(-1)); }); return mod == 5 ? -r : r;
        case 6: return worked([&](u32 n) { a_.op(ADD, {n}, -r, number(1)); });
        case 7: case 8: r = worked([&](u32 n) { a_.op(ADD, {n}, r, r); }); return mod == 8 ? -r : r;
        case 9: case 10: return worked([&](u32 n) { a_.op(MOV, {n}, r), a_.op(DIV, {n, 3}, r, s.all(mod == 9 ? 2 : 3)); });
        case 11: return r.size();
        case 12: return -r.size();
        }
        return r;
    }
    Dst target(u32 t) {
        const u32 n = num9(t), k = type9(t);
        Dst d{0, t >> 16 & 0xF};
        switch (k) {
        case rTEMP: d.temp = n; break;
        case rADDR:
            if (!s_.pixel) d.temp = lazy(address_);
            else {
                auto [i, fresh] = tex_.try_emplace(n);
                if (fresh) i->second = a_.fresh();
                d.temp = i->second;
            }
            break;
        case rRASTOUT:
            d.temp = made(n == 0 ? 0 : n == 1 ? kFog : kSize);
            if (n) d.mask = 1;
            break;
        case rATTROUT: d.temp = made(kColor + n); break;
        case rOUTPUT:
            if (s_.version < 0x300) d.temp = made(kTexCoord + n);
            else {
                auto [i, fresh] = out_reg_.try_emplace(n);
                if (fresh) i->second = a_.fresh();
                d.temp = i->second;
            }
            break;
        case rCOLOROUT: d.temp = lazy(color_[n & 3]); break;
        case rDEPTHOUT: d.temp = lazy(depth_), d.mask = 1; break;
        case rPREDICATE: d.temp = lazy(predicate_); break;
        case rLOOP: d.temp = lazy(loop_); break;
        default: d.temp = a_.fresh();
        }
        return d;
    }

    // ---- instructions ----

    void compare(u32 how, Dst d, const Src& a, const Src& b) {
        switch (how) {
        case 1: a_.op(LT, d, b, a); break;
        case 2: a_.op(EQ, d, a, b); break;
        case 3: a_.op(GE, d, a, b); break;
        case 4: a_.op(LT, d, a, b); break;
        case 5: a_.op(NE, d, a, b); break;
        case 6: a_.op(GE, d, b, a); break;
        default: a_.op(MOV, d, whole(-1));
        }
    }
    void kill(const Src& s, bool all4) {
        const u32 t = a_.fresh();
        a_.op(LT, {t}, s, number(0));
        a_.op(OR, {t, 1}, temp(t).all(0), temp(t).all(1));
        a_.op(OR, {t, 1}, temp(t).all(0), temp(t).all(2));
        if (all4) a_.op(OR, {t, 1}, temp(t).all(0), temp(t).all(3));
        a_.when(DISCARD, true, temp(t));
    }
    void call(u32 n) {
        auto i = labels_.find(n);
        if (i == labels_.end() || depth_of_calls_ > 4) return;
        ++depth_of_calls_;
        Instruction x;
        for (u32 at = i->second; fetch(s_, at, x) && x.op != oRET && x.op != oLABEL; at = x.next) step(x);
        --depth_of_calls_;
    }

    void step(const Instruction& i) {
        if (i.op == oCOMMENT || i.op == oNOP || i.op == oDCL || i.op == oDEF || i.op == oDEFI || i.op == oDEFB || i.op == oPHASE || i.op == oLABEL) return;
        // Apart: what is written, whether at all, and what is read.
        struct Parameter { u32 t; const u32* rel; };
        std::vector<Parameter> p;
        const u32* predicate = nullptr;
        const bool writes = !(i.op == oTEXKILL || (i.op >= oCALL && i.op <= oENDLOOP) || (i.op >= oREP && i.op <= oBREAKC) || i.op == oBREAKP);
        for (u32 k = 0; k < i.n; ++k) {
            Parameter x{i.p[k], nullptr};
            if (s_.version >= 0x200 && (x.t >> 13 & 1) && k + 1 < i.n) x.rel = i.p + ++k;
            p.push_back(x);
            if (k == 0 && writes && (i.token >> 28 & 1) && i.n > 1) predicate = i.p + ++k;
        }
        auto s = [&](size_t n) { return n < p.size() ? source(p[n].t, p[n].rel) : number(0); };
        const u32 how = i.token >> 16 & 7;
        if (!writes) return control(i.op, how, i, s, p.empty() ? 0 : p[0].t);
        if (p.empty()) return;

        const Dst real = target(p[0].t);
        const int shift = int(p[0].t >> 24 & 0xF) - (p[0].t >> 24 & 8 ? 16 : 0);
        const bool sat = p[0].t >> 20 & 1, aside = predicate || shift || (p[0].t >> 13 & 1);
        Dst d = real;
        d.sat = sat && !shift;
        // Sources may be the target itself, in instructions of several steps: those work elsewhere and end with a mov.
        if (aside) d.temp = a_.fresh();
        write(i, d, s, p.size() > 2 ? p[2].t : 0, p[0].t, p.size() > 2 ? p[2].rel : nullptr);
        if (shift) a_.op(MUL, {d.temp, d.mask, sat}, temp(d.temp), number(ldexpf(1, shift)));
        if (predicate) {
            const u32 q = *predicate;
            Src when = temp(lazy(predicate_)).of(int(q >> 16 & 3), int(q >> 18 & 3), int(q >> 20 & 3), int(q >> 22 & 3));
            const bool no = (q >> 24 & 0xF) == 13;
            const Src fresh = temp(d.temp), old = temp(real.temp);
            a_.op(MOVC, {real.temp, real.mask}, when, no ? old : fresh, no ? fresh : old);
        } else if (aside) {
            a_.op(MOV, {real.temp, real.mask}, temp(d.temp));
        }
    }

    template <typename S>
    void control(u32 op, u32 how, const Instruction& i, S& s, u32 first) {
        auto truth = [&](u32 n) {  // of a bool or the predicate, where a `not` may be
            Src x = s(n);
            const u32 t = a_.fresh();
            a_.op(MOV, {t, 1}, x);
            return temp(t);
        };
        auto isnt = [](u32 t) { return (t >> 24 & 0xF) == 13; };
        switch (op) {
        case oTEXKILL:
            // Of model 1.x: the coordinates; later a register, of which only the parts in the mask count.
            if (s_.version < 0x200) kill(type9(first) == rTEXTURE ? input(kTexCoord + num9(first)) : temp(num9(first)), false);
            else {
                const u32 mask = first >> 16 & 0xF;
                Src x = bare(first, nullptr);
                int k[4] = {}, last = 0;
                for (int c = 0; c < 4; ++c) k[c] = mask >> c & 1 ? last = c : last;
                if (!(mask & 1)) for (int c = 0; c < 4 && !(mask >> c & 1); ++c) k[c] = __builtin_ctz(mask | 16) & 3;
                kill(x.of(k[0], k[1], k[2], k[3]), true);
            }
            break;
        case oCALL: call(num9(first)); break;
        case oCALLNZ:
            a_.when(IF, !isnt(i.p[1]), truth(1));
            call(num9(first));
            a_.plain(ENDIF);
            break;
        case oIF: a_.when(IF, !isnt(first), truth(0)); break;
        case oIFC: case oBREAKC: {
            const u32 t = a_.fresh();
            const Src x = s(0), y = s(1);
            compare(how, {t, 1}, x, y);
            a_.when(op == oIFC ? IF : BREAKC, true, temp(t));
            break;
        }
        case oBREAKP: a_.when(BREAKC, !isnt(first), truth(0)); break;
        case oELSE: a_.plain(ELSE); break;
        case oENDIF: a_.plain(ENDIF); break;
        case oBREAK: a_.plain(BREAK); break;
        case oLOOP: case oREP: {
            // The counter goes down. aL is the loop's own: one outside has its value again afterwards.
            const u32 c = a_.fresh();
            const Src n = op == oLOOP ? s(1) : s(0);
            a_.op(MOV, {c}, n);  // x: rounds left, y: where aL begins, z: its step, w: the outer aL
            if (op == oLOOP) {
                a_.op(MOV, {c, 8}, temp(lazy(loop_)).all(0));
                a_.op(MOV, {loop_}, temp(c).all(1));
            }
            a_.plain(LOOP);
            const u32 t = a_.fresh();
            a_.op(IGE, {t, 1}, whole(0), temp(c).all(0));
            a_.when(BREAKC, true, temp(t));
            counters_.push_back(c);
            break;
        }
        case oENDLOOP: case oENDREP: {
            if (counters_.empty()) break;
            const u32 c = counters_.back();
            counters_.pop_back();
            a_.op(IADD, {c, 1}, temp(c).all(0), whole(-1));
            if (op == oENDLOOP) a_.op(IADD, {loop_}, temp(loop_), temp(c).all(2));
            a_.plain(ENDLOOP);
            if (op == oENDLOOP) a_.op(MOV, {loop_}, temp(c).all(3));
            break;
        }
        }
    }

    void sample(Dst d, Src at, u32 n, u32 swizzle, u32 how, const Src* a = nullptr, const Src* b = nullptr) {
        const u32 t = a_.fresh();
        if (how == 1) {  // divided by the fourth
            const u32 c = a_.fresh();
            a_.op(DIV, {c}, at, at.all(3));
            at = temp(c);
        }
        const Src w = at.all(3);
        if (!s_.pixel) {
            const Src none = number(0);
            a_.sample(SAMPLE_L, {t}, at, n, how == 3 ? &w : &none);
        } else if (how == 2) a_.sample(SAMPLE_B, {t}, at, n, &w);
        else if (how == 3) a_.sample(SAMPLE_L, {t}, at, n, &w);
        else if (how == 4) a_.sample(SAMPLE_D, {t}, at, n, a, b);
        else a_.sample(SAMPLE, {t}, at, n);
        a_.op(MOV, d, temp(t).of(int(swizzle & 3), int(swizzle >> 2 & 3), int(swizzle >> 4 & 3), int(swizzle >> 6 & 3)));
    }
    // Coordinates of models up to 1.3, which are divided if a state says so.
    void sample_old(Dst d, const Src& at, u32 n) { sample(d, at, n, 0xE4, 0); }

    template <typename S>
    void write(const Instruction& i, Dst d, S& s, u32 second, u32 to, const u32* second_rel) {
        auto rows = [&](int n, bool four) {
            const Src v = s(1);
            const u32 t = a_.fresh();
            for (int r = 0; r < n; ++r) a_.op(four ? DP4 : DP3, {t, 1u << r}, v, source(second + u32(r), second_rel));
            a_.op(MOV, {d.temp, d.mask & ((1u << n) - 1), d.sat}, temp(t));
        };
        const u32 n = num9(to);
        auto coordinates = [&](u32 k) { return input(kTexCoord + k); };
        switch (i.op) {
        case oMOV:
            if (type9(to) == rADDR && !s_.pixel) {
                const u32 t = a_.fresh();
                a_.op(ROUND_NI, {t}, s(1)), a_.op(FTOI, d, temp(t));
            } else a_.op(MOV, d, s(1));
            break;
        case oMOVA: {
            const u32 t = a_.fresh();
            a_.op(ROUND_NE, {t}, s(1)), a_.op(FTOI, d, temp(t));
            break;
        }
        case oADD: { const Src a = s(1), b = s(2); a_.op(ADD, d, a, b); break; }
        case oSUB: { const Src a = s(1), b = s(2); a_.op(ADD, d, a, -b); break; }
        case oMAD: { const Src a = s(1), b = s(2), c = s(3); a_.op(MAD, d, a, b, c); break; }
        case oMUL: { const Src a = s(1), b = s(2); a_.op(MUL, d, a, b); break; }
        case oMIN: { const Src a = s(1), b = s(2); a_.op(MIN, d, a, b); break; }
        case oMAX: { const Src a = s(1), b = s(2); a_.op(MAX, d, a, b); break; }
        case oDP3: { const Src a = s(1), b = s(2); a_.op(DP3, d, a, b); break; }
        case oDP4: { const Src a = s(1), b = s(2); a_.op(DP4, d, a, b); break; }
        case oDP2ADD: {
            const Src a = s(1), b = s(2), c = s(3);
            const u32 t = a_.fresh();
            a_.op(DP2, {t, 1}, a, b), a_.op(ADD, d, temp(t).all(0), c.all(0));
            break;
        }
        case oRCP: case oRSQ: {  // of nothing: the largest number there is
            const Src a = s(1).all(0);
            const u32 t = a_.fresh();
            a_.op(i.op == oRCP ? RCP : RSQ, {t, 1}, i.op == oRCP ? a : a.size());
            a_.op(MIN, {t, 1}, temp(t).all(0), number(kMost));
            if (i.op == oRCP) a_.op(MAX, {t, 1}, temp(t).all(0), number(-kMost));
            a_.op(MOV, d, temp(t).all(0));
            break;
        }
        case oSLT: case oSGE: {
            const Src a = s(1), b = s(2);
            const u32 t = a_.fresh();
            a_.op(i.op == oSLT ? LT : GE, {t}, a, b), a_.op(AND, d, temp(t), number(1));
            break;
        }
        case oEXP: a_.op(EXP, d, s(1).all(0)); break;
        case oEXPP:
            if (s_.version >= 0x200) { a_.op(EXP, d, s(1).all(0)); break; }
            {
                const Src a = s(1).all(0);
                const u32 t = a_.fresh();
                a_.op(ROUND_NI, {t, 1}, a), a_.op(EXP, {t, 1}, temp(t).all(0));
                a_.op(FRC, {t, 2}, a), a_.op(EXP, {t, 4}, a), a_.op(MOV, {t, 8}, number(1));
                a_.op(MOV, d, temp(t));
            }
            break;
        case oLOG: case oLOGP: {
            const Src a = s(1).all(0).size();
            const u32 t = a_.fresh();
            a_.op(LOG, {t, 1}, a), a_.op(MAX, {t, 1}, temp(t).all(0), number(-kMost));
            if (i.op == oLOGP && s_.version < 0x200) {  // its exponent, its fraction, and both
                a_.op(MOV, {t, 4}, temp(t).all(0));
                a_.op(ROUND_NI, {t, 1}, temp(t).all(2)), a_.op(EXP, {t, 2}, temp(t).all(0)), a_.op(DIV, {t, 2}, a, temp(t).all(1));
                a_.op(MOV, {t, 8}, number(1));
                a_.op(MOV, d, temp(t));
            } else a_.op(MOV, d, temp(t).all(0));
            break;
        }
        case oPOW: {
            const Src a = s(1).all(0).size(), b = s(2).all(0);
            const u32 t = a_.fresh();
            a_.op(LOG, {t, 1}, a), a_.op(MAX, {t, 1}, temp(t).all(0), number(-kMost));
            a_.op(MUL, {t, 1}, temp(t).all(0), b), a_.op(EXP, d, temp(t).all(0));
            break;
        }
        case oLIT: {
            const Src a = s(1);
            const u32 t = a_.fresh();
            a_.op(MAX, {t}, a, number(0, 0, 0, -127.9961f)), a_.op(MIN, {t, 8}, temp(t), number(127.9961f));
            a_.op(LOG, {t, 4}, temp(t).all(1)), a_.op(MAX, {t, 4}, temp(t), number(-kMost));
            a_.op(MUL, {t, 4}, temp(t), temp(t).all(3)), a_.op(EXP, {t, 4}, temp(t));
            a_.op(LT, {t, 8}, number(0), temp(t).all(0)), a_.op(MOVC, {t, 4}, temp(t).all(3), temp(t), number(0));
            a_.op(MOV, {t, 2}, temp(t).all(0)), a_.op(MOV, {t, 9}, number(1));
            a_.op(MOV, d, temp(t));
            break;
        }
        case oDST: {
            const Src a = s(1), b = s(2);
            const u32 t = a_.fresh();
            a_.op(MOV, {t, 1}, number(1)), a_.op(MUL, {t, 2}, a, b), a_.op(MOV, {t, 4}, a), a_.op(MOV, {t, 8}, b);
            a_.op(MOV, d, temp(t));
            break;
        }
        case oLRP: {
            const Src f = s(1), a = s(2), b = s(3);
            const u32 t = a_.fresh();
            a_.op(ADD, {t}, a, -b), a_.op(MAD, d, f, temp(t), b);
            break;
        }
        case oFRC: a_.op(FRC, d, s(1)); break;
        case oM4x4: rows(4, true); break;
        case oM4x3: rows(3, true); break;
        case oM3x4: rows(4, false); break;
        case oM3x3: rows(3, false); break;
        case oM3x2: rows(2, false); break;
        case oCRS: {
            const Src a = s(1), b = s(2);
            const u32 t = a_.fresh();
            a_.op(MUL, {t, 7}, a.of(2, 0, 1, 1), b.of(1, 2, 0, 0));
            a_.op(MAD, {t, 7}, a.of(1, 2, 0, 0), b.of(2, 0, 1, 1), -temp(t));
            a_.op(MOV, d, temp(t));
            break;
        }
        case oSGN: {
            const Src a = s(1);
            const u32 t = a_.fresh(), u = a_.fresh();
            a_.op(LT, {t}, a, number(0)), a_.op(LT, {u}, number(0), a);
            a_.op(MOVC, {u}, temp(u), number(1), number(0)), a_.op(MOVC, d, temp(t), number(-1), temp(u));
            break;
        }
        case oABS: a_.op(MOV, d, s(1).size()); break;
        case oNRM: {
            const Src a = s(1);
            const u32 t = a_.fresh();
            a_.op(DP3, {t, 1}, a, a), a_.op(RSQ, {t, 1}, temp(t).all(0)), a_.op(MIN, {t, 1}, temp(t).all(0), number(kMost));
            a_.op(MUL, d, a, temp(t).all(0));
            break;
        }
        case oSINCOS: {
            const u32 a = a_.fresh(), b = a_.fresh();
            a_.sincos(a, b, s(1).all(0));
            a_.op(MOV, {b, 2}, temp(a));
            a_.op(MOV, d, temp(b));
            break;
        }
        case oSETP: { const Src a = s(1), b = s(2); compare(i.token >> 16 & 7, d, a, b); break; }
        case oCMP: {
            const Src a = s(1), b = s(2), c = s(3);
            const u32 t = a_.fresh();
            a_.op(GE, {t}, a, number(0)), a_.op(MOVC, d, temp(t), b, c);
            break;
        }
        case oCND: {
            const Src a = s(1), b = s(2), c = s(3);
            const u32 t = a_.fresh();
            a_.op(LT, {t}, number(0.5f), a), a_.op(MOVC, d, temp(t), b, c);
            break;
        }
        case oDSX: a_.op(DERIV_RTX, d, s(1)); break;
        case oDSY: a_.op(DERIV_RTY, d, s(1)); break;

        case oTEXCOORD:  // 1.4: texcrd
            if (s_.version >= 0x104) a_.op(MOV, d, s(1));
            else a_.op(MOV, {d.temp, d.mask, true}, coordinates(n));
            break;
        case oTEX:
            if (s_.version < 0x104) sample(d, coordinates(n), n, 0xE4, pk_->projected >> n & 1 ? 1 : 0);
            else if (s_.version < 0x200) sample(d, s(1), n, 0xE4, 0);
            else sample(d, s(1), num9(second), second >> 16 & 0xFF, i.token >> 16 & 3);
            break;
        case oTEXLDL: sample(d, s(1), num9(second), second >> 16 & 0xFF, 3); break;
        case oTEXLDD: {
            const Src at = s(1), a = s(3), b = s(4);
            sample(d, at, num9(second), second >> 16 & 0xFF, 4, &a, &b);
            break;
        }
        case oTEXBEM: case oTEXBEML: {
            const u32 t = a_.fresh();
            bump(t, coordinates(n), s(1), n);
            sample_old(d, temp(t), n);
            if (i.op == oTEXBEML) {
                const Src l = constant(1, kBump + n * 2 + 1);
                a_.op(MAD, {t, 1, true}, s(1).all(2), l.all(0), l.all(1));
                a_.op(MUL, d, temp(d.temp), temp(t).all(0));
            }
            break;
        }
        case oBEM: {
            const Src a = s(1), b = s(2);
            const u32 t = a_.fresh();
            bump(t, a, b, n);
            a_.op(MOV, {d.temp, d.mask & 3, d.sat}, temp(t));
            break;
        }
        case oTEXREG2AR: sample_old(d, s(1).of(3, 0, 0, 0), n); break;
        case oTEXREG2GB: sample_old(d, s(1).of(1, 2, 2, 2), n); break;
        case oTEXREG2RGB: sample_old(d, s(1), n); break;
        case oTEXM3x2PAD: case oTEXM3x3PAD: {
            const u32 t = a_.fresh();
            a_.op(DP3, {t}, coordinates(n), s(1));
            pads_.push_back(t);
            break;
        }
        case oTEXDP3: a_.op(DP3, d, coordinates(n), s(1)); break;
        case oTEXDP3TEX: {
            const u32 t = a_.fresh();
            a_.op(MOV, {t}, number(0)), a_.op(DP3, {t, 1}, coordinates(n), s(1));
            sample_old(d, temp(t), n);
            break;
        }
        case oTEXM3x2TEX: case oTEXM3x2DEPTH: case oTEXM3x3: case oTEXM3x3TEX: case oTEXM3x3SPEC: case oTEXM3x3VSPEC: {
            const size_t want = i.op == oTEXM3x2TEX || i.op == oTEXM3x2DEPTH ? 1 : 2;
            const u32 t = a_.fresh();
            a_.op(MOV, {t}, number(1));
            for (size_t k = 0; k < want && pads_.size() >= want; ++k) a_.op(MOV, {t, 1u << k}, temp(pads_[pads_.size() - want + k]));
            a_.op(DP3, {t, 1u << want}, coordinates(n), s(1));
            pads_.clear();
            if (i.op == oTEXM3x3) { a_.op(MOV, d, temp(t)); break; }
            if (i.op == oTEXM3x2DEPTH) { a_.op(DIV, {lazy(depth_), 1, true}, temp(t).all(0), temp(t).all(1)); break; }
            if (i.op == oTEXM3x3SPEC || i.op == oTEXM3x3VSPEC) {  // where a mirror would show it: 2 (n·e) / (n·n) n - e
                const u32 e = a_.fresh();
                if (i.op == oTEXM3x3SPEC) a_.op(MOV, {e}, s(2));
                else
                    for (u32 k = 0; k < 3; ++k) a_.op(MOV, {e, 1u << k}, coordinates(n - 2 + k).all(3));
                const u32 r = a_.fresh();
                a_.op(DP3, {r, 1}, temp(t), temp(e)), a_.op(DP3, {r, 2}, temp(t), temp(t));
                a_.op(DIV, {r, 1}, temp(r).all(0), temp(r).all(1)), a_.op(ADD, {r, 1}, temp(r).all(0), temp(r).all(0));
                a_.op(MAD, {t, 7}, temp(t), temp(r).all(0), -temp(e));
            }
            sample_old(d, temp(t), n);
            break;
        }
        case oTEXDEPTH: {  // r5: red through green
            const Src r = temp(d.temp);
            a_.op(DIV, {lazy(depth_), 1, true}, r.all(0), r.all(1));
            break;
        }
        }
    }
    void bump(u32 t, const Src& at, const Src& by, u32 n) {
        const Src m = constant(1, kBump + n * 2);
        a_.op(MOV, {t}, at);
        a_.op(MAD, {t, 3}, by.all(0), m, temp(t));               // m00, m01
        a_.op(MAD, {t, 3}, by.all(1), m.of(2, 3, 3, 3), temp(t));  // m10, m11
    }
};

}  // namespace

std::vector<u32> vertex(const Shader& s, const VertexKey& k) { return Translator(s, &k, nullptr).run(); }
std::vector<u32> pixel(const Shader& s, const PixelKey& k) { return Translator(s, nullptr, &k).run(); }

std::vector<u32> transformed(const std::vector<Passed>& in, u32 want) {
    Asm a;
    std::map<u32, u32> from;
    u32 declared = 0;
    for (auto& x : in) {
        if (!(declared >> x.reg & 1)) a.declare(DCL_INPUT, INPUT, x.reg, 0xF);
        declared |= 1u << x.reg;
        const u32 t = a.fresh();
        if (x.kind == Unsigned || x.kind == Signed) a.op(x.kind == Unsigned ? UTOF : ITOF, {t}, input(x.reg));
        else a.op(MOV, {t}, x.kind == Bgra ? input(x.reg).of(2, 1, 0, 3) : input(x.reg));
        from[x.to] = t;
    }
    const Src w = constant(1, kWindow);
    const u32 p = a.fresh(), r = a.fresh();
    const Src at = temp(from[0]);
    a.op(NE, {r, 2}, at.all(3), number(0)), a.op(RCP, {r, 1}, at.all(3)), a.op(MOVC, {r, 1}, temp(r).all(1), temp(r).all(0), number(1));
    a.op(MAD, {p, 3}, at, w, w.of(2, 3, 3, 3));
    a.op(MOV, {p, 4}, at), a.op(MOV, {p, 8}, number(1));
    a.op(MUL, {p}, temp(p), temp(r).all(0));
    a.declare(DCL_OUTPUT_SIV, OUTPUT, 0, 0xF, N_POSITION);
    a.put(OUTPUT, 0, 0xF, temp(p));
    for (u32 l = 1; l < kClip; ++l) {
        if (!(want >> l & 1)) continue;
        a.declare(DCL_OUTPUT, OUTPUT, l, 0xF);
        if (from.count(l)) a.put(OUTPUT, l, 0xF, temp(from[l]));
        else if (l == kFog && from.count(kColor + 1)) a.put(OUTPUT, l, 0xF, temp(from[kColor + 1]).all(3));  // the fog is in the second color
        else a.put(OUTPUT, l, 0xF, number(l == kFog || l == kColor ? 1.f : 0.f));
    }
    a.declare_buffer(1, kOwnEnd, false);
    return a.whole_shader(1);
}

std::vector<u32> points(u32 want, bool sprites, bool sized, u32 clip) {
    Asm a;
    a.head.push_back(DCL_GS_INPUT | 1 << 11 | 1 << 24);
    a.head.push_back(DCL_GS_OUTPUT_TOPOLOGY | 5 << 11 | 1 << 24);
    a.declare_number(DCL_MAX_VERTICES, 4);
    auto in = [&](u32 reg) {
        Src s;
        s.type = INPUT, s.dims = 2, s.at[0] = 0, s.at[1] = reg;
        return s;
    };
    auto declare = [&](u32 reg, int name) {
        const size_t at = a.head.size();
        a.head.push_back(name ? DCL_INPUT_SIV : DCL_INPUT);
        a.head.push_back(2 | 0xF << 4 | INPUT << 12 | 2 << 20), a.head.push_back(1), a.head.push_back(reg);
        if (name) a.head.push_back(u32(name));
        a.close(a.head, at);
    };
    declare(0, N_POSITION);
    a.declare(DCL_OUTPUT_SIV, OUTPUT, 0, 0xF, N_POSITION);
    for (u32 l = 1; l < kClip; ++l) {
        if (want >> l & 1 || (l == kSize && sized)) declare(l, 0);
        if (want >> l & 1) a.declare(DCL_OUTPUT, OUTPUT, l, 0xF);
    }
    for (u32 half = 0; half < 2; ++half)
        if (const u32 mask = clip >> (half * 4) & (half ? 3 : 15)) {
            const size_t at = a.head.size();
            a.head.push_back(DCL_INPUT_SIV);
            a.head.push_back(2 | mask << 4 | INPUT << 12 | 2 << 20), a.head.push_back(1), a.head.push_back(kClip + half), a.head.push_back(N_CLIP);
            a.close(a.head, at);
            a.declare(DCL_OUTPUT_SIV, OUTPUT, kClip + half, mask, N_CLIP);
        }
    // kPoint: half a pixel in clip space each way, the usual size, the least and (kPlanes' last, w) the most.
    const Src c = constant(1, kPoint);
    const u32 t = a.fresh(), p = a.fresh();
    a.op(MOV, {t, 4}, sized ? in(kSize).all(0) : c.all(2));
    a.op(MAX, {t, 4}, temp(t), number(1)), a.op(MIN, {t, 4}, temp(t), c.all(3));
    a.op(MUL, {t, 4}, temp(t), in(0).all(3));
    a.op(MUL, {t, 3}, temp(t).all(2), c);
    for (int k = 0; k < 4; ++k) {
        const float x = k & 1 ? 1.f : -1.f, y = k & 2 ? -1.f : 1.f;
        a.op(MOV, {p}, in(0));
        a.op(MAD, {p, 3}, temp(t), number(x, y, 0, 0), temp(p));
        a.put(OUTPUT, 0, 0xF, temp(p));
        for (u32 l = 1; l < kClip; ++l)
            if (want >> l & 1) a.put(OUTPUT, l, 0xF, sprites && l >= kTexCoord && l < kTexCoord + 8 ? number(k & 1, k >> 1, 0, 1) : in(l));
        for (u32 half = 0; half < 2; ++half)
            if (const u32 mask = clip >> (half * 4) & (half ? 3 : 15)) a.put(OUTPUT, kClip + half, mask, in(kClip + half));
        a.plain(EMIT);
    }
    a.declare_buffer(1, kOwnEnd, false);
    return a.whole_shader(2);
}

std::vector<u32> copy_vertex() {  // a triangle strip without vertices: cb0[0] is where in clip space, cb0[1] where in the texture
    Asm a;
    a.declare(DCL_INPUT_SGV, INPUT, 0, 1, N_VERTEX_ID);
    a.declare(DCL_OUTPUT_SIV, OUTPUT, 0, 0xF, N_POSITION);
    a.declare(DCL_OUTPUT, OUTPUT, 1, 0xF);
    a.declare_buffer(0, 2, false);
    const u32 k = a.fresh(), p = a.fresh();
    a.op(AND, {k}, input(0).all(0), number(0));
    a.op(AND, {k, 1}, input(0).all(0), whole(1)), a.op(AND, {k, 2}, input(0).all(0), whole(2));
    const Src to = constant(0, 0), from = constant(0, 1);
    for (int i = 0; i < 2; ++i) {
        a.op(MOVC, {p, 1u << i}, temp(k).all(i), to.all(i + 2), to.all(i));
        a.op(MOVC, {p, 4u << i}, temp(k).all(i), from.all(i + 2), from.all(i));
    }
    a.put(OUTPUT, 0, 3, temp(p)), a.put(OUTPUT, 0, 12, number(0, 0, 0, 1)), a.put(OUTPUT, 1, 0xF, temp(p).of(2, 3, 3, 3));
    return a.whole_shader(1);
}
std::vector<u32> copy_pixel() {
    Asm a;
    a.declare(DCL_INPUT_PS | Smooth << 11, INPUT, 1, 0xF);
    a.declare(DCL_OUTPUT, OUTPUT, 0, 0xF);
    a.declare_texture(0, 3);
    const u32 t = a.fresh();
    a.sample(SAMPLE, {t}, input(1), 0);
    a.put(OUTPUT, 0, 0xF, temp(t));
    return a.whole_shader(0);
}

}  // namespace sm9
