// The TrueType instruction set, as the OpenType specification describes it ("TrueType fundamentals", "The TrueType instruction set").
//
// Text is drawn from outlines without fitting them to pixels, so the instructions run once, at a size of one pixel for each font unit:
// there they move parts to their places, and round nothing that could be seen. Positions are in 1/64 of a font unit.
#include "fontcode.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace pn::win32k {

namespace {

using Spot = FontCode::Spot;
using Zone = FontCode::Zone;

constexpr u32 kSteps = 1000000;  // a program that runs longer does not end
constexpr int kCalls = 32;

i32 mul_div(i64 a, i64 b, i64 c) {
    if (!c) return 0;
    i64 n = a * b;
    if (c < 0) { n = -n; c = -c; }
    return static_cast<i32>(n >= 0 ? (n + c / 2) / c : -((-n + c / 2) / c));
}

Spot operator-(Spot a, Spot b) { return {a.x - b.x, a.y - b.y}; }

i32 along(Spot d, Spot unit) { return mul_div(i64(d.x) * unit.x + i64(d.y) * unit.y, 1, 0x4000); }

Spot unit_of(i64 x, i64 y) {
    if (!x && !y) return {0x4000, 0};
    double l = std::sqrt(double(x) * x + double(y) * y);
    return {static_cast<i32>(std::lround(x / l * 0x4000)), static_cast<i32>(std::lround(y / l * 0x4000))};
}

class Machine {
public:
    Machine(const FontFile& f, FontCode::Setup& s, Zone& glyph, u32 stack, u32& steps, bool first)
        : f_(f), s_(s), g_(s.state), glyph_(glyph), room_(stack), steps_(steps), first_(first) {}

    bool run(u32 at, u32 end) { return exec(at, end, 0) && !bad_; }

private:
    const FontFile& f_;
    FontCode::Setup& s_;
    FontCode::State& g_;
    Zone& glyph_;
    std::vector<i32> stack_;
    u32 room_;
    u32& steps_;
    bool first_, bad_ = false;

    void push(i32 v) {
        if (stack_.size() >= room_) bad_ = true;
        else stack_.push_back(v);
    }
    i32 pop() {
        if (stack_.empty()) {
            bad_ = true;
            return 0;
        }
        i32 v = stack_.back();
        stack_.pop_back();
        return v;
    }

    Zone& zone(int pointer) { return g_.zp[pointer] ? glyph_ : s_.twilight; }
    // Whether there is such a point; a program that names one that is not there ends.
    bool has(const Zone& z, u32 p) {
        if (p < z.cur.size()) return true;
        bad_ = true;
        return false;
    }
    i32 project(Spot d) const { return along(d, g_.projection); }
    i32 project_org(Spot d) const { return along(d, g_.dual); }
    i32 value(i32 i) const { return i >= 0 && size_t(i) < s_.values.size() ? s_.values[i] : 0; }

    i64 angle() const {  // between the two vectors; nearly a right one would move points without end
        i64 v = (i64(g_.projection.x) * g_.freedom.x + i64(g_.projection.y) * g_.freedom.y) >> 14;
        return std::llabs(v) < 0x400 ? 0x4000 : v;
    }
    void shift(Zone& z, u32 p, i32 dx, i32 dy, bool touch = true) {
        if (!has(z, p)) return;
        if (g_.freedom.x) { z.cur[p].x += dx; if (touch) z.touched[p] |= 1; }
        if (g_.freedom.y) { z.cur[p].y += dy; if (touch) z.touched[p] |= 2; }
    }
    void move(Zone& z, u32 p, i32 d) {
        i64 a = angle();
        shift(z, p, mul_div(d, g_.freedom.x, a), mul_div(d, g_.freedom.y, a));
    }

    i32 round(i32 d) const {
        if (!g_.period) return d;
        bool minus = d < 0;
        i64 v = i64(std::abs(i64(d))) - g_.phase + g_.threshold;
        v = v >= 0 ? v / g_.period * g_.period : -((-v + g_.period - 1) / g_.period * g_.period);
        v += g_.phase;
        if (v < 0) v = g_.phase;
        return static_cast<i32>(minus ? -v : v);
    }
    void rounding(i32 period, i32 phase, i32 threshold) { g_.period = period; g_.phase = phase; g_.threshold = threshold; }
    void super_round(u32 n, i32 grid) {  // grid: in 1/0x4000
        i32 period = (n >> 6) == 0 ? grid / 2 : (n >> 6) == 2 ? grid * 2 : grid;
        i32 phase = period * i32(n >> 4 & 3) / 4, t = n & 15;
        rounding(std::max(period >> 8, 1), phase >> 8, (t ? (t - 4) * period / 8 : period - 1) >> 8);
    }

    // The bytes after an instruction that belong to it.
    u32 data(u32 at, u8 op) const {
        if (op == 0x40) return 1 + f_.b(at + 1);
        if (op == 0x41) return 1 + 2 * f_.b(at + 1);
        if (op >= 0xb0 && op <= 0xb7) return op - 0xb0 + 1;
        if (op >= 0xb8 && op <= 0xbf) return 2 * (op - 0xb8 + 1);
        return 0;
    }
    // From an IF or ELSE that is not taken to after its EIF, or its ELSE.
    u32 skip(u32 at, u32 end, bool to_else) const {
        for (int open = 1; at < end;) {
            u8 op = f_.b(at);
            at += 1 + data(at, op);
            if (op == 0x58) ++open;
            else if (op == 0x59 && !--open) return at;
            else if (op == 0x1b && to_else && open == 1) return at;
        }
        return end;
    }
    bool call(const FontCode::Function& to, int depth) {
        if (!to.at || depth >= kCalls) return false;
        return exec(to.at, to.end, depth + 1);
    }

    template <class F>
    void each(F&& todo) {  // the points of an instruction that SLOOP repeats
        for (i32 n = g_.loop; n > 0 && !bad_; --n) todo(static_cast<u32>(pop()));
        g_.loop = 1;
    }

    bool exec(u32 at, u32 end, int depth);
    void single(u8 op);
    Spot line(u8 op, bool org);
    void interpolate(bool x);
    void meet();
    void between();
    void relative(u8 op);
    void indirect(u8 op);
    void shift_by_reference(u8 op);
    void delta(u8 op);
};

// A direction from two points of the stack, or the one at right angles to it.
Spot Machine::line(u8 op, bool org) {
    u32 to = stack_.size() > 1 ? stack_[stack_.size() - 2] : 0, from = stack_.empty() ? 0 : stack_.back();
    Zone &a = zone(1), &b = zone(2);
    if (!has(a, to) || !has(b, from)) return {0x4000, 0};
    Spot d = org ? a.org[to] - b.org[from] : a.cur[to] - b.cur[from];
    if (!d.x && !d.y) return {0x4000, 0};
    return op & 1 ? unit_of(-i64(d.y), d.x) : unit_of(d.x, d.y);
}

bool Machine::exec(u32 at, u32 end, int depth) {
    while (at < end) {
        if (bad_ || ++steps_ > kSteps) return false;
        u32 here = at;
        u8 op = f_.b(at);
        u32 more = data(at, op);
        at += 1 + more;
        if (at > end) return false;
        switch (op) {
        case 0x40: for (u32 i = 1; i < more; ++i) push(f_.b(here + 1 + i)); break;             // NPUSHB
        case 0x41: for (u32 i = 1; i < more; i += 2) push(f_.i16_(here + 1 + i)); break;       // NPUSHW
        case 0xb0: case 0xb1: case 0xb2: case 0xb3: case 0xb4: case 0xb5: case 0xb6: case 0xb7:  // PUSHB
            for (u32 i = 0; i < more; ++i) push(f_.b(here + 1 + i));
            break;
        case 0xb8: case 0xb9: case 0xba: case 0xbb: case 0xbc: case 0xbd: case 0xbe: case 0xbf:  // PUSHW
            for (u32 i = 0; i < more; i += 2) push(f_.i16_(here + 1 + i));
            break;
        case 0x58: if (!pop()) at = skip(at, end, true); break;  // IF
        case 0x1b: at = skip(at, end, false); break;             // ELSE
        case 0x59: break;                                        // EIF
        case 0x1c: case 0x78: case 0x79: {                       // JMPR, JROT, JROF
            bool go = op == 0x1c || (pop() != 0) == (op == 0x78);
            i32 by = pop();
            if (!go) break;
            if (!by || i64(here) + by < 0 || i64(here) + by > end) return false;
            at = here + by;
            break;
        }
        case 0x2c: case 0x89: {  // FDEF, IDEF
            u32 n = pop();
            auto& list = op == 0x2c ? s_.functions : s_.instructions;
            if (n >= (op == 0x2c ? 0x10000u : 0x100u)) return false;
            if (n >= list.size()) list.resize(n + 1);
            list[n] = {at, end};
            while (at < end && f_.b(at) != 0x2d) at += 1 + data(at, f_.b(at));
            ++at;
            break;
        }
        case 0x2d: return depth > 0;  // ENDF
        case 0x2a: case 0x2b: {       // LOOPCALL, CALL
            u32 n = pop();
            i32 times = op == 0x2a ? pop() : 1;
            if (n >= s_.functions.size()) return false;
            FontCode::Function to = s_.functions[n];
            for (; times > 0; --times) if (!call(to, depth)) return false;
            break;
        }
        default:
            if (op < s_.instructions.size() && s_.instructions[op].at) {
                FontCode::Function to = s_.instructions[op];
                if (!call(to, depth)) return false;
            } else {
                single(op);
            }
        }
    }
    return !bad_;
}

void Machine::single(u8 op) {
    if (op >= 0xe0) return indirect(op);
    if (op >= 0xc0) return relative(op);
    switch (op) {
    case 0x00: case 0x01: case 0x02: case 0x03: case 0x04: case 0x05: {  // SVTCA, SPVTCA, SFVTCA
        Spot v = op & 1 ? Spot{0x4000, 0} : Spot{0, 0x4000};
        if (op < 4) g_.projection = g_.dual = v;
        if (op < 2 || op > 3) g_.freedom = v;
        break;
    }
    case 0x06: case 0x07: g_.projection = g_.dual = line(op, false); pop(); pop(); break;  // SPVTL
    case 0x08: case 0x09: g_.freedom = line(op, false); pop(); pop(); break;               // SFVTL
    case 0x86: case 0x87: g_.dual = line(op, true); g_.projection = line(op, false); pop(); pop(); break;  // SDPVTL
    case 0x0a: case 0x0b: {  // SPVFS, SFVFS
        i16 y = static_cast<i16>(pop()), x = static_cast<i16>(pop());
        if (op == 0x0a) g_.projection = g_.dual = unit_of(x, y);
        else g_.freedom = unit_of(x, y);
        break;
    }
    case 0x0c: push(g_.projection.x); push(g_.projection.y); break;  // GPV
    case 0x0d: push(g_.freedom.x); push(g_.freedom.y); break;        // GFV
    case 0x0e: g_.freedom = g_.projection; break;                    // SFVTPV
    case 0x0f: meet(); break;                                        // ISECT
    case 0x10: case 0x11: case 0x12: g_.rp[op - 0x10] = pop(); break;  // SRP0..2
    case 0x13: case 0x14: case 0x15: case 0x16: {                      // SZP0..2, SZPS
        u32 z = pop();
        if (z > 1) bad_ = true;
        else if (op == 0x16) g_.zp[0] = g_.zp[1] = g_.zp[2] = z;
        else g_.zp[op - 0x13] = z;
        break;
    }
    case 0x17: g_.loop = std::clamp(pop(), 0, 0xffff); break;  // SLOOP
    case 0x18: rounding(64, 0, 32); break;                     // RTG
    case 0x19: rounding(64, 32, 32); break;                    // RTHG
    case 0x3d: rounding(32, 0, 16); break;                     // RTDG
    case 0x7a: rounding(0, 0, 0); break;                       // ROFF
    case 0x7c: rounding(64, 0, 63); break;                     // RUTG
    case 0x7d: rounding(64, 0, 0); break;                      // RDTG
    case 0x76: super_round(pop() & 0xff, 0x4000); break;       // SROUND
    case 0x77: super_round(pop() & 0xff, 0x2d41); break;       // S45ROUND
    case 0x1a: g_.min_distance = pop(); break;                 // SMD
    case 0x1d: g_.cut_in = pop(); break;                       // SCVTCI
    case 0x1e: g_.single_cut_in = pop(); break;                // SSWCI
    case 0x1f: g_.single_width = pop() * 64; break;            // SSW
    case 0x20: { i32 v = pop(); push(v); push(v); break; }     // DUP
    case 0x21: pop(); break;                                   // POP
    case 0x22: stack_.clear(); break;                          // CLEAR
    case 0x23: { i32 a = pop(), b = pop(); push(a); push(b); break; }  // SWAP
    case 0x24: push(static_cast<i32>(stack_.size())); break;           // DEPTH
    case 0x25: case 0x26: {                                            // CINDEX, MINDEX
        u32 k = pop();
        if (!k || k > stack_.size()) { bad_ = true; break; }
        i32 v = stack_[stack_.size() - k];
        if (op == 0x26) stack_.erase(stack_.end() - k);
        push(v);
        break;
    }
    case 0x8a: {  // ROLL
        i32 a = pop(), b = pop(), c = pop();
        push(b); push(a); push(c);
        break;
    }
    case 0x27: {  // ALIGNPTS
        u32 b = pop(), a = pop();
        if (!has(zone(0), b) || !has(zone(1), a)) break;
        i32 d = project(zone(0).cur[b] - zone(1).cur[a]) / 2;
        move(zone(1), a, d);
        move(zone(0), b, -d);
        break;
    }
    case 0x29: {  // UTP
        u32 p = pop();
        if (has(zone(0), p)) zone(0).touched[p] &= ~((g_.freedom.x ? 1 : 0) | (g_.freedom.y ? 2 : 0));
        break;
    }
    case 0x2e: case 0x2f: {  // MDAP
        u32 p = pop();
        g_.rp[0] = g_.rp[1] = p;
        if (!has(zone(0), p)) break;
        i32 is = project(zone(0).cur[p]);
        move(zone(0), p, op & 1 ? round(is) - is : 0);
        break;
    }
    case 0x3e: case 0x3f: {  // MIAP
        i32 d = value(pop());
        u32 p = pop();
        g_.rp[0] = g_.rp[1] = p;
        Zone& z = zone(0);
        if (!has(z, p)) break;
        if (!g_.zp[0]) z.cur[p] = z.org[p] = {mul_div(d, g_.freedom.x, 0x4000), mul_div(d, g_.freedom.y, 0x4000)};
        i32 is = project(z.cur[p]);
        if (op & 1) {
            if (std::abs(d - is) > g_.cut_in) d = is;
            d = round(d);
        }
        move(z, p, d - is);
        break;
    }
    case 0x30: case 0x31: interpolate(op & 1); break;  // IUP
    case 0x32: case 0x33: case 0x34: case 0x35: case 0x36: case 0x37: shift_by_reference(op); break;  // SHP, SHC, SHZ
    case 0x38: {  // SHPIX
        i32 d = pop();
        i32 dx = mul_div(d, g_.freedom.x, 0x4000), dy = mul_div(d, g_.freedom.y, 0x4000);
        each([&](u32 p) { shift(zone(2), p, dx, dy); });
        break;
    }
    case 0x39: between(); break;  // IP
    case 0x3a: case 0x3b: {       // MSIRP
        i32 d = pop();
        u32 p = pop();
        Zone &z = zone(1), &r = zone(0);
        if (has(z, p) && has(r, g_.rp[0])) {
            if (!g_.zp[1]) {
                z.org[p] = {r.org[g_.rp[0]].x + mul_div(d, g_.freedom.x, angle()), r.org[g_.rp[0]].y + mul_div(d, g_.freedom.y, angle())};
                z.cur[p] = z.org[p];
            }
            move(z, p, d - project(z.cur[p] - r.cur[g_.rp[0]]));
        }
        g_.rp[1] = g_.rp[0];
        g_.rp[2] = p;
        if (op & 1) g_.rp[0] = p;
        break;
    }
    case 0x3c:  // ALIGNRP
        each([&](u32 p) {
            if (has(zone(1), p) && has(zone(0), g_.rp[0])) move(zone(1), p, -project(zone(1).cur[p] - zone(0).cur[g_.rp[0]]));
        });
        break;
    case 0x42: {  // WS
        i32 v = pop();
        u32 i = pop();
        if (i < s_.storage.size()) s_.storage[i] = v;
        else bad_ = true;
        break;
    }
    case 0x43: {  // RS
        u32 i = pop();
        if (i < s_.storage.size()) push(s_.storage[i]);
        else bad_ = true;
        break;
    }
    case 0x44: case 0x70: {  // WCVTP, WCVTF
        i32 v = pop();
        u32 i = pop();
        if (i < s_.values.size()) s_.values[i] = op == 0x70 ? v * 64 : v;
        break;
    }
    case 0x45: push(value(pop())); break;  // RCVT
    case 0x46: case 0x47: {                // GC
        u32 p = pop();
        Zone& z = zone(2);
        push(!has(z, p) ? 0 : op & 1 ? project_org(z.org[p]) : project(z.cur[p]));
        break;
    }
    case 0x48: {  // SCFS
        i32 v = pop();
        u32 p = pop();
        Zone& z = zone(2);
        if (!has(z, p)) break;
        move(z, p, v - project(z.cur[p]));
        if (!g_.zp[2]) z.org[p] = z.cur[p];
        break;
    }
    case 0x49: case 0x4a: {  // MD: as they are now, as they were
        u32 b = pop(), a = pop();
        Zone &y = zone(0), &z = zone(1);
        push(!has(y, a) || !has(z, b) ? 0 : op & 1 ? project(y.cur[a] - z.cur[b]) : project_org(y.org[a] - z.org[b]));
        break;
    }
    case 0x4b: push(f_.units_per_em); break;          // MPPEM
    case 0x4c: push(f_.units_per_em * 3 / 4); break;  // MPS: points, of which an inch has 72 and not 96
    case 0x4d: g_.flip = true; break;                 // FLIPON
    case 0x4e: g_.flip = false; break;                // FLIPOFF
    case 0x4f: case 0x7e: case 0x7f: case 0x85: case 0x8d: pop(); break;  // DEBUG, SANGW, AA, SCANCTRL, SCANTYPE
    case 0x50: { i32 b = pop(), a = pop(); push(a < b); break; }          // LT
    case 0x51: { i32 b = pop(), a = pop(); push(a <= b); break; }         // LTEQ
    case 0x52: { i32 b = pop(), a = pop(); push(a > b); break; }          // GT
    case 0x53: { i32 b = pop(), a = pop(); push(a >= b); break; }         // GTEQ
    case 0x54: { i32 b = pop(), a = pop(); push(a == b); break; }         // EQ
    case 0x55: { i32 b = pop(), a = pop(); push(a != b); break; }         // NEQ
    case 0x56: case 0x57: push(((pop() + 32) >> 6 & 1) == (op == 0x56)); break;  // ODD, EVEN: of whole pixels, however others round
    case 0x5a: { i32 b = pop(), a = pop(); push(a && b); break; }         // AND
    case 0x5b: { i32 b = pop(), a = pop(); push(a || b); break; }         // OR
    case 0x5c: push(!pop()); break;                                       // NOT
    case 0x5d: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: delta(op); break;  // DELTAP1..3, DELTAC1..3
    case 0x5e: g_.delta_base = pop(); break;                                             // SDB
    case 0x5f: g_.delta_shift = std::clamp(pop(), 0, 6); break;                          // SDS
    case 0x60: { u32 b = pop(), a = pop(); push(static_cast<i32>(a + b)); break; }       // ADD
    case 0x61: { u32 b = pop(), a = pop(); push(static_cast<i32>(a - b)); break; }       // SUB
    case 0x62: {                                                                         // DIV
        i32 b = pop(), a = pop();
        if (!b) bad_ = true;
        else push(static_cast<i32>(i64(a) * 64 / b));
        break;
    }
    case 0x63: { i32 b = pop(), a = pop(); push(mul_div(a, b, 64)); break; }  // MUL
    case 0x64: { i32 v = pop(); push(v < 0 ? static_cast<i32>(0u - u32(v)) : v); break; }  // ABS
    case 0x65: push(static_cast<i32>(0u - u32(pop()))); break;                // NEG
    case 0x66: push(pop() & ~63); break;                                      // FLOOR
    case 0x67: push(static_cast<i32>(u32(pop()) + 63) & ~63); break;          // CEILING
    case 0x68: case 0x69: case 0x6a: case 0x6b: push(round(pop())); break;    // ROUND
    case 0x6c: case 0x6d: case 0x6e: case 0x6f: break;                        // NROUND
    case 0x80: each([&](u32 p) { if (has(glyph_, p)) glyph_.on[p] ^= 1; }); break;  // FLIPPT
    case 0x81: case 0x82: {                                                         // FLIPRGON, FLIPRGOFF
        u32 a = pop(), b = pop();
        for (u32 p = std::min(a, b); p <= std::max(a, b) && !bad_; ++p) if (has(glyph_, p)) glyph_.on[p] = op == 0x81;
        break;
    }
    case 0x88: push(pop() & 1 ? 42 : 0); break;  // GETINFO: the version of Windows 11, and nothing of smoothing
    case 0x8b: { i32 b = pop(), a = pop(); push(std::max(a, b)); break; }  // MAX
    case 0x8c: { i32 b = pop(), a = pop(); push(std::min(a, b)); break; }  // MIN
    case 0x8e: {                                                           // INSTCTRL
        u32 which = pop();
        i32 v = pop();
        if (!first_ || which < 1 || which > 3) break;
        u32 bit = 1u << (which - 1);
        g_.control = v ? g_.control | bit : g_.control & ~bit;
        break;
    }
    default: bad_ = true;
    }
}

void Machine::meet() {  // ISECT: a point to where two lines cross
    u32 b1 = pop(), b0 = pop(), a1 = pop(), a0 = pop(), p = pop();
    Zone &za = zone(1), &zb = zone(0), &z = zone(2);
    if (!has(z, p) || !has(za, a0) || !has(za, a1) || !has(zb, b0) || !has(zb, b1)) return;
    Spot a = za.cur[a1] - za.cur[a0], b = zb.cur[b1] - zb.cur[b0], d = zb.cur[b0] - za.cur[a0];
    double cross = double(a.x) * b.y - double(a.y) * b.x, dot = double(a.x) * b.x + double(a.y) * b.y;
    if (std::fabs(cross) * 19 > std::fabs(dot)) {
        double t = (double(d.x) * b.y - double(d.y) * b.x) / cross;
        z.cur[p] = {static_cast<i32>(std::lround(za.cur[a0].x + t * a.x)), static_cast<i32>(std::lround(za.cur[a0].y + t * a.y))};
    } else {  // as good as parallel
        z.cur[p] = {static_cast<i32>((i64(za.cur[a0].x) + za.cur[a1].x + zb.cur[b0].x + zb.cur[b1].x) / 4),
                    static_cast<i32>((i64(za.cur[a0].y) + za.cur[a1].y + zb.cur[b0].y + zb.cur[b1].y) / 4)};
    }
    z.touched[p] |= 3;
}

void Machine::between() {  // IP
    Zone &a = zone(0), &b = zone(1), &z = zone(2);
    u32 r1 = g_.rp[1], r2 = g_.rp[2];
    bool there = has(a, r1) && has(b, r2);
    i32 was = there ? project_org(b.org[r2] - a.org[r1]) : 0, is = there ? project(b.cur[r2] - a.cur[r1]) : 0;
    each([&](u32 p) {
        if (!there || !has(z, p)) return;
        i32 d = project_org(z.org[p] - a.org[r1]);
        if (was) d = mul_div(d, is, was);
        move(z, p, d - project(z.cur[p] - a.cur[r1]));
    });
}

void Machine::relative(u8 op) {  // MDRP
    u32 p = pop(), r = g_.rp[0];
    Zone &z = zone(1), &from = zone(0);
    if (has(z, p) && has(from, r)) {
        i32 was = project_org(z.org[p] - from.org[r]);
        if (std::abs(std::abs(was) - g_.single_width) < g_.single_cut_in) was = was >= 0 ? g_.single_width : -g_.single_width;
        i32 d = op & 4 ? round(was) : was;
        if (op & 8) d = was >= 0 ? std::max(d, g_.min_distance) : std::min(d, -g_.min_distance);
        move(z, p, d - project(z.cur[p] - from.cur[r]));
    }
    g_.rp[1] = r;
    g_.rp[2] = p;
    if (op & 16) g_.rp[0] = p;
}

void Machine::indirect(u8 op) {  // MIRP
    i32 v = value(pop());
    u32 p = pop(), r = g_.rp[0];
    Zone &z = zone(1), &from = zone(0);
    if (has(z, p) && has(from, r)) {
        if (std::abs(std::abs(v) - g_.single_width) < g_.single_cut_in) v = v >= 0 ? g_.single_width : -g_.single_width;
        if (!g_.zp[1]) {
            z.org[p] = {from.org[r].x + mul_div(v, g_.freedom.x, 0x4000), from.org[r].y + mul_div(v, g_.freedom.y, 0x4000)};
            z.cur[p] = z.org[p];
        }
        i32 was = project_org(z.org[p] - from.org[r]), is = project(z.cur[p] - from.cur[r]);
        if (g_.flip && (was ^ v) < 0) v = -v;
        if (op & 4) {
            if (g_.zp[0] == g_.zp[1] && std::abs(v - was) > g_.cut_in) v = was;
            v = round(v);
        }
        if (op & 8) v = was >= 0 ? std::max(v, g_.min_distance) : std::min(v, -g_.min_distance);
        move(z, p, v - is);
    }
    g_.rp[1] = r;
    g_.rp[2] = p;
    if (op & 16) g_.rp[0] = p;
}

void Machine::shift_by_reference(u8 op) {  // SHP, SHC, SHZ: as far as the reference point was moved
    u32 what = op >= 0x34 ? pop() : 0;
    Zone &from = zone(op & 1 ? 0 : 1), &z = zone(2);
    u32 r = g_.rp[op & 1 ? 1 : 2];
    i32 d = has(from, r) ? project(from.cur[r] - from.org[r]) : 0;
    i32 dx = mul_div(d, g_.freedom.x, angle()), dy = mul_div(d, g_.freedom.y, angle());
    if (op < 0x34) {
        each([&](u32 p) { shift(z, p, dx, dy); });
        return;
    }
    u32 first = 0, last = static_cast<u32>(z.cur.size());
    if (op < 0x36) {
        if (g_.zp[2]) {
            if (what >= z.ends.size()) return;
            first = what ? z.ends[what - 1] + 1u : 0;
            last = z.ends[what] + 1u;
        }
    } else {
        Zone& whole = what ? glyph_ : s_.twilight;
        last = static_cast<u32>(whole.cur.size());
        if (what) last -= std::min(last, 4u);
        for (u32 p = first; p < last; ++p) if (&whole != &from || p != r) shift(whole, p, dx, dy, false);
        return;
    }
    for (u32 p = first; p < last; ++p) if (&z != &from || p != r) shift(z, p, dx, dy);
}

void Machine::delta(u8 op) {  // DELTAP, DELTAC: for one size each
    i32 base = g_.delta_base + (op == 0x71 || op == 0x74 ? 16 : op == 0x72 || op == 0x75 ? 32 : 0);
    for (i32 n = pop(); n > 0 && !bad_; --n) {
        u32 i = pop();
        i32 a = pop();
        if (base + (a >> 4 & 15) != f_.units_per_em) continue;
        i32 by = (a & 15) - 8;
        by = (by >= 0 ? by + 1 : by) * (1 << (6 - g_.delta_shift));
        if (op < 0x73) move(zone(0), i, by);
        else if (i < s_.values.size()) s_.values[i] += by;
    }
}

void Machine::interpolate(bool x) {  // IUP: the points that were not touched follow those of their contour that were
    auto at = [x](Spot& s) -> i32& { return x ? s.x : s.y; };
    Zone& z = glyph_;
    u8 bit = x ? 1 : 2;
    u32 first = 0;
    for (u16 end : z.ends) {
        if (end < first || end >= z.cur.size()) return;  // a font with a fault: contours end one after the other
        u32 n = end + 1u - first;
        std::vector<u32> fixed;
        for (u32 p = first; p <= end && p < z.cur.size(); ++p) if (z.touched[p] & bit) fixed.push_back(p);
        for (size_t k = 0; k < fixed.size(); ++k) {
            u32 a = fixed[k], b = fixed[(k + 1) % fixed.size()];
            i32 lo = at(z.org[a]), hi = at(z.org[b]), lo_by = at(z.cur[a]) - lo, hi_by = at(z.cur[b]) - hi;
            if (lo > hi) { std::swap(lo, hi); std::swap(lo_by, hi_by); }
            for (u32 p = first + (a - first + 1) % n; p != b && p != a; p = first + (p - first + 1) % n) {
                i32 v = at(z.org[p]);
                at(z.cur[p]) = v <= lo ? v + lo_by : v >= hi ? v + hi_by : lo + lo_by + mul_div(v - lo, i64(hi) + hi_by - lo - lo_by, hi - lo);
            }
        }
        first = end + 1u;
    }
}

}  // namespace

FontCode::FontCode(const FontFile& f) : f_(f) {
    u32 maxp = 0, fpgm = 0, prep = 0, cvt = 0, len = 0, fpgm_len = 0, prep_len = 0, cvt_len = 0;
    if (!f.table(0x6d617870, maxp, len) || len < 32) return;
    f.table(0x6670676d, fpgm, fpgm_len);
    f.table(0x70726570, prep, prep_len);
    f.table(0x63767420, cvt, cvt_len);
    setup_.twilight.size(f.u16_(maxp + 16) + 4u);
    setup_.storage.resize(f.u16_(maxp + 18));
    stack_ = f.u16_(maxp + 24) + 32u;
    setup_.values.resize(cvt_len / 2);
    for (size_t i = 0; i < setup_.values.size(); ++i) setup_.values[i] = f.i16_(cvt + 2 * i) * 64;
    Zone none;
    u32 steps = 0;
    if (!run(fpgm, fpgm_len, setup_, none, steps, true)) return;
    setup_.state = State{};
    if (!run(prep, prep_len, setup_, none, steps, true)) return;
    State left = setup_.state;  // what the font chose for all glyphs; points and directions start anew
    State& s = setup_.state = State{};
    s.control = left.control;
    if (!(left.control & 2)) {
        s.min_distance = left.min_distance;
        s.cut_in = left.cut_in;
        s.single_cut_in = left.single_cut_in;
        s.single_width = left.single_width;
        s.delta_base = left.delta_base;
        s.delta_shift = left.delta_shift;
        s.flip = left.flip;
        s.period = left.period;
        s.phase = left.phase;
        s.threshold = left.threshold;
    }
    usable_ = !(left.control & 1);
}

bool FontCode::run(u32 at, u32 len, Setup& s, Zone& z, u32& steps, bool first) const {
    return !len || Machine(f_, s, z, stack_, steps, first).run(at, at + len);
}

bool FontCode::load(u16 g, Zone& z, u32& steps, int depth) const {
    u32 len = 0, o = f_.glyph_offset(g, len), code = 0, code_len = 0;
    if (depth > 8) return false;
    size_t start = z.cur.size();
    if (!start) z.ends.clear();
    const i32 left = f_.pen_units(g);
    auto add = [&](i32 x, i32 y, bool on) {
        z.cur.push_back({x, y});
        z.on.push_back(on);
    };
    if (len && f_.i16_(o) >= 0) {
        std::vector<FontFile::Point> pts;
        code = f_.points(o, pts, z.ends);
        code_len = f_.u16_(code - 2);
        for (auto& p : pts) add(static_cast<i32>(p.x) * 64, static_cast<i32>(p.y) * 64, p.on);
    } else if (len) {
        u32 p = o + 10;
        for (;;) {
            FontFile::Part part = f_.part(p);
            Zone own;
            if (!load(part.glyph, own, steps, depth + 1)) return false;
            size_t n = own.cur.size() - 4;
            for (size_t i = 0; i < n; ++i) {
                float x = own.cur[i].x, y = own.cur[i].y;
                own.cur[i] = {static_cast<i32>(std::lround(part.xx * x + part.yx * y)), static_cast<i32>(std::lround(part.xy * x + part.yy * y))};
            }
            Spot by{part.dx * 64, part.dy * 64};
            if (!(part.flags & 2)) {  // a point of this part onto one of those before it
                u32 a = part.flags & 1 ? u16(part.dx) : u8(part.dx), b = part.flags & 1 ? u16(part.dy) : u8(part.dy);
                by = a < z.cur.size() && b < n ? z.cur[a] - own.cur[b] : Spot{};
            }
            u16 before = static_cast<u16>(z.cur.size());
            for (size_t i = 0; i < n; ++i) add(own.cur[i].x + by.x, own.cur[i].y + by.y, own.on[i]);
            for (u16 e : own.ends) z.ends.push_back(before + e);
            if (z.cur.size() > 0xffff) return false;
            if (part.flags & 0x20) continue;
            if (part.flags & 0x100) {
                code_len = f_.u16_(p);
                code = p + 2;
            }
            break;
        }
    }
    add(left * 64, 0, true);
    add((left + f_.advance_units(g)) * 64, 0, true);
    add(0, f_.win_ascent * 64, true);
    add(0, -f_.win_descent * 64, true);
    z.org = z.cur;
    z.touched.assign(z.cur.size(), 0);
    if (code_len) {
        Setup s = setup_;  // what a glyph writes is gone with it
        if (!run(code, code_len, s, z, steps, false)) return false;
    }
    i32 by = z.cur[z.cur.size() - 4].x - (depth ? left * 64 : 0);  // where the pen is
    if (by) for (Spot& p : z.cur) p.x -= by;
    return true;
}

bool FontCode::outline(u16 g, std::vector<std::vector<FontFile::Point>>& contours) const {
    if (!usable_) return false;
    Zone z;
    u32 steps = 0;
    if (!load(g, z, steps, 0)) return false;
    u32 first = 0;
    for (u16 end : z.ends) {
        auto& c = contours.emplace_back();
        for (u32 p = first; p <= end && p < z.cur.size(); ++p) c.push_back({z.cur[p].x / 64.0f, z.cur[p].y / 64.0f, z.on[p] != 0});
        first = end + 1u;
    }
    return true;
}

}  // namespace pn::win32k
