// The keyboard's layout: which key a scan code is, and which characters a key types with Shift, Ctrl and AltGr. Windows has
// a small DLL for each layout with nothing but tables, which the public kbd.h describes (KBDTABLES); we read them from the file.
// The session shares HKCU\Keyboard Layout\Preload and any extra layouts selected in the Android app.
#include "keyboard.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <vector>

#include "../fs.hpp"
#include "../log.hpp"
#include "../nls.hpp"
#include "../registry.hpp"
#include "session.hpp"

namespace pn::win32k {

namespace {

// Where the keys are, as the keyboard numbers them: the key for each scan code. The keypad's digits have the scan codes of
// the keys that they are without Num Lock. A layout says otherwise for the keys that type something.
constexpr u8 kKeys[0x80] = {
    0,    0x1B, '1',  '2',  '3',  '4',  '5',  '6',  '7',  '8',  '9',  '0',  0xBD, 0xBB, 0x08, 0x09,  // 00
    'Q',  'W',  'E',  'R',  'T',  'Y',  'U',  'I',  'O',  'P',  0xDB, 0xDD, 0x0D, 0xA2, 'A',  'S',   // 10
    'D',  'F',  'G',  'H',  'J',  'K',  'L',  0xBA, 0xDE, 0xC0, 0xA0, 0xDC, 'Z',  'X',  'C',  'V',   // 20
    'B',  'N',  'M',  0xBC, 0xBE, 0xBF, 0xA1, 0x6A, 0xA4, 0x20, 0x14, 0x70, 0x71, 0x72, 0x73, 0x74,  // 30
    0x75, 0x76, 0x77, 0x78, 0x79, 0x90, 0x91, 0x24, 0x26, 0x21, 0x6D, 0x25, 0x0C, 0x27, 0x6B, 0x23,  // 40
    0x28, 0x22, 0x2D, 0x2E, 0x2C, 0,    0xE2, 0x7A, 0x7B, 0,    0,    0,    0,    0,    0,    0,     // 50
    0,    0,    0,    0,    0x7C, 0x7D, 0x7E, 0x7F, 0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0,     // 60
    0,    0,    0,    0,    0,    0,    0x87};

bool types(u32 vk) { return (vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z') || (vk >= 0xBA && vk <= 0xE2); }

// The layout that Windows has for a language: its number, its file, and the number in its handle, where that is another one
// than the language ("Layout Id" in the registry). Languages with an input method type Latin letters with a US keyboard.
constexpr LayoutEntry kKnown[] = {
    {0x409, 0x409, u"KBDUS"},          {0x401, 0x401, u"KBDA1"},   {0x405, 0x405, u"KBDCZ"},   {0x407, 0x407, u"KBDGR"},
    {0x40A, 0x40A, u"KBDSP"},          {0xC0A, 0x40A, u"KBDSP"},   {0x40C, 0x40C, u"KBDFR"},   {0x410, 0x410, u"KBDIT"},
    {0x40D, 0x40D, u"KBDHEB"},         {0x40D, 0x2040D, u"KBDHEBL3", 0xF03D}, {0x40D, 0x3040D, u"KBDHEBSI", 0xF0D2},
    {0x409, 0x20409, u"KBDUSX", 0xF001}, {0x413, 0x20409, u"KBDUSX", 0xF001},
    {0x415, 0x415, u"KBDPL1"},  {0x416, 0x416, u"KBDBR"},   {0x418, 0x10418, u"KBDROST", 0xF0A5},
    {0x419, 0x419, u"KBDRU"},          {0x41E, 0x41E, u"KBDTH0"},  {0x41F, 0x41F, u"KBDTUQ"},  {0x422, 0x20422, u"KBDUR1", 0xF0A8},
};

constexpr u16 kNone = 0xF000, kDead = 0xF001, kLigature = 0xF002;

constexpr u32 kMaxLayouts = 32;

// The session's list of input layouts, in the order of the user's preload list. Made once by a program process.
struct Layouts {
    u32 count = 0;
    LayoutEntry at[kMaxLayouts];
};
Layouts& shared_layouts() { return shared_state<Layouts>(SLOT_KEYBOARD); }

// The first keyboard of the installed language when Windows has no preload list.
LayoutEntry installed_entry() {
    const u16 lcid = installed_language().lcid;
    for (const auto& k : kKnown)
        if (k.lang == lcid) return k;
    return kKnown[0];
}

u32 parse_hex(const std::u16string& s) {
    if (s.empty() || s.size() > 8 || s.find_first_not_of(u"0123456789abcdefABCDEF") != std::u16string::npos) return 0;
    return static_cast<u32>(std::strtoul(narrow(s).c_str(), nullptr, 16));
}

std::u16string reg_string(RegNode& n, const std::u16string& name) {
    const RegValue* v = reg_value(n, name);
    if (!v || (v->type != reg::REG_SZ && v->type != reg::REG_EXPAND_SZ) || v->data.size() < 2) return {};
    std::u16string s(reinterpret_cast<const char16_t*>(v->data.data()), v->data.size() / 2);
    while (!s.empty() && s.back() == 0) s.pop_back();
    return s;
}

void copy_file_name(LayoutEntry& e, std::u16string name) {
    if (const size_t at = name.find_last_of(u"\\/"); at != std::u16string::npos) name.erase(0, at + 1);
    if (name.size() > 4 && (name.compare(name.size() - 4, 4, u".dll") == 0 || name.compare(name.size() - 4, 4, u".DLL") == 0))
        name.resize(name.size() - 4);
    for (size_t i = 0; i < name.size() && i + 1 < std::size(e.file); ++i) e.file[i] = name[i];
}

// The layout's definition in the registry: its file and the number of its handle.
LayoutEntry entry_for_klid(u32 klid) {
    LayoutEntry e;
    e.klid = klid;
    e.lang = static_cast<u16>(klid & 0xFFFF);
    char name[9];
    std::snprintf(name, sizeof name, "%08X", klid);
    std::shared_ptr<RegNode> n;
    if (nt_success(reg_open(std::u16string(u"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control\\Keyboard Layouts\\") + widen(name), false, n)) && n) {
        copy_file_name(e, reg_string(*n, u"Layout File"));
        if (u32 id = parse_hex(reg_string(*n, u"Layout Id"))) e.id = static_cast<u16>(0xF000 | id);
    }
    // Some images lack the registry entry. Keep the installed language for keyboards it shares with another.
    const u16 lcid = installed_language().lcid;
    for (const auto& k : kKnown) {
        if (k.klid != klid) continue;
        if (!e.file[0]) e = k;
        if (!e.id) e.id = k.id;
        if (k.lang == lcid) e.lang = lcid;
    }
    return e;
}

// The user's preload list of keyboard layouts.
std::shared_ptr<RegNode> preload_key() {
    for (const char16_t* path : {u"\\REGISTRY\\USER\\S-1-5-21-1385281523-3014575127-2380912836-1000\\Keyboard Layout\\Preload",
                                 u"\\REGISTRY\\USER\\.DEFAULT\\Keyboard Layout\\Preload"}) {
        std::shared_ptr<RegNode> n;
        if (nt_success(reg_open(path, false, n)) && n) return n;
    }
    return nullptr;
}

void add_layout(Layouts& l, u32 klid) {
    if (!klid || l.count == kMaxLayouts) return;
    for (u32 i = 0; i < l.count; ++i)
        if (l.at[i].klid == klid) return;
    const LayoutEntry e = entry_for_klid(klid);
    if (e.file[0]) l.at[l.count++] = e;
}

void add_from_env(Layouts& l, const char* name) {
    const char* value = std::getenv(name);
    if (!value) return;
    const auto list = widen(value);
    for (size_t start = 0; start < list.size();) {
        while (start < list.size() && list[start] == u' ') ++start;
        const size_t end = list.find(u',', start);
        add_layout(l, parse_hex(list.substr(start, end - start)));
        if (end == std::u16string::npos) break;
        start = end + 1;
    }
}

LayoutEntry layout_entry(u32 klid) {
    const Layouts& l = shared_layouts();
    for (u32 i = 0; i < l.count; ++i)
        if (l.at[i].klid == klid) return l.at[i];
    return layout_at(0);
}

struct Keys {
    u8 vk[0x80];
    struct Row {
        u8 flags = 0;
        std::vector<u16> ch, dead;    // for each combination of Shift, Ctrl and Alt that the layout knows
        std::vector<u16> caps, caps_dead;  // the same with Caps Lock, where that is more than Shift
    };
    std::map<u8, Row> rows;
    std::vector<u8> column;  // of the bits Shift 1, Ctrl 2, Alt 4
    std::vector<std::pair<u32, u16>> accents;  // letter | accent << 16, and what they are together
    std::map<u32, std::u16string> ligatures;   // vk | column << 8
    bool altgr = false;

    explicit Keys(const LayoutEntry& entry) {
        std::memcpy(vk, kKeys, sizeof vk);
        if (!read(entry.file)) {
            PN_INFO("[input] no keyboard layout in %s.DLL", narrow(entry.file).c_str());
            if (!read(u"KBDUS")) rows.clear();
        }
    }

    bool read(const std::u16string& name) {
        ResolvedPath rp;
        if (!nt_success(resolve_nt_path(u"\\??\\C:\\Windows\\System32\\" + name + u".DLL", rp)) || !rp.exists) return false;
        FILE* f = std::fopen(rp.host.c_str(), "rb");
        if (!f) return false;
        std::vector<u8> file(1 << 20);
        file.resize(std::fread(file.data(), 1, file.size(), f));
        std::fclose(f);
        auto raw = [&]<class T>(size_t at, T) {
            T t{};
            if (at + sizeof t <= file.size()) std::memcpy(&t, &file[at], sizeof t);
            return t;
        };
        const u32 pe = raw(60, u32{});
        if (raw(pe, u32{}) != 0x4550 || raw(pe + 24, u16{}) != 0x20B) return false;
        const u64 base = raw(pe + 48, u64{});
        const u32 size = raw(pe + 80, u32{});
        if (size > 1 << 20) return false;
        std::vector<u8> m(size + 16);
        for (u32 i = 0, at = pe + 24 + raw(pe + 20, u16{}); i < raw(pe + 6, u16{}); ++i, at += 40) {
            const u32 va = raw(at + 12, u32{}), n = std::min(raw(at + 8, u32{}), raw(at + 16, u32{})), from = raw(at + 20, u32{});
            if (va < size && n <= size - va && from <= file.size() && n <= file.size() - from) std::memcpy(&m[va], &file[from], n);
        }
        auto get = [&]<class T>(u64 at, T) {
            T t{};
            if (at + sizeof t <= m.size()) std::memcpy(&t, &m[at], sizeof t);
            return t;
        };
        auto to = [&](u64 at) -> u64 {  // follows a pointer; 0 where there is none into the file
            const u64 p = get(at, u64{});
            return p >= base + 0x1000 && p < base + size ? p - base : 0;
        };
        // The DLL's one function gives the address of the table; it can be told by its form, too.
        u64 t = 0;
        for (u64 o = 0x1000; !t && o + 0x68 <= size; o += 8) {
            const u8 last = get(o + 0x38, u8{});
            if (last < 0x50 || last > 0x90 || !to(o) || !to(o + 8) || !to(o + 0x30) || !to(o + 0x40) || !to(o + 0x48)) continue;
            if (get(to(o + 0x30) + 2, u8{}) == 0x1B) t = o;  // the first key is Esc
        }
        if (!t) return false;

        for (u32 s = 1; s < std::min<u32>(get(t + 0x38, u8{}), 0x80); ++s) {
            const u8 v = get(to(t + 0x30) + 2 * s, u8{});
            if (types(v) && (types(vk[s]) || !vk[s])) vk[s] = v;
        }
        const u64 mods = to(t);
        const u32 n = std::min<u32>(get(mods + 8, u16{}), 63);
        for (u32 i = 0; i <= n; ++i) column.push_back(get(mods + 10 + i, u8{}));
        altgr = get(t + 0x50, u32{}) & 1;
        for (u64 a = to(t + 8); a && to(a); a += 16) {
            const u32 columns = get(a + 8, u8{}), step = get(a + 9, u8{});
            if (!step) break;
            Row* row = nullptr;
            u8 before = 0;
            bool caps = false;  // the second row of a key is for Caps Lock
            for (u64 r = to(a); get(r, u8{}); r += step) {
                const u8 v = get(r, u8{}), flags = get(r + 1, u8{});
                std::vector<u16> ch;
                for (u32 i = 0; i < columns; ++i) ch.push_back(get(r + 2 + 2 * i, u16{}));
                if (v == 0xFF) {  // the accents of the row before
                    if (row) (caps ? row->caps_dead : row->dead) = ch;
                    continue;
                }
                caps = row && v == before && (row->flags & 2) && row->caps.empty();
                if (caps) {
                    row->caps = ch;
                    continue;
                }
                before = v;
                row = &rows[v];
                *row = {flags, ch, {}, {}, {}};
            }
        }
        for (u64 d = to(t + 0x10); d && get(d, u32{}); d += 8) accents.emplace_back(get(d, u32{}), get(d + 4, u16{}));
        const u32 most = get(t + 0x54, u8{}), step = get(t + 0x55, u8{});
        for (u64 l = to(t + 0x58); l && step && get(l, u8{}); l += step) {
            std::u16string s;
            for (u32 i = 0; i < most; ++i)
                if (const u16 ch = get(l + 4 + 2 * i, u16{}); ch && ch != kNone) s += static_cast<char16_t>(ch);
            ligatures[get(l, u8{}) | get(l + 2, u16{}) << 8] = s;
        }
        return true;
    }
};

// The layout with a number, read once in this process.
const Keys& keys_for(u32 klid) {
    static std::map<u32, Keys> loaded;
    if (!klid) klid = layout_default();
    auto it = loaded.find(klid);
    if (it == loaded.end()) it = loaded.try_emplace(klid, layout_entry(klid)).first;
    return it->second;
}

u64 handle_of(const LayoutEntry& e) {
    return static_cast<u64>(static_cast<i64>(static_cast<i32>((e.id ? e.id : e.klid & 0xFFFF) << 16 | e.lang)));
}

u32 step_layout(u32 klid, int mode) {  // 0 next language, 1 next same language, 2 next, 3 previous
    const u32 n = layout_count();
    if (n < 2) return klid;
    u32 cur = 0;
    for (u32 i = 0; i < n; ++i)
        if (layout_at(i).klid == klid) cur = i;
    const u16 lang = layout_entry(klid).lang;
    if (mode == 2 || mode == 3) return layout_at(mode == 2 ? (cur + 1) % n : (cur + n - 1) % n).klid;
    for (u32 d = 1; d < n; ++d) {
        const LayoutEntry e = layout_at((cur + d) % n);
        const bool other = e.lang != lang;
        if (mode == 0 ? other : !other) return e.klid;
    }
    return klid;
}

}  // namespace

void layouts_init() {
    Layouts& l = shared_layouts();
    if (l.count) return;
    {
        RegistryLock lock;
        add_from_env(l, "POCKETNT_KEYBOARD");  // tests can supply a preload list
        if (!l.count) {
            if (auto preload = preload_key())
                for (u32 i = 1; i <= 64; ++i)
                    add_layout(l, parse_hex(reg_string(*preload, widen(std::to_string(i)))));
        }
        if (!l.count) l.at[l.count++] = installed_entry();
        add_from_env(l, "POCKETNT_KEYBOARD_EXTRA");
    }
    update_keyboard_metric();
}

u32 layout_count() { return shared_layouts().count; }

LayoutEntry layout_at(u32 i) {
    const Layouts& l = shared_layouts();
    return i < l.count ? l.at[i] : installed_entry();
}

u32 layout_default() { return layout_at(0).klid; }

u64 layout_handle_of(u32 klid) { return handle_of(layout_entry(klid)); }

u32 klid_from_hkl(u64 hkl) {
    const u32 want = static_cast<u32>(hkl);
    if (!want) return 0;
    for (u32 i = 0, n = layout_count(); i < n; ++i) {
        const LayoutEntry e = layout_at(i);
        if (static_cast<u32>(handle_of(e)) == want) return e.klid;
    }
    if ((want >> 16) == 0)  // a device handle of zero: the first layout of that language
        for (u32 i = 0, n = layout_count(); i < n; ++i)
            if (const LayoutEntry e = layout_at(i); e.lang == static_cast<u16>(want)) return e.klid;
    return 0;
}

u32 layout_charset(u32 klid) {
    const u16 lang = layout_entry(klid).lang;
    switch (lang & 0x3FF) {
    case 0x01: return 178;  // Arabic
    case 0x08: return 161;  // Greek
    case 0x0D: return 177;  // Hebrew
    case 0x1F: return 162;  // Turkish
    case 0x1E: return 222;  // Thai
    case 0x11: return 128;  // Japanese
    case 0x12: return 129;  // Korean
    case 0x04: return (lang >> 10) == 2 || (lang >> 10) == 4 ? 134 : 136;  // Chinese, simplified or traditional
    case 0x2A: return 163;  // Vietnamese
    case 0x02: case 0x19: case 0x22: case 0x23: return 204;  // Cyrillic
    case 0x25: case 0x26: case 0x27: return 186;  // Baltic
    case 0x05: case 0x0E: case 0x15: case 0x18: case 0x1A: case 0x1B: case 0x1C: case 0x24: return 238;  // Central European
    default: return 0;  // ANSI_CHARSET
    }
}

u32 layout_next_language(u32 klid) { return step_layout(klid, 0); }
u32 layout_next_same_language(u32 klid) { return step_layout(klid, 1); }
u32 layout_next(u32 klid) { return step_layout(klid, 2); }
u32 layout_prev(u32 klid) { return step_layout(klid, 3); }

u32 layout_vk(u32 klid, u32 scan) { return scan < 0x80 ? keys_for(klid).vk[scan] : 0; }

bool layout_has_altgr(u32 klid) { return keys_for(klid).altgr; }

u32 layout_scan(u32 klid, u32 vk) {
    const Keys& k = keys_for(klid);
    for (u32 i = 1; vk && i < 0x80; ++i)
        if (k.vk[i] == vk) return i;
    return 0;
}

Typed typed_by(u32 klid, u32 vk, u32 mods, bool caps) {
    const Keys& k = keys_for(klid);
    if ((mods & 6) == 4) mods &= 1;  // Alt alone
    mods &= 7;
    auto it = k.rows.find(static_cast<u8>(vk));
    if (it != k.rows.end()) {
        const Keys::Row& r = it->second;
        const bool more = caps && !r.caps.empty();
        if (caps && (((r.flags & 1) && !(mods & 6)) || ((r.flags & 4) && (mods & 6) == 6))) mods ^= 1;
        const u32 col = mods < k.column.size() ? k.column[mods] : 15;
        const auto &ch = more ? r.caps : r.ch, &dead = more ? r.caps_dead : r.dead;
        if (col < ch.size() && ch[col] != kNone) {
            if (ch[col] == kDead) return {col < dead.size() ? std::u16string(1, static_cast<char16_t>(dead[col])) : u"", true};
            if (ch[col] == kLigature) {
                auto l = k.ligatures.find(vk | col << 8);
                return {l == k.ligatures.end() ? u"" : l->second, false};
            }
            return {std::u16string(1, static_cast<char16_t>(ch[col])), false};
        }
    }
    if ((mods & 6) == 2 && vk >= 'A' && vk <= 'Z') return {std::u16string(1, static_cast<char16_t>(vk - 'A' + 1)), false};
    return {};
}

std::u16string with_accent(u32 klid, char16_t accent, char16_t ch) {
    for (auto& [both, made] : keys_for(klid).accents)
        if (both == (u32{ch} | u32{accent} << 16)) return std::u16string(1, static_cast<char16_t>(made));
    return {accent, ch};
}

u32 key_for(u32 klid, char16_t ch) {
    const Keys& k = keys_for(klid);
    if (ch >= 1 && ch < 0x20 && ch != '\r' && ch != '\b' && ch != '\t' && ch != 0x1B) {
        if (ch <= 26) return 0x200u | ('A' + ch - 1);
    }
    for (u32 mods : {0u, 1u, 6u, 7u, 2u, 3u})
        for (auto& [vk, r] : k.rows) {
            if (vk >= 0x60 && vk <= 0x6F) continue;  // the keypad comes last
            const Typed t = typed_by(klid, vk, mods, false);
            if (!t.dead && t.text.size() == 1 && t.text[0] == ch) return mods << 8 | vk;
        }
    for (auto& [vk, r] : k.rows)
        if (const Typed t = typed_by(klid, vk, 0, false); t.text.size() == 1 && t.text[0] == ch) return vk;
    return ~0u;
}

}  // namespace pn::win32k
